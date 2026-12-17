// SPDX-License-Identifier: GPL-3.0-or-later
//
// T7: every rung of the isolation ladder against really re-run workers. The
// real controller runs two real worker processes (the faulty worker, which is
// the shipped worker around a compression workload that corrupts its output
// the way LOADFORGE_FAULT says), collects what they send, and then the real
// re-runner executes the same program once per rung, pinned where the rung
// says. N >= 2 throughout.

#include "verification/isolation/ladder.hpp"

#include <gtest/gtest.h>
#include <sched.h>
#include <sys/wait.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <sstream>
#include <string>
#include <variant>
#include <vector>

#include "config/config.hpp"
#include "controller/isolate.hpp"
#include "controller/orchestration.hpp"
#include "controller/rerun.hpp"
#include "main/cli.hpp"
#include "main/outcome.hpp"
#include "platform/affinity.hpp"
#include "platform/fs.hpp"
#include "platform/syscalls.hpp"
#include "topology/snapshot.hpp"
#include "workloads/registry/registry.hpp"

namespace loadforge::controller {
namespace {

constexpr std::int64_t kMs = 1'000'000;

class Quiet final : public Reporter {
 public:
  void run_starting(const RunPlan& /*plan*/) override {}
  void event(std::int64_t /*elapsed_ns*/, std::string_view /*line*/) override {}
  void run_finished(const RunReport& /*report*/) override {}
  void isolation_finished(const RunReport& /*report*/) override {}
};

struct Scenario {
  RunReport report;
  config::Config config;
  IsolationSummary summary;
  std::vector<std::uint32_t> cpus;
};

/// Two workers of `threads` threads each on `cpus`, run for a moment with the
/// fault the environment names, then isolated.
std::optional<Scenario> run_scenario(const std::string& fault, std::uint32_t threads,
                                     std::size_t cpu_count,
                                     const std::string& workload = "compression",
                                     const StopAsked& stop_asked = {}) {
  platform::RealSyscalls syscalls;
  platform::Affinity affinity(syscalls);
  auto permitted = affinity.permitted();
  if (!permitted.has_value()) {
    return std::nullopt;
  }
  std::vector<std::uint32_t> allowed = platform::ids_of(permitted.value());
  if (allowed.size() < 2) {
    return std::nullopt;
  }
  allowed.resize(cpu_count);
  // "core" names the first CPU the workers may use: worker 0 runs there.
  const std::string spec = fault == "core" ? "core:" + std::to_string(allowed.front()) : fault;
  ::setenv("LOADFORGE_FAULT", spec.c_str(), 1);

  platform::FileSystem filesystem(syscalls);
  auto machine = topology::take_snapshot(filesystem);
  if (!machine.has_value()) {
    return std::nullopt;
  }
  const workloads::BuiltinRegistry registry;
  RunOptions options;
  options.executable = LOADFORGE_FAULTY_WORKER;
  options.interval_ns = 20 * kMs;
  options.stale_after_ns = 10000 * kMs;
  options.grace = Grace{6000 * kMs, 1000 * kMs};
  options.topology = &machine.value();
  options.verification.registry = &registry;
  // A dense_linear unit costs the cube of its side: small enough that an
  // instrumented build still finishes a unit well inside the stop grace.
  options.verification.footprint_bytes = std::uint64_t{workload == "dense_linear" ? 2U : 4U} << 20U;
  options.verification.line_bytes = 64;
  options.verification.cpus = allowed;

  config::Config config;
  config.run.mode = config::Mode::kStress;
  config.run.duration = core::Duration{1500};
  for (int worker = 0; worker < 2; ++worker) {
    config.workloads.push_back(
        config::Workload{workload, config::Threads::count(threads), true, {}});
  }
  Quiet reporter;
  Controller controller(syscalls, reporter);
  auto ran = controller.run(config, options);
  if (!ran.has_value()) {
    ADD_FAILURE() << describe(ran.error());
    return std::nullopt;
  }
  Scenario scenario;
  scenario.report = ran.value();
  scenario.config = config;
  scenario.cpus = allowed;
  verification::isolation::LadderIsolator isolator;
  RerunOptions rerun_options;
  rerun_options.stop_asked = stop_asked;
  RealRerunner rerunner(syscalls, LOADFORGE_FAULTY_WORKER, rerun_options);
  scenario.summary =
      isolate_findings(scenario.report, &machine.value(), isolator, rerunner, 2, stop_asked);
  return scenario;
}

/// The first isolated finding of the worker in `slot`, if any.
const verification::IsolationReport* isolated(const Scenario& scenario, std::size_t slot) {
  for (const FindingReport& finding : scenario.report.workers[slot].findings) {
    if (finding.isolation.has_value()) {
      return &*finding.isolation;
    }
  }
  return nullptr;
}

TEST(IsolationLadder, ASignalDuringAReRunThatNeverEndsEndsItAtOnceAndMarksTheRest) {
  // The re-run of every finding sleeps a minute; the stop comes a second and a half after the
  // first look. Without it the ladder would take minutes: three rungs of up to 60 s each.
  std::optional<std::chrono::steady_clock::time_point> first_look;
  const StopAsked stop_asked = [&first_look]() -> std::optional<int> {
    const auto now = std::chrono::steady_clock::now();
    if (!first_look.has_value()) {
      first_look = now;
    }
    return now - *first_look > std::chrono::milliseconds{1500} ? std::optional<int>{SIGINT}
                                                               : std::nullopt;
  };
  const auto started = std::chrono::steady_clock::now();
  const auto scenario = run_scenario("stall", 1, 2, "compression", stop_asked);
  if (!scenario.has_value()) {
    GTEST_SKIP() << "needs two CPUs this process may use";
  }
  EXPECT_LT(std::chrono::steady_clock::now() - started, std::chrono::seconds{30})
      << "the minute-long re-run was ended by the signal";
  EXPECT_EQ(scenario->report.late_signal, std::optional<int>{SIGINT});
  std::size_t waiting = 0;
  for (const WorkerReport& worker : scenario->report.workers) {
    for (const FindingReport& finding : worker.findings) {
      if (finding.not_isolated == "not performed: the re-runs were interrupted by SIGINT") {
        ++waiting;
      }
    }
  }
  EXPECT_GT(waiting, 0U) << "the findings the ladder never got to say why";
  errno = 0;
  EXPECT_EQ(::waitpid(-1, nullptr, WNOHANG), -1) << "no re-run is left running";
  EXPECT_EQ(errno, ECHILD);
}

TEST(IsolationLadder, ACorruptionThatRecursEverywhereIsNotCoreLocal) {
  const auto scenario = run_scenario("all", 1, 2);
  if (!scenario.has_value()) {
    GTEST_SKIP() << "needs two CPUs this process may use";
  }
  for (std::size_t slot = 0; slot < 2; ++slot) {
    const auto* report = isolated(*scenario, slot);
    ASSERT_NE(report, nullptr) << "worker " << slot;
    EXPECT_EQ(report->finding, verification::Finding::kNotCoreLocal);
    EXPECT_EQ(report->confidence, verification::Confidence::kHigh);
    EXPECT_EQ(report->steps.size(), 2U) << "same core, another core; single thread is not repeated";
  }
}

/// The provenance of a worker's first record, of whatever kind.
const verification::Provenance& first_provenance(const Scenario& scenario, std::size_t slot) {
  return std::visit(
      [](const auto& each) -> const verification::Provenance& { return each.provenance; },
      scenario.report.workers[slot].findings.at(0).record);
}

// M2 contract corrections, 3 and 5: what a record names is enough to repeat the unit and
// to say where it ran. Through the real worker, the real record channel and the real
// topology: the resolved decomposition (compression has one, 1; not the 0 of "default"),
// the footprint, and the core as the pair package and core.
TEST(IsolationLadder, AFindingNamesTheDecompositionTheFootprintAndTheCoreAsAPackageAndACore) {
  const auto scenario = run_scenario("all", 1, 2);
  if (!scenario.has_value()) {
    GTEST_SKIP() << "needs two CPUs this process may use";
  }
  platform::RealSyscalls syscalls;
  platform::FileSystem filesystem(syscalls);
  auto machine = topology::take_snapshot(filesystem);
  ASSERT_TRUE(machine.has_value());
  for (std::size_t slot = 0; slot < 2; ++slot) {
    ASSERT_FALSE(scenario->report.workers[slot].findings.empty()) << "worker " << slot;
    const verification::Provenance& where = first_provenance(*scenario, slot);
    EXPECT_EQ(where.decomposition, 1U);
    EXPECT_EQ(where.footprint_bytes, std::uint64_t{4} << 20U);
    ASSERT_TRUE(where.logical_cpu.has_value());
    const topology::LogicalCpu* cpu = nullptr;
    for (const topology::LogicalCpu& each : machine.value().cpus.cpus()) {
      if (each.id == *where.logical_cpu) {
        cpu = &each;
      }
    }
    ASSERT_NE(cpu, nullptr);
    EXPECT_EQ(where.physical_package, cpu->core.package);
    EXPECT_EQ(where.physical_core, cpu->core.core);
  }
}

// M2 contract corrections, 4: a unit spread over the threads of an executor ran on all of
// their CPUs, which a record has no room for, and the ladder's rungs each name one. It is
// not isolated, the record names no place it did not run in, and the finding says why.
TEST(IsolationLadder, AUnitSpreadOverSeveralCpusIsNotIsolatedAndNamesNoPlace) {
  const auto scenario = run_scenario("all", 2, 2);
  if (!scenario.has_value()) {
    GTEST_SKIP() << "needs two CPUs this process may use";
  }
  EXPECT_EQ(scenario->summary.isolated, 0U);
  for (std::size_t slot = 0; slot < 2; ++slot) {
    const WorkerReport& worker = scenario->report.workers[slot];
    ASSERT_GT(worker.wrong_results, 0U) << "worker " << slot;
    const FindingReport& finding = worker.findings.at(0);
    EXPECT_FALSE(finding.isolation.has_value());
    EXPECT_EQ(finding.not_isolated,
              "the worker ran on several CPUs, so the record names none to repeat it on");
    const verification::Provenance& where = first_provenance(*scenario, slot);
    EXPECT_FALSE(where.logical_cpu.has_value());
    EXPECT_FALSE(where.physical_package.has_value());
    EXPECT_FALSE(where.physical_core.has_value());
    EXPECT_EQ(where.decomposition, 1U) << "what the unit is still says";
  }
}

TEST(IsolationLadder, ACorruptionOnOneCoreIsCoreLocalAndOnlyThatWorkerFindsIt) {
  const auto scenario = run_scenario("core", 1, 2);
  if (!scenario.has_value()) {
    GTEST_SKIP() << "needs two CPUs this process may use";
  }
  const auto* report = isolated(*scenario, 0);
  ASSERT_NE(report, nullptr);
  EXPECT_EQ(report->finding, verification::Finding::kCoreLocal);
  EXPECT_EQ(report->answers.same_core, verification::Answer::kYes);
  EXPECT_EQ(report->answers.other_core, verification::Answer::kNo);
  EXPECT_EQ(scenario->report.workers[1].wrong_results, 0U)
      << "the other worker runs on a core that is fine";
}

TEST(IsolationLadder, ACorruptionThatDoesNotRecurIsATransient) {
  const auto scenario = run_scenario("transient", 1, 2);
  if (!scenario.has_value()) {
    GTEST_SKIP() << "needs two CPUs this process may use";
  }
  for (std::size_t slot = 0; slot < 2; ++slot) {
    const auto* report = isolated(*scenario, slot);
    ASSERT_NE(report, nullptr) << "worker " << slot;
    EXPECT_EQ(report->finding, verification::Finding::kNonReproducibleTransient);
    EXPECT_EQ(report->confidence, verification::Confidence::kLow);
    EXPECT_EQ(report->steps.size(), 1U) << "a clean first rung stops the ladder";
  }
}

TEST(IsolationLadder, ACorruptionOfSeveralThreadsOnlyIsConcurrencyDependent) {
  // One CPU for both workers' two threads each: the record names that CPU,
  // and the single-thread rung is the one that runs clean.
  const auto scenario = run_scenario("threads", 2, 1);
  if (!scenario.has_value()) {
    GTEST_SKIP() << "needs two CPUs this process may use";
  }
  for (std::size_t slot = 0; slot < 2; ++slot) {
    const auto* report = isolated(*scenario, slot);
    ASSERT_NE(report, nullptr) << "worker " << slot;
    EXPECT_EQ(report->finding, verification::Finding::kConcurrencyDependent);
    EXPECT_EQ(report->answers.single_thread, verification::Answer::kNo);
  }
}

TEST(IsolationLadder, AnInputThatChangesBetweenGenerationsIsReportedOnTheInputSideNotIsolated) {
  const auto scenario = run_scenario("input", 1, 2);
  if (!scenario.has_value()) {
    GTEST_SKIP() << "needs two CPUs this process may use";
  }
  for (std::size_t slot = 0; slot < 2; ++slot) {
    const WorkerReport& worker = scenario->report.workers[slot];
    ASSERT_GT(worker.wrong_results, 0U) << "worker " << slot;
    const auto* found = std::get_if<verification::ExactBitCorruption>(&worker.findings[0].record);
    ASSERT_NE(found, nullptr);
    EXPECT_EQ(found->side, verification::Side::kInput);
    ASSERT_TRUE(found->provenance.input_integrity.has_value());
    EXPECT_EQ(*found->provenance.input_integrity,
              verification::InputIntegrity::kCorruptBeforeConsumption);
  }
}

TEST(IsolationLadder, AnOracleThatJudgesNothingLeavesTheRunNotVerifiedAndIsolatesNothing) {
  const auto scenario = run_scenario("unchecked", 1, 2);
  if (!scenario.has_value()) {
    GTEST_SKIP() << "needs two CPUs this process may use";
  }
  for (std::size_t slot = 0; slot < 2; ++slot) {
    const WorkerReport& worker = scenario->report.workers[slot];
    EXPECT_GT(worker.not_performed, 0U) << "worker " << slot;
    EXPECT_EQ(worker.wrong_results, 0U) << "worker " << slot;
    EXPECT_EQ(isolated(*scenario, slot), nullptr) << "nothing was found to isolate";
  }
  EXPECT_EQ(cli::exit_code_for(scenario->report, scenario->config), cli::kExitNotVerified);
}

TEST(IsolationLadder, ABoundedCorruptionIsANumericalFailureWithNoBitPatternToIsolate) {
  const auto scenario = run_scenario("dense", 1, 2, "dense_linear");
  if (!scenario.has_value()) {
    GTEST_SKIP() << "needs two CPUs this process may use";
  }
  for (std::size_t slot = 0; slot < 2; ++slot) {
    const WorkerReport& worker = scenario->report.workers[slot];
    ASSERT_GT(worker.wrong_results, 0U) << "worker " << slot;
    EXPECT_NE(std::get_if<verification::NumericalVerificationFailure>(&worker.findings[0].record),
              nullptr);
  }
}

TEST(IsolationLadder, TheCommandLineReportsAWrongResultIsolatesItAndExitsWithTheFindingsCode) {
  platform::RealSyscalls syscalls;
  platform::Affinity affinity(syscalls);
  auto permitted = affinity.permitted();
  ASSERT_TRUE(permitted.has_value());
  if (platform::ids_of(permitted.value()).size() < 2) {
    GTEST_SKIP() << "needs two CPUs this process may use";
  }
  ::setenv("LOADFORGE_FAULT", "all", 1);
  platform::FileSystem filesystem(syscalls);
  auto machine = topology::take_snapshot(filesystem);
  ASSERT_TRUE(machine.has_value());
  config::Config config;
  config.run.mode = config::Mode::kStress;
  config.run.duration = core::Duration{1500};
  for (int worker = 0; worker < 2; ++worker) {
    config.workloads.push_back(
        config::Workload{"compression", config::Threads::count(1), true, {}});
  }
  cli::StressOptions options;
  options.capabilities = false;
  options.footprint_bytes = std::uint64_t{4} << 20U;
  options.isolation_limit = 1;
  std::ostringstream out;
  std::ostringstream err;
  EXPECT_EQ(cli::run_stress(syscalls, config, LOADFORGE_FAULTY_WORKER, machine.value(), options,
                            out, err),
            cli::kExitWrongResult)
      << err.str();
  const std::string text = out.str();
  EXPECT_NE(text.find("ExactBitCorruption"), std::string::npos) << text;
  EXPECT_NE(text.find("worker 0 isolation of ExactBitCorruption:"), std::string::npos) << text;
  EXPECT_NE(text.find("      isolation: same core yes, another core yes, single thread yes\n"),
            std::string::npos)
      << text;
  EXPECT_NE(text.find("not isolated: past the limit of 1 isolations"), std::string::npos) << text;
}

}  // namespace
}  // namespace loadforge::controller
