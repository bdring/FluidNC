// Copyright (c) 2026 Mitch Bradley
// Use of this source code is governed by a GPLv3 license that can be found in the LICENSE file.

#include "Toolpath.h"

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <set>

namespace {
    // G-codes whose handler actually reads its own params (motion words,
    // plus G92) -- everything else that shows up mid-line (G91, G20, G54,
    // ...) is a modal-only setter that takes no arguments, so a following
    // bare coordinate word must not be mistaken for its argument. Matches
    // simple-interpreter.js's STARTS_NEW_ARG_GROUP.
    const std::set<std::string> kStartsNewArgGroup = { "G0", "G1", "G2", "G3", "G38.2", "G38.3", "G38.4", "G38.5", "G92" };

    // Mirrors JS's implicit Number-to-string conversion used to build
    // command keys like "G1"/"G38.2" from a parsed numeric code.
    std::string formatCode(double v) {
        char buf[32];
        double rounded = std::floor(v + 0.5);
        if (std::fabs(v - rounded) < 1e-9) {
            snprintf(buf, sizeof(buf), "%lld", (long long)rounded);
        } else {
            snprintf(buf, sizeof(buf), "%g", v);
        }
        return buf;
    }

    double in2mm(double v) {
        return v * 25.4;
    }
}

std::string Toolpath::stripComments(const std::string& rawLine) {
    // Removes (...), removes ;... to end of line, removes all remaining
    // whitespace (gcode words need no separating spaces).
    std::string line;
    bool        inParen = false;
    for (char c : rawLine) {
        if (c == '(') {
            inParen = true;
            continue;
        }
        if (c == ')') {
            inParen = false;
            continue;
        }
        if (inParen) {
            continue;
        }
        if (c == ';') {
            break;
        }
        if (std::isspace((unsigned char)c)) {
            continue;
        }
        line += c;
    }
    return line;
}

std::vector<Toolpath::Word> Toolpath::tokenizeWords(const std::string& line) {
    std::vector<Word> words;
    bool              haveLn = false;
    bool              haveCs = false;
    size_t            pos    = 0;
    while (pos < line.size()) {
        char letter = line[pos++];
        if (letter == '#') {
            // Parses (and, once this line's other words have all been
            // tokenized, applies -- see performAssignments()) a "#REF=value"
            // assignment, or just consumes a bare reference used as a value
            // elsewhere on the line. Return value intentionally ignored,
            // matching simple-parser.js's "const status = assign_param(s);".
            _params.assignParam(line, pos);
            continue;
        }
        double value = _params.readNumber(line, pos, false);
        if (std::isnan(value)) {
            continue;  // "Bad number" -- skip just this word, matching simple-parser.js.
        }

        if (letter == 'N' && !haveLn) {
            haveLn = true;  // line number -- not part of the motion words
            continue;
        }
        if (letter == '*' && !haveCs) {
            haveCs = true;  // checksum -- not verified here
            continue;
        }
        words.push_back({ letter, value });
    }
    return words;
}

void Toolpath::runLine(const std::string& rawLine, size_t lineIndex, size_t& next) {
    std::string stripped = stripComments(rawLine);
    if (stripped.empty() || stripped[0] == '$') {
        return;  // next stays lineIndex + 1, set by the caller
    }
    std::string upper = stripped;
    for (char& c : upper) {
        c = (char)std::toupper((unsigned char)c);
    }

    if (upper[0] == 'O') {
        // O-word flow control line: the whole line is O<label>KEYWORD[expr],
        // nothing else -- see GCode.cpp's O-word dispatch. The label is
        // always a plain literal (never a #-param or [expression]), matching
        // GCode.cpp's grammar. Runs even while _flow.isSkipping() -- flow
        // control keywords (notably ENDIF/ENDWHILE) are exactly what pops
        // back out of a skipped block, so they can't be skipped themselves.
        size_t pos    = 1;
        double oLabel = _params.readFloat(upper, pos);
        if (!std::isnan(oLabel)) {
            next = _flow.dispatch(oLabel, upper, pos, lineIndex, _params);
        }
        return;
    }

    if (_flow.isSkipping()) {
        return;
    }

    auto words = tokenizeWords(upper);
    if (!words.empty()) {
        interpret(words);
    }
    // Deferred until the whole line's words are tokenized, so a value read
    // earlier in the line still sees the pre-assignment value (e.g.
    // "#100=#100+1" reads the OLD #100 on the right-hand side).
    _params.performAssignments();
}

