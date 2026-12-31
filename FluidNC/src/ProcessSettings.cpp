// Copyright (c) 2020 Mitch Bradley
// Use of this source code is governed by a GPLv3 license that can be found in the LICENSE file.

#include "Settings.h"
#include "Parameters.h"  // global_named_params

#define CRASH_TEST

#include "Machine/MachineConfig.h"
#include "Configuration/RuntimeSetting.h"
#include "Configuration/AfterParse.h"
#include "Configuration/Validator.h"
#include "Driver/watchdog.h"  // feed_watchdog()
#include "Machine/Axes.h"
#include "Regexpr.h"
#include "WebUI/Authentication.h"
#include "Report.h"
#include "MotionControl.h"
#include "System.h"
#include "Limit.h"                // homingAxes
#include "SettingsDefinitions.h"  // build_info
#include "Protocol.h"             // LINE_BUFFER_SIZE
#include "Driver/heap.h"          // platform_max_free_block()
#include "UartChannel.h"          // UartChannel
#include "FileStream.h"           // FileStream()
#include "StartupLog.h"           // startupLog
#include "Driver/gpio_dump.h"     // gpio_dump()
#include "Driver/backtrace.h"     // backtrace_get(), etc.
#include "FileCommands.h"         // make_file_commands()
#include "Job.h"                  // Job::active()

#include "FluidPath.h"
#include "HashFS.h"
#ifdef HEAPDIFF
#    include "HeapDiff.h"
#endif

#include <cstdlib>  // std::abs
#include <cstring>
#include <string_view>
#include <map>
#include <filesystem>
#include <charconv>

#include <Arduino.h>  // PIN_LED

// WG Readable and writable as guest
// WU Readable and writable as user and admin
// WA Readable as user and admin, writable as admin

static Error switchInchMM(const char* value, AuthenticationLevel auth_level, Channel& out);
static Error report_init_message_cmd(const char* value, AuthenticationLevel auth_level, Channel& out);

#ifdef ENABLE_AUTHENTICATION
// If authentication is disabled, auth_level will be LEVEL_ADMIN
static bool auth_failed(Word* w, std::string_view value, AuthenticationLevel auth_level) {
    permissions_t permissions = w->getPermissions();
    switch (auth_level) {
        case AuthenticationLevel::LEVEL_ADMIN:  // Admin can do anything
            return false;                       // Nothing is an Admin auth fail
        case AuthenticationLevel::LEVEL_GUEST:  // Guest can only access open settings
            return permissions != WG;           // Anything other than RG is Guest auth fail
        case AuthenticationLevel::LEVEL_USER:   // User is complicated...
            if (value.empty()) {                // User can read anything
                return false;                   // No read is a User auth fail
            }
            return permissions == WA;  // User cannot write WA
        default:
            return true;
    }
}
#else
static bool auth_failed(Word* w, std::string_view value, AuthenticationLevel auth_level) {
    return false;
}
#endif

// Replace GRBL realtime characters with the corresponding URI-style
// escape sequence.
static std::string uriEncodeGrblCharacters(const char* clear) {
    std::string escaped;
    char        c;
    while ((c = *clear++) != '\0') {
        switch (c) {
            case '%':  // The escape character itself
                escaped += "%25";
                break;
            case '!':  // Cmd::FeedHold
                escaped += "%21";
                break;
            case '?':  // Cmd::StatusReport
                escaped += "%3F";
                break;
            case '~':  // Cmd::CycleStart
                escaped += "%7E";
                break;
            default:
                escaped += c;
                break;
        }
    }
    return escaped;
}

// Replace URI-style escape sequences like %HH with the character
// corresponding to the hex number HH.  This works with any escaped
// characters, not only those that are special to Grbl
static std::string uriDecode(std::string_view s) {
    static std::string decoded;
    decoded.clear();
    char c;
    while (!s.empty()) {
        c = s.front();
        s.remove_prefix(1);
        if (c == '%') {
            if (s.length() < 2) {
                log_error("Bad % encoding - too short");
                goto done;
            }
            uint8_t esc;
            if (!string_util::from_hex(s.substr(0, 2), esc)) {
                log_error("Bad % encoding - not hex");
                goto done;
            }
            s.remove_prefix(2);
            c = (char)esc;
        }
        decoded += c;
    }
done:
    return decoded;
}

static void show_setting(const char* name, const char* value, const char* description, Channel& out) {
    LogStream s(out, "$");
    s << name << "=" << uriEncodeGrblCharacters(value);
    if (description) {
        s << "    ";
        s << description;
    }
}

void settings_restore(uint8_t restore_flag) {
    if (restore_flag & SettingsRestore::Wifi) {
        for (Setting* s : Setting::List) {
            if (s->getType() != WEBSET) {
                s->setDefault();
            }
        }
    }

    if (restore_flag & SettingsRestore::Defaults) {
        bool restore_startup = restore_flag & SettingsRestore::StartupLines;
        for (Setting* s : Setting::List) {
            if (!s->getDescription()) {
                const char* name = s->getName();
                if (restore_startup) {  // all settings get restored
                    s->setDefault();
                } else if ((strcmp(name, "Line0") != 0) && (strcmp(name, "Line1") != 0)) {  // non startup settings get restored
                    s->setDefault();
                }
            }
        }
        log_info("Settings reset done");
    }
    if (restore_flag & SettingsRestore::Parameters) {
        for (auto idx = CoordIndex::Begin; idx < CoordIndex::End; ++idx) {
            coords[idx]->setDefault();
        }
        coords[gc_state.modal.coord_select]->get(gc_state.coord_system);
        allChannels.notifyWco();  // force next report to include WCO
    }
    log_info("Position offsets reset done");
}

extern void make_settings();
extern void make_user_commands();

void settings_init() {
    // Initialize NVS - detects and recovers from corruption
    nvs.init();

    make_settings();
    make_file_commands();
}

static Error show_help(const char* value, AuthenticationLevel auth_level, Channel& out) {
    log_string(out, "HLP:$$ $+ $# $S $L $G $I $N $x=val $Nx=line $J=line $SLP $C $X $H $F $E=err ~ ! ? ctrl-x");
    return Error::Ok;
}

static Error report_gcode(const char* value, AuthenticationLevel auth_level, Channel& out) {
    report_gcode_modes(out);
    return Error::Ok;
}

static void show_settings(Channel& out, type_t type) {
    switchInchMM(NULL, AuthenticationLevel::LEVEL_ADMIN, out);  // Print Report/Inches

    for (Setting* s : Setting::List) {
        if (s->getType() == type && s->getGrblName()) {
            show_setting(s->getGrblName(), s->getCompatibleValue(), NULL, out);
        }
    }
}

