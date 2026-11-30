// Copyright (c) 2026 - FluidNC contributors
// Use of this source code is governed by a GPLv3 license that can be found in the LICENSE file.

#pragma once

// How a flash writer should behave when motion is already active.
enum class FlashAccess {
    Reject,  // fail the write; leave motion untouched
    Halt,    // stop the stream and abort the active job
};

// RAII guard for a flash write.  FileStream, NVS, and the update paths use it
// so a flash write cannot overlap an active PARLIO stream.  Nested sessions
// are reference-counted by the engine.
class FlashSession {
    bool _held = false;

public:
    explicit FlashSession(FlashAccess mode = FlashAccess::Reject);
    ~FlashSession();

    FlashSession(const FlashSession&)            = delete;
    FlashSession& operator=(const FlashSession&) = delete;

    explicit operator bool() const { return _held; }
};
