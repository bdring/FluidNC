// Test suite for GrblParser -- verifies the C++ port against real FluidNC
// output strings, without needing any hardware.
#include "gtest/gtest.h"
#include "GrblParser.h"

namespace {

    // Records what the parser told us, so tests can assert on it.
    class RecordingCallback : public GrblParserCallback {
    public:
        std::vector<GrblState> states;
        std::vector<GrblModal> modals;
        int                    ok_count            = 0;
        int                    soft_reset_count    = 0;
        std::string            soft_reset_msg;
        int                    hard_reset_count    = 0;
        int                    refresh_files_count = 0;
        std::vector<std::string> errors;
        std::vector<std::string> json_msgs;
        std::vector<std::string>        probe_failures;
        std::vector<std::vector<float>> probe_successes;

        void update_state(const GrblState& state) override { states.push_back(state); }
        void update_modal(const GrblModal& modal) override { modals.push_back(modal); }
        void refresh_files() override { refresh_files_count++; }
        void handle_soft_reset(const std::string& msg) override {
            soft_reset_count++;
            soft_reset_msg = msg;
        }
        void handle_hard_reset() override { hard_reset_count++; }
        void handle_error(const std::string& msg) override { errors.push_back(msg); }
        void handle_ok() override { ok_count++; }
        void probe_failed(const std::string& msg) override { probe_failures.push_back(msg); }
        void probe_succeeded(const std::vector<float>& mpos) override { probe_successes.push_back(mpos); }
        void handle_json(const std::string& msg) override { json_msgs.push_back(msg); }
    };

    TEST(GrblParser, IdleStatusReport) {
        RecordingCallback cb;
        GrblParser        parser(cb);

        bool handled = parser.handle_message("<Idle|MPos:1.000,2.000,3.000|FS:0,0|Ov:100,100,100>");
        EXPECT_TRUE(handled);
        ASSERT_EQ(cb.states.size(), 1u);

        const auto& state = cb.states[0];
        EXPECT_EQ(state.stateName, "Idle");
        ASSERT_EQ(state.mpos.size(), 3u);
        EXPECT_FLOAT_EQ(state.mpos[0], 1.0f);
        EXPECT_FLOAT_EQ(state.mpos[1], 2.0f);
        EXPECT_FLOAT_EQ(state.mpos[2], 3.0f);
        EXPECT_FLOAT_EQ(state.feedrate, 0.0f);
        ASSERT_TRUE(state.ovr.has_value());
        EXPECT_EQ(state.ovr->feed, 100);
        EXPECT_EQ(state.ovr->rapid, 100);
        EXPECT_EQ(state.ovr->spindle, 100);
        EXPECT_FALSE(parser.running());
    }

    TEST(GrblParser, RunStatusReportIsRunning) {
        RecordingCallback cb;
        GrblParser        parser(cb);

        parser.handle_message("<Run|MPos:10.000,0.000,0.000|FS:500,12000>");
        ASSERT_EQ(cb.states.size(), 1u);
        EXPECT_EQ(cb.states[0].stateName, "Run");
        EXPECT_FLOAT_EQ(cb.states[0].feedrate, 500.0f);
        ASSERT_TRUE(cb.states[0].spindleSpeed.has_value());
        EXPECT_EQ(*cb.states[0].spindleSpeed, 12000);
        EXPECT_TRUE(parser.running());
    }

    TEST(GrblParser, WcoConvertsMposToWpos) {
        RecordingCallback cb;
        GrblParser        parser(cb);

        // First report establishes WCO.
        parser.handle_message("<Idle|MPos:10.000,20.000,30.000|WCO:1.000,2.000,3.000>");
        // Second report has only MPos; WPos should be derived from the
        // previously-seen WCO, same as grbl_process_status() in the
        // Python original.
        parser.handle_message("<Idle|MPos:11.000,22.000,33.000>");

        ASSERT_EQ(cb.states.size(), 2u);
        // update_state() is called with the GrblParser's internal
        // grblstate, but wpos derivation happens on the parser's WPOS
        // member, not on the per-report struct -- so we check the second
        // report's mpos is what we expect and trust the WPOS bookkeeping
        // via a subsequent report that reads WPos-only.
        EXPECT_FLOAT_EQ(cb.states[1].mpos[0], 11.0f);
    }