static Error report_normal_settings(const char* value, AuthenticationLevel auth_level, Channel& out) {
    show_settings(out, GRBL);  // GRBL non-axis settings
    return Error::Ok;
}
static Error list_grbl_names(const char* value, AuthenticationLevel auth_level, Channel& out) {
    log_stream(out, "$13 => $Report/Inches");

    for (Setting* setting : Setting::List) {
        const char* gn = setting->getGrblName();
        if (gn) {
            log_stream(out, "$" << gn << " => $" << setting->getName());
        }
    }
    return Error::Ok;
}
static Error list_settings(const char* value, AuthenticationLevel auth_level, Channel& out) {
    for (Setting* s : Setting::List) {
        const char* displayValue = auth_failed(s, value, auth_level) ? "<Authentication required>" : s->getStringValue();
        if (s->getType() != PIN) {
            show_setting(s->getName(), displayValue, NULL, out);
        }
    }
    return Error::Ok;
}
static Error list_changed_settings(const char* value, AuthenticationLevel auth_level, Channel& out) {
    for (Setting* s : Setting::List) {
        const char* value = s->getStringValue();
        if (!auth_failed(s, value, auth_level) && strcmp(value, s->getDefaultString())) {
            if (s->getType() != PIN) {
                show_setting(s->getName(), value, NULL, out);
            }
        }
    }
    log_string(out, "(Passwords not shown)");
    return Error::Ok;
}
static Error list_commands(const char* value, AuthenticationLevel auth_level, Channel& out) {
    for (Command* cp : Command::List) {
        const char* name    = cp->getName();
        const char* oldName = cp->getGrblName();
        LogStream   s(out, "$");
        s << name;
        if (oldName) {
            s << " or $" << oldName;
        }
        const char* description = cp->getDescription();
        if (description) {
            s << " =" << description;
        }
    }
    return Error::Ok;
}
static Error toggle_check_mode(const char* value, AuthenticationLevel auth_level, Channel& out) {
    if (state_is(State::ConfigAlarm)) {
        return Error::ConfigurationInvalid;
    }

    // Perform reset when toggling off. Check g-code mode should only work when
    // idle and ready, regardless of alarm locks. This is mainly to keep things
    // simple and consistent.
    if (state_is(State::CheckMode)) {
        report_feedback_message(Message::Disabled);
        sys.set_abort(true);
        protocol_send_event(&rtResetEvent);
    } else {
        if (!state_is(State::Idle)) {
            return Error::IdleError;  // Requires no alarm mode.
        }
        set_state(State::CheckMode);
        report_feedback_message(Message::Enabled);
    }
    return Error::Ok;
}

static Error gcode_block_mode(const char* value, AuthenticationLevel auth_level, Channel& out) {
    if (state_is(State::ConfigAlarm)) {
        return Error::ConfigurationInvalid;
    }
    auto& singleBlockPin = config->_control->_singleBlockPin;
    bool  enable;
    if (*value == '\0') {
        enable = !singleBlockPin.get();  // No value given: toggle
    } else if (string_util::equal_ignore_case(value, "On")) {
        enable = true;
    } else if (string_util::equal_ignore_case(value, "Off")) {
        enable = false;
    } else {
        return Error::InvalidValue;
    }
    if (enable == singleBlockPin.get()) {
        return Error::Ok;  // Already in the requested state
    }
    // Drive the toggle through the same pin-event path that a real single_block_pin
    // and the WebUI/pendant button use. That runs InputPin::trigger() (and the Pn:
    // string recompute) on the protocol task regardless of which task this command
    // ran on, so gcode_block_mode() itself needs no protocol context: it is
    // registered as a ReportCommand and works from any channel in any state,
    // including mid-job. Enabling while a job runs just makes it pause at the next
    // line; $GB=Off (or a cycle start per line) gets out of it.
    protocol_send_event(enable ? &pinActiveEvent : &pinInactiveEvent, &singleBlockPin);
    log_info_to(out, (enable ? "Single Block Mode Enabled" : "Single Block Mode Disabled"));
    return Error::Ok;
}

// Parses a line-number spec that may have a leading '+' or '-' (relative to
// some "current line", resolved by the caller) or be a bare absolute number.
// std::from_chars accepts a leading '-' but not '+', so that one is stripped
// before parsing. Returns false (and logs) on a malformed spec.
static bool parseLineSpec(std::string_view spec, Channel& out, bool& relative, int32_t& parsed) {
    if (spec.empty()) {
        log_error_to(out, "Missing line number");
        return false;
    }
    relative = (spec[0] == '+' || spec[0] == '-');
    if (spec[0] == '+') {
        spec = spec.substr(1);
    }
    auto result = std::from_chars(spec.data(), spec.data() + spec.length(), parsed);
    if (result.ec != std::errc() || result.ptr != spec.data() + spec.length()) {
        log_error_to(out, "Invalid line number");
        return false;
    }
    return true;
}

// A path given without a volume prefix is resolved against the volume of the
// currently active job, if any (so a breakpoint on a $LocalFS/Run file needn't
// spell out the LocalFS path), else against SD.
static const Volume& breakpointDefaultVolume() {
    Channel* jc = Job::channel();
    if (jc) {
        const std::string& name   = jc->name();
        const std::string& prefix = LocalFS.prefix;
        if (!prefix.empty() && name.compare(0, prefix.length(), prefix) == 0 && (name.length() == prefix.length() || name[prefix.length()] == '/')) {
            return LocalFS;
        }
    }
    return SD;
}

// $Breakpoint/Set=[+-]line,path arms a persistent, debugger-style breakpoint
// (Job::set_breakpoint(), see Job.h) -- checked live against whichever job is
// currently running, so this takes effect immediately even on a file that's
// already partway through executing; there is no separate "new job" step.
// Combined with $C, a breakpoint gives a check-mode dry run that stops with
// gc_state reconstructed as of that line; without $C, it stops a normal run
// there. Composed with $GB=Off (or a pin-driven single-block toggle) and a
// cycle start, it can also redirect a job that is already paused to stop
// somewhere else, running in normal mode until it gets there rather than
// single-stepping every line.
//
// path, if omitted, means the currently active job's own file. line is an
// absolute 1-based line number; +N/-N is instead relative to the current
// line of whichever active job's canonical name matches path (the active
// job itself, if path was omitted) -- e.g. $Breakpoint/Set=+5 (no path)
// stops 5 lines past wherever the current job is paused or executing right
// now. Relative addressing is an error if path doesn't name a currently
// active job, since there is no "current line" to be relative to.
static Error breakpointSet(const char* value, AuthenticationLevel auth_level, Channel& out) {
    if (state_is(State::ConfigAlarm)) {
        return Error::ConfigurationInvalid;
    }
    if (!value || !*value) {
        log_error_to(out, "Missing argument");
        return Error::InvalidValue;
    }
    std::string_view args(value);
    std::string_view lineSpec;
    string_util::split_prefix(args, lineSpec, ',');  // args is now the path, or empty if omitted

    bool    relative;
    int32_t parsed;
    if (!parseLineSpec(lineSpec, out, relative, parsed)) {
        return Error::InvalidValue;
    }

    Channel* jc = Job::channel();
    std::string path;
    if (args.empty()) {
        if (!jc) {
            log_error_to(out, "No job is active");
            return Error::IdleError;
        }
        path = jc->name();
    } else {
        path = FluidPath::canonPath(args, breakpointDefaultVolume());
    }

    int32_t target = parsed;
    if (relative) {
        if (!jc || jc->name() != path) {
            log_error_to(out, "No active job matches path; can't use a relative line number");
            return Error::InvalidValue;
        }
        target = (int32_t)jc->lineNumber() + parsed;
    }
    if (target <= 0) {
        log_error_to(out, "Invalid line number");
        return Error::InvalidValue;
    }
    Job::set_breakpoint(path, target);
    log_info_to(out, "Breakpoint set at " << path << ":" << target);
    return Error::Ok;
}

