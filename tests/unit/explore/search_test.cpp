// SPDX-License-Identifier: GPL-3.0-or-later
#include "explore/search.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <cstddef>
#include <functional>
#include <limits>
#include <map>
#include <optional>
#include <random>
#include <string>
#include <vector>

#include "unit/explore/model_runner.hpp"

namespace loadforge::explore {
namespace {

using explore_test::make_candidate;
using explore_test::ModelRunner;
using explore_test::Shape;
using results::Verdict;

// A lab: each candidate id has a script of values, served in order and cycling,
// counted per id, so a test says exactly what every replicate scored.
struct Lab {
  std::map<std::string, std::vector<double>> script;
  std::map<std::string, std::size_t> served;
  ModelRunner runner{[this](const Candidate& c, std::int64_t, std::size_t) {
    const std::vector<double>& values = script[c.id];
    return values[served[c.id]++ % values.size()];
  }};

  Lab() { script["ref"] = {10.0}; }
};

SearchConfig config_for(std::vector<std::string> ids) {
  SearchConfig config;
  config.objective.metric = "thermal.package";
  config.reference = make_candidate("ref");
  for (std::string& id : ids) {
    config.candidates.push_back(make_candidate(std::move(id)));
  }
  config.base_replicates = 2;
  return config;
}

const CandidateReport& find(const SearchReport& report, const std::string& id) {
  for (const CandidateReport& entry : report.candidates) {
    if (entry.id == id) {
      return entry;
    }
  }
  ADD_FAILURE() << "no candidate " << id;
  return report.candidates.front();
}

TEST(Describe, FatesAndRankingsHaveWords) {
  EXPECT_EQ(describe(Fate::kSurvivor), "survivor");
  EXPECT_EQ(describe(Fate::kEliminated), "eliminated");
  EXPECT_EQ(describe(Fate::kFindings), "findings");
  EXPECT_EQ(describe(Fate::kIncomplete), "incomplete");
  EXPECT_EQ(describe(Fate::kStopped), "stopped with the search");
  EXPECT_EQ(describe(static_cast<Fate>(200)), "unrecognised fate");
  EXPECT_EQ(describe(Ranking::kNone), "no worst case");
  EXPECT_EQ(describe(Ranking::kSole), "sole candidate");
  EXPECT_EQ(describe(Ranking::kSeparated),
            "separated from the rival with the worst corrected mean");
  EXPECT_EQ(describe(Ranking::kIndistinguishable),
            "not distinguishable from the rival with the worst corrected mean");
  EXPECT_EQ(describe(static_cast<Ranking>(200)), "unrecognised ranking");
}

// ---- configuration: everything refused before the first trial ---------------

class Configuration : public ::testing::Test {
 protected:
  Lab lab;
  void expect_refused(SearchConfig config, ExploreFault fault, const std::string& mentions) const {
    const auto search = Search::configure(std::move(config), lab.runner.capabilities());
    ASSERT_FALSE(search.has_value());
    EXPECT_EQ(search.error().fault, fault) << search.error().detail;
    EXPECT_NE(search.error().detail.find(mentions), std::string::npos) << search.error().detail;
    EXPECT_TRUE(lab.runner.ran.empty()) << "configuration must not run a trial";
  }
};

TEST_F(Configuration, AWellFormedSearchIsAccepted) {
  EXPECT_TRUE(Search::configure(config_for({"a", "b"}), lab.runner.capabilities()).has_value());
}

TEST_F(Configuration, AnObjectiveOnAnUnavailableMetricFailsHere) {
  SearchConfig config = config_for({"a"});
  config.objective.metric = "thermal.vrm";
  expect_refused(std::move(config), ExploreFault::kMetricUnavailable, "load the coretemp module");
}

TEST_F(Configuration, AnObjectiveOnAnUnknownMetricFailsHere) {
  SearchConfig config = config_for({"a"});
  config.objective.metric = "fan.cpu";
  expect_refused(std::move(config), ExploreFault::kUnknownMetric, "fan.cpu");
}

TEST_F(Configuration, AnObjectiveWhoseStatisticDoesNotFitFailsHere) {
  SearchConfig config = config_for({"a"});
  config.objective.statistic = CounterStatistic::kRate;
  expect_refused(std::move(config), ExploreFault::kStatistic, "rate");
}

TEST_F(Configuration, NoCandidatesIsRefused) {
  expect_refused(config_for({}), ExploreFault::kConfiguration, "no candidates");
}

TEST_F(Configuration, EachParameterHasItsFloor) {
  SearchConfig config = config_for({"a"});
  config.base_replicates = 0;
  expect_refused(config, ExploreFault::kConfiguration, "base_replicates");
  config = config_for({"a"});
  config.elimination_factor = 1;
  expect_refused(config, ExploreFault::kConfiguration, "elimination_factor");
  config = config_for({"a"});
  config.final_replicates = 1;
  expect_refused(config, ExploreFault::kConfiguration, "variance");
  config = config_for({"a"});
  config.interleave_every = 0;
  expect_refused(config, ExploreFault::kConfiguration, "interleave_every");
  config = config_for({"a"});
  config.reference_replicates = 0;
  expect_refused(config, ExploreFault::kConfiguration, "reference_replicates");
}

TEST_F(Configuration, IdsAreNamedUniqueAndNotTheReferences) {
  SearchConfig config = config_for({"a"});
  config.reference.id.clear();
  expect_refused(config, ExploreFault::kConfiguration, "reference has no id");
  expect_refused(config_for({"a", ""}), ExploreFault::kConfiguration, "no id");
  expect_refused(config_for({"a", "b", "a"}), ExploreFault::kConfiguration, "a is used twice");
  expect_refused(config_for({"a", "ref"}), ExploreFault::kConfiguration, "ref is used twice");
}

TEST_F(Configuration, CandidatesVerifyAtOneDutyCycleOrTheSearchIsRefused) {
  SearchConfig config = config_for({"a", "b"});
  config.candidates[1].duty.oracle_period = 8;
  expect_refused(config, ExploreFault::kDutyCycle, "candidate b");
  config = config_for({"a", "b"});
  config.reference.duty.integrity_period = 4;
  expect_refused(config, ExploreFault::kDutyCycle, "candidate a");
  config = config_for({"a", "b"});
  config.reference.duty = config.candidates[0].duty = config.candidates[1].duty = {8, 4};
  EXPECT_TRUE(Search::configure(config, lab.runner.capabilities()).has_value());
}

TEST_F(Configuration, ASettlePhaseOnAMetricThatCannotBeReadIsRefusedBeforeTheRun) {
  SearchConfig config = config_for({"a", "b"});
  config.candidates[1].settle = Settle{"thermal.vrm", 0.05, 1000, 2000};
  expect_refused(config, ExploreFault::kMetricUnavailable, "load the coretemp module");
  config = config_for({"a", "b"});
  config.candidates[0].settle = Settle{"thermal.no_such", 0.05, 1000, 2000};
  expect_refused(config, ExploreFault::kUnknownMetric, "thermal.no_such");
  config = config_for({"a"});
  config.reference.settle = Settle{"power.energy", 0.05, 1000, 2000};
  expect_refused(config, ExploreFault::kConfiguration, "not a gauge");
  config = config_for({"a"});
  config.reference.settle = Settle{"thermal.vrm", 0.05, 1000, 2000};
  expect_refused(config, ExploreFault::kMetricUnavailable, "ref");
}

// The slope is judged only once a full window has been read and the phase ends at its
// maximum, so a window longer than the maximum cannot settle. Review verdicts
// 2026-10-23, finding 3.
TEST_F(Configuration, ASettleWindowLongerThanTheSettleMaximumIsRefusedBeforeTheRun) {
  SearchConfig config = config_for({"a", "b"});
  config.candidates[1].settle = Settle{"thermal.package", 0.05, 2001, 2000};
  expect_refused(config, ExploreFault::kConfiguration, "longer than its settle maximum");
  config = config_for({"a"});
  config.reference.settle = Settle{"thermal.package", 0.05, 2001, 2000};
  expect_refused(config, ExploreFault::kConfiguration, "ref");
  config = config_for({"a"});
  config.reference.settle = config.candidates[0].settle =
      Settle{"thermal.package", 0.05, 2000, 2000};
  EXPECT_TRUE(Search::configure(config, lab.runner.capabilities()).has_value())
      << "equal is allowed";
}

TEST_F(Configuration, ASettlePhaseOnAGaugeThatIsPresentIsAccepted) {
  SearchConfig config = config_for({"a", "b"});
  config.reference.settle = config.candidates[0].settle =
      Settle{"thermal.package", 0.05, 1000, 2000};
  ASSERT_TRUE(Search::configure(config, lab.runner.capabilities()).has_value());
  lab.script["a"] = {50.0};
  lab.script["b"] = {60.0};
  const auto report = explore(lab.runner, config);
  ASSERT_TRUE(report.has_value()) << report.error().detail;
  EXPECT_EQ(report.value().worst_case->candidate, "b");
}

// ---- running ---------------------------------------------------------------

TEST(Run, TheWorstCandidateWinsAndSaysHowSure) {
  Lab lab;
  lab.script["a"] = {50.0};
  lab.script["b"] = {70.0};
  lab.script["c"] = {60.0};
  lab.script["d"] = {40.0};
  const auto result = explore(lab.runner, config_for({"a", "b", "c", "d"}));
  ASSERT_TRUE(result.has_value()) << result.error().detail;
  const SearchReport& report = result.value();
  ASSERT_TRUE(report.worst_case.has_value());
  EXPECT_EQ(report.worst_case->candidate, "b");
  // The worst case is from the three fresh replicates, run after b was chosen on its
  // four earlier ones; those four are listed beside them.
  EXPECT_EQ(report.worst_case->replicates, 3U);
  EXPECT_EQ(find(report, "b").samples.size(), 7U);
  EXPECT_EQ(find(report, "b").selection_replicates, 4U);
  EXPECT_EQ(find(report, "b").corrected.replicates, 3U);
  EXPECT_EQ(find(report, "b").raw.replicates, 3U);
  EXPECT_DOUBLE_EQ(report.worst_case->mean, 70.0);
  EXPECT_DOUBLE_EQ(report.worst_case->stddev, 0.0);
  EXPECT_DOUBLE_EQ(report.worst_case->half_width, 0.0);
  EXPECT_EQ(report.ranking, Ranking::kSeparated);
  EXPECT_EQ(report.rounds, 2U);
  // Anchor 2; pass 0 (4 trials) and a reference; pass 1 (4); round 1 with
  // b and c: passes 2 and 3 (4 trials) and a reference after the fourth; then
  // three fresh trials of b and a reference after the third.
  EXPECT_EQ(report.trials, 21U);
  EXPECT_EQ(lab.runner.ran.size(), 21U);
  EXPECT_EQ(find(report, "b").fate, Fate::kSurvivor);
  EXPECT_EQ(find(report, "b").rounds, 2U);
  EXPECT_EQ(find(report, "c").fate, Fate::kEliminated);
  EXPECT_EQ(find(report, "c").rounds, 2U);
  EXPECT_EQ(find(report, "a").fate, Fate::kEliminated);
  EXPECT_EQ(find(report, "a").rounds, 1U);
  EXPECT_EQ(find(report, "d").samples.size(), 2U);
  EXPECT_EQ(report.candidates.size(), 4U);
}

TEST(Run, TheReferenceIsRunBeforeAnyCandidateAndBetweenTrials) {
  Lab lab;
  lab.script["a"] = {50.0};
  lab.script["b"] = {60.0};
  SearchConfig config = config_for({"a", "b"});
  config.interleave_every = 3;
  const auto result = explore(lab.runner, config);
  ASSERT_TRUE(result.has_value());
  // The anchor; round 0 (two passes over a and b) with a reference after its
  // third trial and a closing one after the fourth; b wins and is run three more
  // times, fresh, and a reference follows the third.
  const std::vector<std::string> expected = {"ref", "ref", "a", "b", "a", "ref",
                                             "b",   "ref", "b", "b", "b", "ref"};
  EXPECT_EQ(lab.runner.ran, expected);
}

TEST(Run, TheClosingReferenceIsSkippedWhenOneJustRan) {
  Lab lab;
  lab.script["a"] = {50.0};
  lab.script["b"] = {60.0};
  SearchConfig config = config_for({"a", "b"});
  config.interleave_every = 1;
  const auto result = explore(lab.runner, config);
  ASSERT_TRUE(result.has_value());
  const std::vector<std::string> expected = {"ref", "ref", "a", "ref", "b", "ref", "a", "ref",
                                             "b",   "ref", "b", "ref", "b", "ref", "b", "ref"};
  EXPECT_EQ(lab.runner.ran, expected);
}

TEST(Run, LowerIsWorseFindsTheLowest) {
  Lab lab;
  lab.script["a"] = {50.0};
  lab.script["b"] = {70.0};
  lab.script["c"] = {30.0};
  SearchConfig config = config_for({"a", "b", "c"});
  config.objective.direction = Direction::kLowerIsWorse;
  const auto result = explore(lab.runner, config);
  ASSERT_TRUE(result.has_value());
  EXPECT_EQ(result.value().worst_case->candidate, "c");
  EXPECT_DOUBLE_EQ(result.value().worst_case->mean, 30.0);
  EXPECT_EQ(result.value().ranking, Ranking::kSeparated);
}

TEST(Run, ACounterObjectiveRanksTheRate) {
  Lab lab;
  lab.runner.shape_of = [](const Candidate&) { return Shape::kCounter; };
  lab.script["a"] = {100.0};
  lab.script["b"] = {300.0};
  SearchConfig config = config_for({"a", "b"});
  config.objective.metric = "power.energy";
  config.objective.statistic = CounterStatistic::kRate;
  const auto result = explore(lab.runner, config);
  ASSERT_TRUE(result.has_value()) << result.error().detail;
  EXPECT_EQ(result.value().worst_case->candidate, "b");
  EXPECT_DOUBLE_EQ(result.value().worst_case->mean, 150.0);
}

TEST(Run, OneCandidateIsRunToTheFinalReplicatesAndIsSole) {
  Lab lab;
  lab.script["a"] = {50.0, 52.0, 54.0};
  const auto result = explore(lab.runner, config_for({"a"}));
  ASSERT_TRUE(result.has_value());
  const SearchReport& report = result.value();
  EXPECT_EQ(report.rounds, 0U);
  EXPECT_EQ(report.trials, 6U);  // anchor 2, three replicates, one closing reference
  ASSERT_TRUE(report.worst_case.has_value());
  EXPECT_EQ(report.worst_case->replicates, 3U);
  EXPECT_DOUBLE_EQ(report.worst_case->mean, 52.0);
  EXPECT_DOUBLE_EQ(report.worst_case->stddev, 2.0);
  // The reference readings here are exact, so the reference adds no variance and the
  // interval's t is at the replicates' two degrees; a t at the reference's one degree
  // (12.706) for a variance of zero was what made the intervals too wide.
  EXPECT_NEAR(report.worst_case->half_width, t_critical(2) * 2.0 / std::sqrt(3.0), 1e-9);
  EXPECT_EQ(report.references.size(), 3U);
  EXPECT_EQ(report.ranking, Ranking::kSole);
  EXPECT_EQ(find(report, "a").selection_replicates, 0U) << "nothing chose a sole candidate";
  EXPECT_EQ(find(report, "a").fate, Fate::kSurvivor);
}

TEST(Run, TheSurvivorGetsFreshReplicatesAfterHalvingEvenWhenItAlreadyHasThatMany) {
  Lab lab;
  lab.script["a"] = {50.0};
  lab.script["b"] = {60.0};
  SearchConfig config = config_for({"a", "b"});
  config.base_replicates = 1;
  config.final_replicates = 5;
  const auto result = explore(lab.runner, config);
  ASSERT_TRUE(result.has_value());
  EXPECT_EQ(result.value().worst_case->candidate, "b");
  EXPECT_EQ(result.value().worst_case->replicates, 5U);
  EXPECT_EQ(find(result.value(), "b").selection_replicates, 1U);
  EXPECT_EQ(find(result.value(), "b").samples.size(), 6U);
  EXPECT_EQ(find(result.value(), "a").selection_replicates, 0U);
  // a was eliminated on one replicate: no interval, so no separation is claimed.
  EXPECT_EQ(find(result.value(), "a").corrected.replicates, 1U);
  EXPECT_FALSE(find(result.value(), "a").corrected.half_width.has_value());
  EXPECT_EQ(result.value().ranking, Ranking::kIndistinguishable);
}

// With one replicate in the first round a candidate can leave the search on a single
// noisy reading and never get an interval. "Separated" is then a claim about the one
// rival it was compared with, and the report names that rival and the candidates it
// did not compare with an interval. Review verdicts 2026-10-23, finding 6.
// Eight candidates that are the same, one replicate in the first round, three at the
// end: the winner is the best of its noisy samples, so a mean and interval from the
// samples that chose it are high and cover the true mean less often than they say
// (a bias of 0.6 standard deviations and 87% coverage in 40000 searches before the
// fix). The reported claim is from replicates run after the choice. Review verdicts
// 2026-10-23, finding 7.
TEST(Run, TheWinnersIntervalCoversTheTrueMeanBecauseItsReplicatesDidNotChooseIt) {
  std::mt19937_64 rng(7);
  std::normal_distribution<double> noise(0.0, 1.0);
  constexpr int kSearches = 20'000;
  int covered = 0;
  double bias = 0.0;
  for (int i = 0; i < kSearches; ++i) {
    ModelRunner runner([&](const Candidate& c, std::int64_t, std::size_t) {
      return c.id == "ref" ? 10.0 : 50.0 + noise(rng);
    });
    SearchConfig config = config_for({"c0", "c1", "c2", "c3", "c4", "c5", "c6", "c7"});
    config.base_replicates = 1;
    config.final_replicates = 3;
    const auto result = explore(runner, config);
    ASSERT_TRUE(result.has_value());
    const WorstCase& claim = *result.value().worst_case;
    ASSERT_EQ(claim.replicates, 3U);
    bias += claim.mean - 50.0;
    covered += std::abs(claim.mean - 50.0) <= claim.half_width ? 1 : 0;
  }
  EXPECT_LT(std::abs(bias / kSearches), 0.03) << "in units of the noise's standard deviation";
  EXPECT_GE(static_cast<double>(covered) / kSearches, 0.94);
  EXPECT_LE(static_cast<double>(covered) / kSearches, 0.97);
}

TEST(Run, SeparatedNamesTheRivalAndTheCandidatesNeverComparedByAnInterval) {
  Lab lab;
  lab.script["A"] = {70.0};  // the true worst case, unlucky on its one reading
  lab.script["B"] = {90.0};
  lab.script["C"] = {88.0};
  lab.script["D"] = {60.0};
  SearchConfig config = config_for({"A", "B", "C", "D"});
  config.base_replicates = 1;
  config.final_replicates = 2;
  const auto result = explore(lab.runner, config);
  ASSERT_TRUE(result.has_value());
  const SearchReport& report = result.value();
  EXPECT_EQ(report.worst_case->candidate, "B");
  EXPECT_EQ(report.ranking, Ranking::kSeparated);
  EXPECT_EQ(report.rival, "C");
  EXPECT_EQ(report.uncompared, (std::vector<std::string>{"A", "D"}));
  EXPECT_EQ(find(report, "A").samples.size(), 1U);
}

TEST(Run, ASoleCandidateHasNoRivalAndNothingUncompared) {
  Lab lab;
  lab.script["a"] = {50.0};
  const auto result = explore(lab.runner, config_for({"a"}));
  ASSERT_TRUE(result.has_value());
  EXPECT_TRUE(result.value().rival.empty());
  EXPECT_TRUE(result.value().uncompared.empty());
}

TEST(Run, AnEliminationFactorNearTheLargestSizeKeepsOneCandidateAndDoesNotWrap) {
  Lab lab;
  lab.script["a"] = {50.0};
  lab.script["b"] = {60.0};
  lab.script["c"] = {55.0};
  lab.script["d"] = {30.0};
  SearchConfig config = config_for({"a", "b", "c", "d"});
  config.elimination_factor = std::numeric_limits<std::size_t>::max();
  const auto result = explore(lab.runner, config);
  ASSERT_TRUE(result.has_value());
  ASSERT_TRUE(result.value().worst_case.has_value()) << "ceil(4 / huge) is 1, not 0";
  EXPECT_EQ(result.value().worst_case->candidate, "b");
  EXPECT_EQ(find(result.value(), "a").fate, Fate::kEliminated);
}

TEST(Run, TheKeepIsTheCeilingOfTheCandidatesOverTheFactor) {
  for (const std::size_t factor : {2U, 3U, 4U}) {
    Lab lab;
    lab.script["a"] = {10.0};
    lab.script["b"] = {20.0};
    lab.script["c"] = {30.0};
    lab.script["d"] = {40.0};
    lab.script["e"] = {50.0};
    SearchConfig config = config_for({"a", "b", "c", "d", "e"});
    config.elimination_factor = factor;
    config.base_replicates = 1;
    const auto result = explore(lab.runner, config);
    ASSERT_TRUE(result.has_value());
    std::size_t second_round = 0;
    for (const CandidateReport& entry : result.value().candidates) {
      second_round += static_cast<std::size_t>(entry.rounds >= 2);
    }
    EXPECT_EQ(second_round, (5 + factor - 1) / factor) << "factor " << factor;
  }
}

TEST(Run, AConstantObjectiveRanksNothing) {
  Lab lab;
  for (const char* id : {"a", "b", "c", "d"}) {
    lab.script[id] = {42.0};
  }
  const auto result = explore(lab.runner, config_for({"a", "b", "c", "d"}));
  ASSERT_TRUE(result.has_value());
  EXPECT_EQ(result.value().ranking, Ranking::kIndistinguishable);
  EXPECT_EQ(result.value().worst_case->candidate, "a");  // the earlier on every tie
  EXPECT_DOUBLE_EQ(result.value().worst_case->mean, 42.0);
}

TEST(Run, OverlappingIntervalsAreNotSeparated) {
  Lab lab;
  lab.script["a"] = {50.0, 54.0};
  lab.script["b"] = {51.0, 55.0};
  const auto result = explore(lab.runner, config_for({"a", "b"}));
  ASSERT_TRUE(result.has_value());
  EXPECT_EQ(result.value().worst_case->candidate, "b");
  EXPECT_EQ(result.value().ranking, Ranking::kIndistinguishable);
}

TEST(Run, DriftIsMeasuredAgainstTheAnchorAndTakenOut) {
  // Every reading, reference included, gains one degree per trial slot of
  // 1,000,000 ns: a ramp. The machine warms while the search runs.
  const auto ramp = [](double base, std::int64_t mid_ns) {
    return base + static_cast<double>(mid_ns) / 1.0e6;
  };
  std::map<std::string, double> base = {{"ref", 10.0}, {"a", 50.0}, {"b", 55.0}, {"c", 52.0}};
  ModelRunner runner(
      [&](const Candidate& c, std::int64_t mid, std::size_t) { return ramp(base.at(c.id), mid); });
  const auto result = explore(runner, config_for({"a", "b", "c"}));
  ASSERT_TRUE(result.has_value()) << result.error().detail;
  const SearchReport& report = result.value();
  EXPECT_EQ(report.worst_case->candidate, "b");
  EXPECT_GT(report.drift, 5.0) << "the ramp moved the reference";
  // A ramp is linear, so the interpolated baseline is exact: every corrected
  // replicate of a candidate is the same number.
  EXPECT_NEAR(report.worst_case->stddev, 0.0, 1e-9);
  EXPECT_NEAR(find(report, "a").corrected.mean - find(report, "c").corrected.mean, -2.0, 1e-9);
  // And the raw scores were not: the later replicates were above the earlier ones.
  EXPECT_GT(find(report, "b").raw.stddev.value_or(0.0), 0.5);
  EXPECT_DOUBLE_EQ(report.anchor, (report.references[0].value + report.references[1].value) / 2);
  EXPECT_EQ(report.reference.replicates, report.references.size());
}

TEST(Run, ANoisyReferenceWidensTheIntervalAndSaysSo) {
  Lab steady;
  steady.script["a"] = {50.0, 51.0, 52.0};
  Lab noisy;
  noisy.script["a"] = {50.0, 51.0, 52.0};
  noisy.script["ref"] = {10.0, 14.0, 7.0, 13.0, 9.0};
  const SearchConfig config = config_for({"a"});
  const auto quiet = explore(steady.runner, config);
  const auto loud = explore(noisy.runner, config);
  ASSERT_TRUE(quiet.has_value());
  ASSERT_TRUE(loud.has_value());
  EXPECT_DOUBLE_EQ(quiet.value().worst_case->correction_stddev, 0.0);
  EXPECT_GT(loud.value().worst_case->correction_stddev, 0.5);
  EXPECT_GT(loud.value().worst_case->half_width, quiet.value().worst_case->half_width);
  EXPECT_NE(format(*loud.value().worst_case).find("correction sd"), std::string::npos);
}

// ---- trials that go wrong --------------------------------------------------

TEST(Run, ATrialThatFindsSomethingIsAFindingNotAScore) {
  Lab lab;
  lab.script["a"] = {50.0};
  lab.script["b"] = {999.0};  // the highest score, and the most important thing it did
  lab.script["c"] = {60.0};
  lab.runner.verdict = [](const Candidate& c, std::size_t) {
    return c.id == "b" ? Verdict::kFindings : Verdict::kClean;
  };
  const auto result = explore(lab.runner, config_for({"a", "b", "c"}));
  ASSERT_TRUE(result.has_value());
  const SearchReport& report = result.value();
  EXPECT_EQ(find(report, "b").fate, Fate::kFindings);
  EXPECT_TRUE(find(report, "b").samples.empty());
  EXPECT_EQ(report.worst_case->candidate, "c");
  EXPECT_DOUBLE_EQ(report.worst_case->mean, 60.0);
}

TEST(Run, AnIncompleteTrialRemovesItsCandidateToo) {
  Lab lab;
  lab.script["a"] = {50.0};
  lab.script["b"] = {999.0};
  lab.runner.verdict = [](const Candidate& c, std::size_t) {
    return c.id == "b" ? Verdict::kIncomplete : Verdict::kClean;
  };
  const auto result = explore(lab.runner, config_for({"a", "b"}));
  ASSERT_TRUE(result.has_value());
  EXPECT_EQ(find(result.value(), "b").fate, Fate::kIncomplete);
  EXPECT_EQ(result.value().worst_case->candidate, "a");
  EXPECT_EQ(result.value().ranking, Ranking::kSole);
}

// A trial the hardware reported a corrected error in computed the right thing, so
// its number is a measurement and is scored; it is flagged, per trial, so that
// the report and the exit code can say it (stress exits 5 for it too). Dropping the
// trial would hide the candidate that stresses the hardware most, which is the
// one explore is looking for. Review verdicts 2026-10-23, finding 1.
TEST(Run, CorrectedErrorsAreScoredAndFlaggedPerTrial) {
  Lab lab;
  lab.script["a"] = {50.0};
  lab.script["b"] = {60.0};
  std::size_t b_runs = 0;
  lab.runner.verdict = [&](const Candidate& c, std::size_t) {
    return c.id == "b" && ++b_runs == 2 ? Verdict::kCorrectedErrors : Verdict::kClean;
  };
  const auto result = explore(lab.runner, config_for({"a", "b"}));
  ASSERT_TRUE(result.has_value());
  const SearchReport& report = result.value();
  EXPECT_EQ(report.worst_case->candidate, "b");
  ASSERT_EQ(find(report, "b").notes.size(), find(report, "b").samples.size());
  EXPECT_FALSE(find(report, "b").notes[0].corrected_errors);
  EXPECT_TRUE(find(report, "b").notes[1].corrected_errors);
  for (const TrialNote& note : find(report, "a").notes) {
    EXPECT_FALSE(note.corrected_errors);
  }
  EXPECT_EQ(report.corrected_error_trials, 1U);
  EXPECT_EQ(report.reference_notes.size(), report.references.size());
}

TEST(Run, CorrectedErrorsInTheEveryTrialAreAllCounted) {
  Lab lab;
  lab.script["a"] = {50.0};
  lab.script["b"] = {60.0};
  lab.runner.verdict = [](const Candidate&, std::size_t) { return Verdict::kCorrectedErrors; };
  const auto result = explore(lab.runner, config_for({"a", "b"}));
  ASSERT_TRUE(result.has_value());
  const SearchReport& report = result.value();
  std::size_t flagged = 0;
  for (const CandidateReport& entry : report.candidates) {
    for (const TrialNote& note : entry.notes) {
      flagged += static_cast<std::size_t>(note.corrected_errors);
    }
  }
  for (const TrialNote& note : report.reference_notes) {
    EXPECT_TRUE(note.corrected_errors);
    ++flagged;
  }
  EXPECT_EQ(report.corrected_error_trials, flagged);
  EXPECT_EQ(report.corrected_error_trials, report.trials);
}

// A settle phase that ends at its maximum is documented as no error (a trial still
// runs), but the controlled starting state the search promises is then missing for
// that trial, and a report that said nothing would pass it off as settled.
// Review verdicts 2026-10-23, finding 2.
void ask_to_settle(SearchConfig& config) {
  const Settle phase{"thermal.package", 0.05, 30'000'000'000, 300'000'000'000};
  config.reference.settle = phase;
  for (Candidate& candidate : config.candidates) {
    candidate.settle = phase;
  }
}

TEST(Run, ATrialThatDidNotSettleIsMarkedAndCounted) {
  Lab lab;
  lab.script["a"] = {50.0};
  lab.script["b"] = {60.0};
  SearchConfig config = config_for({"a", "b"});
  ask_to_settle(config);
  std::size_t b_runs = 0;
  lab.runner.settles = [&](const Candidate& c, std::size_t) {
    return c.id != "b" || ++b_runs != 2;
  };
  const auto result = explore(lab.runner, config);
  ASSERT_TRUE(result.has_value());
  const SearchReport& report = result.value();
  EXPECT_EQ(report.settle_trials, report.trials);
  EXPECT_EQ(report.unsettled_trials, 1U);
  EXPECT_FALSE(find(report, "b").notes[0].unsettled);
  EXPECT_TRUE(find(report, "b").notes[1].unsettled);
  for (const TrialNote& note : find(report, "a").notes) {
    EXPECT_FALSE(note.unsettled);
  }
  for (const TrialNote& note : report.reference_notes) {
    EXPECT_FALSE(note.unsettled);
  }
}

TEST(Run, EveryTrialUnsettledIsCountedIncludingTheReferenceAndUnscoredTrials) {
  Lab lab;
  lab.script["a"] = {50.0};
  lab.script["b"] = {60.0};
  SearchConfig config = config_for({"a", "b"});
  ask_to_settle(config);
  lab.runner.settles = [](const Candidate&, std::size_t) { return false; };
  lab.runner.verdict = [](const Candidate& c, std::size_t) {
    return c.id == "a" ? Verdict::kFindings : Verdict::kClean;
  };
  const auto result = explore(lab.runner, config);
  ASSERT_TRUE(result.has_value());
  const SearchReport& report = result.value();
  EXPECT_EQ(report.unsettled_trials, report.trials);
  for (const TrialNote& note : report.reference_notes) {
    EXPECT_TRUE(note.unsettled);
  }
  EXPECT_TRUE(find(report, "b").notes.back().unsettled);
}

TEST(Run, ASearchWithNoSettlePhaseCountsNoSettleTrials) {
  Lab lab;
  lab.script["a"] = {50.0};
  lab.script["b"] = {60.0};
  lab.runner.settles = [](const Candidate&, std::size_t) { return false; };
  const auto result = explore(lab.runner, config_for({"a", "b"}));
  ASSERT_TRUE(result.has_value());
  EXPECT_EQ(result.value().settle_trials, 0U);
  EXPECT_EQ(result.value().unsettled_trials, 0U);
}

TEST(Run, WhenEveryCandidateFindsSomethingThereIsNoWorstCase) {
  Lab lab;
  lab.script["a"] = {50.0};
  lab.script["b"] = {60.0};
  lab.runner.verdict = [](const Candidate& c, std::size_t) {
    if (c.id == "ref") {
      return Verdict::kClean;
    }
    return c.id == "a" ? Verdict::kFindings : Verdict::kIncomplete;
  };
  const auto result = explore(lab.runner, config_for({"a", "b"}));
  ASSERT_TRUE(result.has_value());
  EXPECT_FALSE(result.value().worst_case.has_value());
  EXPECT_EQ(result.value().ranking, Ranking::kNone);
  EXPECT_EQ(find(result.value(), "a").fate, Fate::kFindings);
  EXPECT_EQ(find(result.value(), "b").fate, Fate::kIncomplete);
}

TEST(Run, AWinnerThatFindsSomethingInTheTopUpLeavesNoClaim) {
  Lab lab;
  lab.script["a"] = {50.0};
  lab.script["b"] = {60.0};
  SearchConfig config = config_for({"a", "b"});
  config.base_replicates = 1;
  config.final_replicates = 4;
  std::size_t b_runs = 0;
  lab.runner.verdict = [&](const Candidate& c, std::size_t) {
    return c.id == "b" && ++b_runs == 3 ? Verdict::kFindings : Verdict::kClean;
  };
  const auto result = explore(lab.runner, config);
  ASSERT_TRUE(result.has_value());
  EXPECT_EQ(find(result.value(), "b").fate, Fate::kFindings);
  EXPECT_FALSE(result.value().worst_case.has_value());
  EXPECT_EQ(result.value().ranking, Ranking::kNone);
}

TEST(Run, ARunnerFaultStopsTheSearchNamingTheCandidateAndTheFault) {
  Lab lab;
  lab.script["a"] = {50.0};
  lab.script["b"] = {60.0};
  lab.runner.fault = [](const Candidate& c, std::size_t) -> std::optional<explore::TrialError> {
    if (c.id == "b") {
      return explore::TrialError{TrialFault::kRun, "worker 2 did not start"};
    }
    return std::nullopt;
  };
  const auto result = explore(lab.runner, config_for({"a", "b"}));
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().fault, ExploreFault::kTrial);
  ASSERT_TRUE(result.error().trial.has_value());
  EXPECT_EQ(*result.error().trial, TrialFault::kRun);
  EXPECT_EQ(result.error().detail, "b: worker 2 did not start");
}

TEST(Run, ARunnerFaultOnTheReferenceStopsItBeforeAnyCandidate) {
  Lab lab;
  lab.script["a"] = {50.0};
  lab.runner.fault = [](const Candidate& c, std::size_t) -> std::optional<explore::TrialError> {
    if (c.id == "ref") {
      return explore::TrialError{TrialFault::kRun, "controller stopped"};
    }
    return std::nullopt;
  };
  const auto result = explore(lab.runner, config_for({"a"}));
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().fault, ExploreFault::kTrial);
  EXPECT_EQ(lab.runner.ran, std::vector<std::string>{"ref"});
}

