#pragma once

// A read-only pseudo-filesystem, mounted at "/macros", that exposes the
// macro buttons configured via WebUI's preferences.json (v3) or
// macrocfg.json (v2) as ordinary-looking gcode files -- one synthetic
// "<name>.nc" per macro. Once mounted, "/macros" behaves like any other
// FluidPath Volume (see FluidPath.h's MacrosFS): existing generic
// std::filesystem-based code (listGCodeFiles(), openFile()/showFile(),
// runFile()/InputFile()/Job::nest() in FileCommands.cpp) lists, previews,
// and runs macros with no macro-specific changes of their own. A
// CMD-type macro (no backing file, just a literal command) is served as
// a synthetic one-line file; FS/SD-type macros are passed through to
// their real underlying file.
//
// Implemented only where ESP-IDF's esp_vfs_register() is available
// (FluidNC/esp32/macrofs.cpp); other platforms (FluidNC/rp2040,
// FluidNC/capture) get a no-op stub, leaving MacrosFS unmounted there.
void macrofs_mount();

// Drops the cached, parsed macro list so the next directory listing of
// "/macros" re-reads preferences.json/macrocfg.json instead of serving a
// stale one. Called from HashFS::report_change(), which already fires
// whenever a LocalFS file is written/renamed/deleted (e.g. a WebUI
// upload of a new preferences.json).
void macrofs_invalidate();
