#pragma once

// Ported from Tablet7's gui.py (waveshareteam Tablet7 project: a MicroPython
// LVGL tablet UI for a 7" 800x480 panel that talks to FluidNC over UART).
// Deliberately ported at the ORIGINAL 800x480 pixel coordinates, not
// rescaled for our 800x1280 panel -- a scaling pass is later work. Also
// deliberately a single class mirroring gui.py's single-file, flat
// module-level-globals structure (DRO/Numpad as nested classes here, same
// as gui.py's DRO class and its `from numpad import Numpad`).
//
// Command output (sendCommand()/sendRealtimeChar() in the Python) is
// wired to whatever LCDChannel it's attached to via that channel's
// push(), so typed/pressed commands flow back through FluidNC's normal
// input pipeline exactly as if a real external channel had sent them.
// Status/message input comes from GrblParser/FluidNCJsonParser, fed lines
// by LCDChannel::write().
//
// NOT ported: the custom cell-draw callbacks that zebra-stripe the
// file/gcode tables and right-align their size column -- cosmetic
// only, and would need LVGL's private lv_draw_task_t internals;
// deferred. (Macro buttons from preferences.json/macrocfg.json, once
// also not ported, are now handled a level below this class entirely --
// see Driver/macrofs.h -- so the file selector just sees them as an
// ordinary "/macros" filesystem.)
#include "GrblParser.h"
#include "FluidNCJsonParser.h"
#include "RealtimeCmd.h"
#include "ToolpathDisplayer.h"
#include "ToolpathProgram.h"

#include <lvgl.h>

#include <array>
#include <deque>
#include <functional>
#include <map>
#include <string>
#include <vector>

class LCDChannel;

class TabletGui : public GrblParserCallback, public FluidNCJsonCallback {
public:
    explicit TabletGui(LCDChannel& channel) : _channel(channel) {}

    // Builds all the widgets on `parent` (normally lv_screen_active()).
    // Call once, after LVGL itself is initialized.
    void build(lv_obj_t* parent);

    // Feeds one line of FluidNC output (no trailing newline) to the
    // parser. Returns true if it was recognized (matching
    // GrblParser::handle_message()'s contract) -- if false, the caller
    // should show it as a plain log line (this class does that itself
    // via add_message() for lines fed through handleLine()).
    bool handleLine(const std::string& line);

    // Periodic housekeeping: connection watchdog (ping/status-request
    // timing) and the elapsed-run-time display. Call regularly (e.g. from
    // the LVGL service task) -- ported from gui.py's main loop body
    // (fnc_is_connected()/set_disconnected_state()) and
    // GrblCallback.update_state()'s "Run" runtime-clock bookkeeping.
    void poll();

private:
    LCDChannel& _channel;

    GrblParser         _grbl { *this };
    FluidNCJsonParser   _json { *this };
    ToolpathDisplayer   _toolpathDisplayer;
    // Kept for expandMessages()/shrinkMessages(), which reparent
    // _messages between its docked spot (a child of _screen) and the
    // expanded overlay's panel.
    lv_obj_t* _screen = nullptr;

    // Y just below the DRO bar (set in build(), right after
    // buildDroBar()) -- buildMdi() sizes its panel to start here and
    // end at _messagesDockY, so it doesn't cover either the DRO bar
    // above or the messages pane below.
    int _droBottomY = 0;

    // ---- build() sections, run in this order (see build()'s body) ----
    // Each section that stacks vertically above the next (run bar -> DRO
    // bar -> jog overlay) takes the Y its own area starts at and returns
    // the Y just below it (its own top + height), so build() can just
    // accumulate a running cursor instead of each section separately
    // hardcoding where the previous one's bottom edge happens to be.
    int  buildRunBar(lv_obj_t* screen, int y);
    int  buildDroBar(lv_obj_t* screen, int y);
    int  buildJogBar(lv_obj_t* screen, int y);
    int  buildToolpath(lv_obj_t* screen, int y);
    int  buildMessages(lv_obj_t* screen, int y);
    int  buildFiles(lv_obj_t* screen, int y);
    void buildNumpad(lv_obj_t* screen);
    void finishStartup(lv_obj_t* screen);

    // ---- Toolpath visualizer / gcode-preview loading ----
    // Recursively fetches the loaded file's entire content, plus the
    // entire content of every file it $sd/run=/$localfs/run=-references
    // (recursively), each ONE AT A TIME (see _toolpathFetchingPath),
    // fully into memory (see ToolpathProgram.h's header comment). The
    // top-level file's content also drives the gcode-preview table (see
    // showFilePreview()) -- there's no separate small preview fetch
    // anymore, since fetching the whole file for the visualizer already
    // gets the preview table everything it needs, over the same fast
    // link. Once nothing is left to fetch, expandProgram() splices
    // everything together and the result goes to _toolpathDisplayer.
    //
    // Only one $File/ShowSome= request is ever outstanding: sendCommand()
    // returns immediately (queued locally) well before a request's
    // response actually comes back over the wire, so firing a second one
    // before the first's response arrives would make it impossible to
    // tell which response belongs to which -- see startToolpathLoad()'s
    // comment for the actual sequencing.
    // A queued sub-file fetch, remembering which line of which
    // already-fetched file referenced it -- so if the fetch comes back
    // with an error, that referencing line can be highlighted (see
    // onFileLines()/highlightGcodeLine()) when it's visible in the
    // gcode-preview table, i.e. when parentPath == _toolpathTopLevelPath.
    struct PendingSubFileFetch {
        std::string qualifiedPath;
        std::string parentPath;
        int         parentLine;
    };
    std::map<std::string, std::vector<std::string>> _toolpathFileCache;
    std::vector<PendingSubFileFetch>                 _toolpathFetchQueue;
    std::string                                       _toolpathTopLevelPath;  // key into _toolpathFileCache for the loaded file itself
    std::string                                       _toolpathFetchingPath;  // path currently in flight; empty = idle
    std::string                                       _toolpathFetchingParentPath;
    int                                                _toolpathFetchingParentLine = -1;

