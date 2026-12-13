#include "ToolpathDisplayer.h"
#include "Logging.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>

void ToolpathDisplayer::build(lv_obj_t* parent, int x, int y, int w, int h) {
    _canvasW = w;
    _canvasH = h;

    // Plain malloc() rather than heap_caps_malloc(..., MALLOC_CAP_SPIRAM):
    // this file is shared with the wasm/SDL build (no heap_caps_malloc
    // there), and MALLOC_CAP_SPIRAM was only ever a placement preference
    // on ESP32 anyway, not a functional requirement.
    _canvasBuf = (lv_color_t*)malloc((size_t)w * h * sizeof(lv_color_t));
    if (!_canvasBuf) {
        return;
    }

    _canvas = lv_canvas_create(parent);
    lv_canvas_set_buffer(_canvas, _canvasBuf, w, h, LV_COLOR_FORMAT_RGB565);
    lv_obj_set_pos(_canvas, x, y);
    lv_obj_add_event_cb(_canvas, &ToolpathDisplayer::onClick, LV_EVENT_CLICKED, this);
    lv_obj_add_flag(_canvas, LV_OBJ_FLAG_CLICKABLE);
    // _toolMarker (below) is a real child object, and moveTool() can
    // legitimately position it outside the canvas's own bounds (the tool
    // can jog off the visible/auto-fit area). A scrollable object reacts
    // to that by auto-scrolling its whole viewport to keep the child in
    // view -- which for a canvas just shifts what's already-rendered
    // pixel content away from (0,0), revealing whatever is behind it
    // (this area's own parent background) as a stripe at the opposite
    // edge. The canvas is a fixed-size drawing surface, never meant to
    // scroll, so turn that off outright.
    lv_obj_remove_flag(_canvas, LV_OBJ_FLAG_SCROLLABLE);

    // Tool-position marker -- a small circle, child of the canvas so its
    // coordinates are naturally relative to the canvas's own origin (see
    // xToPixel()/yToPixel()) and so it renders on top of the canvas's own
    // raster content automatically (LVGL always draws children after
    // their parent's own content, and lv_canvas_fill_bg()/lv_draw_line()
    // only ever touch the canvas's pixel buffer, never its child objects).
    // Moving it is just lv_obj_set_pos() -- no manual pixel save/restore
    // needed the way displayer.js's getImageData()/putImageData() dance
    // was, since LVGL's own compositor handles erasing the old position.
    static constexpr int32_t kMarkerDiameter = 12;
    _toolMarker                              = lv_obj_create(_canvas);
    lv_obj_remove_style_all(_toolMarker);
    lv_obj_set_size(_toolMarker, kMarkerDiameter, kMarkerDiameter);
    lv_obj_set_style_radius(_toolMarker, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(_toolMarker, lv_color_hex(0xff00ff), 0);  // magenta, matching displayer.js's drawTool()
    lv_obj_set_style_bg_opa(_toolMarker, LV_OPA_COVER, 0);
    lv_obj_add_flag(_toolMarker, LV_OBJ_FLAG_HIDDEN);  // shown once a real position arrives -- see moveTool()

    // ---- Elevator (Z position indicator) -- see the header comment ----
    static constexpr int32_t kElevatorWidth        = 16;
    static constexpr int32_t kElevatorMarginRight  = 4;
    static constexpr int32_t kElevatorMarginBottom = 4;
    static constexpr int32_t kCarHeight            = 16;
    static constexpr int32_t kCarOverhang          = 6;  // wider than the track so it stands out
    static constexpr int32_t kLowMarkerHeight      = 8;
    static constexpr int32_t kLowMarkerOverhang    = 10;  // wider still than the car, for a distinct silhouette

    _elevatorX = _canvasW - kElevatorWidth - kElevatorMarginRight;

    // Loaded path's X/Y/Z extent -- see render()'s bbox-text comment.
    // Right edge anchored just left of the elevator's own column
    // (including the low marker's overhang, its widest point) rather
    // than the canvas's right edge, so the two never share the same
    // horizontal space -- them merely being stacked vertically (label on
    // top, elevator below) still let a wide reading ("X -123.45 .. 678.90")
    // overlap the elevator's top if the label's actual rendered height
    // came out even a little taller than estimated below.
    _bboxLabel = lv_label_create(_canvas);
    lv_obj_set_style_text_font(_bboxLabel, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(_bboxLabel, lv_color_black(), 0);
    lv_obj_set_style_text_align(_bboxLabel, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_align(_bboxLabel, LV_ALIGN_TOP_RIGHT, -(_canvasW - _elevatorX + kLowMarkerOverhang + 6), 2);
    lv_obj_add_flag(_bboxLabel, LV_OBJ_FLAG_HIDDEN);  // shown once a path is loaded -- see render()
    // The bbox label is its own column now (see above), not stacked above
    // this one, so the shaft can use the canvas's near-full height.
    static constexpr int32_t kElevatorMarginTop = 4;
    _elevatorAvailTop                           = kElevatorMarginTop;
    _elevatorAvailHeight                        = _canvasH - kElevatorMarginBottom - _elevatorAvailTop;

    _elevatorTrack = lv_obj_create(_canvas);
    lv_obj_remove_style_all(_elevatorTrack);
    lv_obj_set_width(_elevatorTrack, kElevatorWidth);  // height/pos set per-load -- see positionElevator()
    lv_obj_set_style_bg_color(_elevatorTrack, lv_palette_lighten(LV_PALETTE_GREY, 3), 0);
    lv_obj_set_style_bg_opa(_elevatorTrack, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(_elevatorTrack, 1, 0);
    lv_obj_set_style_border_color(_elevatorTrack, lv_palette_main(LV_PALETTE_GREY), 0);
    lv_obj_set_style_radius(_elevatorTrack, 3, 0);
    lv_obj_add_flag(_elevatorTrack, LV_OBJ_FLAG_HIDDEN);  // shown once a path is loaded -- see positionElevator()

    // The car (current Z) and low-water marker are both wider than the
    // track and outlined in black so they read clearly against it (and
    // against each other, since they can land on/near the same spot) --
    // just a filled bar the same width as a light gray track tends to
    // disappear into it.
    _elevatorCar = lv_obj_create(_canvas);
    lv_obj_remove_style_all(_elevatorCar);
    lv_obj_set_size(_elevatorCar, kElevatorWidth + kCarOverhang * 2, kCarHeight);
    lv_obj_set_style_bg_color(_elevatorCar, lv_palette_main(LV_PALETTE_BLUE), 0);
    lv_obj_set_style_bg_opa(_elevatorCar, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(_elevatorCar, 2, 0);
    lv_obj_set_style_border_color(_elevatorCar, lv_color_black(), 0);
    lv_obj_set_style_radius(_elevatorCar, 3, 0);
    lv_obj_add_flag(_elevatorCar, LV_OBJ_FLAG_HIDDEN);

    _elevatorLow = lv_obj_create(_canvas);
    lv_obj_remove_style_all(_elevatorLow);
    lv_obj_set_size(_elevatorLow, kElevatorWidth + kLowMarkerOverhang * 2, kLowMarkerHeight);
    lv_obj_set_style_bg_color(_elevatorLow, lv_palette_main(LV_PALETTE_ORANGE), 0);
    lv_obj_set_style_bg_opa(_elevatorLow, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(_elevatorLow, 2, 0);
    lv_obj_set_style_border_color(_elevatorLow, lv_color_black(), 0);
    lv_obj_add_flag(_elevatorLow, LV_OBJ_FLAG_HIDDEN);

    // The lowest-reached Z value itself, kept next to _elevatorLow --
    // positioned relative to it (lv_obj_align_to()) in positionElevator()
    // rather than by hand, since its width changes with the text.
    _lowestZLabel = lv_label_create(_canvas);
    lv_obj_set_style_text_font(_lowestZLabel, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(_lowestZLabel, lv_palette_darken(LV_PALETTE_ORANGE, 2), 0);
    lv_obj_add_flag(_lowestZLabel, LV_OBJ_FLAG_HIDDEN);

    // Draws the default, no-file-loaded view (origin-centered box -- see
    // render()'s comment) immediately, rather than leaving a blank canvas
    // until the first status report or file load.
    render();
}

void ToolpathDisplayer::clear() {
    if (!_canvas) {
        return;
    }
    lv_canvas_fill_bg(_canvas, lv_color_white(), LV_OPA_COVER);
}

ToolpathDisplayer::Projection ToolpathDisplayer::currentProjection() const {
    if (_viewMode == 1) {
        // topView()
        return { 1.0, 0.0, 0.0, 0.0, 1.0, 0.0 };
    }
    // obliqueView() -- yz=1.0 is what gives the isometric-like "height"
    // tilt for Z; dropping it (as an earlier version of this file did)
    // makes Z silently vanish from the oblique projection entirely.
    return { 0.707, 0.707, 0.0, -0.707 / 2, 0.707 / 2, 1.0 };
}

ToolpathPoint ToolpathDisplayer::project(const ToolpathPoint& p) const {
    Projection proj = currentProjection();
    return { p.x * proj.xx + p.y * proj.xy + p.z * proj.xz, p.x * proj.yx + p.y * proj.yy + p.z * proj.yz, 0 };
}

void ToolpathDisplayer::addLine(const ToolpathModal& modal, const ToolpathPoint& start, const ToolpathPoint& end) {
    bool rapid = modal.motion == "G0";
    if (!rapid && (start.x != end.x || start.y != end.y)) {
        // Don't cancel "still positioning" on a no-motion G1 (e.g. a bare
        // "G1 F30") or a Z-only move -- matches displayer.js's comment.
        _sawCut = true;
    }
    _segments.push_back({ start, end, rapid, !_sawCut });
}

void ToolpathDisplayer::addArcCurve(const ToolpathModal& modal, const ToolpathPoint& start, const ToolpathPoint& end,
                                    const ToolpathPoint& center, int rotations) {
    _sawCut = true;  // an arc always counts as a real cut, matching displayer.js

    double deltaX1 = start.x - center.x;
    double deltaY1 = start.y - center.y;
    double radius  = std::hypot(deltaX1, deltaY1);
    double deltaX2 = end.x - center.x;
    double deltaY2 = end.y - center.y;
    double theta1  = std::atan2(deltaY1, deltaX1);
    double theta2  = std::atan2(deltaY2, deltaX2);
    bool   cw      = modal.motion == "G2";
    if (!cw && theta2 < theta1) {
        theta2 += M_PI * 2;
    } else if (cw && theta2 > theta1) {
        theta2 -= M_PI * 2;
    }
    if (theta1 == theta2) {
        theta2 += M_PI * (cw ? -2 : 2);
    }
    if (rotations > 1) {
        theta2 += (rotations - 1) * M_PI * (cw ? -2 : 2);
    }

    double deltaTheta = theta2 - theta1;
    int    n          = (int)(10 * std::ceil(std::fabs(deltaTheta) / M_PI));
    if (n < 1) {
        n = 1;
    }
    double dt = deltaTheta / n;
    double dz = (end.z - start.z) / n;

    ToolpathPoint prev = start;
    double        theta = theta1;
    double        z     = start.z;
    for (int i = 0; i < n; i++) {
        theta += dt;
        z += dz;
        ToolpathPoint next { center.x + radius * std::cos(theta), center.y + radius * std::sin(theta), z };
        _segments.push_back({ prev, next, false, false });
        prev = next;
    }
}

void ToolpathDisplayer::render() {
    if (!_canvas) {
        return;
    }
    clear();

    double minX = std::numeric_limits<double>::infinity();
    double minY = std::numeric_limits<double>::infinity();
    double maxX = -std::numeric_limits<double>::infinity();
    double maxY = -std::numeric_limits<double>::infinity();
    if (_segments.empty()) {
        // No file loaded yet -- fit to a box centered on the origin
        // (roughly 200 x 100 machine units), growing symmetrically about
        // the origin on whichever axis the tool's current position
        // exceeds. Growing it asymmetrically instead -- as if the tool
        // point were just folded into a fixed default box the way it's
        // folded into a loaded path's own bbox below -- would shift the
        // fitted rectangle, and hence the whole view (including the
        // origin marker), toward whichever direction the tool moved,
        // rather than keeping the origin fixed at the center and simply
        // zooming out.
        constexpr double kDefaultHalfWidth  = 100.0;
        constexpr double kDefaultHalfHeight = 50.0;
        double            halfWidth          = kDefaultHalfWidth;
        double            halfHeight         = kDefaultHalfHeight;
        if (_haveTool) {
            halfWidth  = std::max(halfWidth, std::fabs(_lastToolPos.x));
            halfHeight = std::max(halfHeight, std::fabs(_lastToolPos.y));
        }
        ToolpathPoint corners[4] = {
            project({ -halfWidth, -halfHeight, 0 }),
            project({ halfWidth, -halfHeight, 0 }),
            project({ halfWidth, halfHeight, 0 }),
            project({ -halfWidth, halfHeight, 0 }),
        };
        for (auto& c : corners) {
            minX = std::min(minX, c.x);
            minY = std::min(minY, c.y);
            maxX = std::max(maxX, c.x);
            maxY = std::max(maxY, c.y);
        }
    } else {
        for (auto& seg : _segments) {
            ToolpathPoint pa = project(seg.a);
            ToolpathPoint pb = project(seg.b);
            minX             = std::min({ minX, pa.x, pb.x });
            minY             = std::min({ minY, pa.y, pb.y });
            maxX             = std::max({ maxX, pa.x, pb.x });
            maxY             = std::max({ maxY, pa.y, pb.y });
        }

        // Loaded path's own X/Y/Z extent, in machine coordinates -- NOT
        // the projected/view-fit bbox above (which folds in the tool
        // marker's position too, to keep it on screen -- see below).
        // Shown top-right so the numbers reflect the file itself,
        // regardless of where the tool currently happens to be.
        double wMinX = std::numeric_limits<double>::infinity(), wMinY = wMinX, wMinZ = wMinX;
        double wMaxX = -wMinX, wMaxY = -wMinX, wMaxZ = -wMinX;
        for (auto& seg : _segments) {
            for (const ToolpathPoint& p : { seg.a, seg.b }) {
                wMinX = std::min(wMinX, p.x);
                wMinY = std::min(wMinY, p.y);
                wMinZ = std::min(wMinZ, p.z);
                wMaxX = std::max(wMaxX, p.x);
                wMaxY = std::max(wMaxY, p.y);
                wMaxZ = std::max(wMaxZ, p.z);
            }
        }
        // Not lv_label_set_text_fmt(): LVGL's own lightweight snprintf
        // doesn't support %f (it silently drops the conversion and
        // prints a bare "f"), so format with the real libc snprintf and
        // hand the finished string to lv_label_set_text() instead.
        char bboxText[96];
        snprintf(bboxText, sizeof(bboxText),
                 "X %.2f .. %.2f\n"
                 "Y %.2f .. %.2f\n"
                 "Z %.2f .. %.2f",
                 wMinX, wMaxX, wMinY, wMaxY, wMinZ, wMaxZ);
        lv_label_set_text(_bboxLabel, bboxText);
        lv_obj_remove_flag(_bboxLabel, LV_OBJ_FLAG_HIDDEN);

        // Z range the elevator display normalizes against -- see
        // positionElevator().
        _zMin = wMinZ;
        _zMax = wMaxZ;
    }
    if (_segments.empty()) {
        lv_obj_add_flag(_bboxLabel, LV_OBJ_FLAG_HIDDEN);
    }
    // The tool marker's own position has to be included in the fit too --
    // otherwise, if the machine's real position happens to be outside the
    // loaded path's own extent (parked away from the job, or simply
    // because Z now genuinely shifts the oblique projection -- see
    // currentProjection()'s yz coefficient), it lands outside whatever
    // rectangle got fitted to the path alone and is silently clipped by
    // the canvas's bounds, in one view but maybe not another (each
    // projection reshapes the point cloud differently).
    if (_haveTool) {
        ToolpathPoint pt = project(_lastToolPos);
        minX              = std::min(minX, pt.x);
        minY              = std::min(minY, pt.y);
        maxX              = std::max(maxX, pt.x);
        maxY              = std::max(maxY, pt.y);
    }

    double imageWidth  = maxX - minX;
    double imageHeight = maxY - minY;
    if (imageWidth <= 0) {
        imageWidth = 1;
    }
    if (imageHeight <= 0) {
        imageHeight = 1;
    }

    const double inset  = 10;
    const double shrink = 0.90;
    double       scaleX = (_canvasW - inset * 2) / imageWidth;
    double       scaleY = (_canvasH - inset * 2) / imageHeight;
    _scaler              = std::min(scaleX, scaleY) * shrink;
    if (_scaler <= 0) {
        _scaler = 1;
    }
    if (_segments.empty()) {
        // Anchor on the canvas's own center rather than the fitted box's
        // min corner (see below) -- the box is symmetric about the
        // origin by construction, so this keeps the origin exactly at
        // the canvas center regardless of the canvas's aspect ratio (an
        // inset-anchored fit only centers when the box and canvas happen
        // to share an aspect ratio) and, critically, keeps it there as
        // the tool moves and the box grows: an inset-anchored fit only
        // moves the min edge of whichever axis is growing, which shifts
        // that axis's *offset* even though its own on-screen position
        // stays pinned to the fixed inset -- so the *other*, non-growing
        // axis's offset (computed from the same shared _scaler) drifts
        // instead, since its half-extent no longer maps to the same
        // pixel span it used to. Centering sidesteps that: the origin's
        // pixel position never depends on _scaler at all.
        ToolpathPoint origin = project({ 0, 0, 0 });
        _xOffset              = _canvasW / 2.0 - origin.x * _scaler;
        _yOffset              = _canvasH / 2.0 + origin.y * _scaler;
    } else {
        _xOffset = inset - minX * _scaler;
        _yOffset = (_canvasH - inset) - minY * (-_scaler);
    }

    lv_layer_t layer;
    lv_canvas_init_layer(_canvas, &layer);

    lv_draw_line_dsc_t dsc;
    lv_draw_line_dsc_init(&dsc);
    dsc.width = 1;

    // (No X/Y/Z reference lines through the origin here anymore -- they
    // never proved visually useful, and the version that drew them had a
    // real bug anyway: extending a huge *world*-space coordinate through
    // xToPixel()/yToPixel() and relying on the canvas layer's clip area
    // to cut it off multiplies by _scaler, and for a small path -- e.g. a
    // 10-unit test square -- _scaler is correspondingly large, so the
    // pre-clip pixel coordinate landed in the millions, overflowing
    // whatever fixed-point math LVGL's line rasterizer uses internally
    // and corrupting the canvas with a stray gray wash instead of a thin
    // line. The axis tripod (drawAxisTripod(), below) already covers
    // orientation.)

    for (auto& seg : _segments) {
        ToolpathPoint pa = project(seg.a);
        ToolpathPoint pb = project(seg.b);

        if (seg.rapid) {
            dsc.color = seg.firstMove ? lv_palette_main(LV_PALETTE_RED) : lv_palette_main(LV_PALETTE_GREEN);
        } else {
            dsc.color = lv_palette_main(LV_PALETTE_BLUE);
        }
        dsc.p1.x = xToPixel(pa.x);
        dsc.p1.y = yToPixel(pa.y);
        dsc.p2.x = xToPixel(pb.x);
        dsc.p2.y = yToPixel(pb.y);
        lv_draw_line(&layer, &dsc);
    }

    // Origin marker, matching displayer.js's drawOrigin().
    ToolpathPoint origin = project({ 0, 0, 0 });
    int32_t       ox     = xToPixel(origin.x);
    int32_t       oy     = yToPixel(origin.y);
    int32_t       r      = (int32_t)std::lround(imageWidth * _scaler * 0.02);
    if (r < 2) {
        r = 2;
    }
    dsc.color = lv_palette_main(LV_PALETTE_RED);
    // Plain ints, not (float): lv_value_precise_t is int32_t here
    // (LV_USE_FLOAT is 0 -- see lv_conf.h), and a braced-init narrowing
    // float->int is a hard error under Clang/Emscripten, though GCC (the
    // P4 envs' toolchain) only warned about it.
    dsc.p1 = { lv_value_precise_t(ox - r), lv_value_precise_t(oy) };
    dsc.p2 = { lv_value_precise_t(ox + r), lv_value_precise_t(oy) };
    lv_draw_line(&layer, &dsc);
    dsc.p1 = { lv_value_precise_t(ox), lv_value_precise_t(oy - r) };
    dsc.p2 = { lv_value_precise_t(ox), lv_value_precise_t(oy + r) };
    lv_draw_line(&layer, &dsc);

    // Circle around the cross -- a classic surveyor's-benchmark fiducial
    // shape, not just a bare cross.
    lv_draw_arc_dsc_t arcDsc;
    lv_draw_arc_dsc_init(&arcDsc);
    arcDsc.color       = dsc.color;
    arcDsc.width       = 1;
    arcDsc.center      = { ox, oy };
    arcDsc.radius      = (uint16_t)r;
    arcDsc.start_angle = 0;
    arcDsc.end_angle   = 360;
    lv_draw_arc(&layer, &arcDsc);

    drawAxisTripod(layer);

    lv_canvas_finish_layer(_canvas, &layer);

    // Re-show the tool marker at its last known position, reprojected
    // against this (possibly just-changed, e.g. via a view-cycle tap)
    // scale/view.
    if (_haveTool) {
        positionToolMarker();
    } else {
        lv_obj_add_flag(_toolMarker, LV_OBJ_FLAG_HIDDEN);
    }
    positionElevator();
}

void ToolpathDisplayer::drawAxisTripod(lv_layer_t& layer) {
    constexpr int32_t kArmLen = 20;
    // Upper-left corner; inset by kArmLen plus label clearance (not just
    // the line length) on both edges so an arm/label pointing toward
    // that corner -- e.g. oblique's Z, which points straight up -- still
    // lands fully inside the canvas rather than clipping at the edge.
    constexpr int32_t kMargin = kArmLen + 24;
    int32_t            ox      = kMargin;
    int32_t            oy      = kMargin;

    lv_draw_line_dsc_t lineDsc;
    lv_draw_line_dsc_init(&lineDsc);
    lineDsc.width = 2;
    lineDsc.color = lv_color_black();

    lv_draw_label_dsc_t labelDsc;
    lv_draw_label_dsc_init(&labelDsc);
    labelDsc.font  = &lv_font_montserrat_14;
    labelDsc.color = lv_color_black();

    struct Axis {
        ToolpathPoint dir;
        const char*   label;
    };
    static constexpr Axis kAxes[] = {
        { { 1, 0, 0 }, "X" },
        { { 0, 1, 0 }, "Y" },
        { { 0, 0, 1 }, "Z" },
    };
    for (const auto& axis : kAxes) {
        // project() alone (not xToPixel()/yToPixel()) -- see this
        // function's header comment for why the path's own _scaler must
        // NOT apply here. The y-negation matches yToPixel()'s own
        // (screen Y grows downward, world Y grows "up" on screen).
        ToolpathPoint p   = project(axis.dir);
        double         dx  = p.x;
        double         dy  = -p.y;
        double         len = std::hypot(dx, dy);

        if (len < 1e-6) {
            // Top view collapses Z to a point (currentProjection()'s zero
            // z-coefficients) -- nothing to draw a line for, and no
            // meaningful spot to label either (there's no direction to
            // point the label away from), so skip this axis entirely.
            continue;
        }
        int32_t ex = ox + (int32_t)std::lround(dx / len * kArmLen);
        int32_t ey = oy + (int32_t)std::lround(dy / len * kArmLen);
        lineDsc.p1 = { lv_value_precise_t(ox), lv_value_precise_t(oy) };
        lineDsc.p2 = { lv_value_precise_t(ex), lv_value_precise_t(ey) };
        lv_draw_line(&layer, &lineDsc);
        // A few pixels further out than the arm's own tip, so the label
        // doesn't sit right on top of the line's end.
        int32_t labelX = ex + (int32_t)std::lround(dx / len * 8) - 4;
        int32_t labelY = ey + (int32_t)std::lround(dy / len * 8) - 8;
        labelDsc.text  = axis.label;
        lv_area_t labelArea { labelX, labelY, labelX + 12, labelY + 16 };
        lv_draw_label(&layer, &labelDsc, &labelArea);
    }
}

void ToolpathDisplayer::moveTool(const ToolpathPoint& pos) {
    _lastToolPos = pos;
    _haveTool    = true;
    if (_segments.empty()) {
        // No file loaded -- the view itself (the default box, folded
        // with the tool's own position -- see render()) depends on where
        // the tool is, so it needs a full recompute on every update, not
        // just a reposition within a view that was fit for something
        // else. render() calls positionToolMarker()/positionElevator()
        // itself once it's done, so this doesn't fall through to those
        // calls below.
        render();
        return;
    }
    if (!_haveLowestZ || pos.z < _lowestZReached) {
        _lowestZReached = pos.z;
        _haveLowestZ    = true;
    }
    positionToolMarker();
    positionElevator();
}

void ToolpathDisplayer::positionToolMarker() {
    if (!_toolMarker) {
        return;
    }
    ToolpathPoint pp = project(_lastToolPos);
    int32_t       d  = lv_obj_get_width(_toolMarker);
    int32_t       r  = d / 2;
    int32_t       px = xToPixel(pp.x) - r;
    int32_t       py = yToPixel(pp.y) - r;

    // Clamp the marker to stay inside the canvas rather than letting it
    // move to a real off-canvas position -- turning off LV_OBJ_FLAG_
    // SCROLLABLE on the canvas (see build()) stopped it from horizontally
    // auto-scrolling the whole (already-rendered) canvas to keep an
    // out-of-bounds child in view, but not vertically; pinning the
    // marker itself sidesteps that regardless of axis. Recolor it so
    // "pinned at the edge" doesn't read as "the tool is actually there".
    bool pinned = false;
    if (px < 0) {
        px     = 0;
        pinned = true;
    } else if (px > _canvasW - d) {
        px     = _canvasW - d;
        pinned = true;
    }
    if (py < 0) {
        py     = 0;
        pinned = true;
    } else if (py > _canvasH - d) {
        py     = _canvasH - d;
        pinned = true;
    }

    lv_obj_set_pos(_toolMarker, px, py);
    lv_obj_set_style_bg_color(_toolMarker, pinned ? lv_color_hex(0xff8800) : lv_color_hex(0xff00ff), 0);
    lv_obj_remove_flag(_toolMarker, LV_OBJ_FLAG_HIDDEN);
}

void ToolpathDisplayer::resetLowestZ() {
    _haveLowestZ = false;
    positionElevator();
}

void ToolpathDisplayer::positionElevator() {
    if (!_elevatorTrack) {
        return;
    }
    if (_segments.empty()) {
        lv_obj_add_flag(_elevatorTrack, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(_elevatorCar, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(_elevatorLow, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(_lowestZLabel, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    lv_obj_remove_flag(_elevatorTrack, LV_OBJ_FLAG_HIDDEN);

    // A path with no Z variation at all (_zMax == _zMin) has nothing
    // meaningful to show a range of -- shrink the shaft down to a small
    // fixed size (centered in the available space) instead of stretching
    // a degenerate range across the whole thing, which would otherwise
    // look like a real range with both markers just coincidentally
    // landing on top of each other.
    static constexpr int32_t kFlatShaftHeight = 28;
    double                   range            = _zMax - _zMin;
    bool                     flat             = range <= 1e-6;
    int32_t                  trackHeight      = flat ? kFlatShaftHeight : _elevatorAvailHeight;
    int32_t                  trackTop         = flat ? _elevatorAvailTop + (_elevatorAvailHeight - trackHeight) / 2 : _elevatorAvailTop;
    lv_obj_set_pos(_elevatorTrack, _elevatorX, trackTop);
    lv_obj_set_height(_elevatorTrack, trackHeight);

    // Maps a Z value to a Y pixel along the (possibly just-shrunk) track:
    // _zMax at the top (like a real elevator, higher Z is higher up),
    // _zMin at the bottom; the middle, for a flat range.
    auto zToY = [&](double z) -> int32_t {
        double frac = flat ? 0.5 : std::clamp((z - _zMin) / range, 0.0, 1.0);
        return trackTop + (int32_t)std::lround((1.0 - frac) * trackHeight);
    };

    int32_t trackWidth = lv_obj_get_width(_elevatorTrack);
    if (_haveTool) {
        int32_t carX = _elevatorX + (trackWidth - lv_obj_get_width(_elevatorCar)) / 2;
        int32_t carY = zToY(_lastToolPos.z) - lv_obj_get_height(_elevatorCar) / 2;
        lv_obj_set_pos(_elevatorCar, carX, carY);
        lv_obj_remove_flag(_elevatorCar, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(_elevatorCar, LV_OBJ_FLAG_HIDDEN);
    }

    if (_haveLowestZ) {
        int32_t lowX = _elevatorX + (trackWidth - lv_obj_get_width(_elevatorLow)) / 2;
        int32_t lowY = zToY(_lowestZReached) - lv_obj_get_height(_elevatorLow) / 2;
        lv_obj_set_pos(_elevatorLow, lowX, lowY);
        lv_obj_remove_flag(_elevatorLow, LV_OBJ_FLAG_HIDDEN);

        char lowText[16];
        snprintf(lowText, sizeof(lowText), "%.2f", _lowestZReached);
        lv_label_set_text(_lowestZLabel, lowText);
        // Relative to _elevatorLow (not a fixed offset) since its own
        // width changes with the text.
        lv_obj_align_to(_lowestZLabel, _elevatorLow, LV_ALIGN_OUT_LEFT_MID, -4, 0);
        lv_obj_remove_flag(_lowestZLabel, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(_elevatorLow, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(_lowestZLabel, LV_OBJ_FLAG_HIDDEN);
    }
}

void ToolpathDisplayer::showToolpath(const std::vector<ToolpathProgramLine>& program) {
    _segments.clear();
    _sawCut      = false;
    _haveLowestZ = false;  // a (possibly different) file makes any previous low stale

    Toolpath tp(*this);
    if (!tp.loadProgram(program)) {
        log_info("Toolpath preview truncated");
    }

    render();
}

void ToolpathDisplayer::showToolpath(const std::vector<std::string>& gcodeLines) {
    _segments.clear();
    _sawCut      = false;
    _haveLowestZ = false;

    Toolpath tp(*this);
    if (!tp.loadFromLines(gcodeLines)) {
        log_info("Toolpath preview truncated");
    }

    render();
}

void ToolpathDisplayer::onClick(lv_event_t* e) {
    auto* self    = static_cast<ToolpathDisplayer*>(lv_event_get_user_data(e));
    self->_viewMode = 1 - self->_viewMode;
    self->render();
}