// A reference that cannot be run at one chosen moment: after `calls` runs.
std::optional<explore::TrialError> reference_down_after(const Candidate& c, std::size_t call,
                                                        std::size_t calls) {
  if (c.id == "ref" && call >= calls) {
    return explore::TrialError{TrialFault::kRun, "controller stopped"};
  }
  return std::nullopt;
}

TEST(Run, ARunnerFaultWhileClosingARoundStopsTheSearch) {
  Lab lab;
  lab.script["a"] = {50.0};
  lab.script["b"] = {60.0};
  SearchConfig config = config_for({"a", "b"});
  config.interleave_every = 100;
  config.base_replicates = 1;
  // Calls: ref, ref, a, b, then the closing reference.
  lab.runner.fault = [](const Candidate& c, std::size_t call) {
    return reference_down_after(c, call, 4);
  };
  const auto result = explore(lab.runner, config);
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().fault, ExploreFault::kTrial);
  EXPECT_EQ(lab.runner.ran.size(), 5U);
}

TEST(Run, ARunnerFaultInTheSurvivorsTopUpStopsTheSearch) {
  Lab lab;
  lab.script["a"] = {50.0};
  lab.script["b"] = {60.0};
  SearchConfig config = config_for({"a", "b"});
  config.base_replicates = 1;
  config.interleave_every = 100;
  // Calls: ref, ref, a, b, closing ref, then b's top-up (call 5).
  lab.runner.fault = [](const Candidate& c,
                        std::size_t call) -> std::optional<explore::TrialError> {
    if (call == 5) {
      return explore::TrialError{TrialFault::kRun, "worker lost: " + c.id};
    }
    return std::nullopt;
  };
  const auto result = explore(lab.runner, config);
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().detail, "b: worker lost: b");
}

