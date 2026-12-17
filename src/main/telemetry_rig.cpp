// SPDX-License-Identifier: GPL-3.0-or-later
#include "main/telemetry_rig.hpp"

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "platform/clock.hpp"
#include "telemetry/sources/counters/counters.hpp"
#include "telemetry/sources/edac/edac.hpp"
#include "telemetry/sources/fan/fan.hpp"
#include "telemetry/sources/frequency/frequency.hpp"
#include "telemetry/sources/memory/memory.hpp"
#include "telemetry/sources/power/power.hpp"
#include "telemetry/sources/thermal/thermal.hpp"

namespace loadforge::cli {

namespace {
/// Beyond the run's own length: the baseline round, the round at the deadline,
/// the stop's grace and the round after the last reap.
constexpr std::uint64_t kMarginRounds = 8;
constexpr std::size_t kMachineSeries = 64;
constexpr std::size_t kSeriesPerCpu = 8;

/// A source that times its own sample(), into a slot of the rig's costs. The
/// sampler stays free of a clock (telemetry/sampler.hpp): what a read costs is
/// the rig's to know, and the sources cannot tell they are watched.
class TimedSource final : public telemetry::Source {
 public:
  TimedSource(std::unique_ptr<telemetry::Source> inner, SourceCost& slot,
              const NanosecondClock& clock)
      : inner_(std::move(inner)), slot_(&slot), clock_(&clock) {}

  [[nodiscard]] std::string_view name() const noexcept override { return inner_->name(); }
  [[nodiscard]] std::vector<telemetry::MetricStatus> probe() override { return inner_->probe(); }
  void sample(std::vector<telemetry::Reading>& out) override {
    const std::optional<std::int64_t> begun = (*clock_)();
    inner_->sample(out);
    const std::optional<std::int64_t> ended = (*clock_)();
    if (!begun.has_value() || !ended.has_value()) {
      return;
    }
    const std::int64_t took = std::max<std::int64_t>(0, *ended - *begun);
    ++slot_->reads;
    slot_->total_ns += took;
    slot_->max_ns = std::max(slot_->max_ns, took);
  }

 private:
  std::unique_ptr<telemetry::Source> inner_;
  SourceCost* slot_;
  const NanosecondClock* clock_;
};
}  // namespace

MachineRoots roots_under(const std::string& directory) {
  MachineRoots roots;
  roots.prefix = directory;
  roots.sysfs = directory;
  roots.sysfs += "/sys";
  roots.procfs = directory;
  roots.procfs += "/proc";
  return roots;
}

std::vector<std::unique_ptr<telemetry::Source>> make_sources(platform::Syscalls& syscalls,
                                                             platform::FileSystem& filesystem,
                                                             const MachineRoots& roots) {
  std::vector<std::unique_ptr<telemetry::Source>> sources;
  sources.push_back(std::make_unique<telemetry::ThermalSource>(filesystem, roots.prefix));
  sources.push_back(std::make_unique<telemetry::FanSource>(filesystem, roots.prefix));
  sources.push_back(std::make_unique<telemetry::FrequencySource>(filesystem, roots.prefix));
  sources.push_back(std::make_unique<telemetry::MemorySource>(filesystem, roots.prefix));
  sources.push_back(std::make_unique<telemetry::PowerSource>(syscalls, filesystem, roots.sysfs));
  sources.push_back(
      std::make_unique<telemetry::CountersSource>(syscalls, filesystem, roots.procfs));
  sources.push_back(std::make_unique<telemetry::EdacSource>(filesystem, roots.sysfs));
  return sources;
}

std::size_t series_bound(std::size_t cpus) noexcept {
  return kMachineSeries + (kSeriesPerCpu * cpus);
}

std::size_t timeline_capacity(const RunShape& shape) noexcept {
  // Unsigned, because a run that can take the largest signed length plus the
  // margin overflows a signed sum: a quotient of at most 2^63 plus eight fits.
  const auto step = static_cast<std::uint64_t>(std::max<std::int64_t>(shape.interval_ns, 1));
  const auto run = static_cast<std::uint64_t>(std::max<std::int64_t>(shape.run_ns, 0));
  const std::uint64_t rounds = (run / step) + kMarginRounds;
  // run_capacity takes seconds and hertz; rounds are the product of the two,
  // so ask for `rounds` seconds at one round a second.
  return telemetry::run_capacity(static_cast<std::size_t>(rounds), 1, shape.series);
}

core::Result<core::Ok, telemetry::TimelineError> Rig::start(
    std::vector<std::unique_ptr<telemetry::Source>> sources, NanosecondClock clock) {
  if (clock) {
    clock_ = std::move(clock);
    // Sized once, here: the timed sources hold references into it.
    costs_.resize(sources.size());
    for (std::size_t at = 0; at < sources.size(); ++at) {
      costs_[at].source = std::string{sources[at]->name()};
      sources[at] = std::make_unique<TimedSource>(std::move(sources[at]), costs_[at], clock_);
    }
  }
  sampler_ = telemetry::make_sampler(std::move(sources), timeline_);
  auto report = sampler_->probe();
  if (!report.has_value()) {
    return report.error();
  }
  capabilities_ = std::move(report).value();
  return core::Ok{};
}

bool has_temperature(const telemetry::CapabilityReport& report) {
  return std::ranges::any_of(report.sources, [](const telemetry::SourceStatus& source) {
    return std::ranges::any_of(source.metrics, [](const telemetry::MetricStatus& status) {
      return !status.unavailable.has_value() && status.metric.unit == telemetry::Unit::kCelsius &&
             status.metric.kind == telemetry::Kind::kGauge;
    });
  });
}

std::string unread_temperature(const telemetry::CapabilityReport& report) {
  std::string text;
  for (const telemetry::SourceStatus& source : report.sources) {
    if (source.source != "thermal") {
      continue;
    }
    for (const telemetry::MetricStatus& status : source.metrics) {
      if (!status.unavailable.has_value()) {
        continue;
      }
      if (!text.empty()) {
        text += " | ";
      }
      text += status.metric.name;
      text += ": ";
      text += status.unavailable->detail;
      text += "; ";
      text += status.unavailable->remediation;
    }
  }
  return text;
}

core::Result<std::unique_ptr<Rig>, telemetry::TimelineError> make_rig(
    platform::Syscalls& syscalls, platform::FileSystem& filesystem, const MachineRoots& roots,
    std::size_t capacity, SourceFactory sources_for) {
  auto rig = std::make_unique<Rig>(capacity);
  // The clock the controller keeps its rounds on, read through the same seam.
  NanosecondClock clock = [&syscalls]() -> std::optional<std::int64_t> {
    platform::Clock monotonic(syscalls);
    const auto now = monotonic.now();
    if (!now.has_value()) {
      return std::nullopt;
    }
    return now.value().running_ns;
  };
  if (auto started = rig->start(sources_for(syscalls, filesystem, roots), std::move(clock));
      !started.has_value()) {
    return started.error();
  }
  return rig;
}

}  // namespace loadforge::cli
