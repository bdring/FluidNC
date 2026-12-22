// Checks that every kinematic system should pass.
#include <gtest/gtest.h>

#include "KinematicsHarness.h"

#include "Kinematics/Cartesian.h"
#include "Kinematics/CoreXY.h"
#include "Kinematics/Midtbot.h"
#include "Kinematics/ParallelDelta.h"
#include "Kinematics/WallPlotter.h"

#include <cmath>
#include <memory>
#include <optional>

using namespace KinematicsHarness;

namespace {
    struct System {
        const char* name;
        ::Kinematics::KinematicSystem* (*create)(const char*);
        Settings settings;

        // A box of reachable cartesian positions to test within
        std::array<float, 3> low;
        std::array<float, 3> high;

        // Longest allowed segment, measured over the first segment_axes axes.
        // Zero for a system that does not segment moves.
        float max_segment;
        int   segment_axes;

        std::optional<std::array<float, 3>> unreachable;
    };

    template <typename T>
    ::Kinematics::KinematicSystem* make(const char* name) {
        return new T(name);
    }

    // Add new kinematic systems here
    const System systems[] = {
        { "Cartesian", make<::Kinematics::Cartesian>, {}, { -100, -100, -50 }, { 100, 100, 50 }, 0, 0, {} },
        { "CoreXY", make<::Kinematics::CoreXY>, {}, { -100, -100, -50 }, { 100, 100, 50 }, 0, 0, {} },
        { "Midtbot", make<::Kinematics::Midtbot>, {}, { -100, -100, -50 }, { 100, 100, 50 }, 0, 0, {} },
        { "WallPlotter",
          make<::Kinematics::WallPlotter>,
          { { "left_anchor_x", -250 }, { "right_anchor_x", 250 }, { "left_anchor_y", 200 }, { "right_anchor_y", 200 } },
          { -150, -200, -10 },
          { 150, 100, 10 },
          10,
          2,
          {} },
        { "ParallelDelta",
          make<::Kinematics::ParallelDelta>,
          { { "kinematic_segment_len_mm", 2 } },
          { -30, -30, -140 },
          { 30, 30, -110 },
          2,
          3,
          std::array<float, 3> { 0, 0, -400 } },
    };

    // How far the tool may stray from a straight line, mm
    constexpr float line_tolerance = 0.5;

    float distance(const Pose& a, const Pose& b, int axes = n_axis) {
        float sum = 0;
        for (int i = 0; i < axes; i++) {
            sum += (a[i] - b[i]) * (a[i] - b[i]);
        }
        return std::sqrt(sum);
    }

    float distance_from_line(const Pose& p, const Pose& start, const Pose& end) {
        float along = 0, length2 = 0;
        for (int i = 0; i < n_axis; i++) {
            along += (p[i] - start[i]) * (end[i] - start[i]);
            length2 += (end[i] - start[i]) * (end[i] - start[i]);
        }
        float t = length2 ? std::fmin(1.0f, std::fmax(0.0f, along / length2)) : 0;
        Pose  nearest {};
        for (int i = 0; i < n_axis; i++) {
            nearest[i] = start[i] + t * (end[i] - start[i]);
        }
        return distance(p, nearest);
    }

    class Conformance : public ::testing::TestWithParam<System> {
    protected:
        std::unique_ptr<::Kinematics::KinematicSystem> kinematics;
        plan_line_data_t                               pl_data {};
        static constexpr float                         feed = 1000;

        void SetUp() override {
            reset();
            kinematics.reset(GetParam().create(GetParam().name));
            configure(*kinematics, GetParam().settings);
            kinematics->init();
        }

        // A position given as fractions of the way across the test box
        Pose at(float x, float y, float z, float a = 0) {
            float fraction[3] = { x, y, z };
            Pose  p {};
            for (int i = 0; i < 3; i++) {
                p[i] = GetParam().low[i] + fraction[i] * (GetParam().high[i] - GetParam().low[i]);
            }
            p[3] = a;
            return p;
        }

        Pose to_motors(Pose cartesian) {
            Pose motors {};
            EXPECT_TRUE(kinematics->transform_cartesian_to_motors(motors.data(), cartesian.data()));
            return motors;
        }
        Pose to_cartesian(Pose motors) {
            Pose cartesian {};
            kinematics->motors_to_cartesian(cartesian.data(), motors.data(), axis_t(n_axis));
            return cartesian;
        }

        bool move(Pose from, Pose to) {
            pl_data.feed_rate = feed;
            return kinematics->cartesian_to_motors(to.data(), &pl_data, from.data());
        }

        // Some systems remember where the last move ended, so travel to the start
        // of the move under test from where the motors are at init
        void go_to(const Pose& start) {
            ASSERT_TRUE(move(to_cartesian(Pose {}), start));
            moves.clear();
        }