TEST(Run, ARunnerFaultOnTheFinalClosingReferenceStopsTheSearch) {
  Lab lab;
  lab.script["a"] = {50.0};
  SearchConfig config = config_for({"a"});
  config.interleave_every = 100;
  // Calls: ref, ref, a, a, a, then the closing reference.
  lab.runner.fault = [](const Candidate& c, std::size_t call) {
    return reference_down_after(c, call, 5);
  };
  const auto result = explore(lab.runner, config);
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().fault, ExploreFault::kTrial);
}

// A reference that finds something is a finding, as a candidate's trial is (README: 5
// "for the same things" as stress): it ends the search, and the report still holds
// everything measured before it. Review verdicts 2026-10-23, finding 10.
TEST(Run, AReferenceThatFindsSomethingOrDoesNotFinishEndsTheSearchWithAReport) {
  for (const Verdict verdict : {Verdict::kFindings, Verdict::kIncomplete}) {
    Lab lab;
    lab.script["a"] = {50.0};
    lab.runner.verdict = [verdict](const Candidate& c, std::size_t) {
      return c.id == "ref" ? verdict : Verdict::kClean;
    };
    const auto result = explore(lab.runner, config_for({"a"}));
    ASSERT_TRUE(result.has_value()) << result.error().detail;
    const SearchReport& report = result.value();
    EXPECT_EQ(report.reference_stop, verdict);
    EXPECT_EQ(report.trials, 1U) << "the first reference trial ended it";
    EXPECT_FALSE(report.worst_case.has_value());
    EXPECT_EQ(report.ranking, Ranking::kNone);
    EXPECT_TRUE(report.references.empty());
    EXPECT_DOUBLE_EQ(report.drift, 0.0);
    EXPECT_EQ(find(report, "a").fate, Fate::kStopped);
    EXPECT_TRUE(find(report, "a").samples.empty());
  }
}

