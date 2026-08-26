// Copyright (c) 2026 Mitch Bradley
// Use of this source code is governed by a GPLv3 license that can be found in the LICENSE file.

#include "GrblParser.h"

#include "string_util.h"

#include <cstdlib>

namespace {
    std::vector<float> parse_float_list(std::string_view value) {
        std::vector<float> result;
        std::string_view   rest = value;
        std::string_view   tok;
        while (string_util::split_prefix(rest, tok, ',')) {
            float f = 0;
            string_util::from_float(tok, f);
            result.push_back(f);
        }
        return result;
    }

    struct ModalMode {
        const char*                        name;
        std::string GrblModal::*           field;
        std::initializer_list<const char*> values;
    };

    // Mirrors grbl_parser.py's modalModes table. flood/mist also get set
    // by the separate "M9" case in grbl_get_modal(), not via this table
    // (M9 turns both off at once, so it isn't one of either mode's own
    // "on" values).
    const ModalMode modalModes[] = {
        { "motion", &GrblModal::modes, { "G80", "G0", "G1", "G2", "G3", "G38.1", "G38.2", "G38.3", "G38.4" } },
        { "wcs", &GrblModal::wcs, { "G54", "G55", "G56", "G57", "G58", "G59" } },
        { "plane", &GrblModal::plane, { "G17", "G18", "G19" } },
        { "units", &GrblModal::units, { "G20", "G21" } },
        { "distance", &GrblModal::distance, { "G90", "G91" } },
        { "arc_distance", &GrblModal::arc_distance, { "G90.1", "G91.1" } },
        { "feed", &GrblModal::feed, { "G93", "G94" } },
        { "program", &GrblModal::program, { "M0", "M1", "M2", "M30" } },
        { "spindle", &GrblModal::spindle, { "M3", "M4", "M5" } },
        { "mist", &GrblModal::mist, { "M7" } },
        { "flood", &GrblModal::flood, { "M8" } },
        { "parking", &GrblModal::parking, { "M56" } },
    };
}

GrblState GrblParser::grbl_parse_status(const std::string& response) {
    GrblState grbl;

    std::string_view body = response;
    // Strip the leading '<' and trailing '>'
    if (!body.empty() && body.front() == '<') {
        body.remove_prefix(1);
    }
    if (!body.empty() && body.back() == '>') {
        body.remove_suffix(1);
    }

    std::string_view rest = body;
    std::string_view field;
    while (string_util::split_prefix(rest, field, '|')) {
        // string_util::split() truncates `field` (here reused as `tag`)
        // to the part before ':' and sets `value` to the part after, or
        // leaves it alone with `value` cleared if there's no ':' at all.
        std::string_view tag = field;
        std::string_view value;
        string_util::split(tag, value, ':');

        if (tag == "Door") {
            _running        = false;
            grbl.stateName  = std::string("Door") + std::string(value);
            grbl.message    = std::string(field);
        } else if (tag == "Hold" || tag == "Run" || tag == "Jog" || tag == "Home") {
            _running       = true;
            grbl.stateName = std::string(tag);
        } else if (tag == "Idle" || tag == "Alarm" || tag == "Check" || tag == "Sleep") {
            _running       = false;
            grbl.stateName = std::string(tag);
        } else if (tag == "Ln") {
            grbl.lineNumber = atoi(std::string(value).c_str());
        } else if (tag == "MPos") {
            grbl.mpos = parse_float_list(value);
        } else if (tag == "WPos") {
            grbl.wpos = parse_float_list(value);
        } else if (tag == "WCO") {
            grbl.wco = parse_float_list(value);
        } else if (tag == "FS") {
            std::string_view fsrest = value;
            std::string_view feedTok, speedTok;
            string_util::split_prefix(fsrest, feedTok, ',');
            string_util::split_prefix(fsrest, speedTok, ',');
            float feed = 0;
            string_util::from_float(feedTok, feed);
            grbl.feedrate     = feed;
            grbl.spindleSpeed = atoi(std::string(speedTok).c_str());
        } else if (tag == "Ov") {
            auto ovList = parse_float_list(value);
            if (ovList.size() >= 3) {
                GrblOverrides ov { int(ovList[0]), int(ovList[1]), int(ovList[2]) };
                grbl.ovr = ov;
                if (!_OVR || _OVR->feed != ov.feed || _OVR->rapid != ov.rapid || _OVR->spindle != ov.spindle) {
                    _OVR = ov;
                }
            }
        } else if (tag == "A") {
            grbl.spindleDirection = "M5";
            for (char v : value) {
                if (v == 'S') {
                    grbl.spindleDirection = "M3";
                } else if (v == 'C') {
                    grbl.spindleDirection = "M4";
                } else if (v == 'F') {
                    grbl.flood = true;
                } else if (v == 'M') {
                    grbl.mist = true;
                }
            }
        } else if (tag == "SD") {
            std::string_view sdrest = value;
            std::string_view pctTok, nameTok;
            string_util::split_prefix(sdrest, pctTok, ',');
            string_util::split_prefix(sdrest, nameTok, ',');
            float pct = 0;
            string_util::from_float(pctTok, pct);
            grbl.sdPercent = pct;
            grbl.sdName    = std::string(nameTok);
            if (grbl.stateName == "Idle") {
                grbl.stateName = "Run";
            }
        } else if (tag == "Pn") {
            grbl.pins = std::string(value);
        }
    }

    return grbl;
}

void GrblParser::grbl_show_state() {
    if (!_grblstate) {
        return;
    }
    _callback.update_state(*_grblstate);
}