    void startToolpathLoad(const std::string& path);
    void continueToolpathLoad();
    void scanForSubFileRefs(const std::string& parentPath, const std::vector<std::string>& lines);

    // ---- GrblParserCallback ----
    void update_state(const GrblState& state) override;
    void update_modal(const GrblModal& modal) override;
    void refresh_files() override;
    void handle_soft_reset(const std::string& msg) override;
    void handle_hard_reset() override;
    void handle_error(const std::string& msg) override;
    void handle_ok() override {}
    void probe_failed(const std::string& msg) override;
    void probe_succeeded(const std::vector<float>& mpos) override;
    void handle_json(const std::string& msg) override;

    // ---- FluidNCJsonCallback ----
    void onFilesList(const std::vector<FileInfo>& files, const std::string& error) override;
    void onFileLines(int firstLine, const std::vector<std::string>& lines, const std::string& path,
                      const std::string& error) override;

    // ---- Output (Python's sendCommand()/sendRealtimeChar()) ----
    void sendCommand(const std::string& msg);
    void sendRealtimeChar(char c);

    // ---- DRO (ported from gui.py's DRO class) ----
    class DRO {
    public:
        DRO(TabletGui& owner, lv_obj_t* parent, char axis, int x, int y, int w, int h);

        void set(const std::string& value);
        std::string get() const;
        void home();
        void goto_(const std::string& value);
        void set_wco(const std::string& value);
        void highlight();
        void lowlight();
        void arm(bool armed);

        // Machine position, shown as plain text below the WPos box (no
        // button/border/background of its own -- see the constructor).
        void set_mpos(const std::string& value);

        char axis() const { return _axis; }

    private:
        TabletGui& _owner;
        char        _axis;
        lv_obj_t*   _button     = nullptr;
        lv_obj_t*   _label      = nullptr;
        lv_obj_t*   _mpos_label = nullptr;
        lv_color_t  _bg_color {};

        static void onClick(lv_event_t* e);
    };

    // ---- Numpad (ported from numpad.py) ----
    class Numpad {
    public:
        void build(TabletGui& owner, lv_obj_t* container, const lv_font_t* font);
        void attach(DRO& dro, int max_digits = 255);
        void detach();

    private:
        TabletGui*  _owner = nullptr;
        lv_obj_t*   _overlay    = nullptr;
        lv_obj_t*   _background = nullptr;
        lv_obj_t*   _display    = nullptr;
        DRO*        _dro        = nullptr;
        const lv_font_t* _font  = nullptr;
        int         _max_digits = 9;

        lv_obj_t* makeBasicButton(const char* text, int col, int row, lv_color_t color, bool clickable);
        void      makeButtons();
        void      show();
        void      hide();

        static void onButton(lv_event_t* e);
        void        handleButton(lv_obj_t* btn);
    };

    // ---- NumEntry (generic numeric-entry keypad -- same grid/button
    // shape as Numpad, minus its DRO-specific Goto/Home buttons, and
    // generalized via callbacks instead of a hardcoded DRO* target so
    // any plain numeric field (Tool/Speed on the Spindle pane, and
    // whatever else needs one later) can use it without being a DRO) ----
    class NumEntry {
    public:
        // container is the top-level screen -- just used to give
        // _overlay/_background somewhere to live before the first
        // attach() reparents them; see attach()'s own comment.
        void build(TabletGui& owner, lv_obj_t* container, const lv_font_t* font);
        // onSet receives the finished text when "Set" is tapped, then
        // detach()es. onGet (optional -- pass nullptr for none) supplies
        // the text "Get" loads into the display, e.g. the field's
        // current machine-reported value. target (optional -- pass
        // nullptr for none) gets a white border for as long as this is
        // attached to it, showing which on-screen field is the one this
        // keypad is currently editing. parent/x/y: this keypad is
        // reparented into `parent` (e.g. the pane the field being edited
        // lives on) and positioned at (x, y) in `parent`'s own local
        // coordinates -- lets each caller place it sensibly relative to
        // its own layout without this class needing to know about any
        // particular pane, and it's automatically drawn on top of
        // `parent`'s other children (newest child wins z-order) with no
        // manual raise needed.
        void attach(std::function<void(const std::string&)> onSet, std::function<std::string()> onGet, int max_digits, lv_obj_t* target,
                    lv_obj_t* parent, int x, int y);
        void detach();

    private:
        TabletGui*       _owner      = nullptr;
        lv_obj_t*        _overlay    = nullptr;
        lv_obj_t*        _background = nullptr;
        lv_obj_t*        _display    = nullptr;
        const lv_font_t* _font       = nullptr;
        int              _max_digits = 9;
        lv_obj_t*        _target     = nullptr;

        std::function<void(const std::string&)> _onSet;
        std::function<std::string()>            _onGet;

        lv_obj_t* makeBasicButton(const char* text, int col, int row, lv_color_t color, bool clickable);
        void      makeButtons();
        void      show();
        void      hide();

        static void onButton(lv_event_t* e);
        void        handleButton(lv_obj_t* btn);
    };

    // ---- Theme (dark_theme.py -- the only theme this port implements;
    // gui.py's own fallback chain (theme.py -> dark_theme.py ->
    // light_theme.py) ends up at dark_theme.py in this checkout anyway,
    // since theme.py just re-exports it) ----
    struct Theme {
        lv_color_t bg, fg, border_color, stripe_color;
        lv_color_t jog_bg, messages_bg, zeroing_bg, files_bg, dro_bg;
        lv_color_t scrollbar_bg, checked_bg, run_bg, disabled_bg, run_disabled_bg;
        lv_color_t numpad_bg, highlight_bg, placeholder_fg;
        lv_color_t red, green, yellow, gray;
        int        border_width = 1;
        int        radius       = 8;
    };
    Theme _theme;
    static Theme makeDarkTheme();

    // ---- Fonts (montserrat sizes gui.py loads) ----
    const lv_font_t* _f18 = &lv_font_montserrat_18;
    const lv_font_t* _f20 = &lv_font_montserrat_20;
    const lv_font_t* _f24 = &lv_font_montserrat_24;
    const lv_font_t* _f28 = &lv_font_montserrat_28;
    const lv_font_t* _f32 = &lv_font_montserrat_32;

