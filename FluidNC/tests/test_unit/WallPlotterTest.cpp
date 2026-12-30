// Tests for WallPlotter kinematics.  The real WallPlotter.cpp is compiled into the
// test build; the rest of FluidNC that it calls is stubbed below.
#include <gtest/gtest.h>

#include "Kinematics/WallPlotter.h"
#include "Machine/MachineConfig.h"
#include "Limit.h"

#include <cmath>
#include <vector>

// ---- Stubs ----------------------------------------------------------------

namespace {
    struct Move {
        float target[3];
        float feed_rate;
    };
    std::vector<Move> moves;
    bool              accept_moves = true;
}

bool mc_move_motors(float* target, plan_line_data_t* pl_data) {
    moves.push_back({ { target[0], target[1], target[2] }, pl_data->feed_rate });
    return accept_moves;
}

system_t sys;
axis_t   Machine::Axes::_numberAxis = X_AXIS;

float hypot_f(float x, float y) {
    return sqrtf(x * x + y * y);
}
float vector_distance(float* v1, float* v2, size_t n) {
    float sum = 0;
    for (size_t i = 0; i < n; i++) {
        sum += (v1[i] - v2[i]) * (v1[i] - v2[i]);
    }
    return sqrtf(sum);
}
float limitsMinPosition(axis_t) {
    return -50;
}
float limitsMaxPosition(axis_t) {
    return 50;
}
void set_steps(axis_t, steps_t) {}

// ---- Tests ----------------------------------------------------------------

namespace {
    // Default geometry: anchors at (-100, 100) and (100, 100), 10 mm segments.
    class WallPlotterTest : public ::testing::Test {
    protected:
        ::Kinematics::WallPlotter plotter { "WallPlotter" };
        plan_line_data_t        pl_data {};

        void SetUp() override {
            Machine::Axes::_numberAxis = axis_t(3);
            moves.clear();
            accept_moves = true;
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

TEST_F(WallPlotterTest, RoundTrip) {
    for (int x = -90; x <= 90; x += 5) {
        for (int y = -200; y <= 80; y += 5) {
            float in[3] = { float(x), float(y), 1 };
            float motors[3];
            float out[3];
            plotter.transform_cartesian_to_motors(motors, in);
            plotter.motors_to_cartesian(out, motors, axis_t(3));
            ASSERT_NEAR(out[0], x, 0.01) << "at " << x << "," << y;
            ASSERT_NEAR(out[1], y, 0.01) << "at " << x << "," << y;
            ASSERT_FLOAT_EQ(out[2], 1);
        }
    }
}

TEST_F(WallPlotterTest, SegmentsFollowTheLine) {
    float start[3]  = { 0, 0, 0 };
    float target[3] = { 60, -45, 6 };  // 75 mm in XY -> 8 segments
    ASSERT_TRUE(plotter.cartesian_to_motors(target, &pl_data, start));
    ASSERT_EQ(moves.size(), 8u);
    for (size_t i = 0; i < moves.size(); i++) {
        float t = float(i + 1) / moves.size();
        float out[3];
        plotter.motors_to_cartesian(out, moves[i].target, axis_t(3));
        for (int axis = 0; axis < 3; axis++) {
            EXPECT_NEAR(out[axis], t * target[axis], 0.01) << "segment " << i << " axis " << axis;
        }
    }
}

// The feed rate is scaled so each segment takes as long as its cartesian length would
TEST_F(WallPlotterTest, SegmentDurationMatchesCartesianFeed) {
    float start[3]  = { 0, 0, 0 };
    float target[3] = { 60, -45, 6 };
    plotter.cartesian_to_motors(target, &pl_data, start);
    float cartesian_length = vector_distance(start, target, 3) / moves.size();
    float previous[3]      = { 0, 0, 0 };
    for (auto& move : moves) {
        float motor_length = vector_distance(previous, move.target, 3);
        EXPECT_NEAR(motor_length / move.feed_rate, cartesian_length / 1000, 1e-6);
        std::copy(move.target, move.target + 3, previous);
    }
}

TEST_F(WallPlotterTest, ZeroLengthMoveStillGoesToMotorSpace) {
    float position[3] = { 30, 40, 0 };
    float target[3]   = { 30, 40, 0 };
    ASSERT_TRUE(plotter.cartesian_to_motors(target, &pl_data, position));
    ASSERT_EQ(moves.size(), 1u);
    EXPECT_NEAR(moves[0].target[0], -(sqrt(20500.0) - sqrt(20000.0)), 1e-4);
}

TEST_F(WallPlotterTest, RejectedSegmentStopsTheMove) {
    float start[3]  = { 0, 0, 0 };
    float target[3] = { 60, 0, 0 };
    accept_moves    = false;
    EXPECT_FALSE(plotter.cartesian_to_motors(target, &pl_data, start));
    EXPECT_EQ(moves.size(), 1u);
}

// segment_length is the maximum, so the segment count is rounded up
TEST_F(WallPlotterTest, SegmentsNoLongerThanSegmentLength) {
    float start[3]  = { 0, 0, 0 };
    float target[3] = { 19, 0, 0 };
    plotter.cartesian_to_motors(target, &pl_data, start);
    EXPECT_EQ(moves.size(), 2u);
}
