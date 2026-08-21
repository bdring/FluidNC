// Test suite for is_file(), the one piece of FluidNCJsonParser.cpp's
// logic with no <Arduino.h> dependency, so it can be unit tested on the
// host separately from the rest of that (JsonListener-based) parser.
#include "gtest/gtest.h"
#include "is_file.h"

namespace {

    TEST(IsFile, ExactMatch) {
        EXPECT_TRUE(is_file("macrocfg.json", "macrocfg.json"));
    }

    TEST(IsFile, MatchesLastPathComponent) {
        EXPECT_TRUE(is_file("/sd/macros/macrocfg.json", "macrocfg.json"));
    }

    TEST(IsFile, NoMatchDifferentFile) {
        EXPECT_FALSE(is_file("/sd/preferences.json", "macrocfg.json"));
    }

    TEST(IsFile, NoMatchWhenFilenameIsOnlyAPrefix) {
        // "macrocfg.json.bak" contains "macrocfg.json" as a prefix, but
        // doesn't end with it.
        EXPECT_FALSE(is_file("/sd/macrocfg.json.bak", "macrocfg.json"));
    }

    TEST(IsFile, EmptyPath) {
        EXPECT_FALSE(is_file("", "macrocfg.json"));
    }

    TEST(IsFile, KnownLimitationEarlierOccurrenceHidesRealMatch) {
        // Ported as-is from the Python original: is_file() uses the
        // *first* occurrence of `filename` in `path`, so if `filename`
        // also appears earlier as a substring, a real trailing match can
        // be missed. This test documents that inherited behavior rather
        // than asserting it's correct.
        EXPECT_FALSE(is_file("abcxabc", "abc"));
    }

}  // namespace
