#pragma once

// Renders a 2D projection of a G-code toolpath onto an LVGL canvas.
// Ported from ESP3D-WEBUI's tablet/src/tablet/displayer.js -- the
// projection math (oblique/top-down view), auto-fit scaling, and
// rapid/cut/first-move coloring are a direct transliteration. Two
// deliberate departures from the JS original:
//
// - displayer.js runs the G-code through its Toolpath interpreter TWICE
//   (once with a bbox-only callback to size the canvas, once with a
//   draw callback), and for arcs it computes the bounding box
//   analytically via a quadrant-crossing decision tree. Here, Toolpath
//   runs once; arcs are tessellated into line segments immediately
//   (addArcCurve() below), and the bounding box is just the min/max over
//   every tessellated point -- simpler, and just as correct, at the cost
//   of holding the whole segment list in memory between the fetch and
//   the draw (fine on this board's PSRAM).
// - No machine-bounds overlay (displayer.js's drawMachineBounds(), tied
//   to $Axis/MaxTravel and homing direction settings this port doesn't
//   have plumbed to the LCD yet). View cycling is just oblique <-> top,
//   not the JS original's 4-state (with/without bounds) cycle.
//
// $sd/run=/$localfs/run= sub-file expansion happens one level up, in
// TabletGui (see its toolpath-loading code) -- showToolpath() below
// takes an already-expanded ToolpathProgramLine list, not raw text, so
// this class doesn't need to know anything about fetching.

#include "Toolpath.h"

#include <lvgl.h>

#include <cmath>
#include <string>
#include <vector>

class ToolpathDisplayer : public ToolpathCallback {
public:
    // Creates the canvas as a child of `parent`, at the given position
    // and size. Safe to call once; the canvas persists for the object's
    // lifetime (only its content changes on later showToolpath() calls).
    void build(lv_obj_t* parent, int x, int y, int w, int h);

    // Interprets `program` (already sub-file-expanded -- see
    // ToolpathProgram.h) and redraws the canvas with its toolpath.
    void showToolpath(const std::vector<ToolpathProgramLine>& program);

    // Convenience for a program with no $.../run= references.
    void showToolpath(const std::vector<std::string>& gcodeLines);

    // Blanks the canvas (e.g. when no file is loaded).
    void clear();

    // Moves the tool marker to `pos` (work-space, same coordinates as the
    // toolpath's own -- i.e. as-plotted, WCO/G92 already applied by the
    // caller same as real WPOS is). Call on every real status update
    // (see TabletGui::update_state()) -- matches displayer.js's
    // reDrawTool(), but as a genuine LVGL object moved with
    // lv_obj_set_pos() rather than manual canvas pixel save/restore:
    // LVGL's own compositor already handles erasing the old position and
    // drawing the new one when an object moves, so there's no need to
    // snapshot/restore canvas pixels by hand.
    //
    // Before a file is loaded (_segments empty), the view itself is
    // defined by the tool's current position (see render()'s default-box
    // comment), so this triggers a full render() rather than just
    // repositioning the marker within the last-computed scale.
    void moveTool(const ToolpathPoint& pos);

    // Forgets the lowest Z reached so far (see the elevator display's
    // comment on _lowestZReached) -- call when a program actually starts
    // running, e.g. on the Idle->Run transition (TabletGui::update_state()).
    // showToolpath() also resets it, since loading a (possibly different)
    // file makes any previously tracked low irrelevant.
    void resetLowestZ();

private:
    lv_obj_t*   _canvas    = nullptr;
    lv_color_t* _canvasBuf = nullptr;
    int32_t     _canvasW   = 0;
    int32_t     _canvasH   = 0;

    // A small circle, child of _canvas so its coordinates are naturally
    // relative to the canvas's own origin -- see moveTool().
    lv_obj_t* _toolMarker = nullptr;

    // The loaded path's own X/Y/Z extent (excluding the tool marker's
    // position), shown top-right -- see render()'s bbox-text comment.
    lv_obj_t* _bboxLabel = nullptr;

