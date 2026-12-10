#pragma once

// The Probe pane's settings and the G-code they generate, kept free of
// LVGL so the logic can be built and checked on its own. A port of the
// ESP3D-WEBUI tablet's probewiz.js (itself ported from this pane), which
// it must stay compatible with: probe files saved by either UI carry the
// same "(probewiz key=value ...)" settings comment and load in both.
//
// - Edge probes one axis toward a surface: G53 machine target, G91
//   relative distance (whose sign is the direction), or G90 absolute
//   target; with an optional slow second probe after backing off by
//   Retract.
// - Bore finds the center of a hole or pocket in X, Y, or X then Y,
//   starting from somewhere inside it: for each axis it probes the - wall,
//   returns to the start, probes the + wall, and moves to the midpoint, in
//   G-code using #5061/#5062 (FluidNC's last probe position, in machine
//   coordinates), so a saved Bore probe runs on its own.
//
// Whenever a sequence changes the distance mode, it saves #<_incremental>
// first and restores G90/G91 from it at the end, so the controller records
// the mode in effect when the sequence runs -- whether sent from the pane
// or run later from a saved file.

#include <string>
#include <vector>

struct ProbeSettings {
    enum class Op { Edge, Bore };
    // Order matches the pane's mode buttons
    enum class Mode { Machine, Relative, Absolute };

    Op          op       = Op::Edge;
    Mode        mode     = Mode::Relative;  // Edge
    char        axis     = 'X';             // Edge: X, Y, or Z
    std::string boreAxes = "XY";            // Bore: "X", "Y", or "XY"
    bool        zeroWcs  = false;           // Bore: G10 L20 P0 at the center
    bool        slow     = false;           // Second, slow probe

    // Values exactly as typed; num() parses them
    std::string feed = "100", dist = "25", retract = "2", thickness = "0";
    std::string feed2 = "50", dist2 = "5", retract2 = "2", thickness2 = "0";
    std::string search = "10", tip = "0";  // Bore

    // Bounds every value, so generated and saved lines stay well under
    // FluidNC's line length limit
    static constexpr double maxValue = 999999;

    // A typed value as a number; unparseable text counts as 0, like the
    // JS's parseFloat()-or-0
    static double num(const std::string& value);
    bool          outOfRange() const;

    // The value field named by a settings-comment key (feed, dist2, ...),
    // or nullptr
    std::string*       field(const std::string& key);
    const std::string* field(const std::string& key) const;
};

// The commands Send issues, or an empty list if the settings do not make
// sense yet
std::vector<std::string> buildProbeCommands(const ProbeSettings& s);

// Why buildProbeCommands() returned nothing, for the preview
std::string probeCommandsError(const ProbeSettings& s);

// The settings comment lines that start a saved probe file
std::vector<std::string> probeHeaderLines(const ProbeSettings& s);

// Loads settings from a saved file's leading settings comment lines.
// Returns false, leaving s unchanged, if there are none.
bool applyProbeHeader(const std::string& text, ProbeSettings& s);

// The wall each G38.2 in cmds probes, in order: e.g. "X-", "X+". Bore
// results use these to pair up probe reports.
std::vector<std::string> probeTouchTags(const std::vector<std::string>& cmds);