    static constexpr int WIDTH = 800;
    // Shared with buildMessages(), so the expanded messages overlay's top
    // edge can clear the run bar (and its Start/Stop buttons) exactly,
    // rather than duplicating the number.
    static constexpr int kRunBarH = 70;
    // Height of the filesystem-selector row above _filestable/_gcode --
    // shared between buildFiles() and shrinkFiles(), which both need to
    // know where the docked tables start.
    static constexpr int kFsRowH     = 44;
    static constexpr int kFsBtnW     = 140;  // shared with expandFiles()/shrinkFiles()
    static constexpr int kFilterAllBtnW   = 60;  // shared with expandFiles()/shrinkFiles()
    static constexpr int kFilterGcodeBtnW = 80;  // shared with expandFiles()/shrinkFiles()
    // Combined width of the All+GCode pair, right-aligned (not simply
    // appended after /sd//localfs//macros) so it reads as a visually
    // separate control, not a fourth fs-selector option.
    static constexpr int kFilterGroupW = kFilterAllBtnW + 4 + kFilterGcodeBtnW;
    // Wider than the 8px gap elsewhere in this row -- GCode sits right
    // next to the expand/shrink button, and a fat-fingered tap meant for
    // one shouldn't land on the other.
    static constexpr int kFilterGroupGap = 15;

    // ---- Widget-building helpers (gui.py's make_area/basic_button/etc.) ----
    lv_obj_t* make_area(lv_obj_t* parent, int x, int y, int w, int h, lv_color_t color);
    // The border/radius/bg/font/text-color/text-align styling basic_style()
    // applies, without the absolute lv_obj_set_pos()/set_size() it also
    // does -- split out so grid-cell widgets (positioned via
    // lv_obj_set_grid_cell(), not x/y/w/h) can share it too. See
    // make_grid_button().
    void      style_widget(lv_obj_t* obj, const lv_font_t* font);
    void      basic_style(lv_obj_t* obj, int x, int y, int w, int h, const lv_font_t* font);
    lv_obj_t* basic_button(lv_obj_t* parent, int x, int y, int w, int h, const lv_font_t* font);
    lv_obj_t* interior_text(lv_obj_t* parent, const std::string& text);
    // Returns the inner label, matching gui.py's make_button(); the click
    // handler (if any) is attached to the containing button.
    lv_obj_t* make_button(const std::string& text, lv_obj_t* parent, int x, int y, int w, int h, const lv_font_t* font,
                           lv_event_cb_t cb = nullptr);
    lv_obj_t* make_label(lv_obj_t* parent, int x, int y, int w, int h, const std::string& text, const lv_font_t* font);
    lv_obj_t* make_dropdown(lv_obj_t* parent, int x, int y, int w, int h, const char* items, const lv_font_t* font, bool arrow);
    lv_obj_t* make_grid_button(const char* text, lv_obj_t* container, int col, int row, lv_event_cb_t cb = nullptr);
    lv_obj_t* make_message_box(lv_obj_t* parent, const std::string& placeholder, int x, int y, int w, int h,
                                const lv_font_t* font);
    static void set_flag(lv_obj_t* obj, lv_obj_flag_t flag, bool on);
    static std::string get_selected_str(lv_obj_t* dropdown);
    void select_menu_option(lv_obj_t* dropdown, const std::string& text);

    void add_message(const std::string& line);

    // ---- Run/Stop buttons (gui.py's make_run_button/set_left_button/etc.) ----
    lv_obj_t* _btnStart = nullptr;
    lv_obj_t* _btnStop  = nullptr;
    // gui.py's go_cb/stop_cb are set to different bound Python closures;
    // here they're just "which realtime/command action to run", since
    // every actual left/right-button action is one of a small fixed set.
    enum class RunAction { None, Unlock, StopAndRecover, Resume, Pause, RunFile };
    RunAction _leftAction  = RunAction::None;
    RunAction _rightAction = RunAction::None;
    void      set_run_button(lv_obj_t* btn, const lv_color_t* color, const std::string& text);
    void      set_left_button(const lv_color_t* color, const std::string& text, RunAction action);
    void      set_right_button(const lv_color_t* color, const std::string& text, RunAction action);
    void      runAction(RunAction action);
    static void onGoClick(lv_event_t* e);
    static void onStopClick(lv_event_t* e);

    // ---- Top bar ----
    lv_obj_t* _run_area  = nullptr;
    lv_obj_t* _state_name = nullptr;
    lv_obj_t* _runtime    = nullptr;
    lv_obj_t* _ddmenu     = nullptr;
    static void onMenuChanged(lv_event_t* e);

    // ---- DRO row ----
    lv_obj_t*             _dro_area = nullptr;
    lv_obj_t*             _units    = nullptr;
    std::vector<DRO*>     _dros;
    static void onToggleUnits(lv_event_t* e);

    // ---- Files ----
    lv_obj_t* _files_bar = nullptr;

    // ---- Zeroing row ----
    static void onZeroButton(lv_event_t* e);

    // ---- Jog grid ----
    lv_obj_t* _jogArea       = nullptr;
    lv_obj_t* _distance_mode = nullptr;
    lv_obj_t* _wcs           = nullptr;
    lv_obj_t* _jog_distance  = nullptr;
    // 3 rows x 4 cols of increment buttons, same shape as gui.py's
    // jog_buttons/jog_increments tables.
    static constexpr const char* jog_increments[3][5] = {
        { ".001", ".01", ".1", "1", "10" },
        { ".003", ".03", ".3", "3", "30" },
        { ".005", ".05", ".5", "5", "50" },
    };
    static constexpr const char* mm_options   = ".001\n.003\n.005\n.01\n.03\n.05\n.1\n.3\n.5\n1\n3\n5\n10\n30\n50\n100\n300\n500\n1000";
    static constexpr const char* inch_options = ".0001\n.0003\n.0005\n.001\n.003\n.005\n.01\n.03\n.05\n.1\n.3\n.5\n1\n3\n5\n10\n30";