std::vector<std::vector<Toolpath::Word>> Toolpath::partitionWordsByGroup(const std::vector<Word>& words) {
    std::vector<std::vector<Word>> groups;
    int                            argGroupIndex = -1;

    for (auto& w : words) {
        if (w.letter == 'G' || w.letter == 'M' || w.letter == 'T') {
            groups.push_back({ w });
            std::string cmd = std::string(1, w.letter) + formatCode(w.value);
            if (w.letter == 'T' || kStartsNewArgGroup.count(cmd)) {
                argGroupIndex = (int)groups.size() - 1;
            }
            continue;
        }
        if (argGroupIndex >= 0) {
            groups[argGroupIndex].push_back(w);
        } else if (!groups.empty()) {
            groups.back().push_back(w);
        } else {
            groups.push_back({ w });
        }
    }
    return groups;
}

void Toolpath::interpret(const std::vector<Word>& words) {
    auto groups = partitionWordsByGroup(words);
    for (auto& group : groups) {
        if (group.empty()) {
            continue;
        }
        char        letter = group[0].letter;
        double      code   = group[0].value;
        std::string cmd;
        Args        args;

        if (letter == 'G') {
            cmd = "G" + formatCode(code);
            for (size_t i = 1; i < group.size(); ++i) {
                args[group[i].letter] = group[i].value;
            }
            if (code == 0 || code == 1 || code == 2 || code == 3 || code == 38.2 || code == 38.3 || code == 38.4 ||
                code == 38.5) {
                _motionMode = cmd;
            } else if (code == 80) {
                _motionMode.clear();
            }
        } else if (letter == 'M') {
            cmd = "M" + formatCode(code);
            for (size_t i = 1; i < group.size(); ++i) {
                args[group[i].letter] = group[i].value;
            }
        } else if (letter == 'T') {
            cmd = "T";
        } else if (letter == 'F') {
            cmd = "F";
        } else if (letter == 'X' || letter == 'Y' || letter == 'Z' || letter == 'A' || letter == 'B' || letter == 'C' ||
                   letter == 'I' || letter == 'J' || letter == 'K' || letter == 'P') {
            // No G/M/T word started this line -- use whatever motion mode
            // is still in effect (matches simple-interpreter.js's comment
            // about lines like "X-0.5 Y0." continuing the previous G1/G2/G3).
            cmd = _motionMode;
            for (auto& w : group) {
                args[w.letter] = w.value;
            }
        }

        if (cmd.empty()) {
            continue;
        }
        dispatch(cmd, args);
    }
}

bool Toolpath::loadFromLines(const std::vector<std::string>& lines) {
    std::vector<ToolpathProgramLine> program;
    program.reserve(lines.size());
    for (auto& l : lines) {
        program.push_back(ToolpathProgramLine::line(l));
    }
    return loadProgram(program);
}

bool Toolpath::loadProgram(const std::vector<ToolpathProgramLine>& program) {
    _params.reset();
    _flow.reset();
    _position   = {};
    _g92offset  = {};
    _modal      = ToolpathModal {};
    _motionMode = "G0";

    // Depth of the flow-control stack at each PUSH_JOB_SCOPE, so a
    // POP_JOB_SCOPE can force-close anything a sub-file left open at EOF
    // without touching the caller's own frames -- matches simple-
    // interpreter.js's flowDepthAtPush/flowcontrol_trim() usage.
    std::vector<size_t> flowDepthAtPush;

    size_t budget = program.size() + MAX_EXTRA_LINES;
    size_t i      = 0;
    while (i < program.size()) {
        if (budget-- == 0) {
            return false;
        }
        const auto& entry = program[i];
        if (entry.kind == ToolpathProgramLine::Kind::PushJobScope) {
            flowDepthAtPush.push_back(_flow.depth());
            _params.pushJobScope();
            i++;
            continue;
        }
        if (entry.kind == ToolpathProgramLine::Kind::PopJobScope) {
            if (!flowDepthAtPush.empty()) {
                _flow.trim(flowDepthAtPush.back());
                flowDepthAtPush.pop_back();
            }
            _params.popJobScope();
            i++;
            continue;
        }
        size_t next = i + 1;
        runLine(entry.text, i, next);
        i = next;
    }
    return true;
}

double Toolpath::translatePosition(double position, bool has, double newValue, bool relative) const {
    if (!has) {
        return position;
    }
    if (!isMetricUnits()) {
        newValue = in2mm(newValue);
    }
    return relative ? position + newValue : newValue;
}

double Toolpath::translateAxis(char letter, const Args& args, double current, bool relative) const {
    auto it = args.find(letter);
    return translatePosition(current, it != args.end(), it != args.end() ? it->second : 0.0, relative);
}

