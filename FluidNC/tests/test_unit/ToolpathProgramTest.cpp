// Test suite for matchSubFileRun()/expandProgram() -- verifies the C++
// port of ESP3D-WEBUI's tablet/src/tablet/subfile.js.
#include "gtest/gtest.h"
#include "ToolpathProgram.h"

namespace {

    TEST(ToolpathProgram, MatchSdRunBareName) {
        auto ref = matchSubFileRun("$SD/RUN=foo.gcode");
        ASSERT_TRUE(ref.has_value());
        EXPECT_EQ(ref->qualifiedPath, "/sd/foo.gcode");
    }

    TEST(ToolpathProgram, MatchIsCaseInsensitiveOnCommandOnly) {
        auto ref = matchSubFileRun("$sd/run=Foo.NC");
        ASSERT_TRUE(ref.has_value());
        EXPECT_EQ(ref->qualifiedPath, "/sd/Foo.NC");  // filename case preserved
    }

    TEST(ToolpathProgram, MatchLocalfsRunBareName) {
        auto ref = matchSubFileRun("$LOCALFS/RUN=bar.gcode");
        ASSERT_TRUE(ref.has_value());
        EXPECT_EQ(ref->qualifiedPath, "/localfs/bar.gcode");
    }

    TEST(ToolpathProgram, MatchAbsoluteNamePassesThroughUnchanged) {
        auto ref = matchSubFileRun("$SD/RUN=/macros/foo.gcode");
        ASSERT_TRUE(ref.has_value());
        EXPECT_EQ(ref->qualifiedPath, "/macros/foo.gcode");
    }

    TEST(ToolpathProgram, MatchExplicitOtherVolumePassesThroughUnchanged) {
        auto ref = matchSubFileRun("$SD/RUN=/localfs/foo.gcode");
        ASSERT_TRUE(ref.has_value());
        EXPECT_EQ(ref->qualifiedPath, "/localfs/foo.gcode");
    }

    TEST(ToolpathProgram, NoMatchOnOrdinaryGcodeLine) {
        EXPECT_FALSE(matchSubFileRun("G1 X10 Y0").has_value());
    }

    TEST(ToolpathProgram, NoMatchOnEmptyName) {
        EXPECT_FALSE(matchSubFileRun("$SD/RUN=").has_value());
    }

    TEST(ToolpathProgram, ExpandProgramPassesThroughOrdinaryLines) {
        auto out = expandProgram({ "G1 X10 Y0", "G1 X20 Y0" }, {});
        ASSERT_EQ(out.size(), 2u);
        EXPECT_EQ(out[0].kind, ToolpathProgramLine::Kind::Text);
        EXPECT_EQ(out[0].text, "G1 X10 Y0");
        EXPECT_EQ(out[1].text, "G1 X20 Y0");
    }

    TEST(ToolpathProgram, ExpandProgramSplicesInSubFileBracketedByJobScope) {
        std::map<std::string, std::vector<std::string>> cache = {
            { "/sd/sub.gcode", { "G1 X1 Y0", "G1 X2 Y0" } },
        };
        auto out = expandProgram({ "G0 X0 Y0", "$sd/run=sub.gcode", "G0 X9 Y9" }, cache);

        ASSERT_EQ(out.size(), 6u);
        EXPECT_EQ(out[0].text, "G0 X0 Y0");
        EXPECT_EQ(out[1].kind, ToolpathProgramLine::Kind::PushJobScope);
        EXPECT_EQ(out[2].text, "G1 X1 Y0");
        EXPECT_EQ(out[3].text, "G1 X2 Y0");
        EXPECT_EQ(out[4].kind, ToolpathProgramLine::Kind::PopJobScope);
        EXPECT_EQ(out[5].text, "G0 X9 Y9");
    }

    TEST(ToolpathProgram, ExpandProgramRecursesIntoNestedSubFile) {
        std::map<std::string, std::vector<std::string>> cache = {
            { "/sd/a.gcode", { "$sd/run=b.gcode" } },
            { "/sd/b.gcode", { "G1 X1 Y0" } },
        };
        auto out = expandProgram({ "$sd/run=a.gcode" }, cache);

        // push(a), push(b), "G1 X1 Y0", pop(b), pop(a)
        ASSERT_EQ(out.size(), 5u);
        EXPECT_EQ(out[0].kind, ToolpathProgramLine::Kind::PushJobScope);
        EXPECT_EQ(out[1].kind, ToolpathProgramLine::Kind::PushJobScope);
        EXPECT_EQ(out[2].text, "G1 X1 Y0");
        EXPECT_EQ(out[3].kind, ToolpathProgramLine::Kind::PopJobScope);
        EXPECT_EQ(out[4].kind, ToolpathProgramLine::Kind::PopJobScope);
    }

    TEST(ToolpathProgram, ExpandProgramMissingCacheEntryExpandsToEmptyBody) {
        auto out = expandProgram({ "$sd/run=missing.gcode" }, {});
        ASSERT_EQ(out.size(), 2u);
        EXPECT_EQ(out[0].kind, ToolpathProgramLine::Kind::PushJobScope);
        EXPECT_EQ(out[1].kind, ToolpathProgramLine::Kind::PopJobScope);
    }

    TEST(ToolpathProgram, ExpandProgramBreaksReferenceCycle) {
        std::map<std::string, std::vector<std::string>> cache = {
            { "/sd/a.gcode", { "$sd/run=b.gcode" } },
            { "/sd/b.gcode", { "$sd/run=a.gcode" } },
        };
        // Must terminate rather than recurse forever.
        auto out = expandProgram({ "$sd/run=a.gcode" }, cache);
        EXPECT_GT(out.size(), 0u);
    }

}  // namespace
