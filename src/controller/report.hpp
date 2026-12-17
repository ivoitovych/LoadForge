// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LOADFORGE_CONTROLLER_REPORT_HPP
#define LOADFORGE_CONTROLLER_REPORT_HPP

#include <sys/types.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "config/config.hpp"
#include "controller/safety.hpp"
#include "controller/supervision.hpp"
#include "controller/temperature.hpp"
#include "core/duration.hpp"
#include "primitives/simd/dispatch.hpp"
#include "verification/isolation.hpp"
#include "verification/record.hpp"
#include "verification/runner.hpp"
#include "workloads/workload.hpp"

namespace loadforge::controller {

/// What a run is about to do, for the banner.
struct RunPlan {
  config::Mode mode = config::Mode::kStress;
  core::Duration duration{0};
  std::size_t workers = 0;
  std::string executable;
  std::vector<LimitStatus> limits;
  /// The machine as the snapshot taken before the first fork describes it
  /// (topology::describe), or a statement that no snapshot was offered.
  std::string topology;
  /// One clause per worker: what it runs, where, on which path (plan.hpp).
  /// A worker that runs the null workload says so.
  std::vector<std::string> workloads;
  /// The floating-point state asserted at startup, and the ISA paths chosen,
  /// in words; empty when the run asserts none (M1).
  std::string environment;
  /// The capability report (telemetry/capability), as the console prints it;
  /// empty when no source was offered.
  std::string capabilities;

  [[nodiscard]] friend bool operator==(const RunPlan&, const RunPlan&) = default;
};

/// What a worker was told to run, as the report keeps it: the workload's own
/// description of itself, and the choices the controller made for it. What
/// the results need to name the workload, and what isolation needs to place a
/// re-run.
struct WorkerWork {
  workloads::Descriptor descriptor;
  simd::IsaPath isa = simd::IsaPath::kScalar;
  std::uint32_t decomposition = 0;
  verification::DutyCycle duty;
  std::uint64_t logical_bytes = 0;  ///< Per unit (Plan::logical_bytes).
  std::uint32_t threads = 0;
  std::optional<std::uint32_t> cpu;  ///< Set when the worker was placed on one CPU.
  std::uint64_t seed = 0;
  std::uint64_t footprint_bytes = 0;
  std::uint32_t line_bytes = 0;
  verification::LockPolicy lock = verification::LockPolicy::kRequire;
};

[[nodiscard]] bool operator==(const WorkerWork& lhs, const WorkerWork& rhs);

/// A record a worker sent, as the controller holds it: the record, and what
/// fault isolation made of it. A record that is not a wrong result is never
/// isolated (isolation.hpp), and says so here.
struct FindingReport {
  verification::ErrorRecord record;
  std::optional<verification::IsolationReport> isolation;
  /// Why there is no isolation: "not a wrong result", "ran on several CPUs",
  /// "over the limit". Empty while isolation is still to be done or was done.
  std::string not_isolated;
};

[[nodiscard]] bool operator==(const FindingReport& lhs, const FindingReport& rhs);

/// What became of the controller's messages to one worker (worker/control.hpp).
///
///   sent            written to the worker's control pipe.
///   done            acknowledged kDone.
///   refused         acknowledged kRefused; each is also a line in the worker's
///                   records, with the worker's reason.
///   unacknowledged  still unanswered when the worker was gone: a worker that
///                   died with a message unread. Not a Stop: a worker usually
///                   ends by its own duration before it reads the controller's,
///                   and its exit is the answer.
///   dropped         not sent, because the worker had too many unanswered
///                   already (a worker that does not read its pipe). Only that:
///                   a command written to a pipe already closed (EPIPE) is a
///                   worker gone, whose exit is the answer, and is in no count;
///                   the console line says "dropped (too many unanswered)" so
///                   it does not read as every command not sent.
struct CommandReport {
  std::uint64_t sent = 0;
  std::uint64_t done = 0;
  std::uint64_t refused = 0;
  std::uint64_t unacknowledged = 0;
  std::uint64_t dropped = 0;

