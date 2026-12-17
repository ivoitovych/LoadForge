// SPDX-License-Identifier: GPL-3.0-or-later
//
// T7, M3 exit criterion 2: a worker killed mid-run leaves the telemetry before
// its death in the result. The controller samples in its own loop, so the
// timeline is the controller's and does not die with a worker; what this
// proves is that the whole path -- real sources over this machine, the
// sampler, the timeline, the statistics, the result, the JSON writer -- keeps
// what was read before the death and goes on reading after it, with two real
// workers, one of them killed from outside while the other completes.
//
// What is asserted is that property, and nothing about how fast this machine's
// sensors answer. The sources are the memory source over /proc/meminfo: a real
// source, read the way the command line reads it, from a file the kernel
// answers at once on every host. The full set reads every hwmon file of the
// host, and on an AWS runner one of them (an NVMe temperature) answers at most
// twice a second, which stretched each round to half a second and left three
// rounds before the kill (docs/journal/38-telemetry-round-cost.md). An earlier
// version asserted ten rounds in 700 ms: a statement about the host's sensors,
// not about the result.

#include <gtest/gtest.h>
#include <unistd.h>

#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <variant>
#include <vector>

#include "config/config.hpp"
#include "controller/orchestration.hpp"
#include "controller/report.hpp"
#include "controller/results/fingerprint.hpp"
#include "core/duration.hpp"
#include "main/run_result.hpp"
#include "main/telemetry_rig.hpp"
#include "platform/fs.hpp"
#include "platform/syscalls.hpp"
#include "reporters/json/json_writer.hpp"
#include "statistics/summarizer.hpp"
#include "telemetry/sources/memory/memory.hpp"

namespace loadforge::controller {
namespace {

constexpr std::int64_t kMs = 1'000'000;

std::vector<pid_t> pids_after_colon(std::string_view line) {
  std::vector<pid_t> pids;
  std::istringstream rest{std::string{line.substr(line.find("pids") + 4)}};
  pid_t pid = 0;
  while (rest >> pid) {
    pids.push_back(pid);
  }
  return pids;
}

/// Kills the second worker `after` into the run, from a thread started once
/// both workers exist (so the controller's forks are done).
class KillingReporter final : public Reporter {
 public:
  explicit KillingReporter(std::chrono::milliseconds after) : after_(after) {}
  ~KillingReporter() override {
    if (killer_.joinable()) {
      killer_.join();
    }
  }
  KillingReporter(const KillingReporter&) = delete;
  KillingReporter(KillingReporter&&) = delete;
  KillingReporter& operator=(const KillingReporter&) = delete;
  KillingReporter& operator=(KillingReporter&&) = delete;

  void run_starting(const RunPlan& /*plan*/) override {}
  void event(std::int64_t /*elapsed_ns*/, std::string_view line) override {
    events.emplace_back(line);
    if (line.substr(0, 7) == "spawned") {
      const std::vector<pid_t> pids = pids_after_colon(line);
      victim = pids.at(1);
      killer_ = std::thread([pid = victim, after = after_] {
        std::this_thread::sleep_for(after);
        ::kill(pid, SIGKILL);
      });
    }
  }
  void run_finished(const RunReport& /*report*/) override {}
  void isolation_finished(const RunReport& /*report*/) override {}

  pid_t victim = 0;
  std::vector<std::string> events;

