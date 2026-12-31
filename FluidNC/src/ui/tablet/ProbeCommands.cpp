#include "ProbeCommands.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cctype>
#include <sstream>

namespace {
    const char* const kValueKeys[] = { "feed", "dist", "retract", "thickness", "feed2", "dist2",
                                       "retract2", "thickness2", "search", "tip" };

    std::string fixed(double v, int places) {
        char buf[32];
        snprintf(buf, sizeof(buf), "%.*f", places, v);
        return buf;
    }

    // A value for the settings comment: at most 4 decimal places, without
    // trailing zeros, like the JS's parseFloat(v.toFixed(4))
    std::string headerNumber(double v) {
        std::string s = fixed(v, 4);
        if (s.find('.') != std::string::npos) {
            s.erase(s.find_last_not_of('0') + 1);
            if (s.back() == '.') {
                s.pop_back();
            }
        }
        return s == "-0" ? "0" : s;
    }

    const char* modeName(ProbeSettings::Mode m) {
        switch (m) {
            case ProbeSettings::Mode::Machine:
                return "Machine";
            case ProbeSettings::Mode::Absolute:
                return "Absolute";
            default:
                return "Relative";
        }
    }

    // True if any command has a G90 or G91 word (not e.g. G900).  Simple
    // scans rather than std::regex, which is heavy on an ESP32.
    bool changesDistanceMode(const std::vector<std::string>& cmds) {
        auto isWordChar = [](char c) { return std::isalnum((unsigned char)c) || c == '_'; };
        for (auto& cmd : cmds) {
            for (size_t i = 0; i + 2 < cmd.size(); i++) {
                if (cmd.compare(i, 2, "G9") == 0 && (cmd[i + 2] == '0' || cmd[i + 2] == '1') &&
                    (i == 0 || !isWordChar(cmd[i - 1])) && (i + 3 == cmd.size() || !isWordChar(cmd[i + 3]))) {
                    return true;
                }
            }
        }
        return false;
    }

    // The words inside a "(probewiz ...)" line, or false if it is not one
    bool headerWords(std::string line, std::vector<std::string>& words) {
        while (!line.empty() && std::isspace((unsigned char)line.back())) {
            line.pop_back();
        }
        static const std::string prefix = "(probewiz ";
        if (line.compare(0, prefix.size(), prefix) != 0 || line.back() != ')') {
            return false;
        }
        std::string inner = line.substr(prefix.size(), line.size() - prefix.size() - 1);
        if (inner.find(')') != std::string::npos) {
            return false;
        }
        std::istringstream in(inner);
        std::string        word;
        while (in >> word) {
            words.push_back(word);
        }
        return true;
    }

    std::vector<std::string> buildEdge(const ProbeSettings& s) {
        std::vector<std::string> cmds;
        using Mode          = ProbeSettings::Mode;
        bool   relative     = s.mode == Mode::Relative;
        char   axis         = s.axis;
        double feed         = ProbeSettings::num(s.feed);
        double dist         = ProbeSettings::num(s.dist);
        // Only the magnitude says whether a retract is in use
        double retract = std::fabs(ProbeSettings::num(s.retract));

        // In relative mode dist is a signed delta, so only zero is invalid.
        // An absolute or machine target of 0 is a legitimate coordinate.
        if (feed <= 0 || (relative && dist == 0)) {
            return cmds;
        }
        // The slow probe needs the fast retract to back off the surface,
        // or it would trigger immediately
        if (s.slow && retract <= 0.001) {
            return cmds;
        }

        std::string g53 = s.mode == Mode::Machine ? "G53 " : "";
        auto probeMove = [&](double target, double moveFeed, double thickness, const std::string& prefix) {
            std::string cmd = prefix + g53 + "G38.2 " + axis + fixed(target, 3) + " F" + fixed(moveFeed, 0);
            if (thickness > 0.001) {
                cmd += " P" + fixed(thickness, 2);
            }
            cmds.push_back(cmd);
        };

        // Returns true if the caller must put G90 back on the next motion
        // line - only between the fast retract and the slow probe in
        // absolute mode.
        auto retractMove = [&](double target, double moveRetract, bool moreMotionFollows) {
            double magnitude = std::fabs(moveRetract);
            if (magnitude <= 0.001) {
                return false;
            }
            if (relative) {
                // Already in G91. Back off opposite to the approach; the
                // sign typed for Retract is ignored.
                cmds.push_back(std::string("G0 ") + axis + fixed(target < 0 ? magnitude : -magnitude, 2));
                return false;
            }
            // target is a coordinate, not a direction, so Retract's own
            // sign says which way to back off. The retract is always
            // relative to where the probe stopped.
            cmds.push_back(std::string("G91 G0 ") + axis + fixed(moveRetract, 2));
            return moreMotionFollows && s.mode == Mode::Absolute;
        };

        std::string initialPrefix = relative ? "G91 " : s.mode == Mode::Absolute ? "G90 " : "";
        bool        twoPhase      = s.slow && retract > 0.001;
        // Thickness applies to the probe whose result is used
        probeMove(dist, feed, twoPhase ? 0 : ProbeSettings::num(s.thickness), initialPrefix);

        // Retract is passed signed: outside relative mode its sign is the
        // retract direction
        if (twoPhase) {
            bool   needsG90 = retractMove(dist, ProbeSettings::num(s.retract), true);
            double feed2    = ProbeSettings::num(s.feed2);
            double dist2    = ProbeSettings::num(s.dist2);
            if (feed2 > 0 && (!relative || dist2 != 0)) {
                probeMove(dist2, feed2, ProbeSettings::num(s.thickness2), needsG90 ? "G90 " : "");
                retractMove(dist2, ProbeSettings::num(s.retract2), false);
            }
        } else {
            retractMove(dist, ProbeSettings::num(s.retract), false);
        }
        return cmds;
    }