  /// Defined once, in orchestration.cpp (docs/JOURNAL.md section 1.22).
  friend bool operator==(const CommandReport& lhs, const CommandReport& rhs) noexcept;
};

[[nodiscard]] std::string describe(const CommandReport& commands);

/// One worker's story, as the controller will tell it.
struct WorkerReport {
  std::size_t slot = 0;
  pid_t pid = 0;
  WorkerFate fate = WorkerFate::kUnrecognised;
  std::string termination;  ///< ExitStatus::describe(): the raw fact behind the fate.
  std::string stop;         ///< How far the controller got in stopping it.
  std::uint64_t progress = 0;
  std::vector<std::string> records;  ///< What it sent, one line each, in order.
  /// What a verifying worker did: its last tally, cumulative (worker/frames.hpp),
  /// and whether it ever sent one. A worker that sent none has an empty tally
  /// that says nothing about what it checked.
  verification::Tally tally{};
  bool tally_seen = false;
  /// What its runner said it did about locking the working set (worker/frames.hpp,
  /// frame 18), once it said it; absent when it never did (it did not get so far).
  // NOLINTNEXTLINE(readability-redundant-member-init)
  std::optional<verification::MemoryLock> memory{};
  /// What this worker ran, when it ran a real workload.
  // The braces are not redundant to the compiler that checks them: a member
  // with none is a missing initializer to every aggregate initialisation that
  // names the members before it (-Wmissing-field-initializers).
  // NOLINTNEXTLINE(readability-redundant-member-init)
  std::optional<WorkerWork> work{};
  /// Every error record it sent, in order, up to kMaxFindingsKept; the counts
  /// below continue past that.
  // NOLINTNEXTLINE(readability-redundant-member-init)
  std::vector<FindingReport> findings{};
  std::uint64_t wrong_results = 0;
  std::uint64_t not_performed = 0;
  std::uint64_t findings_dropped = 0;
  /// What became of the messages the controller sent it.
  // NOLINTNEXTLINE(readability-redundant-member-init)
  CommandReport commands{};

  [[nodiscard]] friend bool operator==(const WorkerReport&, const WorkerReport&) = default;
};

/// The most error records the controller keeps for one worker. A machine with
/// a persistent fault makes one per unit, for as long as it runs; the counts
/// are exact and the first of them are kept.
inline constexpr std::size_t kMaxFindingsKept = 256;

/// The whole run.
///
/// `worker_exit_code` is set in exactly one situation: this process is a
/// forked child whose exec failed, and it must exit with that code at once
/// rather than carry on as a second controller. The caller returns it from
/// main; the child is single-threaded and the streams were flushed before
/// the fork, so an ordinary exit is safe and, unlike _exit, measurable.
/// When a worker was reaped, on the timeline's clock: the telemetry before this
/// instant is what the worker's death leaves behind.
struct Reap {
  std::size_t slot = 0;
  std::int64_t at_ns = 0;

  /// Defined once, in orchestration.cpp: a defaulted comparison in a header is
  /// counted once per translation unit that uses it, and the gate reads the
  /// copies the linker discarded as uncovered (docs/JOURNAL.md §1.22).
  friend bool operator==(const Reap& lhs, const Reap& rhs) noexcept;
};

/// What the sampler did during the run (PLAN F17: the observer is measured).
///
///   enabled          a sampler was offered.
///   interval_ns      the interval between rounds the controller kept to.
///   rounds, points   rounds taken and points they appended to the timeline.
///   cost_ns          the time the rounds took, summed: what the observer cost.
///   first_round_ns, last_round_ns   CLOCK_MONOTONIC (the heartbeat clock, and
///                    the timeline's), of the first round -- taken before the
///                    first fork, so a counter has its baseline before any
///                    worker can move it -- and of the last, taken after the
///                    last reap.
///   reaps            every worker's reap time, in the order they were reaped.
///   fault            the first thing the telemetry could not do (a timeline
///                    at capacity, a phase refused); sampling stops at a
///                    refused round, and the run does not.
struct SamplingReport {
  bool enabled = false;
  std::int64_t interval_ns = 0;
  std::uint64_t rounds = 0;
  std::uint64_t points = 0;
  std::int64_t cost_ns = 0;
  std::int64_t first_round_ns = 0;
  std::int64_t last_round_ns = 0;
  std::vector<Reap> reaps;
  std::optional<std::string> fault;