void GrblParser::grbl_process_status(const std::string& response) {
    _grblstate = grbl_parse_status(response);

    if (!_grblstate->wco.empty()) {
        _WCO = _grblstate->wco;
    }
    if (_grblstate->ovr) {
        _OVR = _grblstate->ovr;
    }
    if (!_grblstate->mpos.empty()) {
        _MPOS = _grblstate->mpos;
        if (!_WCO.empty()) {
            _WPOS.clear();
            for (size_t i = 0; i < _grblstate->mpos.size(); i++) {
                _WPOS.push_back(_grblstate->mpos[i] - (i < _WCO.size() ? _WCO[i] : 0));
            }
        }
    } else if (!_grblstate->wpos.empty()) {
        _WPOS = _grblstate->wpos;
        if (!_WCO.empty()) {
            _MPOS.clear();
            for (size_t i = 0; i < _grblstate->wpos.size(); i++) {
                _MPOS.push_back(_grblstate->wpos[i] + (i < _WCO.size() ? _WCO[i] : 0));
            }
        }
    }

    grbl_show_state();
}

void GrblParser::grbl_get_probe_result(const std::string& response) {
    // Response looks like "[PRB:0.000,0.000,0.000:1]" -- the position is
    // machine position (Report.cpp's report_probe_parameters() builds it
    // from steps_to_mpos()), not work position.
    std::string_view rest = response;
    std::string_view part;
    int               field_index = 0;
    std::string_view pos_field;
    std::string_view status_field;
    while (string_util::split_prefix(rest, part, ':')) {
        if (field_index == 1) {
            pos_field = part;
        } else if (field_index == 2) {
            status_field = part;
        }
        field_index++;
    }
    if (field_index > 2) {
        std::string status(status_field);
        if (!status.empty() && status.back() == ']') {
            status.pop_back();
        }
        if (_is_probing) {
            _callback.finalize_probing();
            if (atoi(status.c_str()) == 1) {
                std::vector<float> mpos;
                std::string_view   prest = pos_field;
                std::string_view   pnum;
                while (string_util::split_prefix(prest, pnum, ',')) {
                    mpos.push_back((float)atof(std::string(pnum).c_str()));
                }
                _callback.probe_succeeded(mpos);
            } else {
                _callback.probe_failed(_probe_fail_reason.empty() ? "Probe Failed" : _probe_fail_reason);
            }
            _is_probing = false;
        }
    }
}

void GrblParser::grbl_get_modal(const std::string& msg) {
    std::string_view body = msg;
    if (string_util::starts_with_ignore_case(body, "[GC:")) {
        body.remove_prefix(4);
    }
    if (!body.empty() && body.back() == ']') {
        body.remove_suffix(1);
    }
    _modal.modes = std::string(body);

    _modal.parking = "";
    _modal.program = "";

    std::string_view rest = body;
    std::string_view mode;
    while (string_util::split_prefix(rest, mode, ' ')) {
        if (mode.empty()) {
            continue;
        }
        if (mode == "M9") {
            _modal.flood = "M9";
            _modal.mist  = "M9";
            continue;
        }
        if (mode.front() == 'T') {
            _modal.tool = std::string(mode.substr(1));
        } else if (mode.front() == 'F') {
            _modal.feedrate = std::string(mode.substr(1));
        } else if (mode.front() == 'S') {
            _modal.spindle = std::string(mode.substr(1));
        } else {
            for (auto& modeType : modalModes) {
                for (auto* value : modeType.values) {
                    if (mode == value) {
                        _modal.*(modeType.field) = std::string(mode);
                    }
                }
            }
        }
    }

    _callback.update_modal(_modal);
}

bool GrblParser::handle_message(const std::string& msg) {
    if (string_util::starts_with_ignore_case(msg, "<")) {
        grbl_process_status(msg);
        return true;
    }
    if (string_util::starts_with_ignore_case(msg, "[GC:")) {
        grbl_get_modal(msg);
        return true;
    }
    // No space after "[MSG:" -- matches HashFS.cpp's log_msg("Files changed")
    // exactly (log_msg() doesn't insert one; LogStream's destructor just
    // appends the closing "]").
    if (string_util::starts_with_ignore_case(msg, "[MSG:Files changed]")) {
        _callback.refresh_files();
        return true;
    }
    if (string_util::starts_with_ignore_case(msg, "ok")) {
        _callback.handle_ok();
        return true;
    }
    if (string_util::starts_with_ignore_case(msg, "[PRB:")) {
        grbl_get_probe_result(msg);
        return true;
    }
    if (string_util::starts_with_ignore_case(msg, "[MSG:RST]")) {
        _callback.handle_hard_reset();
        return true;
    }
    if (string_util::starts_with_ignore_case(msg, "[MSG:")) {
        return false;
    }
    if (string_util::starts_with_ignore_case(msg, "[JSON:")) {
        // Strip the "[JSON:" prefix and trailing "]", matching the
        // Python version's msg[6:-1].
        if (msg.size() >= 7) {
            _callback.handle_json(msg.substr(6, msg.size() - 7));
        }
        return true;
    }
    if (string_util::starts_with_ignore_case(msg, "error:")) {
        _callback.handle_error(msg);
        return true;
    }
    if (string_util::starts_with_ignore_case(msg, "ALARM:") || string_util::starts_with_ignore_case(msg, "Hold:") ||
        string_util::starts_with_ignore_case(msg, "Door:")) {
        if (_is_probing) {
            _is_probing = false;
            _callback.probe_failed(msg);
            return true;
        }
        return false;
    }
    if (string_util::starts_with_ignore_case(msg, "Grbl ")) {
        _callback.handle_soft_reset(msg);
        return true;
    }
    return false;
}
