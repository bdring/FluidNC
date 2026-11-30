// Copyright (c) 2026 - FluidNC contributors
// Use of this source code is governed by a GPLv3 license that can be found in the LICENSE file.

#pragma once

#include <stdint.h>

#if defined(CONFIG_IDF_TARGET_ESP32P4)

// Begin a flash session.  Callable from any task; the motion abort runs on the
// protocol task when needed.  When haltIfMoving is false, an active motion
// state rejects the session without touching the engine.  Returns false if the
// session could not be acquired, in which case parlio_flash_end() must not be
// called.
bool parlio_flash_begin(bool haltIfMoving);
bool parlio_flash_begin();

// End one flash session; the engine remains halted.
void parlio_flash_end();

// Clear a completed halt after the engine is idle and drained.  A new motion
// start also clears it once the flash session has ended.
bool parlio_reset_after_halt();

#endif