// $Breakpoint/Clear=line,path removes one breakpoint by exact match.
// $Breakpoint/Clear=N (no comma) instead removes the Nth breakpoint in
// $Breakpoint/List's order; N=0 clears all of them.
static Error breakpointClear(const char* value, AuthenticationLevel auth_level, Channel& out) {
    if (!value || !*value) {
        log_error_to(out, "Missing argument");
        return Error::InvalidValue;
    }
    std::string_view args(value);
    std::string_view first;
    string_util::split_prefix(args, first, ',');

    if (args.empty()) {
        // No comma: a bare number selects an existing breakpoint by position.
        int32_t index;
        auto    result = std::from_chars(first.data(), first.data() + first.length(), index);
        if (result.ec != std::errc() || result.ptr != first.data() + first.length() || index < 0) {
            log_error_to(out, "Invalid breakpoint number");
            return Error::InvalidValue;
        }
        if (index == 0) {
            Job::clear_all_breakpoints();
            log_info_to(out, "All breakpoints cleared");
            return Error::Ok;
        }
        if (!Job::clear_breakpoint((size_t)index)) {
            log_error_to(out, "No such breakpoint");
            return Error::InvalidValue;
        }
        log_info_to(out, "Cleared breakpoint " << index);
        return Error::Ok;
    }

    int32_t line;
    auto    result = std::from_chars(first.data(), first.data() + first.length(), line);
    if (result.ec != std::errc() || result.ptr != first.data() + first.length()) {
        log_error_to(out, "Invalid line number");
        return Error::InvalidValue;
    }
    std::string path = FluidPath::canonPath(args, breakpointDefaultVolume());
    if (!Job::clear_breakpoint(path, line)) {
        log_error_to(out, "No such breakpoint");
        return Error::InvalidValue;
    }
    log_info_to(out, "Cleared breakpoint at " << path << ":" << line);
    return Error::Ok;
}

// Plain text for now; a JSON variant will be needed eventually for UI
// consumption.
static Error breakpointList(const char* value, AuthenticationLevel auth_level, Channel& out) {
    auto& breakpoints = Job::breakpoints();
    if (breakpoints.empty()) {
        log_info_to(out, "No breakpoints set");
        return Error::Ok;
    }
    int index = 1;
    for (auto& [path, line] : breakpoints) {
        log_info_to(out, index << ": " << path << ":" << line);
        ++index;
    }
    return Error::Ok;
}

static Error disable_alarm_lock(const char* value, AuthenticationLevel auth_level, Channel& out) {
    if (state_is(State::ConfigAlarm)) {
        return Error::ConfigurationInvalid;
    }
    if (!state_is(State::Alarm)) {
        // Nothing is locked, so $X is a no-op.  In particular it must not run
        // the after_unlock macro while a job is running - that would nest a
        // macro job into the middle of the program.
        return Error::Ok;
    }
    if (config->_control->safety_door_ajar()) {
        send_alarm(ExecAlarm::StartupPin);
        return Error::CheckDoor;
    }
    if (Machine::alarmUnlockMayClearHoming(static_cast<Machine::MustHomeMode>(config->_start->_mustHome))) {
        Homing::set_all_axes_homed();
    }
    // Release every motor, including the second motor of a ganged axis.  This
    // deliberately bypasses Kinematics::releaseMotors(): that is a homing
    // primitive whose overrides apply kinematics-specific rules (CoreXY frees
    // only motor 0 of its Cartesian axes), and $X means release everything.
    Stepping::unlimit_all();
    report_feedback_message(Message::AlarmUnlock);
    set_state(State::Idle);

    config->_macros->_after_unlock.run(&out);
    return Error::Ok;
}
static Error report_ngc(const char* value, AuthenticationLevel auth_level, Channel& out) {
    report_ngc_parameters(out);
    return Error::Ok;
}
static Error msg_to_uart0(const char* value, AuthenticationLevel auth_level, Channel& out) {
    if (value && *value) {
        Channel* dest = allChannels.find("uart_channel0");
        if (dest) {
            log_msg_to(*dest, value);
        }
    }
    return Error::Ok;
}
static Error msg_to_uart1(const char* value, AuthenticationLevel auth_level, Channel& out) {
    if (value && config->_uart_channels[1] && config->_uart_channels[1]->uart() && config->_uart_channels[1]->uart()->configured()) {
        log_msg_to(*(config->_uart_channels[1]), value);
    } else if (value) {
        log_error_to(out, "uart_channel1 is not configured");
    }
    return Error::Ok;
}
static Error msg_to_channel(const char* value, AuthenticationLevel auth_level, Channel& out) {
    if (value && *value) {
        std::string_view rest(value);
        std::string_view first;
        if (string_util::split_prefix(rest, first, ',')) {
            auto channel = allChannels.find(first);
            if (channel) {
                log_msg_to(*channel, rest);
                return Error::Ok;
            } else {
                log_error("Invalid channel name " << first);
            }
        }
    } else {
        log_error("Missing channel name");
    }

    return Error::InvalidValue;
}
static Error cmd_log_msg(const char* value, AuthenticationLevel auth_level, Channel& out) {
    if (value && *value) {
        if (*value == '*') {
            log_msg(value + 1);
        } else {
            log_msg_to(out, value);
        }
    }
    return Error::Ok;
}
static Error cmd_log_error(const char* value, AuthenticationLevel auth_level, Channel& out) {
    if (value && *value) {
        if (*value == '*') {
            log_error(value + 1);
        } else {
            log_error_to(out, value);
        }
    }
    return Error::Ok;
}
static Error cmd_log_warn(const char* value, AuthenticationLevel auth_level, Channel& out) {
    if (value && *value) {
        if (*value == '*') {
            log_warn(value + 1);
        } else {
            log_warn_to(out, value);
        }
    }
    return Error::Ok;
}
static Error cmd_log_info(const char* value, AuthenticationLevel auth_level, Channel& out) {
    if (value && *value) {
        if (*value == '*') {
            log_info(value + 1);
        } else {
            log_info_to(out, value);
        }
    }
    return Error::Ok;
}
static Error cmd_log_debug(const char* value, AuthenticationLevel auth_level, Channel& out) {
    if (value && *value) {
        if (*value == '*') {
            log_debug(value + 1);
        } else {
            log_debug_to(out, value);
        }
    }
    return Error::Ok;
}
static Error cmd_log_verbose(const char* value, AuthenticationLevel auth_level, Channel& out) {
    if (value && *value) {
        if (*value == '*') {
            log_verbose(value + 1);
        } else {
            log_verbose_to(out, value);
        }
    }
    return Error::Ok;
}
static Error home(AxisMask axisMask, Channel& out) {
    // see if blocking control switches are active
    if (config->_control->pins_block_unlock()) {
        return Error::CheckStartupPins;
    }
    if (axisMask != Machine::Homing::AllCycles) {  // if not AllCycles we need to make sure the cycle is not prohibited
        // if there is a cycle it is the axis from $H<axis>
        auto n_axis = Axes::_numberAxis;
        for (axis_t axis = X_AXIS; axis < n_axis; axis++) {
            if (bitnum_is_true(axisMask, axis)) {
                auto axisConfig     = Axes::_axis[axis];
                auto homing         = axisConfig->_homing;
                auto homing_allowed = homing && homing->_allow_single_axis;
                if (!homing_allowed)
                    return Error::SingleAxisHoming;
            }
        }
    }

    if (state_is(State::ConfigAlarm)) {
        return Error::ConfigurationInvalid;
    }
    if (!Machine::Axes::homingMask) {
        return Error::SettingDisabled;
    }

    if (config->_control->safety_door_ajar()) {
        return Error::CheckDoor;  // Block if safety door is ajar.
    }

    Machine::Homing::run_cycles(axisMask);

    do {
        protocol_execute_realtime();
    } while (state_is(State::Homing));

    return Error::Ok;
}
static Error home_all(const char* value, AuthenticationLevel auth_level, Channel& out) {
    AxisMask requestedAxes = Machine::Homing::AllCycles;
    auto     retval        = Error::Ok;

    // value can be a list of cycle numbers like "21", which will run homing cycle 2 then cycle 1,
    // or a list of axis names like "XZ", which will home the X and Z axes simultaneously
    if (value && *value) {
        uint8_t    ndigits  = 0;
        const auto lenValue = strlen(value);
        for (int i = 0; i < lenValue; i++) {
            char cycleName = value[i];
            if (isdigit(cycleName)) {
                if (!Machine::Homing::axis_mask_from_cycle(cycleName - '0')) {
                    log_error("No axes for homing cycle " << cycleName);
                    return Error::InvalidValue;
                }
                ++ndigits;
            }
        }
        if (ndigits) {
            if (ndigits != lenValue) {
                log_error("Invalid homing cycle list");
                return Error::InvalidValue;
            } else {
                for (int i = 0; i < lenValue; i++) {
                    char cycleName = value[i];
                    requestedAxes  = Machine::Homing::axis_mask_from_cycle(cycleName - '0');
                    retval         = home(requestedAxes, out);
                    if (retval != Error::Ok) {
                        return retval;
                    }
                }
                return retval;
            }
        }
        if (!Axes::namesToMask(value, requestedAxes)) {
            return Error::InvalidValue;
        }
    }

    return home(requestedAxes, out);
}

