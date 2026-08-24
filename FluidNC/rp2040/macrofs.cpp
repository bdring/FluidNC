#include "Driver/macrofs.h"

// Not supported on this platform (no ESP-IDF esp_vfs_register()) -- see
// Driver/macrofs.h. MacrosFS.prefix stays empty, so a path under
// "/macros" simply fails to resolve, the same as any other unmounted
// Volume.
void macrofs_mount() {}
void macrofs_invalidate() {}