    std::array<std::array<lv_obj_t*, 4>, 3> _jog_buttons {};
    void set_inc_buttons(const std::string& gmode);
    static void onJogButton(lv_event_t* e);
    static void onIncButton(lv_event_t* e);
    static void onWcsChanged(lv_event_t* e);
    static void onHomeAll(lv_event_t* e);

    // ---- Overrides pane (ESP3D-WEBUI tablet.js's ovr-controls) ----
    // Occupies the same screen rectangle as the jog grid -- there's
    // nothing useful to jog while a file is actually running, so
    // showOverrides() swaps the two areas' HIDDEN flags instead of
    // giving the overrides pane its own space. Driven automatically by
    // update_state() (shown for Run/Hold/Door0 -- i.e. a job is active,
    // whether currently moving or paused -- hidden otherwise), not by a
    // manual toggle button like the web UI's expand-visualizer button.
    lv_obj_t*   _overridesArea     = nullptr;
    lv_obj_t*   _feedValueLabel    = nullptr;
    lv_obj_t*   _feedOvrLabel      = nullptr;
    lv_obj_t*   _spindleValueLabel = nullptr;
    lv_obj_t*   _spindleOvrLabel   = nullptr;
    bool        _overridesShown    = false;
    // The realtime override character (sent immediately, see
    // onOverrideClick()) only nudges the firmware's own override state;
    // the actual new percentage doesn't come back until the next status
    // report that happens to include an "Ov:" field, which can lag well
    // behind the button tap if a long move is in progress. To avoid the
    // button feeling unresponsive, onOverrideClick() computes what the
    // new value should be (same step sizes the firmware itself uses) and
    // shows that immediately, styled to mark it as provisional -- a
    // guess, not yet confirmed. updateOverrides() clears both the moment
    // a real "Ov:" report arrives, whatever value it carries.
    // _feedOvrConfirmed/_spindleOvrConfirmed track the last real value
    // (starting at the protocol's own default, 100%, before any report
    // has arrived) so a provisional guess can still be computed even
    // before the first status report -- and so a second button tap
    // before the first guess is confirmed increments the guess itself,
    // not the (now stale) last confirmed value.
    int  _feedOvrConfirmed      = 100;
    int  _spindleOvrConfirmed   = 100;
    int  _feedOvrProvisional    = -1;  // -1: no guess pending, label shows _feedOvrConfirmed
    int  _spindleOvrProvisional = -1;  // -1: no guess pending, label shows _spindleOvrConfirmed
    void buildOverrides(lv_obj_t* screen, int y, int h);
    void showOverrides(bool show);
    void updateOverrides(const GrblState& state);
    void applyProvisionalOverride(bool isFeed, bool isReset, int delta);
    lv_obj_t*   make_override_button(lv_obj_t* parent, int x, int y, int w, int h, const std::string& text, Cmd cmd);
    static void onOverrideClick(lv_event_t* e);

    // ---- Messages / files / gcode preview ----
    lv_obj_t*                _messages = nullptr;
    // Bounded rolling window backing _messages -- see add_message()'s
    // comment for why this replaces the whole textarea text on each
    // call instead of appending to it.
    std::deque<std::string> _messageLines;

    // Shared transparent full-screen catcher behind the messages, files,
    // spindle, MDI, and probe expanded panels (similar look to the numpad
    // popup: a transparent full-screen catcher plus an opaque panel). All
    // five panels are mutually exclusive to show -- they occupy
    // essentially the same screen area -- but are built as children of
    // this one overlay rather than each getting its own identical copy
    // -- see buildOverlay(). Visibility is controlled per panel (each
    // one's own HIDDEN flag), not on the overlay, since hiding the
    // shared overlay would hide all of them at once.
    lv_obj_t* _overlay = nullptr;
    void      buildOverlay(lv_obj_t* screen);

    // Enforces the mutual exclusion above: called at the start of
    // expandFiles()/expandMessages()/showSpindlePane()/showMdiPane()/
    // showProbePane(), before that function shows its own panel, so
    // opening any one of them collapses whichever other one happened to
    // already be open (e.g. opening the MDI pane while the spindle pane
    // is expanded collapses the spindle pane first) rather than stacking
    // on top of it.
    void collapseExpandedPanels();

    // The docked messages bar is deliberately short -- the last few
    // lines are usually enough -- but a button in its own top-right
    // corner pops it out to a much bigger overlay (see _overlay above)
    // for the occasional times more history is wanted. _messages itself
    // is reparented between the docked bar and the overlay's panel
    // rather than duplicated, so there's only ever one copy of the
    // message text to keep in sync.
    lv_obj_t*            _messagesExpandBtn = nullptr;
    lv_obj_t*            _messagesPanel     = nullptr;
    lv_obj_t*            _messagesShrinkBtn = nullptr;
    int                  _messagesDockY     = 0;
    int                  _messagesDockH     = 0;
    static constexpr int kMessagesBtnSize   = 48;
    // Height reserved at the top of an expanded overlay's panel for its
    // controls row (shrink button, and for files, the fs selector) --
    // shared by expandFiles()/expandMessages() so both clear
    // _filesShrinkBtn/_messagesShrinkBtn by the same amount.
    static constexpr int kExpandTopRowH = kMessagesBtnSize + 16;
    void        expandMessages();
    void        shrinkMessages();
    static void onMessagesExpandClick(lv_event_t* e);
    static void onMessagesShrinkClick(lv_event_t* e);

    lv_obj_t* _filestable = nullptr;
    lv_obj_t* _gcode      = nullptr;
    // Row currently highlighted red in _gcode (a sub-file reference that
    // failed to load -- see onFileLines()), or -1 if none. Row 0 is the
    // header, so this is always a 1-based line index when set.
    int _gcodeErrorRow = -1;
    void highlightGcodeLine(int lineIndex);
    void clearGcodeHighlight();
    static void onGcodeCellDraw(lv_event_t* e);