static Error home_x(const char* value, AuthenticationLevel auth_level, Channel& out) {
    return home(bitnum_to_mask(X_AXIS), out);
}
static Error home_y(const char* value, AuthenticationLevel auth_level, Channel& out) {
    return home(bitnum_to_mask(Y_AXIS), out);
}
static Error home_z(const char* value, AuthenticationLevel auth_level, Channel& out) {
    return home(bitnum_to_mask(Z_AXIS), out);
}
static Error home_a(const char* value, AuthenticationLevel auth_level, Channel& out) {
    return home(bitnum_to_mask(A_AXIS), out);
}
static Error home_b(const char* value, AuthenticationLevel auth_level, Channel& out) {
    return home(bitnum_to_mask(B_AXIS), out);
}
static Error home_c(const char* value, AuthenticationLevel auth_level, Channel& out) {
    return home(bitnum_to_mask(C_AXIS), out);
}
static Error home_u(const char* value, AuthenticationLevel auth_level, Channel& out) {
    return home(bitnum_to_mask(U_AXIS), out);
}
static Error home_v(const char* value, AuthenticationLevel auth_level, Channel& out) {
    return home(bitnum_to_mask(V_AXIS), out);
}
static Error home_w(const char* value, AuthenticationLevel auth_level, Channel& out) {
    return home(bitnum_to_mask(W_AXIS), out);
}
static std::string limit_set(uint32_t mask) {
    std::string s;
    for (axis_t axis = X_AXIS; axis < MAX_N_AXIS; axis++) {
        s += bitnum_is_true(mask, Machine::Axes::motor_bit(axis, 0)) ? ::tolower(Machine::Axes::axisName(axis)[0]) : ' ';
    }
    for (axis_t axis = X_AXIS; axis < MAX_N_AXIS; axis++) {
        s += bitnum_is_true(mask, Machine::Axes::motor_bit(axis, 1)) ? toupper(Machine::Axes::axisName(axis)[0]) : ' ';
    }
    return s;
}
static Error show_limits(const char* value, AuthenticationLevel auth_level, Channel& out) {
    log_string(out, "Send ! to exit");
    log_stream(out, "Homing Axes : " << limit_set(Machine::Axes::homingMask));
    log_stream(out, "Limit Axes : " << limit_set(Machine::Axes::limitMask));
    log_string(out, "  PosLimitPins NegLimitPins Probe Toolsetter");

    const TickType_t interval = 500;
    TickType_t       limit    = xTaskGetTickCount();
    runLimitLoop              = true;
    do {
        TickType_t thisTime = xTaskGetTickCount();
        if (((long)(thisTime - limit)) > 0) {
            log_stream(out,
                       ": " << limit_set(Machine::Axes::posLimitMask) << " " << limit_set(Machine::Axes::negLimitMask)
                            << (config->_probe->probePin().get() ? " P" : "") << (config->_probe->toolsetterPin().get() ? " T" : ""));
            limit = thisTime + interval;
        }
        delay_ms(1);
        protocol_handle_events();
    } while (runLimitLoop);
    log_string(out, "");
    return Error::Ok;
}
static Error go_to_sleep(const char* value, AuthenticationLevel auth_level, Channel& out) {
    protocol_send_event(&sleepEvent);
    return Error::Ok;
}
static Error get_report_build_info(const char* value, AuthenticationLevel auth_level, Channel& out) {
    if (value && *value) {
        return Error::InvalidStatement;
    }
    report_build_info(build_info->get(), out);
    return Error::Ok;
}

const std::map<const char*, uint8_t, cmp_str> restoreCommands = {
    { "$", SettingsRestore::Defaults },   { "settings", SettingsRestore::Defaults },
    { "#", SettingsRestore::Parameters }, { "gcode", SettingsRestore::Parameters },
    { "*", SettingsRestore::All },        { "all", SettingsRestore::All },
    { "@", SettingsRestore::Wifi },       { "wifi", SettingsRestore::Wifi },
};
static Error restore_settings(const char* value, AuthenticationLevel auth_level, Channel& out) {
    if (value && *value) {
        auto it = restoreCommands.find(value);
        if (it == restoreCommands.end()) {
            return Error::InvalidStatement;
        }
        settings_restore(it->second);
        return Error::Ok;
    }
    return Error::InvalidStatement;
}

static Error showState(const char* value, AuthenticationLevel auth_level, Channel& out) {
    const char* name;
    const State state = sys.state();
    auto        it    = StateName.find(state);
    name              = it == StateName.end() ? "<invalid>" : it->second;

    log_stream(out, "State " << int(state) << " (" << name << ")");
    return Error::Ok;
}

static Error doJog(const char* value, AuthenticationLevel auth_level, Channel& out) {
    if (state_is(State::ConfigAlarm)) {
        return Error::ConfigurationInvalid;
    }

    // For jogging, you must give gc_execute_line() a line that
    // begins with $J=.  There are several ways we can get here,
    // including  $J, $J=xxx, [J]xxx.  For any form other than
    // $J without =, we reconstruct a $J= line for gc_execute_line().
    if (value && *value) {
        char jogLine[LINE_BUFFER_SIZE];
        strcpy(jogLine, "$J=");
        strcat(jogLine, value);
        return gc_execute_line(jogLine, out);
    } else {
        return Error::InvalidStatement;
    }
}