double Toolpath::translateOffset(char letter, const Args& args, char axisLetter) const {
    // I/J/K are always relative to the current position, regardless of
    // G90/G91 (matches toolpath.js's translateI()/translateJ()/translateK(),
    // which always pass relative=true).
    double current = axisLetter == 'X' ? _position.x : (axisLetter == 'Y' ? _position.y : _position.z);
    return translateAxis(letter, args, current, true);
}

double Toolpath::translateR(const Args& args) const {
    auto it = args.find('R');
    if (it == args.end()) {
        return 0;
    }
    return isMetricUnits() ? it->second : in2mm(it->second);
}

void Toolpath::setPosition(const ToolpathPoint& p) {
    _position = p;
    // Publishes for #<_x>/#<_y>/#<_z> (work position) and #<_abs_x>/
    // #<_abs_y>/#<_abs_z> (absolute/plotted position) -- matches
    // toolpath.js's setPosition() calling set_current_position().
    _params.setCurrentPosition(_position.x, _position.y, _position.z, _g92offset.x, _g92offset.y, _g92offset.z);
}

void Toolpath::setModal(std::string ToolpathModal::* field, const std::string& value) {
    if (_modal.*field != value) {
        _modal.*field = value;
        // Publish for #<_incremental>/#<_imperial> etc.
        _params.setCurrentModes(_modal.distance == "G91", _modal.units == "G20");
    }
}

ToolpathPoint Toolpath::offsetG92(const ToolpathPoint& p) const {
    return { p.x + _g92offset.x, p.y + _g92offset.y, p.z + _g92offset.z };
}

void Toolpath::offsetAddLine(const ToolpathPoint& start, const ToolpathPoint& end) {
    _callback.addLine(_modal, offsetG92(start), offsetG92(end));
}

void Toolpath::offsetAddArcCurve(const ToolpathPoint& start, const ToolpathPoint& end, const ToolpathPoint& center,
                                  int rotations) {
    _callback.addArcCurve(_modal, offsetG92(start), offsetG92(end), offsetG92(center), rotations);
}

void Toolpath::handleRapidLinear(const Args& args, const std::string& motion) {
    setModal(&ToolpathModal::motion, motion);
    bool          rel = isRelativeDistance();
    ToolpathPoint v1  = _position;
    ToolpathPoint v2 { translateAxis('X', args, _position.x, rel),
                        translateAxis('Y', args, _position.y, rel),
                        translateAxis('Z', args, _position.z, rel) };
    offsetAddLine(v1, v2);
    setPosition(v2);
}

void Toolpath::handleArc(const Args& args, bool clockwise) {
    setModal(&ToolpathModal::motion, clockwise ? "G2" : "G3");
    bool rel = isRelativeDistance();

    ToolpathPoint v1 = _position;
    ToolpathPoint v2 { translateAxis('X', args, _position.x, rel),
                        translateAxis('Y', args, _position.y, rel),
                        translateAxis('Z', args, _position.z, rel) };
    ToolpathPoint v0 { translateOffset('I', args, 'X'), translateOffset('J', args, 'Y'), translateOffset('K', args, 'Z') };
    ToolpathPoint target = v2;

    // Permute axes so the arc math below can always work in the (v1.x,v1.y)
    // plane, matching toolpath.js's G2/G3 handlers. (That JS aliases G3's
    // v1 directly to `this.position` before this permutation, which mutates
    // position as a side effect for non-XY-plane arcs -- an evident source
    // bug, not intentional behavior, so it's not reproduced here: v1 is a
    // copy for both G2 and G3.)
    if (isXYPlane()) {
        // no permutation needed
    } else if (isZXPlane()) {
        v1 = { v1.z, v1.x, v1.y };
        v2 = { v2.z, v2.x, v2.y };
        v0 = { v0.z, v0.x, v0.y };
    } else if (isYZPlane()) {
        v1 = { v1.y, v1.z, v1.x };
        v2 = { v2.y, v2.z, v2.x };
        v0 = { v0.y, v0.z, v0.x };
    } else {
        return;  // invalid plane
    }

    if (args.count('R')) {
        double radius   = translateR(args);
        double x        = v2.x - v1.x;
        double y        = v2.y - v1.y;
        double distance = std::sqrt(x * x + y * y);
        double height   = std::sqrt(4 * radius * radius - x * x - y * y) / 2;
        if (clockwise) {
            height = -height;
        }
        if (radius < 0) {
            height = -height;
        }
        double offsetX = x / 2 - y / distance * height;
        double offsetY = y / 2 + x / distance * height;
        v0.x           = v1.x + offsetX;
        v0.y           = v1.y + offsetY;
    }

    int rotations = args.count('P') ? (int)args.at('P') : 1;
    offsetAddArcCurve(v1, v2, v0, rotations);
    setPosition(target);
}

