// SPDX-License-Identifier: GPL-3.0-or-later
//
// The constants of the error bound, pinned to the values the specification's
// formulas give. A change to one operator of gamma, to the per-term error E or
// to T_pc moves these by a few units in the last place, which a verdict never
// shows: the tolerance of a failing force is orders of magnitude above it. So the
// values are held exactly.
//
// The expected values were worked out apart from the code, in binary64 with the
// same order of operations as the specification writes them, and checked against
// the same formulas in exact rational arithmetic (agreement to 5e-16 relative).

#include "workloads/particles/spec.hpp"

#include <gtest/gtest.h>

#include <cstddef>

namespace loadforge::workloads::particles {
namespace {

TEST(ParticlesBound, GammaIsKuOverOneMinusKu) {
  EXPECT_EQ(gamma(1), 0x1.0000000000001p-53);
  EXPECT_EQ(gamma(6), 0x1.8000000000005p-51);
  EXPECT_EQ(gamma(7), 0x1.c000000000006p-51);
  EXPECT_EQ(gamma(100), 0x1.900000000004ep-47);
}

TEST(ParticlesBound, TheErrorOfOneTermIsTheSpecificationsE) {
  // Called through a pointer the compiler cannot see through: a call it can
  // see is evaluated at compile time, and then no operator of E is ever run.
  double (*volatile const term)() noexcept = &term_error;
  EXPECT_EQ(term(), 0x1.100000000000fp-48);
}

TEST(ParticlesBound, TheForceToleranceIsTheSpecificationsTpc) {
  struct Case {
    std::size_t candidates;
    double abs_sum;
    double expected;
  };
  const Case cases[] = {
      {1, 1.0, 0x1.1800000000010p-47},    {7, 3.5, 0x1.0680000000014p-44},
      {1000, 1e6, 0x1.dcda768000747p-23}, {40, 0.25, 0x1.5680000000049p-42},
      {5, 1e-3, 0x1.54028f5c28f76p-45},
  };
  for (const Case& tested : cases) {
    EXPECT_EQ(force_tolerance(tested.candidates, tested.abs_sum), tested.expected)
        << tested.candidates << " candidates, S " << tested.abs_sum;
  }
}

}  // namespace
}  // namespace loadforge::workloads::particles