TEST(Run, AReferenceThatFailsAfterAPartOfTheAnchorLeavesTheAnchorUnsaid) {
  Lab lab;
  lab.script["a"] = {50.0};
  SearchConfig config = config_for({"a"});
  config.reference_replicates = 2;
  lab.runner.verdict = [](const Candidate& c, std::size_t call) {
    return c.id == "ref" && call == 1 ? Verdict::kFindings : Verdict::kClean;
  };
  const auto result = explore(lab.runner, config);
  ASSERT_TRUE(result.has_value());
  EXPECT_EQ(result.value().references.size(), 1U);
  EXPECT_EQ(result.value().reference_stop, Verdict::kFindings);
  EXPECT_DOUBLE_EQ(result.value().drift, 0.0) << "no anchor was completed to drift from";
  EXPECT_EQ(find(result.value(), "a").fate, Fate::kStopped);
}

TEST(Run, AReferenceThatFindsSomethingPartWayKeepsWhatWasMeasured) {
  Lab lab;
  lab.script["a"] = {50.0};
  lab.script["b"] = {60.0};
  SearchConfig config = config_for({"a", "b"});
  config.interleave_every = 1;
  lab.runner.verdict = [](const Candidate& c, std::size_t call) {
    return c.id == "ref" && call > 3 ? Verdict::kFindings : Verdict::kClean;
  };
  const auto result = explore(lab.runner, config);
  ASSERT_TRUE(result.has_value());
  const SearchReport& report = result.value();
  EXPECT_EQ(report.reference_stop, Verdict::kFindings);
  EXPECT_EQ(find(report, "a").samples, std::vector<double>{50.0});
  EXPECT_EQ(find(report, "b").samples, std::vector<double>{60.0});
  EXPECT_EQ(find(report, "a").fate, Fate::kStopped);
  EXPECT_EQ(find(report, "b").fate, Fate::kStopped);
  EXPECT_FALSE(report.worst_case.has_value());
  EXPECT_EQ(report.references.size(), 3U);
}