static Error listAlarms(const char* value, AuthenticationLevel auth_level, Channel& out) {
    if (state_is(State::ConfigAlarm)) {
        log_string(out, "Configuration alarm is active. Check the boot messages for 'ERR'.");
    } else if (state_is(State::Alarm)) {
        log_stream(out, "Active alarm: " << int(lastAlarm) << " (" << alarmString(lastAlarm) << ")");
    }
    if (value && *value) {
        uint32_t alarmNumber;
        if (!string_util::from_decimal(value, alarmNumber)) {
            log_stream(out, "Malformed alarm number: " << value);
            return Error::InvalidValue;
        }
        const char* alarmName = alarmString(static_cast<ExecAlarm>(alarmNumber));
        if (alarmName) {
            log_stream(out, alarmNumber << ": " << alarmName);
            return Error::Ok;
        } else {
            log_stream(out, "Unknown alarm number: " << alarmNumber);
            return Error::InvalidValue;
        }
    }

    for (auto it = AlarmNames.begin(); it != AlarmNames.end(); it++) {
        log_stream(out, static_cast<int>(it->first) << ": " << it->second);
    }
    return Error::Ok;
}

const char* errorString(Error errorNumber) {
    auto it = ErrorNames.find(errorNumber);
    return it == ErrorNames.end() ? NULL : it->second;
}

static Error listErrors(const char* value, AuthenticationLevel auth_level, Channel& out) {
    if (value && *value) {
        uint32_t errorNumber;
        if (!string_util::from_decimal(value, errorNumber)) {
            log_stream(out, "Malformed error number: " << value);
            return Error::InvalidValue;
        }
        const char* errorName = errorString(static_cast<Error>(errorNumber));
        if (errorName) {
            log_stream(out, errorNumber << ": " << errorName);
            return Error::Ok;
        } else {
            log_stream(out, "Unknown error number: " << errorNumber);
            return Error::InvalidValue;
        }
    }

    for (auto it = ErrorNames.begin(); it != ErrorNames.end(); it++) {
        log_stream(out, static_cast<int>(it->first) << ": " << it->second);
    }
    return Error::Ok;
}

static Error motor_control(const char* value, bool disable) {
    if (state_is(State::ConfigAlarm)) {
        return Error::ConfigurationInvalid;
    }

    while (value && isspace(*value)) {
        ++value;
    }
    if (!value || *value == '\0') {
        log_info((disable ? "Dis" : "En") << "abling all motors");
        Axes::set_disable(disable, true);
        return Error::Ok;
    }

    auto axes = config->_axes;

    if (axes->_sharedStepperDisable.defined()) {
        log_error("Cannot " << (disable ? "dis" : "en") << "able individual axes with a shared disable pin");
        return Error::InvalidStatement;
    }

    axis_t axis = Machine::Axes::axisNum(value);
    if (axis == INVALID_AXIS) {
        return Error::InvalidValue;
    }
    log_info((disable ? "Dis" : "En") << "abling " << value << " motors");

    if (axis == INVALID_AXIS || axis >= axes->_numberAxis || axes->_axis[axis] == nullptr) {
        return Error::InvalidValue;
    }
    axes->set_disable(axis, disable, true);
    return Error::Ok;
}
static Error motor_disable(const char* value, AuthenticationLevel auth_level, Channel& out) {
    return motor_control(value, true);
}

static Error motor_enable(const char* value, AuthenticationLevel auth_level, Channel& out) {
    return motor_control(value, false);
}

static Error motors_init(const char* value, AuthenticationLevel auth_level, Channel& out) {
    Axes::config_motors();
    return Error::Ok;
}

static Error macros_run(const char* value, AuthenticationLevel auth_level, Channel& out) {
    if (value && *value) {
        size_t macro_num = (*value) - '0';

        auto ok = config->_macros->_macro[macro_num].run(&out);
        return ok ? Error::Ok : Error::NumberRange;
    }
    log_error("$Macros/Run requires a macro number argument");
    return Error::InvalidStatement;
}

static Error dump_config(const char* value, AuthenticationLevel auth_level, Channel& out) {
    Channel* ss;
    if (value && *value) {
        // Use a file on the local file system unless there is an explicit prefix like /sd/
        std::error_code ec;

        try {
            //            ss = new FileStream(std::string(value), "", "w");
            ss = new FileStream(value, "w", LocalFS);
        } catch (const ErrorException& e) { return e.error(); }
    } else {
        ss = &out;
    }
    try {
        Configuration::Generator generator(*ss);
        config->group(generator);
    } catch (std::exception& ex) { log_info("Config dump error: " << ex.what()); }
    if (value && *value) {
        drain_messages();
        delete ss;
    }
    return Error::Ok;
}

static Error report_init_message_cmd(const char* value, AuthenticationLevel auth_level, Channel& out) {
    report_init_message(out);

    return Error::Ok;
}

static Error switchInchMM(const char* value, AuthenticationLevel auth_level, Channel& out) {
    if (value && *value) {
        config->_reportInches = ((value[0] == '1') ? true : false);
    } else {
        log_stream(out, "$13=" << (config->_reportInches ? "1" : "0"));
    }

    return Error::Ok;
}

static Error showChannelInfo(const char* value, AuthenticationLevel auth_level, Channel& out) {
    allChannels.listChannels(out);
    return Error::Ok;
}

static Error showStartupLog(const char* value, AuthenticationLevel auth_level, Channel& out) {
    StartupLog::dump(out);
    return Error::Ok;
}

static Error showBacktrace(const char* value, AuthenticationLevel auth_level, Channel& out) {
    backtrace_t bt;
    if (!backtrace_get(&bt)) {
        log_stream(out, "No saved backtrace from a previous crash");
        return Error::Ok;
    }
    log_stream(out, "Backtrace from previous crash:");
    log_stream(out, "  PC:       0x" << String(bt.pc, HEX).c_str());
    log_stream(out, "  ExcCause: " << bt.exccause);
    if (bt.excvaddr) {
        log_stream(out, "  ExcVAddr: 0x" << String(bt.excvaddr, HEX).c_str());
    }
    // Output in the standard ESP32 Backtrace format for the stack trace decoder
    String btLine = "Backtrace:";
    for (size_t i = 0; i < bt.num_addresses; i++) {
        btLine += " 0x" + String(bt.addresses[i], HEX) + ":0x00000000";
    }
    log_stream(out, btLine.c_str());
    return Error::Ok;
}

#ifdef CRASH_TEST
static Error forceCrash(const char* value, AuthenticationLevel auth_level, Channel& out) {
    log_stream(out, "Forcing crash by writing to address 0");
    delay_ms(100);  // Let the message flush
    *(volatile int*)0 = 0;
    return Error::Ok;  // Never reached
}
#endif

static Error showGPIOs(const char* value, AuthenticationLevel auth_level, Channel& out) {
    gpio_dump(out);
    return Error::Ok;
}

#include "UartTypes.h"

