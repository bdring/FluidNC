// Copyright (c) 2026 Mitch Bradley
// Use of this source code is governed by a GPLv3 license that can be found in the LICENSE file.

// A G-code motion interpreter, ported from ESP3D-WEBUI's tablet app
// (tablet/src/tablet/toolpath.js + simple-interpreter.js +
// simple-parser.js, in turn adapted from cncjs/gcode-toolpath and
// cncjs/gcode-interpreter/gcode-parser). It tracks just enough modal
// state (motion mode, plane, units, distance mode, G92 offset) to turn
// G0/G1/G2/G3 lines into line and arc segments for a toolpath preview --
// see ToolpathDisplayer (src/ui/tablet/ToolpathDisplayer.h) for
// what actually draws them. #<param> expressions (ToolpathExpression.h)
// and O-word flow control (ToolpathFlowControl.h) are fully supported,
// each with its own isolated state per Toolpath instance -- see
// ToolpathExpression.h's header comment for why this doesn't reuse
// FluidNC's real Expression.cpp/Parameters.cpp.
//
// $sd/run=/$localfs/run= sub-file inclusion is handled one level up, by
// pre-expanding the whole program into a flat ToolpathProgramLine list
// (see loadProgram()) before this ever sees it -- there's no streaming
// file source here, matching simple-interpreter.js's own design (the
// whole program is already an in-memory array by the time the
// interpreter runs).
#pragma once

#include "ToolpathExpression.h"
#include "ToolpathFlowControl.h"

#include <functional>
#include <map>
#include <string>
#include <vector>

struct ToolpathPoint {
    double x = 0;
    double y = 0;
    double z = 0;
};

// Mirrors toolpath.js's `modal` object -- only the fields that affect
// motion geometry or how a segment should be drawn (see
// ToolpathDisplayer's use of modal.motion to color rapids vs. cuts).
struct ToolpathModal {
    std::string motion   = "G0";
    std::string plane    = "G17";
    std::string units    = "G21";
    std::string distance = "G90";
};

class ToolpathCallback {
public:
    virtual void addLine(const ToolpathModal& modal, const ToolpathPoint& start, const ToolpathPoint& end) {}
    // rotations mirrors toolpath.js's params.P (repeat count for a full-circle arc, default 1).
    virtual void addArcCurve(const ToolpathModal& modal, const ToolpathPoint& start, const ToolpathPoint& end,
                              const ToolpathPoint& center, int rotations) {}

    virtual ~ToolpathCallback() = default;
};

// One entry of an expanded program -- either a real line of G-code text,
// or a job-scope marker bracketing a $sd/run=/$localfs/run= call's
// spliced-in content (see subfile.js's PUSH_JOB_SCOPE/POP_JOB_SCOPE).
// Building this flat list (recursively expanding every sub-file
// reference up front, fetching each referenced file's entire content
// into memory) is the caller's job -- see TabletGui's toolpath-loading
// code, which does the actual $File/ShowSome= fetching.
struct ToolpathProgramLine {
    enum class Kind { Text, PushJobScope, PopJobScope };
    Kind        kind = Kind::Text;
    std::string text;  // valid when kind == Text

    static ToolpathProgramLine line(std::string t) { return { Kind::Text, std::move(t) }; }
    static ToolpathProgramLine pushJobScope() { return { Kind::PushJobScope, {} }; }
    static ToolpathProgramLine popJobScope() { return { Kind::PopJobScope, {} }; }
};

class Toolpath {
public:
    explicit Toolpath(ToolpathCallback& callback) : _callback(callback) {}

    // Convenience for a program with no $.../run= references -- wraps
    // each string as a plain text line and calls loadProgram().
    bool loadFromLines(const std::vector<std::string>& lines);

    // Runs a (possibly sub-file-expanded) program through the
    // interpreter, calling back via addLine()/addArcCurve() for each
    // motion segment in line order. Matches simple-interpreter.js's
    // loadFromLinesSync().
    //
    // Loops can run forever, so interpretation stops after
    // MAX_EXTRA_LINES lines beyond the program's own length, and the
    // return value is false.
    bool loadProgram(const std::vector<ToolpathProgramLine>& program);

    static const size_t MAX_EXTRA_LINES = 100000;

    // stripComments() (parentheses, ';' to end of line, all whitespace --
    // matches simple-parser.js's stripComments()) is exposed because
    // sub-file-reference scanning (matching a stripped, NOT upper-cased
    // line against $SD/RUN=/$LOCALFS/RUN=, case-insensitively on the
    // command but preserving the file name's original case) needs the
    // exact same normalization this interpreter itself applies before
    // upper-casing.
    static std::string stripComments(const std::string& rawLine);

private:
    // One G/M/T/letter-value word, e.g. {'G', 1} for "G1" or {'X', 12.5}
    // for "X12.5" -- mirrors simple-parser.js's [letter, value] pairs.
    struct Word {
        char   letter;
        double value;
    };
    using Args = std::map<char, double>;

    void                                   runLine(const std::string& rawLine, size_t lineIndex, size_t& next);
    std::vector<Word>                      tokenizeWords(const std::string& upperLine);
    static std::vector<std::vector<Word>>  partitionWordsByGroup(const std::vector<Word>& words);
    void                                   interpret(const std::vector<Word>& words);

    // ---- Modal/position state (toolpath.js's `position`/`modal`/`g92offset`) ----
    ToolpathPoint _position;
    ToolpathPoint _g92offset;
    ToolpathModal _modal;
    std::string   _motionMode = "G0";  // simple-interpreter.js's Interpreter.motionMode

    ToolpathParamEngine _params;
    ToolpathFlowControl _flow;

    bool isMetricUnits() const { return _modal.units == "G21"; }
    bool isRelativeDistance() const { return _modal.distance == "G91"; }
    bool isXYPlane() const { return _modal.plane == "G17"; }
    bool isZXPlane() const { return _modal.plane == "G18"; }
    bool isYZPlane() const { return _modal.plane == "G19"; }

    double translatePosition(double position, bool has, double newValue, bool relative) const;
    double translateAxis(char letter, const Args& args, double current, bool relative) const;
    double translateOffset(char letter, const Args& args, char axisLetter) const;  // I/J/K -> relative to position
    double translateR(const Args& args) const;

    void setPosition(const ToolpathPoint& p);
    void setModal(std::string ToolpathModal::* field, const std::string& value);

    void dispatch(const std::string& cmd, const Args& args);

    ToolpathPoint offsetG92(const ToolpathPoint& p) const;
    void          offsetAddLine(const ToolpathPoint& start, const ToolpathPoint& end);
    void          offsetAddArcCurve(const ToolpathPoint& start, const ToolpathPoint& end, const ToolpathPoint& center,
                                     int rotations);

    // ---- G/M handlers (toolpath.js's `handlers` table) ----
    void handleRapidLinear(const Args& args, const std::string& motion);  // G0/G1
    void handleArc(const Args& args, bool clockwise);                    // G2/G3
    void handleProbe(const Args& args, const std::string& motion);       // G38.2..G38.5
    void handleG92(const Args& args);
    void handleG92_1();

    ToolpathCallback& _callback;
};