    // ---- Elevator (Z position indicator, right edge of the canvas) ----
    // A thin vertical track spanning the loaded path's own Z extent
    // (_zMin/_zMax, computed alongside the bbox text -- see render()),
    // with two markers sliding along it: _elevatorCar at the tool's
    // current Z, and _elevatorLow (a different color) at the lowest Z
    // the tool has actually reached since resetLowestZ() -- unlike
    // _zMin, which is the path's own planned extent, this tracks where
    // the tool has really been, so it starts at the current Z and can
    // only move down until reset.
    lv_obj_t* _elevatorTrack = nullptr;
    lv_obj_t* _elevatorCar   = nullptr;
    lv_obj_t* _elevatorLow   = nullptr;
    lv_obj_t* _lowestZLabel  = nullptr;  // the numeric Z value, next to _elevatorLow -- see positionElevator()
    int32_t   _elevatorX      = 0;
    // The full vertical space available for the shaft; positionElevator()
    // shrinks the actually-drawn track within this when the path has no Z
    // range to show (_zMax == _zMin), rather than stretching a degenerate
    // range across the whole thing.
    int32_t _elevatorAvailTop    = 0;
    int32_t _elevatorAvailHeight = 0;
    double    _zMin = 0;
    double    _zMax = 1;
    double    _lowestZReached = 0;
    bool      _haveLowestZ    = false;
    void      positionElevator();

    // Tessellated draw list -- see the file header comment for why arcs
    // are flattened into line segments up front instead of redrawn from
    // Toolpath output on a second interpreter pass.
    struct DrawSegment {
        ToolpathPoint a, b;
        bool          rapid;       // true for G0, false for G1/G2/G3
        bool          firstMove;   // still-positioning-before-any-cut hint (see displayer.js's initialMoves)
    };
    std::vector<DrawSegment> _segments;
    bool                     _sawCut = false;  // becomes true once a non-rapid move with real XY motion happens

    // ---- View state ----
    // 0 = oblique (matches displayer.js's obliqueView()), 1 = top-down.
    // Starts in top view (1) so the default, no-file-loaded view (see
    // render()) matches the user's expectation of a plan view of the
    // origin -- oblique/top can still be cycled by tapping, as usual.
    int _viewMode = 1;

    struct Projection {
        double xx, xy, xz, yx, yy, yz;
    };
    Projection    currentProjection() const;
    ToolpathPoint project(const ToolpathPoint& p) const;

    // Scale/offset from the last render(), reused by moveTool() so it
    // doesn't need to recompute the bounding box on every position
    // update -- see xToPixel()/yToPixel().
    double _scaler  = 1;
    double _xOffset = 0;
    double _yOffset = 0;
    int32_t xToPixel(double x) const { return (int32_t)lround(_scaler * x + _xOffset); }
    int32_t yToPixel(double y) const { return (int32_t)lround(-_scaler * y + _yOffset); }

    // Last real position reported by TabletGui::update_state(), re-shown
    // (re-projected against the current view) after every render() --
    // e.g. after a view-cycle tap, or reloading the same file.
    ToolpathPoint _lastToolPos;
    bool          _haveTool = false;

    // ---- ToolpathCallback (called once per showToolpath(), building _segments) ----
    void addLine(const ToolpathModal& modal, const ToolpathPoint& start, const ToolpathPoint& end) override;
    void addArcCurve(const ToolpathModal& modal, const ToolpathPoint& start, const ToolpathPoint& end,
                      const ToolpathPoint& center, int rotations) override;

    void render();  // compute bbox over _segments (projected), scale, redraw the canvas

    // Small fixed-size orientation indicator, upper-left corner: three
    // short arms from a common point showing which way X/Y/Z point on
    // screen under the *current* view (top or oblique -- see _viewMode),
    // labeled rather than color-coded by axis, since red/green/blue
    // already mean first-move/other-rapid/cut for the path itself in
    // this same canvas (see render()'s segment-drawing loop) -- reusing
    // them per-axis here would clash with that. Drawn fresh by render()
    // on every redraw (view-cycle tap included), using project()
    // directly on unit vectors -- deliberately NOT xToPixel()/yToPixel(),
    // whose _scaler/_offset are fit to the loaded path and would make
    // this indicator grow/shrink/move with it instead of staying a
    // constant size in a constant corner.
    void drawAxisTripod(lv_layer_t& layer);

    // Repositions/clamps/recolors _toolMarker against the current
    // _scaler/_xOffset/_yOffset without recomputing them -- the tail end
    // of what moveTool() used to do inline. Split out so render() can
    // call it after a redraw without moveTool() calling render() calling
    // moveTool() calling render()... -- see moveTool()'s comment.
    void positionToolMarker();

    static void onClick(lv_event_t* e);
};
