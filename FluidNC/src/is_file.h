// Copyright (c) 2026 Mitch Bradley
// Use of this source code is governed by a GPLv3 license that can be found in the LICENSE file.

// Kept in its own translation unit, separate from FluidNCJsonParser.cpp,
// specifically so it has zero dependency on <Arduino.h> (which
// FluidNCJsonParser.cpp pulls in transitively via JsonListener.h) and can
// be unit tested on the host -- see tests/test_unit/IsFileTest.cpp.
#pragma once

#include <string_view>

// True if `filename` is an exact match for the last path component of
// `path` (e.g. is_file("/sd/macros/macrocfg.json", "macrocfg.json") is
// true, is_file("/sd/macrocfg.json.bak", "macrocfg.json") is false).
// Ported from Tablet7's fluidnc_json_parser.py is_file() helper.
bool is_file(std::string_view path, std::string_view filename);
