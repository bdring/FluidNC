// Copyright (c) 2026 - FluidNC contributors
// Use of this source code is governed by a GPLv3 license that can be found in the LICENSE file.

#include "Platform.h"
#include "Driver/FlashSession.h"

#if MAX_N_PARLIO
#    include "Driver/parlio_halt.h"

FlashSession::FlashSession(FlashAccess mode) {
    _held = parlio_flash_begin(mode == FlashAccess::Halt);
}

FlashSession::~FlashSession() {
    if (_held) {
        parlio_flash_end();
    }
}
#else
FlashSession::FlashSession(FlashAccess) : _held(true) {}
FlashSession::~FlashSession() {}
#endif