    // Same expand-to-overlay pattern as the messages pane (see its header
    // comment and _overlay above) -- _filestable/_gcode are reparented
    // between _files_bar and _filesPanel rather than duplicated. Unlike
    // _messages (a direct child of _screen, needing its absolute Y
    // restored on shrink), these two are children of _files_bar itself,
    // so only their docked height needs remembering -- their relative x
    // positions (0 and gcode_x) are already correct once they're back in
    // _files_bar.
    lv_obj_t* _filesExpandBtn = nullptr;
    lv_obj_t* _filesPanel     = nullptr;
    lv_obj_t* _filesShrinkBtn = nullptr;
    int       _filesDockH     = 0;
    void        expandFiles();
    void        shrinkFiles();
    static void onFilesExpandClick(lv_event_t* e);
    static void onFilesShrinkClick(lv_event_t* e);

    std::string  _dirName  = "/sd";
    int          _dirLevel = 0;
    std::string  _loadedFile;

    // Filesystem selector (SD / LocalFS / Macros radio-style buttons
    // above the "Files in ..." stripe) -- _fsRoot is the root dirUp()
    // returns to at the top of a filesystem, and what selectFilesystem()
    // switches _dirName to. "/macros" is the read-only pseudo-filesystem
    // from Driver/macrofs.h -- browsing/previewing/running it works the
    // same as SD/LocalFS with no code here needing to know the
    // difference, since it's a real mounted Volume (see FluidPath.h's
    // MacrosFS).
    lv_obj_t*   _fsSdBtn      = nullptr;
    lv_obj_t*   _fsLocalfsBtn = nullptr;
    lv_obj_t*   _fsMacrosBtn  = nullptr;
    std::string _fsRoot       = "/sd";
    void        selectFilesystem(const std::string& root);
    void        updateFsButtons();
    lv_obj_t*   fsButtonFor(const std::string& root);
    static void onFsSdClick(lv_event_t* e);
    static void onFsLocalfsClick(lv_event_t* e);
    static void onFsMacrosClick(lv_event_t* e);

    // General mechanism (not a per-filesystem special case): a listing
    // failure is what determines whether a root's button is offered at
    // all, since that's the same condition ($Files/ListGCode='s "No
    // volume"/"Bad path" -- see onFilesList()'s error parameter) that
    // would make the filesystem unusable through this UI regardless of
    // *why* (never mounted, like /macros off ESP32; card removed; etc.).
    // Probed once at boot (see build()'s call to probeNextFs()) so a
    // never-working root's button is hidden before the user ever sees
    // it, not just after they tap it and hit an error.
    enum class FsProbeStep { Sd, Localfs, Macros, Done };
    FsProbeStep _fsProbeStep = FsProbeStep::Sd;
    void        probeNextFs();
    void        advanceFsProbe(bool success);

    // "All"/"GCode" radio-style pair (same highlight-the-active-one
    // pattern as the fs selector above, not a single toggle button
    // showing a destination -- with only one button, "GCode" reads
    // ambiguously as either "GCode files are showing" or "tap for GCode
    // files", depending on which state you're picture it in). Switches
    // requestFileList() between $Files/ListGCode= (extension-filtered,
    // the original/default behavior) and $SD/ListJSON= (every file,
    // unfiltered -- see requestFileList()'s comment on why that command
    // works for /localfs//macros too, not just /sd) -- both tagged
    // "FilesList" the same way, so onFilesList()/the JSON parser don't
    // need to know or care which one a listing came from.
    bool        _showAllFiles  = false;
    lv_obj_t*   _filterAllBtn  = nullptr;
    lv_obj_t*   _filterGcodeBtn = nullptr;
    void        updateFilterButtons();
    static void onFilterAllClick(lv_event_t* e);
    static void onFilterGcodeClick(lv_event_t* e);

    void requestFileList();
    void dirDown(const std::string& name);
    void dirUp();
    // Puts up a "Get <name>" header and clears any previously-shown
    // preview rows while the fetch is in flight; showFilePreview() fills
    // in the real content once it arrives (see onFileLines()).
    void showFilePreviewPlaceholder(const std::string& name);
    void showFilePreview(const std::vector<std::string>& lines, const std::string& path);
    void loadFile(const std::string& name);
    void setRunControls();
    static void onFilesTableChanged(lv_event_t* e);

    Numpad _numpad;

    // ---- Spindle pane (Tool/Speed entry + M3/M4/M5) -- a panel on the
    // shared _overlay (see buildOverlay()), opened via the dropdown
    // menu's "Spindle" item rather than docked anywhere yet ("I am not
    // sure where to put it yet" -- this is a first cut). Tool/Speed
    // values are shown from the machine's own reports (update_modal()'s
    // modal.tool and modal.spindle -- the commanded T/S setpoints, not
    // the live spindleSpeed feedback in status reports, which reflects
    // the actual running speed and briefly reads 0 around every start/
    // stop) and are editable by tapping them, via the shared _numEntry
    // keypad.
    NumEntry    _numEntry;
    lv_obj_t*   _spindlePanel      = nullptr;
    lv_obj_t*   _toolValueLabel    = nullptr;
    lv_obj_t*   _speedValueLabel   = nullptr;
    std::string _toolValue         = "0";
    std::string _speedValue        = "0";
    // _spindlePanel-local Y of the M3/M4/M5 row's bottom edge, computed
    // in buildSpindle() -- _numEntry.attach() positions itself 20px
    // below this when opened from the Tool/Speed fields.
    int _spindleButtonsBottomY = 0;
    void        buildSpindle(lv_obj_t* screen);
    void        showSpindlePane();
    void        hideSpindlePane();
    static void onSpindleCloseClick(lv_event_t* e);
    static void onToolValueClick(lv_event_t* e);
    static void onSpeedValueClick(lv_event_t* e);
    static void onM3Click(lv_event_t* e);
    static void onM4Click(lv_event_t* e);
    static void onM5Click(lv_event_t* e);

