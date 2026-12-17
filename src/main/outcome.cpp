// SPDX-License-Identifier: GPL-3.0-or-later
#include "main/outcome.hpp"

#include <algorithm>
#include <functional>
#include <iomanip>
#include <limits>
#include <sstream>
#include <string>
#include <utility>

#include "config/config.hpp"
#include "controller/report.hpp"
#include "controller/results/aggregate.hpp"
#include "controller/results/result.hpp"
#include "controller/stop_signals.hpp"
#include "controller/temperature.hpp"
#include "verification/record.hpp"

namespace loadforge::cli {

namespace {

constexpr std::int64_t kNanosecondsPerMillisecond = 1'000'000;

std::string seconds_into_the_run(std::int64_t nanoseconds) {
  std::ostringstream text;
  text << std::fixed << std::setprecision(3) << static_cast<double>(nanoseconds) / 1e9
       << " s into the run";
  return text.str();
}

/// How the signal and the deadline read in the words of a run; the ceiling's
/// own sentence is controller::describe(TemperatureStop).
std::string signal_words(const controller::RunReport& report) {
  std::string text{controller::signal_name(report.stop_signal.value_or(0))};
  if (report.stop_signal_at_ns.has_value()) {
    text += ", ";
    text += seconds_into_the_run(*report.stop_signal_at_ns);
  }
  if (report.stop_forced) {
    text += "; a later signal killed the workers at once";
  }
  return text;
}

std::string ceiling_words(const controller::TemperatureStop& stop) {
  std::string text = "the temperature ceiling: ";
  text += controller::describe(stop);
  return text;
}

/// The cause that came first, by when it was seen. A tie goes to the cause the
/// exit code ranks higher: the ceiling, then the signal, then the deadline.
results::EndCode first_cause(const controller::RunReport& report) {
  results::EndCode code = results::EndCode::kWorkersGone;
  std::int64_t first = 0;
  const auto consider = [&](results::EndCode candidate, std::int64_t at_ns) {
    if (code == results::EndCode::kWorkersGone || at_ns < first) {
      code = candidate;
      first = at_ns;
    }
  };
  if (report.temperature_stop.has_value()) {
    const controller::TemperatureStop& stop = *report.temperature_stop;
    consider(stop.cause == controller::StopCause::kReached
                 ? results::EndCode::kTemperatureCeiling
                 : results::EndCode::kTemperatureUnwatched,
             stop.at_ns);
  }
  if (report.stop_signal.has_value()) {
    consider(results::EndCode::kSignal, report.stop_signal_at_ns.value_or(report.elapsed_ns));
  }
  if (report.deadline_at_ns.has_value()) {
    consider(results::EndCode::kDeadline, *report.deadline_at_ns);
  }
  return code;
}

}  // namespace

results::EndedBy ended_by_of(const controller::RunReport& report) {
  results::EndedBy ended;
  ended.code = first_cause(report);
  ended.forced = report.stop_forced;
  // What followed the first cause is told in the words and in nothing else.
  std::string later;
  if (report.temperature_stop.has_value()) {
    const controller::TemperatureStop& stop = *report.temperature_stop;
    if (ended.code == results::EndCode::kTemperatureCeiling) {
      ended.sensor = stop.sensor;
      ended.celsius = stop.celsius;
    } else if (ended.code == results::EndCode::kTemperatureUnwatched) {
      ended.blind_ns = stop.blind_ns;
    } else {
      later += "; then also ";
      later += ceiling_words(stop);
    }
    if (ended.code == results::EndCode::kTemperatureCeiling ||
        ended.code == results::EndCode::kTemperatureUnwatched) {
      ended.at_ns = stop.at_ns;
      ended.ceiling_c = stop.ceiling_c;
      ended.words = ceiling_words(stop);
    }
  }
  if (ended.code == results::EndCode::kSignal) {
    ended.signal = static_cast<std::uint32_t>(report.stop_signal.value_or(0));
    ended.at_ns = report.stop_signal_at_ns.value_or(report.elapsed_ns);
    ended.words = signal_words(report);
  } else if (report.stop_signal.has_value()) {
    later += "; then also ";
    later += signal_words(report);
  }
  if (ended.code == results::EndCode::kWorkersGone) {
    ended.at_ns = report.elapsed_ns;
    ended.words = "every worker had left, " + seconds_into_the_run(report.elapsed_ns);
  }
  if (report.late_signal.has_value()) {
    later += "; then the re-runs were interrupted by ";
    later += controller::signal_name(*report.late_signal);
  }
  ended.words += later;
  return ended;
}

results::RunResult to_run_result(const controller::RunReport& report,
                                 const config::Config& config) {
  results::RunResult result;
  result.mode = config.run.mode;
  result.elapsed_ns = report.elapsed_ns;
  result.requested_duration_ns = config.run.duration.count() * kNanosecondsPerMillisecond;
  result.ended_by = ended_by_of(report);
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
                       report.temperature_stop.has_value(), controller::signal_asked(report));
}