static Error uartPassthrough(const char* value, AuthenticationLevel auth_level, Channel& out) {
    uint32_t    timeout = 2000;
    std::string uart_name("auto");
    objnum_t    uart_num;

    if (value && *value) {
        std::string_view rest(value);
        std::string_view first;
        while (string_util::split_prefix(rest, first, ',')) {
            if (string_util::equal_ignore_case(first, "auto")) {
                uart_name = "auto";
            } else if (!first.empty() && ::tolower(first.back()) == 's') {
                first.remove_suffix(1);
                if (!string_util::from_decimal(first, timeout)) {
                    log_error_to(out, "Invalid timeout number");
                    return Error::InvalidValue;
                }
                timeout *= 1000;
            } else {
                uart_name = first;
            }
        }
    }
    Uart* downstream_uart = nullptr;
    if (uart_name == "auto") {
        // Find a UART device with a non-empty passthrough_baud config item
        for (uart_num = 1; uart_num < MAX_N_UARTS; ++uart_num) {
            downstream_uart = config->_uarts[uart_num];
            if (downstream_uart) {
                if (downstream_uart->_passthrough_baud != 0) {
                    break;
                }
            }
        }
        if (uart_num == MAX_N_UARTS) {
            log_error_to(out, "No uart has passthrough_baud configured");
            return Error::InvalidValue;
        }
    } else {
        // Find a UART device that matches the name
        for (uart_num = 1; uart_num < MAX_N_UARTS; ++uart_num) {
            downstream_uart = config->_uarts[uart_num];
            if (downstream_uart) {
                if (downstream_uart->name() == uart_name) {
                    if (downstream_uart->_passthrough_baud == 0) {
                        log_error_to(out, uart_name << " does not have passthrough_baud configured");
                        return Error::InvalidValue;
                    } else {
                        break;
                    }
                }
            }
        }
        if (uart_num == MAX_N_UARTS) {
            log_error_to(out, uart_name << " does not exist");
            return Error::InvalidValue;
        }
    }

    if (!downstream_uart || !downstream_uart->configured()) {
        log_error_to(out, "Selected UART is not configured");
        return Error::InvalidValue;
    }

    out.pause();  // Stop input polling on the upstream channel

    UartChannel* channel = nullptr;
    for (size_t n = 0; (channel = config->_uart_channels[n]) != nullptr; ++n) {
        if (channel->uart_num() == uart_num) {
            break;
        }
        channel = nullptr;  // Leave channel null if not found
    }

    if (channel) {
        channel->pause();
    }
    downstream_uart->enterPassthrough();

    const int buflen = 256;
    uint8_t   buffer[buflen];

    TickType_t last_ticks = xTaskGetTickCount();

    // A passthrough session lasts as long as traffic keeps flowing - flashing
    // a pendant through it takes minutes - so keep the task watchdog fed.
    while (xTaskGetTickCount() - last_ticks < timeout) {
        feed_watchdog();
        size_t len;
        len = out.timedReadBytes((char*)buffer, buflen, 10);
        if (len > 0) {
            last_ticks = xTaskGetTickCount();
            downstream_uart->write(buffer, len);
        }
        len = downstream_uart->timedReadBytes((char*)buffer, buflen, 10);
        if (len > 0) {
            last_ticks = xTaskGetTickCount();
            out.write(buffer, len);
        }
    }

    downstream_uart->exitPassthrough();
    if (channel) {
        channel->resume();
    }
    out.resume();
    return Error::Ok;
}

std::map<std::string, Pin*> pins;

static Error setGPIOInput(const char* value, AuthenticationLevel auth_level, Channel& out) {
    if (pins.find(value) == pins.end()) {
        Pin* thePin = new Pin(Pin::create(value));
        pins[value] = thePin;
    }

    pins[value]->setAttr(Pin::Attr::Input);
    log_info("Pin " << value << " set to input");

    return Error::Ok;
}

static Error setGPIOOutput(const char* value, AuthenticationLevel auth_level, Channel& out) {
    if (pins.find(value) == pins.end()) {
        Pin* thePin = new Pin(Pin::create(value));
        pins[value] = thePin;
    }

    pins[value]->setAttr(Pin::Attr::Output);
    log_info("Pin " << value << " set to output");

    return Error::Ok;
}

static Error readGPIO(const char* value, AuthenticationLevel auth_level, Channel& out) {
    if (pins.find(value) == pins.end()) {
        Pin* thePin = new Pin(Pin::create(value));
        pins[value] = thePin;
        thePin->setAttr(Pin::Attr::Input);
    }

    const auto v = pins[value]->read() ? "on" : "off";
    log_info("Pin " << value << " reads " << v);

    return Error::Ok;
}

static Error writeGPIOOn(const char* value, AuthenticationLevel auth_level, Channel& out) {
    if (pins.find(value) == pins.end()) {
        Pin* thePin = new Pin(Pin::create(value));
        pins[value] = thePin;
        thePin->setAttr(Pin::Attr::Output);
    }

    pins[value]->synchronousWrite(true);
    log_info("Pin " << value << " is on");

    return Error::Ok;
}

static Error writeGPIOOff(const char* value, AuthenticationLevel auth_level, Channel& out) {
    if (pins.find(value) == pins.end()) {
        Pin* thePin = new Pin(Pin::create(value));
        pins[value] = thePin;
        thePin->setAttr(Pin::Attr::Output);
    }

    pins[value]->synchronousWrite(0);
    log_info("Pin " << value << " is off");

    return Error::Ok;
}

// A negative interval also reports while idle; see Channel::setReportInterval()
static const char* idle_note(int32_t interval) {
    return interval < 0 ? ", including while idle" : "";
}

static Error setReportInterval(const char* value, AuthenticationLevel auth_level, Channel& out) {
    if (value && *value) {
        int32_t intValue;

        if (!string_util::from_decimal(value, intValue)) {
            return Error::BadNumberFormat;
        }

        int32_t actual = out.setReportInterval(intValue);
        if (actual) {
            log_info(out.name() << " auto report interval set to " << std::abs(actual) << " ms" << idle_note(actual));
        } else {
            log_info(out.name() << " auto reporting turned off");
        }

        // Send a full status report immediately so the client has all the data
        out.notifyWco();
        out.notifyOvr();

        return Error::Ok;
    }

    int32_t actual = out.getReportInterval();
    if (actual) {
        log_info_to(out, out.name() << " auto report interval is " << std::abs(actual) << " ms" << idle_note(actual));
    } else {
        log_info_to(out, out.name() << " auto reporting is off");
    }
    return Error::Ok;
}

static Error sendAlarm(const char* value, AuthenticationLevel auth_level, Channel& out) {
    int32_t   intValue = value ? atoi(value) : 0;
    ExecAlarm alarm    = static_cast<ExecAlarm>(intValue);
    log_debug("Sending alarm " << intValue << " " << alarmString(alarm));
    send_alarm(alarm);
    return Error::Ok;
}

static Error showHeap(const char* value, AuthenticationLevel auth_level, Channel& out) {
    if (size_t maxBlock = platform_max_free_block()) {
        log_info("Heap free: " << xPortGetFreeHeapSize() << " min: " << heapLowWater << " max block: " << (unsigned)maxBlock
                               << " min max block: " << maxBlockLowWater);
    } else {
        log_info("Heap free: " << xPortGetFreeHeapSize() << " min: " << heapLowWater);
    }
    return Error::Ok;
}

static Error list_parameters(const char* value, AuthenticationLevel auth_level, Channel& out) {
    list_global_params(out);
    list_local_params(out);
    return Error::Ok;
}