TEST(Run, ACandidateThatFoundSomethingBeforeTheReferenceDidKeepsItsFate) {
  Lab lab;
  lab.script["a"] = {50.0};
  lab.script["b"] = {60.0};
  SearchConfig config = config_for({"a", "b"});
  config.interleave_every = 1;
  lab.runner.verdict = [](const Candidate& c, std::size_t call) {
    if (c.id == "a") {
      return Verdict::kFindings;
    }
    return c.id == "ref" && call > 4 ? Verdict::kIncomplete : Verdict::kClean;
  };
  const auto result = explore(lab.runner, config);
  ASSERT_TRUE(result.has_value());
  EXPECT_EQ(find(result.value(), "a").fate, Fate::kFindings);
  EXPECT_EQ(find(result.value(), "b").fate, Fate::kStopped);
  EXPECT_EQ(result.value().reference_stop, Verdict::kIncomplete);
}

// ---- a signal asks for the end ---------------------------------------------------------------

/// A stop signal that appears once `ran` trials have been run.
std::function<std::optional<int>()> signal_after(const ModelRunner& runner, std::size_t trials,
                                                 int signal) {
  return [&runner, trials, signal]() -> std::optional<int> {
    return runner.ran.size() >= trials ? std::optional<int>{signal} : std::nullopt;
  };
}