bool ended_early(const controller::RunReport& report) noexcept {
  return report.temperature_stop.has_value() || report.stop_signal.has_value();
}

void mark_not_isolated(controller::RunReport& report, const std::string& reason) {
  for (controller::WorkerReport& worker : report.workers) {
    for (controller::FindingReport& finding : worker.findings) {
      if (verification::is_wrong_result(finding.record)) {
        finding.not_isolated = reason;
      }
    }
  }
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
  mark_not_isolated(report, reason);
}

std::optional<std::string> hot_at_the_end(const telemetry::TimelineView& timeline,
                                          const config::Config& config,
                                          const controller::RunReport& report) {
  if (!config.limits.max_temperature_c.has_value() || report.sampling.rounds == 0) {
    return std::nullopt;
  }
  // The watch reads the round it is given as its baseline: the run's last one, taken
  // after the workers were gone, is the latest look at the machine there is.
  // The allowance for sensors that cannot be read is endless: a reading that is not there is not a
  // hot one.
  const controller::TemperatureWatch watch(timeline, *config.limits.max_temperature_c,
                                           std::numeric_limits<std::int64_t>::max(),
                                           report.sampling.last_round_ns);
  const std::optional<controller::TemperatureStop>& hot = watch.hot_at_start();
  if (!hot.has_value()) {
    return std::nullopt;  // With no allowance for unreadable sensors, only a reading can be hot.
  }
  std::string text = "the last temperature reading of the run, ";
  text += controller::describe_reading(*hot);
  text += ", leaves no room for load the ceiling does not watch";
  return text;
}

int after_isolation(controller::RunReport& report, const topology::Snapshot* machine,
                    verification::Isolator& isolator, controller::ChildAwareRerunner& rerunner,
                    std::size_t limit, controller::Reporter& reporter,
                    const std::function<int()>& conclude, const IsolationGuards& guards) {
  if (guards.stop_asked) {
    // A signal that came in the last moment of the run, after its last look.
    report.late_signal = guards.stop_asked();
  }
  if (controller::wrong_result_count(report) != 0 && guards.held_off.has_value() &&
      !ended_early(report)) {
    mark_not_isolated(report, "not performed: " + *guards.held_off);
    reporter.isolation_finished(report);
  } else if (controller::wrong_result_count(report) != 0 && ended_early(report)) {
    // The re-runs start fresh load, in processes the controller's watch of the
    // temperature and its handling of a signal do not reach: after a run the
    // ceiling ended, or that an operator asked to stop, that is load nobody
    // asked for. The findings stay as they are, with the reason.
    skip_isolation(report);
    reporter.isolation_finished(report);
  } else if (controller::wrong_result_count(report) != 0) {
    const controller::IsolationSummary isolated =
        controller::isolate_findings(report, machine, isolator, rerunner, limit, guards.stop_asked);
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