    // Bore distances are magnitudes; the wall being probed gives the sign
    std::vector<std::string> buildBore(const ProbeSettings& s) {
        std::vector<std::string> cmds;
        double feed    = ProbeSettings::num(s.feed);
        double search  = std::fabs(ProbeSettings::num(s.search));
        double retract = std::fabs(ProbeSettings::num(s.retract));
        double feed2   = ProbeSettings::num(s.feed2);
        double search2 = std::fabs(ProbeSettings::num(s.dist2));
        if (feed <= 0 || search <= 0.001) {
            return cmds;
        }
        if (s.slow && (retract <= 0.001 || feed2 <= 0 || search2 <= 0.001)) {
            return cmds;
        }

        // Probes the wall in direction dir (-1 or 1), re-probing slowly if
        // the slow probe is on
        auto touch = [&](char axis, int dir) {
            cmds.push_back(std::string("G91 G38.2 ") + axis + fixed(dir * search, 3) + " F" + fixed(feed, 0));
            if (s.slow) {
                cmds.push_back(std::string("G91 G0 ") + axis + fixed(-dir * retract, 3));
                cmds.push_back(std::string("G91 G38.2 ") + axis + fixed(dir * search2, 3) + " F" + fixed(feed2, 0));
            }
        };

        std::string zero = "G10 L20 P0";
        for (char axis : s.boreAxes) {
            if (axis != 'X' && axis != 'Y') {
                continue;
            }
            std::string a(1, (char)(axis - 'A' + 'a'));
            std::string probeParam = axis == 'X' ? "#5061" : "#5062";
            std::string start      = "#<bore_" + a + "0>";
            std::string minus      = "#<bore_" + a + "m>";
            std::string plus       = "#<bore_" + a + "p>";
            // Machine positions, so the G53 moves need no offset arithmetic
            cmds.push_back(start + "=#<_abs_" + a + ">");
            touch(axis, -1);
            cmds.push_back(minus + "=" + probeParam);
            cmds.push_back(std::string("G53 G0 ") + axis + start);
            touch(axis, 1);
            cmds.push_back(plus + "=" + probeParam);
            cmds.push_back(std::string("G53 G0 ") + axis + "[[" + minus + "+" + plus + "]/2]");
            zero += std::string(" ") + axis + "0";
        }
        if (s.zeroWcs) {
            cmds.push_back(zero);
        }
        return cmds;
    }
}  // namespace

double ProbeSettings::num(const std::string& value) {
    const char* begin = value.c_str();
    char*       end   = nullptr;
    double      v     = strtod(begin, &end);
    return (end == begin || std::isnan(v)) ? 0 : v;
}

bool ProbeSettings::outOfRange() const {
    for (auto key : kValueKeys) {
        if (std::fabs(num(*field(key))) > maxValue) {
            return true;
        }
    }
    return false;
}

const std::string* ProbeSettings::field(const std::string& key) const {
    return const_cast<ProbeSettings*>(this)->field(key);
}

std::string* ProbeSettings::field(const std::string& key) {
    if (key == "feed") return &feed;
    if (key == "dist") return &dist;
    if (key == "retract") return &retract;
    if (key == "thickness") return &thickness;
    if (key == "feed2") return &feed2;
    if (key == "dist2") return &dist2;
    if (key == "retract2") return &retract2;
    if (key == "thickness2") return &thickness2;
    if (key == "search") return &search;
    if (key == "tip") return &tip;
    return nullptr;
}

