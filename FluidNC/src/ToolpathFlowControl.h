// Copyright (c) 2026 Mitch Bradley
// Use of this source code is governed by a GPLv3 license that can be found in the LICENSE file.

// O-word flow control (IF/WHILE/REPEAT/DO/BREAK/CONTINUE/...) for the
// Toolpath G-code preview interpreter, ported from ESP3D-WEBUI's tablet
// app (tablet/src/tablet/flowcontrol.js, itself a port of FluidNC's real
// FlowControl.cpp). Where FlowControl.cpp saves/restores a file position
// to jump back to (it streams from a real file), this saves/restores a
// line index into Toolpath's already-fully-loaded line array -- see
// Toolpath::loadFromLines()'s index-based driver loop.
//
// FlowControl.cpp guards DO/WHILE/REPEAT/BREAK/CONTINUE with Job::active()
// (flow control is only meaningful while running a loaded file, not from
// the interactive command line); Toolpath only ever runs a loaded
// program, so that guard is always true here and is omitted, matching
// flowcontrol.js.
#pragma once

#include <string>
#include <vector>

class ToolpathParamEngine;

class ToolpathFlowControl {
public:
    // Call once at the start of a Toolpath::loadFromLines() run (matches
    // flowcontrol_init()).
    void reset();

    bool isSkipping() const;

    // Depth/trim let a $sd/run=/$localfs/run= call force-pop anything a
    // sub-file left open at EOF, without touching the caller's own
    // frames -- matches flowcontrol_depth()/flowcontrol_trim(), used the
    // same way subfile.js uses them around a nested expansion.
    size_t depth() const { return _stack.size(); }
    void   trim(size_t depth);

    // oLabel: the O<label> value already read by the caller. line/pos:
    // positioned right after the label, at the keyword (IF/WHILE/...).
    // lineIndex: index of this O-word line in the program. Returns the
    // index of the next line to execute (usually lineIndex + 1, but can
    // jump for loops) -- matches flowcontrol().
    size_t dispatch(double oLabel, const std::string& line, size_t pos, size_t lineIndex, ToolpathParamEngine& params);

    // Public so the free-function keyword table in ToolpathFlowControl.cpp
    // (outside the class, in an anonymous namespace) can reference it.
    enum class Op {
        NoOp,
        If,
        ElseIf,
        Else,
        EndIf,
        Do,
        Continue,
        Break,
        While,
        EndWhile,
        Repeat,
        EndRepeat,
        Return,
        RaiseAlarm,
        RaiseError,
    };

private:
    struct Frame {
        double      oLabel   = 0;
        Op          operation = Op::NoOp;
        bool        skip      = false;
        bool        handled   = false;
        bool        brk       = false;
        size_t      bodyStart = 0;
        int         repeats   = 0;
        std::string expr;  // saved WHILE condition text, re-evaluated at ENDWHILE/CONTINUE
    };

    Frame&       top() { return _stack.back(); }
    const Frame& top() const { return _stack.back(); }
    void         push(double oLabel, Op op, bool skip);
    bool         pop();

    static Op readFlowCommand(const std::string& line, size_t& pos);

    std::vector<Frame> _stack;
};