        std::vector<std::pair<Pose, Pose>> test_moves() {
            std::vector<std::pair<Pose, Pose>> result = {
                { at(0.1f, 0.2f, 0.3f), at(0.9f, 0.8f, 0.6f, 20) },
                { at(0.9f, 0.1f, 0.5f), at(0.1f, 0.9f, 0.5f) },
                { at(0.5f, 0.5f, 0.1f), at(0.5f, 0.5f, 0.9f) },
                { at(0.0f, 1.0f, 0.5f), at(1.0f, 1.0f, 0.5f) },
            };
            // Just under two segments long, to catch a segment count that rounds down
            if (GetParam().max_segment) {
                Pose start = at(0.5f, 0.5f, 0.5f);
                Pose end   = start;
                end[0] += 1.9f * GetParam().max_segment;
                result.push_back({ start, end });
            }
            return result;
        }
    };
}

TEST_P(Conformance, TransformsRoundTrip) {
    for (int i = 0; i <= 8; i++) {
        for (int j = 0; j <= 8; j++) {
            for (int k = 0; k <= 4; k++) {
                Pose in  = at(i / 8.0f, j / 8.0f, k / 4.0f, 7);
                Pose out = to_cartesian(to_motors(in));
                ASSERT_LT(distance(in, out), 0.01) << "at " << in[0] << "," << in[1] << "," << in[2];
            }
        }
    }
}

TEST_P(Conformance, MoveEndsOnTarget) {
    for (auto const& [start, target] : test_moves()) {
        go_to(start);
        ASSERT_TRUE(move(start, target));
        ASSERT_FALSE(moves.empty());
        EXPECT_LT(distance(moves.back().motors, to_motors(target)), 0.01);
    }
}

// The motors run linearly between planned points, so check midway as well
TEST_P(Conformance, ToolFollowsStraightLine) {
    for (auto const& [start, target] : test_moves()) {
        go_to(start);
        ASSERT_TRUE(move(start, target));
        Pose previous = to_motors(start);
        for (auto const& m : moves) {
            Pose middle {};
            for (int i = 0; i < n_axis; i++) {
                middle[i] = (previous[i] + m.motors[i]) / 2;
            }
            EXPECT_LT(distance_from_line(to_cartesian(middle), start, target), line_tolerance);
            EXPECT_LT(distance_from_line(to_cartesian(m.motors), start, target), 0.01);
            previous = m.motors;
        }
    }
}

TEST_P(Conformance, SegmentsAreShortEnough) {
    if (!GetParam().max_segment) {
        GTEST_SKIP() << "does not segment moves";
    }
    for (auto const& [start, target] : test_moves()) {
        go_to(start);
        ASSERT_TRUE(move(start, target));
        Pose previous = start;
        for (auto const& m : moves) {
            Pose here = to_cartesian(m.motors);
            EXPECT_LE(distance(previous, here, GetParam().segment_axes), GetParam().max_segment * 1.001);
            previous = here;
        }
    }
}

// Each segment should take the time its cartesian length takes at the programmed feed
TEST_P(Conformance, FeedRateIsCompensated) {
    for (auto const& [start, target] : test_moves()) {
        go_to(start);
        ASSERT_TRUE(move(start, target));
        Pose  previous = to_motors(start);
        float time     = 0;
        for (auto const& m : moves) {
            time += distance(previous, m.motors) / m.feed_rate;
            previous = m.motors;
        }
        float expected = distance(start, target) / feed;
        EXPECT_NEAR(time, expected, expected * 0.01);
    }
}

TEST_P(Conformance, RapidFeedIsLeftAlone) {
    auto [start, target] = test_moves()[0];
    go_to(start);
    pl_data.motion.rapidMotion = 1;
    ASSERT_TRUE(move(start, target));
    for (auto const& m : moves) {
        EXPECT_FLOAT_EQ(m.feed_rate, feed);
    }
}

TEST_P(Conformance, ZeroLengthMoveIsInMotorSpace) {
    Pose here = at(0.7f, 0.6f, 0.4f, 3);
    go_to(here);
    ASSERT_TRUE(move(here, here));
    ASSERT_EQ(moves.size(), 1u);
    EXPECT_LT(distance(moves[0].motors, to_motors(here)), 0.01);
}

TEST_P(Conformance, RejectedSegmentStopsTheMove) {
    auto [start, target] = test_moves()[0];
    go_to(start);
    accept_moves = false;
    EXPECT_FALSE(move(start, target));
    EXPECT_EQ(moves.size(), 1u);
}

TEST_P(Conformance, UnreachableTargetIsRejected) {
    if (!GetParam().unreachable) {
        GTEST_SKIP() << "no unreachable point given";
    }
    Pose start  = at(0.5f, 0.5f, 0.5f);
    Pose target = start;
    std::copy(GetParam().unreachable->begin(), GetParam().unreachable->end(), target.begin());
    go_to(start);
    Pose motors {};
    EXPECT_FALSE(kinematics->transform_cartesian_to_motors(motors.data(), target.data()));
    EXPECT_FALSE(move(start, target));
    EXPECT_TRUE(moves.empty());
}

INSTANTIATE_TEST_SUITE_P(Kinematics, Conformance, ::testing::ValuesIn(systems), [](auto const& info) { return std::string(info.param.name); });
