// SPDX-License-Identifier: GPL-3.0-or-later
//
// gamma_n of the error bound, pinned to the specification's n u / (1 - n u).
// A change to one operator of it moves the value by a few units in the last
// place, which no verdict shows, so the values are held exactly. They were
// worked out apart from the code, in binary64 in the order the specification
// writes the operations.

#include "workloads/dense_linear/spec.hpp"

#include <gtest/gtest.h>

namespace loadforge::workloads::dense_linear {
namespace {

TEST(DenseLinearBound, GammaIsNuOverOneMinusNu) {
  EXPECT_EQ(gamma(1), 0x1.0000000000001p-53);
  EXPECT_EQ(gamma(8), 0x1.0000000000004p-50);
  EXPECT_EQ(gamma(64), 0x1.0000000000020p-47);
  EXPECT_EQ(gamma(1000), 0x1.f4000000003d1p-44);
  EXPECT_EQ(gamma(100000), 0x1.86a0000012a06p-37);
}

}  // namespace
}  // namespace loadforge::workloads::dense_linear
