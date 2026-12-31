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

    TEST(Toolpath, NamedParamAssignmentDoesNotEmitAMove) {
        RecordingCallback cb;
        Toolpath          tp(cb);
        tp.loadFromLines({ "#<myvar>=10", "G1 X10 Y0" });

        ASSERT_EQ(cb.lines.size(), 1u);
        EXPECT_NEAR(cb.lines[0].end.x, 10, kEps);
    }

    TEST(Toolpath, NamedParamAssignmentIsReadBackByLaterLine) {
        RecordingCallback cb;
        Toolpath          tp(cb);
        tp.loadFromLines({ "#<myvar>=15", "G1 X#<myvar> Y0" });

        ASSERT_EQ(cb.lines.size(), 1u);
        EXPECT_NEAR(cb.lines[0].end.x, 15, kEps);
    }

    TEST(Toolpath, AssignmentIsDeferredUntilAfterTheWholeLineParses) {
        RecordingCallback cb;
        Toolpath          tp(cb);
        // The right-hand side must see the OLD value of #<n>, not one
        // already updated earlier on the same line.
        tp.loadFromLines({ "#<n>=5", "#<n>=[#<n>+1]", "G1 X#<n> Y0" });

        ASSERT_EQ(cb.lines.size(), 1u);
        EXPECT_NEAR(cb.lines[0].end.x, 6, kEps);
    }

    TEST(Toolpath, NumberedParamAssignmentAndArithmeticExpression) {
        RecordingCallback cb;
        Toolpath          tp(cb);
        tp.loadFromLines({ "#100=3", "G1 X[#100*2+1] Y0" });

        ASSERT_EQ(cb.lines.size(), 1u);
        EXPECT_NEAR(cb.lines[0].end.x, 7, kEps);
    }

    TEST(Toolpath, ExpressionWithUnaryFunctionAndPrecedence) {
        RecordingCallback cb;
        Toolpath          tp(cb);
        tp.loadFromLines({ "G1 X[2+3*4] Y[SQRT[16]]" });

        ASSERT_EQ(cb.lines.size(), 1u);
        EXPECT_NEAR(cb.lines[0].end.x, 14, kEps);  // precedence: 3*4 before +2
        EXPECT_NEAR(cb.lines[0].end.y, 4, kEps);
    }

    TEST(Toolpath, IfElseFlowControlSelectsBranch) {
        RecordingCallback cb;
        Toolpath          tp(cb);
        tp.loadFromLines({
            "#<n>=1",
            "O100 IF [#<n> EQ 1]",
            "G1 X1 Y0",
            "O100 ELSE",
            "G1 X2 Y0",
            "O100 ENDIF",
        });

        ASSERT_EQ(cb.lines.size(), 1u);
        EXPECT_NEAR(cb.lines[0].end.x, 1, kEps);
    }

    TEST(Toolpath, WhileLoopRepeatsBody) {
        RecordingCallback cb;
        Toolpath          tp(cb);
        tp.loadFromLines({
            "#<i>=0",
            "O200 WHILE [#<i> LT 3]",
            "G1 X[#<i>] Y0",
            "#<i>=[#<i>+1]",
            "O200 ENDWHILE",
        });

        ASSERT_EQ(cb.lines.size(), 3u);
        EXPECT_NEAR(cb.lines[0].end.x, 0, kEps);
        EXPECT_NEAR(cb.lines[1].end.x, 1, kEps);
        EXPECT_NEAR(cb.lines[2].end.x, 2, kEps);
    }

    TEST(Toolpath, EndlessLoopStopsAtBudget) {
        RecordingCallback cb;
        Toolpath          tp(cb);
        EXPECT_FALSE(tp.loadFromLines({
            "O100 DO",
            "G0 X1 Y0",
            "O100 WHILE [1]",
        }));
        EXPECT_TRUE(tp.loadFromLines({ "G0 X1 Y0" }));
    }

    TEST(Toolpath, RepeatLoopRunsFixedCount) {
        RecordingCallback cb;
        Toolpath          tp(cb);
        tp.loadFromLines({
            "O300 REPEAT [3]",
            "G0 X1 Y0",
            "O300 ENDREPEAT",
        });

        ASSERT_EQ(cb.lines.size(), 3u);
    }

    TEST(Toolpath, SystemParamReflectsCurrentPosition) {
        RecordingCallback cb;
        Toolpath          tp(cb);
        tp.loadFromLines({ "G1 X10 Y20", "G1 X[#<_x>+1] Y[#<_y>+1]" });

        ASSERT_EQ(cb.lines.size(), 2u);
        EXPECT_NEAR(cb.lines[1].end.x, 11, kEps);
        EXPECT_NEAR(cb.lines[1].end.y, 21, kEps);
    }

    TEST(Toolpath, ProgramWithPushPopJobScopeIsolatesLocalParams) {
        RecordingCallback cb;
        Toolpath          tp(cb);
        // Two "files" both using #<row> as a private scratch variable --
        // the inner scope's assignment must not leak back to the outer one.
        std::vector<ToolpathProgramLine> program = {
            ToolpathProgramLine::line("#<row>=1"),
            ToolpathProgramLine::pushJobScope(),
            ToolpathProgramLine::line("#<row>=99"),
            ToolpathProgramLine::popJobScope(),
            ToolpathProgramLine::line("G1 X#<row> Y0"),
        };
        tp.loadProgram(program);

        ASSERT_EQ(cb.lines.size(), 1u);
        EXPECT_NEAR(cb.lines[0].end.x, 1, kEps);
    }

    TEST(Toolpath, G0RapidColorHintViaModalMotion) {
        RecordingCallback cb;
        Toolpath          tp(cb);
        tp.loadFromLines({ "G0 X10 Y0", "G1 X20 Y0" });

        ASSERT_EQ(cb.lines.size(), 2u);
        EXPECT_EQ(cb.lines[0].motion, "G0");
        EXPECT_EQ(cb.lines[1].motion, "G1");
    }

    // The tablet's Probe Wizard saves #<_incremental> before a sequence that
    // switches to G91, then restores the mode with G[90+#<saved>]. The move
    // after the sequence must see whichever mode was in effect before it.
    TEST(Toolpath, IncrementalSaveRestoreViaExpressionGWord) {
        for (bool startIncremental : { false, true }) {
            RecordingCallback cb;
            Toolpath          tp(cb);
            tp.loadFromLines({ "G0 X10 Y0",
                               startIncremental ? "G91" : "G90",
                               "#<saved_incremental>=#<_incremental>",
                               "G91 G0 X-2",
                               "G[90+#<saved_incremental>]",
                               "G0 X20" });

            ASSERT_EQ(cb.lines.size(), 3u);
            EXPECT_NEAR(cb.lines[2].start.x, 8, kEps);
            // G90 restored: absolute X20. G91 restored: 8 + 20.
            EXPECT_NEAR(cb.lines[2].end.x, startIncremental ? 28 : 20, kEps) << "startIncremental=" << startIncremental;
        }
    }

    TEST(Toolpath, ModalSystemParams) {
        RecordingCallback cb;
        Toolpath          tp(cb);
        tp.loadFromLines({ "G1 X#<_absolute> Y#<_metric>",
                           "G91 G20",
                           "G1 X#<_incremental> Y#<_imperial>" });

        ASSERT_EQ(cb.lines.size(), 2u);
        EXPECT_NEAR(cb.lines[0].end.x, 1, kEps);
        EXPECT_NEAR(cb.lines[0].end.y, 1, kEps);
        // Relative inch move of X1 Y1 from (1,1) mm
        EXPECT_NEAR(cb.lines[1].end.x, 1 + 25.4, kEps);
        EXPECT_NEAR(cb.lines[1].end.y, 1 + 25.4, kEps);
    }

}  // namespace
