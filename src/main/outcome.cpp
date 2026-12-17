// SPDX-License-Identifier: GPL-3.0-or-later
#include "main/outcome.hpp"

#include <algorithm>
#include <functional>
#include <string>
#include <utility>

#include "config/config.hpp"
#include "controller/report.hpp"
#include "controller/results/aggregate.hpp"
#include "controller/results/result.hpp"
#include "verification/record.hpp"

namespace loadforge::cli {

results::RunResult to_run_result(const controller::RunReport& report,
                                 const config::Config& config) {
  results::RunResult result;
  result.mode = config.run.mode;
  result.elapsed_ns = report.elapsed_ns;
  for (const controller::WorkerReport& worker : report.workers) {
    results::WorkerResult entry;
    entry.slot = worker.slot;
    entry.fate = worker.fate;
    if (worker.work.has_value()) {
      entry.cpu = worker.work->cpu;
    }
    entry.termination = worker.termination;
    if (report.temperature_stop.has_value()) {
      // The result schema has no field for why a run ended, so the worker's own
      // account says it: each was stopped because the ceiling ended the run.
      entry.termination += "; the run was ended by the temperature ceiling: ";
      entry.termination += controller::describe(*report.temperature_stop);
    }
    if (report.stop_signal.has_value()) {
      // As for the ceiling: the result schema has no field for why a run ended.
      entry.termination += "; the run was " + controller::describe_stop_signal(report);
    }
    result.workers.push_back(std::move(entry));
    if (!worker.work.has_value()) {
      continue;
    }
    results::WorkloadResult workload;
    workload.descriptor = worker.work->descriptor;
    workload.isa = worker.work->isa;
    workload.decomposition = worker.work->decomposition;
    workload.duty = worker.work->duty;
    workload.tally = worker.tally;
    workload.lock_policy = worker.work->lock;
    workload.memory_lock = worker.memory;
    workload.logical_bytes =
        results::logical_bytes(worker.tally.units_computed, worker.work->logical_bytes);
    for (const controller::FindingReport& finding : worker.findings) {
      results::Finding kept;
      kept.record = finding.record;
      kept.isolation = finding.isolation;
      workload.findings.push_back(std::move(kept));
    }
    result.workloads.push_back(std::move(workload));
  }
  results::seal(result);
  return result;
}

int exit_code_for(results::Verdict verdict, bool workers_clean, bool verified,
                  bool temperature_stopped, int stop_signal) noexcept {
  if (verdict == results::Verdict::kFindings || verdict == results::Verdict::kCorrectedErrors) {
    return kExitFault;
  }
  if (temperature_stopped) {
    return kExitTemperature;
  }
  if (stop_signal != 0) {
    return kExitSignalBase + stop_signal;
  }
  if (!workers_clean) {
    return kExitUnclean;
  }
  return verified && verdict == results::Verdict::kIncomplete ? kExitNotVerified : 0;
}

bool has_verified_worker(const controller::RunReport& report) noexcept {
  return std::ranges::any_of(report.workers, [](const controller::WorkerReport& worker) {
    return worker.work.has_value();
  });
}

int with_output_failure(int code) noexcept {
  return code == kExitFault || code == kExitTemperature ? code : kExitOutputFailed;
}

int exit_code_for(const controller::RunReport& report, const config::Config& config) {
  const bool verified = has_verified_worker(report);
  results::Verdict verdict = results::Verdict::kClean;
  if (verified) {
    verdict = to_run_result(report, config).verdict;
  }
  return exit_code_for(verdict, controller::all_clean(report), verified,
                       report.temperature_stop.has_value(), report.stop_signal.value_or(0));
}

bool ended_early(const controller::RunReport& report) noexcept {
  return report.temperature_stop.has_value() || report.stop_signal.has_value();
}

void skip_isolation(controller::RunReport& report) {
  std::string reason = "not performed: ";
  if (report.temperature_stop.has_value()) {
    reason +=
        "the run was ended by the temperature ceiling, and a re-run would start load the "
        "ceiling does not watch";
  } else {
    const std::string how = controller::describe_stop_signal(report);
    reason += "the run was ";
    reason += how;
    reason += ", and a re-run would start load nobody asked for";
  }
  for (controller::WorkerReport& worker : report.workers) {
    for (controller::FindingReport& finding : worker.findings) {
      if (verification::is_wrong_result(finding.record)) {
        finding.not_isolated = reason;
      }
    }
  }
}

int after_isolation(controller::RunReport& report, const topology::Snapshot* machine,
                    verification::Isolator& isolator, controller::ChildAwareRerunner& rerunner,
                    std::size_t limit, controller::Reporter& reporter,
                    const std::function<int()>& conclude) {
  if (controller::wrong_result_count(report) != 0 && ended_early(report)) {
    // The re-runs start fresh load, in processes the controller's watch of the
    // temperature and its handling of a signal do not reach: after a run the
    // ceiling ended, or that an operator asked to stop, that is load nobody
    // asked for. The findings stay as they are, with the reason.
    skip_isolation(report);
    reporter.isolation_finished(report);
  } else if (controller::wrong_result_count(report) != 0) {
    const controller::IsolationSummary isolated =
        controller::isolate_findings(report, machine, isolator, rerunner, limit);
    if (isolated.child_exit_code.has_value()) {
      return *isolated.child_exit_code;
    }
    reporter.isolation_finished(report);
  }
  return conclude();
}

int finish_run(controller::RunReport& report, const config::Config& config,
               const topology::Snapshot* machine, verification::Isolator& isolator,
               controller::ChildAwareRerunner& rerunner, std::size_t limit,
               controller::Reporter& reporter) {
  return after_isolation(report, machine, isolator, rerunner, limit, reporter,
                         [&report, &config] { return exit_code_for(report, config); });
}

}  // namespace loadforge::cli