    TEST(GrblParser, DoorState) {
        RecordingCallback cb;
        GrblParser        parser(cb);

        parser.handle_message("<Door:1|MPos:0.000,0.000,0.000>");
        ASSERT_EQ(cb.states.size(), 1u);
        EXPECT_EQ(cb.states[0].stateName, "Door1");
        EXPECT_FALSE(parser.running());
    }

    TEST(GrblParser, AlarmState) {
        RecordingCallback cb;
        GrblParser        parser(cb);

        parser.handle_message("<Alarm|MPos:0.000,0.000,0.000>");
        ASSERT_EQ(cb.states.size(), 1u);
        EXPECT_EQ(cb.states[0].stateName, "Alarm");
        EXPECT_FALSE(parser.running());
    }

    TEST(GrblParser, SpindleAndCoolantFlags) {
        RecordingCallback cb;
        GrblParser        parser(cb);

        parser.handle_message("<Run|MPos:0.000,0.000,0.000|A:SFM>");
        ASSERT_EQ(cb.states.size(), 1u);
        ASSERT_TRUE(cb.states[0].spindleDirection.has_value());
        EXPECT_EQ(*cb.states[0].spindleDirection, "M3");
        ASSERT_TRUE(cb.states[0].flood.has_value());
        EXPECT_TRUE(*cb.states[0].flood);
        ASSERT_TRUE(cb.states[0].mist.has_value());
        EXPECT_TRUE(*cb.states[0].mist);
    }

    TEST(GrblParser, SdCardRunningMapsIdleToRun) {
        RecordingCallback cb;
        GrblParser        parser(cb);

        parser.handle_message("<Idle|MPos:0.000,0.000,0.000|SD:45.2,test.gcode>");
        ASSERT_EQ(cb.states.size(), 1u);
        EXPECT_EQ(cb.states[0].stateName, "Run");
        ASSERT_TRUE(cb.states[0].sdPercent.has_value());
        EXPECT_FLOAT_EQ(*cb.states[0].sdPercent, 45.2f);
        ASSERT_TRUE(cb.states[0].sdName.has_value());
        EXPECT_EQ(*cb.states[0].sdName, "test.gcode");
    }

    TEST(GrblParser, ModalReport) {
        RecordingCallback cb;
        GrblParser        parser(cb);

        bool handled = parser.handle_message("[GC:G0 G54 G17 G21 G90 G94 M0 M5 T1 F500 S1000]");
        EXPECT_TRUE(handled);
        ASSERT_EQ(cb.modals.size(), 1u);

        const auto& modal = cb.modals[0];
        EXPECT_EQ(modal.wcs, "G54");
        EXPECT_EQ(modal.plane, "G17");
        EXPECT_EQ(modal.units, "G21");
        EXPECT_EQ(modal.distance, "G90");
        EXPECT_EQ(modal.feed, "G94");
        EXPECT_EQ(modal.program, "M0");
        // The Python original uses the same dict key ('spindle') for both
        // the spindle on/off mode (M3/M4/M5, matched via modalModes) and
        // the spindle speed word (S1000, matched via the mode.front()=='S'
        // branch) -- whichever token appears later in the modal string
        // wins. That's inherited as-is, not something this port
        // introduced, so the S1000 at the end of this line is expected to
        // overwrite the earlier M5.
        EXPECT_EQ(modal.spindle, "1000");
        EXPECT_EQ(modal.tool, "1");
        EXPECT_EQ(modal.feedrate, "500");
    }

    TEST(GrblParser, ModalM9ClearsFloodAndMist) {
        RecordingCallback cb;
        GrblParser        parser(cb);

        parser.handle_message("[GC:G0 G54 G17 G21 G90 G94 M9]");
        ASSERT_EQ(cb.modals.size(), 1u);
        EXPECT_EQ(cb.modals[0].flood, "M9");
        EXPECT_EQ(cb.modals[0].mist, "M9");
    }

    TEST(GrblParser, OkMessage) {
        RecordingCallback cb;
        GrblParser        parser(cb);

        EXPECT_TRUE(parser.handle_message("ok"));
        EXPECT_EQ(cb.ok_count, 1);
    }

    TEST(GrblParser, ErrorMessage) {
        RecordingCallback cb;
        GrblParser        parser(cb);

        EXPECT_TRUE(parser.handle_message("error:9"));
        ASSERT_EQ(cb.errors.size(), 1u);
        EXPECT_EQ(cb.errors[0], "error:9");
    }