  friend bool operator==(const SamplingReport& lhs, const SamplingReport& rhs) noexcept;
};

/// What the crash journal did during the run (controller/journal/journal.hpp).
///
///   enabled   a writer was offered.
///   entries   entries appended and synced.
///   fault     the first thing the journal could not do; journaling stops at a
///             refused append or sync, and the run does not.
struct JournalReport {
  bool enabled = false;
  std::uint64_t entries = 0;
  std::optional<std::string> fault;

  friend bool operator==(const JournalReport& lhs, const JournalReport& rhs) noexcept;
};

struct RunReport {
  std::vector<WorkerReport> workers;
  SamplingReport sampling;
  /// How many of the schedule's steps were carried out (RunOptions::schedule).
  std::uint64_t steps_run = 0;
  JournalReport journal;
  std::int64_t elapsed_ns = 0;
  std::optional<int> worker_exit_code;
  /// Set when the temperature ceiling ended the run (RunOptions::view): which
  /// sensor read what, or that no sensor could be read any more, and when.
  /// The workers were then stopped as at the deadline; their fates are theirs.
  // NOLINTNEXTLINE(readability-redundant-member-init)
  std::optional<TemperatureStop> temperature_stop{};
  /// The signal that stopped the run (SIGINT or SIGTERM, the first of them),
  /// when one did. The run was stopped as the deadline stops it, and what is in
  /// this report is what it had measured when the workers were gone.
  // NOLINTNEXTLINE(readability-redundant-member-init)
  std::optional<int> stop_signal{};
  /// When the first signal was taken up and the deadline reached, into the run
  /// (the controller's elapsed time); with the ceiling's own `at_ns` they say
  /// which cause came first.
  // NOLINTNEXTLINE(readability-redundant-member-init)
  std::optional<std::int64_t> stop_signal_at_ns{};
  // NOLINTNEXTLINE(readability-redundant-member-init)
  std::optional<std::int64_t> deadline_at_ns{};
  /// A signal that came after the run was over: in its last moment, or while the
  /// findings were being repeated. The run was not stopped by it (stop_signal is
  /// unset), the re-runs were, and the process exits as the signal asks.
  // NOLINTNEXTLINE(readability-redundant-member-init)
  std::optional<int> late_signal{};
  /// A second signal came while the workers were being stopped, and they were
  /// killed at once instead of being given their grace.
  bool stop_forced = false;

  /// Defined once, in orchestration.cpp (docs/JOURNAL.md section 1.22).
  friend bool operator==(const RunReport& lhs, const RunReport& rhs) noexcept;
};

/// How many workers completed, and whether every one did. Free functions so
/// the report stays a plain aggregate.
/// What stopped the run, in words, when a signal did: "stopped by SIGINT", and
/// when a later signal killed the workers, "stopped by SIGINT; a later signal
/// killed the workers at once". Empty when none did.
[[nodiscard]] std::string describe_stop_signal(const RunReport& report);

/// The signal that asked for the end, whether it came during the run or after
/// it: 0 when none did.
[[nodiscard]] int signal_asked(const RunReport& report) noexcept;

[[nodiscard]] std::size_t clean_count(const RunReport& report) noexcept;
[[nodiscard]] bool all_clean(const RunReport& report) noexcept;

/// The run's findings in total, over every worker: wrong results, checks that
/// were not performed.
[[nodiscard]] std::uint64_t wrong_result_count(const RunReport& report) noexcept;
[[nodiscard]] std::uint64_t not_performed_count(const RunReport& report) noexcept;

/// Where the controller tells what it sees, as it sees it. The console
/// implements it for a person; a test implements it to watch, and to act in
/// the middle of a run it could not otherwise reach into.
class Reporter {
 public:
  Reporter() = default;
  Reporter(const Reporter&) = delete;
  Reporter(Reporter&&) = delete;
  Reporter& operator=(const Reporter&) = delete;
  Reporter& operator=(Reporter&&) = delete;
  virtual ~Reporter() = default;

  virtual void run_starting(const RunPlan& plan) = 0;
  /// One thing that happened, `elapsed_ns` into the run.
  virtual void event(std::int64_t elapsed_ns, std::string_view line) = 0;
  virtual void run_finished(const RunReport& report) = 0;
  /// Fault isolation has run over the report's findings (isolate.hpp) and the
  /// report now carries what it found. Called once, after run_finished, only
  /// when a run had a wrong result to isolate.
  virtual void isolation_finished(const RunReport& report) = 0;
};

}  // namespace loadforge::controller

#endif
