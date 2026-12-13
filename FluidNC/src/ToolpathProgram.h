// Copyright (c) 2026 Mitch Bradley
// Use of this source code is governed by a GPLv3 license that can be found in the LICENSE file.

// $sd/run=/$localfs/run= sub-file inclusion for the Toolpath preview
// interpreter, ported from ESP3D-WEBUI's tablet app
// (tablet/src/tablet/subfile.js). On real hardware these map to
// FileCommands.cpp's runSDFile()/runLocalFile() -> runFile(), which
// opens the named file and Job::nest()s it -- the rest of the calling
// file's current line is left pending, the nested file runs to
// completion line by line, and only then does execution resume where
// the caller left off, exactly like a subroutine call.
//
// Toolpath has no streaming file source -- it already runs the whole
// program as one flat array of lines -- so rather than teaching the
// interpreter to swap between multiple line sources, expandProgram()
// expands the whole program up front: each $.../run= line is replaced
// by its target file's own (recursively expanded) lines, bracketed by
// ToolpathProgramLine::pushJobScope()/popJobScope() markers for
// Toolpath::loadProgram() to act on. Fetching the referenced files'
// content is the caller's job (see TabletGui's toolpath-loading code,
// which fetches each one entirely into memory via $File/ShowSome=, the
// same mechanism used for the top-level file) -- expandProgram() itself
// is a pure function over an already-fully-populated cache.
#pragma once

#include "Toolpath.h"

#include <map>
#include <optional>
#include <string>
#include <vector>

struct SubFileRef {
    std::string qualifiedPath;  // e.g. "/sd/macros/foo.gcode" or "/localfs/bar.gcode" -- ready for $File/ShowSome=
};

// Matches a Toolpath::stripComments()'d (NOT upper-cased) line against
// $SD/RUN=NAME or $LOCALFS/RUN=NAME, case-insensitively on the command
// but preserving NAME's original case (filenames are case-sensitive).
// A bare (non-'/'-prefixed) NAME is qualified against that command's own
// volume root, matching FluidPath::canonPath()'s resolution rules; a
// NAME that's already absolute (e.g. explicitly naming the other volume)
// is passed through unchanged, so $File/ShowSome='s own canonPath() call
// resolves it exactly the way real hardware's runFile() would.
std::optional<SubFileRef> matchSubFileRun(const std::string& strippedLine);

// Recursively expands every $.../run= reference in `lines`, using
// `cache` (qualified path -> that file's own raw lines) to supply each
// referenced file's content. A reference whose target isn't in the
// cache (e.g. the fetch failed, or was never queued) expands to nothing
// between its push/pop markers, matching subfile.js's error-tolerant
// fallback. Guards against a reference cycle (A includes B includes A)
// by refusing to re-expand a path that's already being expanded higher
// up the same call chain -- the JS original has no such guard (a
// hung browser tab is an acceptable failure mode there), but unbounded
// C++ recursion on real hardware is worse, so this stops it instead.
std::vector<ToolpathProgramLine> expandProgram(const std::vector<std::string>&                        lines,
                                                const std::map<std::string, std::vector<std::string>>& cache);