// Commands use the same syntax as Settings, but instead of setting or
// displaying a persistent value, a command causes some action to occur.
// That action could be anything, from displaying a run-time parameter
// to performing some system state change.  Each command is responsible
// for decoding its own value string, if it needs one.
void make_user_commands() {
    new ReportCommand("GD", "GPIO/Dump", showGPIOs, anyState);
    new UserCommand("GI", "GPIO/Input", setGPIOInput, anyState);
    new UserCommand("GO", "GPIO/Output", setGPIOOutput, anyState);
    new UserCommand("G+", "GPIO/On", writeGPIOOn, anyState);
    new UserCommand("G-", "GPIO/Off", writeGPIOOff, anyState);
    new ReportCommand("GR", "GPIO/Read", readGPIO, anyState);

    new ReportCommand("CI", "Channel/Info", showChannelInfo, anyState);
    new ReportCommand("CD", "Config/Dump", dump_config, anyState);
    new ReportCommand("", "Help", show_help, anyState);
    new ReportCommand("T", "State", showState, anyState);

    new ReportCommand("$", "GrblSettings/List", report_normal_settings, anyState);
    new ReportCommand("L", "GrblNames/List", list_grbl_names, anyState);
    new ReportCommand("Limits", "Limits/Show", show_limits, cycleOrHold);
    new ReportCommand("S", "Settings/List", list_settings, anyState);
    new ReportCommand("SC", "Settings/ListChanged", list_changed_settings, anyState);
    new ReportCommand("CMD", "Commands/List", list_commands, anyState);
    new ReportCommand("A", "Alarms/List", listAlarms, anyState);
    new ReportCommand("E", "Errors/List", listErrors, anyState);
    new UserCommand("C", "GCode/Check", toggle_check_mode, anyState);
    new ReportCommand("GB", "GCode/BlockMode", gcode_block_mode, anyState);
    new ReportCommand(NULL, "Breakpoint/Set", breakpointSet, anyState);
    new ReportCommand(NULL, "Breakpoint/Clear", breakpointClear, anyState);
    new ReportCommand(NULL, "Breakpoint/List", breakpointList, anyState);
    new UserCommand("X", "Alarm/Disable", disable_alarm_lock, anyState);
    new UserCommand("NVX", "Settings/Erase", Setting::eraseNVS, notIdleOrAlarm, WA);
    new ReportCommand("V", "Settings/Stats", Setting::report_nvs_stats, notIdleOrAlarm);
    new ReportCommand("#", "GCode/Offsets", report_ngc, anyState);
    new UserCommand("MD", "Motor/Disable", motor_disable, notIdleOrAlarm);
    new UserCommand("ME", "Motor/Enable", motor_enable, notIdleOrAlarm);
    new UserCommand("MI", "Motors/Init", motors_init, notIdleOrAlarm);

    new UserCommand("RM", "Macros/Run", macros_run, nullptr);
    new ReportCommand("PL", "Parameters/List", list_parameters, nullptr);

    new UserCommand("H", "Home", home_all, allowConfigStates);
    new UserCommand("HX", "Home/X", home_x, allowConfigStates);
    new UserCommand("HY", "Home/Y", home_y, allowConfigStates);
    new UserCommand("HZ", "Home/Z", home_z, allowConfigStates);
    new UserCommand("HA", "Home/A", home_a, allowConfigStates);
    new UserCommand("HB", "Home/B", home_b, allowConfigStates);
    new UserCommand("HC", "Home/C", home_c, allowConfigStates);
    new UserCommand("HU", "Home/U", home_u, allowConfigStates);
    new UserCommand("HV", "Home/V", home_v, allowConfigStates);
    new UserCommand("HW", "Home/W", home_w, allowConfigStates);

    new ReportCommand("MU0", "Msg/Uart0", msg_to_uart0, anyState);
    new ReportCommand("MU1", "Msg/Uart1", msg_to_uart1, anyState);
    new ReportCommand("MC", "Msg/Channel", msg_to_channel, anyState);
    new ReportCommand("LM", "Log/Msg", cmd_log_msg, anyState);
    new ReportCommand("LE", "Log/Error", cmd_log_error, anyState);
    new ReportCommand("LW", "Log/Warn", cmd_log_warn, anyState);
    new ReportCommand("LI", "Log/Info", cmd_log_info, anyState);
    new ReportCommand("LD", "Log/Debug", cmd_log_debug, anyState);
    new ReportCommand("LV", "Log/Verbose", cmd_log_verbose, anyState);

    new UserCommand("SLP", "System/Sleep", go_to_sleep, notIdleOrAlarm);
    new ReportCommand("I", "Build/Info", get_report_build_info, anyState);
    new UserCommand("RST", "Settings/Restore", restore_settings, notIdleOrAlarm, WA);

    new ReportCommand("SA", "Alarm/Send", sendAlarm, anyState);
    new ReportCommand("Heap", "Heap/Show", showHeap, anyState);
#ifdef HEAPDIFF
    new ReportCommand("HS", "Heap/Snapshot", heap_snapshot, anyState);
    new ReportCommand("HD", "Heap/Diff", heap_diff, anyState);
    new ReportCommand("HRef", "Heap/Refs", heap_refs, anyState);
#endif
    new ReportCommand("SS", "Startup/Show", showStartupLog, anyState);
    new ReportCommand("BS", "Backtrace/Show", showBacktrace, anyState);
#ifdef CRASH_TEST
    new UserCommand("CRASH", "Crash/Test", forceCrash, anyState);
#endif
    new UserCommand("UP", "Uart/Passthrough", uartPassthrough, notIdleOrAlarm);

    new ReportCommand("RI", "Report/Interval", setReportInterval, anyState);

    new ReportCommand("13", "Report/Inches", switchInchMM, notIdleOrAlarm);

    new ReportCommand("GS", "GRBL/Show", report_init_message_cmd, anyState);

    new AsyncUserCommand("J", "Jog", doJog, notIdleOrJog);
    new ReportCommand("G", "GCode/Modes", report_gcode, anyState);
};

