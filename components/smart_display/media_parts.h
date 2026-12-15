#pragma once
// The pieces a player's library (media_library.cpp) and the music screen (music_screen.cpp) both draw with.
#include <string>
#include "lvgl.h"
#include "theme.h"

namespace media_library {
// A text of `lines` lines at x, y, as wide as `w`, with dots where it is longer.
lv_obj_t *words(lv_obj_t *parent, const std::string &text, const lv_font_t *font, theme::Role role, lv_text_align_t align, int x, int y, int w,
                int lines = 1);
// An icon by its codepoint, or `fallback` where the font has it not.
lv_obj_t *glyph(lv_obj_t *parent, uint32_t codepoint, const char *fallback, const lv_font_t *font, uint32_t color);
// A volume from 0 to 100 on a line `h` tall.
lv_obj_t *volume_slider(lv_obj_t *parent, int x, int y, int w, int h, int value);
}  // namespace media_library