TEST(Run, ASignalBeforeTheFirstTrialEndsTheSearchWithAReportAndNoTrial) {
  Lab lab;
  lab.script["a"] = {50.0};
  SearchConfig config = config_for({"a"});
  config.stop_signal = [] { return std::optional<int>{2}; };

  const auto result = explore(lab.runner, config);

  ASSERT_TRUE(result.has_value()) << result.error().detail;
  const SearchReport& report = result.value();
  EXPECT_EQ(report.stop_signal, std::optional<int>{2});
  EXPECT_EQ(report.trials, 0U);
  EXPECT_TRUE(lab.runner.ran.empty());
  EXPECT_FALSE(report.worst_case.has_value());
  EXPECT_EQ(report.ranking, Ranking::kNone);
  EXPECT_EQ(find(report, "a").fate, Fate::kStopped);
  EXPECT_DOUBLE_EQ(report.drift, 0.0);
}

TEST(Run, ASignalPartWayKeepsWhatWasMeasuredAndRanksNobody) {
  Lab lab;
  lab.script["a"] = {50.0};
  lab.script["b"] = {60.0};
  SearchConfig config = config_for({"a", "b"});
  config.interleave_every = 1;
  // The reference twice, then a, ref, b, ref: six trials; the seventh is not run.
  config.stop_signal = signal_after(lab.runner, 6, 15);

  const auto result = explore(lab.runner, config);

  ASSERT_TRUE(result.has_value()) << result.error().detail;
  const SearchReport& report = result.value();
  EXPECT_EQ(report.stop_signal, std::optional<int>{15});
  EXPECT_EQ(report.trials, 6U);
  EXPECT_EQ(find(report, "a").samples, std::vector<double>{50.0});
  EXPECT_EQ(find(report, "b").samples, std::vector<double>{60.0});
  EXPECT_EQ(find(report, "a").fate, Fate::kStopped);
  EXPECT_EQ(find(report, "b").fate, Fate::kStopped);
  EXPECT_FALSE(report.worst_case.has_value());
  EXPECT_EQ(report.ranking, Ranking::kNone);
  EXPECT_EQ(report.references.size(), 4U);
}