    // ---- MDI pane (4 send-a-line-of-GCode boxes, each with a Play
    // button, sharing one on-screen keyboard laid out for GCode --
    // opened via the dropdown menu's "MDI" item, same shape as the
    // Spindle pane) ----
    // Box contents are scratch only -- nothing here persists across a
    // reboot ("let's start with the keyboard"; a GCode wizard and
    // whatever persistence it needs is later work).
    // Unlike _numEntry (reparented per-attach because several different
    // fields on different panes share it), lv_keyboard's own
    // lv_keyboard_set_textarea() already lets one keyboard instance
    // retarget which textarea it types into without moving itself, so
    // it just lives permanently inside _mdiPanel.
    lv_obj_t*                _mdiPanel    = nullptr;
    std::array<lv_obj_t*, 4> _mdiBoxes {};
    lv_obj_t*                _mdiKeyboard = nullptr;
    void        buildMdi(lv_obj_t* screen);
    void        showMdiPane();
    void        hideMdiPane();
    static void onMdiCloseClick(lv_event_t* e);
    static void onMdiBoxFocused(lv_event_t* e);
    static void onMdiPlayClick(lv_event_t* e);
    // Modal-group selector dropdowns (G20/G21, G90/G91, G17-G19,
    // G53-G59.3) below the keyboard -- inserts the picked word into
    // whichever box the keyboard is currently bound to.
    void        insertMdiWord(const std::string& word);
    static void onModalDropdownChanged(lv_event_t* e);

    // ---- Wizard command strip (Motion/Probing/Spindle/Coolant), below
    // the modal-group strip -- like the modal dropdowns, picking a word
    // inserts it, but also shows/hides the subset of X Y Z A F I J K R S
    // fields relevant to that word (see updateWizardFields()'s table).
    // Deliberately a subset for starters (e.g. no P/Q/L words yet) --
    // easy to extend once this shape is confirmed to fit/work.
    //
    // Each field is a plain letter button (not an editable field of its
    // own): tapping one inserts its letter directly into whichever MDI
    // box _mdiKeyboard is currently bound to, then switches the shared
    // keyboard to LV_KEYBOARD_MODE_NUMBER (LVGL's built-in numeric map
    // -- no custom map/ctrl_map needed, unlike LV_KEYBOARD_MODE_USER_1)
    // *without rebinding it* -- so the digits that follow go straight
    // into the same MDI box, right after the letter. OK/keyboard-icon
    // are read directly in onMdiKeyboardChanged() (registered on
    // _mdiKeyboard itself, the same way lv_keyboard_def_event_cb() reads
    // the clicked button internally): OK appends a trailing space and
    // switches back to GCode mode, the keyboard icon just switches back
    // without adding anything.
    // Indices 0-3 are the "Target" row (X Y Z A); 4 is the "Feedrate" row
    // (F, alone); 5-8 are the "Center" row (I J K R); 9-12 are the "Misc"
    // row (P S L T) whose label text changes to match whichever one of
    // those is actually active (they're never combined -- see
    // updateWizardFields()); 13 is a second, dedicated P button for the
    // "Turns" row (G2/G3's helical-arc repeat count) -- kept separate
    // from index 9's Misc-row P (G4's dwell time, G38.n's probe offset,
    // G10 L2/L20's WCS number) since those meanings never overlap with
    // Turns but do need to be shown in a different row/position from it,
    // and two rows can't both claim the same button. Both insert the same
    // literal "P" text either way -- see buildMdi()'s addFieldRow() calls.
    static constexpr const char* kWizardFieldLetters[14] = { "X", "Y", "Z", "A", "F", "I", "J", "K", "R",
                                                               "P", "S", "L", "T", "P" };
    std::array<lv_obj_t*, 14> _wizardFieldBtns {};
    // Each row's first index/button count into kWizardFieldLetters/
    // _wizardFieldBtns, in the same order as _wizardRowLabels.
    static constexpr int kWizardRowFirstIdx[5] = { 0, 4, 5, 13, 9 };
    static constexpr int kWizardRowCount[5]    = { 4, 1, 4, 1, 4 };
    // Display order the repack loop in updateWizardFields() stacks active
    // rows in -- Center (I J K R) before Feedrate (F) rather than row-
    // index order, so G2/G3 (the only command activating both) shows F
    // below the arc-center fields instead of between Target and Center,
    // then Turns right after Feedrate. Purely a display-order swap: since
    // no *other* command activates more than one of Center/Feedrate/Turns
    // at once, every other command's layout is unaffected (whichever are
    // inactive are simply skipped).
    static constexpr int kWizardRowOrder[5] = { 0, 2, 1, 3, 4 };
    // Shared with buildMdi()'s addFieldRow() calls, which lay every row
    // out at its own (initial, pre-repack) multiple of this spacing.
    // Shrunk from 52/8 to fit a 5th row (Turns) in the same vertical
    // space the previous four took.
    static constexpr int kWizardFieldH   = 44;
    static constexpr int kWizardFieldGap = 6;
    // Shared with buildMdi()'s addFieldRow() (boxX/fieldLabelW there match
    // these) -- the Misc row (index 4, P/S/L/T) only ever shows one letter
    // at a time (see updateWizardFields()'s miscLabel comment), but
    // addFieldRow() still lays all four out at their own fixed column, so
    // whichever one is active would land wherever its own column happens
    // to be (e.g. S, index 10, sits in column 1) instead of column 0 next
    // to the row's label. updateWizardFields() uses this to slide the
    // single visible one back to column 0 every time.
    static constexpr int kWizardBoxX      = 20;
    static constexpr int kWizardFieldLblW = 110;
    static constexpr int kWizardFieldsX   = kWizardBoxX + kWizardFieldLblW + kWizardFieldGap;
    // Side labels for all five field rows above -- shown only when at
    // least one letter in that row is active for the currently selected
    // command, same as the buttons themselves. updateWizardFields() also
    // repositions whichever rows are active to stack contiguously right
    // below the dropdown strip (_wizardFieldY), rather than leaving each
    // one pinned to its own always-fixed slot -- otherwise a command that
    // only needs a lower-slotted row (e.g. G4's Dwell/P) would show up
    // with empty gaps above it where Target/Feedrate/Center would have
    // been.
    std::array<lv_obj_t*, 5> _wizardRowLabels {};
    // The Misc row's (index 4) label text changes per-command (see
    // updateWizardFields()) -- _wizardRowLabels[4] is the *outer* field
    // widget (for hide/position, like the other rows), so this is the
    // inner lv_label make_label() actually created, the one
    // lv_label_set_text() needs.
    lv_obj_t* _wizardMiscTextLabel = nullptr;
    int       _wizardFieldY        = 0;
    // Backing storage for the 11 modal-group/command dropdowns' closed-
    // control text (see wizardDropdownCode()) -- lv_dropdown_set_text()
    // just stores the pointer it's given rather than copying, so the
    // string handed to it has to outlive the call; a local temporary's
    // .c_str() would dangle the moment the function returns. Indexed via
    // each dropdown's own user_data (set in buildMdi()).
    std::array<std::string, 11> _wizardDropdownText;
    void        updateWizardFields(const std::string& word);
    static void onCommandDropdownChanged(lv_event_t* e);
    static void onWizardFieldClick(lv_event_t* e);
    static void onMdiKeyboardChanged(lv_event_t* e);
    // Quick-insert button beside _mdiKeyboard, shown only in NUMBER mode
    // -- GCode mode (mdiKeyboardMap) already has "#" and "<" (and "["/"]"/"_",
    // for later expression support) in its own map, but LVGL's built-in
    // NUMBER mode (default_kb_map_num in lv_keyboard.c) has neither, nor
    // any way to type "<" for a named parameter's #<_name> form. Starts
    // labeled "#"; tapping it inserts "#" and flips the label to "<" for
    // the next tap (needed for #<name> rather than a plain #5161).
    // Tapping again inserts "<" and switches back to the full GCode
    // keyboard, since typing the actual name needs letters/"_", which
    // NUMBER mode has no room for either. setMdiNumberMode() (called
    // from onWizardFieldClick()/onMdiKeyboardChanged()/this button's own
    // handler) is the single place that enters/leaves this state, so the
    // button's visibility, the keyboard's width, and this label always
    // move together.
    lv_obj_t*   _mdiParamBtn      = nullptr;  // outer widget, for show/hide
    lv_obj_t*   _mdiParamLabel    = nullptr;  // inner label, for text
    int         _mdiKeyboardFullW = 0;        // GCode mode: full width, button hidden
    int         _mdiKeyboardNumW  = 0;        // NUMBER mode: narrower, button shown to its right
    void        setMdiNumberMode(bool numberMode);
    static void onMdiParamClick(lv_event_t* e);

