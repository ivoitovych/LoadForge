// SPDX-License-Identifier: GPL-3.0-or-later
//
// What a finished run is to the shell: the controller's report in the results'
// types, and the exit code their verdict gives.

#include "main/outcome.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <csignal>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "controller/isolate.hpp"
#include "controller/report.hpp"
#include "controller/rerun.hpp"
#include "controller/supervision.hpp"
#include "controller/temperature.hpp"
#include "unit/controller/consumer_models.hpp"
#include "unit/controller/machine_tree.hpp"
#include "unit/controller/telemetry_mocks.hpp"

namespace loadforge::cli {
namespace {

using controller::FindingReport;
using controller::WorkerFate;
using controller::WorkerReport;

config::Config a_config() {
  config::Config config;
  config.run.mode = config::Mode::kStress;
  return config;
}

WorkerReport null_worker(WorkerFate fate = WorkerFate::kCompleted) {
  WorkerReport worker;
  worker.fate = fate;
  return worker;
}

WorkerReport checked_worker(WorkerFate fate = WorkerFate::kCompleted) {
  WorkerReport worker;
  worker.fate = fate;
  controller::WorkerWork work;
  work.descriptor.name = "compression";
  work.cpu = 3;
  work.logical_bytes = 1000;
  worker.work = work;
  worker.tally_seen = true;
  worker.tally.units_computed = 5;
  worker.tally.oracle_checked = 5;
  worker.tally.oracle_blocks = 5;
  worker.tally.integrity_checked = 5;
  return worker;
}

FindingReport wrong_result() {
  verification::ExactBitCorruption record;
  record.check = "decoded output against input";
  FindingReport finding;
  finding.record = record;
  return finding;
}

FindingReport unrun_check() {
  verification::VerificationNotPerformed record;
  record.what = "w";
  record.why = "y";
  FindingReport finding;
  finding.record = record;
  return finding;
}

int code_of(std::vector<WorkerReport> workers) {
  controller::RunReport report;
  report.workers = std::move(workers);
  return exit_code_for(report, a_config());
}

TEST(ExitCode, ARunOfNullWorkloadsIsItsWorkersAlone) {
  EXPECT_EQ(code_of({null_worker(), null_worker()}), 0);
  EXPECT_EQ(code_of({null_worker(), null_worker(WorkerFate::kFault)}), kExitUnclean);
}

TEST(ExitCode, ARunThatCheckedAndFoundNothingIsClean) {
  EXPECT_EQ(code_of({checked_worker(), checked_worker()}), 0);
}

TEST(ExitCode, AWrongResultOutranksEverythingElse) {
  WorkerReport found = checked_worker();
  found.findings = {wrong_result()};
  found.wrong_results = 1;
  EXPECT_EQ(code_of({found, checked_worker()}), kExitWrongResult);
  EXPECT_EQ(code_of({found, checked_worker(WorkerFate::kFault)}), kExitWrongResult)
      << "the finding is the most important thing the run has to say";
}

TEST(ExitCode, ACheckThatWasNotMadeIsNeitherACleanRunNorAFinding) {
  WorkerReport unchecked = checked_worker();
  unchecked.findings = {unrun_check()};
  EXPECT_EQ(code_of({unchecked, checked_worker()}), kExitNotVerified);
  WorkerReport blind = checked_worker();
  blind.tally.oracle_blocks = 0;
  EXPECT_EQ(code_of({blind}), kExitNotVerified) << "an oracle that compared nothing";
  WorkerReport unbracketed = checked_worker();
  unbracketed.tally.integrity_checked = 0;
  EXPECT_EQ(code_of({unbracketed}), kExitNotVerified);
  WorkerReport silent = checked_worker();
  silent.tally_seen = false;
  silent.tally = {};
  EXPECT_EQ(code_of({silent}), kExitNotVerified) << "a worker that never reported a tally";
}

TEST(ExitCode, AWorkerThatDidNotCompleteIsUncleanEvenWhenNothingElseIsWrong) {
  EXPECT_EQ(code_of({checked_worker(), checked_worker(WorkerFate::kKilled)}), kExitUnclean);
  WorkerReport unchecked = checked_worker(WorkerFate::kKilled);
  unchecked.findings = {unrun_check()};
  EXPECT_EQ(code_of({unchecked}), kExitUnclean) << "unfinished outranks unchecked";
}

TEST(ExitCode, AnIncompleteRunWithAnUnfinishedWorkerIsUncleanWhateverElseIsMissing) {
  WorkerReport blind = checked_worker(WorkerFate::kFault);
  blind.tally.oracle_blocks = 0;
  EXPECT_EQ(code_of({blind}), kExitUnclean);
}

class Counting final : public controller::Reporter {
 public:
  void run_starting(const controller::RunPlan& /*plan*/) override {}
  void event(std::int64_t /*elapsed_ns*/, std::string_view /*line*/) override {}
  void run_finished(const controller::RunReport& /*report*/) override {}
  void isolation_finished(const controller::RunReport& /*report*/) override { ++isolations; }
  int isolations = 0;
};

class Rerunner final : public controller::ChildAwareRerunner {
 public:
  void use(const controller::WorkerWork& /*work*/) override {}
  [[nodiscard]] verification::RerunOutcome rerun(
      const verification::WrongResult& /*finding*/,
      const verification::RerunRequest& /*request*/) override {
    ++asked;
    return verification::RerunOutcome::kClean;
  }
  [[nodiscard]] std::optional<int> child_exit_code() const noexcept override { return child_exit; }
  std::optional<int> child_exit;
  int asked = 0;
};

TEST(FinishRun, NothingWrongMeansNothingIsRepeatedAndNobodyIsToldAndTheCodeIsTheRuns) {
  const controller_testing::MachineTree tree(controller_testing::MachineShape{4, 64, false});
  const topology::Snapshot machine = tree.accepted();
  controller_testing::ModelIsolator isolator;
  Rerunner rerunner;
  Counting reporter;
  controller::RunReport report;
  report.workers = {checked_worker()};
  EXPECT_EQ(finish_run(report, a_config(), &machine, isolator, rerunner, 5, reporter), 0);
  EXPECT_EQ(rerunner.asked, 0);
  EXPECT_EQ(reporter.isolations, 0);
}

controller::RunReport one_wrong_result() {
  WorkerReport found = checked_worker();
  FindingReport finding = wrong_result();
  std::get<verification::ExactBitCorruption>(finding.record).provenance.logical_cpu = 1;
  found.findings = {finding};
  found.wrong_results = 1;
  controller::RunReport report;
  report.workers = {found};
  return report;
}

TEST(FinishRun, AWrongResultIsRepeatedThenTheReporterIsToldAndTheCodeIsTheFindings) {
  const controller_testing::MachineTree tree(controller_testing::MachineShape{4, 64, false});
  const topology::Snapshot machine = tree.accepted();
  controller_testing::ModelIsolator isolator;
  Rerunner rerunner;
  Counting reporter;
  controller::RunReport report = one_wrong_result();
  EXPECT_EQ(finish_run(report, a_config(), &machine, isolator, rerunner, 5, reporter),
            kExitWrongResult);
  EXPECT_GT(rerunner.asked, 0);
  EXPECT_EQ(reporter.isolations, 1);
  EXPECT_TRUE(report.workers[0].findings[0].isolation.has_value());
}

TEST(FinishRun, ARerunWhoseExecFailedHereMustExitWithItsCodeBeforeAnythingIsReported) {
  const controller_testing::MachineTree tree(controller_testing::MachineShape{4, 64, false});
  const topology::Snapshot machine = tree.accepted();
  controller_testing::ModelIsolator isolator;
  Rerunner rerunner;
  rerunner.child_exit = 126;
  Counting reporter;
  controller::RunReport report = one_wrong_result();
  EXPECT_EQ(finish_run(report, a_config(), &machine, isolator, rerunner, 5, reporter), 126);
  EXPECT_EQ(reporter.isolations, 0) << "this process is a failed child, not the controller";
}

// --- a run that was ended early is not followed by fresh load (review of #107, finding 2) ---

controller::TemperatureStop a_stop() {
  controller::TemperatureStop stop;
  stop.sensor = "thermal.package 0 (hwmon:coretemp)";
  stop.celsius = 93.0;
  stop.ceiling_c = 90;
  return stop;
}

TEST(FinishRun, AWrongResultFollowedByTheCeilingIsNotRepeatedAndKeepsItsCode) {
  const controller_testing::MachineTree tree(controller_testing::MachineShape{4, 64, false});
  const topology::Snapshot machine = tree.accepted();
  controller_testing::ModelIsolator isolator;
  Rerunner rerunner;
  Counting reporter;
  controller::RunReport report = one_wrong_result();
  report.temperature_stop = a_stop();
  EXPECT_EQ(finish_run(report, a_config(), &machine, isolator, rerunner, 5, reporter),
            kExitWrongResult);
  EXPECT_EQ(rerunner.asked, 0) << "no fresh load after the machine reached its ceiling";
  EXPECT_FALSE(report.workers[0].findings[0].isolation.has_value());
  EXPECT_NE(report.workers[0].findings[0].not_isolated.find("not performed"), std::string::npos);
  EXPECT_EQ(reporter.isolations, 1) << "the reporter still says why";
}

TEST(FinishRun, OnlyAWrongResultIsToldWhyItWasNotRepeated) {
  const controller_testing::MachineTree tree(controller_testing::MachineShape{4, 64, false});
  const topology::Snapshot machine = tree.accepted();
  controller_testing::ModelIsolator isolator;
  Rerunner rerunner;
  Counting reporter;
  controller::RunReport report = one_wrong_result();
  report.workers[0].findings.push_back(unrun_check());
  report.temperature_stop = a_stop();
  EXPECT_EQ(finish_run(report, a_config(), &machine, isolator, rerunner, 5, reporter),
            kExitWrongResult);
  EXPECT_NE(report.workers[0].findings[0].not_isolated.find("temperature ceiling"),
            std::string::npos);
  EXPECT_TRUE(report.workers[0].findings[1].not_isolated.empty())
      << "a check that was not made has nothing to repeat, and says nothing of it here";
}

/// A re-runner that raises the stop on its `stop_on`th call, as a signal that comes while the
/// re-runs are under way.
class StopRaising final : public controller::ChildAwareRerunner {
 public:
  void use(const controller::WorkerWork& /*work*/) override {}
  [[nodiscard]] verification::RerunOutcome rerun(
      const verification::WrongResult& /*finding*/,
      const verification::RerunRequest& /*request*/) override {
    if (++asked >= stop_on) {
      stopped = true;
    }
    return verification::RerunOutcome::kClean;
  }
  [[nodiscard]] std::optional<int> child_exit_code() const noexcept override { return {}; }
  int stop_on = 2;
  int asked = 0;
  bool stopped = false;
};

TEST(AfterIsolation, ASignalDuringTheReRunsStopsThemMarksTheRestAndStillConcludes) {
  const controller_testing::MachineTree tree(controller_testing::MachineShape{4, 64, false});
  const topology::Snapshot machine = tree.accepted();
  controller_testing::ModelIsolator isolator;
  StopRaising rerunner;
  Counting reporter;
  controller::RunReport report = one_wrong_result();
  for (int more = 0; more < 2; ++more) {
    report.workers[0].findings.push_back(report.workers[0].findings[0]);
  }
  IsolationGuards guards;
  guards.stop_asked = [&rerunner]() -> std::optional<int> {
    return rerunner.stopped ? std::optional<int>{SIGINT} : std::nullopt;
  };
  int concluded = 0;
  const int code = after_isolation(
      report, &machine, isolator, rerunner, 5, reporter,
      [&] {
        ++concluded;
        return exit_code_for(report, a_config());
      },
      guards);
  EXPECT_EQ(concluded, 1) << "the result is still written";
  EXPECT_EQ(reporter.isolations, 1);
  EXPECT_EQ(code, kExitWrongResult) << "a finding outranks the signal";
  EXPECT_EQ(report.late_signal, std::optional<int>{SIGINT});
  EXPECT_TRUE(report.workers[0].findings[0].isolation.has_value());
  EXPECT_TRUE(report.workers[0].findings[1].isolation.has_value())
      << "the second re-run raised the stop, and its finding was under way";
  EXPECT_EQ(report.workers[0].findings[2].not_isolated,
            "not performed: the re-runs were interrupted by SIGINT");
  const results::RunResult result = to_run_result(report, a_config());
  EXPECT_NE(result.ended_by.words.find("; then the re-runs were interrupted by SIGINT"),
            std::string::npos)
      << result.ended_by.words;
  EXPECT_EQ(result.ended_by.code, results::EndCode::kWorkersGone)
      << "the run itself ended as it did, and the signal is not its cause";
  EXPECT_FALSE(result.ended_by.signal.has_value());
}

TEST(AfterIsolation, ASignalInTheLastMomentOfACleanRunIsTheCodeAndNothingIsRepeated) {
  controller_testing::ModelIsolator isolator;
  StopRaising rerunner;
  Counting reporter;
  controller::RunReport report;
  report.workers = {checked_worker()};
  IsolationGuards guards;
  guards.stop_asked = [] { return std::optional<int>{SIGTERM}; };
  const int code = after_isolation(
      report, nullptr, isolator, rerunner, 5, reporter,
      [&] { return exit_code_for(report, a_config()); }, guards);
  EXPECT_EQ(code, 143);
  EXPECT_EQ(rerunner.asked, 0);
  EXPECT_EQ(reporter.isolations, 0);
}

TEST(AfterIsolation, AMachineAtItsCeilingAtTheEndOfTheRunGetsNoReRuns) {
  const controller_testing::MachineTree tree(controller_testing::MachineShape{4, 64, false});
  const topology::Snapshot machine = tree.accepted();
  controller_testing::ModelIsolator isolator;
  Rerunner rerunner;
  Counting reporter;
  controller::RunReport report = one_wrong_result();
  IsolationGuards guards;
  guards.held_off = "the last temperature reading of the run was too high";
  EXPECT_EQ(after_isolation(
                report, &machine, isolator, rerunner, 5, reporter,
                [&] { return exit_code_for(report, a_config()); }, guards),
            kExitWrongResult);
  EXPECT_EQ(rerunner.asked, 0);
  EXPECT_EQ(reporter.isolations, 1);
  EXPECT_EQ(report.workers[0].findings[0].not_isolated,
            "not performed: the last temperature reading of the run was too high");
}

TEST(AfterIsolation, ARunTheCeilingEndedSaysThatAndNotThatTheMachineWasHot) {
  const controller_testing::MachineTree tree(controller_testing::MachineShape{4, 64, false});
  const topology::Snapshot machine = tree.accepted();
  controller_testing::ModelIsolator isolator;
  Rerunner rerunner;
  Counting reporter;
  controller::RunReport report = one_wrong_result();
  report.temperature_stop = a_stop();
  IsolationGuards guards;
  guards.held_off = "the machine was hot";
  EXPECT_EQ(after_isolation(
                report, &machine, isolator, rerunner, 5, reporter,
                [&] { return exit_code_for(report, a_config()); }, guards),
            kExitWrongResult);
  EXPECT_EQ(rerunner.asked, 0);
  EXPECT_NE(report.workers[0].findings[0].not_isolated.find("temperature ceiling"),
            std::string::npos);
}

TEST(HotAtTheEnd, OnlyAReadingAtOrAboveTheCeilingInTheLastRoundHoldsTheReRunsOff) {
  mocks::MockTimeline timeline;
  telemetry::Metric metric{"thermal.package",
                           telemetry::Unit::kCelsius,
                           telemetry::Kind::kGauge,
                           telemetry::Scope::kPackage,
                           0,
                           std::nullopt,
                           "hwmon:coretemp"};
  const auto series = timeline.add_series(metric);
  ASSERT_TRUE(series.has_value());
  ASSERT_TRUE(timeline.append(series.value(), {1'000, telemetry::Gauge{70.0}}).has_value());
  ASSERT_TRUE(timeline.append(series.value(), {2'000, telemetry::Gauge{91.0}}).has_value());
  config::Config config = a_config();
  controller::RunReport report;
  report.sampling.rounds = 2;
  report.sampling.last_round_ns = 2'000;

  EXPECT_FALSE(hot_at_the_end(timeline, config, report).has_value()) << "no ceiling is set";
  config.limits.max_temperature_c = 90;
  const std::optional<std::string> hot = hot_at_the_end(timeline, config, report);
  ASSERT_TRUE(hot.has_value());
  EXPECT_EQ(*hot,
            "the last temperature reading of the run, thermal.package 0 (hwmon:coretemp) read "
            "91.0 C, at or above the ceiling of 90 C, leaves no room for load the ceiling does "
            "not watch");
  config.limits.max_temperature_c = 92;
  EXPECT_FALSE(hot_at_the_end(timeline, config, report).has_value()) << "below the ceiling";
  report.sampling.last_round_ns = 3'000;  // A round with no reading in it: nothing is known.
  EXPECT_FALSE(hot_at_the_end(timeline, config, report).has_value());
  report.sampling.rounds = 0;
  EXPECT_FALSE(hot_at_the_end(timeline, config, report).has_value()) << "no round was taken";
}

TEST(FinishRun, AWrongResultFollowedByASignalIsNotRepeatedAndKeepsItsCode) {
  for (const int signal : {SIGINT, SIGTERM}) {
    const controller_testing::MachineTree tree(controller_testing::MachineShape{4, 64, false});
    const topology::Snapshot machine = tree.accepted();
    controller_testing::ModelIsolator isolator;
    Rerunner rerunner;
    Counting reporter;
    controller::RunReport report = one_wrong_result();
    report.stop_signal = signal;
    report.stop_forced = signal == SIGTERM;  // the second signal killed the workers at once
    EXPECT_EQ(finish_run(report, a_config(), &machine, isolator, rerunner, 5, reporter),
              kExitWrongResult);
    EXPECT_EQ(rerunner.asked, 0) << "an operator who asked the run to stop gets no new load";
    EXPECT_FALSE(report.workers[0].findings[0].isolation.has_value());
    EXPECT_NE(report.workers[0].findings[0].not_isolated.find("not performed"), std::string::npos);
  }
}

TEST(ToRunResult, OneWorkloadResultPerVerifyingWorkerAndOneWorkerResultPerWorker) {
  controller::RunReport report;
  report.elapsed_ns = 123;
  WorkerReport found = checked_worker();
  found.slot = 1;
  found.termination = "exited with code 0";
  found.findings = {wrong_result(), unrun_check()};
  report.workers = {null_worker(), found};
  const results::RunResult result = to_run_result(report, a_config());
  EXPECT_EQ(result.mode, config::Mode::kStress);
  EXPECT_EQ(result.elapsed_ns, 123);
  ASSERT_EQ(result.workers.size(), 2U);
  EXPECT_FALSE(result.workers[0].cpu.has_value());
  EXPECT_EQ(result.workers[1].slot, 1U);
  EXPECT_EQ(result.workers[1].cpu, 3U);
  EXPECT_EQ(result.workers[1].termination, "exited with code 0");
  ASSERT_EQ(result.workloads.size(), 1U) << "the null workload is not a workload result";
  const results::WorkloadResult& workload = result.workloads[0];
  EXPECT_EQ(workload.descriptor.name, "compression");
  EXPECT_EQ(workload.tally.units_computed, 5U);
  EXPECT_EQ(workload.logical_bytes, 5000U);
  EXPECT_EQ(workload.lock_policy, found.work->lock);
  EXPECT_FALSE(workload.memory_lock.has_value()) << "the worker said nothing";
  ASSERT_EQ(workload.findings.size(), 2U);
  EXPECT_EQ(result.verdict, results::Verdict::kFindings);
  EXPECT_EQ(result.schema_version, results::kSchemaVersion);

  // What the worker's runner said about locking is carried into its workload's result.
  report.workers[1].memory = verification::MemoryLock{
      verification::LockPolicy::kTry, verification::LockOutcome::kFellBack, "refused"};
  const results::RunResult told = to_run_result(report, a_config());
  ASSERT_TRUE(told.workloads[0].memory_lock.has_value());
  EXPECT_EQ(told.workloads[0].memory_lock->detail, "refused");
}

// ---- the codes M2 and M3 each assigned, composed ---------------------------------------------

TEST(ExitCodeComposed, TheCodesAreMainsAndTheOnesM2AddedFollowThem) {
  EXPECT_EQ(kExitUnclean, 3);
  EXPECT_EQ(kExitOutputFailed, 4);
  EXPECT_EQ(kExitFault, 5);
  EXPECT_EQ(kExitWrongResult, kExitFault) << "a wrong result is a fault, the verdict is findings";
  EXPECT_EQ(kExitNotVerified, 6);
  EXPECT_EQ(kExitTemperature, 7);
}

// ---- the temperature ceiling: 5, then 7, then 4, 3, 6 ------------------------------------------

controller::TemperatureStop reached() {
  controller::TemperatureStop stop;
  stop.sensor = "thermal.package 0 (hwmon:coretemp)";
  stop.celsius = 91.0;
  stop.ceiling_c = 90;
  stop.at_ns = 12'345'000'000;
  return stop;
}

TEST(ExitCodeTemperature, ARunTheCeilingEndedIsSevenWhateverElseItsStopCaused) {
  // The stop kills workers that did not finish (3) and cuts the checks short (6): 7 says why.
  EXPECT_EQ(exit_code_for(results::Verdict::kClean, true, true, true), kExitTemperature);
  EXPECT_EQ(exit_code_for(results::Verdict::kIncomplete, true, true, true), kExitTemperature);
  EXPECT_EQ(exit_code_for(results::Verdict::kIncomplete, false, true, true), kExitTemperature);
  EXPECT_EQ(exit_code_for(results::Verdict::kClean, false, false, true), kExitTemperature);
}

TEST(ExitCodeTemperature, OnlyAFaultOutranksIt) {
  for (const bool clean : {true, false}) {
    EXPECT_EQ(exit_code_for(results::Verdict::kFindings, clean, true, true), kExitFault);
    EXPECT_EQ(exit_code_for(results::Verdict::kCorrectedErrors, clean, true, true), kExitFault);
  }
}

TEST(ExitCodeTemperature, AResultThatCannotBeWrittenDoesNotHideIt) {
  EXPECT_EQ(with_output_failure(kExitTemperature), kExitTemperature);
  EXPECT_EQ(with_output_failure(kExitUnclean), kExitOutputFailed);
}

TEST(ExitCodeTemperature, TheReportsStopIsWhatMakesItSeven) {
  controller::RunReport report;
  report.workers = {checked_worker(), checked_worker()};
  EXPECT_EQ(exit_code_for(report, a_config()), 0);
  report.temperature_stop = reached();
  EXPECT_EQ(exit_code_for(report, a_config()), kExitTemperature);
  report.workers[0].findings = {wrong_result()};
  report.workers[0].wrong_results = 1;
  EXPECT_EQ(exit_code_for(report, a_config()), kExitFault) << "a wrong result found on the way";
}

TEST(ToRunResult, EveryWorkersAccountOfItsEndNamesTheCeilingThatEndedTheRun) {
  controller::RunReport report;
  WorkerReport first = null_worker();
  first.termination = "exited with code 0";
  WorkerReport second = null_worker(WorkerFate::kStoppedByController);
  second.slot = 1;
  second.termination = "killed by signal 9";
  report.workers = {first, second};
  EXPECT_EQ(to_run_result(report, a_config()).workers[0].termination, "exited with code 0")
      << "no stop, no words";
  report.temperature_stop = reached();
  const results::RunResult result = to_run_result(report, a_config());
  EXPECT_EQ(result.workers[0].termination,
            "exited with code 0; the run was ended by the temperature ceiling: "
            "thermal.package 0 (hwmon:coretemp) read 91.0 C, at or above the ceiling of 90 C, "
            "12.345 s into the run");
  EXPECT_EQ(result.workers[1].termination.find("killed by signal 9; the run was ended by"), 0U);
}

// ---- a signal: 5, 7, 4, then 130 or 143, then 3, 6 ---------------------------------------------

TEST(ExitCodeSignal, ARunASignalStoppedIsTheShellsCodeForThatSignal) {
  EXPECT_EQ(kExitSignalBase, 128);
  EXPECT_EQ(exit_code_for(results::Verdict::kClean, true, true, false, SIGINT), 130);
  EXPECT_EQ(exit_code_for(results::Verdict::kClean, true, true, false, SIGTERM), 143);
}

TEST(ExitCodeSignal, ItExplainsTheWorkersItHadToKillAndTheChecksItCutShort) {
  for (const int signal : {SIGINT, SIGTERM}) {
    EXPECT_EQ(exit_code_for(results::Verdict::kIncomplete, false, true, false, signal),
              kExitSignalBase + signal);
    EXPECT_EQ(exit_code_for(results::Verdict::kIncomplete, true, true, false, signal),
              kExitSignalBase + signal);
    EXPECT_EQ(exit_code_for(results::Verdict::kClean, false, false, false, signal),
              kExitSignalBase + signal);
  }
}

TEST(ExitCodeSignal, AFaultAndTheCeilingOutrankItAndNothingElseDoes) {
  for (const bool clean : {true, false}) {
    EXPECT_EQ(exit_code_for(results::Verdict::kFindings, clean, true, false, SIGINT), kExitFault);
    EXPECT_EQ(exit_code_for(results::Verdict::kCorrectedErrors, clean, true, true, SIGINT),
              kExitFault);
    EXPECT_EQ(exit_code_for(results::Verdict::kClean, clean, true, true, SIGINT), kExitTemperature);
  }
}

TEST(ExitCodeSignal, AResultThatCannotBeWrittenOutranksItButNotAFaultOrTheCeiling) {
  EXPECT_EQ(with_output_failure(kExitSignalBase + SIGINT), kExitOutputFailed);
  EXPECT_EQ(with_output_failure(kExitSignalBase + SIGTERM), kExitOutputFailed);
  EXPECT_EQ(with_output_failure(kExitFault), kExitFault);
  EXPECT_EQ(with_output_failure(kExitTemperature), kExitTemperature);
}

TEST(ExitCodeSignal, TheReportsSignalIsWhatMakesIt) {
  controller::RunReport report;
  report.workers = {checked_worker(), checked_worker()};
  EXPECT_EQ(exit_code_for(report, a_config()), 0);
  report.stop_signal = SIGINT;
  EXPECT_EQ(exit_code_for(report, a_config()), 130);
  report.stop_signal = SIGTERM;
  EXPECT_EQ(exit_code_for(report, a_config()), 143);
  report.temperature_stop = reached();
  EXPECT_EQ(exit_code_for(report, a_config()), kExitTemperature);
  report.temperature_stop.reset();
  report.workers[0].findings = {wrong_result()};
  report.workers[0].wrong_results = 1;
  EXPECT_EQ(exit_code_for(report, a_config()), kExitFault) << "a wrong result found on the way";
}

TEST(ToRunResult, EveryWorkersAccountOfItsEndNamesTheSignalThatStoppedTheRun) {
  controller::RunReport report;
  WorkerReport first = null_worker();
  first.termination = "exited with code 0";
  report.workers = {first};
  report.stop_signal = SIGINT;
  EXPECT_EQ(to_run_result(report, a_config()).workers[0].termination,
            "exited with code 0; the run was stopped by SIGINT");
  report.stop_forced = true;
  EXPECT_EQ(to_run_result(report, a_config()).workers[0].termination,
            "exited with code 0; the run was stopped by SIGINT; a later signal killed the "
            "workers at once");
}

// ---- why the run ended: schema 4 ----------------------------------------------------------------

TEST(EndedBy, ARunThatReachedItsDeadlineSaysSoAndTheDurationItWasAskedFor) {
  config::Config config = a_config();
  config.run.duration = std::chrono::milliseconds{60'000};
  controller::RunReport report;
  report.deadline_at_ns = 60'000'000'000;
  const results::RunResult result = to_run_result(report, config);
  EXPECT_EQ(result.requested_duration_ns, 60'000'000'000);
  EXPECT_EQ(result.ended_by.code, results::EndCode::kDeadline);
  EXPECT_EQ(result.ended_by.words, "the deadline");
  EXPECT_FALSE(result.ended_by.at_ns.has_value());
  EXPECT_FALSE(result.ended_by.signal.has_value());
  EXPECT_FALSE(result.ended_by.forced);
}

TEST(EndedBy, ASignalIsTheReasonWithItsNumberAndWhenItCame) {
  controller::RunReport report;
  report.deadline_at_ns.reset();
  report.stop_signal = SIGTERM;
  report.stop_signal_at_ns = 3'200'000'000;
  results::EndedBy ended = ended_by_of(report);
  EXPECT_EQ(ended.code, results::EndCode::kSignal);
  EXPECT_EQ(ended.signal, std::optional<std::uint32_t>{SIGTERM});
  EXPECT_EQ(ended.at_ns, std::optional<std::int64_t>{3'200'000'000});
  EXPECT_EQ(ended.words, "SIGTERM, 3.200 s into the run");
  report.stop_forced = true;
  ended = ended_by_of(report);
  EXPECT_TRUE(ended.forced);
  EXPECT_EQ(ended.words,
            "SIGTERM, 3.200 s into the run; a later signal killed the workers at once");
  report.stop_signal_at_ns.reset();
  report.elapsed_ns = 4'000'000'000;
  EXPECT_EQ(ended_by_of(report).at_ns, std::optional<std::int64_t>{4'000'000'000})
      << "a report that did not record the time of the signal says the end of the run";
}

TEST(EndedBy, TheCeilingIsTheReasonWithWhatReadWhat) {
  controller::RunReport report;
  report.temperature_stop = reached();
  results::EndedBy ended = ended_by_of(report);
  EXPECT_EQ(ended.code, results::EndCode::kTemperatureCeiling);
  EXPECT_EQ(ended.sensor, std::optional<std::string>{"thermal.package 0 (hwmon:coretemp)"});
  EXPECT_EQ(ended.celsius, std::optional<double>{91.0});
  EXPECT_EQ(ended.ceiling_c, std::optional<std::int64_t>{90});
  EXPECT_EQ(ended.at_ns, std::optional<std::int64_t>{12'345'000'000});
  EXPECT_FALSE(ended.blind_ns.has_value());
  EXPECT_EQ(ended.words,
            "the temperature ceiling: thermal.package 0 (hwmon:coretemp) read 91.0 C, at or above "
            "the ceiling of 90 C, 12.345 s into the run");

  controller::TemperatureStop blind;
  blind.cause = controller::StopCause::kUnwatched;
  blind.ceiling_c = 90;
  blind.at_ns = 7'000'000'000;
  blind.blind_ns = 5'000'000'000;
  blind.detail = "every sensor is gone";
  report.temperature_stop = blind;
  ended = ended_by_of(report);
  EXPECT_EQ(ended.code, results::EndCode::kTemperatureUnwatched);
  EXPECT_FALSE(ended.sensor.has_value());
  EXPECT_FALSE(ended.celsius.has_value());
  EXPECT_EQ(ended.blind_ns, std::optional<std::int64_t>{5'000'000'000});
  EXPECT_EQ(ended.ceiling_c, std::optional<std::int64_t>{90});
}

TEST(EndedBy, ARunWhoseWorkersAllLeftBeforeTheDeadlineSaysSo) {
  controller::RunReport report;
  report.elapsed_ns = 3'100'000'000;
  const results::EndedBy ended = ended_by_of(report);
  EXPECT_EQ(ended.code, results::EndCode::kWorkersGone);
  EXPECT_EQ(ended.at_ns, std::optional<std::int64_t>{3'100'000'000});
  EXPECT_EQ(ended.words, "every worker had left, 3.100 s into the run");
}

TEST(EndedBy, WhenSeveralCausesCameTheFirstInTimeIsTheCodeAndTheOthersAreInTheWords) {
  controller::RunReport report;
  report.temperature_stop = reached();  // at 12.345 s
  report.stop_signal = SIGINT;
  report.stop_signal_at_ns = 14'000'000'000;
  results::EndedBy ended = ended_by_of(report);
  EXPECT_EQ(ended.code, results::EndCode::kTemperatureCeiling);
  EXPECT_NE(ended.words.find("; then also SIGINT, 14.000 s into the run"), std::string::npos)
      << ended.words;
  EXPECT_FALSE(ended.signal.has_value()) << "the members describe the code's cause only";

  report.stop_signal_at_ns = 2'000'000'000;
  ended = ended_by_of(report);
  EXPECT_EQ(ended.code, results::EndCode::kSignal);
  EXPECT_EQ(ended.words.find("SIGINT, 2.000 s into the run; then also the temperature ceiling: "),
            0U)
      << ended.words;

  report.stop_signal_at_ns = 12'345'000'000;
  EXPECT_EQ(ended_by_of(report).code, results::EndCode::kTemperatureCeiling)
      << "at the same instant the ceiling, as the exit code ranks it";
  report.deadline_at_ns = 12'345'000'000;
  EXPECT_EQ(ended_by_of(report).code, results::EndCode::kTemperatureCeiling);

  report.temperature_stop.reset();
  report.stop_signal_at_ns = 60'000'000'000;
  report.deadline_at_ns = 60'000'000'000;
  EXPECT_EQ(ended_by_of(report).code, results::EndCode::kSignal)
      << "a signal outranks the deadline";
  report.deadline_at_ns = 59'000'000'000;
  ended = ended_by_of(report);
  EXPECT_EQ(ended.code, results::EndCode::kDeadline);
  EXPECT_EQ(ended.words, "the deadline; then also SIGINT, 60.000 s into the run");
}

TEST(EndedBy, TheVerdictAndTheExitCodeAreWhatTheyWereWhateverEndedTheRun) {
  controller::RunReport report;
  report.workers = {checked_worker()};
  const results::RunResult before = to_run_result(report, a_config());
  report.stop_signal = SIGINT;
  report.stop_signal_at_ns = 1'000'000'000;
  EXPECT_EQ(to_run_result(report, a_config()).verdict, before.verdict);
  EXPECT_EQ(exit_code_for(report, a_config()), 130);
}

TEST(EndedBy, TheTimesOfTheDeadlineAndTheSignalAreWhatMakeTwoReportsDiffer) {
  controller::RunReport first;
  controller::RunReport second;
  EXPECT_EQ(first, second);
  second.stop_signal_at_ns = 1;
  EXPECT_NE(first, second);
  second.stop_signal_at_ns.reset();
  second.deadline_at_ns.reset();
  second.late_signal = 1;
  EXPECT_NE(first, second);
  second.late_signal.reset();
  second.deadline_at_ns = 1;
  EXPECT_NE(first, second);
}

TEST(EndedBy, OnlyAStopThatCutTheRunShortIsEndedEarly) {
  controller::RunReport report;
  EXPECT_FALSE(ended_early(report)) << "workers that all left are no stop to explain";
  report.deadline_at_ns = 1;
  EXPECT_FALSE(ended_early(report));
  report.stop_signal = SIGINT;
  EXPECT_TRUE(ended_early(report));
  report.stop_signal.reset();
  report.temperature_stop = reached();
  EXPECT_TRUE(ended_early(report));
}

TEST(ExitCodeComposed, AFaultOutranksAWorkerThatDidNotCompleteAndAnIncompleteVerdict) {
  for (const bool clean : {true, false}) {
    for (const bool verified : {true, false}) {
      EXPECT_EQ(exit_code_for(results::Verdict::kFindings, clean, verified), kExitFault);
      EXPECT_EQ(exit_code_for(results::Verdict::kCorrectedErrors, clean, verified), kExitFault);
    }
  }
}

TEST(ExitCodeComposed, AWorkerThatDidNotCompleteOutranksACheckThatWasNotMade) {
  EXPECT_EQ(exit_code_for(results::Verdict::kIncomplete, false, true), kExitUnclean);
  EXPECT_EQ(exit_code_for(results::Verdict::kClean, false, true), kExitUnclean);
  EXPECT_EQ(exit_code_for(results::Verdict::kIncomplete, true, true), kExitNotVerified);
}

TEST(ExitCodeComposed, WithNothingToVerifyAnIncompleteVerdictIsWhatSuchARunAlwaysHas) {
  EXPECT_EQ(exit_code_for(results::Verdict::kIncomplete, true), 0);
  EXPECT_EQ(exit_code_for(results::Verdict::kIncomplete, true, false), 0);
  EXPECT_EQ(exit_code_for(results::Verdict::kIncomplete, false), kExitUnclean);
  EXPECT_EQ(exit_code_for(results::Verdict::kClean, true, true), 0);
}

TEST(ExitCodeComposed, AResultThatCannotBeWrittenIsFourUnlessAFaultIsTheNews) {
  EXPECT_EQ(with_output_failure(0), kExitOutputFailed);
  EXPECT_EQ(with_output_failure(kExitUnclean), kExitOutputFailed);
  EXPECT_EQ(with_output_failure(kExitNotVerified), kExitOutputFailed);
  EXPECT_EQ(with_output_failure(kExitFault), kExitFault);
}

TEST(ExitCodeComposed, ARunHasAVerifiedWorkerWhenAnyWorkerRanOne) {
  controller::RunReport none;
  none.workers = {null_worker()};
  EXPECT_FALSE(has_verified_worker(none));
  controller::RunReport some;
  some.workers = {null_worker(), checked_worker()};
  EXPECT_TRUE(has_verified_worker(some));
}

}  // namespace
}  // namespace loadforge::cli
