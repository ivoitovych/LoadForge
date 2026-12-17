// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LOADFORGE_CONTROLLER_RERUN_HPP
#define LOADFORGE_CONTROLLER_RERUN_HPP

// The provider of verification::Rerunner (verification/isolation.hpp): the
// re-run ladder's way of running one unit again, in a worker process of its
// own pinned to the CPU a rung names, with the thread count it names and every
// check on.
//
// A PROCESS, NOT A THREAD
// -----------------------
// The unit is run by this binary re-executed with --rerun (worker/entry.hpp),
// for the reasons the workers are: a fresh address space (the original may
// have run in memory that went wrong), a placement that is the kernel's and
// not the controller's say-so, and a crash that is a crash of the re-run and
// not of the controller. What came of it is the exit code (RerunExit), and
// nothing else crosses: a re-run that dies by a signal is NOT a clean re-run
// and not a reproduction either, it is a re-run that could not be made,
// because a signal names a fault and not its cause (EXT-03).
//
// WHAT THE RECORD DOES NOT SAY
// ----------------------------
// A record's provenance names the workload, its version, the unit's index,
// the seed and the ISA path, which regenerate the INPUT anywhere, and (since
// the M2 contract corrections) the resolved decomposition and the footprint,
// which the OUTPUT of a BitExactFixedDecomposition workload and the unit's
// place in the working set depend on (record.hpp). A finding whose provenance
// lacks any of the seven is not re-run (kNotPerformed): a re-run of a guess is
// not a re-run. What is NOT the unit's is the run's: the cache-line size, a
// fact of the machine, and the lock policy; use() tells the re-runner which
// run's findings it is about to be asked to repeat, and those two are all it
// takes from it.

#include <sys/types.h>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>

#include "controller/report.hpp"
#include "platform/syscalls.hpp"
#include "verification/isolation.hpp"

namespace loadforge::controller {

/// A Rerunner that can also say it is, after a failed exec, the CHILD of a
/// fork: the process that must exit with the launcher's failure code and not
/// carry on as a second controller (the same rule Controller::run follows for
/// a worker).
class ChildAwareRerunner : public verification::Rerunner {
 public:
  /// The run the next findings come from: the line size and the lock policy are
  /// the run's, not the record's (the unit itself is the record's).
  virtual void use(const WorkerWork& work) = 0;

  /// Set once this process is a forked child whose exec failed; the caller
  /// returns it from main. Every later rerun() answers kNotPerformed.
  [[nodiscard]] virtual std::optional<int> child_exit_code() const noexcept = 0;
};

/// Whether the end of the work was asked for, and by which signal: the first
/// one received. Looked at between the re-runs and while one is waited for.
using StopAsked = std::function<std::optional<int>()>;

struct RerunOptions {
  /// How long one re-run may take before it is ended. A unit is milliseconds
  /// of work; a re-run that takes this long is not running it.
  std::int64_t timeout_ns = 60'000'000'000;
  /// Empty: nothing can ask. When it answers a signal the re-run under way is
  /// ended and no other is started; each answers kNotPerformed.
  StopAsked stop_asked = nullptr;
};

class RealRerunner final : public ChildAwareRerunner {
 public:
  RealRerunner(platform::Syscalls& syscalls, std::string executable, RerunOptions options);

  void use(const WorkerWork& work) override;
  [[nodiscard]] verification::RerunOutcome rerun(
      const verification::WrongResult& finding, const verification::RerunRequest& request) override;
  [[nodiscard]] std::optional<int> child_exit_code() const noexcept override;

 private:
  [[nodiscard]] bool stop_asked() const;

  platform::Syscalls* syscalls_;
  std::string executable_;
  RerunOptions options_;
  std::optional<WorkerWork> work_;
  std::optional<int> child_exit_;
};

}  // namespace loadforge::controller

#endif