std::vector<std::string> buildProbeCommands(const ProbeSettings& s) {
    if (s.outOfRange()) {
        return {};
    }
    std::vector<std::string> cmds = s.op == ProbeSettings::Op::Bore ? buildBore(s) : buildEdge(s);
    // Restore the distance mode in effect when the sequence starts
    if (changesDistanceMode(cmds)) {
        cmds.insert(cmds.begin(), "#<saved_incremental>=#<_incremental>");
        cmds.push_back("G[90+#<saved_incremental>]");
    }
    return cmds;
}

std::string probeCommandsError(const ProbeSettings& s) {
    if (s.outOfRange()) {
        return "Error: values must be between -999999 and 999999";
    }
    if (s.slow && std::fabs(ProbeSettings::num(s.retract)) <= 0.001) {
        return "Error: Retract is necessary between probing cycles";
    }
    return s.op == ProbeSettings::Op::Bore ? "(enter a valid feed rate/search distance)" : "(enter a valid feed rate/distance)";
}

// One line per group so that no line approaches FluidNC's line length
// limit. Values are saved as parsed numbers, limited by maxValue and to 4
// decimal places, so nothing typed in a field can break the comment or
// lengthen it.
std::vector<std::string> probeHeaderLines(const ProbeSettings& s) {
    auto values = [&](std::initializer_list<const char*> keys) {
        std::string line;
        for (auto key : keys) {
            line += std::string(" ") + key + "=" + headerNumber(ProbeSettings::num(*s.field(key)));
        }
        return line;
    };
    return {
        std::string("(probewiz mode=") + modeName(s.mode) + " axis=" + s.axis + " slow=" + (s.slow ? "1" : "0") + ")",
        "(probewiz" + values({ "feed", "dist", "retract", "thickness" }) + ")",
        "(probewiz" + values({ "feed2", "dist2", "retract2", "thickness2" }) + ")",
        std::string("(probewiz op=") + (s.op == ProbeSettings::Op::Bore ? "Bore" : "Edge") + " bore=" + s.boreAxes +
            " zero=" + (s.zeroWcs ? "1" : "0") + values({ "search", "tip" }) + ")",
    };
}

bool applyProbeHeader(const std::string& text, ProbeSettings& s) {
    std::vector<std::string> pairs;
    std::istringstream       lines(text);
    std::string              line;
    while (std::getline(lines, line) && headerWords(line, pairs)) {}
    if (pairs.empty()) {
        return false;
    }
    // Files saved before Bore existed have no op
    s.op = ProbeSettings::Op::Edge;
    for (auto& pair : pairs) {
        auto eq = pair.find('=');
        if (eq == std::string::npos) {
            continue;
        }
        std::string key   = pair.substr(0, eq);
        std::string value = pair.substr(eq + 1);
        if (key == "mode") {
            if (value == "Machine") {
                s.mode = ProbeSettings::Mode::Machine;
            } else if (value == "Relative") {
                s.mode = ProbeSettings::Mode::Relative;
            } else if (value == "Absolute") {
                s.mode = ProbeSettings::Mode::Absolute;
            }
        } else if (key == "axis") {
            if (value == "X" || value == "Y" || value == "Z") {
                s.axis = value[0];
            }
        } else if (key == "slow") {
            s.slow = value == "1";
        } else if (key == "op") {
            if (value == "Bore") {
                s.op = ProbeSettings::Op::Bore;
            }
        } else if (key == "bore") {
            if (value == "X" || value == "Y" || value == "XY") {
                s.boreAxes = value;
            }
        } else if (key == "zero") {
            s.zeroWcs = value == "1";
        } else if (std::string* f = s.field(key)) {
            const char* begin = value.c_str();
            char*       end   = nullptr;
            strtod(begin, &end);
            if (end != begin) {
                *f = value;
            }
        }
    }
    return true;
}

std::vector<std::string> probeTouchTags(const std::vector<std::string>& cmds) {
    // e.g. "G91 G38.2 X-10.000 F100" -> "X-"
    std::vector<std::string> tags;
    for (auto& cmd : cmds) {
        auto pos = cmd.find("G38.2 ");
        if (pos == std::string::npos || pos + 6 >= cmd.size()) {
            continue;
        }
        char axis = cmd[pos + 6];
        if (axis == 'X' || axis == 'Y' || axis == 'Z') {
            bool minus = pos + 7 < cmd.size() && cmd[pos + 7] == '-';
            tags.push_back(std::string(1, axis) + (minus ? "-" : "+"));
        }
    }
    return tags;
}
