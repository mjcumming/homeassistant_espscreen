// The music screen: what music_screen.h describes, drawn with LVGL. Compiled on its own, as media_library.cpp is.
// Its tests: tests/test_music_screen.cpp (the wall, the list, the finger) and tests/test_music_screen.py (the app's side).
#define SD_GLOBALS_ELSEWHERE  // the globals of the headers are main.cpp's (sd_global.h)
#include "esphome/core/log.h"
#include "runtime_tiles.h"
#include "draw_text.h"
#include "calendar_paint.h"
#include "keyboard_lvgl.h"
#include "music_screen.h"
#include "window_glass.h"
#ifdef USE_ESP32
#include <esp_heap_caps.h>
#endif
// Only on an ESP32-P4: an S3 is too slow to move the wall (docs/MUSIC_SCREEN.md). The host build has it as well, for the
// renders.
#if LV_USE_CANVAS && LV_USE_IMAGE && (defined(PICTURE_ENGINE_P4) || defined(USE_HOST))
#include <cstring>

namespace music_screen {
namespace rt = runtime_tiles;
using rt::Tile;

// ---- its parts ----
static lv_obj_t *plain(lv_obj_t *parent, int x, int y, int w, int h) { return kit::room(parent, {x, y, w, h}); }
static lv_obj_t *words(lv_obj_t *parent, const std::string &text, const lv_font_t *font, theme::Role role, lv_text_align_t align, int x, int y, int w) {
  return kit::words(parent, text, {.x = x, .y = y, .w = std::max(1, w), .font = font, .ink = role, .align = align});
}
static lv_obj_t *glyph(lv_obj_t *parent, const char *icon, const lv_font_t *font, theme::Role role) { return kit::icon(parent, icon, {.font = font, .ink = role}); }
// A volume from 0 to 100 on a line `h` tall.
static lv_obj_t *volume_slider(lv_obj_t *parent, int x, int y, int w, int h, int value) {
  const int track = std::max(4, ui::px(8));
  return kit::slider(parent, {.at = {x, y + (h - track) / 2, w, track}, .grip = kit::Grip::ROUND, .track = theme::TRACK, .fill = theme::ACCENT,
                              .knob = theme::SLIDER_KNOB, .low = 0, .high = 100, .value = value, .handle = ui::px(7), .reach = (h - track) / 2});
}

static const char *const TAG = "music";
constexpr uint32_t STEP_MS = 16;         // the wall's step
constexpr uint32_t LOOK_MS = 120;        // how often the foot, the covers and the list are looked after
constexpr uint32_t ASK_AGAIN_MS = 8000;  // a part that does not come is asked for again, ASK_TRIES times
constexpr uint8_t ASK_TRIES = 3;
constexpr int STRIP_ROWS = 2;            // the rows of covers the app sends as one picture
constexpr float CALM = 0.5f;             // pixels a millisecond: a wall that runs faster asks for the covers where it will stop, not for those on its way

// ---- what outlives the screen: the next time it opens as it was left ----
static Setup setup;
static size_t room = 0;
static std::vector<Room> page_players;  // of the page it was opened from, until the app said the rooms
static std::string section;
static std::string query;  // what the search on the wall is for

// ---- while open ----
static lv_obj_t *root = nullptr, *title = nullptr, *pill = nullptr, *window = nullptr, *note = nullptr, *foot = nullptr, *menu = nullptr,
                *canvas = nullptr, *back_key = nullptr, *play_key = nullptr, *volume = nullptr;
static std::vector<lv_obj_t *> rail, menu_rows;
static lv_timer_t *stepper = nullptr;
static esphome::HighFrequencyLoopRequester fast;
static bool hurried = false;
static int rail_w = 0;
static List list, coming;         // what the wall shows, and what was asked for in its place
static bool waiting = false;      // `coming` is on its way; the wall keeps its list until then
static std::vector<std::pair<List, float>> behind;  // the lists an opened artist or album came from, and where they stood
static bool asking = false;
static uint32_t asked_at = 0, stepped_at = 0, looked_at = 0;
static uint8_t tries = 0;
static uint32_t starting = 0, starting_at = 0, marked = 0, failed_at = 0;
static size_t marked_room = 0, starting_room = 0;
static std::string starting_title, foot_said;
static keyboard::lvgl::Sheet keys;  // up while words for a search are typed
static keyboard::Entry entry;
static bool straight = false;     // the keyboard came with the screen: Back from it leaves
static bool typing_due = false;   // it comes once the app has sent its words

// ---- the wall: the ring of rows ----
static Wall wall;
static Slide slide;
static uint16_t *ring = nullptr;
static lv_image_dsc_t ring_dsc{};
static int shown = -1;            // the line of the list the window starts at
struct Slot { int row = -1; uint32_t art = 0, marks = 0; };  // the row it holds, and per column: its cover is in, it is marked
static std::vector<Slot> slots;
// The covers come two rows at a time, as one picture of the app (picture_question.h) cut up into the ring.
static int strip = -1;            // the strip asked for now
static std::string strip_key;
static picture_question::Question strip_question;
static std::vector<std::pair<int, uint32_t>> missed;  // strips that failed, and when
static bool covers_due = false;

bool visible() { return root != nullptr; }
static uint32_t now_ms() { return esphome::millis(); }
static const lv_font_t *name_font() { return effects_page::row_font ? effects_page::row_font : rt::detail_font; }
static const lv_font_t *cover_font() { return rt::small_font ? rt::small_font : name_font(); }
static const lv_font_t *icons() { return effects_page::icon_font ? effects_page::icon_font : rt::mini_icon_font; }
static uint16_t ground() { return lv_color_to_u16(theme::color(theme::PAGE)); }
static const Tile *player() {
  return room < setup.rooms.size() && effects_page::tile_of ? effects_page::tile_of(setup.rooms[room].entity) : nullptr;
}
static int radius() { return media_card::radius_for(wall.art); }

// ---- drawing into the ring ----
static bool is_marked(const Item &item) {
  if (starting) return item.token == starting;
  // What this screen started, in the room it started it in; before that what the app says the library's player plays.
  if (marked) return item.token == marked && room == marked_room;
  return (item.flags & media_library::PLAYING) != 0 && setup.rooms[room].entity == setup.home;
}
// One line of a name that fits, with dots where it is longer.
static std::string fitted(const std::string &text, const lv_font_t *font, int width) {
  if (rt::text_width(text, font) <= width) return text;
  const std::string dots = rt::font_has(font, "…") ? "…" : "...";
  std::string cut = text;
  while (!cut.empty()) {
    while (!cut.empty() && (static_cast<uint8_t>(cut.back()) & 0xC0) == 0x80) cut.pop_back();
    if (!cut.empty()) cut.pop_back();
    while (!cut.empty() && cut.back() == ' ') cut.pop_back();
    if (rt::text_width(cut + dots, font) <= width) break;
  }
  return cut + dots;
}
static lv_area_t area_of(const Rect &r) { return {r.x, r.y, r.right() - 1, r.bottom() - 1}; }
static void fill(const Rect &r, uint16_t colour) {
  for (int y = r.y; y < r.bottom(); ++y) std::fill_n(ring + static_cast<size_t>(y) * wall.w + r.x, r.w, colour);
}
// The words under a cover and the ring round it, over whatever was there; never the cover itself.
static void draw_name(lv_layer_t *layer, int slot, int column, const Item &item, bool on) {
  const Rect at = wall.cover(slot, column);
  const lv_font_t *font = cover_font();
  const int line = lv_font_get_line_height(font);
  fill({at.x - RING, at.bottom(), wall.pitch_x, wall.pitch_y - at.h - RING}, ground());
  fill({at.x - RING, at.y - RING, at.w + 2 * RING, RING}, ground());
  fill({at.x - RING, at.y - RING, RING, at.h + 2 * RING}, ground());
  fill({at.right(), at.y - RING, RING, at.h + 2 * RING}, ground());
  // The ring's arcs lie over the cover's square corners, outside its round ones: those pixels too.
  const int r = radius();
  const uint16_t page = ground();
  for (int y = 0; y < r; ++y)
    for (int x = 0; x < r; ++x) {
      const float dx = r - x - 0.5f, dy = r - y - 0.5f;
      if (dx * dx + dy * dy < (r + 0.7f) * (r + 0.7f)) continue;
      for (const int line : {at.y + y, at.bottom() - 1 - y}) {
        uint16_t *from = ring + static_cast<size_t>(line) * wall.w + at.x;
        from[x] = from[at.w - 1 - x] = page;
      }
    }
  if (on) {
    lv_draw_border_dsc_t border;
    lv_draw_border_dsc_init(&border);
    border.color = theme::color(theme::ACCENT);
    border.width = 3;
    border.radius = radius() + 4;
    const lv_area_t round = area_of({at.x - 4, at.y - 4, at.w + 8, at.h + 8});
    lv_draw_border(layer, &border, &round);
  }
  const std::string text = fitted(item.title, font, at.w);
  lv_draw_label_dsc_t label;
  lv_draw_label_dsc_init(&label);
  label.font = font;
  label.color = theme::color(on ? theme::ACCENT : theme::INK);
  label.text = text.c_str();
  const lv_area_t under = area_of({at.x, at.bottom() + RING + 1, at.w, line});
  draw_text::label(layer, label, under);
  if (wall.lines < 2 || item.under.empty()) return;
  const std::string second = fitted(item.under, font, at.w);
  label.color = theme::color(theme::MUTED);
  label.text = second.c_str();
  const lv_area_t below = area_of({at.x, at.bottom() + RING + 1 + line, at.w, line});
  draw_text::label(layer, label, below);
}
// A place whose cover has not come, or that has none: a card with the item's icon.
static void draw_empty(lv_layer_t *layer, const Rect &at, const Item &item) {
  lv_draw_rect_dsc_t card;
  lv_draw_rect_dsc_init(&card);
  card.bg_color = theme::color(theme::CARD);
  card.bg_opa = LV_OPA_COVER;
  card.radius = radius();
  const lv_area_t whole = area_of(at);
  lv_draw_rect(layer, &card, &whole);
  const std::string mark = item.icon ? tile_icon::utf8(item.icon) : std::string("\U000F0387");
  const lv_font_t *const large = rt::large_icon_face(mark), *const font = large ? large : icons();
  if (!rt::font_has(font, mark)) return;
  lv_draw_label_dsc_t label;
  lv_draw_label_dsc_init(&label);
  label.font = font;
  label.color = theme::color(theme::SUBTLE);
  label.text = mark.c_str();
  label.align = LV_TEXT_ALIGN_CENTER;
  const int line = lv_font_get_line_height(font);
  const lv_area_t middle = area_of({at.x, at.y + (at.h - line) / 2, at.w, line});
  draw_text::label(layer, label, middle);
}
static void draw_row(int row) {
  const int s = wall.slot(row);
  Slot &slot = slots[s];
  slot = Slot{};
  slot.row = row;
  fill({0, s * wall.pitch_y, wall.w, wall.pitch_y}, ground());
  lv_layer_t layer;
  lv_canvas_init_layer(canvas, &layer);
  for (int c = 0; c < wall.columns; ++c) {
    const size_t index = static_cast<size_t>(row) * wall.columns + c;
    if (index >= list.items.size()) break;
    const Item &item = list.items[index];
    const bool on = is_marked(item);
    draw_empty(&layer, wall.cover(s, c), item);
    draw_name(&layer, s, c, item, on);
    if (on) slot.marks |= 1u << c;
  }
  lv_canvas_finish_layer(canvas, &layer);
  covers_due = true;
}
// How the wall moved, from a finger's first line to its rest: one line of the log each time.
static struct Pace { uint32_t from = 0, last = 0, steps = 0, longest = 0, rows = 0; bool past = false; } pace;
static bool held(int row) { return row >= 0 && slots[wall.slot(row)].row == row; }

// ---- the window ----
// Whether nothing lies over the wall and LVGL draws: only then may its window go past LVGL.
static bool uncovered() {
  if (!rt::awake() || !window || menu || keys.shown() || lv_obj_has_flag(window, LV_OBJ_FLAG_HIDDEN)) return false;
  auto *screen = lv_screen_active();
  if (!screen || lv_obj_get_parent(root) != screen) return false;
  lv_area_t at;
  lv_obj_get_coords(window, &at);
  auto over = [&](lv_obj_t *parent, int from) {
    const int n = static_cast<int>(lv_obj_get_child_count(parent));
    for (int i = from; i < n; ++i) {
      auto *child = lv_obj_get_child(parent, i);
      if (lv_obj_has_flag(child, LV_OBJ_FLAG_HIDDEN)) continue;
      lv_area_t a;
      lv_obj_get_coords(child, &a);
      if (a.x1 <= at.x2 && a.x2 >= at.x1 && a.y1 <= at.y2 && a.y2 >= at.y1) return true;
    }
    return false;
  };
  return !over(screen, lv_obj_get_index(root) + 1) && !over(lv_layer_top(), 0) && !over(lv_layer_sys(), 0);
}
static void show(bool again = false) {
  if (!ring) return;
  const int pos = static_cast<int>(std::lround(slide.pos));
  if (pos == shown && !again) return;
  for (int row = wall.first(pos); row <= wall.last(pos); ++row) if (!held(row)) { draw_row(row); ++pace.rows; }
  if (pos != shown && hurried) {
    const uint32_t now = now_ms();
    if (pace.steps++ == 0) pace.from = now; else pace.longest = std::max(pace.longest, now - pace.last);
    pace.last = now;
  }
  if (wall.first(pos) != wall.first(shown)) covers_due = true;
  shown = pos;
  if (window_glass::ready() && uncovered()) {
    lv_area_t at;
    lv_obj_get_coords(window, &at);
    Piece piece[2];
    const int n = pieces(wall, pos, piece);
    bool done = true;
    for (int i = 0; i < n && done; ++i) done = window_glass::copy(ring, wall.w, wall.ring_h(), piece[i].from, piece[i].h, at.x1, at.y1 + piece[i].to);
    pace.past = done;
    if (done) return;
  }
  lv_obj_invalidate(window);
}
// LVGL's own drawing of the window: the ring twice, one under the other, and the window cuts out what it shows.
static void window_draw(lv_event_t *e) {
  if (!ring || shown < 0) return;
  lv_area_t at;
  lv_obj_get_coords(window, &at);
  lv_draw_image_dsc_t image;
  lv_draw_image_dsc_init(&image);
  image.src = &ring_dsc;
  for (int i = 0; i < 2; ++i) {
    const int top = at.y1 - shown % wall.ring_h() + i * wall.ring_h();
    if (top > at.y2) break;
    const lv_area_t whole{at.x1, top, at.x1 + wall.w - 1, top + wall.ring_h() - 1};
    lv_draw_image(lv_event_get_layer(e), &image, &whole);
  }
}

// ---- the covers ----
static size_t strip_first(int s) { return static_cast<size_t>(s) * STRIP_ROWS * wall.columns; }
// The strip's pictured items as one question, each at its place from the first one's corner.
static void ask_strip(int s, picture_question::Question &q, std::string &key) {
  q = picture_question::Question{};
  q.owner = picture_question::Owner::LIBRARY;
  q.dark = theme::dark;
  q.formats = {"bmp8", "bmp24"};
  q.cap = rt::picture_cap().bytes;
  key = "music|" + setup.home;
  const uint32_t page = theme::hex(theme::PAGE);
  const size_t first = strip_first(s), end = std::min(list.items.size(), strip_first(s + 1));
  for (size_t i = first; i < end; ++i) {
    const Item &item = list.items[i];
    if (!(item.flags & media_library::PICTURED)) continue;
    picture_question::Place p;
    p.x = static_cast<int>((i - first) % wall.columns) * wall.pitch_x;
    p.y = static_cast<int>((i - first) / wall.columns) * wall.pitch_y;
    p.w = p.h = wall.art;
    p.radius = radius();
    p.ground = page;
    q.w = std::max(q.w, p.x + p.w);
    q.h = std::max(q.h, p.y + p.h);
    q.places.push_back(p);
    q.sources.push_back(picture_question::library_source(setup.home, item.token));
    key += (q.places.size() == 1 ? '|' : ',') + std::to_string(item.token);
  }
  char tail[40];
  snprintf(tail, sizeof(tail), "|%d|%d|%06X", wall.art, wall.pitch_y, static_cast<unsigned>(page));
  key += tail;
}
// Whether every cover of a row is in the ring (or the row is not there to have them).
static bool dressed(int row) {
  if (!held(row)) return true;
  for (int c = 0; c < wall.columns; ++c) {
    const size_t index = static_cast<size_t>(row) * wall.columns + c;
    if (index < list.items.size() && (list.items[index].flags & media_library::PICTURED) && !(slots[wall.slot(row)].art >> c & 1)) return false;
  }
  return true;
}
// The strip's picture into the rows the ring holds of it.
static void dress(int s, const picture_question::Question &q, const lv_image_dsc_t *src) {
  if (!src || !src->data || src->header.cf != LV_COLOR_FORMAT_RGB565 || q.w <= 0 || q.h <= 0) return;
  const int have_w = src->header.w, have_h = src->header.h, stride = src->header.stride ? src->header.stride / 2 : have_w;
  const auto *pixels = reinterpret_cast<const uint16_t *>(src->data);
  for (const auto &p : q.places) {
    const int column = p.x / wall.pitch_x, row = s * STRIP_ROWS + p.y / wall.pitch_y;
    if (!held(row)) continue;
    Slot &slot = slots[wall.slot(row)];
    const Rect at = wall.cover(wall.slot(row), column);
    for (int y = 0; y < at.h; ++y) {
      uint16_t *to = ring + static_cast<size_t>(at.y + y) * wall.w + at.x;
      if (have_w == q.w && have_h == q.h) { std::memcpy(to, pixels + static_cast<size_t>(p.y + y) * stride + p.x, at.w * 2); continue; }
      // The app sent it at another size (a board's cap): the nearest pixel of it.
      const uint16_t *from = pixels + static_cast<size_t>((p.y + y) * have_h / q.h) * stride;
      for (int x = 0; x < at.w; ++x) to[x] = from[(p.x + x) * have_w / q.w];
    }
    slot.art |= 1u << column;
  }
}
// The next strip that misses covers: what the window shows first, then the rows drawn ahead. On a wall that runs fast,
// what the window will show where it stops: those rows may not be drawn yet, and find their covers in the store. What the
// store kept of an earlier look goes in at once.
static void choose_strip() {
  covers_due = false;
  strip = -1;
  if (!ring || list.items.empty() || !rt::camera_supported()) return;
  const bool fast = std::fabs(slide.speed) >= CALM;
  if (fast && (slide.held || !rt::pictures_kept())) return;
  const int at = fast ? slide.rest() : shown, first = wall.first(at), last = wall.last(at), rows = wall.rows(list.items.size());
  bool changed = false;
  auto look = [&](int row) {
    if (row < 0 || row >= rows || (held(row) ? dressed(row) : !fast)) return false;
    const int s = row / STRIP_ROWS;
    if (std::any_of(missed.begin(), missed.end(), [&](const auto &m) { return m.first == s; })) return false;
    picture_question::Question q;
    std::string key;
    ask_strip(s, q, key);
    if (const auto *kept = rt::picture_of(key)) { dress(s, q, kept); changed = held(row) || changed; if (dressed(row)) return false; }
    strip = s;
    strip_key = std::move(key);
    strip_question = std::move(q);
    return true;
  };
  for (int row = first; row <= last && strip < 0; ++row) look(row);
  for (int n = 1; n <= wall.slots && strip < 0 && !fast; ++n) if (!look(last + n)) look(first - n);
  if (changed) show(true);
}
static void strip_done(picture_loader::Outcome outcome) {
  if (!root || strip < 0) return;
  if (rt::shows(outcome)) {
    dress(strip, strip_question, rt::picture_of(strip_key));
    show(true);
  }
  // A strip that did not come, or came as something this screen cannot draw, waits a while; the others go on.
  for (int row = strip * STRIP_ROWS; row < (strip + 1) * STRIP_ROWS; ++row)
    if (!dressed(row)) { missed.emplace_back(strip, now_ms()); ESP_LOGI(TAG, "covers %d failed", strip); break; }
  choose_strip();
}
bool picture_want(picture_loader::Want &w) {
  if (!root || strip < 0 || !rt::awake() || !rt::camera_supported()) return false;
  w.key = strip_key;
  w.tag = "music|" + strip_key;
  w.slot = picture_loader::Slot::FULL;
  w.rank = picture_loader::Rank::LIBRARY;
  const std::string who = setup.home;
  const picture_question::Question question = strip_question;
  w.ask = [who, question] { rt::picture_ask(question, "lib", who, ++rt::library_art_view_id); };
  w.done = strip_done;
  return true;
}
bool art_answer(const std::string &entity, const std::string &url, uint32_t number) {
  if (!root) return false;
  // Only the last question's answer: one that comes late is another strip's covers.
  if (entity == setup.home && number == rt::library_art_view_id && strip >= 0) rt::loader.answer("music|" + strip_key, url, now_ms());
  return true;
}

// ---- asking the app ----
static List &wanted() { return waiting ? coming : list; }
static void ask() {
  const List &l = wanted();
  asking = true;
  asked_at = now_ms();
  if (!setup.ready()) {
    // The first time: any player of the layout, and the app says whose library it is and what there is.
    for (size_t i = 0; i < rt::model.count; ++i) {
      const auto &entity = rt::model.tiles[i].entity;
      if (rt::model.tiles[i].domain() != rt::Domain::MEDIA_PLAYER) continue;
      rt::library_event("esphome.screen_browse", {{"entity", entity}, {"list", "open"}, {"view", std::to_string(++rt::library_view_id)}});
      return;
    }
    return;  // no player on this layout: the tries run out and the screen says so
  }
  if (l.folder) { rt::library_request(setup.home, l.folder, l.next); return; }
  if (l.kind == SEARCH) {
    rt::library_event("esphome.screen_browse", {{"entity", setup.home}, {"list", l.kind}, {"query", query}, {"offset", std::to_string(l.next)},
                                                {"view", std::to_string(++rt::library_view_id)}});
    return;
  }
  // Opened again, the setup comes anew beside the first list, so a change on its page in Home Assistant shows.
  rt::library_event("esphome.screen_browse", {{"entity", setup.home}, {"list", l.kind.empty() ? "open" : l.kind}, {"offset", std::to_string(l.next)},
                                              {"view", std::to_string(++rt::library_view_id)}});
}
static void draw_head();
static void draw_foot(bool again = false);
static bool fit_wall(int lines);
static void type_end();
static void type_begin();
static void say(const char *text) {
  if (!note) return;
  lv_label_set_text(note, text ? text : "");
  lv_obj_set_flag(note, LV_OBJ_FLAG_HIDDEN, !text);
  lv_obj_set_flag(window, LV_OBJ_FLAG_HIDDEN, text != nullptr);
}
// The list on the wall changed whole: every row anew from `pos`.
static void hang(float pos) {
  if (!fit_wall(list.kind == SEARCH ? 2 : 1)) return;
  slots.assign(wall.slots, Slot{});
  missed.clear();
  strip = -1;
  slide = Slide{};
  slide.reach(wall.far_end(list.items.size()));
  slide.to(pos);
  say(!list.started() ? screen_text::tr(screen_text::txt::media_loading) : list.failed ? screen_text::tr(screen_text::txt::media_library_failed)
      : !list.items.empty() ? nullptr : list.kind == SEARCH ? setup.search_none.c_str() : screen_text::tr(screen_text::txt::media_library_empty));
  shown = -1;
  if (!list.items.empty()) show(true);
}
static void fetch(List &&next) {
  coming = std::move(next);
  waiting = true;
  tries = 0;
  ask();
  draw_head();
}
// A part came into the list on its way: it takes the wall, or the wall grows by it.
static void arrived(size_t before) {
  asking = false;
  tries = 0;
  if (waiting) {
    if (coming.folder) behind.emplace_back(std::move(list), slide.pos);  // what Back goes to
    list = std::move(coming);
    coming = List{};
    waiting = false;
    hang(0);
    draw_head();
  } else {
    // The row that was not full is drawn again; the window stays where it is.
    const int row = static_cast<int>(before / wall.columns);
    for (auto &slot : slots) if (slot.row >= row) slot = Slot{};
    missed.clear();
    slide.reach(wall.far_end(list.items.size()));
    show(true);
  }
  ESP_LOGI(TAG, "%s: %u items%s", list.kind.empty() ? list.title.c_str() : list.kind.c_str(), (unsigned) list.items.size(), list.ended ? "" : " so far");
}
void received(Answer &&answer) {
  if (!root) return;
  if (answer.setup.ready()) {
    const std::string entity = room < setup.rooms.size() ? setup.rooms[room].entity : std::string(), name = room < setup.rooms.size() ? setup.rooms[room].name : std::string();
    setup = std::move(answer.setup);
    // The room of the page it was opened from, the room it was on, the one where music plays, or the first.
    size_t found = room_of_page(setup.rooms, page_players);
    page_players.clear();
    for (size_t i = 0; i < setup.rooms.size() && found == setup.rooms.size(); ++i) if (setup.rooms[i].entity == entity && setup.rooms[i].name == name) found = i;
    for (size_t i = 0; i < setup.rooms.size() && found == setup.rooms.size(); ++i) {
      const Tile *t = effects_page::tile_of ? effects_page::tile_of(setup.rooms[i].entity) : nullptr;
      if (t && t->state == "playing") found = i;
    }
    room = found < setup.rooms.size() ? found : 0;
    if (waiting && coming.kind.empty() && !coming.folder) section = coming.kind = answer.list;
    draw_head();
    draw_foot(true);
    if (typing_due) {
      typing_due = false;
      if (setup.search.empty()) straight = false; else type_begin();
    }
  }
  List &l = wanted();
  const size_t before = l.items.size();
  if (l.take(std::move(answer))) arrived(before);
}
bool received(media_library::Answer &&answer) {
  if (!root) return false;
  List &l = wanted();
  const size_t before = l.items.size();
  if (l.take(std::move(answer))) arrived(before);
  return true;
}

// ---- what a finger does ----
static void remark() {
  bool changed = false;
  lv_layer_t layer;
  for (int s = 0; s < static_cast<int>(slots.size()); ++s) {
    if (slots[s].row < 0) continue;
    for (int c = 0; c < wall.columns; ++c) {
      const size_t index = static_cast<size_t>(slots[s].row) * wall.columns + c;
      if (index >= list.items.size()) break;
      const bool on = is_marked(list.items[index]);
      if (on == ((slots[s].marks >> c & 1) != 0)) continue;
      if (!changed) lv_canvas_init_layer(canvas, &layer);
      changed = true;
      draw_name(&layer, s, c, list.items[index], on);
      // Each place by itself: its words are this round's.
      lv_canvas_finish_layer(canvas, &layer);
      lv_canvas_init_layer(canvas, &layer);
      slots[s].marks ^= 1u << c;
    }
  }
  if (!changed) return;
  lv_canvas_finish_layer(canvas, &layer);
  show(true);
}
static void tapped(size_t index, bool hold) {
  const Item item = list.items[index];
  switch (media_library::tap_of(item.flags, hold)) {
    case media_library::Tap::open: {
      if (waiting && coming.folder == item.token) return;
      List next;
      next.folder = item.token;
      next.title = item.title;
      fetch(std::move(next));
      break;
    }
    case media_library::Tap::play:
      starting = item.token;
      starting_at = now_ms();
      starting_title = item.title;
      starting_room = room;
      failed_at = 0;
      rt::library_event("esphome.screen_play", {{"entity", setup.home}, {"item", std::to_string(item.token)}, {"source", ""}, {"room", std::to_string(room)}});
      ESP_LOGI(TAG, "Play %s on %s", item.title.c_str(), setup.rooms[room].name.c_str());
      remark();
      draw_foot();
      break;
    case media_library::Tap::none: break;
  }
}
static void start_failed() {
  starting = 0;
  failed_at = std::max<uint32_t>(1, now_ms());
  remark();
  draw_foot();
}
void said(uint32_t token, bool playing) {
  if (!root || token != starting) return;  // an earlier tap's
  if (!playing) { start_failed(); return; }
  marked = starting;
  marked_room = starting_room;
  starting = 0;
  remark();
  draw_foot();
}
static int under_finger() {
  auto *input = lv_indev_active();
  if (!input || shown < 0) return -1;
  lv_point_t p;
  lv_indev_get_point(input, &p);
  lv_area_t at;
  lv_obj_get_coords(window, &at);
  return wall.at(p.x - at.x1, p.y - at.y1, shown, list.items.size());
}
static void hurry(bool on) {
  if (on == hurried) return;
  hurried = on;
  if (on) { fast.start(); pace = Pace{}; return; }
  fast.stop();
  if (pace.steps > 10 && pace.last > pace.from)
    ESP_LOGI(TAG, "moved %s: %u steps in %u ms (%u a second), longest gap %u ms, %u rows late", pace.past ? "past LVGL" : "through LVGL", (unsigned) pace.steps,
             (unsigned) (pace.last - pace.from), (unsigned) (pace.steps * 1000 / (pace.last - pace.from)), (unsigned) pace.longest, (unsigned) pace.rows);
}
static void window_event(lv_event_t *e) {
  static bool opened = false;  // a hold that opened: the finger that leaves then taps nothing
  static uint32_t moved_at = 0;
  const auto code = lv_event_get_code(e);
  const uint32_t now = now_ms();
  if (code == LV_EVENT_PRESSED) {
    slide.press();
    // Beside the keyboard a finger puts it away, and does nothing else.
    opened = keys.shown();
    if (opened) type_end();
    moved_at = now;
    hurry(true);
  } else if (code == LV_EVENT_PRESSING) {
    lv_point_t v;
    lv_indev_get_vect(lv_indev_active(), &v);
    slide.drag(v.y, now - moved_at);
    moved_at = now;
    show();
  } else if (code == LV_EVENT_LONG_PRESSED) {
    const int index = opened || slide.moved || slide.caught ? -1 : under_finger();
    if (index >= 0 && (list.items[index].flags & media_library::CAN_EXPAND)) { opened = true; tapped(index, true); }
  } else if (code == LV_EVENT_RELEASED) {
    const int index = under_finger();
    if (slide.release() && !opened && index >= 0) tapped(index, false);
  } else if (code == LV_EVENT_PRESS_LOST) {
    slide.release();
  }
}
// ---- the search ----
static calendar_paint::Faces faces() {
  return {rt::label_font,       rt::small_font, rt::control_font,   rt::watch_font,
          rt::watch_value_font, rt::clock_font, rt::mini_icon_font, rt::tile_icon_font()};
}
static calendar_card::Measure measure() {
  calendar_card::Measure m;
  const auto f = faces();
  for (int i = 0; i < calendar_card::FACES; ++i) m.line[i] = f[i] ? lv_font_get_line_height(f[i]) : 0;
  m.width = [f](calendar_card::Face face, const std::string &s) { return f[face] ? rt::text_width(s, f[face]) : 1 << 20; };
  m.circle = rt::cell_circle > 0 ? rt::cell_circle : ui::px(54);
  return m;
}
static void type_end() {
  straight = false;
  keys.hide();
  draw_head();
  if (!list.items.empty()) show(true);
}
// The words go to the app, and the wall waits for what it finds: what stood there is no answer to them.
static void search_for(const std::string &text) {
  if (text.empty()) return;
  query = text;
  section = SEARCH;
  behind.clear();
  list = List{};
  hang(0);
  if (!root) return;
  List next;
  next.kind = SEARCH;
  fetch(std::move(next));
  type_end();
}
static void type_begin() {
  keyboard::Spec spec;
  spec.hint = setup.search_hint;
  spec.send_word = setup.search;
  spec.most = 100;  // what the app takes (music_screen.py QUERY_LIMIT)
  spec.least = 1;
  keyboard::reset(entry);
  slide.speed = 0;
  keys.on.allow = [](calendar_card::HitKind kind) { return root && (kind == keyboard::KEY || effects_page::steady()); };
  keys.on.send = search_for;
  keys.on.hidden = type_end;
  keys.show(root, measure(), faces(), overlay_card::screen_width(), overlay_card::screen_height(), detail_bar::bottom(), entry, spec);
  draw_head();
}
static void back_event(lv_event_t *) {
  if (!effects_page::steady()) return;
  if (keys.shown() && !straight) { type_end(); return; }
  // Out of an artist or an album to the list it was opened from, where it stood.
  if (waiting && coming.folder) { waiting = asking = false; coming = List{}; draw_head(); return; }
  if (list.folder && !behind.empty()) {
    waiting = asking = false;
    coming = List{};
    list = std::move(behind.back().first);
    const float pos = behind.back().second;
    behind.pop_back();
    hang(pos);
    draw_head();
    return;
  }
  lv_async_call([](void *) { close(); }, nullptr);
}
static void rail_event(lv_event_t *e) {
  const size_t index = static_cast<size_t>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
  if (!effects_page::steady()) return;
  // The key after the lists is the search's.
  if (index == setup.sections.size() && !setup.search.empty()) { if (!keys.shown()) type_begin(); return; }
  if (index >= setup.sections.size()) return;
  if (keys.shown()) type_end();
  // The list that stands there already goes back to its top.
  if (!waiting && !list.folder && setup.sections[index].kind == section) { slide.speed = 0; slide.to(0); show(); return; }
  section = setup.sections[index].kind;
  behind.clear();
  List next;
  next.kind = section;
  fetch(std::move(next));
}

// ---- the rooms ----
static void menu_close() {
  if (menu) lv_obj_delete(menu);
  menu = nullptr;
  menu_rows.clear();
}
static void room_event(lv_event_t *e) {
  const size_t index = static_cast<size_t>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
  if (!effects_page::steady() || index >= setup.rooms.size()) return;
  room = index;
  page_players.clear();
  lv_async_call([](void *) { menu_close(); draw_head(); remark(); draw_foot(true); }, nullptr);
}
static void menu_open(lv_event_t *) {
  if (!effects_page::steady() || menu || setup.rooms.size() < 2) return;
  if (keys.shown()) type_end();
  const auto m = effects_page::screen_metrics();
  const int width = overlay_card::screen_width(), height = overlay_card::screen_height(), y = m.bar_y + m.bar + m.gap / 2;
  menu = plain(root, 0, 0, width, height);
  lv_obj_add_flag(menu, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_bg_opa(menu, 120, 0);
  lv_obj_set_style_bg_color(menu, theme::color(theme::CAMERA_PAGE), 0);
  lv_obj_add_event_cb(menu, [](lv_event_t *e) {
    if (lv_event_get_target(e) == lv_event_get_current_target(e)) lv_async_call([](void *) { menu_close(); }, nullptr);
  }, LV_EVENT_SHORT_CLICKED, nullptr);
  const int rows = static_cast<int>(setup.rooms.size()), row_h = std::min(std::max(ui::touch_min(), m.row_h), (height - y - m.pad) / rows);
  const int panel_w = std::min(width - 2 * m.pad, ui::px(320));
  auto *panel = plain(menu, width - m.pad - panel_w, y, panel_w, rows * row_h);
  lv_obj_add_flag(panel, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(panel, theme::color(theme::RAISED), 0);
  lv_obj_set_style_radius(panel, m.radius, 0);
  lv_obj_set_style_clip_corner(panel, true, 0);
  lv_obj_set_style_outline_width(panel, 1, 0);
  lv_obj_set_style_outline_color(panel, theme::color(theme::RAISED_LINE), 0);
  const int text_h = lv_font_get_line_height(name_font()), icon_h = lv_font_get_line_height(icons());
  for (int i = 0; i < rows; ++i) {
    const bool on = static_cast<size_t>(i) == room;
    auto *row = plain(panel, 0, i * row_h, panel_w, row_h);
    lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(row, theme::color(on ? theme::ACCENT_TINT : theme::RAISED), 0);
    lv_obj_set_style_bg_color(row, theme::color(theme::CARD_PRESSED), LV_STATE_PRESSED);
    kit::taps(row, room_event, reinterpret_cast<void *>(static_cast<intptr_t>(i)));
    auto *icon = glyph(row, "\U000F04C3", icons(), on ? theme::ACCENT : theme::MUTED);
    lv_obj_set_pos(icon, m.inset, (row_h - icon_h) / 2);
    const int x = m.inset + m.icon + ui::px(10);
    words(row, setup.rooms[i].name, name_font(), on ? theme::ACCENT : theme::INK, LV_TEXT_ALIGN_LEFT, x, (row_h - text_h) / 2, panel_w - x - m.inset);
    menu_rows.push_back(row);
  }
}

// ---- the head, the rail and the foot ----
static void draw_head() {
  if (!root) return;
  const auto m = effects_page::screen_metrics();
  const List &l = wanted();
  std::string name = l.folder ? l.title : std::string(screen_text::tr(screen_text::txt::media_library));
  if (!l.folder) for (const auto &s : setup.sections) if (s.kind == section) name = s.name;
  if (!l.folder && section == SEARCH) name = query;
  if (name != lv_label_get_text(title)) lv_label_set_text(title, name.c_str());
  // The room, at the right of the bar, in a key as wide as its name.
  if (pill) { lv_obj_delete(pill); pill = nullptr; }
  const int width = overlay_card::screen_width();
  int right = width - 2 * m.pad;
  if (room < setup.rooms.size()) {
    const auto slot = detail_bar::right_slot(root);
    const int text_w = std::min(rt::text_width(setup.rooms[room].name, name_font()), width / 3), h = slot.h;
    const int w = text_w + m.icon + ui::px(8) + 2 * ui::px(16);
    right = slot.x + slot.w - w;
    pill = plain(root, right, slot.y, w, h);
    lv_obj_set_style_radius(pill, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(pill, LV_OPA_COVER, 0);
    theme::ground(pill, theme::KEY);
    lv_obj_set_style_bg_color(pill, theme::color(theme::KEY_PRESSED), LV_STATE_PRESSED);
    lv_obj_add_flag(pill, LV_OBJ_FLAG_CLICKABLE);
    kit::taps(pill, menu_open, nullptr);
    auto *icon = glyph(pill, "\U000F04C3", icons(), theme::INK);
    lv_obj_align(icon, LV_ALIGN_LEFT_MID, ui::px(16), 0);
    words(pill, setup.rooms[room].name, name_font(), theme::INK, LV_TEXT_ALIGN_LEFT, ui::px(16) + m.icon + ui::px(8), (h - lv_font_get_line_height(name_font())) / 2, text_w + 2);
  }
  const auto back = detail_bar::back_slot(root);
  const int from = back.x + back.w + ui::px(12);
  lv_obj_set_x(title, from);
  lv_obj_set_width(title, std::max(1, right - ui::px(12) - from));
  // The rail: the lists under one another, sharing the height the wall has.
  const size_t lists = setup.sections.size(), all = lists + (setup.search.empty() ? 0 : 1);
  if (rail.size() != all) {
    for (auto *key : rail) lv_obj_delete(key);
    rail.clear();
    const int top = lv_obj_get_style_y(window, LV_PART_MAIN), n = std::max<int>(5, all), room_h = wall.h + m.gap;
    const int pitch = room_h / n, w = rail_w;
    for (size_t i = 0; i < all; ++i) {
      auto *key = plain(root, detail_bar::metrics().bar_x, top + static_cast<int>(i) * pitch, w, pitch - m.gap);
      lv_obj_set_style_radius(key, m.radius, 0);
      lv_obj_set_style_bg_opa(key, LV_OPA_COVER, 0);
      lv_obj_add_flag(key, LV_OBJ_FLAG_CLICKABLE);
      kit::taps(key, rail_event, reinterpret_cast<void *>(static_cast<intptr_t>(i)));
      const int h = pitch - m.gap;
      words(key, i < lists ? setup.sections[i].name : setup.search, name_font(), theme::INK, LV_TEXT_ALIGN_CENTER, ui::px(4), (h - lv_font_get_line_height(name_font())) / 2, w - 2 * ui::px(4));
      rail.push_back(key);
    }
  }
  for (size_t i = 0; i < rail.size(); ++i) {
    const bool on = keys.shown() ? i == lists : section == (i < lists ? setup.sections[i].kind.c_str() : SEARCH);
    lv_obj_set_style_bg_color(rail[i], theme::color(on ? theme::ACCENT : theme::CARD), 0);
    lv_obj_set_style_bg_color(rail[i], theme::color(on ? theme::ACCENT : theme::CARD_PRESSED), LV_STATE_PRESSED);
    if (auto *text = lv_obj_get_child(rail[i], 0)) lv_obj_set_style_text_color(text, theme::color(on ? theme::ON_ACCENT : theme::INK), 0);
  }
}
static Tile *player_tile() {
  if (room >= setup.rooms.size()) return nullptr;
  for (size_t i = 0; i < rt::model.count; ++i) if (rt::model.tiles[i].entity == setup.rooms[room].entity) return &rt::model.tiles[i];
  return nullptr;
}
static void play_event(lv_event_t *) {
  Tile *t = player_tile();
  if (!t || !effects_page::steady()) return;
  rt::wish(*t, optimistic::Field::PLAYING, t->state == "playing" ? "0" : "1", "media_player.media_play_pause", "", "", rt::media_entity(*t));
  draw_foot();
}
static void volume_event(lv_event_t *e) {
  Tile *t = player_tile();
  if (!t) return;
  const float value = lv_slider_get_value(static_cast<lv_obj_t *>(lv_event_get_target(e))) / 100.0f;
  const int percent = static_cast<int>(std::lround(value * 100));
  rt::wish(*t, optimistic::Field::VOLUME, std::to_string(percent), "media_player.volume_set", "volume_level", plugin_wish::number(percent / 100.0), rt::media_entity(*t));
}
// What plays in the room, or what a tap is doing: drawn again only when it says something else, and never under a finger
// on its volume.
static void draw_foot(bool again) {
  if (!root) return;
  if (volume && lv_obj_has_state(volume, LV_STATE_PRESSED)) return;
  const Tile *t = player();
  const bool playing = t && t->state == "playing", loaded = t && (playing || t->state == "paused" || t->state == "buffering");
  std::string first, second;
  theme::Role role = theme::INK;
  if (starting) { first = starting_title; second = setup.starting; role = theme::ACCENT; }
  else if (failed_at) { first = starting_title; second = setup.failed; }
  else if (loaded && !t->extra().media_title.empty()) { first = t->extra().media_title; second = t->extra().media_artist; }
  else first = setup.nothing;
  const int level = t && std::isfinite(t->volume) ? static_cast<int>(std::lround(t->volume * 100)) : -1;
  const std::string now = first + '\n' + second + '\n' + std::to_string(level) + (playing ? "p" : "") + (loaded ? "l" : "");
  if (now == foot_said && !again) return;
  foot_said = now;
  lv_obj_clean(foot);
  play_key = volume = nullptr;
  const auto m = effects_page::screen_metrics();
  const int w = lv_obj_get_style_width(foot, LV_PART_MAIN), h = lv_obj_get_style_height(foot, LV_PART_MAIN), key = h - 2 * ui::px(6);
  int x = w - ui::px(8) - key;
  if (loaded) {
    play_key = kit::key(foot, {.at = {x, (h - key) / 2, key, key}, .icon = playing ? "\U000F03E4" : "\U000F040A", .tone = kit::ACCENT, .on_tap = play_event});
  }
  if (level >= 0) {
    const int vw = w / 4;
    x -= vw + ui::px(24);
    volume = volume_slider(foot, x, 0, vw, h, level);
    lv_obj_add_event_cb(volume, volume_event, LV_EVENT_RELEASED, nullptr);
    x -= m.icon + ui::px(14);
    auto *icon = glyph(foot, "\U000F057E", icons(), theme::MUTED);
    lv_obj_set_pos(icon, x, (h - lv_font_get_line_height(icons())) / 2);
  }
  const lv_font_t *big = name_font(), *small = cover_font();
  const int big_h = lv_font_get_line_height(big), small_h = second.empty() ? 0 : lv_font_get_line_height(small), top = (h - big_h - small_h) / 2, left = m.inset;
  words(foot, first, big, starting || first != setup.nothing ? role : theme::MUTED, LV_TEXT_ALIGN_LEFT, left, top, x - left - ui::px(12));
  if (!second.empty()) words(foot, second, small, starting ? theme::ACCENT : theme::MUTED, LV_TEXT_ALIGN_LEFT, left, top + big_h, x - left - ui::px(12));
}

// ---- step by step ----
// The rows past the window, one a step, the way the wall goes first: a flick finds them drawn.
static void draw_ahead() {
  if (shown < 0 || list.items.empty()) return;
  const int rows = wall.rows(list.items.size()), first = wall.first(shown), last = wall.last(shown), spare = wall.slots - (last - first + 1);
  const bool up = slide.speed < 0;
  for (int n = 1; n <= spare * 2 / 3; ++n) {
    const int row = up ? first - n : last + n;
    if (row >= 0 && row < rows && !held(row)) { draw_row(row); return; }
  }
  for (int n = 1; n <= spare / 3; ++n) {
    const int row = up ? last + n : first - n;
    if (row >= 0 && row < rows && !held(row)) { draw_row(row); return; }
  }
}
static void step(lv_timer_t *) {
  if (!root) return;
  const uint32_t now = now_ms(), ms = std::min<uint32_t>(now - stepped_at, 100);
  stepped_at = now;
  const bool runs = slide.run(ms);
  if (shown >= 0) show();
  hurry(runs);
  draw_ahead();
  if (now - looked_at < LOOK_MS) return;
  looked_at = now;
  missed.erase(std::remove_if(missed.begin(), missed.end(), [&](const auto &m) { return now - m.second > 20000; }), missed.end());
  if (covers_due) {
    const bool fast = std::fabs(slide.speed) >= CALM;
    choose_strip();
    covers_due = fast;  // again once it is slow: the rows drawn ahead
  }
  // The list goes on before a finger reaches its end.
  if (!asking && !waiting && list.started() && !list.ended && shown >= 0 && wall.rows(list.items.size()) * wall.pitch_y < shown + 5 * wall.h) ask();
  // A search asks every music service, which may take longer than a list of the library.
  if (asking && now - asked_at > (wanted().kind == SEARCH ? 2 * ASK_AGAIN_MS : ASK_AGAIN_MS)) {
    if (++tries < ASK_TRIES) ask();
    else if (waiting) {
      coming.failed = coming.ended = true;
      arrived(0);
    } else {
      asking = false;
      list.ended = true;
    }
  }
  if (starting && now - starting_at > STARTING_MS) start_failed();
  if (failed_at && now - failed_at > FAILED_MS) failed_at = 0;
  draw_foot();
}

// ---- open and close ----
static void build() {
  const auto m = effects_page::screen_metrics();
  const int width = overlay_card::screen_width(), height = overlay_card::screen_height(), side = detail_bar::metrics().bar_x;
  root = effects_page::page_root();
  lv_obj_set_style_pad_left(root, 0, 0);
  lv_obj_set_style_pad_right(root, 0, 0);
  lv_obj_set_style_bg_color(root, theme::color(theme::PAGE), 0);
  const auto bar = detail_bar::make(root, "", {detail_bar::BACK, back_event});
  back_key = bar.back;
  title = bar.title;
  lv_obj_set_style_text_align(title, LV_TEXT_ALIGN_LEFT, 0);
  const int top = detail_bar::bottom() + m.gap, foot_h = ui::px(60), foot_y = height - side - foot_h;
  rail_w = std::min(ui::px(124), width / 4);
  const int x = side + rail_w + m.gap - RING;
  wall = wall_of(width - x - side, foot_y - m.gap - top, ui::px(150), ui::px(12), lv_font_get_line_height(cover_font()));
  window = plain(root, x, top, wall.w, wall.h);
  lv_obj_add_flag(window, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_remove_flag(window, static_cast<lv_obj_flag_t>(LV_OBJ_FLAG_GESTURE_BUBBLE | LV_OBJ_FLAG_SCROLL_CHAIN));
  lv_obj_add_event_cb(window, window_draw, LV_EVENT_DRAW_MAIN, nullptr);
  for (auto code : {LV_EVENT_PRESSED, LV_EVENT_PRESSING, LV_EVENT_LONG_PRESSED, LV_EVENT_RELEASED, LV_EVENT_PRESS_LOST})
    lv_obj_add_event_cb(window, window_event, code, nullptr);
  note = words(root, "", name_font(), theme::MUTED, LV_TEXT_ALIGN_CENTER, x, top + wall.h / 2 - lv_font_get_line_height(name_font()), wall.w);
  foot = plain(root, side, foot_y, width - 2 * side, foot_h);
  lv_obj_set_style_radius(foot, m.radius, 0);
  lv_obj_set_style_bg_opa(foot, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(foot, theme::color(theme::CARD), 0);
}
static bool make_ring() {
  const size_t bytes = static_cast<size_t>(wall.w) * wall.ring_h() * 2;
#ifdef USE_ESP32
  ring = static_cast<uint16_t *>(heap_caps_aligned_calloc(128, 1, (bytes + 127) & ~size_t(127), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
#else
  ring = static_cast<uint16_t *>(std::aligned_alloc(128, (bytes + 127) & ~size_t(127)));
#endif
  if (!ring) return false;
  canvas = lv_canvas_create(root);
  lv_obj_add_flag(canvas, LV_OBJ_FLAG_HIDDEN);
  lv_canvas_set_buffer(canvas, ring, wall.w, wall.ring_h(), LV_COLOR_FORMAT_RGB565);
  ring_dsc = lv_image_dsc_t{};
  ring_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
  ring_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
  ring_dsc.header.w = wall.w;
  ring_dsc.header.h = wall.ring_h();
  ring_dsc.header.stride = wall.w * 2;
  ring_dsc.data_size = bytes;
  ring_dsc.data = reinterpret_cast<const uint8_t *>(ring);
  return true;
}
static void drop_ring() {
  lv_image_cache_drop(&ring_dsc);
#ifdef USE_ESP32
  heap_caps_free(ring);
#else
  std::free(ring);
#endif
  ring = nullptr;
}
// The wall for a list with so many lines of words under its covers: another height of row is another ring. Whether there
// is one; without the memory the screen closes.
static bool fit_wall(int lines) {
  if (ring && wall.lines == lines) return true;
  shown = -1;
  if (ring) { lv_obj_delete(canvas); canvas = nullptr; drop_ring(); }
  wall = wall_of(wall.w, wall.h, ui::px(150), ui::px(12), lv_font_get_line_height(cover_font()), lines);
  if (make_ring()) return true;
  ESP_LOGE(TAG, "no memory for the wall (%d x %d)", wall.w, wall.ring_h());
  lv_async_call([](void *) { close(); }, nullptr);
  return false;
}
void open(bool search) {
  if (!media_library::available() || root) return;
  static bool hooked = false;
  if (!hooked) {
    // A page over the pages: what closes the cards closes it, the settings wait, and the way back to page 1 counts it.
    screen_hooks::cards_closed().push_back([]() { close(); });
    screen_hooks::away().push_back([]() { return visible(); });
    hooked = true;
  }
  if (section == SEARCH) section.clear();  // it opens on the first list
  page_players.clear();
  std::array<rt::Placement, rt::TILES_MAX> places;
  rt::place(rt::model, places);
  for (size_t i = 0; i < rt::model.count && i < places.size(); ++i)
    if (rt::shown_page && places[i].page == *rt::shown_page && rt::model.tiles[i].domain() == rt::Domain::MEDIA_PLAYER)
      page_players.push_back({rt::model.tiles[i].entity, rt::model.tiles[i].name});
  if (const size_t here = room_of_page(setup.rooms, page_players); here < setup.rooms.size()) room = here;
  build();
  if (!make_ring()) {
    ESP_LOGE(TAG, "no memory for the wall (%d x %d)", wall.w, wall.ring_h());
    close();
    return;
  }
  ESP_LOGI(TAG, "open: %d a row, %d rows in the ring of %u KB, %s", wall.columns, wall.slots, (unsigned) (wall.w * wall.ring_h() / 512),
           window_glass::ready() ? "past LVGL" : "through LVGL");
  stepped_at = looked_at = now_ms();
  stepper = lv_timer_create(step, STEP_MS, nullptr);
  list = List{};
  hang(0);
  fetch(List{});  // the setup anew, with the first list beside it
  draw_foot(true);
  straight = search;
  if (!search) return;
  // The words of the last time do; the first time they come with the first list.
  if (setup.search.empty()) typing_due = true; else type_begin();
}
void close() {
  if (!root) return;
  if (stepper) lv_timer_delete(stepper);
  stepper = nullptr;
  hurry(false);
  menu = nullptr;
  lv_obj_delete(root);
  keys.forget();
  root = title = pill = window = note = foot = canvas = back_key = play_key = volume = nullptr;
  rail.clear();
  menu_rows.clear();
  drop_ring();
  slots.clear();
  list = coming = List{};
  behind.clear();
  waiting = asking = straight = typing_due = false;
  strip = -1;
  shown = -1;
  starting = failed_at = 0;
  foot_said.clear();
  ESP_LOGI(TAG, "closed");
}
// The other look: the page's parts are made again, the list and its place stay.
void restyle() {
  if (!root) return;
  List kept = std::move(list);
  auto trail = std::move(behind);
  const float pos = slide.pos;
  const std::string here = section;
  close();
  open();
  if (!root) return;
  list = std::move(kept);
  behind = std::move(trail);
  coming = List{};
  waiting = asking = false;
  section = here;
  hang(pos);
  draw_head();
}
void flick() {
  if (!root || shown < 0) return;
  hurry(true);
  slide.speed = slide.pos * 2 < slide.end ? 4.0f : -4.0f;
}
std::string describe() {
  lv_obj_update_layout(lv_screen_active());
  auto centre = [](lv_obj_t *o) {
    if (!o) return std::string();
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    return std::to_string((a.x1 + a.x2) / 2) + "," + std::to_string((a.y1 + a.y2) / 2);
  };
  auto all = [&](const std::vector<lv_obj_t *> &objects) { std::string out; for (auto *o : objects) out += centre(o) + ";"; return out; };
  int covers = 0;
  for (const auto &slot : slots) for (int c = 0; c < wall.columns; ++c) covers += slot.row >= 0 && (slot.art >> c & 1);
  return "music=" + std::to_string(root != nullptr) + " list=" + (list.folder ? "folder" : list.kind) + " items=" + std::to_string(list.items.size()) +
         " ended=" + std::to_string(list.ended) + " pos=" + std::to_string(shown) + " end=" + std::to_string(slide.end) + " runs=" + std::to_string(slide.speed != 0) +
         " grid=" + std::to_string(wall.columns) + "x" + std::to_string(wall.slots) + " pitch=" + std::to_string(wall.pitch_x) + "," + std::to_string(wall.pitch_y) +
         " covers=" + std::to_string(covers) + " starting=" + std::to_string(starting) + " marked=" + std::to_string(marked) + " room=" + std::to_string(room) + " lines=" + std::to_string(wall.lines) + " typing=" + std::to_string(keys.shown()) +
         " back=" + centre(back_key) + " pill=" + centre(pill) + " window=" + centre(window) + " play=" + centre(play_key) + " rail=" + all(rail) + " rows=" + all(menu_rows);
}
}  // namespace music_screen
#else   // no ESP32-P4, or no pictures: no music screen
namespace music_screen {
void open(bool) {}
void close() {}
bool visible() { return false; }
void received(Answer &&) {}
bool received(media_library::Answer &&) { return false; }
void said(uint32_t, bool) {}
bool picture_want(picture_loader::Want &) { return false; }
bool art_answer(const std::string &, const std::string &, uint32_t) { return false; }
void restyle() {}
void flick() {}
std::string describe() { return "music=0"; }
}  // namespace music_screen
#endif
