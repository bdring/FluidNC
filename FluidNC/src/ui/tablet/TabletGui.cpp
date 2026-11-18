#include "TabletGui.h"
#include "../LCDChannel.h"

#include "Machine/MachineConfig.h"  // config
#include "FileStream.h"              // Probe Save/Load
#include "FluidPath.h"
#include "HashFS.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <Arduino.h>  // millis()

// ============================================================================
// Theme (dark_theme.py)
// ============================================================================

TabletGui::Theme TabletGui::makeDarkTheme() {
    Theme t;
    t.red             = lv_color_hex(0xff0000);
    t.green           = lv_color_hex(0x00ff00);
    t.yellow          = lv_color_hex(0xffff00);
    t.gray            = lv_palette_main(LV_PALETTE_GREY);
    lv_color_t darkgray = lv_palette_darken(LV_PALETTE_GREY, 1);

    t.bg              = lv_color_black();
    t.fg               = lv_color_white();
    t.border_color     = darkgray;
    t.stripe_color     = lv_palette_darken(LV_PALETTE_GREY, 3);
    t.messages_bg       = lv_color_hex(0x2195f6);
    t.zeroing_bg        = lv_color_hex(0xc0ffc0);
    t.files_bg          = lv_color_hex(0xffa0a0);
    t.jog_bg            = lv_color_hex(0x7f4040);  // last assignment wins, matching source
    t.dro_bg            = lv_color_hex(0x407f40);
    t.scrollbar_bg       = lv_color_hex(0xc0ffc0);
    t.checked_bg         = lv_color_hex(0x00a1b5);
    t.run_bg             = lv_color_hex(0x40407f);
    t.disabled_bg        = darkgray;
    t.run_disabled_bg    = darkgray;
    t.numpad_bg          = lv_color_hex(0x7f4040);
    t.highlight_bg       = lv_color_hex(0x40407f);
    t.placeholder_fg     = t.gray;
    return t;
}

// ============================================================================
// Widget-building helpers
// ============================================================================

lv_obj_t* TabletGui::make_area(lv_obj_t* parent, int x, int y, int w, int h, lv_color_t color) {
    lv_obj_t* area = lv_obj_create(parent);
    lv_obj_set_pos(area, x, y);
    lv_obj_set_size(area, w, h);
    lv_obj_set_style_radius(area, 0, 0);
    lv_obj_set_style_bg_color(area, color, 0);
    lv_obj_set_style_pad_all(area, 0, 0);
    lv_obj_set_style_border_width(area, 0, 0);
    return area;
}

void TabletGui::style_widget(lv_obj_t* obj, const lv_font_t* font) {
    lv_obj_set_style_border_width(obj, _theme.border_width, 0);
    lv_obj_set_style_radius(obj, _theme.radius, 0);
    lv_obj_set_style_pad_all(obj, 0, 0);
    lv_obj_set_style_bg_color(obj, _theme.bg, 0);
    lv_obj_set_style_text_font(obj, font, 0);
    lv_obj_set_style_text_color(obj, _theme.fg, 0);
    lv_obj_set_style_text_align(obj, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_border_color(obj, _theme.border_color, 0);
}

void TabletGui::basic_style(lv_obj_t* obj, int x, int y, int w, int h, const lv_font_t* font) {
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, w, h);
    style_widget(obj, font);
}

lv_obj_t* TabletGui::basic_button(lv_obj_t* parent, int x, int y, int w, int h, const lv_font_t* font) {
    lv_obj_t* btn = lv_button_create(parent);
    basic_style(btn, x, y, w, h, font);
    return btn;
}

lv_obj_t* TabletGui::interior_text(lv_obj_t* parent, const std::string& text) {
    lv_obj_t* label = lv_label_create(parent);
    lv_label_set_text(label, text.c_str());
    lv_label_set_long_mode(label, LV_LABEL_LONG_CLIP);
    lv_obj_align(label, LV_ALIGN_CENTER, 0, 0);
    return label;
}

lv_obj_t* TabletGui::make_button(const std::string& text, lv_obj_t* parent, int x, int y, int w, int h, const lv_font_t* font,
                                  lv_event_cb_t cb) {
    lv_obj_t* btn   = basic_button(parent, x, y, w, h, font);
    lv_obj_t* label = interior_text(btn, text);
    lv_obj_set_width(label, lv_pct(100));
    if (cb) {
        lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, this);
    }
    return label;
}

lv_obj_t* TabletGui::make_label(lv_obj_t* parent, int x, int y, int w, int h, const std::string& text, const lv_font_t* font) {
    lv_obj_t* field = basic_button(parent, x, y, w, h, font);
    lv_obj_set_style_border_width(field, 0, 0);
    lv_obj_set_style_bg_opa(field, 0, 0);
    lv_obj_set_style_shadow_width(field, 0, 0);
    return interior_text(field, text);
}

lv_obj_t* TabletGui::make_dropdown(lv_obj_t* parent, int x, int y, int w, int h, const char* items, const lv_font_t* font, bool arrow) {
    lv_obj_t* obj = lv_dropdown_create(parent);
    lv_dropdown_set_options(obj, items);
    if (!arrow) {
        lv_dropdown_set_symbol(obj, nullptr);
    }
    basic_style(obj, x, y, w, h, font);
    lv_obj_set_style_pad_all(obj, 8, 0);

    lv_obj_t* list = lv_dropdown_get_list(obj);

    static lv_style_t checked;
    lv_style_init(&checked);
    lv_style_set_border_width(&checked, 1);
    lv_style_set_border_color(&checked, _theme.border_color);
    lv_style_set_border_side(&checked, LV_BORDER_SIDE_FULL);
    lv_style_set_radius(&checked, 5);
    lv_style_set_bg_color(&checked, _theme.checked_bg);
    lv_obj_add_style(list, &checked, LV_PART_SELECTED | LV_STATE_CHECKED);

    static lv_style_t def;
    lv_style_init(&def);
    // Caps the dropdown's expanded option list so it can't grow past the
    // actual screen (dropdowns here have few enough options that this
    // rarely bites -- it's just a backstop against overflowing the
    // display, not a deliberate scroll-list size).
    lv_style_set_max_height(&def, lv_obj_get_height(lv_screen_active()));
    lv_style_set_text_color(&def, _theme.fg);
    lv_style_set_text_font(&def, _f24);
    lv_style_set_border_width(&def, 1);
    lv_style_set_border_color(&def, _theme.border_color);
    lv_style_set_border_side(&def, LV_BORDER_SIDE_FULL);
    lv_style_set_radius(&def, 5);
    lv_style_set_bg_color(&def, _theme.bg);
    lv_obj_add_style(list, &def, 0);

    static lv_style_t scrollbar;
    lv_style_init(&scrollbar);
    lv_style_set_radius(&scrollbar, 5);
    lv_style_set_width(&scrollbar, 10);
    lv_style_set_bg_color(&scrollbar, _theme.scrollbar_bg);
    lv_obj_add_style(list, &scrollbar, LV_PART_SCROLLBAR | LV_STATE_DEFAULT);

    return obj;
}

lv_obj_t* TabletGui::make_grid_button(const char* text, lv_obj_t* container, int col, int row, lv_event_cb_t cb) {
    lv_obj_t* obj = lv_obj_create(container);
    lv_obj_set_grid_cell(obj, LV_GRID_ALIGN_STRETCH, col, 1, LV_GRID_ALIGN_STRETCH, row, 1);
    lv_obj_set_scrollbar_mode(obj, LV_SCROLLBAR_MODE_OFF);
    style_widget(obj, _f28);

    lv_obj_t* label = interior_text(obj, text);
    lv_obj_set_width(label, lv_pct(100));

    if (cb) {
        lv_obj_add_event_cb(obj, cb, LV_EVENT_CLICKED, this);
    } else {
        // A plain grid-position marker (no click action) -- invisible
        // except for its label, unlike a real button.
        lv_obj_set_style_bg_opa(obj, 0, 0);
        lv_obj_set_style_border_width(obj, 0, 0);
    }
    return obj;
}

lv_obj_t* TabletGui::make_message_box(lv_obj_t* parent, const std::string& placeholder, int x, int y, int w, int h,
                                       const lv_font_t* font) {
    lv_obj_t* ta = lv_textarea_create(parent);
    lv_textarea_set_text(ta, "");
    lv_textarea_set_placeholder_text(ta, placeholder.c_str());
    lv_obj_set_pos(ta, x, y);
    lv_obj_set_size(ta, w, h);
    lv_textarea_set_password_bullet(ta, "*");
    lv_textarea_set_password_mode(ta, false);
    lv_textarea_set_one_line(ta, false);
    // Deliberately NOT calling lv_textarea_set_accepted_chars()/
    // set_max_length(): lv_textarea_set_text() only takes its fast
    // single-copy path (a plain lv_label_set_text()) when accepted_chars
    // is NULL and max_length is 0 -- if EITHER is set (accepted_chars(""),
    // a non-null pointer, counts even though it accepts everything), it
    // falls back to inserting the whole string one character at a time,
    // each with its own cursor-pos update and full relayout. That's what
    // was actually stalling the polling task long enough to trip the task
    // watchdog on real hardware -- not memory corruption as first
    // suspected. add_message()'s bounded deque already caps how much text
    // this box ever holds, so the built-in max_length enforcement this
    // used to provide is redundant now anyway.
    lv_obj_set_style_text_color(ta, _theme.fg, 0);
    lv_obj_set_style_text_color(ta, _theme.placeholder_fg, LV_PART_TEXTAREA_PLACEHOLDER);
    lv_obj_set_style_text_font(ta, font, 0);
    lv_obj_set_style_text_letter_space(ta, 2, 0);
    lv_obj_set_style_text_align(ta, LV_TEXT_ALIGN_LEFT, 0);
    lv_obj_set_style_bg_color(ta, _theme.bg, 0);
    lv_obj_set_style_border_width(ta, 1, 0);
    lv_obj_set_style_border_color(ta, _theme.border_color, 0);
    lv_obj_set_style_border_side(ta, LV_BORDER_SIDE_FULL, 0);
    lv_obj_set_style_pad_top(ta, 4, 0);
    lv_obj_set_style_pad_right(ta, 4, 0);
    lv_obj_set_style_pad_left(ta, 4, 0);
    lv_obj_set_style_radius(ta, _theme.radius, 0);
    lv_obj_set_style_bg_color(ta, _theme.messages_bg, LV_PART_SCROLLBAR | LV_STATE_DEFAULT);
    lv_obj_set_style_radius(ta, 0, LV_PART_SCROLLBAR | LV_STATE_DEFAULT);
    lv_obj_set_scrollbar_mode(ta, LV_SCROLLBAR_MODE_ON);
    return ta;
}

void TabletGui::set_flag(lv_obj_t* obj, lv_obj_flag_t flag, bool on) {
    if (on) {
        lv_obj_add_flag(obj, flag);
    } else {
        lv_obj_remove_flag(obj, flag);
    }
}

std::string TabletGui::get_selected_str(lv_obj_t* dropdown) {
    char buf[32];
    lv_dropdown_get_selected_str(dropdown, buf, sizeof(buf));
    return std::string(buf);
}

void TabletGui::select_menu_option(lv_obj_t* dropdown, const std::string& text) {
    const char* options = lv_dropdown_get_options(dropdown);
    std::string opts(options);
    size_t      pos   = 0;
    uint32_t    index = 0;
    while (pos <= opts.size()) {
        size_t nl  = opts.find('\n', pos);
        auto   tok = opts.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
        if (tok == text) {
            lv_dropdown_set_selected(dropdown, index);
            return;
        }
        if (nl == std::string::npos) {
            break;
        }
        pos = nl + 1;
        index++;
    }
}

void TabletGui::add_message(const std::string& line) {
    if (!_messages) {
        return;
    }
    _messageLines.push_back(line);
    while (_messageLines.size() > 40) {
        _messageLines.pop_front();
    }
    std::string joined;
    for (auto& l : _messageLines) {
        joined += l;
        joined += '\n';
    }
    lv_textarea_set_text(_messages, joined.c_str());
    lv_textarea_set_cursor_pos(_messages, LV_TEXTAREA_CURSOR_LAST);
}

// ============================================================================
// Output
// ============================================================================

void TabletGui::sendCommand(const std::string& msg) {
    // Hands the whole line straight to LCDChannel's own queue for
    // pollLine() to dequeue -- see its comment for why that replaces
    // going through Channel::push()'s byte-oriented _queue/lineComplete()
    // machinery: we're both producer and consumer here, so there's no
    // need to serialize into bytes just to reassemble them a moment
    // later.
    _channel.queueCommand(msg);
}

void TabletGui::sendRealtimeChar(char c) {
    // Realtime characters execute immediately regardless of queueing, so
    // this calls straight into Channel::handleRealtimeCharacter() rather
    // than going through push()'s is_realtime_command() check -- we
    // already know this one is realtime.
    _channel.handleRealtimeCharacter((uint8_t)c);
}

// ============================================================================
// DRO
// ============================================================================

TabletGui::DRO::DRO(TabletGui& owner, lv_obj_t* parent, char axis, int x, int y, int w, int h) : _owner(owner), _axis(axis) {
    std::string axisStr(1, axis);
    owner.make_label(parent, x, y, 32, h, axisStr, owner._f28);
    _button   = owner.basic_button(parent, x + 30, y, w, h, owner._f28);
    _label    = owner.interior_text(_button, "0.000");
    _bg_color = lv_obj_get_style_bg_color(_button, 0);
    lv_obj_add_event_cb(_button, &DRO::onClick, LV_EVENT_CLICKED, this);

    // MPos, directly on parent (the DRO bar's own background) rather
    // than on a button of its own, so it's just plain text -- no
    // outline/border/background to visually compete with the WPos box
    // above it.
    static constexpr int kMposH = 28;
    _mpos_label                 = owner.make_label(parent, x + 30, y + h + 5, w, kMposH, "0.000", owner._f28);
    lv_obj_set_style_text_color(_mpos_label, lv_palette_lighten(LV_PALETTE_GREY, 2), 0);
}

void TabletGui::DRO::set(const std::string& value) {
    float f = 0;
    sscanf(value.c_str(), "%f", &f);
    lv_label_set_text(_label, _owner.format_dro(_axis, f).c_str());
}

void TabletGui::DRO::set_mpos(const std::string& value) {
    float f = 0;
    sscanf(value.c_str(), "%f", &f);
    lv_label_set_text(_mpos_label, _owner.format_dro(_axis, f).c_str());
}

std::string TabletGui::DRO::get() const {
    return lv_label_get_text(_label);
}

void TabletGui::DRO::home() {
    _owner.sendCommand(std::string("$H") + _axis);
}

void TabletGui::DRO::goto_(const std::string& value) {
    set(value);
    _owner.goto_axis_pos(_axis, value);
}

void TabletGui::DRO::set_wco(const std::string& value) {
    set(value);
    _owner.set_axis_wco(_axis, value);
}

void TabletGui::DRO::highlight() {
    lv_obj_set_style_bg_color(_button, _owner._theme.highlight_bg, 0);
}

void TabletGui::DRO::lowlight() {
    lv_obj_set_style_bg_color(_button, _bg_color, 0);
}

void TabletGui::DRO::arm(bool armed) {
    set_flag(_button, LV_OBJ_FLAG_CLICKABLE, armed);
}

void TabletGui::DRO::onClick(lv_event_t* e) {
    auto* self = static_cast<DRO*>(lv_event_get_user_data(e));
    self->_owner._numpad.attach(*self, 9);
}

// ============================================================================
// Numpad
// ============================================================================

