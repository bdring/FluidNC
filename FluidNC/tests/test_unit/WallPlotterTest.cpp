// Tests specific to WallPlotter.  Behaviour common to all kinematic systems is
// covered by KinematicsConformanceTest.cpp.
#include <gtest/gtest.h>

#include "KinematicsHarness.h"
#include "Kinematics/WallPlotter.h"

#include <cmath>

using KinematicsHarness::moves;

namespace {
    // Default geometry: anchors at (-100, 100) and (100, 100), 10 mm segments.
    class WallPlotterTest : public ::testing::Test {
    protected:
        ::Kinematics::WallPlotter plotter { "WallPlotter" };
        plan_line_data_t          pl_data {};

        void SetUp() override {
            KinematicsHarness::reset();
            plotter.init();
            pl_data.feed_rate = 1000;
        }
    };
}

TEST_F(WallPlotterTest, KnownPoints) {
    float origin[3] = { 0, 0, 0 };
    float motors[3];
    ASSERT_TRUE(plotter.transform_cartesian_to_motors(motors, origin));
    EXPECT_NEAR(motors[0], 0, 1e-4);
    EXPECT_NEAR(motors[1], 0, 1e-4);

    // Cord lengths are sqrt(130^2 + 60^2) and sqrt(70^2 + 60^2); both are
    // sqrt(20000) at the origin.  The left motor runs backward.
    float point[3] = { 30, 40, 5 };
    ASSERT_TRUE(plotter.transform_cartesian_to_motors(motors, point));
    EXPECT_NEAR(motors[0], -(sqrt(20500.0) - sqrt(20000.0)), 1e-4);
    EXPECT_NEAR(motors[1], sqrt(8500.0) - sqrt(20000.0), 1e-4);
    EXPECT_FLOAT_EQ(motors[2], 5);
}

// segment_length is the maximum, so the segment count is rounded up
TEST_F(WallPlotterTest, SegmentsNoLongerThanSegmentLength) {
    float start[3]  = { 0, 0, 0 };
    float target[3] = { 19, 0, 0 };
    plotter.cartesian_to_motors(target, &pl_data, start);
    EXPECT_EQ(moves.size(), 2u);
}
