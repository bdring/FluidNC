#pragma once

// True if $LCD/Enable is ON, i.e. an LCD panel is expected and owns its
// board pins and I2C controller.  Weak: absent in builds without panel
// support, so callers must check the function address before calling it.
bool lcd_panel_enabled() __attribute__((weak));