TEST(Run, ACandidateThatFoundSomethingBeforeTheSignalKeepsItsFate) {
  Lab lab;
  lab.script["a"] = {50.0};
  lab.script["b"] = {60.0};
  SearchConfig config = config_for({"a", "b"});
  config.interleave_every = 1;
  lab.runner.verdict = [](const Candidate& c, std::size_t) {
    return c.id == "a" ? Verdict::kFindings : Verdict::kClean;
  };
  config.stop_signal = signal_after(lab.runner, 5, 2);

  const auto result = explore(lab.runner, config);

  ASSERT_TRUE(result.has_value()) << result.error().detail;
  EXPECT_EQ(find(result.value(), "a").fate, Fate::kFindings);
  EXPECT_EQ(find(result.value(), "b").fate, Fate::kStopped);
  EXPECT_EQ(result.value().stop_signal, std::optional<int>{2});
}

TEST(Run, ACandidateEliminatedBeforeTheSignalStaysEliminated) {
  Lab lab;
  lab.script["a"] = {50.0};
  lab.script["b"] = {60.0};
  SearchConfig config = config_for({"a", "b"});
  config.base_replicates = 1;
  config.elimination_factor = 2;
  config.interleave_every = 100;
  // Two reference trials and one of each candidate, and the round ends: one is
  // eliminated. The signal comes during the survivor's top-up.
  config.stop_signal = signal_after(lab.runner, 6, 2);

  const auto result = explore(lab.runner, config);

  ASSERT_TRUE(result.has_value()) << result.error().detail;
  const SearchReport& report = result.value();
  const bool a_stays = find(report, "a").fate == Fate::kEliminated;
  const bool b_stays = find(report, "b").fate == Fate::kEliminated;
  EXPECT_NE(a_stays, b_stays) << "one of them was eliminated by the round";
  EXPECT_FALSE(report.worst_case.has_value()) << "no claim is made of a search that did not finish";
  EXPECT_EQ(report.rounds, 1U);
}