 private:
  std::chrono::milliseconds after_;
  std::thread killer_;
};

/// The memory source and no other: see the header.
std::vector<std::unique_ptr<telemetry::Source>> memory_only(platform::Syscalls& /*syscalls*/,
                                                            platform::FileSystem& files,
                                                            const cli::MachineRoots& roots) {
  std::vector<std::unique_ptr<telemetry::Source>> sources;
  sources.push_back(std::make_unique<telemetry::MemorySource>(files, roots.prefix));
  return sources;
}

TEST(TelemetrySupervisionTest, AWorkerKilledMidRunLeavesTheTelemetryBeforeItsDeathInTheResult) {
  platform::RealSyscalls syscalls;
  platform::FileSystem files(syscalls);
  auto rig = cli::make_rig(syscalls, files, cli::MachineRoots{}, 100'000, memory_only);
  ASSERT_TRUE(rig.has_value()) << rig.error().detail;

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

  KillingReporter reporter(std::chrono::milliseconds{700});
  Controller controller(syscalls, reporter);
  auto report = controller.run(config, options);
  ASSERT_TRUE(report.has_value()) << describe(report.error());
  ASSERT_EQ(report.value().workers.size(), 2U);
  EXPECT_EQ(report.value().workers[0].fate, WorkerFate::kCompleted);
  ASSERT_EQ(report.value().workers[1].fate, WorkerFate::kKilled);

  const SamplingReport& sampling = report.value().sampling;
  EXPECT_FALSE(sampling.fault.has_value()) << sampling.fault.value_or("");
  ASSERT_EQ(sampling.reaps.size(), 2U);
  const Reap* death = nullptr;
  for (const Reap& reap : sampling.reaps) {
    if (reap.slot == 1) {
      death = &reap;
    }
  }
  ASSERT_NE(death, nullptr);
  EXPECT_GT(death->at_ns, sampling.first_round_ns) << "the death came after sampling began";
  EXPECT_LT(death->at_ns, sampling.last_round_ns) << "sampling went on after the death";

  // What the timeline held when the worker died.
  const telemetry::TimelineView& timeline = rig.value()->timeline();
  ASSERT_GT(timeline.series_count(), 0U);
  std::size_t after = 0;
  for (std::size_t series = 0; series < timeline.series_count(); ++series) {
    std::size_t series_before = 0;
    for (const telemetry::Point& point :
         timeline.points(static_cast<telemetry::SeriesId>(series))) {
      (point.timestamp_ns <= death->at_ns ? series_before : after)++;
    }
    EXPECT_GE(series_before, 1U) << "every series holds what was read before the death";
  }
  EXPECT_GT(after, 0U) << "and goes on after it";

  // The result carries all of it: the signature's window spans the death.
  const statistics::CompensatedSummarizer summarizer;
  platform::FileSystem machine(syscalls);
  cli::ResultInputs inputs;
  inputs.config = &config;
  inputs.report = &report.value();
  inputs.fingerprint = results::read_fingerprint(
                           machine, "", results::FingerprintContext{results::this_build(), {}, {}})
                           .fingerprint;
  inputs.capabilities = rig.value()->capabilities();
  inputs.timeline = &timeline;
  inputs.summarizer = &summarizer;
  const auto result = cli::assemble_result(inputs);
  ASSERT_TRUE(result.has_value()) << result.error();
  EXPECT_GT(result.value().signature.window.end_ns, death->at_ns);
  EXPECT_LE(result.value().signature.window.start_ns, sampling.first_round_ns);
  EXPECT_EQ(result.value().signature.metrics.size(), timeline.series_count());
  // Everything on the timeline, what came before the death included, is in the
  // result: each gauge's summary counts every point its series holds.
  std::size_t gauges = 0;
  for (std::size_t series = 0; series < timeline.series_count(); ++series) {
    const auto id = static_cast<telemetry::SeriesId>(series);
    for (const statistics::MetricSummary& summary : result.value().signature.metrics) {
      const auto* gauge = std::get_if<statistics::GaugeSummary>(&summary.value);
      if (gauge != nullptr && summary.metric == timeline.metric(id)) {
        EXPECT_EQ(gauge->samples + summary.unavailable_samples, timeline.points(id).size())
            << summary.metric.name;
        ++gauges;
      }
    }
  }
  EXPECT_EQ(gauges, timeline.series_count());
  EXPECT_EQ(result.value().workers[1].fate, WorkerFate::kKilled);
  EXPECT_EQ(result.value().verdict, results::Verdict::kIncomplete)
      << "a killed worker and nothing verified: not a clean run";

  std::ostringstream json;
  ASSERT_TRUE(reporters::JsonWriter{}.write(result.value(), json).has_value());
  EXPECT_NE(json.str().find("\"killed\""), std::string::npos);
}

}  // namespace
}  // namespace loadforge::controller
