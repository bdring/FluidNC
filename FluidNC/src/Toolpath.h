// Copyright (c) 2026 Mitch Bradley
// Use of this source code is governed by a GPLv3 license that can be found in the LICENSE file.

// A minimal G-code motion interpreter, ported from ESP3D-WEBUI's tablet
// app (tablet/src/tablet/toolpath.js + simple-interpreter.js +
// simple-parser.js, in turn adapted from cncjs/gcode-toolpath and
// cncjs/gcode-interpreter/gcode-parser). It tracks just enough modal
// state (motion mode, plane, units, distance mode, G92 offset) to turn
// G0/G1/G2/G3 lines into line and arc segments for a toolpath preview --
// see ToolpathDisplayer (esp32/esp32p4/tablet/ToolpathDisplayer.h) for
// what actually draws them.
//
// Deliberately NOT ported (yet): O-word flow control, #<param> expression
// evaluation, and $sd/run=/$localfs/run= sub-file inclusion (flowcontrol.js/
// expression.js/parameters.js/subfile.js in the source project). A line
// this can't make sense of (starts with '$', or hits a '#' mid-line) is
// just skipped rather than evaluated -- the overwhelming majority of
// sliced/post-processed files never use those features, and a file that
// does will simply preview with those lines' motion omitted rather than
// computed incorrectly.
#pragma once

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

class Toolpath {
public:
    explicit Toolpath(ToolpathCallback& callback) : _callback(callback) {}

    // Runs the whole program through the interpreter, calling back via
    // addLine()/addArcCurve() for each motion segment in line order.
    // Matches simple-interpreter.js's loadFromLinesSync() minus the
    // PUSH_JOB_SCOPE/POP_JOB_SCOPE sub-file markers (no sub-file support
    // yet -- see the file header comment).
    void loadFromLines(const std::vector<std::string>& lines);

private:
    // One G/M/T/letter-value word, e.g. {'G', 1} for "G1" or {'X', 12.5}
    // for "X12.5" -- mirrors simple-parser.js's [letter, value] pairs.
    struct Word {
        char   letter;
        double value;
    };
    using Args = std::map<char, double>;

    static std::vector<Word>              parseLine(const std::string& line);
    static std::vector<std::vector<Word>> partitionWordsByGroup(const std::vector<Word>& words);
    void                                  interpret(const std::vector<Word>& words);

    // ---- Modal/position state (toolpath.js's `position`/`modal`/`g92offset`) ----
    ToolpathPoint _position;
    ToolpathPoint _g92offset;
    ToolpathModal _modal;
    std::string   _motionMode = "G0";  // simple-interpreter.js's Interpreter.motionMode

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
