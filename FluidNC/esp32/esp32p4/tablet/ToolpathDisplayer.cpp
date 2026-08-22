#include "ToolpathDisplayer.h"

#include <esp_heap_caps.h>

#include <algorithm>
#include <cmath>
#include <limits>

void ToolpathDisplayer::build(lv_obj_t* parent, int x, int y, int w, int h) {
    _canvasW = w;
    _canvasH = h;

    _canvasBuf = (lv_color_t*)heap_caps_malloc((size_t)w * h * sizeof(lv_color_t), MALLOC_CAP_SPIRAM);
    if (!_canvasBuf) {
        return;
    }

    _canvas = lv_canvas_create(parent);
    lv_canvas_set_buffer(_canvas, _canvasBuf, w, h, LV_COLOR_FORMAT_RGB565);
    lv_obj_set_pos(_canvas, x, y);
    lv_obj_add_event_cb(_canvas, &ToolpathDisplayer::onClick, LV_EVENT_CLICKED, this);
    lv_obj_add_flag(_canvas, LV_OBJ_FLAG_CLICKABLE);

    clear();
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
        return { 1.0, 0.0, 0.0, 1.0 };
    }
    // obliqueView()
    return { 0.707, 0.707, -0.707 / 2, 0.707 / 2 };
}

ToolpathPoint ToolpathDisplayer::project(const ToolpathPoint& p) const {
    Projection proj = currentProjection();
    return { p.x * proj.xx + p.y * proj.xy, p.x * proj.yx + p.y * proj.yy, 0 };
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
    if (_segments.empty()) {
        return;
    }

    double minX = std::numeric_limits<double>::infinity();
    double minY = std::numeric_limits<double>::infinity();
    double maxX = -std::numeric_limits<double>::infinity();
    double maxY = -std::numeric_limits<double>::infinity();
    for (auto& seg : _segments) {
        ToolpathPoint pa = project(seg.a);
        ToolpathPoint pb = project(seg.b);
        minX             = std::min({ minX, pa.x, pb.x });
        minY             = std::min({ minY, pa.y, pb.y });
        maxX             = std::max({ maxX, pa.x, pb.x });
        maxY             = std::max({ maxY, pa.y, pb.y });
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
    double       scaler = std::min(scaleX, scaleY) * shrink;
    if (scaler <= 0) {
        scaler = 1;
    }
    double xOffset = inset - minX * scaler;
    double yOffset = (_canvasH - inset) - minY * (-scaler);

    auto xToPixel = [&](double x) { return (int32_t)std::lround(scaler * x + xOffset); };
    auto yToPixel = [&](double y) { return (int32_t)std::lround(-scaler * y + yOffset); };

    lv_layer_t layer;
    lv_canvas_init_layer(_canvas, &layer);

    lv_draw_line_dsc_t dsc;
    lv_draw_line_dsc_init(&dsc);
    dsc.width = 1;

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
    int32_t       r      = (int32_t)std::lround(imageWidth * scaler * 0.04);
    if (r < 3) {
        r = 3;
    }
    dsc.color = lv_palette_main(LV_PALETTE_RED);
    dsc.p1    = { (float)(ox - r), (float)oy };
    dsc.p2    = { (float)(ox + r), (float)oy };
    lv_draw_line(&layer, &dsc);
    dsc.p1 = { (float)ox, (float)(oy - r) };
    dsc.p2 = { (float)ox, (float)(oy + r) };
    lv_draw_line(&layer, &dsc);

    lv_canvas_finish_layer(_canvas, &layer);
}

void ToolpathDisplayer::showToolpath(const std::vector<ToolpathProgramLine>& program) {
    _segments.clear();
    _sawCut = false;

    Toolpath tp(*this);
    tp.loadProgram(program);

    render();
}

void ToolpathDisplayer::showToolpath(const std::vector<std::string>& gcodeLines) {
    _segments.clear();
    _sawCut = false;

    Toolpath tp(*this);
    tp.loadFromLines(gcodeLines);

    render();
}

void ToolpathDisplayer::onClick(lv_event_t* e) {
    auto* self    = static_cast<ToolpathDisplayer*>(lv_event_get_user_data(e));
    self->_viewMode = 1 - self->_viewMode;
    self->render();
}