void TabletGui::Numpad::build(TabletGui& owner, lv_obj_t* container, const lv_font_t* font) {
    _owner = &owner;
    _font  = font;

    _overlay = lv_obj_create(container);
    lv_obj_set_pos(_overlay, 0, 0);
    lv_obj_set_size(_overlay, lv_obj_get_width(container), lv_obj_get_height(container));
    lv_obj_set_style_bg_opa(_overlay, 0, 0);
    lv_obj_set_scrollbar_mode(_overlay, LV_SCROLLBAR_MODE_OFF);

    _background = lv_obj_create(_overlay);
    lv_obj_set_pos(_background, 70, 114);
    lv_obj_set_size(_background, 600, 330);
    lv_obj_set_scrollbar_mode(_background, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_style_bg_color(_background, owner._theme.numpad_bg, 0);

    static const int32_t cols[] = { 100, 100, 100, 100, 110, LV_GRID_TEMPLATE_LAST };
    static const int32_t rows[] = { 56, 0, 48, 48, 48, 48, LV_GRID_TEMPLATE_LAST };
    lv_obj_set_grid_dsc_array(_background, cols, rows);

    makeButtons();

    // make_display(col=1, row=0)
    lv_obj_t* ta = lv_textarea_create(_background);
    lv_textarea_set_text(ta, "0");
    lv_obj_set_style_text_align(ta, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_scrollbar_mode(ta, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_style_text_font(ta, _font, 0);
    lv_obj_set_style_text_color(ta, owner._theme.fg, 0);
    lv_obj_set_style_bg_color(ta, owner._theme.highlight_bg, 0);
    lv_obj_set_style_radius(ta, 8, 0);
    lv_obj_set_style_border_width(ta, 1, 0);
    lv_obj_set_style_border_color(ta, owner._theme.border_color, 0);
    lv_obj_set_grid_cell(ta, LV_GRID_ALIGN_STRETCH, 1, 2, LV_GRID_ALIGN_STRETCH, 0, 1);
    static lv_style_t cursorStyle;
    lv_style_init(&cursorStyle);
    lv_style_set_border_color(&cursorStyle, owner._theme.border_color);
    lv_obj_add_style(ta, &cursorStyle, LV_PART_CURSOR | LV_STATE_FOCUSED);
    _display = ta;

    hide();
}

lv_obj_t* TabletGui::Numpad::makeBasicButton(const char* text, int col, int row, lv_color_t color, bool clickable) {
    lv_obj_t* obj = lv_obj_create(_background);
    lv_obj_set_grid_cell(obj, LV_GRID_ALIGN_STRETCH, col, 1, LV_GRID_ALIGN_STRETCH, row, 1);
    lv_obj_set_scrollbar_mode(obj, LV_SCROLLBAR_MODE_OFF);
    if (clickable) {
        lv_obj_set_style_bg_color(obj, _owner->_theme.bg, 0);
        lv_obj_add_event_cb(obj, &Numpad::onButton, LV_EVENT_CLICKED, this);
        lv_obj_set_style_border_width(obj, 1, 0);
    } else {
        lv_obj_set_style_bg_opa(obj, 0, 0);
        lv_obj_set_style_border_width(obj, 0, 0);
    }
    lv_obj_t* label = lv_label_create(obj);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_font(label, _font, 0);
    lv_obj_center(label);
    lv_obj_set_style_text_color(label, color, 0);
    return obj;
}

void TabletGui::Numpad::makeButtons() {
    lv_color_t red   = lv_palette_darken(LV_PALETTE_RED, 3);
    lv_color_t green = lv_palette_darken(LV_PALETTE_GREEN, 3);
    lv_color_t fg    = _owner->_theme.fg;

    makeBasicButton("Goto", 0, 0, red, true);
    makeBasicButton(LV_SYMBOL_HOME, 3, 0, red, true);
    makeBasicButton("Set", 4, 0, red, true);

    makeBasicButton("1", 0, 2, fg, true);
    makeBasicButton("2", 1, 2, fg, true);
    makeBasicButton("3", 2, 2, fg, true);
    makeBasicButton(LV_SYMBOL_BACKSPACE, 4, 2, fg, true);

    makeBasicButton("4", 0, 3, fg, true);
    makeBasicButton("5", 1, 3, fg, true);
    makeBasicButton("6", 2, 3, fg, true);
    makeBasicButton(LV_SYMBOL_LEFT, 3, 3, fg, true);
    makeBasicButton("Clear", 4, 3, fg, true);

    makeBasicButton("7", 0, 4, fg, true);
    makeBasicButton("8", 1, 4, fg, true);
    makeBasicButton("9", 2, 4, fg, true);
    makeBasicButton(LV_SYMBOL_RIGHT, 3, 4, fg, true);
    makeBasicButton("Get", 4, 4, green, true);

    makeBasicButton("+-", 0, 5, fg, true);
    makeBasicButton("0", 1, 5, fg, true);
    makeBasicButton(".", 2, 5, fg, true);
    makeBasicButton("Cancel", 4, 5, red, true);
}

void TabletGui::Numpad::show() {
    set_flag(_overlay, LV_OBJ_FLAG_HIDDEN, false);
}

void TabletGui::Numpad::hide() {
    set_flag(_overlay, LV_OBJ_FLAG_HIDDEN, true);
}

void TabletGui::Numpad::attach(DRO& dro, int max_digits) {
    _dro        = &dro;
    lv_textarea_set_text(_display, "0");
    _max_digits = max_digits;
    lv_obj_add_state(_display, LV_STATE_FOCUSED);
    _dro->highlight();
    show();
}

void TabletGui::Numpad::detach() {
    if (_dro) {
        _dro->lowlight();
    }
    hide();
}

void TabletGui::Numpad::onButton(lv_event_t* e) {
    auto* self = static_cast<Numpad*>(lv_event_get_user_data(e));
    self->handleButton(lv_event_get_target_obj(e));
}

void TabletGui::Numpad::handleButton(lv_obj_t* btn) {
    lv_obj_t*   label = lv_obj_get_child(btn, 0);
    const char* text  = lv_label_get_text(label);

    std::string current = lv_textarea_get_text(_display);

    auto isAllDigits = [](const std::string& s) {
        if (s.empty()) {
            return false;
        }
        for (char c : s) {
            if (!isdigit((unsigned char)c)) {
                return false;
            }
        }
        return true;
    };

    lv_obj_add_state(_display, LV_STATE_FOCUSED);

    if (isAllDigits(text)) {
        if ((int)current.size() < _max_digits) {
            if (current == "0" && lv_textarea_get_cursor_pos(_display) == 1) {
                lv_textarea_set_text(_display, text);
            } else {
                lv_textarea_add_text(_display, text);
            }
        }
    } else if (strcmp(text, ".") == 0) {
        if (current.find('.') == std::string::npos) {
            lv_textarea_add_text(_display, text);
        }
    } else if (strcmp(text, LV_SYMBOL_BACKSPACE) == 0) {
        if (current.size() == 1) {
            lv_textarea_set_text(_display, "0");
        } else {
            lv_textarea_delete_char(_display);
        }
    } else if (strcmp(text, LV_SYMBOL_LEFT) == 0) {
        lv_textarea_cursor_left(_display);
    } else if (strcmp(text, LV_SYMBOL_RIGHT) == 0) {
        lv_textarea_cursor_right(_display);
    } else if (strcmp(text, "Clear") == 0) {
        lv_textarea_set_text(_display, "0");
    } else if (strcmp(text, "+-") == 0) {
        if (!current.empty() && current[0] == '-') {
            lv_textarea_set_text(_display, current.substr(1).c_str());
        } else {
            lv_textarea_set_text(_display, ("-" + current).c_str());
        }
    } else if (strcmp(text, "Set") == 0) {
        _dro->set_wco(current);
        detach();
    } else if (strcmp(text, "Goto") == 0) {
        _dro->goto_(current);
        detach();
    } else if (strcmp(text, "Get") == 0) {
        lv_textarea_set_text(_display, _dro->get().c_str());
    } else if (strcmp(text, "Cancel") == 0) {
        detach();
    } else if (strcmp(text, LV_SYMBOL_HOME) == 0) {
        _dro->home();
        detach();
    }
}

// ============================================================================
// NumEntry (Numpad's grid/button code, minus the DRO-specific Goto/Home
// buttons, generalized via callbacks -- see the header comment on
// TabletGui::NumEntry).
// ============================================================================

void TabletGui::NumEntry::build(TabletGui& owner, lv_obj_t* container, const lv_font_t* font) {
    _owner = &owner;
    _font  = font;

    _overlay = lv_obj_create(container);
    lv_obj_set_pos(_overlay, 0, 0);
    lv_obj_set_size(_overlay, lv_obj_get_width(container), lv_obj_get_height(container));
    lv_obj_set_style_bg_opa(_overlay, 0, 0);
    lv_obj_set_scrollbar_mode(_overlay, LV_SCROLLBAR_MODE_OFF);

    // Same full Numpad-sized grid (600x330, same row heights) as the DRO
    // keypad. Position here is just a placeholder -- attach() reparents
    // _overlay and repositions _background against wherever it's
    // actually opened from, and this stays hidden until then.
    _background = lv_obj_create(_overlay);
    lv_obj_set_pos(_background, 70, 100);
    lv_obj_set_size(_background, 600, 330);
    lv_obj_set_scrollbar_mode(_background, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_style_bg_color(_background, owner._theme.numpad_bg, 0);

    static const int32_t cols[] = { 100, 100, 100, 100, 110, LV_GRID_TEMPLATE_LAST };
    static const int32_t rows[] = { 56, 0, 48, 48, 48, 48, LV_GRID_TEMPLATE_LAST };
    lv_obj_set_grid_dsc_array(_background, cols, rows);

    makeButtons();

    lv_obj_t* ta = lv_textarea_create(_background);
    lv_textarea_set_text(ta, "0");
    lv_obj_set_style_text_align(ta, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_scrollbar_mode(ta, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_style_text_font(ta, _font, 0);
    lv_obj_set_style_text_color(ta, owner._theme.fg, 0);
    lv_obj_set_style_bg_color(ta, owner._theme.highlight_bg, 0);
    lv_obj_set_style_radius(ta, 8, 0);
    lv_obj_set_style_border_width(ta, 1, 0);
    lv_obj_set_style_border_color(ta, owner._theme.border_color, 0);
    lv_obj_set_grid_cell(ta, LV_GRID_ALIGN_STRETCH, 1, 2, LV_GRID_ALIGN_STRETCH, 0, 1);
    static lv_style_t cursorStyle;
    lv_style_init(&cursorStyle);
    lv_style_set_border_color(&cursorStyle, owner._theme.border_color);
    lv_obj_add_style(ta, &cursorStyle, LV_PART_CURSOR | LV_STATE_FOCUSED);
    _display = ta;

    hide();
}

lv_obj_t* TabletGui::NumEntry::makeBasicButton(const char* text, int col, int row, lv_color_t color, bool clickable) {
    lv_obj_t* obj = lv_obj_create(_background);
    lv_obj_set_grid_cell(obj, LV_GRID_ALIGN_STRETCH, col, 1, LV_GRID_ALIGN_STRETCH, row, 1);
    lv_obj_set_scrollbar_mode(obj, LV_SCROLLBAR_MODE_OFF);
    if (clickable) {
        lv_obj_set_style_bg_color(obj, _owner->_theme.bg, 0);
        lv_obj_add_event_cb(obj, &NumEntry::onButton, LV_EVENT_CLICKED, this);
        lv_obj_set_style_border_width(obj, 1, 0);
    } else {
        lv_obj_set_style_bg_opa(obj, 0, 0);
        lv_obj_set_style_border_width(obj, 0, 0);
    }
    lv_obj_t* label = lv_label_create(obj);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_font(label, _font, 0);
    lv_obj_center(label);
    lv_obj_set_style_text_color(label, color, 0);
    return obj;
}

void TabletGui::NumEntry::makeButtons() {
    lv_color_t red   = lv_palette_darken(LV_PALETTE_RED, 3);
    lv_color_t green = lv_palette_darken(LV_PALETTE_GREEN, 3);
    lv_color_t fg    = _owner->_theme.fg;

    // Row 0: no Goto/Home (those are DRO-specific) -- Set next to the
    // display, and unit-conversion buttons in the two cells the display
    // (colspan 2, cols 1-2) doesn't use, converting whatever's currently
    // typed in place rather than needing it retyped by hand.
    makeBasicButton(">in", 0, 0, fg, true);
    makeBasicButton(">mm", 3, 0, fg, true);
    makeBasicButton("Set", 4, 0, red, true);

    makeBasicButton("1", 0, 2, fg, true);
    makeBasicButton("2", 1, 2, fg, true);
    makeBasicButton("3", 2, 2, fg, true);
    makeBasicButton(LV_SYMBOL_BACKSPACE, 4, 2, fg, true);

    makeBasicButton("4", 0, 3, fg, true);
    makeBasicButton("5", 1, 3, fg, true);
    makeBasicButton("6", 2, 3, fg, true);
    makeBasicButton(LV_SYMBOL_LEFT, 3, 3, fg, true);
    makeBasicButton("Clear", 4, 3, fg, true);

    makeBasicButton("7", 0, 4, fg, true);
    makeBasicButton("8", 1, 4, fg, true);
    makeBasicButton("9", 2, 4, fg, true);
    makeBasicButton(LV_SYMBOL_RIGHT, 3, 4, fg, true);
    makeBasicButton("Get", 4, 4, green, true);

    makeBasicButton("+-", 0, 5, fg, true);
    makeBasicButton("0", 1, 5, fg, true);
    makeBasicButton(".", 2, 5, fg, true);
    makeBasicButton("Cancel", 4, 5, red, true);
}

void TabletGui::NumEntry::show() {
    set_flag(_overlay, LV_OBJ_FLAG_HIDDEN, false);
}

void TabletGui::NumEntry::hide() {
    set_flag(_overlay, LV_OBJ_FLAG_HIDDEN, true);
}

void TabletGui::NumEntry::attach(std::function<void(const std::string&)> onSet, std::function<std::string()> onGet, int max_digits,
                                  lv_obj_t* target, lv_obj_t* parent, int x, int y) {
    _onSet      = std::move(onSet);
    _onGet      = std::move(onGet);
    _max_digits = max_digits;

    // Move the highlight border from whatever field this was last
    // attached to (if any) onto the new one. Buttons set their own
    // border width/color as LOCAL styles (see style_widget()) -- local
    // styles always win over an lv_obj_add_style()-added one regardless
    // of add order, so the highlight has to be applied the same way
    // (and explicitly restored on detach()) rather than layered on top.
    if (_target) {
        lv_obj_set_style_border_width(_target, _owner->_theme.border_width, 0);
        lv_obj_set_style_border_color(_target, _owner->_theme.border_color, 0);
    }
    _target = target;
    if (_target) {
        lv_obj_set_style_border_width(_target, 3, 0);
        lv_obj_set_style_border_color(_target, lv_color_white(), 0);
    }

    // Always starts at "0" -- the user taps "Get" to load the field's
    // current value rather than it being pre-populated automatically.
    lv_textarea_set_text(_display, "0");
    lv_obj_add_state(_display, LV_STATE_FOCUSED);

    // Reparent into the caller's own pane: positions _background in
    // that pane's local coordinates (x, y), and lv_obj_set_parent()
    // adds _overlay as `parent`'s newest child, which LVGL draws on top
    // of `parent`'s other children -- so this needs no manual z-order
    // raise the way sharing the screen-wide _overlay used to.
    lv_obj_set_parent(_overlay, parent);
    lv_obj_set_pos(_overlay, 0, 0);
    lv_obj_set_size(_overlay, lv_obj_get_width(parent), lv_obj_get_height(parent));
    lv_obj_set_pos(_background, x, y);

    show();
}

void TabletGui::NumEntry::detach() {
    if (_target) {
        lv_obj_set_style_border_width(_target, _owner->_theme.border_width, 0);
        lv_obj_set_style_border_color(_target, _owner->_theme.border_color, 0);
        _target = nullptr;
    }
    hide();
}

void TabletGui::NumEntry::onButton(lv_event_t* e) {
    auto* self = static_cast<NumEntry*>(lv_event_get_user_data(e));
    self->handleButton(lv_event_get_target_obj(e));
}

void TabletGui::NumEntry::handleButton(lv_obj_t* btn) {
    lv_obj_t*   label = lv_obj_get_child(btn, 0);
    const char* text  = lv_label_get_text(label);

    std::string current = lv_textarea_get_text(_display);

    auto isAllDigits = [](const std::string& s) {
        if (s.empty()) {
            return false;
        }
        for (char c : s) {
            if (!isdigit((unsigned char)c)) {
                return false;
            }
        }
        return true;
    };

    lv_obj_add_state(_display, LV_STATE_FOCUSED);

    if (isAllDigits(text)) {
        if ((int)current.size() < _max_digits) {
            if (current == "0" && lv_textarea_get_cursor_pos(_display) == 1) {
                lv_textarea_set_text(_display, text);
            } else {
                lv_textarea_add_text(_display, text);
            }
        }
    } else if (strcmp(text, ".") == 0) {
        if (current.find('.') == std::string::npos) {
            lv_textarea_add_text(_display, text);
        }
    } else if (strcmp(text, LV_SYMBOL_BACKSPACE) == 0) {
        if (current.size() == 1) {
            lv_textarea_set_text(_display, "0");
        } else {
            lv_textarea_delete_char(_display);
        }
    } else if (strcmp(text, LV_SYMBOL_LEFT) == 0) {
        lv_textarea_cursor_left(_display);
    } else if (strcmp(text, LV_SYMBOL_RIGHT) == 0) {
        lv_textarea_cursor_right(_display);
    } else if (strcmp(text, "Clear") == 0) {
        lv_textarea_set_text(_display, "0");
    } else if (strcmp(text, "+-") == 0) {
        if (!current.empty() && current[0] == '-') {
            lv_textarea_set_text(_display, current.substr(1).c_str());
        } else {
            lv_textarea_set_text(_display, ("-" + current).c_str());
        }
    } else if (strcmp(text, ">in") == 0) {
        char buf[32];
        snprintf(buf, sizeof(buf), "%.4f", atof(current.c_str()) / 25.4);
        lv_textarea_set_text(_display, buf);
    } else if (strcmp(text, ">mm") == 0) {
        char buf[32];
        snprintf(buf, sizeof(buf), "%.4f", atof(current.c_str()) * 25.4);
        lv_textarea_set_text(_display, buf);
    } else if (strcmp(text, "Set") == 0) {
        if (_onSet) {
            _onSet(current);
        }
        detach();
    } else if (strcmp(text, "Get") == 0) {
        lv_textarea_set_text(_display, _onGet ? _onGet().c_str() : "0");
    } else if (strcmp(text, "Cancel") == 0) {
        detach();
    }
}

// ============================================================================
// Run/Stop buttons
// ============================================================================

void TabletGui::set_run_button(lv_obj_t* btn, const lv_color_t* color, const std::string& text) {
    lv_obj_t* label = lv_obj_get_child(btn, 0);
    lv_label_set_text(label, text.c_str());
    lv_obj_set_style_bg_color(btn, color ? *color : _theme.run_disabled_bg, 0);
    // Faithful to the Python original: set_run_button() clickability is
    // `color != gray`, and `gray` (a specific named theme color) is never
    // actually passed as `color` by any caller in the whole state
    // machine -- so this condition is always true in practice. Simplified
    // to "always clickable" rather than reproducing a comparison that
    // never evaluates false.
    set_flag(btn, LV_OBJ_FLAG_CLICKABLE, true);
}

void TabletGui::set_left_button(const lv_color_t* color, const std::string& text, RunAction action) {
    set_run_button(_btnStart, color, text);
    _leftAction = action;
}

void TabletGui::set_right_button(const lv_color_t* color, const std::string& text, RunAction action) {
    set_run_button(_btnStop, color, text);
    _rightAction = action;
}

void TabletGui::runAction(RunAction action) {
    switch (action) {
        case RunAction::Unlock:
            sendCommand("$X");
            break;
        case RunAction::StopAndRecover:
            stopAndRecover();
            break;
        case RunAction::Resume:
            sendRealtimeChar('~');
            break;
        case RunAction::Pause:
            sendRealtimeChar('!');
            break;
        case RunAction::RunFile:
            if (!_loadedFile.empty()) {
                sendCommand("$SD/Run=" + _loadedFile);
            }
            break;
        case RunAction::None:
        default:
            break;
    }
}

void TabletGui::onGoClick(lv_event_t* e) {
    auto* self = static_cast<TabletGui*>(lv_event_get_user_data(e));
    self->runAction(self->_leftAction);
}

void TabletGui::onStopClick(lv_event_t* e) {
    auto* self = static_cast<TabletGui*>(lv_event_get_user_data(e));
    self->runAction(self->_rightAction);
}

// ============================================================================
// Top bar / menu
// ============================================================================

void TabletGui::onMenuChanged(lv_event_t* e) {
    auto*       self = static_cast<TabletGui*>(lv_event_get_user_data(e));
    lv_obj_t*   obj   = lv_event_get_target_obj(e);
    std::string name  = get_selected_str(obj);
    if (name == "Home") {
        self->sendCommand("$H");
    } else if (name == "Probe") {
        self->showProbePane();
    } else if (name == "Unlock") {
        self->sendCommand("$X");
    } else if (name == "Reset") {
        self->sendRealtimeChar('\x18');
    } else if (name == "Spindle") {
        self->showSpindlePane();
    } else if (name == "MDI") {
        self->showMdiPane();
    }
}

// ============================================================================
// DRO row / units
// ============================================================================

bool TabletGui::in_inches() const {
    return std::string(lv_label_get_text(_units)) == "Inch";
}

bool TabletGui::is_rotary(char axis) {
    return axis == 'A' || axis == 'B' || axis == 'C';
}

std::vector<float> TabletGui::linear_dro_values() const {
    std::vector<float> values;
    for (int i = 0; i < 3 && i < (int)_dros.size(); i++) {
        float f = 0;
        sscanf(_dros[i]->get().c_str(), "%f", &f);
        if (in_inches()) {
            f *= 25.4f;
        }
        values.push_back(f);
    }
    return values;
}

std::string TabletGui::format_dro(char axis, float value) const {
    char buf[32];
    if (is_rotary(axis)) {
        snprintf(buf, sizeof(buf), "%.2f", value);
    } else if (in_inches()) {
        snprintf(buf, sizeof(buf), "%.4f", value / 25.4f);
    } else {
        snprintf(buf, sizeof(buf), "%.3f", value);
    }
    return buf;
}

void TabletGui::reformat_dros(const std::vector<float>& values) {
    for (size_t i = 0; i < values.size() && i < _dros.size(); i++) {
        _dros[i]->set(std::to_string(values[i]));
    }
}

void TabletGui::set_units(const std::string& gmode) {
    bool inches = in_inches();
    if (inches && gmode == "G21") {
        auto values = linear_dro_values();
        lv_label_set_text(_units, "mm");
        reformat_dros(values);
        set_inc_buttons(gmode);
    } else if (!inches && gmode == "G20") {
        auto values = linear_dro_values();
        lv_label_set_text(_units, "Inch");
        reformat_dros(values);
        set_inc_buttons(gmode);
    }
}

void TabletGui::set_axis_wco(char axis, const std::string& coord) {
    sendCommand(std::string("G10 L20 P0 ") + axis + coord);
}

void TabletGui::goto_axis_pos(char axis, const std::string& coord) {
    sendCommand(std::string("G0 ") + axis + coord);
}

void TabletGui::onToggleUnits(lv_event_t* e) {
    auto* self = static_cast<TabletGui*>(lv_event_get_user_data(e));
    self->sendCommand(self->in_inches() ? "G21" : "G20");
}

// ============================================================================
// Zeroing row
// ============================================================================

void TabletGui::onZeroButton(lv_event_t* e) {
    auto*       self  = static_cast<TabletGui*>(lv_event_get_user_data(e));
    lv_obj_t*   obj    = lv_event_get_target_obj(e);
    lv_obj_t*   label  = lv_obj_get_child(obj, 0);
    const char* text   = lv_label_get_text(label);
    if (strlen(text) < 2) {
        return;
    }
    char axis = text[0];
    if (text[1] == '=') {
        self->set_axis_wco(axis, "0");
    } else if (text[0] == '>') {
        // ">A0"-style buttons: axis is the second character.
        self->goto_axis_pos(text[1], "0");
    }
}

// ============================================================================
// Jog grid
// ============================================================================

void TabletGui::set_inc_buttons(const std::string& gmode) {
    bool inches = gmode == "G20";
    int  offset = inches ? 0 : 1;
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 4; j++) {
            lv_obj_t* label = lv_obj_get_child(_jog_buttons[i][j], 0);
            lv_label_set_text(label, jog_increments[i][j + offset]);
        }
    }
    lv_dropdown_set_options(_jog_distance, inches ? inch_options : mm_options);
}

void TabletGui::onJogButton(lv_event_t* e) {
    auto*       self  = static_cast<TabletGui*>(lv_event_get_user_data(e));
    lv_obj_t*   obj    = lv_event_get_target_obj(e);
    lv_obj_t*   label  = lv_obj_get_child(obj, 0);
    std::string text   = lv_label_get_text(label);
    std::string dist    = get_selected_str(self->_jog_distance);
    self->sendCommand("$J=G91F1000" + text + dist);
}

void TabletGui::onIncButton(lv_event_t* e) {
    auto*       self = static_cast<TabletGui*>(lv_event_get_user_data(e));
    lv_obj_t*   obj   = lv_event_get_target_obj(e);
    lv_obj_t*   label = lv_obj_get_child(obj, 0);
    std::string text  = lv_label_get_text(label);
    self->select_menu_option(self->_jog_distance, text);
}

void TabletGui::set_wcs(const std::string& new_wcs) {
    select_menu_option(_wcs, new_wcs);
}

void TabletGui::onWcsChanged(lv_event_t* e) {
    auto*       self = static_cast<TabletGui*>(lv_event_get_user_data(e));
    lv_obj_t*   obj   = lv_event_get_target_obj(e);
    std::string name  = get_selected_str(obj);
    self->sendCommand(name);
}

void TabletGui::onHomeAll(lv_event_t* e) {
    static_cast<TabletGui*>(lv_event_get_user_data(e))->sendCommand("$H");
}

// ============================================================================
// Files / GCode preview
// ============================================================================

namespace {
    // Joins a directory and a name without doubling the slash when dir
    // already ends in one (notably dir == "/", the SD root) -- naive
    // dir + "/" + name concatenation produced paths like "//pc.nc", which
    // FluidNC's path resolution (FluidPath::canonPath()) doesn't collapse:
    // it reads the empty segment between the two slashes as an (invalid)
    // filesystem name, so the file was never found.
    std::string joinPath(const std::string& dir, const std::string& name) {
        if (!dir.empty() && dir.back() == '/') {
            return dir + name;
        }
        return dir + "/" + name;
    }
}

void TabletGui::requestFileList() {
    // $SD/ListJSON= is the "carrier" for the all-files case regardless of
    // which root is actually being browsed -- FluidPath's canonPath()
    // routes on the explicit /sd//localfs//macros prefix already present
    // in _dirName, overriding whichever Volume the command's own default
    // is, the same way $Files/ListGCode= (SDVolume's default) already
    // works for all three roots today.
    sendCommand((_showAllFiles ? "$SD/ListJSON=" : "$Files/ListGCode=") + _dirName);
}

void TabletGui::dirDown(const std::string& name) {
    _dirName = joinPath(_dirName, name);
    _dirLevel++;
    requestFileList();
}

void TabletGui::dirUp() {
    if (_dirLevel) {
        auto pos = _dirName.rfind('/');
        if (pos != std::string::npos) {
            _dirName = _dirName.substr(0, pos);
            _dirLevel--;
        }
    } else {
        _dirLevel = 0;
        _dirName  = _fsRoot;
    }
    requestFileList();
}

void TabletGui::selectFilesystem(const std::string& root) {
    if (_fsRoot == root) {
        return;
    }
    _fsRoot   = root;
    _dirName  = root;
    _dirLevel = 0;
    updateFsButtons();
    requestFileList();
}

void TabletGui::updateFsButtons() {
    lv_obj_set_style_bg_color(_fsSdBtn, _fsRoot == "/sd" ? _theme.highlight_bg : _theme.bg, 0);
    lv_obj_set_style_bg_color(_fsLocalfsBtn, _fsRoot == "/localfs" ? _theme.highlight_bg : _theme.bg, 0);
    lv_obj_set_style_bg_color(_fsMacrosBtn, _fsRoot == "/macros" ? _theme.highlight_bg : _theme.bg, 0);
}

lv_obj_t* TabletGui::fsButtonFor(const std::string& root) {
    if (root == "/sd") {
        return _fsSdBtn;
    }
    if (root == "/localfs") {
        return _fsLocalfsBtn;
    }
    return _fsMacrosBtn;
}

// One-time boot probe (see build()'s initial call and _fsProbeStep's
// comment): steps through /sd, /localfs, /macros in turn, each via the
// exact same $Files/ListGCode= request requestFileList() already sends
// for real use, relying on onFilesList()/onFilesListError() to tell
// success from failure and advance to the next root.
void TabletGui::probeNextFs() {
    switch (_fsProbeStep) {
        case FsProbeStep::Sd:
            _fsRoot = "/sd";
            break;
        case FsProbeStep::Localfs:
            _fsRoot = "/localfs";
            break;
        case FsProbeStep::Macros:
            _fsRoot = "/macros";
            break;
        case FsProbeStep::Done:
            return;
    }
    _dirName  = _fsRoot;
    _dirLevel = 0;
    requestFileList();
}

void TabletGui::advanceFsProbe(bool success) {
    set_flag(fsButtonFor(_fsRoot), LV_OBJ_FLAG_HIDDEN, !success);
    switch (_fsProbeStep) {
        case FsProbeStep::Sd:
            _fsProbeStep = FsProbeStep::Localfs;
            break;
        case FsProbeStep::Localfs:
            _fsProbeStep = FsProbeStep::Macros;
            break;
        case FsProbeStep::Macros:
        case FsProbeStep::Done:
            _fsProbeStep = FsProbeStep::Done;
            break;
    }
    if (_fsProbeStep == FsProbeStep::Done) {
        // Back to /sd for the real initial listing the user actually
        // sees -- even if /sd's own probe just failed, this at least
        // shows the resulting error in the normal (non-probing) way
        // rather than leaving the panel silently empty.
        _fsRoot   = "/sd";
        _dirName  = _fsRoot;
        _dirLevel = 0;
        updateFsButtons();
        requestFileList();
        return;
    }
    probeNextFs();
}

void TabletGui::onFsSdClick(lv_event_t* e) {
    static_cast<TabletGui*>(lv_event_get_user_data(e))->selectFilesystem("/sd");
}

void TabletGui::onFsLocalfsClick(lv_event_t* e) {
    static_cast<TabletGui*>(lv_event_get_user_data(e))->selectFilesystem("/localfs");
}

void TabletGui::onFsMacrosClick(lv_event_t* e) {
    static_cast<TabletGui*>(lv_event_get_user_data(e))->selectFilesystem("/macros");
}

// Same highlight-the-active-one pattern as updateFsButtons() -- a single
// toggle button showing the mode a tap *switches to* was tried first, but
// reads ambiguously ("GCode" could mean "GCode files are showing" or "tap
// for GCode files", depending which state you assume you're in).
void TabletGui::updateFilterButtons() {
    lv_obj_set_style_bg_color(_filterAllBtn, _showAllFiles ? _theme.highlight_bg : _theme.bg, 0);
    lv_obj_set_style_bg_color(_filterGcodeBtn, _showAllFiles ? _theme.bg : _theme.highlight_bg, 0);
}

void TabletGui::onFilterAllClick(lv_event_t* e) {
    auto* self = static_cast<TabletGui*>(lv_event_get_user_data(e));
    if (self->_showAllFiles) {
        return;
    }
    self->_showAllFiles = true;
    self->updateFilterButtons();
    self->requestFileList();
}

void TabletGui::onFilterGcodeClick(lv_event_t* e) {
    auto* self = static_cast<TabletGui*>(lv_event_get_user_data(e));
    if (!self->_showAllFiles) {
        return;
    }
    self->_showAllFiles = false;
    self->updateFilterButtons();
    self->requestFileList();
}

void TabletGui::showFilePreviewPlaceholder(const std::string& name) {
    clearGcodeHighlight();
    lv_table_set_cell_value(_gcode, 0, 0, "Get");
    lv_table_set_cell_value(_gcode, 0, 1, name.c_str());
    uint32_t rows = lv_table_get_row_count(_gcode);
    for (uint32_t i = 1; i < rows; i++) {
        lv_table_set_cell_value(_gcode, i, 0, "");
        lv_table_set_cell_value(_gcode, i, 1, "");
    }
}

void TabletGui::showFilePreview(const std::vector<std::string>& lines, const std::string& path) {
    lv_table_set_cell_value(_gcode, 0, 0, "GCode");
    lv_table_set_cell_value(_gcode, 0, 1, path.empty() ? "Preview" : ("from " + path).c_str());
    // Whatever was fetched for the toolpath visualizer is already the
    // entire file, over the same fast link -- show all of it (the table
    // scrolls) rather than just a short head, now that there's no
    // separate small fetch driving this. Lines are numbered starting at 1
    // to match how a text editor/gcode sender would show them.
    for (size_t i = 0; i < lines.size(); i++) {
        lv_table_set_cell_value(_gcode, i + 1, 0, std::to_string(i + 1).c_str());
        lv_table_set_cell_value(_gcode, i + 1, 1, lines[i].c_str());
    }
}

void TabletGui::clearGcodeHighlight() {
    if (_gcode && _gcodeErrorRow >= 0) {
        lv_table_clear_cell_ctrl(_gcode, _gcodeErrorRow, 0, LV_TABLE_CELL_CTRL_CUSTOM_1);
        lv_table_clear_cell_ctrl(_gcode, _gcodeErrorRow, 1, LV_TABLE_CELL_CTRL_CUSTOM_1);
    }
    _gcodeErrorRow = -1;
}

void TabletGui::highlightGcodeLine(int lineIndex) {
    if (!_gcode) {
        return;
    }
    clearGcodeHighlight();
    uint32_t row = lineIndex + 1;  // row 0 is the header
    lv_table_set_cell_ctrl(_gcode, row, 0, LV_TABLE_CELL_CTRL_CUSTOM_1);
    lv_table_set_cell_ctrl(_gcode, row, 1, LV_TABLE_CELL_CTRL_CUSTOM_1);
    _gcodeErrorRow = row;
    // Also scrolls the row into view -- see lv_table_set_selected_cell()'s
    // implementation.
    lv_table_set_selected_cell(_gcode, row, 0);
}

void TabletGui::onGcodeCellDraw(lv_event_t* e) {
    lv_obj_t*           obj       = lv_event_get_target_obj(e);
    lv_draw_task_t*     draw_task = lv_event_get_draw_task(e);
    lv_draw_dsc_base_t* base_dsc  = (lv_draw_dsc_base_t*)lv_draw_task_get_draw_dsc(draw_task);
    if (base_dsc->part != LV_PART_ITEMS || lv_draw_task_get_type(draw_task) != LV_DRAW_TASK_TYPE_FILL) {
        return;
    }
    if (!lv_table_has_cell_ctrl(obj, base_dsc->id1, base_dsc->id2, LV_TABLE_CELL_CTRL_CUSTOM_1)) {
        return;
    }
    lv_draw_fill_dsc_t* fill_dsc = (lv_draw_fill_dsc_t*)base_dsc;
    fill_dsc->color              = lv_color_hex(0xaa0000);
    fill_dsc->opa                = LV_OPA_COVER;
}

void TabletGui::loadFile(const std::string& name) {
    _loadedFile = joinPath(_dirName, name);
    showFilePreviewPlaceholder(_loadedFile);
    startToolpathLoad(_loadedFile);
    setRunControls();
}

void TabletGui::startToolpathLoad(const std::string& path) {
    _toolpathFileCache.clear();
    _toolpathFetchQueue.clear();
    _toolpathTopLevelPath = path;
    _toolpathFetchingPath = path;
    // Nothing references the top-level file itself, so there's no line to
    // highlight if it somehow fails to open.
    _toolpathFetchingParentPath.clear();
    _toolpathFetchingParentLine = -1;
    // "Lots" rather than a real upper bound on line count -- fileShowSome()
    // (FileCommands.cpp) stops at EOF regardless of the requested lastline.
    sendCommand("$File/ShowSome=0:1000000," + path);
}

void TabletGui::continueToolpathLoad() {
    if (_toolpathFetchQueue.empty()) {
        // Nothing left to fetch -- splice everything together and draw it.
        auto program = expandProgram(_toolpathFileCache[_toolpathTopLevelPath], _toolpathFileCache);
        _toolpathDisplayer.showToolpath(program);
        return;
    }
    PendingSubFileFetch next = std::move(_toolpathFetchQueue.back());
    _toolpathFetchQueue.pop_back();
    _toolpathFetchingPath       = next.qualifiedPath;
    _toolpathFetchingParentPath = next.parentPath;
    _toolpathFetchingParentLine = next.parentLine;
    sendCommand("$File/ShowSome=0:1000000," + next.qualifiedPath);
}

void TabletGui::scanForSubFileRefs(const std::string& parentPath, const std::vector<std::string>& lines) {
    for (size_t i = 0; i < lines.size(); i++) {
        std::string stripped = Toolpath::stripComments(lines[i]);
        if (stripped.empty()) {
            continue;
        }
        auto ref = matchSubFileRun(stripped);
        if (!ref) {
            continue;
        }
        if (_toolpathFileCache.count(ref->qualifiedPath) || _toolpathFetchingPath == ref->qualifiedPath) {
            continue;  // already fetched, or already the one in flight
        }
        bool alreadyQueued = false;
        for (auto& pending : _toolpathFetchQueue) {
            if (pending.qualifiedPath == ref->qualifiedPath) {
                alreadyQueued = true;
                break;
            }
        }
        if (alreadyQueued) {
            continue;
        }
        _toolpathFetchQueue.push_back({ ref->qualifiedPath, parentPath, static_cast<int>(i) });
    }
}

void TabletGui::setRunControls() {
    // gui.py's setRunControls() is only ever called from Idle-state
    // handling and loadFile(); with a file loaded and the machine Idle,
    // the left ("go") button runs it. Idle has nothing to stop/pause and
    // (absent a loaded file) nothing to run, so reset both buttons to
    // that neutral baseline first -- the same one used at boot/disconnect
    // (see set_disconnected_state()) -- rather than leaving whatever the
    // last non-Idle state (Run/Jog/Hold/etc.) left them showing.
    set_left_button(nullptr, LV_SYMBOL_PLAY, RunAction::None);
    set_right_button(nullptr, LV_SYMBOL_STOP, RunAction::None);
    if (!_loadedFile.empty()) {
        set_left_button(&_theme.green, LV_SYMBOL_PLAY, RunAction::RunFile);
    }
}

void TabletGui::onFilesTableChanged(lv_event_t* e) {
    auto*    self = static_cast<TabletGui*>(lv_event_get_user_data(e));
    lv_obj_t* obj  = lv_event_get_target_obj(e);
    uint32_t  row, col;
    lv_table_get_selected_cell(obj, &row, &col);
    if (row == 0) {
        self->requestFileList();
        return;
    }
    const char* sizeCell = lv_table_get_cell_value(obj, row, 2);
    bool        isdir    = !sizeCell || sizeCell[0] == '\0';
    const char* nameCell = lv_table_get_cell_value(obj, row, 1);
    if (!nameCell || nameCell[0] == '\0') {
        return;
    }
    std::string name = nameCell;
    if (name == ".. (Up)") {
        self->dirUp();
    } else if (isdir) {
        self->dirDown(name);
    } else {
        self->loadFile(name);
    }
}

void TabletGui::onFilesList(const std::vector<FileInfo>& files, const std::string& error) {
    // Mid-probe (see _fsProbeStep's comment): this response is just a
    // pass/fail signal for whichever root probeNextFs() just asked
    // about, not something to show -- advancing re-requests the next
    // root (or, once done, /sd's real listing, which reaches here again
    // with _fsProbeStep already Done and falls through below). error and
    // files arrive together (see FluidNCJsonCallback::onFilesList()'s
    // comment for why), so there's no risk of treating this as success
    // and only discovering the failure a call later, unlike an earlier
    // version of this that split them into two callbacks.
    if (_fsProbeStep != FsProbeStep::Done) {
        advanceFsProbe(error.empty());
        return;
    }
    if (!error.empty()) {
        // Reactive case, during normal use (not the boot probe): only a
        // root-level failure means the filesystem itself is unusable
        // (e.g. an SD card pulled mid-session) -- a bad path a few
        // directories deep just means that subfolder is gone, not that
        // /sd as a whole is, so it doesn't hide the /sd button the same
        // way.
        if (_dirLevel == 0) {
            set_flag(fsButtonFor(_fsRoot), LV_OBJ_FLAG_HIDDEN, true);
        }
        add_message("Cannot list " + _dirName + ": " + error);
        return;
    }
    int toprows = _dirLevel ? 2 : 1;
    lv_table_set_row_count(_filestable, toprows + files.size());
    lv_table_set_cell_ctrl(_filestable, 0, 0, LV_TABLE_CELL_CTRL_MERGE_RIGHT);
    lv_table_set_cell_value(_filestable, 0, 0, ("Files in " + _dirName).c_str());
    if (toprows == 2) {
        lv_table_set_cell_value(_filestable, 1, 0, LV_SYMBOL_DIRECTORY);
        lv_table_set_cell_value(_filestable, 1, 1, ".. (Up)");
        lv_table_set_cell_value(_filestable, 1, 2, "");
    }
    for (size_t i = 0; i < files.size(); i++) {
        uint32_t row = toprows + i;
        lv_table_set_cell_value(_filestable, row, 0, files[i].size == -1 ? LV_SYMBOL_DIRECTORY : LV_SYMBOL_FILE);
        lv_table_set_cell_value(_filestable, row, 1, files[i].name.c_str());
        lv_table_set_cell_value(_filestable, row, 2, files[i].size == -1 ? "" : std::to_string(files[i].size).c_str());
    }
}

void TabletGui::onFileLines(int firstLine, const std::vector<std::string>& lines, const std::string& path,
                             const std::string& error) {
    // Every $File/ShowSome= response goes through here -- there's no
    // other source of onFileLines() calls now that the gcode-preview
    // table is filled from the same whole-file fetch the toolpath
    // visualizer uses (see loadFile()/startToolpathLoad()).
    if (!error.empty()) {
        add_message("Cannot load " + _toolpathFetchingPath + ": " + error);
        // Only the top-level file's lines are ever shown in the
        // gcode-preview table, so a failed reference can only be
        // highlighted there if it came from that file -- a failure a
        // couple of $sd/run= levels deep has no visible line to point at.
        if (_toolpathFetchingParentPath == _toolpathTopLevelPath) {
            highlightGcodeLine(_toolpathFetchingParentLine);
        }
        // Can't assemble a complete program with a piece missing --
        // abandon the rest of the queued fetches rather than leaving a
        // half-finished, misleading toolpath on screen.
        _toolpathFetchQueue.clear();
        _toolpathFetchingPath.clear();
        return;
    }
    bool isTopLevel = _toolpathFetchingPath == _toolpathTopLevelPath;
    _toolpathFileCache[_toolpathFetchingPath] = lines;
    if (isTopLevel) {
        showFilePreview(lines, path);
    }
    scanForSubFileRefs(_toolpathFetchingPath, lines);
    _toolpathFetchingPath.clear();
    continueToolpathLoad();
}

// ============================================================================
// Connection watchdog (fnc_is_connected()/set_disconnected_state()/etc.)
// ============================================================================

uint32_t TabletGui::milliseconds() {
    return millis();
}

void TabletGui::request_status_report() {
    sendRealtimeChar('\x11');  // XON
    sendRealtimeChar('\x0c');  // Ctrl-L, disable echo
    sendRealtimeChar('?');
    _next_ping_ms = milliseconds() + ping_interval_ms;
}

void TabletGui::set_disconnected_state() {
    lv_label_set_text(_state_name, "N/C");
    for (auto* dro : _dros) {
        dro->arm(false);
    }
    set_left_button(nullptr, "", RunAction::None);
    set_right_button(nullptr, "", RunAction::None);
    _next_ping_ms = milliseconds() + ping_interval_ms;
    _connected    = false;
}

bool TabletGui::fnc_is_connected() {
    uint32_t now = milliseconds();
    if (_starting) {
        _starting      = false;
        _disconnect_ms = now + (disconnect_interval_ms - ping_interval_ms);
        request_status_report();
        return false;
    }
    if (int32_t(now - _disconnect_ms) >= 0) {
        _next_ping_ms  = now + ping_interval_ms;
        _disconnect_ms = now + disconnect_interval_ms;
        return false;
    }
    if (int32_t(now - _next_ping_ms) >= 0) {
        request_status_report();
    }
    return true;
}

void TabletGui::update_rx_time() {
    uint32_t now   = milliseconds();
    _next_ping_ms  = now + ping_interval_ms;
    _disconnect_ms = now + disconnect_interval_ms;
}

void TabletGui::stopAndRecover() {
    sendRealtimeChar('\x18');  // Ctrl-X soft reset
    sendCommand("$G");         // requestModes()
}

void TabletGui::poll() {
    // LCDChannel::init() (and so TabletGui::build(), and so this poll(),
    // via lvglServiceTask starting concurrently with the rest of setup())
    // runs from Console.init(), well before config->load() -- `config`
    // (extern MachineConfig*) is only assigned inside that load. Sending
    // a realtime char (request_status_report()'s '?', among others)
    // before then crashes: Channel::push() executes realtime chars
    // synchronously, straight into report_realtime_status()/get_mpos(),
    // which dereference axis config that doesn't exist yet. Wait for it.
    if (!config) {
        return;
    }
    bool connected = fnc_is_connected();
    if (!connected && _connected) {
        set_disconnected_state();
    }
    _connected = connected;
}

// ============================================================================
// GrblParserCallback
// ============================================================================

void TabletGui::update_state(const GrblState& state) {
    update_rx_time();
    _connected = true;

    bool canClick = true;
    if (!state.stateName.empty()) {
        lv_label_set_text(_state_name, state.stateName.c_str());
        canClick = state.stateName != "Run" && state.stateName != "Hold";
        // Everything below this point that touches _btnStart/_btnStop
        // (set_left_button()/set_right_button(), and setRunControls())
        // is one-time state-entry setup -- gated on the state actually
        // having changed, not run again on every single status report
        // (most states get many while they're the current one). This
        // isn't just wasted work: relabeling a button (lv_label_set_text
        // on _btnStart/_btnStop's child) resizes that label, since
        // unlike make_button()'s own labels these aren't pinned to
        // lv_pct(100) -- and doing that to a button the user has a
        // finger down on, mid-press, was found (via a live debugging
        // session -- LVGL's CLICKED event confirmed to simply never
        // fire) to reliably prevent LVGL's press tracking from ever
        // completing into a click. Hold's own status-report cadence
        // apparently collides with a tap on "Resume" consistently enough
        // that it looked, from the outside, like the whole UI had
        // frozen -- rendering (this same function's other, unconditional
        // updates) kept working the entire time.
        bool stateChanged = state.stateName != _previous_state;
        if (stateChanged) {
            for (auto* dro : _dros) {
                dro->arm(canClick);
            }
            if (state.stateName == "Sleep") {
                set_left_button(nullptr, "", RunAction::None);
                set_right_button(&_theme.red, "Reset", RunAction::StopAndRecover);
            } else if (state.stateName == "Alarm") {
                set_left_button(&_theme.yellow, "Unlock", RunAction::Unlock);
                set_right_button(&_theme.red, "Reset", RunAction::StopAndRecover);
            } else if (state.stateName == "Idle") {
                setRunControls();
            } else if (state.stateName == "Door1") {
                set_left_button(nullptr, "", RunAction::None);
                set_right_button(&_theme.red, "Stop", RunAction::StopAndRecover);
            } else if (state.stateName == "Door0" || state.stateName == "Hold") {
                set_left_button(&_theme.green, "Resume", RunAction::Resume);
                set_right_button(&_theme.red, "Stop", RunAction::StopAndRecover);
            } else if (state.stateName == "Run") {
                set_left_button(nullptr, LV_SYMBOL_PLAY, RunAction::None);
                set_right_button(&_theme.red, LV_SYMBOL_PAUSE, RunAction::Pause);
            } else if (state.stateName == "Home") {
                set_left_button(nullptr, LV_SYMBOL_PLAY, RunAction::None);
                set_right_button(&_theme.red, LV_SYMBOL_STOP, RunAction::StopAndRecover);
            } else if (state.stateName == "Jog") {
                set_left_button(nullptr, LV_SYMBOL_PLAY, RunAction::None);
                set_right_button(&_theme.red, LV_SYMBOL_PAUSE, RunAction::Pause);
            } else if (state.stateName == "Check") {
                set_left_button(nullptr, LV_SYMBOL_PLAY, RunAction::None);
                set_right_button(&_theme.red, LV_SYMBOL_STOP, RunAction::StopAndRecover);
            }
        }
        // Unlike the one-time setup above, the elapsed-time clock
        // legitimately needs updating on every Run report -- it's text
        // only, not a relabel of a clickable button, so it doesn't carry
        // the same press-tracking risk.
        if (state.stateName == "Run" && _previous_state != "Idle") {
            uint32_t elapsed = (milliseconds() - _startTime) / 1000;
            char     buf[16];
            snprintf(buf, sizeof(buf), "%u:%02u", elapsed / 60, elapsed % 60);
            lv_label_set_text(_runtime, buf);
        } else if (state.stateName == "Run" && stateChanged) {
            _startTime = milliseconds();
            _toolpathDisplayer.resetLowestZ();
        }
        // A job is active -- running or paused mid-job -- for exactly
        // these three state names; jogging isn't useful in any of them,
        // so the overrides pane takes the jog grid's place (see
        // showOverrides()'s header comment). Door1 (door open, no job
        // was running) and Home/Jog (not a file job) stay on the jog
        // grid.
        showOverrides(state.stateName == "Run" || state.stateName == "Hold" || state.stateName == "Door0");
        _previous_state = state.stateName;
    }
    updateOverrides(state);

    static std::vector<float> wco(6, 0.0f);
    if (!state.wco.empty()) {
        wco = state.wco;
        wco.resize(6, 0.0f);
    }
    // Feeds the toolpath visualizer's tool marker (see ToolpathDisplayer::
    // moveTool()) -- work position, the same coordinate space the preview
    // itself plots in (both are "as displayed", with WCO/G92 already
    // applied). Whichever of WPos/MPos this report actually carries wins,
    // matching the DRO-update loops below (a real status report normally
    // carries only one of the two, per the $10 status mask).
    bool          haveToolPos = false;
    ToolpathPoint toolPos;
    if (!state.wpos.empty()) {
        for (size_t i = 0; i < state.wpos.size() && i < _dros.size(); i++) {
            _dros[i]->set(std::to_string(state.wpos[i]));
            // This report didn't carry a raw MPos, but WPos + the last
            // known WCO gives the same value (the inverse of the
            // mpos-to-wpos conversion just below).
            float m = state.wpos[i] + (i < wco.size() ? wco[i] : 0.0f);
            _dros[i]->set_mpos(std::to_string(m));
        }
        if (state.wpos.size() >= 2) {
            toolPos     = { state.wpos[0], state.wpos[1], state.wpos.size() > 2 ? state.wpos[2] : 0.0 };
            haveToolPos = true;
        }
    }
    if (!state.mpos.empty()) {
        for (size_t i = 0; i < state.mpos.size() && i < _dros.size(); i++) {
            float w = state.mpos[i] - (i < wco.size() ? wco[i] : 0.0f);
            _dros[i]->set(std::to_string(w));
            _dros[i]->set_mpos(std::to_string(state.mpos[i]));
        }
        if (state.mpos.size() >= 2) {
            toolPos.x   = state.mpos[0] - wco[0];
            toolPos.y   = state.mpos[1] - wco[1];
            toolPos.z   = state.mpos.size() > 2 ? state.mpos[2] - wco[2] : 0.0;
            haveToolPos = true;
        }
    }
    if (haveToolPos) {
        _toolpathDisplayer.moveTool(toolPos);
    }
}

void TabletGui::update_modal(const GrblModal& modal) {
    if (!modal.distance.empty()) {
        lv_obj_t* label = lv_obj_get_child(_distance_mode, 0);
        lv_label_set_text(label, modal.distance.c_str());
        lv_obj_set_style_text_color(label, modal.distance == "G90" ? _theme.fg : _theme.red, 0);
    }
    if (!modal.units.empty()) {
        set_units(modal.units);
    }
    if (!modal.wcs.empty()) {
        set_wcs(modal.wcs);
    }
    if (!modal.tool.empty()) {
        _toolValue = modal.tool;
        lv_label_set_text(_toolValueLabel, _toolValue.c_str());
    }
    if (!modal.spindle.empty()) {
        // The Speed field shows the commanded S setpoint from [GC:...],
        // not the live spindleSpeed feedback in status reports (which
        // reflects the actual running speed, not what was requested,
        // and reads 0 whenever the spindle isn't currently turning).
        _speedValue = modal.spindle;
        lv_label_set_text(_speedValueLabel, _speedValue.c_str());
    }
}

void TabletGui::refresh_files() {
    requestFileList();
}

void TabletGui::handle_soft_reset(const std::string& msg) {
    // The Python original just debug-printed this and dropped it; here
    // it's worth showing, since GrblParser::handle_message() otherwise
    // consumes the whole "Grbl ..." startup banner as a pure control
    // signal (there's no other path back to the message log for it).
    add_message(msg);
}

void TabletGui::handle_hard_reset() {
    set_disconnected_state();
}

void TabletGui::handle_error(const std::string& msg) {
    add_message(msg);
}

void TabletGui::probe_failed(const std::string& msg) {
    add_message(msg);
    _probePending = 0;  // A failed probe ends the whole sequence
    if (_probeResultLabel) {
        lv_label_set_text(_probeResultLabel, ("FAILED\n" + msg).c_str());
        lv_obj_set_style_bg_color(_probeIndicator, _theme.red, 0);
    }
}

// mpos is machine position for every configured axis (see
// GrblParser::grbl_get_probe_result()'s own comment on units following
// whatever $13 has FluidNC set to report in). Edge shows only
// _lastProbedAxis (set by executeProbe()), same as FluidTouch's own
// single-axis result display; Bore collects every touch -- see
// boreProbeResult().
void TabletGui::probe_succeeded(const std::vector<float>& mpos) {
    if (!_probeResultLabel) {
        return;
    }
    if (_lastProbedAxis == '\0' && !_probeTouchTags.empty()) {
        boreProbeResult(mpos);
        return;
    }
    if (_probePending > 0) {
        _probePending--;
    }
    int axisIdx = -1;
    switch (_lastProbedAxis) {
        case 'X':
            axisIdx = 0;
            break;
        case 'Y':
            axisIdx = 1;
            break;
        case 'Z':
            axisIdx = 2;
            break;
        default:
            break;
    }
    // With the slow probe on, the fast touch comes first
    const char* heading = _probePending > 0 ? "Fast probe touched" : "SUCCESS";
    char        result[64];
    if (axisIdx >= 0 && axisIdx < (int)mpos.size()) {
        snprintf(result, sizeof(result), "%s\n%c: %.3f", heading, _lastProbedAxis, mpos[axisIdx]);
    } else {
        snprintf(result, sizeof(result), "%s", heading);
    }
    lv_label_set_text(_probeResultLabel, result);
    lv_obj_set_style_bg_color(_probeIndicator, _probePending > 0 ? _theme.gray : _theme.green, 0);
}

void TabletGui::handle_json(const std::string& msg) {
    _json.parse_line(msg);
}

// ============================================================================
// Line input (LCDChannel::write() -> here)
// ============================================================================

bool TabletGui::handleLine(const std::string& line) {
    if (line.empty()) {
        return true;
    }
    bool handled = _grbl.handle_message(line);
    // GrblParser's probing flag is cleared by each probe report; keep it
    // armed while a multi-touch sequence still expects more (see
    // _probePending)
    if (_probePending > 0) {
        _grbl.begin_probing();
    }
    if (handled) {
        return true;
    }
    add_message(line);
    return false;
}

// ============================================================================
// build() -- ported from gui.py's module-level widget construction
// ============================================================================

void TabletGui::build(lv_obj_t* screen) {
    _theme  = makeDarkTheme();
    _screen = screen;

    lv_obj_set_scrollbar_mode(screen, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_style_bg_opa(screen, 0, 0);

    int y = 0;
    y     = buildRunBar(screen, y);
    y     = buildDroBar(screen, y);
    // buildMdi() sizes its panel to sit between here (below the DRO bar)
    // and _messagesDockY (below), so the messages pane stays visible
    // underneath it -- a command's output can be watched without
    // closing the pane.
    _droBottomY = y;
    y           = buildJogBar(screen, y);
    buildOverlay(screen);
    y = buildFiles(screen, y);
    y = buildToolpath(screen, y);
    y = buildMessages(screen, y);
    buildSpindle(screen);
    buildMdi(screen);
    buildProbe(screen);
    buildNumpad(screen);
    finishStartup(screen);
}

int TabletGui::buildRunBar(lv_obj_t* screen, int y) {
    _run_area = make_area(screen, 0, y, WIDTH, kRunBarH, _theme.run_bg);

    _btnStart = basic_button(_run_area, 238, 11, 160, 50, _f28);
    lv_obj_set_style_bg_color(_btnStart, _theme.disabled_bg, 0);
    lv_obj_remove_flag(_btnStart, LV_OBJ_FLAG_CLICKABLE);
    interior_text(_btnStart, "");
    lv_obj_add_event_cb(_btnStart, &TabletGui::onGoClick, LV_EVENT_CLICKED, this);

    _btnStop = basic_button(_run_area, 406, 11, 160, 50, _f28);
    lv_obj_set_style_bg_color(_btnStop, _theme.disabled_bg, 0);
    lv_obj_remove_flag(_btnStop, LV_OBJ_FLAG_CLICKABLE);
    interior_text(_btnStop, "");
    lv_obj_add_event_cb(_btnStop, &TabletGui::onStopClick, LV_EVENT_CLICKED, this);

    set_left_button(nullptr, LV_SYMBOL_PLAY, RunAction::None);
    set_right_button(nullptr, LV_SYMBOL_STOP, RunAction::None);

    _ddmenu = make_dropdown(_run_area, 681, 11, 111, 50, "Home\nUnlock\nReset\nProbe\nSpindle\nMDI", _f28, false);
    lv_dropdown_set_text(_ddmenu, "Menu");
    lv_obj_add_event_cb(_ddmenu, &TabletGui::onMenuChanged, LV_EVENT_VALUE_CHANGED, this);

    _state_name = make_label(_run_area, 10, 10, 220, 50, "N/C", _f28);
    _runtime    = make_label(_run_area, 579, 10, 92, 50, "0:00", _f28);

    return y + kRunBarH;
}

namespace {
    // Number of axes this UI shows (DRO boxes in buildDroBar(), the Axis
    // dropdown in buildMdi()'s system-parameter overlay, etc.) and their
    // letters -- fixed for now rather than gotten from the actual
    // machine (TabletGui only talks to the rest of FluidNC over Channel
    // messages -- it has no C++-level access to the real, configured
    // axis count/order), pending a different, more general way of
    // handling this dynamically that's planned for later.
    constexpr int        kNumAxis     = 4;
    constexpr const char* kAxisLetters = "XYZABCUVW";  // kNumAxis is currently 4, but sized here for all 9 once that's supported
}

int TabletGui::buildDroBar(lv_obj_t* screen, int y) {
    // Taller than the original 65 to fit the MPos line DRO now shows
    // below its WPos box -- see DRO's constructor.
    static constexpr int dro_bar_h = 100;
    _dro_area                      = make_area(screen, 0, y, WIDTH, dro_bar_h, _theme.dro_bg);

    _units = make_button("mm", _dro_area, 7, 53, 72, 42, _f28, &TabletGui::onToggleUnits);

    _wcs = make_dropdown(_dro_area, 7, 6, 72, 45, "G54\nG55\nG56\nG57\nG58\nG59", _f28, false);
    lv_obj_add_event_cb(_wcs, &TabletGui::onWcsChanged, LV_EVENT_VALUE_CHANGED, this);

    int dro_top    = 10;
    int dro_height = 45;
    int dro_width  = 140;
    int dro_start  = 96;

    int dro_pitch = (WIDTH - dro_start) / kNumAxis;

    for (int a = 0; a < kNumAxis; a++) {
        _dros.push_back(new DRO(*this, _dro_area, kAxisLetters[a], dro_start, dro_top, dro_width, dro_height));
        dro_start += dro_pitch;
    }

    return y + dro_bar_h;
}

#if 0
    // ---- Zeroing row (zeroing_h is 0 in the Python original -- kept for
    // fidelity, it's an invisible/collapsed row) ----
    static constexpr int zeroing_y     = 0;
    static constexpr int zeroing_h     = 0;
    lv_obj_t*            zeroing_area  = make_area(_jog_bar, 0, zeroing_y, WIDTH, zeroing_h, _theme.zeroing_bg);
    static const int32_t zeroingCols[] = { 84, 78, 80, 78, 80, 78, 80, 72, 72, LV_GRID_TEMPLATE_LAST };
    static const int32_t zeroingRows[] = { 45, LV_GRID_TEMPLATE_LAST };
    lv_obj_set_grid_dsc_array(zeroing_area, zeroingCols, zeroingRows);
    lv_obj_set_style_pad_all(zeroing_area, 3, 0);
    make_grid_button("X=0", zeroing_area, 1, 0, &TabletGui::onZeroButton);
    make_grid_button(">X0", zeroing_area, 2, 0, &TabletGui::onZeroButton);
    make_grid_button("Y=0", zeroing_area, 3, 0, &TabletGui::onZeroButton);
    make_grid_button(">Y0", zeroing_area, 4, 0, &TabletGui::onZeroButton);
    make_grid_button("Z=0", zeroing_area, 5, 0, &TabletGui::onZeroButton);
    make_grid_button(">Z0", zeroing_area, 6, 0, &TabletGui::onZeroButton);
    make_grid_button("A=0", zeroing_area, 7, 0, &TabletGui::onZeroButton);
    make_grid_button(">A0", zeroing_area, 8, 0, &TabletGui::onZeroButton);

    // homing_area is entirely commented out in the Python original --
    // not ported (see the file header comment). homing_h is 0.
    static constexpr int homing_y = zeroing_y + zeroing_h;
    static constexpr int homing_h = 0;
#endif

int TabletGui::buildJogBar(lv_obj_t* screen, int y) {
    static constexpr int jog_bar_h = 172;

    auto jog_grid = make_area(screen, 0, y, WIDTH, jog_bar_h, _theme.jog_bg);
    _jogArea      = jog_grid;

    static const int32_t jog_w      = 88;  // was 118
    static const int32_t selector_w = 110;
    static const int32_t distance_w = 60;
    static const int32_t jogCols[]  = { jog_w,      jog_w,      jog_w,      jog_w,      selector_w,
                                        distance_w, distance_w, distance_w, distance_w, LV_GRID_TEMPLATE_LAST };
    static const int32_t jog_h      = 53;
    static const int32_t jogRows[]  = { jog_h, jog_h, jog_h, LV_GRID_TEMPLATE_LAST };
    lv_obj_set_grid_dsc_array(jog_grid, jogCols, jogRows);
    lv_obj_set_style_pad_all(jog_grid, 3, 0);
    lv_obj_set_style_pad_row(jog_grid, 4, 0);
    lv_obj_set_style_border_width(jog_grid, 0, 0);

    make_grid_button("Y+", jog_grid, 1, 0, &TabletGui::onJogButton);
    make_grid_button("Z+", jog_grid, 3, 0, &TabletGui::onJogButton);
    make_grid_button("X-", jog_grid, 0, 1, &TabletGui::onJogButton);
    make_grid_button("X+", jog_grid, 2, 1, &TabletGui::onJogButton);
    make_grid_button("Y-", jog_grid, 1, 2, &TabletGui::onJogButton);
    make_grid_button("Z-", jog_grid, 3, 2, &TabletGui::onJogButton);

    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 4; j++) {
            lv_obj_t* btn = make_grid_button(jog_increments[i][j + 1], jog_grid, j + 5, i, &TabletGui::onIncButton);
            lv_obj_set_style_text_font(lv_obj_get_child(btn, 0), _f24, 0);
            _jog_buttons[i][j] = btn;
        }
    }

    _distance_mode = make_grid_button("G90", jog_grid, 0, 2);

    //    make_grid_button(LV_SYMBOL_HOME, jog_grid, 1, 1, &TabletGui::onHomeAll);

    _jog_distance = make_dropdown(jog_grid, 394, 69, 110, 44, mm_options, _f24, true);
    lv_dropdown_set_dir(_jog_distance, LV_DIR_RIGHT);
    lv_obj_set_grid_cell(_jog_distance, LV_GRID_ALIGN_STRETCH, 4, 1, LV_GRID_ALIGN_STRETCH, 1, 1);

    // Same rectangle as jog_grid -- showOverrides() toggles which of the
    // two is actually visible rather than giving this its own space;
    // see the header comment on _overridesArea.
    buildOverrides(screen, y, jog_bar_h);

    return y + jog_bar_h;
}

namespace {
    // Mirrors Config.h's FeedOverride/SpindleSpeedOverride namespaces
    // (identical values for both) -- duplicated locally rather than
    // included, since TabletGui only talks to the rest of FluidNC over
    // Channel messages (see kNumAxis's own comment for the same
    // reasoning). Used by applyProvisionalOverride() to guess the new
    // percentage a realtime override character will produce, the same
    // way the firmware itself computes it.
    constexpr int kOvrDefault     = 100;
    constexpr int kOvrMin         = 10;
    constexpr int kOvrMax         = 200;
    constexpr int kOvrCoarseStep  = 10;
    constexpr int kOvrFineStep    = 1;
}

lv_obj_t* TabletGui::make_override_button(lv_obj_t* parent, int x, int y, int w, int h, const std::string& text, Cmd cmd) {
    lv_obj_t* label = make_button(text, parent, x, y, w, h, _f20, &TabletGui::onOverrideClick);
    lv_obj_t* btn   = lv_obj_get_parent(label);
    lv_obj_set_user_data(btn, (void*)(uintptr_t)cmd);
    return btn;
}

void TabletGui::onOverrideClick(lv_event_t* e) {
    auto*     self = static_cast<TabletGui*>(lv_event_get_user_data(e));
    lv_obj_t* obj  = lv_event_get_target_obj(e);
    Cmd       cmd  = (Cmd)(uintptr_t)lv_obj_get_user_data(obj);
    self->sendRealtimeChar((char)cmd);

    // See _feedOvrProvisional's declaration -- show a guessed new value
    // immediately rather than waiting for the next "Ov:"-carrying status
    // report, which can lag well behind this realtime char.
    switch (cmd) {
        case Cmd::FeedOvrCoarsePlus:
            self->applyProvisionalOverride(true, false, kOvrCoarseStep);
            break;
        case Cmd::FeedOvrCoarseMinus:
            self->applyProvisionalOverride(true, false, -kOvrCoarseStep);
            break;
        case Cmd::FeedOvrFinePlus:
            self->applyProvisionalOverride(true, false, kOvrFineStep);
            break;
        case Cmd::FeedOvrFineMinus:
            self->applyProvisionalOverride(true, false, -kOvrFineStep);
            break;
        case Cmd::FeedOvrReset:
            self->applyProvisionalOverride(true, true, 0);
            break;
        case Cmd::SpindleOvrCoarsePlus:
            self->applyProvisionalOverride(false, false, kOvrCoarseStep);
            break;
        case Cmd::SpindleOvrCoarseMinus:
            self->applyProvisionalOverride(false, false, -kOvrCoarseStep);
            break;
        case Cmd::SpindleOvrFinePlus:
            self->applyProvisionalOverride(false, false, kOvrFineStep);
            break;
        case Cmd::SpindleOvrFineMinus:
            self->applyProvisionalOverride(false, false, -kOvrFineStep);
            break;
        case Cmd::SpindleOvrReset:
            self->applyProvisionalOverride(false, true, 0);
            break;
        default:
            break;
    }
}

// See _feedOvrProvisional's declaration. Computes the new guessed
// percentage (from whatever guess is already pending, or else the last
// confirmed value), shows it immediately, and styles it (yellow, same
// as the theme's other "needs attention" uses) to mark it as not yet
// confirmed -- updateOverrides() restores the normal color the moment a
// real value arrives.
void TabletGui::applyProvisionalOverride(bool isFeed, bool isReset, int delta) {
    int&      provisional = isFeed ? _feedOvrProvisional : _spindleOvrProvisional;
    int       confirmed   = isFeed ? _feedOvrConfirmed : _spindleOvrConfirmed;
    lv_obj_t* label       = isFeed ? _feedOvrLabel : _spindleOvrLabel;

    int base = provisional >= 0 ? provisional : confirmed;
    provisional = isReset ? kOvrDefault : std::clamp(base + delta, kOvrMin, kOvrMax);

    char buf[16];
    snprintf(buf, sizeof(buf), "%d%%", provisional);
    lv_label_set_text(label, buf);
    lv_obj_set_style_text_color(label, _theme.yellow, 0);
}

void TabletGui::buildOverrides(lv_obj_t* screen, int y, int h) {
    _overridesArea = make_area(screen, 0, y, WIDTH, h, _theme.jog_bg);

    static constexpr int row_h   = 80;
    static constexpr int label_w = 90;
    static constexpr int value_w = 130;
    static constexpr int btn_w   = 100;
    static constexpr int btn_gap = 8;
    static constexpr int btn_x0  = 8 + label_w + 4 + value_w + 8;

    // Row 1: feed rate/override -- "--"/"-" decrease by 10%/1%, the
    // middle button shows the current override percentage and resets it
    // to 100% when tapped, "+"/"++" increase by 1%/10%. Same five-button
    // shape as tablet.js's ovr-controls.
    make_label(_overridesArea, 8, 4, label_w, row_h, "Feed", _f24);
    _feedValueLabel = make_label(_overridesArea, 8 + label_w + 4, 4, value_w, row_h, "0", _f24);
    make_override_button(_overridesArea, btn_x0 + 0 * (btn_w + btn_gap), 4, btn_w, row_h, "--", Cmd::FeedOvrCoarseMinus);
    make_override_button(_overridesArea, btn_x0 + 1 * (btn_w + btn_gap), 4, btn_w, row_h, "-", Cmd::FeedOvrFineMinus);
    // make_override_button() returns the button, not its label -- fetch
    // the label child (same idiom as _distance_mode's own text updates
    // in update_modal()) since lv_label_set_text() needs the label
    // object itself, not the button wrapping it.
    _feedOvrLabel = lv_obj_get_child(
        make_override_button(_overridesArea, btn_x0 + 2 * (btn_w + btn_gap), 4, btn_w, row_h, "100%", Cmd::FeedOvrReset), 0);
    make_override_button(_overridesArea, btn_x0 + 3 * (btn_w + btn_gap), 4, btn_w, row_h, "+", Cmd::FeedOvrFinePlus);
    make_override_button(_overridesArea, btn_x0 + 4 * (btn_w + btn_gap), 4, btn_w, row_h, "++", Cmd::FeedOvrCoarsePlus);

    // Row 2: spindle speed/override, same shape as row 1. Spindle
    // direction (CW/CCW/Off) is folded into the value label's text
    // rather than given its own column -- tablet.js shows it separately,
    // but this panel is tighter on width than the web layout.
    int row2_y = 4 + row_h + 4;
    make_label(_overridesArea, 8, row2_y, label_w, row_h, "Spindle", _f24);
    _spindleValueLabel = make_label(_overridesArea, 8 + label_w + 4, row2_y, value_w, row_h, "0", _f24);
    make_override_button(_overridesArea, btn_x0 + 0 * (btn_w + btn_gap), row2_y, btn_w, row_h, "--", Cmd::SpindleOvrCoarseMinus);
    make_override_button(_overridesArea, btn_x0 + 1 * (btn_w + btn_gap), row2_y, btn_w, row_h, "-", Cmd::SpindleOvrFineMinus);
    _spindleOvrLabel = lv_obj_get_child(
        make_override_button(_overridesArea, btn_x0 + 2 * (btn_w + btn_gap), row2_y, btn_w, row_h, "100%", Cmd::SpindleOvrReset), 0);
    make_override_button(_overridesArea, btn_x0 + 3 * (btn_w + btn_gap), row2_y, btn_w, row_h, "+", Cmd::SpindleOvrFinePlus);
    make_override_button(_overridesArea, btn_x0 + 4 * (btn_w + btn_gap), row2_y, btn_w, row_h, "++", Cmd::SpindleOvrCoarsePlus);

    lv_obj_add_flag(_overridesArea, LV_OBJ_FLAG_HIDDEN);
}

void TabletGui::showOverrides(bool show) {
    if (show == _overridesShown) {
        return;
    }
    _overridesShown = show;
    set_flag(_jogArea, LV_OBJ_FLAG_HIDDEN, show);
    set_flag(_overridesArea, LV_OBJ_FLAG_HIDDEN, !show);
}

void TabletGui::updateOverrides(const GrblState& state) {
    char buf[32];
    // grbl_parse_status() only sets feedrate/spindleSpeed together, from
    // the same "FS:" status field -- unlike spindleSpeed, feedrate isn't
    // wrapped in optional<>, so spindleSpeed's presence is what tells us
    // whether this particular report actually carried an FS field (most
    // don't -- it's not sent on every status report) rather than
    // feedrate just being its unset-default 0.
    if (state.spindleSpeed) {
        snprintf(buf, sizeof(buf), "%d", (int)lroundf(state.feedrate));
        lv_label_set_text(_feedValueLabel, buf);

        const char* dir = "";
        if (state.spindleDirection) {
            if (*state.spindleDirection == "M3") {
                dir = " CW";
            } else if (*state.spindleDirection == "M4") {
                dir = " CCW";
            }
        }
        snprintf(buf, sizeof(buf), "%d%s", *state.spindleSpeed, dir);
        lv_label_set_text(_spindleValueLabel, buf);
    }

    if (state.ovr) {
        // The firmware keeps reporting the pre-change percentage in
        // "Ov:" until the override actually takes effect on a later
        // planned segment, which can lag well behind the realtime char
        // that requested it -- so a guess onOverrideClick() is showing
        // (see _feedOvrProvisional's declaration) shouldn't be
        // overwritten by a report that's still just the old value.
        // `confirmed` isn't touched while a guess is pending (see
        // applyProvisionalOverride()), so it's still the pre-click
        // baseline -- as long as this report still matches that
        // baseline, it's stale; once it reports anything else, the
        // change has actually landed (whatever the real new value turns
        // out to be, which should normally match the guess exactly,
        // since the step sizes/clamp mirror the firmware's own). A
        // fixed tolerance instead (e.g. "within 1%") can't tell a fine
        // (1%) step's stale value apart from its already-applied one --
        // they're only 1% apart to begin with.
        auto acceptOverride = [&](int real, int& confirmed, int& provisional, lv_obj_t* label) {
            if (provisional >= 0 && real == confirmed) {
                return;
            }
            confirmed   = real;
            provisional = -1;
            char b[16];
            snprintf(b, sizeof(b), "%d%%", real);
            lv_label_set_text(label, b);
            lv_obj_set_style_text_color(label, _theme.fg, 0);
        };
        acceptOverride(state.ovr->feed, _feedOvrConfirmed, _feedOvrProvisional, _feedOvrLabel);
        acceptOverride(state.ovr->spindle, _spindleOvrConfirmed, _spindleOvrProvisional, _spindleOvrLabel);
    }
}

void TabletGui::buildOverlay(lv_obj_t* screen) {
    _overlay = lv_obj_create(screen);
    lv_obj_set_pos(_overlay, 0, 0);
    lv_obj_set_size(_overlay, WIDTH, lv_obj_get_height(screen));
    lv_obj_set_style_bg_opa(_overlay, 0, 0);
    lv_obj_set_style_border_width(_overlay, 0, 0);
    // lv_obj_create() picks up the active theme's default padding, which
    // would offset a child positioned via lv_obj_set_pos() by
    // pad_left/pad_top -- left _filesPanel/_messagesPanel's left margin
    // bigger than their right, since their width is computed from the
    // fixed WIDTH, not adjusted for that offset. make_area() (used for
    // the panels themselves) already zeroes this; this bare
    // lv_obj_create() needs it explicitly too.
    lv_obj_set_style_pad_all(_overlay, 0, 0);
    lv_obj_set_scrollbar_mode(_overlay, LV_SCROLLBAR_MODE_OFF);
    // lv_obj_create() is scrollable (i.e. draggable) by default; this is
    // a fixed backdrop, not something a touch-drag should be able to pan.
    lv_obj_remove_flag(_overlay, LV_OBJ_FLAG_SCROLLABLE);
    // lv_obj_create() is also clickable by default, which would make this
    // full-screen (if transparent) backdrop swallow touches everywhere,
    // including over the run bar's Start/Stop/menu -- nothing dismisses
    // either popup by tapping the backdrop (only their own shrink buttons
    // do), so it doesn't need to intercept clicks at all.
    lv_obj_remove_flag(_overlay, LV_OBJ_FLAG_CLICKABLE);
    // Stays visible always -- _filesPanel/_messagesPanel each carry their
    // own HIDDEN flag instead (see expandFiles()/expandMessages()), since
    // this overlay is shared by both and hiding it would hide both panels
    // at once.
}

int TabletGui::buildFiles(lv_obj_t* screen, int y) {
    // ---- Files / GCode preview (files_overlay) ----
    static constexpr int files_bar_h = 380;
    _files_bar                       = make_area(screen, 0, y, WIDTH, files_bar_h, _theme.files_bg);

    // Filesystem selector, above the "Files in ..." stripe. Reparented
    // into _filesPanel's own top strip on expand (see expandFiles()) --
    // switching filesystems should stay available there too, not just
    // in the docked view.
    _fsSdBtn = lv_obj_get_parent(make_button("/sd", _files_bar, 4, 4, kFsBtnW, kFsRowH - 8, _f20, &TabletGui::onFsSdClick));
    _fsLocalfsBtn =
        lv_obj_get_parent(make_button("/localfs", _files_bar, kFsBtnW + 8, 4, kFsBtnW, kFsRowH - 8, _f20, &TabletGui::onFsLocalfsClick));
    _fsMacrosBtn = lv_obj_get_parent(
        make_button("/macros", _files_bar, 2 * (kFsBtnW + 4) + 4, 4, kFsBtnW, kFsRowH - 8, _f20, &TabletGui::onFsMacrosClick));
    updateFsButtons();

    // GCode-filtered ($Files/ListGCode=, the default) vs every file
    // ($SD/ListJSON=, see requestFileList()) -- flush right (an 8px gap
    // before _filesExpandBtn, built below) rather than tacked on right
    // after /macros, so it reads as its own control, not a fourth fs
    // choice. Reparented alongside the fs selector on expand/shrink (see
    // expandFiles()/shrinkFiles()), each keeping its own row's own
    // right-aligned position since the expanded panel's width (and its
    // own top-right shrink button) differ from the docked bar's.
    int dockedFilterX = (WIDTH - kFsRowH + 4) - kFilterGroupGap - kFilterGroupW;
    _filterAllBtn =
        lv_obj_get_parent(make_button("All", _files_bar, dockedFilterX, 4, kFilterAllBtnW, kFsRowH - 8, _f20, &TabletGui::onFilterAllClick));
    _filterGcodeBtn = lv_obj_get_parent(make_button(
        "GCode", _files_bar, dockedFilterX + kFilterAllBtnW + 4, 4, kFilterGcodeBtnW, kFsRowH - 8, _f20, &TabletGui::onFilterGcodeClick));
    updateFilterButtons();

    int table_y = kFsRowH;
    int table_h = files_bar_h - kFsRowH;
    _filesDockH = table_h;

    static constexpr int gcode_x = WIDTH / 2;
    static constexpr int gcode_w = WIDTH - gcode_x;

    _filestable = lv_table_create(_files_bar);
    lv_obj_set_pos(_filestable, 0, table_y);
    lv_obj_set_size(_filestable, WIDTH / 2, table_h);
    lv_table_set_column_width(_filestable, 0, 42);
    lv_table_set_column_width(_filestable, 1, 230);
    lv_table_set_column_width(_filestable, 2, 130);
    lv_table_set_column_count(_filestable, 3);
    lv_obj_set_style_pad_left(_filestable, 3, LV_PART_ITEMS);
    lv_obj_set_style_pad_right(_filestable, 8, LV_PART_ITEMS);
    lv_obj_set_style_pad_top(_filestable, 4, LV_PART_ITEMS);
    lv_obj_set_style_pad_bottom(_filestable, 0, LV_PART_ITEMS);
    lv_obj_set_style_text_font(_filestable, _f28, LV_PART_ITEMS);
    lv_obj_set_style_text_color(_filestable, _theme.fg, LV_PART_ITEMS);
    lv_obj_set_style_bg_color(_filestable, _theme.bg, 0);
    lv_obj_set_style_bg_color(_filestable, _theme.bg, LV_PART_ITEMS);
    lv_table_set_cell_ctrl(_filestable, 0, 0, LV_TABLE_CELL_CTRL_MERGE_RIGHT);
    lv_obj_add_event_cb(_filestable, &TabletGui::onFilesTableChanged, LV_EVENT_VALUE_CHANGED, this);
    lv_table_set_cell_value(_filestable, 0, 0, ("Files in " + _dirName).c_str());

    _gcode = lv_table_create(_files_bar);
    lv_obj_set_pos(_gcode, gcode_x, table_y);
    lv_obj_set_size(_gcode, gcode_w, table_h);
    lv_table_set_column_count(_gcode, 2);
    lv_table_set_column_width(_gcode, 0, 80);
    lv_table_set_column_width(_gcode, 1, gcode_w - 80);
    lv_obj_set_style_bg_color(_gcode, _theme.bg, 0);
    lv_obj_set_style_bg_color(_gcode, _theme.bg, LV_PART_ITEMS);
    lv_obj_set_style_pad_top(_gcode, 0, LV_PART_ITEMS);
    lv_obj_set_style_pad_left(_gcode, 3, LV_PART_ITEMS);
    lv_obj_set_style_pad_right(_gcode, 3, LV_PART_ITEMS);
    lv_obj_set_style_pad_bottom(_gcode, 0, LV_PART_ITEMS);
    lv_obj_set_style_text_font(_gcode, _f20, LV_PART_ITEMS);
    lv_obj_set_style_text_color(_gcode, _theme.fg, LV_PART_ITEMS);
    lv_table_set_cell_value(_gcode, 0, 0, "GCode");
    lv_table_set_cell_value(_gcode, 0, 1, "Preview");
    // Lets onGcodeCellDraw() paint a failed sub-file reference's line red
    // -- see highlightGcodeLine().
    lv_obj_add_flag(_gcode, LV_OBJ_FLAG_SEND_DRAW_TASK_EVENTS);
    lv_obj_add_event_cb(_gcode, &TabletGui::onGcodeCellDraw, LV_EVENT_DRAW_TASK_ADDED, this);

    // Pops the docked bar out to a much bigger overlay -- same pattern as
    // the messages pane (see its header comment).
    // Same strip as the filesystem selector buttons above.
    _filesExpandBtn = lv_obj_get_parent(
        make_button(LV_SYMBOL_UP, _files_bar, WIDTH - kFsRowH + 4, 4, kFsRowH - 8, kFsRowH - 8, _f20, &TabletGui::onFilesExpandClick));
    lv_obj_move_foreground(_filesExpandBtn);

    static constexpr int panel_margin     = 2;
    static constexpr int panel_top_margin = kRunBarH + 6;
    int                  panel_w          = WIDTH - panel_margin * 2;
    int                  panel_h          = lv_obj_get_height(screen) - panel_top_margin - panel_margin;
    _filesPanel                           = make_area(_overlay, panel_margin, panel_top_margin, panel_w, panel_h, _theme.numpad_bg);
    lv_obj_remove_flag(_filesPanel, LV_OBJ_FLAG_SCROLLABLE);

    // Backs the fs-selector/shrink-button row with the same color as the
    // docked strip's own backdrop (_files_bar, below), rather than
    // leaving it on the panel's numpad-popup background -- keeps the
    // buttons looking the same whether docked or expanded.
    make_area(_filesPanel, 0, 0, panel_w, kExpandTopRowH, _theme.files_bg);

    _filesShrinkBtn = lv_obj_get_parent(make_button(
        LV_SYMBOL_DOWN, _filesPanel, panel_w - kMessagesBtnSize - 8, 8, kMessagesBtnSize, kMessagesBtnSize, _f24, &TabletGui::onFilesShrinkClick));

    lv_obj_add_flag(_filesPanel, LV_OBJ_FLAG_HIDDEN);

    return y + files_bar_h;
}

// See the header comment on collapseExpandedPanels(): _filesPanel,
// _messagesPanel, _spindlePanel, and _mdiPanel are mutually exclusive,
// so each hides whichever of the other three happens to be showing
// before showing itself.
void TabletGui::collapseExpandedPanels() {
    if (!lv_obj_has_flag(_filesPanel, LV_OBJ_FLAG_HIDDEN)) {
        shrinkFiles();
    }
    if (!lv_obj_has_flag(_messagesPanel, LV_OBJ_FLAG_HIDDEN)) {
        shrinkMessages();
    }
    if (!lv_obj_has_flag(_spindlePanel, LV_OBJ_FLAG_HIDDEN)) {
        hideSpindlePane();
    }
    if (!lv_obj_has_flag(_mdiPanel, LV_OBJ_FLAG_HIDDEN)) {
        hideMdiPane();
    }
    if (!lv_obj_has_flag(_probePanel, LV_OBJ_FLAG_HIDDEN)) {
        hideProbePane();
    }
}

void TabletGui::expandFiles() {
    collapseExpandedPanels();
    int panel_w = lv_obj_get_width(_filesPanel);
    int panel_h = lv_obj_get_height(_filesPanel);
    int gcode_x = panel_w / 2;
    int table_h = panel_h - kExpandTopRowH;

    lv_obj_set_parent(_filestable, _filesPanel);
    lv_obj_set_pos(_filestable, 0, kExpandTopRowH);
    lv_obj_set_size(_filestable, gcode_x, table_h);

    lv_obj_set_parent(_gcode, _filesPanel);
    lv_obj_set_pos(_gcode, gcode_x, kExpandTopRowH);
    lv_obj_set_size(_gcode, panel_w - gcode_x, table_h);

    // Filesystem switching should stay available while expanded -- same
    // top strip as _filesShrinkBtn, on its left.
    lv_obj_set_parent(_fsSdBtn, _filesPanel);
    lv_obj_set_pos(_fsSdBtn, 8, 8);
    lv_obj_set_parent(_fsLocalfsBtn, _filesPanel);
    lv_obj_set_pos(_fsLocalfsBtn, kFsBtnW + 12, 8);
    lv_obj_set_parent(_fsMacrosBtn, _filesPanel);
    lv_obj_set_pos(_fsMacrosBtn, 2 * (kFsBtnW + 4) + 8, 8);
    // Flush right against _filesShrinkBtn (built below, top-right of this
    // same strip), same reasoning as buildFiles()'s docked position.
    int expandedFilterX = (panel_w - kMessagesBtnSize - 8) - kFilterGroupGap - kFilterGroupW;
    lv_obj_set_parent(_filterAllBtn, _filesPanel);
    lv_obj_set_pos(_filterAllBtn, expandedFilterX, 8);
    lv_obj_set_parent(_filterGcodeBtn, _filesPanel);
    lv_obj_set_pos(_filterGcodeBtn, expandedFilterX + kFilterAllBtnW + 4, 8);

    set_flag(_filesExpandBtn, LV_OBJ_FLAG_HIDDEN, true);
    lv_obj_remove_flag(_filesPanel, LV_OBJ_FLAG_HIDDEN);
    // _overlay is built (in buildOverlay()) before the toolpath canvas,
    // a later (and thus, by default z-order, drawn on top) sibling --
    // raise it explicitly on every show rather than relying on build
    // order, so the toolpath doesn't show through its lower portion.
    // Also raise _filesPanel within _overlay, in case _messagesPanel
    // (its sibling) was expanded more recently.
    lv_obj_move_foreground(_overlay);
    lv_obj_move_foreground(_filesPanel);
}

void TabletGui::shrinkFiles() {
    static constexpr int gcode_x = WIDTH / 2;
    static constexpr int gcode_w = WIDTH - gcode_x;

    lv_obj_set_parent(_filestable, _files_bar);
    lv_obj_set_pos(_filestable, 0, kFsRowH);
    lv_obj_set_size(_filestable, gcode_x, _filesDockH);

    lv_obj_set_parent(_gcode, _files_bar);
    lv_obj_set_pos(_gcode, gcode_x, kFsRowH);
    lv_obj_set_size(_gcode, gcode_w, _filesDockH);

    lv_obj_set_parent(_fsSdBtn, _files_bar);
    lv_obj_set_pos(_fsSdBtn, 4, 4);
    lv_obj_set_parent(_fsLocalfsBtn, _files_bar);
    lv_obj_set_pos(_fsLocalfsBtn, kFsBtnW + 8, 4);
    lv_obj_set_parent(_fsMacrosBtn, _files_bar);
    lv_obj_set_pos(_fsMacrosBtn, 2 * (kFsBtnW + 4) + 4, 4);
    // Flush right against _filesExpandBtn, matching buildFiles()'s
    // initial docked position (this is that same position, restored).
    int dockedFilterX = (WIDTH - kFsRowH + 4) - kFilterGroupGap - kFilterGroupW;
    lv_obj_set_parent(_filterAllBtn, _files_bar);
    lv_obj_set_pos(_filterAllBtn, dockedFilterX, 4);
    lv_obj_set_parent(_filterGcodeBtn, _files_bar);
    lv_obj_set_pos(_filterGcodeBtn, dockedFilterX + kFilterAllBtnW + 4, 4);

    set_flag(_filesExpandBtn, LV_OBJ_FLAG_HIDDEN, false);
    // See shrinkMessages()'s comment: lv_obj_set_parent() draws the
    // reparented object on top of its new parent's other children,
    // which would otherwise cover _filesExpandBtn again.
    lv_obj_move_foreground(_filesExpandBtn);
    lv_obj_add_flag(_filesPanel, LV_OBJ_FLAG_HIDDEN);
}

void TabletGui::onFilesExpandClick(lv_event_t* e) {
    static_cast<TabletGui*>(lv_event_get_user_data(e))->expandFiles();
}

void TabletGui::onFilesShrinkClick(lv_event_t* e) {
    static_cast<TabletGui*>(lv_event_get_user_data(e))->shrinkFiles();
}

int TabletGui::buildToolpath(lv_obj_t* screen, int y) {
    static constexpr int toolpath_bar_h = 450;
    _toolpathDisplayer.build(screen, 0, y, WIDTH, toolpath_bar_h);
    return y + toolpath_bar_h;
}

int TabletGui::buildMessages(lv_obj_t* screen, int y) {
    // Takes whatever's left below everything else built so far.
    int message_bar_h = lv_obj_get_height(screen) - y;
    _messages         = make_message_box(screen, "Messages", 0, y, WIDTH, message_bar_h, _f18);
    _messagesDockY    = y;
    _messagesDockH    = message_bar_h;

    // Pops the docked bar out to a much bigger overlay -- see the header
    // comment on _overlay.
    _messagesExpandBtn = lv_obj_get_parent(make_button(
        LV_SYMBOL_UP, screen, WIDTH - kMessagesBtnSize - 4, y + 4, kMessagesBtnSize, kMessagesBtnSize, _f24, &TabletGui::onMessagesExpandClick));
    lv_obj_move_foreground(_messagesExpandBtn);

    // Expanded panel -- see buildOverlay() for the shared transparent
    // full-screen catcher both this and _filesPanel sit on.
    // Top margin clears the whole run bar (Start/Stop/menu), not just the
    // usual side/bottom margin -- Stop in particular needs to stay
    // reachable at all times, since it's the one control that should
    // never be covered up.
    static constexpr int panel_margin     = 2;
    static constexpr int panel_top_margin = kRunBarH + 6;
    int                  panel_w          = WIDTH - panel_margin * 2;
    int                  panel_h          = lv_obj_get_height(screen) - panel_top_margin - panel_margin;
    _messagesPanel                        = make_area(_overlay, panel_margin, panel_top_margin, panel_w, panel_h, _theme.numpad_bg);
    // Same reasoning: a fixed panel, not draggable.
    lv_obj_remove_flag(_messagesPanel, LV_OBJ_FLAG_SCROLLABLE);

    // Same strip color as the files panel's top row (see buildFiles()),
    // for a consistent look between the two popups.
    make_area(_messagesPanel, 0, 0, panel_w, kExpandTopRowH, _theme.files_bg);

    _messagesShrinkBtn = lv_obj_get_parent(make_button(LV_SYMBOL_DOWN,
                                                       _messagesPanel,
                                                       panel_w - kMessagesBtnSize - 8,
                                                       8,
                                                       kMessagesBtnSize,
                                                       kMessagesBtnSize,
                                                       _f24,
                                                       &TabletGui::onMessagesShrinkClick));

    lv_obj_add_flag(_messagesPanel, LV_OBJ_FLAG_HIDDEN);

    return y + message_bar_h;
}

void TabletGui::expandMessages() {
    collapseExpandedPanels();
    int panel_w = lv_obj_get_width(_messagesPanel);
    int panel_h = lv_obj_get_height(_messagesPanel);
    lv_obj_set_parent(_messages, _messagesPanel);
    lv_obj_set_pos(_messages, 0, kExpandTopRowH);
    lv_obj_set_size(_messages, panel_w, panel_h - kExpandTopRowH);
    set_flag(_messagesExpandBtn, LV_OBJ_FLAG_HIDDEN, true);
    lv_obj_remove_flag(_messagesPanel, LV_OBJ_FLAG_HIDDEN);
    // See expandFiles()'s comment: raise both the shared overlay (above
    // the toolpath canvas) and this panel (above its _filesPanel sibling,
    // in case that one was expanded more recently).
    lv_obj_move_foreground(_overlay);
    lv_obj_move_foreground(_messagesPanel);
}

void TabletGui::shrinkMessages() {
    lv_obj_set_parent(_messages, _screen);
    lv_obj_set_pos(_messages, 0, _messagesDockY);
    lv_obj_set_size(_messages, WIDTH, _messagesDockH);
    set_flag(_messagesExpandBtn, LV_OBJ_FLAG_HIDDEN, false);
    // lv_obj_set_parent() re-adds _messages as _screen's newest child,
    // which draws on top of everything else -- including
    // _messagesExpandBtn, which overlaps _messages' own docked rectangle
    // (it sits in that rectangle's top-right corner). Without this, the
    // button becomes permanently hidden behind _messages after the first
    // expand/shrink round trip.
    lv_obj_move_foreground(_messagesExpandBtn);
    lv_obj_add_flag(_messagesPanel, LV_OBJ_FLAG_HIDDEN);
}

void TabletGui::onMessagesExpandClick(lv_event_t* e) {
    static_cast<TabletGui*>(lv_event_get_user_data(e))->expandMessages();
}

void TabletGui::onMessagesShrinkClick(lv_event_t* e) {
    static_cast<TabletGui*>(lv_event_get_user_data(e))->shrinkMessages();
}

// ============================================================================
// Spindle pane (Tool/Speed entry + M3/M4/M5) -- opened from the dropdown
// menu's "Spindle" item (onMenuChanged()). A panel on the shared
// _overlay, same shape as _filesPanel/_messagesPanel (see buildFiles()'s
// comment on the top-strip color), but with no docked/expanded state of
// its own -- just shown/hidden.
// ============================================================================

void TabletGui::buildSpindle(lv_obj_t* screen) {
    static constexpr int panel_margin = 2;
    // Below the DRO bar, same as MDI/Probe -- not just below the run bar,
    // which would overlay the DROs instead of the jog area this panel is
    // sized to match.
    static constexpr int top_gap          = 6;
    int                  panel_top_margin = _droBottomY + top_gap;
    // Matches buildJogBar()'s own jog_bar_h, minus the top_gap above --
    // this panel only holds a handful of controls, so there's no reason
    // for it to claim the same full-screen height as the MDI/Probe
    // panels, but its *bottom* edge still needs to land exactly where the
    // jog area's does (jog_bar_h below _droBottomY, not below
    // panel_top_margin) or it overlaps the Files section docked right
    // below the jog area by top_gap's worth of pixels.
    static constexpr int panel_h = 172 - top_gap;
    int                  panel_w = WIDTH - panel_margin * 2;
    _spindlePanel                = make_area(_overlay, panel_margin, panel_top_margin, panel_w, panel_h, _theme.numpad_bg);
    lv_obj_remove_flag(_spindlePanel, LV_OBJ_FLAG_SCROLLABLE);

    // Doesn't reuse kExpandTopRowH/_f32/kMessagesBtnSize (the
    // Files/Messages/MDI/Probe title-strip convention): this panel's
    // contents are sparse enough that stripe looked oversized in
    // proportion to them even after shrinking the font, since
    // kMessagesBtnSize's 48px close button was still setting the floor on
    // how short the strip could go. A smaller close button here (still a
    // comfortable touch target) lets the whole strip shrink further.
    static constexpr int topRowH      = 40;
    static constexpr int closeBtnSize = 32;
    make_area(_spindlePanel, 0, 0, panel_w, topRowH, _theme.files_bg);
    lv_obj_t* spindleTitle = make_label(_spindlePanel, 12, (topRowH - 32) / 2, 260, 32, "Spindle/Laser", _f28);
    lv_obj_set_style_text_color(spindleTitle, lv_color_black(), 0);
    make_button(LV_SYMBOL_DOWN,
                _spindlePanel,
                panel_w - closeBtnSize - 8,
                (topRowH - closeBtnSize) / 2,
                closeBtnSize,
                closeBtnSize,
                _f20,
                &TabletGui::onSpindleCloseClick);

    // Two compact rows fill the panel below the title bar: Tool and
    // Speed/Power side by side on the first row (each its own
    // label+word+value group, mirroring the old stacked layout but
    // halved in width), then M3/M4/M5 on the second row with their
    // meaning as a legend label to each button's *left* rather than
    // above it, trading the horizontal room freed up by row 1 for the
    // vertical room this shorter panel doesn't have.
    static constexpr int rowH   = 44;
    int                  row1_y = topRowH + 6;
    int                  row2_y = row1_y + rowH + 8;

    static constexpr int wordLabelW = 90;
    static constexpr int wordW      = 22;
    // "M6 T" (the actual command the value button sends, not just the
    // GCode word) needs much more room than a bare "T"/"S" letter.
    static constexpr int toolWordW  = 70;
    static constexpr int valueW     = 150;
    static constexpr int groupGap   = 6;
    static constexpr int group_w    = wordLabelW + groupGap + wordW + groupGap + valueW;
    static constexpr int toolGroupW = wordLabelW + groupGap + toolWordW + groupGap + valueW;
    int                  half_w     = panel_w / 2;
    int                  tool_x     = (half_w - toolGroupW) / 2;
    int                  speed_x    = half_w + (half_w - group_w) / 2;

    make_label(_spindlePanel, tool_x, row1_y, wordLabelW, rowH, "Tool", _f20);
    make_label(_spindlePanel, tool_x + wordLabelW + groupGap, row1_y, toolWordW, rowH, "M6 T", _f24);
    _toolValueLabel = make_button(_toolValue,
                                   _spindlePanel,
                                   tool_x + wordLabelW + groupGap + toolWordW + groupGap,
                                   row1_y,
                                   valueW,
                                   rowH,
                                   _f24,
                                   &TabletGui::onToolValueClick);

    make_label(_spindlePanel, speed_x, row1_y, wordLabelW, rowH, "Speed", _f20);
    make_label(_spindlePanel, speed_x + wordLabelW + groupGap, row1_y, wordW, rowH, "S", _f24);
    _speedValueLabel = make_button(
        _speedValue, _spindlePanel, speed_x + wordLabelW + groupGap + wordW + groupGap, row1_y, valueW, rowH, _f24, &TabletGui::onSpeedValueClick);

    // M3/M4/M5's meaning (CW/On, CCW/Adjusted, Off) sits immediately to
    // the left of each button as its own legend field; the button itself
    // keeps the plain M-code as its interior text. The 3-group row is
    // centered horizontally within the panel.
    static constexpr int legendW = 130;
    static constexpr int btnW    = 90;
    static constexpr int btnGap  = 16;
    static constexpr int groupW2 = legendW + groupGap + btnW;
    int                  groupsX = (panel_w - (3 * groupW2 + 2 * btnGap)) / 2;

    // "CW/On" and "Off" are much shorter than "CCW/Adjusted", but
    // interior_text() centers a label's text within its own box -- with a
    // single legendW for all three, the short ones left a visible gap
    // before M3/M5 that "CCW/Adjusted" (nearly filling its own box)
    // didn't. Per-legend widths tighten M3/M5 against their own text
    // while keeping M4's slot (and so its own legend/button position)
    // unchanged, rather than shifting the whole row to compensate.
    static constexpr int legendWidths[3] = { 85, legendW, 50 };

    for (int i = 0; i < 3; i++) {
        int         gx      = groupsX + i * (groupW2 + btnGap);
        const char* legend  = i == 0 ? "CW/On" : (i == 1 ? "CCW/Adjusted" : "Off");
        const char* mcode   = i == 0 ? "M3" : (i == 1 ? "M4" : "M5");
        auto        onClick = i == 0 ? &TabletGui::onM3Click : (i == 1 ? &TabletGui::onM4Click : &TabletGui::onM5Click);
        make_label(_spindlePanel, gx, row2_y, legendWidths[i], rowH, legend, _f18);
        make_button(mcode, _spindlePanel, gx + legendWidths[i] + groupGap, row2_y, btnW, rowH, _f24, onClick);
    }

    // _overlay-space (not _spindlePanel-local) bottom edge of this panel.
    // onToolValueClick()/onSpeedValueClick() reparent _numEntry into
    // _overlay rather than this panel: LVGL only clips a parent's children
    // to its own box plus a small "ext draw size" margin (a few pixels,
    // meant for shadows/borders) even with LV_OBJ_FLAG_OVERFLOW_VISIBLE
    // set, not to an arbitrary far-outside child's actual position -- so a
    // panel this short can't itself host something 330px tall. Floating it
    // just below the panel instead, parented into the screen-sized
    // _overlay, sidesteps that entirely.
    _spindleButtonsBottomY = panel_top_margin + panel_h;

    lv_obj_add_flag(_spindlePanel, LV_OBJ_FLAG_HIDDEN);
}

void TabletGui::showSpindlePane() {
    collapseExpandedPanels();
    lv_obj_remove_flag(_spindlePanel, LV_OBJ_FLAG_HIDDEN);
    // See expandFiles()'s comment: raise the shared overlay above the
    // toolpath canvas, and this panel above its files/messages siblings.
    lv_obj_move_foreground(_overlay);
    lv_obj_move_foreground(_spindlePanel);
}

void TabletGui::hideSpindlePane() {
    lv_obj_add_flag(_spindlePanel, LV_OBJ_FLAG_HIDDEN);
}

void TabletGui::onSpindleCloseClick(lv_event_t* e) {
    static_cast<TabletGui*>(lv_event_get_user_data(e))->hideSpindlePane();
}

void TabletGui::onToolValueClick(lv_event_t* e) {
    auto* self = static_cast<TabletGui*>(lv_event_get_user_data(e));
    self->_numEntry.attach(
        [self](const std::string& text) {
            self->_toolValue = text;
            lv_label_set_text(self->_toolValueLabel, text.c_str());
            self->sendCommand("M6 T" + text);
        },
        [self]() { return self->_toolValue; },
        4,
        lv_event_get_target_obj(e),
        self->_overlay,
        100,
        self->_spindleButtonsBottomY + 10);
}

void TabletGui::onSpeedValueClick(lv_event_t* e) {
    auto* self = static_cast<TabletGui*>(lv_event_get_user_data(e));
    self->_numEntry.attach(
        [self](const std::string& text) {
            self->_speedValue = text;
            lv_label_set_text(self->_speedValueLabel, text.c_str());
            self->sendCommand("S" + text);
        },
        [self]() { return self->_speedValue; },
        6,
        lv_event_get_target_obj(e),
        self->_overlay,
        100,
        self->_spindleButtonsBottomY + 10);
}

void TabletGui::onM3Click(lv_event_t* e) {
    static_cast<TabletGui*>(lv_event_get_user_data(e))->sendCommand("M3");
}

void TabletGui::onM4Click(lv_event_t* e) {
    static_cast<TabletGui*>(lv_event_get_user_data(e))->sendCommand("M4");
}

void TabletGui::onM5Click(lv_event_t* e) {
    static_cast<TabletGui*>(lv_event_get_user_data(e))->sendCommand("M5");
}

// ============================================================================
// MDI pane (4 GCode-line boxes + Play, with a shared on-screen keyboard
// laid out for GCode -- opened from the dropdown menu's "MDI" item).
// ============================================================================

namespace {
    // A-Z, 0-9, and only the punctuation GCode actually uses -- FluidNC's
    // expression syntax needs the bracket/arithmetic characters, not just
    // "." and "-" for negative numbers. Everything else a normal keyboard
    // has (@ ! $ ^ & * etc.) is simply absent, not just de-emphasized.
    // One flat custom map/mode -- no upper/lower/special-mode switching:
    // case doesn't matter in GCode and there's nothing else worth
    // switching to.
    const char* const mdiKeyboardMap[] = {
        ".", "-", "+", "(", ")", "[", "]", "#", "=", "_", "<", ">", "\n",
        "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "\n",
        "Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P", "\n",
        "A", "S", "D", "F", "G", "H", "J", "K", "L", "\n",
        "Z", "X", "C", "V", "B", "N", "M", LV_SYMBOL_BACKSPACE, "\n",
        LV_SYMBOL_LEFT, " ", LV_SYMBOL_RIGHT, "",
    };

    // lv_keyboard_set_map() needs a real ctrl_map, not nullptr --
    // lv_keyboard_update_ctrl_map() unconditionally memcpy()s btn_cnt
    // entries out of whatever's stored for the mode, so a null map
    // crashes on the very first mode switch/refresh. One entry per
    // real button above (12+10+10+9+8+3 = 52; "\n" separators and the
    // final "" terminator don't count), all equal width. "%" dropped --
    // GCode only uses it as a file start/end delimiter, meaningless for
    // a single MDI line. "_", "<" and ">" added (named parameters, e.g.
    // #<_motion_mode>).
    const lv_buttonmatrix_ctrl_t mdiKeyboardCtrlMap[52] = {
        LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1,  // .-+()[]#=_<>
        LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1,  // 1234567890
        LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1,  // QWERTYUIOP
        LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1,  // ASDFGHJKL
        LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1,  // ZXCVBNM + backspace
        LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1,  // left, space, right
    };

    // Wizard dropdown options are "<code> - <description>" (e.g. "G0 -
    // Rapid") so the open list can show what each code means without
    // that description also cluttering the closed control (see
    // addModalDropdown()/addCommandDropdown() in buildMdi(), which call
    // this to get just the code back out for insertion/lookup and to
    // re-set the closed control's own text). Split on " - " rather than
    // the first space -- some codes (e.g. "G10 L2") contain a space
    // themselves.
    std::string wizardDropdownCode(const std::string& displayed) {
        auto pos = displayed.find(" - ");
        return pos == std::string::npos ? displayed : displayed.substr(0, pos);
    }

    // System-defined parameters offered by buildMdi()'s
    // _mdiSysParamOverlay -- mirrors exactly what Parameters.cpp
    // implements: get_numbered_param()'s axis_params map (plus its two
    // other axis-indexed special cases, last-probe-position and
    // current-position-with-all-offsets) and get_system_param()'s
    // work_positions/machine_positions maps and its flat if-chain of
    // scalar names. Entries Parameters.cpp lists but doesn't really
    // implement (unsupported_sys's always-0 stubs, and "_line", whose
    // handler never actually sets its result) are left out -- offering
    // them here would just teach users a parameter that silently reads
    // back garbage. Split into two tables (numbered "#12345" references
    // vs named "#<_name>" ones) matching the two Group dropdowns
    // (_mdiSysNumberedDD/_mdiSysNamedDD) in buildMdi(), since a single
    // combined list mixed two very different kinds of reference under
    // one label.
    struct SysParam {
        const char* label;        // shown in the Group dropdown
        bool        axisIndexed;  // needs a second (Axis) pick
        int         baseId;       // numbered: baseId (+ axis, if axisIndexed)
        const char* name;         // named: full name, or (if axisIndexed) the "_"/"_abs_" prefix an axis letter is appended to
    };
    const SysParam numberedSysParams[] = {
        { "Choose", false, 0, nullptr },
        // ---- One group of up to kNumAxis (one per axis) ----
        { "G28 Position", true, 5161, nullptr },
        { "G30 Position", true, 5181, nullptr },
        { "G92 Offset", true, 5211, nullptr },
        { "G54 Offset", true, 5221, nullptr },
        { "G55 Offset", true, 5241, nullptr },
        { "G56 Offset", true, 5261, nullptr },
        { "G57 Offset", true, 5281, nullptr },
        { "G58 Offset", true, 5301, nullptr },
        { "G59 Offset", true, 5321, nullptr },
        { "G59.1 Offset", true, 5341, nullptr },
        { "G59.2 Offset", true, 5361, nullptr },
        { "G59.3 Offset", true, 5381, nullptr },
        { "Tool Length Offset", true, 5401, nullptr },
        { "Last Probe Position", true, 5061, nullptr },
        { "Current Position (WCS+Offsets)", true, 5420, nullptr },
        // ---- Single value ----
        { "Coordinate System", false, 5220, nullptr },
        { "Selected Tool #", false, 5400, nullptr },
    };
    const SysParam namedSysParams[] = {
        { "Choose", false, 0, nullptr },
        // ---- One group of up to kNumAxis (one per axis) ----
        { "Work Position", true, 0, "_" },
        { "Machine Position (Abs)", true, 0, "_abs_" },
        // ---- Single value ----
        { "Spindle On", false, 0, "_spindle_on" },
        { "Spindle CW", false, 0, "_spindle_cw" },
        { "Spindle Mode (M-code)", false, 0, "_spindle_m" },
        { "Mist Coolant", false, 0, "_mist" },
        { "Flood Coolant", false, 0, "_flood" },
        { "Speed Override Active", false, 0, "_speed_override" },
        { "Feed Override Active", false, 0, "_feed_override" },
        { "Feed Hold Active", false, 0, "_feed_hold" },
        { "Feed Rate", false, 0, "_feed" },
        { "Spindle RPM", false, 0, "_rpm" },
        { "Selected Tool (named)", false, 0, "_selected_tool" },
        { "Current Tool", false, 0, "_current_tool" },
        { "Version Major", false, 0, "_vmajor" },
        { "Version Minor", false, 0, "_vminor" },
        { "Motion Mode", false, 0, "_motion_mode" },
        { "Plane", false, 0, "_plane" },
        { "Coordinate System", false, 0, "_coord_system" },
        { "Metric Units Active", false, 0, "_metric" },
        { "Imperial Units Active", false, 0, "_imperial" },
        { "Absolute Distance Mode", false, 0, "_absolute" },
        { "Incremental Distance Mode", false, 0, "_incremental" },
        { "Inverse Time Feed Mode", false, 0, "_inverse_time" },
        { "Units/Min Feed Mode", false, 0, "_units_per_minute" },
        { "Units/Rev Feed Mode", false, 0, "_units_per_rev" },
    };

    // kAxisLetters is uppercase; named parameters use lowercase ("_x",
    // "_abs_x") -- safe to shift by ASCII distance rather than pull in
    // <cctype> for a single always-A-Z char.
    char lowerAxisLetter(int axis) {
        return static_cast<char>(kAxisLetters[axis] + ('a' - 'A'));
    }

    // Builds the "12345" or "<_name>" text for
    // (isNumbered ? numberedSysParams : namedSysParams)[idx] -- axis is
    // ignored unless that entry is axis-indexed. Deliberately without the
    // leading "#": the dropdowns (_mdiSysNumberedDD/_mdiSysNamedDD) only
    // ever show once the "#" quick-insert button has already been
    // tapped once (see its declaration), which already inserted that
    // "#" itself -- inserting another one here would double it up.
    std::string sysParamRef(bool isNumbered, int idx, int axis) {
        const SysParam& p = isNumbered ? numberedSysParams[idx] : namedSysParams[idx];
        if (isNumbered) {
            return std::to_string(p.baseId + (p.axisIndexed ? axis : 0));
        }
        std::string name = p.name;
        if (p.axisIndexed) {
            name += lowerAxisLetter(axis);
        }
        return "<" + name + ">";
    }
}

void TabletGui::buildMdi(lv_obj_t* screen) {
    // Unlike Files/Messages/Spindle's panels (which run from just below
    // the run bar down to near the bottom of the screen, covering the
    // DRO/jog/toolpath areas), this one is deliberately shorter: it sits
    // between the DRO bar and the messages pane, leaving both visible --
    // MDI commands' output shows up in messages, which would otherwise
    // be hidden right when it's most useful to watch.
    static constexpr int panel_margin     = 2;
    int                  panel_top_margin = _droBottomY + 6;
    int                  panel_w          = WIDTH - panel_margin * 2;
    int                  panel_h          = _messagesDockY - panel_top_margin - 6;
    _mdiPanel                             = make_area(_overlay, panel_margin, panel_top_margin, panel_w, panel_h, _theme.numpad_bg);
    lv_obj_remove_flag(_mdiPanel, LV_OBJ_FLAG_SCROLLABLE);

    // Matches the Spindle/Probe panes' title strip size/font, not
    // kExpandTopRowH/_f32/kMessagesBtnSize (the Files/Messages
    // convention) -- see Spindle's own comment on why that stripe looked
    // oversized for a pane with this few controls.
    static constexpr int topRowH      = 40;
    static constexpr int closeBtnSize = 32;
    make_area(_mdiPanel, 0, 0, panel_w, topRowH, _theme.files_bg);
    lv_obj_t* mdiTitle = make_label(_mdiPanel, 12, (topRowH - 32) / 2, 200, 32, "MDI Wizard", _f28);
    lv_obj_set_style_text_color(mdiTitle, lv_color_black(), 0);
    make_button(LV_SYMBOL_DOWN,
                _mdiPanel,
                panel_w - closeBtnSize - 8,
                (topRowH - closeBtnSize) / 2,
                closeBtnSize,
                closeBtnSize,
                _f20,
                &TabletGui::onMdiCloseClick);

    static constexpr int rowH   = 56;
    static constexpr int rowGap = 10;
    static constexpr int playW  = 64;
    static constexpr int boxX   = kWizardBoxX;
    int                  boxW   = panel_w - boxX * 2 - playW - 8;

    for (int i = 0; i < 4; i++) {
        int       y   = topRowH + 12 + i * (rowH + rowGap);
        lv_obj_t* box = lv_textarea_create(_mdiPanel);
        lv_textarea_set_one_line(box, true);
        lv_obj_set_pos(box, boxX, y);
        lv_obj_set_size(box, boxW, rowH);
        lv_obj_set_scrollbar_mode(box, LV_SCROLLBAR_MODE_OFF);
        lv_obj_set_style_text_font(box, _f24, 0);
        lv_obj_set_style_bg_color(box, _theme.highlight_bg, 0);
        lv_obj_set_style_text_color(box, _theme.fg, 0);
        lv_obj_set_style_border_color(box, _theme.border_color, 0);
        // Default cursor style has too little contrast against
        // highlight_bg (dark blue) -- a solid white block cursor is
        // visible regardless of what's behind it.
        lv_obj_set_style_bg_color(box, lv_color_white(), LV_PART_CURSOR);
        lv_obj_set_style_bg_opa(box, LV_OPA_COVER, LV_PART_CURSOR);
        // Tapping a box (not just typing into it) is what retargets the
        // shared keyboard -- see onMdiBoxFocused().
        lv_obj_add_event_cb(box, &TabletGui::onMdiBoxFocused, LV_EVENT_CLICKED, this);
        _mdiBoxes[i] = box;

        // The Play button's user_data is the box it sends, not an index
        // -- see onMdiPlayClick().
        lv_obj_t* playBtn =
            lv_obj_get_parent(make_button(LV_SYMBOL_PLAY, _mdiPanel, boxX + boxW + 8, y, playW, rowH, _f24, &TabletGui::onMdiPlayClick));
        lv_obj_set_user_data(playBtn, box);
    }

    // ---- Wizard: modal-group selector dropdowns, right below the boxes ----
    // Picking an option inserts that word (plus a trailing space) into
    // whichever box the keyboard is currently bound to -- lv_keyboard
    // already tracks that itself (lv_keyboard_get_textarea()), so there's
    // no separate "active box" to maintain here.
    // ddIndex assigns each of the 11 dropdowns (5 here + 6 in the
    // command strip below) a stable slot in _wizardDropdownText.
    int                  ddIndex = 0;
    static constexpr int ddW     = 132;
    static constexpr int ddH     = 44;
    static constexpr int ddGap   = 16;
    static constexpr int labelH  = 24;
    int                  modalY  = topRowH + 12 + 4 * (rowH + rowGap) + 8;
    int                  modalX  = boxX;
    // Captured before modalY is reused for the command dropdown row
    // below -- _mdiSysParamOverlay (built after both rows) covers the
    // same rectangle these two rows occupy.
    int wizardDropdownTop = modalY;

    // Options are "<code> - <description>" (e.g. "G20 - Inch") -- see
    // wizardDropdownCode()'s comment for why, and why the popup list is
    // widened separately from the (deliberately narrow) closed control.
    auto addModalDropdown = [&](const char* label, const char* items) {
        make_label(_mdiPanel, modalX, modalY, ddW, labelH, label, _f18);
        lv_obj_t* dd  = make_dropdown(_mdiPanel, modalX, modalY + labelH, ddW, ddH, items, _f20, true);
        int       idx = ddIndex++;
        lv_obj_set_width(lv_dropdown_get_list(dd), 260);
        lv_obj_set_user_data(dd, (void*)(intptr_t)idx);
        _wizardDropdownText[idx] = wizardDropdownCode(std::string(items));
        lv_dropdown_set_text(dd, _wizardDropdownText[idx].c_str());
        lv_obj_add_event_cb(dd, &TabletGui::onModalDropdownChanged, LV_EVENT_VALUE_CHANGED, this);
        modalX += ddW + ddGap;
    };

    addModalDropdown("Units", "G20 - Inch\nG21 - mm");
    // G90.1/G91.1 (arc IJK distance mode) grouped in with G90/G91 (the
    // more commonly-meant "distance mode") -- same reasoning as G53
    // living with the WCS words below.
    addModalDropdown("Distance", "G90 - Absolute\nG91 - Incremental\nG90.1 - Absolute Arc\nG91.1 - Incremental Arc");
    addModalDropdown("Plane", "G17 - XY\nG18 - XZ\nG19 - YZ");
    addModalDropdown("Feed Mode", "G93 - Inverse Time\nG94 - Units/Min\nG95 - Units/Rev");
    // G53 (non-modal machine-coordinate motion) grouped in with the
    // modal G54-G59.3 work-coordinate-system selectors -- it's mutually
    // exclusive with them in practice even though it isn't itself a
    // stored modal state, so one dropdown for all of them reads
    // naturally rather than confusingly.
    addModalDropdown("WCS",
                     "G53 - Machine\nG54 - WCS 1\nG55 - WCS 2\nG56 - WCS 3\nG57 - WCS 4\nG58 - WCS 5\nG59 - WCS 6\nG59.1 - WCS 7\nG59.2 - "
                     "WCS 8\nG59.3 - WCS 9");

    // ---- Wizard: command strip (Motion/Probing/Position/Misc/Spindle/
    // Coolant) ---- Same insertion behavior as the modal-group strip
    // above, but also shows/hides the relevant fields below -- see
    // updateWizardFields(). Six dropdowns instead of four needs a
    // narrower width to still fit the panel.
    static constexpr int dd2W    = 112;
    static constexpr int dd2Gap  = 10;
    int                  strip2Y = modalY + labelH + ddH + 8;
    modalY                       = strip2Y;
    modalX                       = boxX;

    auto addCommandDropdown = [&](const char* label, const char* items) {
        make_label(_mdiPanel, modalX, modalY, dd2W, labelH, label, _f18);
        lv_obj_t* dd  = make_dropdown(_mdiPanel, modalX, modalY + labelH, dd2W, ddH, items, _f20, true);
        int       idx = ddIndex++;
        lv_obj_set_width(lv_dropdown_get_list(dd), 260);
        lv_obj_set_user_data(dd, (void*)(intptr_t)idx);
        _wizardDropdownText[idx] = wizardDropdownCode(std::string(items));
        lv_dropdown_set_text(dd, _wizardDropdownText[idx].c_str());
        lv_obj_add_event_cb(dd, &TabletGui::onCommandDropdownChanged, LV_EVENT_VALUE_CHANGED, this);
        modalX += dd2W + dd2Gap;
    };

    addCommandDropdown("Motion", "G0 - Rapid\nG1 - Feed\nG2 - CW Arc\nG3 - CCW Arc");
    addCommandDropdown("Probing", "G38.2 - Toward, Err\nG38.3 - Toward\nG38.4 - Away, Err\nG38.5 - Away");
    // Set/clear position, go to/set predefined position, and set WCS
    // offsets -- grouped together as "Position" since none of them fit
    // the Motion/Probing/Spindle/Coolant categories. G4 (dwell) isn't a
    // positioning command, so it lives in Program instead.
    addCommandDropdown("Position",
                       "G92 - Set Pos\nG92.1 - Clear Offset\nG28 - Go Home1\nG28.1 - Set Home1\nG30 - Go Home2\nG30.1 - Set Home2\nG10 "
                       "L2 - Set WCS\nG10 L20 - Set WCS Rel");
    // Catch-all for codes that don't fit any of the other categories --
    // mostly program flow (M0/M1/M2/M30/dwell), hence the name.
    addCommandDropdown("Program", "G4 - Dwell\nM0 - Stop\nM1 - Opt Stop\nM2 - End\nM30 - End+Rewind");
    addCommandDropdown("Spindle", "M3 - CW\nM4 - CCW\nM5 - Off\nM6 - Tool Change\nG43.1 - Tool Offset\nG49 - Cancel Offset");
    addCommandDropdown("Coolant", "M7 - Mist\nM7.1 - Mist Alt\nM8 - Flood\nM8.1 - Flood Alt\nM9 - Off");

    // ---- System-parameter dropdowns (NUMBER mode only) ----
    // See _mdiSysParamOverlay's declaration -- sized to exactly cover
    // the two dropdown rows just built (modalX's own progression during
    // addModalDropdown()'s row gives the same width addCommandDropdown()'s
    // slightly-narrower row also fits within).
    static constexpr int sysAreaW = 5 * ddW + 4 * ddGap;
    int                  sysAreaH = (strip2Y + labelH + ddH) - wizardDropdownTop;
    _mdiSysParamOverlay           = make_area(_mdiPanel, boxX, wizardDropdownTop, sysAreaW, sysAreaH, _theme.numpad_bg);
    lv_obj_remove_flag(_mdiSysParamOverlay, LV_OBJ_FLAG_SCROLLABLE);

    // Two Group dropdowns -- numbered ("#12345") and named ("#<_name>")
    // parameters are different enough kinds of reference that mixing
    // them into one list read poorly; each has its own placeholder as
    // item 0, and each dropdown tags itself via user_data (1/0) so the
    // one shared onMdiSysParamGroupChanged() handler knows which table
    // its selected index is into.
    static constexpr int sysNumW  = 260;
    static constexpr int sysNameW = 260;
    static constexpr int sysAxisW = 140;  // wide enough for "Choose" (its longest option) without crowding the dropdown arrow

    // Each entry (other than the "Choose" placeholder) is prefixed with
    // its starting parameter number -- ".." after it for a group (one
    // per axis, e.g. "5221.. G54 Offset" for #5221-#5229), nothing after
    // it for a single value (e.g. "5220 Coordinate System").
    std::string numberedItems;
    for (auto const& p : numberedSysParams) {
        if (!numberedItems.empty()) {
            numberedItems += "\n";
        }
        if (p.baseId == 0) {
            numberedItems += p.label;
        } else {
            numberedItems += std::to_string(p.baseId) + (p.axisIndexed ? ".. " : " ") + p.label;
        }
    }
    _mdiSysNumberedLabel = lv_obj_get_parent(make_label(_mdiSysParamOverlay, 0, 0, sysNumW, labelH, "Numbered Parameter", _f18));
    _mdiSysNumberedDD    = make_dropdown(_mdiSysParamOverlay, 0, labelH, sysNumW, ddH, numberedItems.c_str(), _f20, true);
    lv_obj_set_width(lv_dropdown_get_list(_mdiSysNumberedDD), sysNumW);
    lv_obj_set_user_data(_mdiSysNumberedDD, (void*)(intptr_t)1);
    lv_obj_add_event_cb(_mdiSysNumberedDD, &TabletGui::onMdiSysParamGroupChanged, LV_EVENT_VALUE_CHANGED, this);

    int         namedX = sysNumW + ddGap;
    std::string namedItems;
    for (auto const& p : namedSysParams) {
        if (!namedItems.empty()) {
            namedItems += "\n";
        }
        namedItems += p.label;
    }
    _mdiSysNamedLabel = lv_obj_get_parent(make_label(_mdiSysParamOverlay, namedX, 0, sysNameW, labelH, "Named Parameter", _f18));
    _mdiSysNamedDD    = make_dropdown(_mdiSysParamOverlay, namedX, labelH, sysNameW, ddH, namedItems.c_str(), _f20, true);
    lv_obj_set_width(lv_dropdown_get_list(_mdiSysNamedDD), sysNameW);
    lv_obj_set_user_data(_mdiSysNamedDD, (void*)(intptr_t)0);
    lv_obj_add_event_cb(_mdiSysNamedDD, &TabletGui::onMdiSysParamGroupChanged, LV_EVENT_VALUE_CHANGED, this);

    int axisX = namedX + sysNameW + ddGap;
    _mdiSysParamAxisLabel = lv_obj_get_parent(make_label(_mdiSysParamOverlay, axisX, 0, sysAxisW, labelH, "Axis", _f18));
    // Real options are filled in by onMdiSysParamGroupChanged() once an
    // axis-indexed group is picked -- see its comment on why the axis
    // count can't be known here yet.
    _mdiSysParamAxisDD = make_dropdown(_mdiSysParamOverlay, axisX, labelH, sysAxisW, ddH, "Choose", _f20, true);
    lv_obj_add_event_cb(_mdiSysParamAxisDD, &TabletGui::onMdiSysParamAxisChanged, LV_EVENT_VALUE_CHANGED, this);
    lv_obj_add_flag(_mdiSysParamAxisDD, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(_mdiSysParamAxisLabel, LV_OBJ_FLAG_HIDDEN);
    // Hidden last, after all its content exists -- matches
    // buildMessages()/buildSpindle()/etc.'s own pattern (build first,
    // hide once fully constructed) rather than hiding this container
    // before adding children to it.
    lv_obj_add_flag(_mdiSysParamOverlay, LV_OBJ_FLAG_HIDDEN);

    // ---- Wizard field rows: Target (X Y Z A), Feedrate (F), Center
    // (I J K R), Turns (P, G2/G3's helical-arc repeat count), and a fifth
    // "Misc" row (P S T, whose label updateWizardFields() sets
    // per-command -- see kWizardRowFirstIdx's comment) -- each a separate
    // line so a side label can identify what its buttons mean once a
    // command that uses them is picked above. All thirteen letter
    // buttons exist from the start but stay hidden until
    // updateWizardFields() reveals the ones relevant to whatever was
    // last picked, which also repositions whichever rows are active to
    // stack contiguously right below the dropdown strip -- laid out
    // here at each row's own fixed initial slot only as a starting
    // point.
    //
    // Each is a plain letter button, not an editable field of its own:
    // tapping one inserts its letter directly into whichever MDI box
    // _mdiKeyboard is currently bound to, then switches the keyboard to
    // LV_KEYBOARD_MODE_NUMBER *without rebinding it* -- so the digits
    // that follow go straight into the MDI line too, right after the
    // letter, exactly as if they'd been typed on the GCode map. OK
    // (handled in onMdiKeyboardChanged()) just appends a space and
    // switches back to GCode mode; there's no separate value to copy
    // anywhere, so nothing to fail to copy.
    static constexpr int fieldLabelW = kWizardFieldLblW;
    _wizardFieldY                    = strip2Y + labelH + ddH + 8;

    // `columns` (rather than just `count`) sizes each button as if the
    // row had that many of them, even when `count` is fewer -- so the
    // lone Feedrate/Turns buttons line up with and match the width of a
    // Target/Center row button instead of stretching to fill the line.
    auto addFieldRow = [&](const char* label, int labelIdx, int startIdx, int count, int columns, int y) {
        int fieldsX = boxX;
        // make_label()/make_button() both return the *interior* lv_label
        // (see interior_text()), centered via lv_obj_align() inside a
        // separate outer button/field widget that actually owns the
        // x/y/size -- lv_obj_get_parent() unwraps to that outer widget,
        // the one hide/reposition calls need to act on (same reason the
        // button loop below does the same thing).
        lv_obj_t* lbl      = make_label(_mdiPanel, boxX, y, fieldLabelW, kWizardFieldH, label ? label : "", _f20);
        lv_obj_t* lblField = lv_obj_get_parent(lbl);
        lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_LEFT, 0);
        lv_obj_add_flag(lblField, LV_OBJ_FLAG_HIDDEN);
        _wizardRowLabels[labelIdx] = lblField;
        if (labelIdx == 4) {
            _wizardMiscTextLabel = lbl;
        }
        fieldsX += fieldLabelW + kWizardFieldGap;

        int w = (panel_w - boxX - fieldsX - (columns - 1) * kWizardFieldGap) / columns;
        int x = fieldsX;
        for (int i = startIdx; i < startIdx + count; i++) {
            lv_obj_t* btn = lv_obj_get_parent(
                make_button(kWizardFieldLetters[i], _mdiPanel, x, y, w, kWizardFieldH, _f24, &TabletGui::onWizardFieldClick));
            lv_obj_set_user_data(btn, (void*)(intptr_t)i);
            lv_obj_add_flag(btn, LV_OBJ_FLAG_HIDDEN);
            _wizardFieldBtns[i] = btn;
            x += w + kWizardFieldGap;
        }
    };

    // Indices into kWizardFieldLetters: 0-3 = X Y Z A, 4 = F, 5-8 = I J K R, 9-11 = P S T, 12 = P (Turns).
    addFieldRow("Target", 0, 0, 4, 4, _wizardFieldY);
    addFieldRow("Feedrate", 1, 4, 1, 4, _wizardFieldY + (kWizardFieldH + kWizardFieldGap));
    addFieldRow("Center", 2, 5, 4, 4, _wizardFieldY + 2 * (kWizardFieldH + kWizardFieldGap));
    addFieldRow("Turns", 3, 12, 1, 4, _wizardFieldY + 3 * (kWizardFieldH + kWizardFieldGap));
    addFieldRow("", 4, 9, 3, 4, _wizardFieldY + 4 * (kWizardFieldH + kWizardFieldGap));

    // ---- Keyboard, pinned to the very bottom of the panel ----
    // Unlike _numEntry, lv_keyboard_set_textarea() lets one keyboard
    // instance retarget which box it types into without moving itself.
    // Fixed at panel_h's own bottom edge (not "wherever the wizard
    // content above happens to end", which varies with which fields are
    // currently shown) so it's always in the same place regardless of
    // the wizard's variable height. Sized to a fixed per-row height (not
    // stretched to fill whatever space is left) -- lv_buttonmatrix
    // divides whatever height it's given evenly across all 6 rows, and
    // filling more space made every button too tall.
    static constexpr int kbRowH = 44;
    int                  kbH    = 6 * kbRowH;
    int                  kbY    = panel_h - kbH - 12;
    // A strip to the right of the keyboard itself for the "#"/"<" quick-
    // insert button (see _mdiParamLabel's declaration) -- only present
    // (and only the keyboard narrowed to make room for it) in NUMBER
    // mode; GCode mode gets the keyboard's full width and the button
    // hidden, since GCode mode's own map already has "#"/"_" and doesn't
    // need this button at all. Starts in GCode mode (see
    // lv_keyboard_set_mode(..., LV_KEYBOARD_MODE_USER_1) below).
    static constexpr int kSideBtnW = 90;
    _mdiKeyboardFullW              = panel_w - boxX * 2;
    _mdiKeyboardNumW               = _mdiKeyboardFullW - kSideBtnW - kWizardFieldGap;
    int sideX                      = boxX + _mdiKeyboardNumW + kWizardFieldGap;
    _mdiParamLabel                 = make_button("#", _mdiPanel, sideX, kbY, kSideBtnW, kbH, _f28, &TabletGui::onMdiParamClick);
    _mdiParamBtn                   = lv_obj_get_parent(_mdiParamLabel);
    lv_obj_add_flag(_mdiParamBtn, LV_OBJ_FLAG_HIDDEN);

    _mdiKeyboard                = lv_keyboard_create(_mdiPanel);
    // lv_keyboard_create() sets LV_ALIGN_BOTTOM_MID as a persistent
    // local style (lv_obj_align() -> lv_obj_set_style_align()) -- like
    // border width/color (see NumEntry's highlight border comment),
    // local styles are re-applied on every layout pass and win over a
    // plain lv_obj_set_pos() regardless of call order, so without
    // clearing it here the keyboard would fight its own explicit
    // position below (though here they'd usually agree anyway, since
    // both mean "the bottom" -- LV_ALIGN_BOTTOM_MID is against the
    // panel's true bottom while kbY is offset by a 12px margin, so
    // leaving it would still be a few pixels off).
    lv_obj_set_style_align(_mdiKeyboard, LV_ALIGN_TOP_LEFT, 0);
    lv_keyboard_set_map(_mdiKeyboard, LV_KEYBOARD_MODE_USER_1, mdiKeyboardMap, mdiKeyboardCtrlMap);
    lv_keyboard_set_mode(_mdiKeyboard, LV_KEYBOARD_MODE_USER_1);
    lv_keyboard_set_popovers(_mdiKeyboard, false);
    lv_obj_set_pos(_mdiKeyboard, boxX, kbY);
    lv_obj_set_size(_mdiKeyboard, _mdiKeyboardFullW, kbH);
    lv_keyboard_set_textarea(_mdiKeyboard, _mdiBoxes[0]);

    // Match Numpad's own look: a transparent/borderless outer widget
    // (LV_PART_MAIN) sitting on the panel's own numpad_bg background
    // (already set by make_area() above), with each individual key
    // (LV_PART_ITEMS) styled like Numpad's makeBasicButton() clickable
    // buttons -- _theme.bg fill, a thin _theme.border_color border --
    // instead of LVGL's own default keyboard theme.
    lv_obj_set_style_bg_opa(_mdiKeyboard, 0, LV_PART_MAIN);
    lv_obj_set_style_border_width(_mdiKeyboard, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(_mdiKeyboard, 4, LV_PART_MAIN);
    lv_obj_set_style_bg_color(_mdiKeyboard, _theme.bg, LV_PART_ITEMS);
    lv_obj_set_style_bg_opa(_mdiKeyboard, LV_OPA_COVER, LV_PART_ITEMS);
    lv_obj_set_style_border_color(_mdiKeyboard, _theme.border_color, LV_PART_ITEMS);
    lv_obj_set_style_border_width(_mdiKeyboard, _theme.border_width, LV_PART_ITEMS);
    lv_obj_set_style_radius(_mdiKeyboard, _theme.radius, LV_PART_ITEMS);
    lv_obj_set_style_text_color(_mdiKeyboard, _theme.fg, LV_PART_ITEMS);
    lv_obj_set_style_text_font(_mdiKeyboard, _f20, LV_PART_ITEMS);

    // OK/cancel on the keyboard's own numeric-mode buttons are handled
    // here rather than via events on a field -- reading the clicked
    // button directly the same way lv_keyboard_def_event_cb() does
    // internally.
    lv_obj_add_event_cb(_mdiKeyboard, &TabletGui::onMdiKeyboardChanged, LV_EVENT_VALUE_CHANGED, this);

    lv_obj_add_flag(_mdiPanel, LV_OBJ_FLAG_HIDDEN);
}

void TabletGui::insertMdiWord(const std::string& word) {
    lv_obj_t* box = lv_keyboard_get_textarea(_mdiKeyboard);
    if (box) {
        lv_textarea_add_text(box, word.c_str());
        lv_textarea_add_char(box, ' ');
    }
}

void TabletGui::onModalDropdownChanged(lv_event_t* e) {
    auto*     self = static_cast<TabletGui*>(lv_event_get_user_data(e));
    lv_obj_t* dd   = lv_event_get_target_obj(e);
    int       idx  = (int)(intptr_t)lv_obj_get_user_data(dd);
    // Written into _wizardDropdownText[idx] (persistent, not a local
    // temporary) since lv_dropdown_set_text() just stores the pointer
    // it's given rather than copying -- closed control keeps showing
    // just the code, not LVGL's default of the full selected option
    // text (code AND description).
    self->_wizardDropdownText[idx] = wizardDropdownCode(get_selected_str(dd));
    lv_dropdown_set_text(dd, self->_wizardDropdownText[idx].c_str());
    self->insertMdiWord(self->_wizardDropdownText[idx]);
}

void TabletGui::onCommandDropdownChanged(lv_event_t* e) {
    auto*     self = static_cast<TabletGui*>(lv_event_get_user_data(e));
    lv_obj_t* dd   = lv_event_get_target_obj(e);
    int       idx  = (int)(intptr_t)lv_obj_get_user_data(dd);
    self->_wizardDropdownText[idx] = wizardDropdownCode(get_selected_str(dd));
    lv_dropdown_set_text(dd, self->_wizardDropdownText[idx].c_str());
    self->insertMdiWord(self->_wizardDropdownText[idx]);
    self->updateWizardFields(self->_wizardDropdownText[idx]);
}

void TabletGui::updateWizardFields(const std::string& word) {
    // Deliberately a subset for starters -- easy to extend once this
    // shape is confirmed to fit/work (e.g. G38.n's probe-away variants,
    // P words for dwell/coolant, L words for G10, etc.).
    static const std::map<std::string, std::string> fieldsFor = {
        { "G0", "XYZA" },        { "G1", "XYZAF" },   { "G2", "XYZAFIJKR" }, { "G3", "XYZAFIJKR" },
        // G38.n's P is an offset (from the found surface) rather than a
        // dwell time or WCS number -- see updateWizardFields()'s row3Label
        // logic below for the label text.
        { "G38.2", "XYZFP" },    { "G38.3", "XYZFP" }, { "G38.4", "XYZFP" },  { "G38.5", "XYZFP" },
        { "M3", "S" },           { "M4", "S" },
        // G43.1 sets a dynamic tool length offset from the given axis
        // value(s) (typically just Z, but any axis is valid); G49
        // cancels it and takes no parameters.
        { "G43.1", "XYZA" },     { "G49", "" },
        // G4 P<seconds>. G92/G92.1 set/clear the current position as
        // any of the given axes -- no P/L involved. G28/G28.1/G30/G30.1
        // (predefined position) take no parameters here (a first-cut
        // simplification -- they can optionally carry an intermediate
        // point's axis values, but going straight there is the common
        // case). G10 L2/L20 (set a WCS's offset) need P to pick which
        // WCS (1-6, i.e. G54-G59) plus the axis values.
        { "G4", "P" },
        { "G92", "XYZA" },       { "G92.1", "" },
        { "G28", "" },           { "G28.1", "" },
        { "G30", "" },           { "G30.1", "" },
        { "G10 L2", "XYZAP" },   { "G10 L20", "XYZAP" },
        // M0/M1/M2/M30 (program flow) take no parameters. M6 (tool
        // change) needs T -- same T word the Spindle pane's own Tool
        // field sends via "M6 T<n>", just reachable from MDI too now.
        { "M0", "" },            { "M1", "" },
        { "M2", "" },            { "M30", "" },
        { "M6", "T" },
    };
    auto        it     = fieldsFor.find(word);
    std::string active = it != fieldsFor.end() ? it->second : "";

    // G2/G3 also take a P word, but meaning "Turns" (the repeat count for
    // a full-circle helical arc) -- a completely different meaning from
    // G4's Dwell/G10 L2/L20's WCS number, so it's kept out of `active`/
    // fieldsFor above (which would otherwise put it in the Misc row) and
    // shown via index 12's dedicated Turns-row button instead (see
    // kWizardFieldLetters' comment).
    bool turnsP = (word == "G2" || word == "G3");

    for (int i = 0; i < 12; i++) {
        bool show = active.find(kWizardFieldLetters[i][0]) != std::string::npos;
        set_flag(_wizardFieldBtns[i], LV_OBJ_FLAG_HIDDEN, !show);
    }
    set_flag(_wizardFieldBtns[12], LV_OBJ_FLAG_HIDDEN, !turnsP);

    // The Misc row (P S T) is never more than one letter at a time in
    // fieldsFor above, so its label can name exactly what that one letter
    // means for the current command -- P means a dwell time for G4, a
    // surface offset for G38.n's probing moves, and a WCS number for
    // G10 L2/L20.
    const char* miscLabel = nullptr;
    if (active.find('P') != std::string::npos) {
        if (word == "G4") {
            miscLabel = "Dwell";
        } else if (word.rfind("G38", 0) == 0) {
            miscLabel = "Offset";
        } else {
            miscLabel = "WCS #";
        }
    } else if (active.find('S') != std::string::npos) {
        miscLabel = "Speed";
    } else if (active.find('T') != std::string::npos) {
        miscLabel = "Tool";
    }
    if (miscLabel) {
        lv_label_set_text(_wizardMiscTextLabel, miscLabel);
    }

    // The Misc row's three buttons (P S T, indices 9-11) each keep the
    // fixed column x that addFieldRow() laid them out at, but only one is
    // ever shown at a time (see miscLabel above) -- so whichever one is
    // active needs to slide back to column 0, next to the row's label,
    // rather than sitting wherever its own column happens to be (e.g. S
    // is index 10, addFieldRow()'s second column).
    for (int i = 9; i <= 11; i++) {
        if (!lv_obj_has_flag(_wizardFieldBtns[i], LV_OBJ_FLAG_HIDDEN)) {
            lv_obj_set_x(_wizardFieldBtns[i], kWizardFieldsX);
        }
    }

    // Each row's label follows whether any of its own letters are active
    // -- indices/letters must match the addFieldRow() calls in buildMdi().
    auto anyOf        = [&](const char* letters) { return active.find_first_of(letters) != std::string::npos; };
    bool rowActive[5] = { anyOf("XYZA"), anyOf("F"), anyOf("IJKR"), turnsP, miscLabel != nullptr };

    // Stack only the rows that have anything to show, contiguously right
    // below the dropdown strip, instead of leaving each row pinned to its
    // own always-fixed slot -- otherwise a command that only needs a
    // lower-slotted row (e.g. G4's Dwell/P, the Misc row's slot) would
    // show up with empty gaps above it where Target/Feedrate/Center would
    // have been.
    int y = _wizardFieldY;
    for (int row : kWizardRowOrder) {
        set_flag(_wizardRowLabels[row], LV_OBJ_FLAG_HIDDEN, !rowActive[row]);
        if (!rowActive[row]) {
            continue;
        }
        lv_obj_set_y(_wizardRowLabels[row], y);
        for (int i = kWizardRowFirstIdx[row]; i < kWizardRowFirstIdx[row] + kWizardRowCount[row]; i++) {
            lv_obj_set_y(_wizardFieldBtns[i], y);
        }
        y += kWizardFieldH + kWizardFieldGap;
    }
}

// Single place that switches _mdiKeyboard between GCode and NUMBER mode
// (called from onWizardFieldClick(), onMdiKeyboardChanged()'s OK/cancel
// handling, and onMdiParamClick()/the sys-param dropdown handlers below)
// -- keeps the keyboard's mode, its width, and _mdiParamBtn's
// visibility/label in sync, since NUMBER mode is the only one that needs
// either (or the room next to the keyboard for the button) at all. Also
// always closes _mdiSysParamOverlay and resets its dropdowns -- entering
// NUMBER mode doesn't show it (only an actual "#" tap does, see
// onMdiParamClick()), and leaving NUMBER mode (by any path) shouldn't
// leave it open for a field it no longer applies to.
void TabletGui::setMdiNumberMode(bool numberMode) {
    lv_keyboard_set_mode(_mdiKeyboard, numberMode ? LV_KEYBOARD_MODE_NUMBER : LV_KEYBOARD_MODE_USER_1);
    lv_obj_set_width(_mdiKeyboard, numberMode ? _mdiKeyboardNumW : _mdiKeyboardFullW);
    set_flag(_mdiParamBtn, LV_OBJ_FLAG_HIDDEN, !numberMode);
    lv_label_set_text(_mdiParamLabel, "#");
    set_flag(_mdiSysParamOverlay, LV_OBJ_FLAG_HIDDEN, true);
    lv_dropdown_set_selected(_mdiSysNumberedDD, 0);
    lv_dropdown_set_selected(_mdiSysNamedDD, 0);
    // Un-hides whichever Group dropdown onMdiSysParamGroupChanged() may
    // have hidden (see its comment) -- both are available again the next
    // time this overlay opens.
    set_flag(_mdiSysNumberedDD, LV_OBJ_FLAG_HIDDEN, false);
    set_flag(_mdiSysNumberedLabel, LV_OBJ_FLAG_HIDDEN, false);
    set_flag(_mdiSysNamedDD, LV_OBJ_FLAG_HIDDEN, false);
    set_flag(_mdiSysNamedLabel, LV_OBJ_FLAG_HIDDEN, false);
    set_flag(_mdiSysParamAxisDD, LV_OBJ_FLAG_HIDDEN, true);
    set_flag(_mdiSysParamAxisLabel, LV_OBJ_FLAG_HIDDEN, true);
}

void TabletGui::onWizardFieldClick(lv_event_t* e) {
    auto* self = static_cast<TabletGui*>(lv_event_get_user_data(e));
    int   idx  = (int)(intptr_t)lv_obj_get_user_data(lv_event_get_target_obj(e));

    // Insert the letter straight into whichever MDI box the keyboard is
    // already bound to, then switch to the numeric map *without*
    // rebinding -- the digits that follow land right after it in the
    // same box, same as if they'd been typed on the GCode map.
    lv_obj_t* box = lv_keyboard_get_textarea(self->_mdiKeyboard);
    if (box) {
        lv_textarea_add_text(box, kWizardFieldLetters[idx]);
    }
    self->setMdiNumberMode(true);
}

// See _mdiParamLabel's declaration: first tap inserts "#", flips the
// label to "<", and reveals _mdiSysParamOverlay (a manual "<" typed here
// still works for #<name>, but the dropdowns are the easier path -- see
// their declaration -- so this is the one place that opens them). A
// second tap of the button (now "<") inserts "<" and switches back to
// the full GCode keyboard instead, since typing the name itself needs
// letters/"_" that NUMBER mode has no room for.
void TabletGui::onMdiParamClick(lv_event_t* e) {
    auto*     self   = static_cast<TabletGui*>(lv_event_get_user_data(e));
    bool      isHash = strcmp(lv_label_get_text(self->_mdiParamLabel), "#") == 0;
    lv_obj_t* box    = lv_keyboard_get_textarea(self->_mdiKeyboard);
    if (box) {
        lv_textarea_add_char(box, isHash ? '#' : '<');
    }
    if (isHash) {
        lv_label_set_text(self->_mdiParamLabel, "<");
        set_flag(self->_mdiSysParamOverlay, LV_OBJ_FLAG_HIDDEN, false);
    } else {
        self->setMdiNumberMode(false);
    }
}

// See _mdiSysNumberedDD/_mdiSysNamedDD's declaration. Index 0 in either
// is its own "Choose" placeholder -- picking it (or reselecting it, e.g.
// via setMdiNumberMode()'s reset) means nothing to insert. A non-axis-
// indexed pick inserts immediately and returns to the
// full GCode keyboard, since that completes the pick; an axis-indexed
// one just reveals _mdiSysParamAxisDD (rebuilt here to the machine's
// real axis count) and waits for onMdiSysParamAxisChanged() to actually
// insert/close -- inserting a default-axis guess here too would double
// up with whatever the user then picks in the Axis dropdown. Shared by
// both dropdowns -- lv_obj_get_target_obj(e)'s user_data (set in
// buildMdi()) says which one fired and so which table idx is into.
void TabletGui::onMdiSysParamGroupChanged(lv_event_t* e) {
    auto*     self       = static_cast<TabletGui*>(lv_event_get_user_data(e));
    lv_obj_t* dd         = lv_event_get_target_obj(e);
    bool      isNumbered = (bool)(intptr_t)lv_obj_get_user_data(dd);
    int       idx        = (int)lv_dropdown_get_selected(dd);

    // Picking one clears the other -- they're mutually exclusive, and a
    // stale selection left in the other would otherwise look live too.
    lv_dropdown_set_selected(isNumbered ? self->_mdiSysNamedDD : self->_mdiSysNumberedDD, 0);

    self->_mdiSysParamIsNumbered = isNumbered;
    self->_mdiSysParamGroupIdx   = idx;
    bool axisIndexed             = idx != 0 && (isNumbered ? numberedSysParams[idx] : namedSysParams[idx]).axisIndexed;
    if (!axisIndexed) {
        set_flag(self->_mdiSysParamAxisDD, LV_OBJ_FLAG_HIDDEN, true);
        set_flag(self->_mdiSysParamAxisLabel, LV_OBJ_FLAG_HIDDEN, true);
        if (idx != 0) {
            self->insertMdiWord(sysParamRef(isNumbered, idx, 0));
            self->setMdiNumberMode(false);
        }
        return;
    }
    // Index 0 is a "Choose" placeholder, same as the Group dropdowns --
    // real axes start at 1, so onMdiSysParamAxisChanged() maps the
    // selected index back by one.
    std::string items = "Choose";
    for (int a = 0; a < kNumAxis; a++) {
        items += "\n";
        items += kAxisLetters[a];
    }
    lv_dropdown_set_options(self->_mdiSysParamAxisDD, items.c_str());
    lv_dropdown_set_selected(self->_mdiSysParamAxisDD, 0);
    set_flag(self->_mdiSysParamAxisDD, LV_OBJ_FLAG_HIDDEN, false);
    set_flag(self->_mdiSysParamAxisLabel, LV_OBJ_FLAG_HIDDEN, false);
    // Hide the *other* Group dropdown while the Axis pick is pending --
    // restored by setMdiNumberMode() once this selection completes (or
    // the overlay closes some other way).
    set_flag(isNumbered ? self->_mdiSysNamedDD : self->_mdiSysNumberedDD, LV_OBJ_FLAG_HIDDEN, true);
    set_flag(isNumbered ? self->_mdiSysNamedLabel : self->_mdiSysNumberedLabel, LV_OBJ_FLAG_HIDDEN, true);
}

void TabletGui::onMdiSysParamAxisChanged(lv_event_t* e) {
    auto* self = static_cast<TabletGui*>(lv_event_get_user_data(e));
    int   sel  = (int)lv_dropdown_get_selected(self->_mdiSysParamAxisDD);
    if (sel == 0) {  // "Choose" placeholder -- see onMdiSysParamGroupChanged()
        return;
    }
    self->insertMdiWord(sysParamRef(self->_mdiSysParamIsNumbered, self->_mdiSysParamGroupIdx, sel - 1));
    self->setMdiNumberMode(false);
}

// Handles the OK/keyboard-icon keys of _mdiKeyboard's built-in
// LV_KEYBOARD_MODE_NUMBER map -- reading the clicked button directly,
// the same way lv_keyboard_def_event_cb() does internally, rather than
// via LV_EVENT_READY/CANCEL (that didn't reach the intended target
// reliably when a separate value-holding field was involved).
void TabletGui::onMdiKeyboardChanged(lv_event_t* e) {
    auto* self = static_cast<TabletGui*>(lv_event_get_user_data(e));
    if (lv_keyboard_get_mode(self->_mdiKeyboard) != LV_KEYBOARD_MODE_NUMBER) {
        return;  // GCode mode: nothing extra to do here.
    }
    uint32_t btn_id = lv_keyboard_get_selected_button(self->_mdiKeyboard);
    if (btn_id == LV_BUTTONMATRIX_BUTTON_NONE) {
        return;
    }
    const char* txt = lv_keyboard_get_button_text(self->_mdiKeyboard, btn_id);
    if (!txt) {
        return;
    }
    if (strcmp(txt, LV_SYMBOL_OK) == 0) {
        lv_obj_t* box = lv_keyboard_get_textarea(self->_mdiKeyboard);
        if (box) {
            lv_textarea_add_char(box, ' ');
        }
        self->setMdiNumberMode(false);
    } else if (strcmp(txt, LV_SYMBOL_KEYBOARD) == 0) {
        // Cancel: just switch back, no trailing space -- whatever
        // digits were already typed stay in the MDI box as-is.
        self->setMdiNumberMode(false);
    }
}

void TabletGui::showMdiPane() {
    collapseExpandedPanels();
    lv_obj_remove_flag(_mdiPanel, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(_overlay);
    lv_obj_move_foreground(_mdiPanel);
}

void TabletGui::hideMdiPane() {
    lv_obj_add_flag(_mdiPanel, LV_OBJ_FLAG_HIDDEN);
}

void TabletGui::onMdiCloseClick(lv_event_t* e) {
    static_cast<TabletGui*>(lv_event_get_user_data(e))->hideMdiPane();
}

void TabletGui::onMdiBoxFocused(lv_event_t* e) {
    auto* self = static_cast<TabletGui*>(lv_event_get_user_data(e));
    lv_keyboard_set_textarea(self->_mdiKeyboard, lv_event_get_target_obj(e));
}

void TabletGui::onMdiPlayClick(lv_event_t* e) {
    auto*       self = static_cast<TabletGui*>(lv_event_get_user_data(e));
    lv_obj_t*   box   = static_cast<lv_obj_t*>(lv_obj_get_user_data(lv_event_get_target_obj(e)));
    const char* text  = lv_textarea_get_text(box);
    if (text && *text) {
        self->sendCommand(text);
    }
}

// ============================================================================
// Probe pane -- see its header comment. The settings and the G-code they
// generate are in ProbeCommands.cpp; this is their UI.
// ============================================================================

namespace {
    constexpr char        kProbeAxisLetters[3] = { 'X', 'Y', 'Z' };
    const char* const     kBoreAxisChoices[3]  = { "X", "Y", "XY" };
    // Save/Load locations, indexed like _probeSaveVolLabels
    const char* const     kProbeVolumeNames[2] = { "Flash", "SD" };
    const char* const     kProbeVolumeDirs[2]  = { "/localfs/probe", "/sd/probe" };

    // Filename keyboard: letters, digits, _ and -, with LVGL's own "abc"/
    // "ABC" keys switching between these two maps -- lv_keyboard handles
    // those itself, as the Shift key.
    const char* const kProbeNameMapUpper[] = {
        "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", LV_SYMBOL_BACKSPACE, "\n",
        "Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P", "\n",
        "A", "S", "D", "F", "G", "H", "J", "K", "L", "_", "\n",
        "abc", "Z", "X", "C", "V", "B", "N", "M", "-", "\n",
        LV_SYMBOL_LEFT, LV_SYMBOL_RIGHT, "",
    };
    const char* const kProbeNameMapLower[] = {
        "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", LV_SYMBOL_BACKSPACE, "\n",
        "q", "w", "e", "r", "t", "y", "u", "i", "o", "p", "\n",
        "a", "s", "d", "f", "g", "h", "j", "k", "l", "_", "\n",
        "ABC", "z", "x", "c", "v", "b", "n", "m", "-", "\n",
        LV_SYMBOL_LEFT, LV_SYMBOL_RIGHT, "",
    };
    // One entry per button above (11+10+10+9+2 = 42), which
    // lv_keyboard_set_map() requires -- see mdiKeyboardCtrlMap's comment
    #define W1 LV_BUTTONMATRIX_CTRL_WIDTH_1
    #define WS ((lv_buttonmatrix_ctrl_t)(LV_BUTTONMATRIX_CTRL_WIDTH_1 | LV_KEYBOARD_CTRL_BUTTON_FLAGS))
    const lv_buttonmatrix_ctrl_t kProbeNameCtrlMap[42] = {
        W1, W1, W1, W1, W1, W1, W1, W1, W1, W1, WS,
        W1, W1, W1, W1, W1, W1, W1, W1, W1, W1,
        W1, W1, W1, W1, W1, W1, W1, W1, W1, W1,
        WS, W1, W1, W1, W1, W1, W1, W1, W1,
        WS, WS,
    };
    #undef W1
    #undef WS
}  // namespace

void TabletGui::buildProbe(lv_obj_t* screen) {
    static constexpr int panel_margin = 2;
    // Below the DRO bar, same top_gap as Spindle -- see its own comment
    // on why the panel's height then needs to subtract that same gap
    // back out to land its bottom edge exactly on the jog+files area's
    // own bottom edge, rather than overlapping into whatever's next
    // (here, the toolpath/messages area).
    static constexpr int top_gap          = 6;
    int                  panel_top_margin = _droBottomY + top_gap;
    int                  panel_w          = WIDTH - panel_margin * 2;
    // Matches buildJogBar()'s jog_bar_h (172) + buildFiles()'s
    // files_bar_h (380) combined, minus top_gap -- same reasoning as the
    // Spindle pane's own panel_h, just covering two docked areas instead
    // of one since this panel needs the extra room for its axis/param
    // controls.
    static constexpr int panel_h = 172 + 380 - top_gap;
    _probePanel                  = make_area(_overlay, panel_margin, panel_top_margin, panel_w, panel_h, _theme.numpad_bg);
    lv_obj_remove_flag(_probePanel, LV_OBJ_FLAG_SCROLLABLE);

    // Matches the Spindle pane's title strip size/font. The Edge/Bore
    // operation selector sits here too -- the selector row below is
    // already full with Edge's mode and axis buttons.
    static constexpr int topRowH      = 40;
    static constexpr int closeBtnSize = 32;
    make_area(_probePanel, 0, 0, panel_w, topRowH, _theme.files_bg);
    lv_obj_t* probeTitle = make_label(_probePanel, 12, (topRowH - 32) / 2, 200, 32, "Probe Wizard", _f28);
    lv_obj_set_style_text_color(probeTitle, lv_color_black(), 0);
    static const char* const kProbeOpLabels[2] = { "Edge", "Bore" };
    for (int i = 0; i < 2; i++) {
        lv_obj_t* btn = lv_obj_get_parent(
            make_button(kProbeOpLabels[i], _probePanel, 240 + i * 98, (topRowH - closeBtnSize) / 2, 90, closeBtnSize, _f20, &TabletGui::onProbeOpClick));
        lv_obj_set_user_data(btn, (void*)(intptr_t)i);
        _probeOpButtons[i] = btn;
    }
    make_button(LV_SYMBOL_DOWN,
                _probePanel,
                panel_w - closeBtnSize - 8,
                (topRowH - closeBtnSize) / 2,
                closeBtnSize,
                closeBtnSize,
                _f20,
                &TabletGui::onProbeCloseClick);

    static constexpr int leftX      = 20;
    int                  contentTop = topRowH + 20;

    // ---- Selector row. Edge: coordinate mode (G53 machine target, G91
    // relative distance, G90 absolute target) and axis, with direction
    // just the sign of Distance. Bore: X, Y, or XY, and the Zero WCS
    // toggle. Only one operation's buttons are shown at a time -- see
    // updateProbeModeUI(). ----
    static constexpr int     topRowSelH          = 48;
    static constexpr int     modeBtnW            = 100;
    static constexpr int     modeGap             = 8;
    static constexpr int     groupGap            = 100;
    static constexpr int     axisBtnW            = 70;
    static constexpr int     axisGap             = 8;
    int                      topSelY             = contentTop;
    static const char* const kProbeModeLabels[3] = { "G53 mpos", "G91 rel", "G90 abs" };
    for (int i = 0; i < 3; i++) {
        lv_obj_t* btn = lv_obj_get_parent(make_button(
            kProbeModeLabels[i], _probePanel, leftX + i * (modeBtnW + modeGap), topSelY, modeBtnW, topRowSelH, _f18, &TabletGui::onProbeModeClick));
        lv_obj_set_user_data(btn, (void*)(intptr_t)i);
        _probeModeButtons[i] = btn;
    }
    int axisGroupX = leftX + 3 * modeBtnW + 2 * modeGap + groupGap;
    for (int i = 0; i < 3; i++) {
        char      text[2] = { kProbeAxisLetters[i], '\0' };
        lv_obj_t* btn     = lv_obj_get_parent(make_button(
            text, _probePanel, axisGroupX + i * (axisBtnW + axisGap), topSelY, axisBtnW, topRowSelH, _f24, &TabletGui::onProbeAxisSelectClick));
        lv_obj_set_user_data(btn, (void*)(intptr_t)i);
        _probeAxisButtons[i] = btn;
    }
    for (int i = 0; i < 3; i++) {
        lv_obj_t* btn = lv_obj_get_parent(make_button(
            kBoreAxisChoices[i], _probePanel, leftX + i * (axisBtnW + axisGap), topSelY, axisBtnW, topRowSelH, _f24, &TabletGui::onProbeBoreAxisClick));
        lv_obj_set_user_data(btn, (void*)(intptr_t)i);
        _probeBoreAxisButtons[i] = btn;
    }
    _probeZeroBtn = lv_obj_get_parent(make_button(
        "Zero WCS", _probePanel, leftX + 3 * (axisBtnW + axisGap) + groupGap, topSelY, 140, topRowSelH, _f20, &TabletGui::onProbeZeroClick));
    int topSelBottom = topSelY + topRowSelH;

    // ---- Rate / Distance / Retract / Thickness columns (Search and Tip
    // Dia in Bore), header above value, with a Fast row and a Slow row.
    // "Slow" is itself a button toggling the second, slower probe. No unit
    // shown -- mm vs in depends on $13. Row 2 shares row 1's headers. ----
    static constexpr int labelColW    = 60;
    static constexpr int labelGap     = 10;
    static constexpr int paramsStartX = leftX + labelColW + labelGap;
    static constexpr int colGap       = 20;
    static constexpr int colW         = 155;
    static constexpr int headerH      = 22;
    static constexpr int valueH       = 52;
    static constexpr int headerGap    = 4;
    static constexpr int rowGap2      = 14;
    int                  headerY1     = topSelBottom + 12;
    int                  valueY1      = headerY1 + headerH + headerGap;
    int                  valueY2      = valueY1 + valueH + rowGap2;
    int                  rowBottom2   = valueY2 + valueH;

    static const char* const kHeaders[4] = { "Rate", "Distance", "Retract", "Thickness" };
    for (int col = 0; col < 4; col++) {
        int       x      = paramsStartX + col * (colW + colGap);
        lv_obj_t* header = make_label(_probePanel, x, headerY1, colW, headerH, kHeaders[col], _f20);
        if (col == 1) {
            _probeDistWordLabel = header;
        } else if (col == 3) {
            _probeThicknessWordLabel = header;
        }
        for (int row = 0; row < 2; row++) {
            // Labels are filled in by updateProbeModeUI()
            lv_obj_t* label = make_button("", _probePanel, x, row ? valueY2 : valueY1, colW, valueH, _f24, &TabletGui::onProbeValueClick);
            lv_obj_t* btn   = lv_obj_get_parent(label);
            lv_obj_set_user_data(btn, (void*)(intptr_t)(row * 4 + col));
            _probeValueLabels[row][col] = label;
            _probeValueBtns[row][col]   = btn;
        }
    }
    make_label(_probePanel, leftX, valueY1, labelColW, valueH, "Fast", _f20);
    _probeSlowToggleBtn =
        lv_obj_get_parent(make_button("Slow", _probePanel, leftX, valueY2, labelColW, valueH, _f20, &TabletGui::onProbeSlowToggleClick));

    // ---- Command preview, with Send/Save/Load to its right. Send
    // dispatches exactly what the preview shows -- both come from
    // buildProbeCommands(). An XY Bore with the slow probe is ~25 lines,
    // so the preview scrolls. ----
    int                  previewY   = rowBottom2 + 12;
    static constexpr int previewH   = 150;
    static constexpr int sendBtnW   = 140;
    static constexpr int sendGap    = 16;
    int                  previewW   = panel_w - 2 * leftX - sendGap - sendBtnW;
    lv_obj_t*            previewBox = make_area(_probePanel, leftX, previewY, previewW, previewH, _theme.highlight_bg);
    lv_obj_add_flag(previewBox, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(previewBox, LV_SCROLLBAR_MODE_AUTO);
    lv_obj_set_style_pad_all(previewBox, 6, 0);
    _probePreviewLabel = lv_label_create(previewBox);
    lv_label_set_long_mode(_probePreviewLabel, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(_probePreviewLabel, previewW - 20);
    lv_obj_set_height(_probePreviewLabel, LV_SIZE_CONTENT);
    lv_obj_set_style_text_font(_probePreviewLabel, _f18, 0);
    lv_obj_set_style_text_color(_probePreviewLabel, _theme.fg, 0);

    static constexpr int btnH   = 44;
    static constexpr int btnGap = 8;
    int                  btnX   = leftX + previewW + sendGap;
    int                  btnY   = previewY + (previewH - (3 * btnH + 2 * btnGap)) / 2;
    _probeSendBtn = lv_obj_get_parent(make_button(LV_SYMBOL_PLAY, _probePanel, btnX, btnY, sendBtnW, btnH, _f28, &TabletGui::onProbeSendClick));
    _probeSaveBtn = lv_obj_get_parent(
        make_button("Save", _probePanel, btnX, btnY + btnH + btnGap, sendBtnW, btnH, _f24, &TabletGui::onProbeSaveClick));
    _probeLoadBtn = lv_obj_get_parent(
        make_button("Load", _probePanel, btnX, btnY + 2 * (btnH + btnGap), sendBtnW, btnH, _f24, &TabletGui::onProbeLoadClick));

    // ---- Result readout, below the preview. Only updated by
    // executeProbe()/probe_failed()/probe_succeeded(). "Saved/Loaded
    // <file>" sits at the right of its heading, under Load. ----
    int resultY = previewY + previewH + 10;

    _probeIndicator = lv_obj_create(_probePanel);
    lv_obj_set_size(_probeIndicator, 20, 20);
    lv_obj_set_pos(_probeIndicator, leftX, resultY);
    lv_obj_set_style_radius(_probeIndicator, 10, 0);
    lv_obj_set_style_bg_color(_probeIndicator, _theme.gray, 0);
    lv_obj_set_style_border_width(_probeIndicator, _theme.border_width, 0);
    lv_obj_set_style_border_color(_probeIndicator, _theme.border_color, 0);
    lv_obj_remove_flag(_probeIndicator, LV_OBJ_FLAG_SCROLLABLE);

    make_label(_probePanel, leftX + 32, resultY - 4, 300, 28, "PROBE RESULT", _f24);
    _probeFileMsg = make_label(_probePanel, panel_w - leftX - 420, resultY - 2, 420, 24, "", _f18);
    lv_obj_set_style_text_align(_probeFileMsg, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_style_text_color(_probeFileMsg, _theme.green, 0);

    // Two lines: Bore's result puts SUCCESS and the center on the first
    static constexpr int resultBoxH = 64;
    lv_obj_t*            resultBox  = make_area(_probePanel, leftX, resultY + 34, panel_w - 2 * leftX, resultBoxH, _theme.highlight_bg);
    _probeResultLabel               = make_label(resultBox, 0, 0, panel_w - 2 * leftX, resultBoxH, "No probe data", _f24);
    _probeResultBottomY             = resultY + 34 + resultBoxH;

    updateProbeModeUI();
    updateProbePreview();

    lv_obj_add_flag(_probePanel, LV_OBJ_FLAG_HIDDEN);

    buildProbeSave(screen);
    buildProbeLoad(screen);
}

void TabletGui::showProbePane() {
    collapseExpandedPanels();
    lv_obj_remove_flag(_probePanel, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(_overlay);
    lv_obj_move_foreground(_probePanel);
    updateProbePreview();
}

void TabletGui::hideProbePane() {
    lv_obj_add_flag(_probeSavePanel, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(_probeLoadPanel, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(_probePanel, LV_OBJ_FLAG_HIDDEN);
}

void TabletGui::onProbeCloseClick(lv_event_t* e) {
    static_cast<TabletGui*>(lv_event_get_user_data(e))->hideProbePane();
}

namespace {
    int userIndex(lv_event_t* e) {
        return (int)(intptr_t)lv_obj_get_user_data(lv_event_get_target_obj(e));
    }
}

void TabletGui::onProbeOpClick(lv_event_t* e) {
    auto* self    = static_cast<TabletGui*>(lv_event_get_user_data(e));
    self->_probe.op = userIndex(e) ? ProbeSettings::Op::Bore : ProbeSettings::Op::Edge;
    self->updateProbeModeUI();
    self->updateProbePreview();
}

void TabletGui::onProbeModeClick(lv_event_t* e) {
    auto* self      = static_cast<TabletGui*>(lv_event_get_user_data(e));
    self->_probe.mode = static_cast<ProbeSettings::Mode>(userIndex(e));
    self->updateProbeModeUI();
    self->updateProbePreview();
}

void TabletGui::onProbeAxisSelectClick(lv_event_t* e) {
    auto* self      = static_cast<TabletGui*>(lv_event_get_user_data(e));
    self->_probe.axis = kProbeAxisLetters[userIndex(e)];
    self->updateProbeModeUI();
    self->updateProbePreview();
}

void TabletGui::onProbeBoreAxisClick(lv_event_t* e) {
    auto* self          = static_cast<TabletGui*>(lv_event_get_user_data(e));
    self->_probe.boreAxes = kBoreAxisChoices[userIndex(e)];
    self->updateProbeModeUI();
    self->updateProbePreview();
}

void TabletGui::onProbeZeroClick(lv_event_t* e) {
    auto* self         = static_cast<TabletGui*>(lv_event_get_user_data(e));
    self->_probe.zeroWcs = !self->_probe.zeroWcs;
    self->updateProbeModeUI();
    self->updateProbePreview();
}

void TabletGui::onProbeSlowToggleClick(lv_event_t* e) {
    auto* self      = static_cast<TabletGui*>(lv_event_get_user_data(e));
    self->_probe.slow = !self->_probe.slow;
    self->updateProbeModeUI();
    self->updateProbePreview();
}

void TabletGui::onProbeSendClick(lv_event_t* e) {
    static_cast<TabletGui*>(lv_event_get_user_data(e))->executeProbe();
}

// The setting shown in a value button: Bore's Search and Tip Dia take the
// fast row's Distance and Thickness columns
std::string* TabletGui::probeValueField(int row, int col) {
    bool bore = _probe.op == ProbeSettings::Op::Bore;
    if (row == 0) {
        switch (col) {
            case 0:
                return &_probe.feed;
            case 1:
                return bore ? &_probe.search : &_probe.dist;
            case 2:
                return &_probe.retract;
            default:
                return bore ? &_probe.tip : &_probe.thickness;
        }
    }
    switch (col) {
        case 0:
            return &_probe.feed2;
        case 1:
            return &_probe.dist2;
        case 2:
            return &_probe.retract2;
        default:
            return &_probe.thickness2;
    }
}

// Highlights the selected operation/mode/axis buttons, shows only the
// current operation's selector buttons, relabels the column headers, fills
// in the value buttons, and grays out fields the current settings don't
// use.
void TabletGui::updateProbeModeUI() {
    bool bore     = _probe.op == ProbeSettings::Op::Bore;
    bool relative = _probe.mode == ProbeSettings::Mode::Relative;
    auto highlight = [&](lv_obj_t* btn, bool on) {
        lv_obj_set_style_bg_color(btn, on ? _theme.highlight_bg : _theme.bg, 0);
    };

    for (int i = 0; i < 2; i++) {
        highlight(_probeOpButtons[i], (i == 1) == bore);
    }
    for (int i = 0; i < 3; i++) {
        highlight(_probeModeButtons[i], i == (int)_probe.mode);
        highlight(_probeAxisButtons[i], kProbeAxisLetters[i] == _probe.axis);
        highlight(_probeBoreAxisButtons[i], _probe.boreAxes == kBoreAxisChoices[i]);
        set_flag(_probeModeButtons[i], LV_OBJ_FLAG_HIDDEN, bore);
        set_flag(_probeAxisButtons[i], LV_OBJ_FLAG_HIDDEN, bore);
        set_flag(_probeBoreAxisButtons[i], LV_OBJ_FLAG_HIDDEN, !bore);
    }
    highlight(_probeZeroBtn, _probe.zeroWcs);
    set_flag(_probeZeroBtn, LV_OBJ_FLAG_HIDDEN, !bore);
    highlight(_probeSlowToggleBtn, _probe.slow);

    lv_label_set_text(_probeDistWordLabel, bore ? "Search" : relative ? "Distance" : "Target");
    lv_label_set_text(_probeThicknessWordLabel, bore ? "Tip Dia" : "Thickness");

    // Which fields the current settings use. Edge: the fast thickness is
    // replaced by the slow one when the slow probe runs (its value is
    // kept). Bore: Retract only backs off before a slow re-probe, and the
    // slow probe is followed by a G53 move rather than a retract or
    // thickness.
    bool used[2][4] = {
        { true, true, !bore || _probe.slow, bore || !_probe.slow },
        { _probe.slow, _probe.slow, _probe.slow && !bore, _probe.slow && !bore },
    };
    for (int row = 0; row < 2; row++) {
        for (int col = 0; col < 4; col++) {
            lv_label_set_text(_probeValueLabels[row][col], probeValueField(row, col)->c_str());
            lv_obj_set_style_bg_color(_probeValueBtns[row][col], used[row][col] ? _theme.bg : _theme.disabled_bg, 0);
            set_flag(_probeValueBtns[row][col], LV_OBJ_FLAG_CLICKABLE, used[row][col]);
        }
    }
    lv_obj_set_style_text_color(_probeThicknessWordLabel, used[0][3] ? _theme.fg : _theme.gray, 0);
}

// Refreshes the preview and Send/Save; called on every settings change,
// so it also clears the "Saved/Loaded <file>" message
void TabletGui::updateProbePreview() {
    if (!_probePreviewLabel) {
        return;
    }
    setProbeFileMsg("");
    auto cmds = buildProbeCommands(_probe);
    for (lv_obj_t* btn : { _probeSendBtn, _probeSaveBtn }) {
        if (btn) {
            lv_obj_set_style_bg_color(btn, cmds.empty() ? _theme.disabled_bg : (btn == _probeSendBtn ? _theme.green : _theme.bg), 0);
            set_flag(btn, LV_OBJ_FLAG_CLICKABLE, !cmds.empty());
        }
    }
    std::string text;
    for (auto& c : cmds) {
        if (!text.empty()) {
            text += "\n";
        }
        text += c;
    }
    lv_label_set_text(_probePreviewLabel, text.empty() ? probeCommandsError(_probe).c_str() : text.c_str());
}

void TabletGui::setProbeFileMsg(const std::string& text) {
    if (_probeFileMsg) {
        lv_label_set_text(_probeFileMsg, text.c_str());
    }
}

void TabletGui::onProbeValueClick(lv_event_t* e) {
    auto* self = static_cast<TabletGui*>(lv_event_get_user_data(e));
    int   idx  = userIndex(e);
    int   row  = idx / 4;
    int   col  = idx % 4;

    std::string* value = self->probeValueField(row, col);
    lv_obj_t*    label = self->_probeValueLabels[row][col];
    // Distance/Target is 6 digits: in G90/G53 mode it is a signed
    // coordinate, and machine coordinates can run well past 4 digits
    static constexpr int kMaxDigits[4] = { 5, 6, 4, 5 };

    // Centered in the space below the result box, floating over the
    // panel in _overlay -- see NumEntry::build()'s comment on why a panel
    // can't reliably host a child positioned outside its own bounds.
    static constexpr int numEntryW = 600;
    static constexpr int numEntryH = 330;
    int                  panel_w   = lv_obj_get_width(self->_probePanel);
    int                  panel_h   = lv_obj_get_height(self->_probePanel);
    int                  panel_x   = lv_obj_get_x(self->_probePanel);
    int                  panel_y   = lv_obj_get_y(self->_probePanel);
    int                  spaceH    = panel_h - self->_probeResultBottomY;
    self->_numEntry.attach(
        [self, value, label](const std::string& text) {
            *value = text;
            lv_label_set_text(label, text.c_str());
            self->updateProbePreview();
        },
        [value]() { return *value; },
        kMaxDigits[col],
        lv_event_get_target_obj(e),
        self->_overlay,
        panel_x + (panel_w - numEntryW) / 2,
        panel_y + self->_probeResultBottomY + (spaceH - numEntryH) / 2);
}

// Dispatches exactly the command sequence the preview is showing
void TabletGui::executeProbe() {
    auto cmds = buildProbeCommands(_probe);
    if (cmds.empty()) {
        lv_label_set_text(_probeResultLabel, "Error: invalid feed rate or distance");
        return;
    }
    setProbeFileMsg("");

    bool bore       = _probe.op == ProbeSettings::Op::Bore;
    _lastProbedAxis = bore ? '\0' : _probe.axis;
    _probeTouchTags = probeTouchTags(cmds);
    _probeTouches.clear();
    _probePending = _probeTouchTags.size();

    std::string status = bore ? "Probing bore " + _probe.boreAxes + "..." : std::string("Probing ") + _probe.axis + "...";
    lv_label_set_text(_probeResultLabel, status.c_str());
    lv_obj_set_style_bg_color(_probeIndicator, _theme.gray, 0);

    // Armed here for the first report; handleLine() re-arms it for the
    // rest -- see _probePending
    _grbl.begin_probing();
    for (auto& cmd : cmds) {
        sendCommand(cmd);
    }
}

// Records a Bore touch. A later touch of the same wall (the slow re-probe)
// replaces the earlier one. After the last, shows the center and size per
// axis, in machine coordinates, like the WebUI's Probe Wizard.
void TabletGui::boreProbeResult(const std::vector<float>& mpos) {
    size_t total = _probeTouchTags.size();
    size_t index = total - _probePending;
    if (_probePending > 0) {
        _probePending--;
    }
    if (index < total) {
        const std::string& tag  = _probeTouchTags[index];
        int                axis = tag[0] - 'X';
        if (axis >= 0 && axis < (int)mpos.size()) {
            _probeTouches[tag] = mpos[axis];
        }
    }
    char buf[160];
    if (_probePending > 0) {
        snprintf(buf, sizeof(buf), "Probing bore %s... %d of %d touches", _probe.boreAxes.c_str(), (int)(total - _probePending), (int)total);
        lv_label_set_text(_probeResultLabel, buf);
        return;
    }
    double      tip = std::fabs(ProbeSettings::num(_probe.tip));
    std::string centers, sizes;
    for (char axis : _probe.boreAxes) {
        auto m = _probeTouches.find(std::string(1, axis) + "-");
        auto p = _probeTouches.find(std::string(1, axis) + "+");
        if (m == _probeTouches.end() || p == _probeTouches.end()) {
            continue;
        }
        snprintf(buf, sizeof(buf), "  %c %.3f", axis, (m->second + p->second) / 2);
        centers += buf;
        snprintf(buf, sizeof(buf), "  %c %.3f", axis, p->second - m->second + tip);
        sizes += buf;
    }
    std::string text = "SUCCESS  Center (mpos)" + centers + "\nSize" + sizes;
    lv_label_set_text(_probeResultLabel, text.c_str());
    lv_obj_set_style_bg_color(_probeIndicator, _theme.green, 0);
}

// ============================================================================
// Probe Save/Load -- see the header comment on why these use the
// filesystem directly rather than $-commands.
// ============================================================================

void TabletGui::buildProbeSave(lv_obj_t* screen) {
    // Covers the Probe pane exactly. Its coordinates are only computed by
    // a layout pass.
    lv_obj_update_layout(_probePanel);
    int panel_x = lv_obj_get_x(_probePanel);
    int panel_y = lv_obj_get_y(_probePanel);
    int panel_w = lv_obj_get_width(_probePanel);
    int panel_h = lv_obj_get_height(_probePanel);
    _probeSavePanel = make_area(_overlay, panel_x, panel_y, panel_w, panel_h, _theme.numpad_bg);
    lv_obj_remove_flag(_probeSavePanel, LV_OBJ_FLAG_SCROLLABLE);

    static constexpr int topRowH = 40;
    make_area(_probeSavePanel, 0, 0, panel_w, topRowH, _theme.files_bg);
    lv_obj_t* title = make_label(_probeSavePanel, 12, (topRowH - 32) / 2, 220, 32, "Save Probe", _f28);
    lv_obj_set_style_text_color(title, lv_color_black(), 0);

    static constexpr int leftX  = 20;
    static constexpr int labelW = 130;
    int                  rowY   = topRowH + 16;
    make_label(_probeSavePanel, leftX, rowY, labelW, 52, "Filename", _f24);
    _probeSaveText = lv_textarea_create(_probeSavePanel);
    lv_textarea_set_one_line(_probeSaveText, true);
    lv_obj_set_pos(_probeSaveText, leftX + labelW + 10, rowY);
    lv_obj_set_size(_probeSaveText, panel_w - 2 * leftX - labelW - 10, 52);
    lv_obj_set_scrollbar_mode(_probeSaveText, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_style_text_font(_probeSaveText, _f28, 0);
    lv_obj_set_style_bg_color(_probeSaveText, _theme.highlight_bg, 0);
    lv_obj_set_style_text_color(_probeSaveText, _theme.fg, 0);
    lv_obj_set_style_border_color(_probeSaveText, _theme.border_color, 0);
    lv_obj_set_style_bg_color(_probeSaveText, lv_color_white(), LV_PART_CURSOR);
    lv_obj_set_style_bg_opa(_probeSaveText, LV_OPA_COVER, LV_PART_CURSOR);
    // Any edit cancels a pending Overwrite confirmation
    lv_obj_add_event_cb(_probeSaveText, &TabletGui::onProbeSaveKeyboardChanged, LV_EVENT_VALUE_CHANGED, this);

    _probeSaveStatus = make_label(_probeSavePanel, leftX, rowY + 60, panel_w - 2 * leftX, 28, "", _f20);
    lv_obj_set_style_text_align(_probeSaveStatus, LV_TEXT_ALIGN_LEFT, 0);
    lv_obj_set_style_text_color(_probeSaveStatus, _theme.red, 0);

    // Cancel / Save Flash / Save SD along the bottom, keyboard above them
    static constexpr int btnH = 56;
    int                  btnY = panel_h - btnH - 12;
    int                  btnW = (panel_w - 2 * leftX - 2 * 12) / 3;
    make_button("Cancel", _probeSavePanel, leftX, btnY, btnW, btnH, _f24, &TabletGui::onProbeSaveCancelClick);
    for (int i = 0; i < 2; i++) {
        lv_obj_t* label = make_button(std::string("Save ") + kProbeVolumeNames[i],
                                      _probeSavePanel,
                                      leftX + (i + 1) * (btnW + 12),
                                      btnY,
                                      btnW,
                                      btnH,
                                      _f24,
                                      &TabletGui::onProbeSaveVolumeClick);
        lv_obj_t* btn   = lv_obj_get_parent(label);
        lv_obj_set_user_data(btn, (void*)(intptr_t)i);
        lv_obj_set_style_bg_color(btn, _theme.green, 0);
        _probeSaveVolLabels[i] = label;
    }

    int kbY = rowY + 96;
    _probeSaveKeyboard = lv_keyboard_create(_probeSavePanel);
    // See buildMdi()'s comment on lv_keyboard_create()'s persistent align
    lv_obj_set_style_align(_probeSaveKeyboard, LV_ALIGN_TOP_LEFT, 0);
    lv_keyboard_set_map(_probeSaveKeyboard, LV_KEYBOARD_MODE_TEXT_UPPER, kProbeNameMapUpper, kProbeNameCtrlMap);
    lv_keyboard_set_map(_probeSaveKeyboard, LV_KEYBOARD_MODE_TEXT_LOWER, kProbeNameMapLower, kProbeNameCtrlMap);
    lv_keyboard_set_mode(_probeSaveKeyboard, LV_KEYBOARD_MODE_TEXT_UPPER);
    lv_keyboard_set_popovers(_probeSaveKeyboard, false);
    lv_obj_set_pos(_probeSaveKeyboard, leftX, kbY);
    lv_obj_set_size(_probeSaveKeyboard, panel_w - 2 * leftX, btnY - kbY - 12);
    lv_keyboard_set_textarea(_probeSaveKeyboard, _probeSaveText);
    // Styled like the MDI keyboard
    lv_obj_set_style_bg_opa(_probeSaveKeyboard, 0, LV_PART_MAIN);
    lv_obj_set_style_border_width(_probeSaveKeyboard, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(_probeSaveKeyboard, 4, LV_PART_MAIN);
    lv_obj_set_style_bg_color(_probeSaveKeyboard, _theme.bg, LV_PART_ITEMS);
    lv_obj_set_style_bg_opa(_probeSaveKeyboard, LV_OPA_COVER, LV_PART_ITEMS);
    lv_obj_set_style_border_color(_probeSaveKeyboard, _theme.border_color, LV_PART_ITEMS);
    lv_obj_set_style_border_width(_probeSaveKeyboard, _theme.border_width, LV_PART_ITEMS);
    lv_obj_set_style_radius(_probeSaveKeyboard, _theme.radius, LV_PART_ITEMS);
    lv_obj_set_style_text_color(_probeSaveKeyboard, _theme.fg, LV_PART_ITEMS);
    lv_obj_set_style_text_font(_probeSaveKeyboard, _f24, LV_PART_ITEMS);

    lv_obj_add_flag(_probeSavePanel, LV_OBJ_FLAG_HIDDEN);
}

void TabletGui::onProbeSaveClick(lv_event_t* e) {
    auto* self = static_cast<TabletGui*>(lv_event_get_user_data(e));
    if (buildProbeCommands(self->_probe).empty()) {
        return;
    }
    lv_textarea_set_text(self->_probeSaveText, self->_probeSaveName.c_str());
    lv_keyboard_set_mode(self->_probeSaveKeyboard, LV_KEYBOARD_MODE_TEXT_UPPER);
    self->resetProbeOverwrite();
    lv_obj_remove_flag(self->_probeSavePanel, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(self->_probeSavePanel);
}

void TabletGui::onProbeSaveCancelClick(lv_event_t* e) {
    lv_obj_add_flag(static_cast<TabletGui*>(lv_event_get_user_data(e))->_probeSavePanel, LV_OBJ_FLAG_HIDDEN);
}

void TabletGui::onProbeSaveKeyboardChanged(lv_event_t* e) {
    static_cast<TabletGui*>(lv_event_get_user_data(e))->resetProbeOverwrite();
}

void TabletGui::onProbeSaveVolumeClick(lv_event_t* e) {
    static_cast<TabletGui*>(lv_event_get_user_data(e))->saveProbeFile(userIndex(e));
}

// Restores the Save buttons' labels and clears the status, so an Overwrite
// confirmation never carries over to a different name
void TabletGui::resetProbeOverwrite() {
    _probeOverwritePath.clear();
    for (int i = 0; i < 2; i++) {
        lv_label_set_text(_probeSaveVolLabels[i], (std::string("Save ") + kProbeVolumeNames[i]).c_str());
    }
    lv_label_set_text(_probeSaveStatus, "");
}

void TabletGui::saveProbeFile(int volumeIdx) {
    auto status = [this](const std::string& text) { lv_label_set_text(_probeSaveStatus, text.c_str()); };

    std::string name = lv_textarea_get_text(_probeSaveText);
    while (!name.empty() && name.back() == ' ') {
        name.pop_back();
    }
    if (name.size() > 3 && (name.compare(name.size() - 3, 3, ".nc") == 0 || name.compare(name.size() - 3, 3, ".NC") == 0)) {
        name.erase(name.size() - 3);
    }
    bool valid = !name.empty();
    for (char c : name) {
        valid = valid && (std::isalnum((unsigned char)c) || c == '_' || c == '-');
    }
    if (!valid) {
        status("Name may contain only letters, digits, _ and -");
        return;
    }
    auto cmds = buildProbeCommands(_probe);
    if (cmds.empty()) {
        status("Nothing to save - the settings are not valid yet");
        return;
    }

    std::string dir      = kProbeVolumeDirs[volumeIdx];
    std::string fullName = dir + "/" + name + ".nc";
    try {
        std::error_code ec;
        FluidPath       dirPath { dir, LocalFS, ec };
        if (ec) {
            status(std::string("Cannot access ") + kProbeVolumeNames[volumeIdx] + ": " + ec.message());
            return;
        }
        stdfs::create_directory(dirPath, ec);  // Usually fails just because it exists
        if (stdfs::exists(dirPath / (name + ".nc"), ec) && _probeOverwritePath != fullName) {
            _probeOverwritePath = fullName;
            lv_label_set_text(_probeSaveVolLabels[volumeIdx], (std::string("Overwrite ") + kProbeVolumeNames[volumeIdx]).c_str());
            status(fullName + " already exists");
            return;
        }

        std::string content;
        for (auto& line : probeHeaderLines(_probe)) {
            content += line + "\n";
        }
        for (auto& line : cmds) {
            content += line + "\n";
        }
        auto      file = std::make_unique<FileStream>(fullName, "w");
        size_t    n    = file->write((const uint8_t*)content.data(), content.size());
        FluidPath path = file->fpath();
        file.reset();  // Closes the file before rehashing it
        if (n != content.size()) {
            status("Could not write " + fullName);
            return;
        }
        HashFS::rehash_file(path);
    } catch (const std::exception& ex) {
        status("Could not save " + fullName + ": " + ex.what());
        return;
    } catch (...) {
        status("Could not save " + fullName);
        return;
    }

    _probeSaveName = name;
    lv_obj_add_flag(_probeSavePanel, LV_OBJ_FLAG_HIDDEN);
    setProbeFileMsg("Saved " + fullName);
}

void TabletGui::buildProbeLoad(lv_obj_t* screen) {
    lv_obj_update_layout(_probePanel);
    int panel_x = lv_obj_get_x(_probePanel);
    int panel_y = lv_obj_get_y(_probePanel);
    int panel_w = lv_obj_get_width(_probePanel);
    int panel_h = lv_obj_get_height(_probePanel);
    _probeLoadPanel = make_area(_overlay, panel_x, panel_y, panel_w, panel_h, _theme.numpad_bg);
    lv_obj_remove_flag(_probeLoadPanel, LV_OBJ_FLAG_SCROLLABLE);

    static constexpr int topRowH = 40;
    make_area(_probeLoadPanel, 0, 0, panel_w, topRowH, _theme.files_bg);
    lv_obj_t* title = make_label(_probeLoadPanel, 12, (topRowH - 32) / 2, 220, 32, "Load Probe", _f28);
    lv_obj_set_style_text_color(title, lv_color_black(), 0);

    static constexpr int leftX = 20;
    static constexpr int btnH  = 56;
    int                  btnY  = panel_h - btnH - 12;
    _probeLoadStatus           = make_label(_probeLoadPanel, leftX, btnY - 36, panel_w - 2 * leftX, 28, "", _f20);
    lv_obj_set_style_text_align(_probeLoadStatus, LV_TEXT_ALIGN_LEFT, 0);
    lv_obj_set_style_text_color(_probeLoadStatus, _theme.red, 0);
    make_button("Cancel", _probeLoadPanel, panel_w - leftX - 200, btnY, 200, btnH, _f24, &TabletGui::onProbeLoadCancelClick);

    // Filled in by onProbeLoadClick(); scrolls if there are many files
    int listY      = topRowH + 12;
    _probeLoadList = make_area(_probeLoadPanel, leftX, listY, panel_w - 2 * leftX, btnY - 44 - listY, _theme.numpad_bg);
    lv_obj_add_flag(_probeLoadList, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(_probeLoadList, LV_SCROLLBAR_MODE_AUTO);

    lv_obj_add_flag(_probeLoadPanel, LV_OBJ_FLAG_HIDDEN);
}

// Lists the .nc files in both probe directories. A location that cannot be
// listed -- no SD card, or no probe directory yet -- contributes nothing.
void TabletGui::onProbeLoadClick(lv_event_t* e) {
    auto* self = static_cast<TabletGui*>(lv_event_get_user_data(e));
    lv_obj_clean(self->_probeLoadList);
    self->_probeLoadPaths.clear();

    for (const char* dir : kProbeVolumeDirs) {
        try {
            std::error_code ec;
            FluidPath       dirPath { dir, LocalFS, ec };
            if (ec) {
                continue;
            }
            std::vector<std::string> names;
            for (stdfs::directory_iterator it { dirPath, ec }, end; !ec && it != end; it.increment(ec)) {
                std::string name = it->path().filename().string();
                if (!it->is_directory(ec) && name.size() > 3 &&
                    (name.compare(name.size() - 3, 3, ".nc") == 0 || name.compare(name.size() - 3, 3, ".NC") == 0)) {
                    names.push_back(name);
                }
            }
            std::sort(names.begin(), names.end());
            for (auto& name : names) {
                self->_probeLoadPaths.push_back(std::string(dir) + "/" + name);
            }
        } catch (...) {
            // Unreadable location; skip it
        }
    }

    static constexpr int itemH = 48;
    int                  w     = lv_obj_get_width(self->_probeLoadList) - 20;
    for (size_t i = 0; i < self->_probeLoadPaths.size(); i++) {
        lv_obj_t* label = self->make_button(
            self->_probeLoadPaths[i], self->_probeLoadList, 0, (int)i * (itemH + 6), w, itemH, self->_f24, &TabletGui::onProbeLoadItemClick);
        lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_LEFT, 0);
        lv_obj_set_user_data(lv_obj_get_parent(label), (void*)(intptr_t)i);
    }
    lv_label_set_text(self->_probeLoadStatus,
                      self->_probeLoadPaths.empty() ? "No saved probes in /localfs/probe or /sd/probe" : "");
    lv_obj_remove_flag(self->_probeLoadPanel, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(self->_probeLoadPanel);
}

void TabletGui::onProbeLoadCancelClick(lv_event_t* e) {
    lv_obj_add_flag(static_cast<TabletGui*>(lv_event_get_user_data(e))->_probeLoadPanel, LV_OBJ_FLAG_HIDDEN);
}

void TabletGui::onProbeLoadItemClick(lv_event_t* e) {
    auto*       self = static_cast<TabletGui*>(lv_event_get_user_data(e));
    size_t      idx  = (size_t)userIndex(e);
    if (idx >= self->_probeLoadPaths.size()) {
        return;
    }
    const std::string& path = self->_probeLoadPaths[idx];

    // Only the settings comment at the top matters
    std::string text;
    try {
        FileStream file(path, "r");
        char       buf[256];
        int        n;
        while (text.size() < 2048 && (n = file.read(buf, sizeof(buf))) > 0) {
            text.append(buf, n);
        }
    } catch (...) {
        lv_label_set_text(self->_probeLoadStatus, ("Could not read " + path).c_str());
        return;
    }
    if (!applyProbeHeader(text, self->_probe)) {
        lv_label_set_text(self->_probeLoadStatus, (path + " is not a Probe Wizard file").c_str());
        return;
    }
    lv_obj_add_flag(self->_probeLoadPanel, LV_OBJ_FLAG_HIDDEN);
    self->updateProbeModeUI();
    self->updateProbePreview();
    // After updateProbePreview(), which clears it
    self->setProbeFileMsg("Loaded " + path);
    // Offer the same name when saving
    std::string name = path.substr(path.find_last_of('/') + 1);
    self->_probeSaveName = name.substr(0, name.size() - 3);
}

void TabletGui::buildNumpad(lv_obj_t* screen) {
    _numpad.build(*this, screen, _f28);
    _numEntry.build(*this, screen, _f28);
}

void TabletGui::finishStartup(lv_obj_t* screen) {
    lv_obj_update_layout(screen);

    // ---- Startup, matching gui.py's tail end ----
    // request_status_report() is deliberately NOT called here (unlike the
    // Python original's startup sequence): this runs during
    // LCDChannel::init(), called from Console.init() well before
    // config->load() -- see poll()'s comment for why sending a realtime
    // char this early crashes. sendCommand()/requestFileList() are safe
    // to call now since Channel::push() just queues non-realtime bytes;
    // poll()'s _starting branch sends the first status report once
    // `config` is actually ready.
    sendCommand("");  // flush junk
    // Probes /sd, /localfs, /macros in turn (see _fsProbeStep's comment)
    // before showing the real, initial listing -- not a plain
    // requestFileList() here.
    probeNextFs();
    set_disconnected_state();

    add_message("Welcome to FluidNC");
}