    // "Numbered Parameter"/"Named Parameter" dropdown overlay -- sits on
    // top of the modal-group/command dropdown grid built earlier in
    // buildMdi(), covering exactly the same area, since those G-code
    // selectors are useless while entering a single field's numeric
    // value anyway. Only revealed by an actual "#" tap on _mdiParamBtn
    // (see its declaration), not just by entering NUMBER mode --
    // setMdiNumberMode() always closes it, on the way in as well as out.
    // Offers every system-defined parameter Parameters.cpp actually
    // implements (see buildMdi()'s
    // numberedSysParams/namedSysParams tables) as a two-step pick: one
    // of the two Group dropdowns names the specific value, or (for one
    // that's really a family of up to kNumAxis values (see its
    // declaration in TabletGui.cpp), one per axis, e.g. "G54 Offset"
    // covering #5221-#5229) picks the group and reveals the Axis
    // dropdown, rebuilt each time to kNumAxis -- not yet the machine's
    // real, configured axis count, which TabletGui has no direct access
    // to anyway (see kNumAxis's own comment). Selecting a
    // non-axis parameter, or an axis once a group needs one, inserts the
    // rest of the reference ("12345" or "<_name>" -- the "#" is already
    // in the box, from the button tap that revealed these dropdowns in
    // the first place) via insertMdiWord() and, since that completes the
    // pick, calls setMdiNumberMode(false) to
    // return straight to the full GCode keyboard.
    lv_obj_t*   _mdiSysParamOverlay    = nullptr;
    lv_obj_t*   _mdiSysNumberedDD      = nullptr;
    lv_obj_t*   _mdiSysNumberedLabel   = nullptr;  // outer field widget, hidden alongside _mdiSysNumberedDD -- see onMdiSysParamGroupChanged()
    lv_obj_t*   _mdiSysNamedDD         = nullptr;
    lv_obj_t*   _mdiSysNamedLabel      = nullptr;  // outer field widget, hidden alongside _mdiSysNamedDD -- see onMdiSysParamGroupChanged()
    lv_obj_t*   _mdiSysParamAxisDD     = nullptr;
    lv_obj_t*   _mdiSysParamAxisLabel  = nullptr;
    bool        _mdiSysParamIsNumbered = true;  // which of the two Group dropdowns/tables _mdiSysParamGroupIdx indexes into
    int         _mdiSysParamGroupIdx   = 0;      // index behind _mdiSysParamAxisDD's current selection
    static void onMdiSysParamGroupChanged(lv_event_t* e);
    static void onMdiSysParamAxisChanged(lv_event_t* e);

    // ---- Probe pane (X-/X+/Y-/Y+/Z- buttons, Feed/Max Distance/Retract/
    // Probe Thickness parameters, and a result readout -- opened via the
    // dropdown menu's "Probe" item, same shape/size as the MDI pane, i.e.
    // sitting between the DRO bar and the messages pane rather than
    // covering the whole screen like Files/Messages/Spindle). Loosely
    // modeled on jeyeager65/FluidTouch's ui_tab_control_probe.cpp (a
    // different LVGL FluidNC tablet UI, MIT-licensed) -- same X/Y/Z
    // button layout, parameter set, and G91+G38.2+retract+restore
    // command sequence, adapted to this port's own widgets (_numEntry
    // for parameter entry rather than a docked keyboard, make_button/
    // make_label/make_area rather than raw lv_button_create/etc). Field
    // values are in-memory only (std::string, like _toolValue/
    // _speedValue) -- persisting them across a reboot is later work,
    // same as the MDI boxes' own contents.
    lv_obj_t* _probePanel         = nullptr;
    lv_obj_t* _probeIndicator     = nullptr;
    lv_obj_t* _probeResultLabel   = nullptr;
    lv_obj_t* _probeFeedLabel     = nullptr;
    lv_obj_t* _probeDistLabel     = nullptr;
    lv_obj_t* _probeRetractLabel  = nullptr;
    lv_obj_t* _probeThicknessLabel = nullptr;
    std::string _probeFeed      = "100";
    std::string _probeDist      = "25";
    std::string _probeRetract   = "2";
    std::string _probeThickness = "0";
    // Set by executeProbe() right before sending the probe command, so
    // probe_succeeded() (mpos for every axis) knows which one to show --
    // same reasoning as FluidTouch's own last_probed_axis.
    char _lastProbedAxis = '\0';
    // _probePanel-local bottom of the result box -- onProbeValueClick()
    // centers _numEntry in the space between here and the panel's own
    // bottom edge, same reasoning as _spindleButtonsBottomY.
    int  _probeResultBottomY = 0;

