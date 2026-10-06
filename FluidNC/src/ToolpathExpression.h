// Copyright (c) 2026 Mitch Bradley
// Use of this source code is governed by a GPLv3 license that can be found in the LICENSE file.

// A #<param>/[expression] evaluator for the Toolpath G-code preview
// interpreter (see Toolpath.h), ported from ESP3D-WEBUI's tablet app
// (tablet/src/tablet/expression.js + parameters.js), which mirror
// FluidNC's own Expression.cpp/Parameters.cpp grammar and operator
// precedence table.
//
// Deliberately NOT sharing FluidNC's real Expression.cpp/Parameters.cpp:
// those use process-global storage (float_params/global_named_params)
// with no isolation hook, so running a preview simulation through them
// could actually mutate live machine parameters (e.g. #5061's probe
// result) -- a real hazard, not just a style concern. Every
// ToolpathParamEngine instance owns its own parameter state instead,
// exactly like the JS original's per-page (never per-request) state was
// naturally isolated from the real server-side controller.
#pragma once

#include <map>
#include <string>
#include <vector>

class ToolpathParamEngine {
public:
    ToolpathParamEngine() { _jobParamStack.emplace_back(); }

    // Resets all parameter state (named/numbered/job-scope) to a fresh
    // start -- call once at the start of a Toolpath::loadFromLines() run
    // (matches params_init()).
    void reset();

    // Reads a numeric value at line[pos]: a literal number, a #-prefixed
    // parameter reference, or (if inExpression) a unary function call or
    // signed value. Matches parameters.js's read_number(). Returns NaN on
    // failure (check with std::isnan()).
    double readNumber(const std::string& line, size_t& pos, bool inExpression);

    // Evaluates a bracketed expression at line[pos] (line[pos] must be
    // '['). Matches expression.js's expression(). Returns NaN on failure.
    double evaluateExpression(const std::string& line, size_t& pos);

    // A bare, non-parameter, non-expression numeric literal ([+-]?[\d.]*).
    // Public because O-word labels are always read this way -- never as a
    // #-param or [expression] (matches GCode.cpp's O-word grammar) -- see
    // Toolpath.cpp's use of this for the O<label> itself.
    double readFloat(const std::string& line, size_t& pos) const;

    // Parses a "#<ref>[=value]" at line[pos] (the leading '#' already
    // consumed by the caller's tokenizer). A bare reference (no '=') is
    // just consumed as a value read with no side effect -- matches
    // parameters.js's assign_param()'s comment about "G43 #[400+#<_i>]"
    // style bare reads. An assignment is queued, not applied immediately
    // -- see performAssignments().
    bool assignParam(const std::string& line, size_t& pos);

    // Applies every assignment queued by assignParam() since the last
    // call, then clears the queue. Call once per line, after that line's
    // tokenization completes -- deferring assignments this way matches
    // real G-code semantics: a value read earlier in the same line still
    // sees the pre-assignment value (e.g. "#100=#100+1" reads the OLD
    // #100 on the right-hand side).
    void performAssignments();

    // Toolpath calls this on every move so #<_x>/#<_y>/#<_z> (work
    // position) and #<_abs_x>/#<_abs_y>/#<_abs_z> (absolute/plotted
    // position) stay current -- see get_system_param() in parameters.js's
    // header comment for why G92 is the only offset this preview models.
    void setCurrentPosition(double x, double y, double z, double g92x, double g92y, double g92z);

    // Toolpath calls this whenever its modal state changes, so
    // #<_incremental>/#<_absolute> and #<_metric>/#<_imperial> reflect the
    // simulated G90/G91 and G20/G21 -- e.g. for a probe sequence that saves
    // #<_incremental> and restores the mode with G[90+#<saved>].
    void setCurrentModes(bool incremental, bool imperial);

    // A fresh, empty local-named-parameter scope, pushed/popped around a
    // $sd/run=/$localfs/run= call (see subfile.js's PUSH_JOB_SCOPE/
    // POP_JOB_SCOPE) so two files can both use e.g. #<row> as a private
    // scratch variable without clobbering each other. Named parameters
    // starting with '_' bypass this entirely (see setParam()) -- they're
    // global, matching FluidNC's real global_named_params.
    void pushJobScope();
    void popJobScope();

    // #5061-5069 (last probe position) / #5070 (probe_succeeded) --
    // Toolpath's probe-move handler publishes these itself (see
    // Toolpath.cpp's handleProbe()), since this preview generates a
    // plausible probe result rather than reading a real one.
    bool setNumberedParam(int id, double value);

private:
    struct ParamRef {
        std::string name;  // non-empty => named (already upper-cased)
        double       id = 0;
    };

    double readUnary(const std::string& line, size_t& pos);
    bool   getParamRef(const std::string& line, size_t& pos, ParamRef& ref);
    double getParam(const ParamRef& ref);
    void   setParam(const ParamRef& ref, double value);
    double getSystemParam(const std::string& upperName) const;
    double getNumberedParam(int id) const;
    static bool isNumberedParamId(int id);

    std::map<std::string, double>              _namedParams;  // leading '_' -> global-scope
    std::vector<std::map<std::string, double>> _jobParamStack;
    std::map<int, double>                      _numberedParams;
    std::vector<std::pair<ParamRef, double>>   _pendingAssignments;

    struct Position {
        double x = 0, y = 0, z = 0, g92x = 0, g92y = 0, g92z = 0;
    };
    Position _position;
    bool     _incremental = false;  // G21/G90 defaults, matching ToolpathModal
    bool     _imperial    = false;
};