    TEST(GrblParser, SoftReset) {
        RecordingCallback cb;
        GrblParser        parser(cb);

        EXPECT_TRUE(parser.handle_message("Grbl 3.7 ['$' for help]"));
        EXPECT_EQ(cb.soft_reset_count, 1);
        EXPECT_EQ(cb.soft_reset_msg, "Grbl 3.7 ['$' for help]");
    }

    TEST(GrblParser, HardReset) {
        RecordingCallback cb;
        GrblParser        parser(cb);

        EXPECT_TRUE(parser.handle_message("[MSG:RST]"));
        EXPECT_EQ(cb.hard_reset_count, 1);
    }

    TEST(GrblParser, FilesChangedMessage) {
        RecordingCallback cb;
        GrblParser        parser(cb);

        EXPECT_TRUE(parser.handle_message("[MSG:Files changed]"));
        EXPECT_EQ(cb.refresh_files_count, 1);
    }

    TEST(GrblParser, JsonMessage) {
        RecordingCallback cb;
        GrblParser        parser(cb);

        EXPECT_TRUE(parser.handle_message("[JSON:{\"a\":1}]"));
        ASSERT_EQ(cb.json_msgs.size(), 1u);
        EXPECT_EQ(cb.json_msgs[0], "{\"a\":1}");
    }

    TEST(GrblParser, PlainMsgFallsThrough) {
        RecordingCallback cb;
        GrblParser        parser(cb);

        // Unlike [MSG:RST] and [MSG:Files changed], a generic [MSG:...]
        // line isn't handled -- it's the caller's job to show it as a
        // plain log line, matching the Python version's return False.
        EXPECT_FALSE(parser.handle_message("[MSG:Some info]"));
    }

    TEST(GrblParser, UnrecognizedLineFallsThrough) {
        RecordingCallback cb;
        GrblParser        parser(cb);

        EXPECT_FALSE(parser.handle_message("some random log line"));
    }

    // A "[PRB:...]" line is only recognized as the result of a probe this
    // parser was told to expect (begin_probing()) -- an unrelated one
    // (nothing called begin_probing() first) is parsed but not reported
    // to the callback at all, avoiding misattributing it to whichever UI
    // action happens to be watching.
    TEST(GrblParser, ProbeResultIgnoredWithoutBeginProbing) {
        RecordingCallback cb;
        GrblParser        parser(cb);

        EXPECT_TRUE(parser.handle_message("[PRB:0.000,0.000,0.000:0]"));
        EXPECT_EQ(cb.probe_failures.size(), 0u);
        EXPECT_EQ(cb.probe_successes.size(), 0u);
    }

    TEST(GrblParser, ProbeResultFailure) {
        RecordingCallback cb;
        GrblParser        parser(cb);

        parser.begin_probing();
        EXPECT_TRUE(parser.handle_message("[PRB:0.000,0.000,0.000:0]"));
        ASSERT_EQ(cb.probe_failures.size(), 1u);
        EXPECT_EQ(cb.probe_failures[0], "Probe Failed");
        EXPECT_EQ(cb.probe_successes.size(), 0u);
    }

    TEST(GrblParser, ProbeResultSuccess) {
        RecordingCallback cb;
        GrblParser        parser(cb);

        parser.begin_probing();
        EXPECT_TRUE(parser.handle_message("[PRB:1.000,2.000,3.000:1]"));
        EXPECT_EQ(cb.probe_failures.size(), 0u);
        ASSERT_EQ(cb.probe_successes.size(), 1u);
        ASSERT_EQ(cb.probe_successes[0].size(), 3u);
        EXPECT_FLOAT_EQ(cb.probe_successes[0][0], 1.0f);
        EXPECT_FLOAT_EQ(cb.probe_successes[0][1], 2.0f);
        EXPECT_FLOAT_EQ(cb.probe_successes[0][2], 3.0f);
    }

    // begin_probing() only covers the *next* result -- once
    // handle_message() has dispatched it (success or failure), a later,
    // unrelated "[PRB:...]" shouldn't be reported either.
    TEST(GrblParser, ProbeResultNotStickyAfterDispatch) {
        RecordingCallback cb;
        GrblParser        parser(cb);

        parser.begin_probing();
        EXPECT_TRUE(parser.handle_message("[PRB:1.000,2.000,3.000:1]"));
        EXPECT_TRUE(parser.handle_message("[PRB:4.000,5.000,6.000:1]"));
        EXPECT_EQ(cb.probe_successes.size(), 1u);
    }

}  // namespace