    // Coordinate mode the probe move is expressed in -- Relative (G91
    // delta, today's original behavior), Absolute (G90 target in the
    // current work coordinate system), or Machine (G53 target). Changes
    // how _probeDist is interpreted -- see buildProbeCommands(). The
    // axis picker itself (X/Y/Z, no direction buttons) is the same in
    // all three modes: direction is just the sign of _probeDist, typed
    // via the numeric keypad's own +- key, not a separate button.
    // Order matches the on-screen button order (Machine, Relative,
    // Absolute) -- button index is cast straight to this enum in
    // onProbeModeClick(), so the two must stay in sync.
    enum class ProbeCoordMode { Machine, Relative, Absolute };
    ProbeCoordMode _probeCoordMode = ProbeCoordMode::Relative;
    // Selected axis -- set by tapping an axis button (which no longer
    // probes immediately; see onProbeAxisSelectClick()), read by
    // updateProbePreview()/executeProbe().
    char      _probeSelAxis        = 'X';
    lv_obj_t* _probeModeButtons[3] = {};  // Machine, Relative, Absolute
    lv_obj_t* _probeAxisButtons[3] = {};  // X, Y, Z
    lv_obj_t* _probeDistWordLabel  = nullptr;  // column header, relabeled "Distance"/"Target" by updateProbeModeUI()
    // [0]=descriptive label, [1]=value button -- both grayed out (but the
    // stored _probeThickness value left untouched) when the slow phase
    // is enabled, since the fast pass's own P<thickness> gets forced to
    // 0 then -- see buildProbeCommands()'s own comment on why.
    lv_obj_t* _probeThicknessRow[2] = {};
    lv_obj_t* _probePreviewLabel    = nullptr;  // live G-code preview -- see updateProbePreview()
    lv_obj_t* _probeSendBtn         = nullptr;  // grayed out by updateProbePreview() whenever the preview shows an error
    lv_obj_t* _probeSaveBtn         = nullptr;  // stub -- see onProbeSaveClick()
    lv_obj_t* _probeSaveDialog      = nullptr;  // "Later..." placeholder, hidden until Save is tapped

    // Second, slower probe phase (touch, retract, re-approach slowly for
    // higher accuracy) -- shares the coordinate mode/axis row above.
    // Only meaningful in Relative mode: like the single-phase Retract
    // field, the retract between the fast and slow passes needs a
    // direction, which Absolute/Machine's target can't supply without
    // knowing the current position (see buildProbeCommands()). Off by
    // default; toggled by tapping the "Slow" label itself, which acts as
    // a button the same way the mode/axis buttons do (see
    // onProbeSlowToggleClick()).
    bool        _probeSecondPhaseEnabled = false;
    std::string _probeFeed2              = "50";
    std::string _probeDist2              = "5";
    std::string _probeRetract2           = "2";
    std::string _probeThickness2         = "0";
    lv_obj_t* _probeFeed2Label       = nullptr;
    lv_obj_t* _probeDist2Label       = nullptr;
    lv_obj_t* _probeRetract2Label    = nullptr;
    lv_obj_t* _probeThickness2Label  = nullptr;
    lv_obj_t* _probeSlowToggleBtn    = nullptr;
    // Row 2 has no header labels of its own (see buildProbe()) -- only
    // the value buttons' clickable containers need tracking, for
    // updateProbeModeUI()'s graying.
    lv_obj_t* _probeSlowValueBtns[4] = {};

    void        buildProbe(lv_obj_t* screen);
    void        showProbePane();
    void        hideProbePane();
    void        executeProbe();
    std::vector<std::string> buildProbeCommands() const;
    void        updateProbeModeUI();
    void        updateProbePreview();
    static void onProbeCloseClick(lv_event_t* e);
    static void onProbeModeClick(lv_event_t* e);
    static void onProbeAxisSelectClick(lv_event_t* e);
    static void onProbeSlowToggleClick(lv_event_t* e);
    static void onProbeSendClick(lv_event_t* e);
    static void onProbeSaveClick(lv_event_t* e);
    static void onProbeSaveDialogCloseClick(lv_event_t* e);
    static void onProbeValueClick(lv_event_t* e);

    // ---- DRO formatting / units (gui.py's in_inches()/format_dro()/etc.) ----
    bool        in_inches() const;
    static bool is_rotary(char axis);
    std::vector<float> linear_dro_values() const;
    std::string format_dro(char axis, float value) const;
    void        reformat_dros(const std::vector<float>& values);
    void        set_units(const std::string& gmode);
    void        set_axis_wco(char axis, const std::string& coord);
    void        goto_axis_pos(char axis, const std::string& coord);
    void        set_wcs(const std::string& new_wcs);

    // ---- Connection watchdog (gui.py's fnc_is_connected()/friends) ----
    bool     _starting          = true;
    uint32_t _disconnect_ms     = 0;
    uint32_t _next_ping_ms      = 0;
    static constexpr uint32_t ping_interval_ms       = 4000;
    static constexpr uint32_t disconnect_interval_ms = 6000;
    void     request_status_report();
    void     set_disconnected_state();
    bool     fnc_is_connected();
    void     update_rx_time();
    void     stopAndRecover();
    static uint32_t milliseconds();

    std::string _previous_state;
    uint32_t     _startTime = 0;
    bool         _connected = false;
};
