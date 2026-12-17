// SPDX-License-Identifier: GPL-3.0-or-later
#include "controller/isolate.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

#include "controller/report.hpp"
#include "controller/rerun.hpp"
#include "controller/stop_signals.hpp"
#include "topology/snapshot.hpp"
#include "verification/isolation.hpp"
#include "verification/isolation/placement.hpp"
#include "verification/record.hpp"

namespace loadforge::controller {

namespace {

/// Whether a signal asked for the end: looked for until one is found, and kept.
bool interrupted(RunReport& report, const StopAsked& stop_asked) {
  if (!report.late_signal.has_value() && stop_asked) {
    report.late_signal = stop_asked();
  }
  return report.late_signal.has_value();
}

}  // namespace

IsolationSummary isolate_findings(RunReport& report, const topology::Snapshot* machine,
                                  verification::Isolator& isolator, ChildAwareRerunner& rerunner,
                                  std::size_t limit, const StopAsked& stop_asked) {
  IsolationSummary summary;
  for (WorkerReport& worker : report.workers) {
    if (!worker.work.has_value()) {
      continue;
    }
    const WorkerWork work = *worker.work;
    rerunner.use(work);
    std::size_t isolated_here = 0;
    for (FindingReport& finding : worker.findings) {
      const std::optional<verification::WrongResult> wrong =
          verification::as_wrong_result(finding.record);
      if (!wrong.has_value()) {
        finding.not_isolated = "a check that was not made: there is no wrong result to repeat";
        continue;
      }
      if (isolated_here >= limit) {
        finding.not_isolated = "past the limit of " + std::to_string(limit) + " isolations";
        continue;
      }
      const std::optional<std::uint32_t> cpu =
          verification::provenance_of(finding.record).logical_cpu;
      if (!cpu.has_value()) {
        finding.not_isolated =
            "the worker ran on several CPUs, so the record names none to repeat it on";
        continue;
      }
      if (machine == nullptr) {
        finding.not_isolated = "no topology snapshot to name another core from";
        continue;
      }
      if (interrupted(report, stop_asked)) {
        finding.not_isolated = "not performed: the re-runs were interrupted by ";
        finding.not_isolated += signal_name(report.late_signal.value_or(0));
        continue;
      }
      const verification::Placement placement =
          verification::isolation::placement_for(*machine, *cpu, work.threads);
      finding.isolation = isolator.isolate(*wrong, placement, rerunner);
      ++isolated_here;
      ++summary.isolated;
      if (const auto child = rerunner.child_exit_code(); child.has_value()) {
        summary.child_exit_code = child;
        return summary;
      }
    }
  }
  return summary;
}

}  // namespace loadforge::controller
