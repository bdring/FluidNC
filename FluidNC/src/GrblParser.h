// Copyright (c) 2026 Mitch Bradley
// Use of this source code is governed by a GPLv3 license that can be found in the LICENSE file.

// Parses status reports, modal-state reports, and other lines that FluidNC
// itself sends out a channel (the Grbl-compatible text protocol), calling
// methods on a GrblParserCallback as it recognizes them.
//
// Ported from Tablet7's grbl_parser.py (a MicroPython module that parses
// this same protocol on the client side of a tablet UI talking to FluidNC
// over UART) -- kept deliberately hardware/framework-agnostic like the
// original, so it can be unit tested on the host (see
// tests/test_unit/GrblParserTest.cpp) and reused by anything that wants to
// interpret FluidNC's own output, not just LCDChannel.
#pragma once

#include <string>
#include <vector>
#include <optional>

struct GrblOverrides {
    int feed;
    int rapid;
    int spindle;
};

// One parsed `<...>` status report. Fields the report didn't include are
// left at their empty/nullopt default -- callers should check before use,
// same as the Python version's has(state, key) checks.
struct GrblState {
    std::string                  stateName;
    std::string                  message;
    std::vector<float>           wco;
    std::vector<float>           mpos;
    std::vector<float>           wpos;
    float                        feedrate = 0;
    std::optional<int>           spindleSpeed;
    std::optional<std::string>   spindleDirection;
    std::optional<GrblOverrides> ovr;
    std::optional<int>           lineNumber;
    std::optional<bool>          flood;
    std::optional<bool>          mist;
    std::optional<std::string>   pins;
    std::optional<float>         sdPercent;
    std::optional<std::string>   sdName;
};

// The `[GC:...]` modal-state report. Empty string means "not reported" --
// distance/units/wcs/plane start at Grbl's defaults like the Python
// version's initial dict does, since a fresh connection may not see a
// modal report before the first state-dependent UI update.
struct GrblModal {
    std::string modes = "";
    std::string plane = "G17";
    std::string units = "G21";
    std::string wcs = "G54";
    std::string distance = "G90";
    std::string arc_distance;
    std::string feed;
    std::string program;
    std::string spindle;
    std::string mist;
    std::string flood;
    std::string parking;
    std::string tool;
    std::string feedrate;
};

// All methods have empty default implementations so a callback only needs
// to override the ones it cares about -- useful while this is being
// wired up incrementally.
class GrblParserCallback {
public:
    virtual void update_state(const GrblState& state) {}
    virtual void update_modal(const GrblModal& modal) {}
    virtual void refresh_files() {}
    virtual void handle_soft_reset(const std::string& msg) {}
    virtual void handle_hard_reset() {}
    virtual void handle_error(const std::string& msg) {}
    virtual void handle_ok() {}
    virtual void probe_failed(const std::string& msg) {}
    virtual void probe_succeeded(const std::vector<float>& mpos) {}
    virtual void handle_json(const std::string& msg) {}
    virtual void finalize_probing() {}

    virtual ~GrblParserCallback() = default;
};

class GrblParser {
public:
    explicit GrblParser(GrblParserCallback& callback) : _callback(callback) {}

    // Parses one line (no trailing newline) of FluidNC output. Returns
    // true if the line was recognized and dispatched to the callback,
    // false if it's an unrecognized line the caller should handle itself
    // (e.g. show as a plain log message) -- same contract as the Python
    // version's handle_message().
    bool handle_message(const std::string& msg);

    bool running() const { return _running; }

    // Call right before sending a probe command (G38.x) so the next
    // "[PRB:...]" response (or an ALARM/Hold/Door line, if the probe
    // faults instead) is recognized as this probe's own result -- both
    // paths clear this again once they've dispatched it, so it's not
    // sticky across unrelated later ALARM/Hold/Door lines.
    void begin_probing() { _is_probing = true; }

private:
    GrblParserCallback& _callback;

    std::vector<float> _WCO;
    std::optional<GrblOverrides> _OVR;
    std::vector<float> _MPOS;
    std::vector<float> _WPOS;

    GrblModal _modal;
    bool      _running = false;

    std::optional<GrblState> _grblstate;

    bool        _is_probing = false;
    std::string _probe_fail_reason;

    GrblState   grbl_parse_status(const std::string& response);
    void        grbl_process_status(const std::string& response);
    void        grbl_show_state();
    void        grbl_get_probe_result(const std::string& response);
    void        grbl_get_modal(const std::string& msg);
};