void Toolpath::handleProbe(const Args& args, const std::string& motion) {
    setModal(&ToolpathModal::motion, motion);
    bool          rel    = isRelativeDistance();
    ToolpathPoint v1     = _position;
    ToolpathPoint target { translateAxis('X', args, _position.x, rel),
                            translateAxis('Y', args, _position.y, rel),
                            translateAxis('Z', args, _position.z, rel) };
    ToolpathPoint half { v1.x + (target.x - v1.x) / 2, v1.y + (target.y - v1.y) / 2, v1.z + (target.z - v1.z) / 2 };
    // Unlike a real probe move, this preview has no way to know where
    // contact would actually occur, so (matching toolpath.js) it just
    // pretends the probe stops halfway to the programmed target.
    offsetAddLine(v1, half);
    setPosition(half);

    // #5061-#5069: last probe position, one param per axis (see
    // FluidNC/src/Parameters.cpp's axis_from_id(id, 5061)). #5070:
    // probe_succeeded -- pretend every probe move finds contact, matching
    // toolpath.js's probeMove().
    _params.setNumberedParam(5061, half.x);
    _params.setNumberedParam(5062, half.y);
    _params.setNumberedParam(5063, half.z);
    _params.setNumberedParam(5070, 1);
}

void Toolpath::handleG92(const Args& args) {
    bool hasX = args.count('X'), hasY = args.count('Y'), hasZ = args.count('Z');
    if (!hasX && !hasY && !hasZ) {
        _position.x += _g92offset.x;
        _g92offset.x = 0;
        _position.y += _g92offset.y;
        _g92offset.y = 0;
        _position.z += _g92offset.z;
        _g92offset.z = 0;
    } else {
        if (hasX) {
            double xmm = translatePosition(_position.x, true, args.at('X'), false);
            _g92offset.x += _position.x - xmm;
            _position.x = xmm;
        }
        if (hasY) {
            double ymm = translatePosition(_position.y, true, args.at('Y'), false);
            _g92offset.y += _position.y - ymm;
            _position.y = ymm;
        }
        if (hasZ) {
            double zmm = translatePosition(_position.z, true, args.at('Z'), false);
            _g92offset.z += _position.z - zmm;
            _position.z = zmm;
        }
    }
    setPosition(_position);
}

void Toolpath::handleG92_1() {
    _position.x += _g92offset.x;
    _g92offset.x = 0;
    _position.y += _g92offset.y;
    _g92offset.y = 0;
    _position.z += _g92offset.z;
    _g92offset.z = 0;
    setPosition(_position);
}

void Toolpath::dispatch(const std::string& cmd, const Args& args) {
    if (cmd == "G0") {
        handleRapidLinear(args, "G0");
    } else if (cmd == "G1") {
        handleRapidLinear(args, "G1");
    } else if (cmd == "G2") {
        handleArc(args, true);
    } else if (cmd == "G3") {
        handleArc(args, false);
    } else if (cmd == "G17") {
        setModal(&ToolpathModal::plane, "G17");
    } else if (cmd == "G18") {
        setModal(&ToolpathModal::plane, "G18");
    } else if (cmd == "G19") {
        setModal(&ToolpathModal::plane, "G19");
    } else if (cmd == "G20") {
        setModal(&ToolpathModal::units, "G20");
    } else if (cmd == "G21") {
        setModal(&ToolpathModal::units, "G21");
    } else if (cmd == "G38.2" || cmd == "G38.3" || cmd == "G38.4" || cmd == "G38.5") {
        handleProbe(args, cmd);
    } else if (cmd == "G80") {
        setModal(&ToolpathModal::motion, "G80");
    } else if (cmd == "G90") {
        setModal(&ToolpathModal::distance, "G90");
    } else if (cmd == "G91") {
        setModal(&ToolpathModal::distance, "G91");
    } else if (cmd == "G92") {
        handleG92(args);
    } else if (cmd == "G92.1") {
        handleG92_1();
    }
    // Everything else (G4, G10, G43/G43.1/G49, G54..59, G93..95, all M-codes,
    // T, F) is modal/administrative and doesn't affect toolpath geometry, so
    // there's nothing to do for this preview.
}
