// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LOADFORGE_MAIN_TELEMETRY_RIG_HPP
#define LOADFORGE_MAIN_TELEMETRY_RIG_HPP

// The telemetry of a run, assembled: every source, the sampler over them, the
// timeline they write, and the capability report the probe produced.
//
// The sources are built here, in one order, over the files of one machine:
// the running one (roots empty and "/sys", "/proc"), or a directory a test
// built. The sources do not agree on what their root is -- thermal, fan,
// frequency and memory take a prefix to /sys and /proc; power and EDAC take
// the sysfs directory itself; counters take the procfs directory -- so the
// one place that knows is here, and nowhere else spells a path.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "core/result.hpp"
#include "platform/fs.hpp"
#include "platform/syscalls.hpp"
#include "telemetry/sampler.hpp"
#include "telemetry/source.hpp"
#include "telemetry/timeline.hpp"
#include "telemetry/timeline/bounded_timeline.hpp"

namespace loadforge::cli {

/// Where the machine's files are. All three are empty-prefix-relative to the
/// same tree.
struct MachineRoots {
  std::string prefix;  ///< Before "/sys/..." and "/proc/...": empty on the machine.
  std::string sysfs = "/sys";
  std::string procfs = "/proc";
};

/// The machine's roots under a directory a test built: <dir>/sys, <dir>/proc.
[[nodiscard]] MachineRoots roots_under(const std::string& directory);

/// Every telemetry source, in the order they appear in the report: thermal,
/// fan, frequency, memory, power, counters, edac.
[[nodiscard]] std::vector<std::unique_ptr<telemetry::Source>> make_sources(
    platform::Syscalls& syscalls, platform::FileSystem& filesystem, const MachineRoots& roots);

/// What decides how many points a run's timeline needs.
struct RunShape {
  std::int64_t run_ns = 0;       ///< How long the run can take, grace included.
  std::int64_t interval_ns = 0;  ///< The sample interval.
  std::size_t series = 0;        ///< At most how many series.
};

/// How many points a run's timeline is built to hold: `seconds` of the run
/// and a margin for the start and the stop, sampled every `interval_ns`, over
/// at most `series` series. A bound and not a reservation: nothing is
/// allocated until a point arrives, and a run that outgrows it stops sampling
/// and says so (the timeline refuses, never drops).
[[nodiscard]] std::size_t timeline_capacity(const RunShape& shape) noexcept;

/// The most series a machine's sources can plausibly register: a fixed number
/// for the machine-wide metrics, and a few per online CPU.
[[nodiscard]] std::size_t series_bound(std::size_t cpus) noexcept;

/// Whether the report holds a temperature that can be read: a gauge in degrees
/// Celsius that is present. What a ceiling (`limits.max_temperature_c`) needs
/// before anything starts.
[[nodiscard]] bool has_temperature(const telemetry::CapabilityReport& report);

/// Why no temperature is offered, in the thermal source's own words: each of
/// its metrics that is not present, with the detail and the remedy it gave.
/// Empty when the report has no thermal source or all its metrics are present.
[[nodiscard]] std::string unread_temperature(const telemetry::CapabilityReport& report);

/// How the sources of a run are made. The command line uses make_sources; a
/// test names one that makes sources it scripts.
using SourceFactory = std::vector<std::unique_ptr<telemetry::Source>> (*)(platform::Syscalls&,
                                                                          platform::FileSystem&,
                                                                          const MachineRoots&);

/// What reading one source cost, round after round: how many reads, how long they
/// took in all, and the longest one. Wall time: a read that waits on a device
/// (an NVMe temperature the drive answers at most twice a second) is as long as
/// the wait and uses none of the CPU. Kept apart from the round's total (the
/// controller's `cost_ns`) so that the source that makes a round slow is named.
struct SourceCost {
  std::string source;
  std::uint64_t reads = 0;
  std::int64_t total_ns = 0;
  std::int64_t max_ns = 0;
};

/// A monotonic clock in nanoseconds, or nothing when it cannot be read: a read
/// whose start or end could not be timed is not counted.
using NanosecondClock = std::function<std::optional<std::int64_t>()>;

/// The sampler, its timeline, and what the probe found.
class Rig {
 public:
  explicit Rig(std::size_t capacity) : timeline_(capacity) {}

  /// Makes the sampler over `sources` and probes it: the capability report is
  /// kept, and the series are on the timeline. The refusal is the timeline's.
  /// With a `clock`, every source's sample() is timed (costs()); without one
  /// nothing is timed and costs() is empty.
  [[nodiscard]] core::Result<core::Ok, telemetry::TimelineError> start(
      std::vector<std::unique_ptr<telemetry::Source>> sources, NanosecondClock clock = {});

  [[nodiscard]] telemetry::BoundedTimeline& timeline() noexcept { return timeline_; }
  [[nodiscard]] const telemetry::BoundedTimeline& timeline() const noexcept { return timeline_; }
  /// Defined once start() has succeeded.
  [[nodiscard]] telemetry::Sampler& sampler() noexcept { return *sampler_; }
  [[nodiscard]] const telemetry::CapabilityReport& capabilities() const noexcept {
    return capabilities_;
  }
  /// One entry per source, in report order; empty when start() had no clock.
  [[nodiscard]] const std::vector<SourceCost>& costs() const noexcept { return costs_; }

 private:
  telemetry::BoundedTimeline timeline_;
  std::unique_ptr<telemetry::Sampler> sampler_;
  telemetry::CapabilityReport capabilities_;
  std::vector<SourceCost> costs_;
  NanosecondClock clock_;  ///< The timed sources point at it.
};

/// Builds the sources over `roots`, the timeline for `capacity` points and the
/// sampler, and probes: the capability report is in the rig, and the series
/// are on the timeline. The refusal is the timeline's, when it refuses a series.
[[nodiscard]] core::Result<std::unique_ptr<Rig>, telemetry::TimelineError> make_rig(
    platform::Syscalls& syscalls, platform::FileSystem& filesystem, const MachineRoots& roots,
    std::size_t capacity, SourceFactory sources_for = make_sources);

}  // namespace loadforge::cli

#endif