// This is the handler for all forms of settings commands,
// $..= and [..], with and without a value.
Error do_command_or_setting(std::string_view key, std::string_view value, bool has_value, AuthenticationLevel auth_level, Channel& out) {
    // has_value is false for $key without =, or [key] with nothing following.
    // It is true, with an empty value, for $key= with nothing following
    // the = , which sets a string setting to the empty string.

    // Try to execute a command.  Commands handle values internally;
    // you cannot determine whether to set or display solely based on
    // the presence of a value.
    for (Command* cp : Command::List) {
        bool usedGrblName = cp->getGrblName() && string_util::equal_ignore_case(cp->getGrblName(), key);
        if (usedGrblName || string_util::equal_ignore_case(cp->getName(), key)) {
            if (auth_failed(cp, value, auth_level)) {
                return Error::AuthenticationFailed;
            }
            // Run the state guard before draining the planner, so a command
            // that is going to be rejected does not needlessly wait for
            // motion to finish.  cp->action() re-checks the guard and returns
            // the rejection code.
            if (!cp->disallowed() && cp->drains_buffer()) {
                protocol_buffer_synchronize();
            }
            if (value.empty()) {
                return cp->action("", auth_level, out);
            }
            std::string s(value);
            return cp->action(s.c_str(), auth_level, out);
        }
    }

    // First search the yaml settings by name. If found, set a new
    // value if one is given, otherwise display the current value
    try {
        Configuration::RuntimeSetting rts(key, value, out);
        config->group(rts);

        if (rts.isHandled_) {
            if (!value.empty()) {
                // Validate only if something changed, not for display
                try {
                    Configuration::Validator validator;
                    config->validate();
                    config->group(validator);
                } catch (std::exception& ex) {
                    log_error("Validation error: " << ex.what());
                    return Error::ConfigurationInvalid;
                }

                Configuration::AfterParse afterParseHandler;
                config->afterParse();
                config->group(afterParseHandler);
            }
            return Error::Ok;
        }
    } catch (std::exception& ex) {
        log_error("Configuration change failed: " << ex.what());
        return Error::ConfigurationInvalid;
    }

    // Next search the settings list by text name. If found, set a new
    // value if one is given, otherwise display the current value
    for (Setting* s : Setting::List) {
        if (string_util::equal_ignore_case(s->getName(), key)) {
#if 0
            if (auth_failed(s, value, auth_level)) {
                return Error::AuthenticationFailed;
            }
#endif
            if (!has_value) {
                show_setting(s->getName(), s->getStringValue(), NULL, out);
                return Error::Ok;
            }
            return s->setStringValue(uriDecode(value));
        }
    }

    // Then search the setting list by compatible name.  If found, set a new
    // value if one is given, otherwise display the current value in compatible mode
    for (Setting* s : Setting::List) {
        if (s->getGrblName() && string_util::equal_ignore_case(s->getGrblName(), key)) {
#if 0
            if (auth_failed(s, value, auth_level)) {
                return Error::AuthenticationFailed;
            }
#endif
            if (!has_value) {
                show_setting(s->getGrblName(), s->getCompatibleValue(), NULL, out);
                return Error::Ok;
            }
            return s->setStringValue(uriDecode(value));
        }
    }

    // If we did not find an exact match and there is no value,
    // indicating a display operation, we allow partial matches
    // and display every possibility.  This only applies to the
    // text form of the name, not to the nnn and ESPnnn forms.
    if (!has_value) {
        bool found = false;
        for (Setting* s : Setting::List) {
            auto test = s->getName();
            // The C++ standard regular expression library supports many more
            // regular expression forms than the simple one in Regex.cpp, but
            // consumes a lot of FLASH.  The extra capability is rarely useful
            // especially now that there are only a few NVS settings.
            if (regexMatch(key, test, false)) {
                const char* displayValue = s->getStringValue();
#if 0
                if (auth_failed(s, value, auth_level)) {
                    displayValue = "<Authentication required>";
                }
#endif
                show_setting(test, displayValue, NULL, out);
                found = true;
            }
        }
        if (found) {
            return Error::Ok;
        }
    }
    return Error::InvalidStatement;
}

Error settings_execute_line(const char* line, Channel& out, AuthenticationLevel auth_level) {
    std::string_view key(line + 1);
    std::string_view value;

    bool has_value;
    if (*line == '[') {
        // [ESPxxx] with nothing after ] has no value
        string_util::split(key, value, ']');
        has_value = !value.empty();
    } else {
        // $xxx= with nothing after has a value, the empty string
        has_value = string_util::split(key, value, '=');
    }
    key = string_util::trim(key);

    return do_command_or_setting(key, value, has_value, auth_level, out);
}

// Does this line have to run on the protocol task?  gcode always does; a '$'
// or '[' command is looked up in Command::List and answers with
// needs_protocol_context() (WebCommand defaults true, WebReportCommand
// false); an unregistered "$name" is a yaml/NVS setting - a write must be
// ordered, a read may run anywhere; an unknown "[name]" is treated
// conservatively.  Called with leading whitespace already skipped, line[0] != 0.
static bool line_needs_protocol_context(const char* line) {
    std::string_view name;
    bool             has_value;
    if (line[0] == '[') {
        // [ESPxxx] or [Full/Name] - the name runs to the ']'.
        const char* rb = strchr(line, ']');
        if (!rb) {
            return true;  // malformed
        }
        name      = std::string_view(line + 1, rb - (line + 1));
        has_value = rb[1] != '\0';
    } else if (line[0] == '$') {
        size_t end = 1;
        while (line[end] && line[end] != '=' && line[end] != ' ' && line[end] != '\t') {
            ++end;
        }
        name      = std::string_view(line + 1, end - 1);
        has_value = line[end] == '=';
    } else {
        return true;  // gcode
    }

    for (Command* cp : Command::List) {
        if ((cp->getGrblName() && string_util::equal_ignore_case(cp->getGrblName(), name)) ||
            string_util::equal_ignore_case(cp->getName(), name)) {
            return cp->needs_protocol_context();
        }
    }
    // Unregistered: a '$' name is a yaml/NVS setting - a write must be
    // ordered; an unknown [ESPxxx] is treated conservatively.
    return line[0] == '[' ? true : has_value;
}

// Run a '$' / '[' command right here (the polling task or the protocol task).
// Never reaches gcode or the planner.
static Error run_command_inline(const char* line, Channel& channel, AuthenticationLevel auth_level) {
    if (gc_state.skip_blocks) {
        return Error::Ok;
    }
    // A command that throws must answer with an error, not take the task
    // down.  $CD=/sd/x with no card throws ErrorException from FileStream,
    // and $GI=<reserved pin> throws AssertionFailed from Pin::create; either
    // one escaping to loop() ends command processing, and a second one
    // stalls the controller for good.
    try {
        return settings_execute_line(line, channel, auth_level);
    } catch (const ErrorException& e) { return e.error(); } catch (const std::exception& ex) {
        log_error_to(channel, "Command failed: " << ex.what());
        return Error::InvalidStatement;
    }
}

Error execute_line(const char* line, Channel& channel, AuthenticationLevel auth_level, bool on_protocol_task) {
    // Empty or comment line. For syncing purposes.
    if (line[0] == 0) {
        return Error::Ok;
    }
    // Skip leading whitespace
    while (isspace(*line)) {
        ++line;
    }
    if (line[0] == 0) {
        return Error::Ok;
    }

    bool needs_context = line_needs_protocol_context(line);

    if (!on_protocol_task) {
        // Called from the polling task.  One locked read: jc is nullptr when
        // no job is running, so this classification cannot race a nest/unnest.
        Channel* jc = Job::channel();
        if (jc && &channel != jc) {
            // Interloper while a job runs: reject anything that needs the
            // protocol task; run the side-effect-free rest here so it is not
            // stuck behind a consumer that is blocked in the planner.
            if (needs_context) {
                return Error::AnotherInterfaceBusy;
            }
            return run_command_inline(line, channel, auth_level);
        }
        // The job's own line, or any line when no job is running: hand it to
        // protocol_main_loop so ordering and reply routing are unchanged.
        return cmd_queue_defer(line, channel) ? Error::Deferred : Error::AnotherInterfaceBusy;
    }

    // on_protocol_task: run it for real.
    if (line[0] == '$' || line[0] == '[') {
        return run_command_inline(line, channel, auth_level);
    }
    // Everything else is gcode. Block if in an alarm state or jog mode.
    if (state_is(State::Alarm) || state_is(State::Critical) || state_is(State::ConfigAlarm) || state_is(State::Jog)) {
        return Error::SystemGcLock;
    }
    Error result = gc_execute_line(line, channel);
    if (result != Error::Ok && result != Error::Reset && result != Error::Deferred) {
        log_error_to(channel, "Bad GCode: " << line);
        if (Job::active()) {
            send_alarm(ExecAlarm::GCodeError);
        }
    }
    return result;
}
