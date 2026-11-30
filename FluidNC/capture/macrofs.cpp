#include "Driver/macrofs.h"

// Not supported on this platform (no ESP-IDF esp_vfs_register()) -- see
// Driver/macrofs.h. MacrosFS.prefix is fixed at "/macros" regardless
// (see FluidPath.h), but with no VFS driver actually registered there,
// any path under it simply fails to resolve.
void macrofs_mount() {}
void macrofs_invalidate() {}
