// SPDX-License-Identifier: GPL-3.0-or-later
//
// A throwaway probe of what a telemetry round costs on the machine it runs on.
// It is evidence for an investigation and is not part of the product.

#include <gtest/gtest.h>
#include <poll.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "config/config.hpp"
#include "controller/orchestration.hpp"
#include "controller/report.hpp"
#include "main/telemetry_rig.hpp"
#include "platform/fs.hpp"
#include "platform/syscalls.hpp"

namespace loadforge::controller {
namespace {

constexpr std::int64_t kMs = 1'000'000;

std::int64_t clock_ns(clockid_t id) {
  timespec ts{};
  ::clock_gettime(id, &ts);
  return (static_cast<std::int64_t>(ts.tv_sec) * 1'000'000'000) + ts.tv_nsec;
}

struct Call {
  std::string source;
  std::int64_t start_ns = 0;
  std::int64_t wall_ns = 0;
  std::int64_t cpu_ns = 0;
};
std::vector<Call> g_calls;

class Timed final : public telemetry::Source {
 public:
  explicit Timed(std::unique_ptr<telemetry::Source> inner) : inner_(std::move(inner)) {}
  std::string_view name() const noexcept override { return inner_->name(); }
  std::vector<telemetry::MetricStatus> probe() override { return inner_->probe(); }
  void sample(std::vector<telemetry::Reading>& out) override {
    const std::int64_t w0 = clock_ns(CLOCK_MONOTONIC);
    const std::int64_t c0 = clock_ns(CLOCK_THREAD_CPUTIME_ID);
    inner_->sample(out);
    const std::int64_t c1 = clock_ns(CLOCK_THREAD_CPUTIME_ID);
    const std::int64_t w1 = clock_ns(CLOCK_MONOTONIC);
    g_calls.push_back({std::string{inner_->name()}, w0, w1 - w0, c1 - c0});
  }

 private:
  std::unique_ptr<telemetry::Source> inner_;
};

std::vector<std::unique_ptr<telemetry::Source>> timed_sources(platform::Syscalls& syscalls,
                                                              platform::FileSystem& files,
                                                              const cli::MachineRoots& roots) {
  std::vector<std::unique_ptr<telemetry::Source>> out;
  for (auto& source : cli::make_sources(syscalls, files, roots)) {
    out.push_back(std::make_unique<Timed>(std::move(source)));
  }
  return out;
}

void print_report(const telemetry::CapabilityReport& report) {
  for (const auto& source : report.sources) {
    for (const auto& status : source.metrics) {
      std::printf("PROBE series %-40s %s\n", status.metric.name.c_str(),
                  status.unavailable.has_value() ? "UNAVAILABLE" : "present");
    }
  }
}

void print_calls(const char* tag) {
  for (const Call& call : g_calls) {
    std::printf("PROBE %s call source=%s start_ms=%.3f wall_us=%lld cpu_us=%lld\n", tag,
                call.source.c_str(), static_cast<double>(call.start_ns) / 1e6,
                static_cast<long long>(call.wall_ns / 1000),
                static_cast<long long>(call.cpu_ns / 1000));
  }
}

TEST(RoundCostProbe, TheMachineAndItsClocks) {
  std::int64_t sink = 0;
  const std::int64_t t0 = clock_ns(CLOCK_MONOTONIC);
  for (int i = 0; i < 200000; ++i) {
    sink += clock_ns(CLOCK_MONOTONIC);
  }
  const std::int64_t t1 = clock_ns(CLOCK_MONOTONIC);
  std::printf("PROBE clock_gettime(MONOTONIC) ns/call=%.1f (%lld)\n",
              static_cast<double>(t1 - t0) / 200000.0, static_cast<long long>(sink & 1));
  std::vector<std::int64_t> polls;
  for (int i = 0; i < 20; ++i) {
    const std::int64_t a = clock_ns(CLOCK_MONOTONIC);
    ::poll(nullptr, 0, 20);
    polls.push_back(clock_ns(CLOCK_MONOTONIC) - a);
  }
  std::sort(polls.begin(), polls.end());
  std::printf("PROBE poll(20ms) us min=%lld median=%lld max=%lld\n",
              static_cast<long long>(polls.front() / 1000),
              static_cast<long long>(polls[10] / 1000), static_cast<long long>(polls.back() / 1000));
  std::vector<std::int64_t> sleeps;
  for (int i = 0; i < 20; ++i) {
    const std::int64_t a = clock_ns(CLOCK_MONOTONIC);
    std::this_thread::sleep_for(std::chrono::milliseconds{50});
    sleeps.push_back(clock_ns(CLOCK_MONOTONIC) - a);
  }
  std::sort(sleeps.begin(), sleeps.end());
  std::printf("PROBE sleep_for(50ms) us min=%lld median=%lld max=%lld\n",
              static_cast<long long>(sleeps.front() / 1000),
              static_cast<long long>(sleeps[10] / 1000),
              static_cast<long long>(sleeps.back() / 1000));
  std::printf("PROBE online cpus=%ld\n", ::sysconf(_SC_NPROCESSORS_ONLN));
}

TEST(RoundCostProbe, EachSourceOnItsOwnRoundByRound) {
  platform::RealSyscalls syscalls;
  platform::FileSystem files(syscalls);
  g_calls.clear();
  const std::int64_t p0 = clock_ns(CLOCK_MONOTONIC);
  auto rig = cli::make_rig(syscalls, files, cli::MachineRoots{}, 100'000, timed_sources);
  const std::int64_t p1 = clock_ns(CLOCK_MONOTONIC);
  ASSERT_TRUE(rig.has_value());
  std::printf("PROBE make_rig+probe wall_ms=%.3f\n", static_cast<double>(p1 - p0) / 1e6);
  print_report(rig.value()->capabilities());
  const std::int64_t base = clock_ns(CLOCK_MONOTONIC);
  for (int round = 0; round < 40; ++round) {
    const std::int64_t now = base + (static_cast<std::int64_t>(round) * 50 * kMs);
    const std::int64_t r0 = clock_ns(CLOCK_MONOTONIC);
    ASSERT_TRUE(rig.value()->sampler().round(now + 1).has_value());
    const std::int64_t r1 = clock_ns(CLOCK_MONOTONIC);
    std::printf("PROBE standalone round %d wall_us=%lld\n", round,
                static_cast<long long>((r1 - r0) / 1000));
    std::this_thread::sleep_for(std::chrono::milliseconds{50});
  }
  print_calls("standalone");
}

std::vector<pid_t> pids_after_colon(std::string_view line) {
  std::vector<pid_t> pids;
  std::istringstream rest{std::string{line.substr(line.find("pids") + 4)}};
  pid_t pid = 0;
  while (rest >> pid) {
    pids.push_back(pid);
  }
  return pids;
}

class Killing final : public Reporter {
 public:
  ~Killing() override {
    if (killer_.joinable()) {
      killer_.join();
    }
  }
  void run_starting(const RunPlan& /*plan*/) override {}
  void event(std::int64_t elapsed_ns, std::string_view line) override {
    std::printf("PROBE event wall_ms=%.3f elapsed_ms=%.3f %.*s\n",
                static_cast<double>(clock_ns(CLOCK_MONOTONIC)) / 1e6,
                static_cast<double>(elapsed_ns) / 1e6, static_cast<int>(line.size()), line.data());
    if (line.substr(0, 7) == "spawned") {
      const std::vector<pid_t> pids = pids_after_colon(line);
      killer_ = std::thread([pid = pids.at(1)] {
        std::this_thread::sleep_for(std::chrono::milliseconds{700});
        std::printf("PROBE kill sent wall_ms=%.3f\n",
                    static_cast<double>(clock_ns(CLOCK_MONOTONIC)) / 1e6);
        ::kill(pid, SIGKILL);
      });
    }
  }
  void run_finished(const RunReport& /*report*/) override {}
  void isolation_finished(const RunReport& /*report*/) override {}

 private:
  std::thread killer_;
};

TEST(RoundCostProbe, TheDeathScenarioWithEveryCallTimed) {
  platform::RealSyscalls syscalls;
  platform::FileSystem files(syscalls);
  g_calls.clear();
  auto rig = cli::make_rig(syscalls, files, cli::MachineRoots{}, 100'000, timed_sources);
  ASSERT_TRUE(rig.has_value());
  config::Config config;
  config.run.duration = core::Duration{1800};
  config.workloads.push_back(config::Workload{"first", config::Threads::all(), true, {}});
  config.workloads.push_back(config::Workload{"second", config::Threads::all(), true, {}});
  RunOptions options;
  options.executable = LOADFORGE_BINARY;
  options.interval_ns = 20 * kMs;
  options.stale_after_ns = 2000 * kMs;
  options.grace = Grace{500 * kMs, 500 * kMs};
  options.sampler = &rig.value()->sampler();
  options.timeline = &rig.value()->timeline();
  options.sample_interval_ns = 50 * kMs;
  Killing reporter;
  Controller controller(syscalls, reporter);
  const std::int64_t s0 = clock_ns(CLOCK_MONOTONIC);
  auto report = controller.run(config, options);
  const std::int64_t s1 = clock_ns(CLOCK_MONOTONIC);
  ASSERT_TRUE(report.has_value());
  const SamplingReport& sampling = report.value().sampling;
  std::printf("PROBE run wall_ms=%.3f start_ms=%.3f\n", static_cast<double>(s1 - s0) / 1e6,
              static_cast<double>(s0) / 1e6);
  std::printf("PROBE sampling rounds=%llu points=%llu cost_ms=%.3f first_round_ms=%.3f "
              "last_round_ms=%.3f\n",
              static_cast<unsigned long long>(sampling.rounds),
              static_cast<unsigned long long>(sampling.points),
              static_cast<double>(sampling.cost_ns) / 1e6,
              static_cast<double>(sampling.first_round_ns) / 1e6,
              static_cast<double>(sampling.last_round_ns) / 1e6);
  for (const Reap& reap : sampling.reaps) {
    std::printf("PROBE reap slot=%zu at_ms=%.3f since_first_round_ms=%.3f\n", reap.slot,
                static_cast<double>(reap.at_ns) / 1e6,
                static_cast<double>(reap.at_ns - sampling.first_round_ns) / 1e6);
  }
  print_calls("scenario");
}

}  // namespace
}  // namespace loadforge::controller
