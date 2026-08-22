// Test suite for Toolpath -- verifies the C++ port of ESP3D-WEBUI's
// tablet/src/tablet/toolpath.js against representative G-code lines,
// without needing any hardware.
#include "gtest/gtest.h"
#include "Toolpath.h"

namespace {

    struct Segment {
        std::string   motion;
        ToolpathPoint start;
        ToolpathPoint end;
    };

    struct ArcSegment {
        std::string   motion;
        ToolpathPoint start;
        ToolpathPoint end;
        ToolpathPoint center;
        int           rotations;
    };

    class RecordingCallback : public ToolpathCallback {
    public:
        std::vector<Segment>    lines;
        std::vector<ArcSegment> arcs;

        void addLine(const ToolpathModal& modal, const ToolpathPoint& start, const ToolpathPoint& end) override {
            lines.push_back({ modal.motion, start, end });
        }
        void addArcCurve(const ToolpathModal& modal, const ToolpathPoint& start, const ToolpathPoint& end,
                          const ToolpathPoint& center, int rotations) override {
            arcs.push_back({ modal.motion, start, end, center, rotations });
        }
    };

    constexpr double kEps = 1e-9;

    TEST(Toolpath, SimpleG1Line) {
        RecordingCallback cb;
        Toolpath          tp(cb);
        tp.loadFromLines({ "G1 X10 Y20 Z0" });

        ASSERT_EQ(cb.lines.size(), 1u);
        EXPECT_EQ(cb.lines[0].motion, "G1");
        EXPECT_NEAR(cb.lines[0].start.x, 0, kEps);
        EXPECT_NEAR(cb.lines[0].end.x, 10, kEps);
        EXPECT_NEAR(cb.lines[0].end.y, 20, kEps);
    }

    TEST(Toolpath, G0ThenG1TracksPositionAcrossLines) {
        RecordingCallback cb;
        Toolpath          tp(cb);
        tp.loadFromLines({ "G0 X5 Y5", "G1 X10 Y5" });

        ASSERT_EQ(cb.lines.size(), 2u);
        EXPECT_EQ(cb.lines[0].motion, "G0");
        EXPECT_NEAR(cb.lines[1].start.x, 5, kEps);
        EXPECT_NEAR(cb.lines[1].end.x, 10, kEps);
    }

    TEST(Toolpath, BareCoordinateLineContinuesPreviousMotionMode) {
        RecordingCallback cb;
        Toolpath          tp(cb);
        // Matches simple-interpreter.js's documented example: a line with
        // no G-word reuses the last motion mode.
        tp.loadFromLines({ "G1 X10 Y0", "X10 Y10", "Y0" });

        ASSERT_EQ(cb.lines.size(), 3u);
        EXPECT_NEAR(cb.lines[1].end.x, 10, kEps);
        EXPECT_NEAR(cb.lines[1].end.y, 10, kEps);
        EXPECT_NEAR(cb.lines[2].end.x, 10, kEps);
        EXPECT_NEAR(cb.lines[2].end.y, 0, kEps);
    }

    TEST(Toolpath, RelativeDistanceG91) {
        RecordingCallback cb;
        Toolpath          tp(cb);
        tp.loadFromLines({ "G1 X10 Y0", "G91", "G1 X5 Y5" });

        ASSERT_EQ(cb.lines.size(), 2u);
        EXPECT_NEAR(cb.lines[1].start.x, 10, kEps);
        EXPECT_NEAR(cb.lines[1].end.x, 15, kEps);
        EXPECT_NEAR(cb.lines[1].end.y, 5, kEps);
    }

    TEST(Toolpath, InchUnitsG20ConvertToMM) {
        RecordingCallback cb;
        Toolpath          tp(cb);
        tp.loadFromLines({ "G20", "G1 X1" });

        ASSERT_EQ(cb.lines.size(), 1u);
        EXPECT_NEAR(cb.lines[0].end.x, 25.4, 1e-6);
    }

    TEST(Toolpath, ArcG2InXYPlane) {
        RecordingCallback cb;
        Toolpath          tp(cb);
        // Quarter circle: start (10,0), center offset I=-10,J=0 -> center (0,0), end (0,10).
        tp.loadFromLines({ "G1 X10 Y0", "G2 X0 Y10 I-10 J0" });

        ASSERT_EQ(cb.arcs.size(), 1u);
        EXPECT_EQ(cb.arcs[0].motion, "G2");
        EXPECT_NEAR(cb.arcs[0].start.x, 10, kEps);
        EXPECT_NEAR(cb.arcs[0].center.x, 0, kEps);
        EXPECT_NEAR(cb.arcs[0].center.y, 0, kEps);
        EXPECT_NEAR(cb.arcs[0].end.x, 0, kEps);
        EXPECT_NEAR(cb.arcs[0].end.y, 10, kEps);
    }

    TEST(Toolpath, G92SetsOffsetAppliedToLaterMoves) {
        RecordingCallback cb;
        Toolpath          tp(cb);
        // At physical position (10,0), declare it to be (0,0); a
        // subsequent absolute move to (5,0) should be offset by +10.
        tp.loadFromLines({ "G1 X10 Y0", "G92 X0 Y0", "G1 X5 Y0" });

        ASSERT_EQ(cb.lines.size(), 2u);
        EXPECT_NEAR(cb.lines[1].start.x, 10, kEps);  // 0 (internal pos) + 10 (g92 offset)
        EXPECT_NEAR(cb.lines[1].end.x, 15, kEps);    // 5 (internal pos) + 10 (g92 offset)
    }

    TEST(Toolpath, CommentsAndWhitespaceAreStripped) {
        RecordingCallback cb;
        Toolpath          tp(cb);
        tp.loadFromLines({ "G1 X10 (move to ten) Y20 ; trailing comment" });

        ASSERT_EQ(cb.lines.size(), 1u);
        EXPECT_NEAR(cb.lines[0].end.x, 10, kEps);
        EXPECT_NEAR(cb.lines[0].end.y, 20, kEps);
    }

    TEST(Toolpath, DollarLineIsSkipped) {
        RecordingCallback cb;
        Toolpath          tp(cb);
        tp.loadFromLines({ "$Files/ListGCode=/", "G1 X10" });

        ASSERT_EQ(cb.lines.size(), 1u);
        EXPECT_NEAR(cb.lines[0].end.x, 10, kEps);
    }

    TEST(Toolpath, ExpressionLineIsSkippedNotMisparsed) {
        RecordingCallback cb;
        Toolpath          tp(cb);
        // No expression evaluator (see Toolpath.h) -- the whole line is
        // abandoned once '#' is seen, rather than emitting a bogus move.
        tp.loadFromLines({ "#<myvar>=10", "G1 X10 Y0" });

        ASSERT_EQ(cb.lines.size(), 1u);
        EXPECT_NEAR(cb.lines[0].end.x, 10, kEps);
    }

    TEST(Toolpath, G0RapidColorHintViaModalMotion) {
        RecordingCallback cb;
        Toolpath          tp(cb);
        tp.loadFromLines({ "G0 X10 Y0", "G1 X20 Y0" });

        ASSERT_EQ(cb.lines.size(), 2u);
        EXPECT_EQ(cb.lines[0].motion, "G0");
        EXPECT_EQ(cb.lines[1].motion, "G1");
    }

}  // namespace
