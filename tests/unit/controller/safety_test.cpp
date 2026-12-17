// SPDX-License-Identifier: GPL-3.0-or-later
//
// The escalation ladder as a function of time, and the limits a run states
// with what this build does about each.

#include "controller/safety.hpp"

#include <gtest/gtest.h>

#include <csignal>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "config/config.hpp"
#include "core/byte_size.hpp"
#include "core/duration.hpp"
#include "topology/source.hpp"
#include "unit/controller/telemetry_mocks.hpp"
#include "worker/control.hpp"
#include "workloads/mixed/schedule.hpp"

namespace loadforge::controller {
namespace {

using loadforge::config::Config;
using loadforge::config::MemoryBudget;
using loadforge::config::Workload;
using loadforge::core::ByteSize;

constexpr std::int64_t kMs = 1'000'000;
constexpr std::uint64_t kMiB = std::uint64_t{1} << 20U;

Config base_config() {
  Config config;
  config.run.mode = config::Mode::kStress;
  config.run.duration = core::Duration{30'000};
  config.workloads.push_back(Workload{"null", config::Threads::all(), true, {}});
  return config;
}

TEST(FirstGraceTest, OnlyACeilingStopGetsTheShorterOfTheTwoGraces) {
  const Grace grace{10'000 * kMs, 1000 * kMs, 2000 * kMs};
  EXPECT_EQ(first_grace_ns(grace, StopReason::kDeadline), 10'000 * kMs);
  EXPECT_EQ(first_grace_ns(grace, StopReason::kSignal), 10'000 * kMs);
  EXPECT_EQ(first_grace_ns(grace, StopReason::kCeiling), 2000 * kMs);
  const Grace short_run{1000 * kMs, 1000 * kMs, 2000 * kMs};
  EXPECT_EQ(first_grace_ns(short_run, StopReason::kCeiling), 1000 * kMs)
      << "never longer than the run's own";
  EXPECT_EQ(Grace{}.emergency_stop_ns, kDefaultEmergencyStopNs);
  EXPECT_EQ(kDefaultEmergencyStopNs, 2000 * kMs);
}

TEST(EscalationTest, EveryStepHasWordsAndEachGraceIsStrict) {
  EXPECT_EQ(describe(StopStep::kNone), "running");
  EXPECT_EQ(describe(StopStep::kRequested), "stop requested");
  EXPECT_EQ(describe(StopStep::kTerminated), "SIGTERM sent");
  EXPECT_EQ(describe(StopStep::kKilled), "SIGKILL sent");
  EXPECT_EQ(describe(static_cast<StopStep>(200)), "unrecognised stop step");

  const Grace grace{100 * kMs, 50 * kMs};
  EXPECT_EQ(escalation_due(StopStep::kNone, 0, 1'000'000 * kMs, grace), std::nullopt)
      << "nothing was asked; nothing is due";
  EXPECT_EQ(escalation_due(StopStep::kRequested, 1000 * kMs, 1099 * kMs, grace), std::nullopt);
  EXPECT_EQ(escalation_due(StopStep::kRequested, 1000 * kMs, 1100 * kMs, grace), SIGTERM);
  EXPECT_EQ(escalation_due(StopStep::kTerminated, 1100 * kMs, 1149 * kMs, grace), std::nullopt);
  EXPECT_EQ(escalation_due(StopStep::kTerminated, 1100 * kMs, 1150 * kMs, grace), SIGKILL);
  EXPECT_EQ(escalation_due(StopStep::kKilled, 0, 1'000'000 * kMs, grace), std::nullopt)
      << "nothing comes after SIGKILL";

  EXPECT_EQ(step_after(SIGTERM), StopStep::kTerminated);
  EXPECT_EQ(step_after(SIGKILL), StopStep::kKilled);

  EXPECT_EQ(grace, (Grace{100 * kMs, 50 * kMs}));
  EXPECT_NE(grace, (Grace{1, 50 * kMs}));
  EXPECT_NE(grace, (Grace{100 * kMs, 1}));
  EXPECT_NE(grace, (Grace{100 * kMs, 50 * kMs, 1}));
}

TEST(LimitsTest, TheDurationIsAlwaysEnforcedAndTheOthersSayWhatTheyAre) {
  const Config plain = base_config();
  EXPECT_EQ(limit_statuses(plain, std::nullopt, "", ""),
            (std::vector<LimitStatus>{LimitStatus{"duration", true, "30s"}}));

  Config with_memory = plain;
  with_memory.limits.memory = ByteSize::bytes(512 * kMiB);
  EXPECT_EQ(
      limit_statuses(with_memory, std::nullopt, "", ""),
      (std::vector<LimitStatus>{LimitStatus{"duration", true, "30s"},
                                LimitStatus{"memory", false, "no memory budget could be read"}}));
  // The reader's reason, when it gave one, travels with the NOT ENFORCED: a
  // user told only that no budget could be read has nowhere to look.
  EXPECT_EQ(limit_statuses(with_memory, std::nullopt, "/proc/meminfo: not permitted (x)", "")[1],
            (LimitStatus{"memory", false,
                         "no memory budget could be read: /proc/meminfo: not permitted (x)"}));
  const MemoryBudget budget{1024 * kMiB, std::optional<std::uint64_t>{768 * kMiB}};
  EXPECT_EQ(limit_statuses(with_memory, budget, "", "")[1],
            (LimitStatus{"memory", true, "checked at start against a ceiling of 768MiB"}));

  Config workload_memory = plain;
  workload_memory.workloads[0].memory = ByteSize::bytes(kMiB);
  EXPECT_EQ(limit_statuses(workload_memory, std::nullopt, "", "").size(), 2U)
      << "a workload footprint is a memory limit to state";

  Config with_temperature = plain;
  with_temperature.limits.max_temperature_c = 95;
  // Watching nothing is the plain fact, in words; a run does not get so far with
  // a ceiling it cannot watch (check_temperature below).
  EXPECT_EQ(limit_statuses(with_temperature, std::nullopt, "", ""),
            (std::vector<LimitStatus>{
                LimitStatus{"duration", true, "30s"},
                LimitStatus{"temperature", false, "no temperature can be read; configured 95 C"}}));
  EXPECT_EQ(
      limit_statuses(with_temperature, std::nullopt, "", "thermal.package 0, thermal.core x4")[1],
      (LimitStatus{"temperature", true,
                   "stops the run at 95 C; watching thermal.package 0, thermal.core x4"}));
  EXPECT_EQ(limit_statuses(plain, std::nullopt, "", "thermal.package 0").size(), 1U)
      << "sensors watched without a ceiling state nothing";

  const MemoryBudget sample{1, std::optional<std::uint64_t>{2}};
  // Default-initialised and then changed, so the member initialisers run as
  // code here rather than being folded into a constant.
  MemoryBudget empty;
  EXPECT_EQ(empty.available_bytes, 0U);
  EXPECT_FALSE(empty.cgroup_limit_bytes.has_value());
  empty.available_bytes += 1;
  empty.cgroup_limit_bytes = 2;
  EXPECT_EQ(empty, sample);
  EXPECT_EQ(sample, (MemoryBudget{1, std::optional<std::uint64_t>{2}}));
  EXPECT_NE(sample, (MemoryBudget{9, std::optional<std::uint64_t>{2}}));
  EXPECT_NE(sample, (MemoryBudget{1, std::nullopt}));

  const LimitStatus status{"a", true, "b"};
  EXPECT_EQ(status, (LimitStatus{"a", true, "b"}));
  EXPECT_NE(status, (LimitStatus{"x", true, "b"}));
  EXPECT_NE(status, (LimitStatus{"a", false, "b"}));
  EXPECT_NE(status, (LimitStatus{"a", true, "x"}));
}

TEST(LimitsTest, MemoryIsCheckedAgainstTheBudgetBeforeAnyWorkerStarts) {
  Config config = base_config();
  config.workloads[0].memory = ByteSize::bytes(300 * kMiB);
  config.workloads.push_back(Workload{"second", config::Threads::all(), true,
                                      std::optional<ByteSize>{ByteSize::bytes(300 * kMiB)}});
  config.workloads.push_back(Workload{"off", config::Threads::all(), false,
                                      std::optional<ByteSize>{ByteSize::bytes(5000 * kMiB)}});
  EXPECT_TRUE(check_memory(config, std::nullopt).has_value()) << "no budget: nothing to check";

  const MemoryBudget roomy{1024 * kMiB, std::nullopt};
  EXPECT_TRUE(check_memory(config, roomy).has_value())
      << "600 MiB within 1024 MiB; disabled skipped";

  const MemoryBudget tight{500 * kMiB, std::nullopt};
  auto refused = check_memory(config, tight);
  ASSERT_FALSE(refused.has_value());
  EXPECT_EQ(refused.error(), "the workloads' memory adds up to 600MiB, past the ceiling of 500MiB");

  Config absolute_too_large = config;
  absolute_too_large.workloads[1].memory = ByteSize::bytes(2000 * kMiB);
  auto oversize = check_memory(absolute_too_large, roomy);
  ASSERT_FALSE(oversize.has_value());
  EXPECT_NE(oversize.error().find("workload.second"), std::string::npos) << oversize.error();

  Config limited = config;
  limited.limits.memory = ByteSize::bytes(400 * kMiB);
  auto past_limit = check_memory(limited, roomy);
  ASSERT_FALSE(past_limit.has_value());
  EXPECT_EQ(past_limit.error(),
            "the workloads' memory adds up to 600MiB, past limits.memory of 400MiB");
  limited.limits.memory = ByteSize::bytes(800 * kMiB);
  EXPECT_TRUE(check_memory(limited, roomy).has_value()) << "600 MiB within limits.memory";
  limited.limits.memory = ByteSize::bytes(600 * kMiB);
  EXPECT_TRUE(check_memory(limited, roomy).has_value()) << "600 MiB fills limits.memory exactly";

  Config one_without_memory = config;
  one_without_memory.workloads.push_back(
      Workload{"no footprint", config::Threads::all(), true, {}});
  EXPECT_TRUE(check_memory(one_without_memory, roomy).has_value())
      << "an enabled workload with no footprint adds nothing";

  Config limit_too_large = config;
  limit_too_large.limits.memory = ByteSize::bytes(4000 * kMiB);
  auto bad_limit = check_memory(limit_too_large, roomy);
  ASSERT_FALSE(bad_limit.has_value());
  EXPECT_NE(bad_limit.error().find("limits.memory"), std::string::npos) << bad_limit.error();

  Config shares = config;
  shares.workloads[0].memory = ByteSize::percent(50).value();
  shares.workloads[1].memory = ByteSize::percent(50).value();
  EXPECT_TRUE(check_memory(shares, roomy).has_value()) << "two halves fill the ceiling exactly";
}

mixed::Step switch_step(const std::string& phase, std::size_t slot, std::uint64_t footprint) {
  worker::Switch change;
  change.workload = "sort";
  change.footprint_bytes = footprint;
  mixed::Step step;
  step.at_ns = 1;
  step.phase = phase;
  step.workers.push_back(mixed::WorkerCommands{slot, {worker::Command{change}}});
  return step;
}

TEST(LimitsTest, MemoryIsCheckedForTheLargestTotalAnyStepOfAScheduleHolds) {
  // Two workers launched at 100 MiB each: 200 MiB at the start, within a ceiling of 250.
  Config config = base_config();
  config.workloads[0].memory = ByteSize::bytes(100 * kMiB);
  config.workloads.push_back(Workload{"second", config::Threads::all(), true,
                                      std::optional<ByteSize>{ByteSize::bytes(100 * kMiB)}});
  config.workloads.push_back(Workload{"off", config::Threads::all(), false,
                                      std::optional<ByteSize>{ByteSize::bytes(9999 * kMiB)}});
  config.workloads.push_back(Workload{"no footprint", config::Threads::all(), true, {}});
  const MemoryBudget budget{250 * kMiB, std::nullopt};

  mixed::Schedule schedule;
  schedule.workers = 3;
  EXPECT_TRUE(check_memory(config, budget, &schedule).has_value())
      << "a schedule with no step holds what the start holds";
  EXPECT_TRUE(check_memory(config, budget, nullptr).has_value());

  // Worker 0 grows to 160 MiB at "r1": 260 MiB held, past the 250 the start fits in.
  schedule.steps.push_back(switch_step("r1", 0, 160 * kMiB));
  auto grown = check_memory(config, budget, &schedule);
  ASSERT_FALSE(grown.has_value());
  EXPECT_EQ(grown.error(),
            "the schedule holds up to 260MiB (at the step \"r1\"), past the ceiling of 250MiB");

  // The same schedule within the ceiling, but past limits.memory.
  const MemoryBudget roomy{1024 * kMiB, std::nullopt};
  Config limited = config;
  limited.limits.memory = ByteSize::bytes(230 * kMiB);
  auto past_limit = check_memory(limited, roomy, &schedule);
  ASSERT_FALSE(past_limit.has_value());
  EXPECT_EQ(past_limit.error(),
            "the schedule holds up to 260MiB (at the step \"r1\"), past limits.memory of 230MiB");
  limited.limits.memory = ByteSize::bytes(260 * kMiB);
  EXPECT_TRUE(check_memory(limited, roomy, &schedule).has_value()) << "fills the limit exactly";

  // A later step that shrinks it again does not lower the peak; a step that
  // holds less than the start does not raise it.
  schedule.steps.push_back(switch_step("r2", 0, 10 * kMiB));
  EXPECT_FALSE(check_memory(config, budget, &schedule).has_value());
  mixed::Schedule shrinking;
  shrinking.workers = 3;
  shrinking.steps.push_back(switch_step("r1", 1, 50 * kMiB));
  EXPECT_TRUE(check_memory(config, budget, &shrinking).has_value())
      << "150 MiB after the step, 200 at the start";

  // A schedule that names its starts: the starts replace the configuration's footprints.
  mixed::Schedule started;
  started.workers = 3;
  started.start = {mixed::Start{"sort", 120 * kMiB}, mixed::Start{"sort", 120 * kMiB},
                   mixed::Start{"sort", 120 * kMiB}};
  started.steps.push_back(switch_step("r1", 2, 130 * kMiB));
  auto from_starts = check_memory(config, MemoryBudget{1024 * kMiB, std::nullopt}, &started);
  EXPECT_TRUE(from_starts.has_value()) << "within a roomy ceiling";
  auto start_big = check_memory(config, budget, &started);
  ASSERT_FALSE(start_big.has_value());
  EXPECT_EQ(start_big.error(),
            "the schedule holds up to 370MiB (at the step \"r1\"), past the ceiling of 250MiB")
      << "the starts alone are 360 MiB; the Switch makes 370";

  mixed::Schedule start_only = started;
  start_only.steps.clear();
  auto at_start = check_memory(config, budget, &start_only);
  ASSERT_FALSE(at_start.has_value());
  EXPECT_EQ(at_start.error(),
            "the schedule holds up to 360MiB (at the start), past the ceiling of 250MiB");

  // A slot the run does not have changes nothing; a total past 2^64 saturates and is refused.
  mixed::Schedule stray;
  stray.workers = 3;
  stray.steps.push_back(switch_step("r1", 7, 900 * kMiB));
  EXPECT_TRUE(check_memory(config, budget, &stray).has_value());
  mixed::Schedule huge;
  huge.workers = 3;
  huge.steps.push_back(switch_step("r1", 0, UINT64_MAX));
  huge.steps.push_back(switch_step("r2", 1, UINT64_MAX));
  EXPECT_FALSE(check_memory(config, budget, &huge).has_value());

  // A command that is not a Switch holds nothing.
  mixed::Schedule paused;
  paused.workers = 3;
  mixed::Step step;
  step.workers.push_back(mixed::WorkerCommands{0, {worker::Command{worker::Pause{}}}});
  paused.steps.push_back(step);
  EXPECT_TRUE(check_memory(config, budget, &paused).has_value());
}

// --- the temperature ceiling, refused when it cannot be kept ------------------------------

mocks::MockTimeline& hot_board(mocks::MockTimeline& timeline, double reading) {
  const telemetry::Metric metric{"thermal.package",
                                 telemetry::Unit::kCelsius,
                                 telemetry::Kind::kGauge,
                                 telemetry::Scope::kPackage,
                                 0,
                                 std::nullopt,
                                 "hwmon:coretemp"};
  const auto id = timeline.add_series(metric).value();
  EXPECT_TRUE(timeline.append(id, {1, telemetry::Gauge{reading}}).has_value());
  return timeline;
}

TEST(TemperatureCeilingTest, WithoutACeilingThereIsNothingToRefuse) {
  EXPECT_TRUE(check_temperature(base_config(), nullptr, "").has_value());
}

TEST(TemperatureCeilingTest, ACeilingWithNoWatchOrNoSensorBeforeTheRunIsRefusedWithTheReason) {
  Config config = base_config();
  config.limits.max_temperature_c = 90;
  auto none = check_temperature(config, nullptr, "");
  ASSERT_FALSE(none.has_value());
  EXPECT_EQ(none.error(),
            "the temperature ceiling is 90 C and no temperature can be read, so it "
            "could not be enforced: no temperature sensor was offered; remove the ceiling to run "
            "without one");
  auto reasoned = check_temperature(config, nullptr, "thermal.package: no hwmon chip");
  ASSERT_FALSE(reasoned.has_value());
  EXPECT_NE(reasoned.error().find("could not be enforced: thermal.package: no hwmon chip; remove"),
            std::string::npos)
      << reasoned.error();

  const mocks::MockTimeline nothing;
  const TemperatureWatch empty(nothing, 90, 1, 0);
  auto no_sensor = check_temperature(config, &empty, "this machine exposes no sensor");
  ASSERT_FALSE(no_sensor.has_value());
  EXPECT_NE(no_sensor.error().find("could not be enforced: this machine exposes no sensor; remove"),
            std::string::npos)
      << "a watch of no sensors is the source's reason";
}

TEST(TemperatureCeilingTest, SensorsThatDidNotAnswerTheBaselineRefuseWithWhatTheyLastSaid) {
  Config config = base_config();
  config.limits.max_temperature_c = 90;
  mocks::MockTimeline timeline;
  const telemetry::Metric metric{"thermal.core",
                                 telemetry::Unit::kCelsius,
                                 telemetry::Kind::kGauge,
                                 telemetry::Scope::kCore,
                                 2,
                                 std::nullopt,
                                 "hwmon:coretemp"};
  const auto id = timeline.add_series(metric).value();
  ASSERT_TRUE(timeline
                  .append(id, {1, telemetry::Unavailable{topology::Availability::kDenied, "/p",
                                                         "permission denied", "check the mode"}})
                  .has_value());
  const TemperatureWatch deaf(timeline, 90, 1, 1);
  auto refused = check_temperature(config, &deaf, "ignored: the sensors were found");
  ASSERT_FALSE(refused.has_value());
  EXPECT_NE(
      refused.error().find("none of the 1 temperature sensor(s) answered: permission denied; "),
      std::string::npos)
      << refused.error();
}

TEST(TemperatureCeilingTest, AMachineAlreadyAtTheCeilingIsRefusedAndOneBelowItIsNot) {
  Config config = base_config();
  config.limits.max_temperature_c = 90;
  mocks::MockTimeline cool;
  const TemperatureWatch cool_watch(hot_board(cool, 89.9), 90, 1, 1);
  EXPECT_TRUE(check_temperature(config, &cool_watch, "").has_value());
  mocks::MockTimeline hot;
  const TemperatureWatch hot_watch(hot_board(hot, 90.0), 90, 1, 1);
  auto refused = check_temperature(config, &hot_watch, "");
  ASSERT_FALSE(refused.has_value());
  EXPECT_EQ(refused.error(),
            "the machine is already at its ceiling, before any worker started: "
            "thermal.package 0 (hwmon:coretemp) read 90.0 C, at or above the ceiling of 90 C");
}

}  // namespace
}  // namespace loadforge::controller