TEST(Run, ATrialThatFailsAfterTheSignalAskedIsTheSignalsNotAFault) {
  Lab lab;
  lab.script["a"] = {50.0};
  SearchConfig config = config_for({"a"});
  bool signalled = false;
  config.stop_signal = [&signalled]() -> std::optional<int> {
    return signalled ? std::optional<int>{2} : std::nullopt;
  };
  lab.runner.fault = [&signalled](const Candidate& c, std::size_t) -> std::optional<TrialError> {
    if (c.id == "a") {
      signalled = true;  // The signal arrives during the trial, and the trial fails of it.
      return TrialError{TrialFault::kRun, "the trial was stopped by SIGINT", true};
    }
    return std::nullopt;
  };

  const auto result = explore(lab.runner, config);

  ASSERT_TRUE(result.has_value()) << result.error().detail;
  EXPECT_EQ(result.value().stop_signal, std::optional<int>{2});
  EXPECT_EQ(result.value().trials, 3U) << "two references and the trial that was stopped";
}

TEST(Run, ATrialThatFailsForItsOwnReasonWhileASignalIsPendingKeepsItsDiagnostic) {
  Lab lab;
  lab.script["a"] = {50.0};
  SearchConfig config = config_for({"a"});
  bool signalled = false;
  config.stop_signal = [&signalled]() -> std::optional<int> {
    return signalled ? std::optional<int>{2} : std::nullopt;
  };
  lab.runner.fault = [&signalled](const Candidate& c, std::size_t) -> std::optional<TrialError> {
    if (c.id == "a") {
      signalled = true;  // A signal is pending, and the trial failed of something else.
      return TrialError{TrialFault::kRun, "telemetry stopped during the trial: capacity"};
    }
    return std::nullopt;
  };

  const auto result = explore(lab.runner, config);

  ASSERT_FALSE(result.has_value()) << "a fault the signal did not cause is not the signal's";
  EXPECT_EQ(result.error().fault, explore::ExploreFault::kTrial);
  EXPECT_NE(result.error().detail.find("telemetry stopped during the trial: capacity"),
            std::string::npos)
      << result.error().detail;
  EXPECT_NE(result.error().detail.find("signal"), std::string::npos)
      << "and the signal that was pending is said too: " << result.error().detail;
}

TEST(Run, ATrialThatFailsWithNoSignalIsAFaultAsEverWhateverTheCallbackSays) {
  Lab lab;
  lab.script["a"] = {50.0};
  SearchConfig config = config_for({"a"});
  config.stop_signal = [] { return std::optional<int>{}; };
  lab.runner.fault = [](const Candidate& c, std::size_t) -> std::optional<TrialError> {
    return c.id == "a" ? std::optional<TrialError>{TrialError{TrialFault::kRun, "broke"}}
                       : std::nullopt;
  };

  const auto result = explore(lab.runner, config);

  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().fault, explore::ExploreFault::kTrial);
}

TEST(Run, ASearchNobodyAsksToStopRunsToItsEndWhateverTheCallbackIs) {
  Lab lab;
  lab.script["a"] = {50.0};
  SearchConfig config = config_for({"a"});
  std::size_t asked = 0;
  config.stop_signal = [&asked]() -> std::optional<int> {
    ++asked;
    return std::nullopt;
  };

  const auto result = explore(lab.runner, config);

  ASSERT_TRUE(result.has_value()) << result.error().detail;
  EXPECT_FALSE(result.value().stop_signal.has_value());
  EXPECT_TRUE(result.value().worst_case.has_value());
  EXPECT_EQ(asked, result.value().trials) << "asked before every trial";
}

TEST(Run, ACandidateWithNoReadingOfTheObjectiveEndsTheSearchRatherThanScoreZero) {
  Lab lab;
  lab.script["a"] = {50.0};
  lab.script["b"] = {60.0};
  lab.runner.shape_of = [](const Candidate& c) {
    return c.id == "b" ? Shape::kUnavailable : Shape::kGauge;
  };
  const auto result = explore(lab.runner, config_for({"a", "b"}));
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().fault, ExploreFault::kNoReading);
  EXPECT_NE(result.error().detail.find("load the coretemp module"), std::string::npos);
}

TEST(Run, AReferenceWithNoReadingEndsTheSearchToo) {
  Lab lab;
  lab.script["a"] = {50.0};
  lab.runner.shape_of = [](const Candidate& c) {
    return c.id == "ref" ? Shape::kMissing : Shape::kGauge;
  };
  const auto result = explore(lab.runner, config_for({"a"}));
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().fault, ExploreFault::kNoReading);
}

TEST(Explore, ConfigurationFailureRunsNothing) {
  Lab lab;
  SearchConfig config = config_for({"a"});
  config.objective.metric = "thermal.vrm";
  const auto result = explore(lab.runner, config);
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().fault, ExploreFault::kMetricUnavailable);
  EXPECT_TRUE(lab.runner.ran.empty());
}

TEST(Run, TheSameHistoryGivesTheSameReportBitForBit) {
  const auto go = [] {
    Lab lab;
    lab.script["a"] = {50.0, 51.5, 49.25};
    lab.script["b"] = {53.0, 52.0, 54.5};
    lab.script["c"] = {47.0, 48.0};
    return explore(lab.runner, config_for({"a", "b", "c"}));
  };
  const auto first = go();
  const auto second = go();
  ASSERT_TRUE(first.has_value());
  ASSERT_TRUE(second.has_value());
  EXPECT_EQ(first.value().trials, second.value().trials);
  EXPECT_TRUE(first.value().worst_case->mean == second.value().worst_case->mean);
  EXPECT_TRUE(first.value().worst_case->half_width == second.value().worst_case->half_width);
  EXPECT_TRUE(first.value().candidates[1].samples == second.value().candidates[1].samples);
}

}  // namespace
}  // namespace loadforge::explore
