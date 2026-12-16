#pragma once
// A window of a ready-drawn picture straight onto the glass, past LVGL: what the music screen's wall of covers moves by
// under a finger (music_screen.h says why). On an ESP32-P4 with an RGB panel (glass_rgb_p4.cpp picks the panel up as
// ESP-IDF makes it). Such a panel's frame buffer has no other writer than LVGL's refresh, which runs on the same main
// loop, so a copy between two refreshes meets nobody; that is why this stands apart from glass.h, whose streams write
// from tasks of their own. Everywhere else ready() is false and the caller lets LVGL draw.
#include <cstddef>
#include <cstdint>
#if __has_include("esphome/core/defines.h")
#include "esphome/core/defines.h"
#endif

namespace window_glass {
#if defined(RGB_REFILL_P4) && defined(PICTURE_ENGINE_P4) && defined(SCREEN_PICTURES)
bool ready();
// `h` lines of the picture `pixels` (w x rows, RGB565 as LVGL draws it), from its line `from`, to x, y of the screen as
// LVGL lays it out; on a glass that hangs turned they are turned on the way (glass::on_panel).
// False when nothing was copied.
bool copy(const uint16_t *pixels, int w, int rows, int from, int h, int x, int y);
#else
inline bool ready() { return false; }
inline bool copy(const uint16_t *, int, int, int, int, int, int) { return false; }
#endif
}  // namespace window_glass
