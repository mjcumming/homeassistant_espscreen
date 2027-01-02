#pragma once
// The music screen: a Music Assistant library as a wall of covers that a finger scrolls (docs/MUSIC_SCREEN.md).
//
// A player's library (media_library.h) shows Home Assistant's media tree a page at a time, 48 items of a folder. This is
// the other way to the same music: the lists of a Music Assistant library (playlists, artists, albums, radio) whole, the
// last played first, with the rooms it plays in at the top and what plays there at the foot. The app says which lists,
// which rooms and every word on it (screen_manager/app/music_screen.py), so a screen's own settings stay on its page in
// Home Assistant; an artist or an album opens through the library's own question (runtime_tiles::library_request).
//
// The wall is one ready-drawn picture. LVGL drawing 48 covers and names anew for every step of a finger reaches 15 steps
// a second on an 800 x 480 panel; a window of a picture that stands ready, copied onto the glass by the PPA, reaches 60
// (docs/MUSIC_SCREEN.md, "Measured"). So the rows near the window are drawn once into a ring of rows in PSRAM. At rest
// LVGL shows that ring like any picture; under a finger its window goes straight to the panel where the board has a way
// (window_glass.h), and through LVGL where it has none, or while something lies over the wall.
//
// This header is the part a PC can test (tests/test_music_screen.cpp; the app's side is in tests/test_music_screen.py);
// music_screen.cpp draws it.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>
#include "media_library.h"

namespace music_screen {
using media_library::Item;
using media_library::Rect;

constexpr const char *SEARCH = "search";  // the list of what was typed: its items have two lines of words
constexpr size_t MOST = 2000;             // items of a list a screen keeps
constexpr uint32_t STARTING_MS = 60000;   // a tap that nobody answers stops saying "starting" after this
constexpr uint32_t FAILED_MS = 6000;      // how long the foot says what did not start

struct Section { std::string kind, name; uint32_t icon = 0; };
struct Room { std::string entity, name; };
// The room a page is about, by the players on it: the one with a player's entity and name, else the first with its entity.
// rooms.size() for a page of no room, or of more than one: that page does not say where its music goes.
inline size_t room_of_page(const std::vector<Room> &rooms, const std::vector<Room> &players) {
  size_t found = rooms.size();
  for (const auto &player : players) {
    size_t here = rooms.size();
    for (size_t i = rooms.size(); i-- > 0;) if (rooms[i].entity == player.entity) here = i;
    for (size_t i = rooms.size(); i-- > 0;) if (rooms[i].entity == player.entity && rooms[i].name == player.name) here = i;
    if (here == rooms.size() || here == found) continue;
    if (found != rooms.size()) return rooms.size();
    found = here;
  }
  return found;
}
// What the app says when the screen opens: the player whose library it is, the lists, the rooms and the words.
struct Setup {
  std::string home;
  std::vector<Section> sections;
  std::vector<Room> rooms;
  std::string starting, failed, nothing;
  std::string search, search_hint, search_none;  // the key in the rail, its field's hint, and nothing found; empty: no search
  bool ready() const { return !home.empty() && !sections.empty() && !rooms.empty(); }
};
// One message of the app: a part of a list, with the setup beside the first one.
struct Answer {
  std::string entity, list;
  unsigned offset = 0, next = 0;  // where this part starts, and where the one after it does; 0 at the end
  bool failed = false;
  std::vector<Item> items;
  Setup setup;
};

// A list as it comes in, part by part, or an opened artist's or album's (`folder`), which comes by pages.
struct List {
  std::string kind, title;
  uint32_t folder = 0;
  std::vector<Item> items;
  unsigned next = 0;
  bool ended = false, failed = false;
  // Takes a part; whether it was the one this list waited for.
  bool take(Answer &&a) {
    if (ended || folder || a.list != kind || a.offset != next) return false;
    // A part that failed after others came leaves what is there; a first one says so.
    if (a.failed) { failed = items.empty(); ended = true; return true; }
    add(std::move(a.items));
    ended = a.next <= a.offset || items.size() >= MOST;
    next = a.next;
    return true;
  }
  bool take(media_library::Answer &&a) {
    if (ended || !folder || a.folder != folder || a.page != next) return false;
    if (a.failed) { failed = items.empty(); ended = true; return true; }
    add(std::move(a.items));
    next = a.page + 1;
    ended = next >= std::max(1u, a.pages);
    return true;
  }
  bool started() const { return next > 0 || ended; }

 protected:
  void add(std::vector<Item> &&more) {
    for (auto &item : more) { if (items.size() >= MOST) break; items.push_back(std::move(item)); }
  }
};

// ---- the wall ----
constexpr int RING = 5;  // the room round a cover for the ring that marks what plays
struct Wall {
  int w = 0, h = 0;                // the window
  int lines = 1;                   // of words under a cover
  int columns = 1, pitch_x = 1, pitch_y = 1, art = 1;
  int slots = 1;                   // the rows the ring of rows holds
  int rows(size_t count) const { return static_cast<int>((count + columns - 1) / columns); }
  int far_end(size_t count) const { return std::max(0, rows(count) * pitch_y - h); }
  int slot(int row) const { return row % slots; }
  int ring_h() const { return slots * pitch_y; }
  // The cover in column `c` of the row in slot `s`, in the ring's coordinates.
  Rect cover(int s, int c) const { return {c * pitch_x + RING, s * pitch_y + RING, art, art}; }
  // The rows a window at `pos` shows: [first, last].
  int first(int pos) const { return pos / pitch_y; }
  int last(int pos) const { return (pos + h - 1) / pitch_y; }
  // The item under a finger at x, y of the window; -1 between them and past the end.
  int at(int x, int y, int pos, size_t count) const {
    if (x < 0 || y < 0 || x >= columns * pitch_x || y >= h) return -1;
    const size_t index = static_cast<size_t>((y + pos) / pitch_y) * columns + x / pitch_x;
    return index < count ? static_cast<int>(index) : -1;
  }
};
// Covers of about `wish` pixels with their gaps, in columns that share the width; a row is a cover and its lines of words.
inline Wall wall_of(int w, int h, int wish, int gap, int line_h, int lines = 1) {
  Wall wall;
  wall.lines = lines;
  wall.w = w;
  wall.h = h;
  wall.columns = std::max(2, (w + wish / 2) / std::max(1, wish));
  wall.pitch_x = w / wall.columns;
  wall.art = std::max(16, wall.pitch_x - std::max(2 * RING, gap));
  wall.pitch_y = wall.art + 2 * RING + lines * line_h + gap;
  // What the window can show at once, and twice that for the way it goes: their covers come before the window does.
  wall.slots = 3 * (h / wall.pitch_y + 2);
  return wall;
}
// The window at `pos` in the ring of rows: one piece, or two where the ring starts over.
struct Piece { int from, to, h; };  // from the ring's line to the window's, so many lines
inline int pieces(const Wall &wall, int pos, Piece (&out)[2]) {
  const int from = pos % wall.ring_h(), first = std::min(wall.h, wall.ring_h() - from);
  out[0] = {from, 0, first};
  if (first == wall.h) return 1;
  out[1] = {0, first, wall.h - first};
  return 2;
}

// ---- the finger ----
constexpr int SLOP = 9;              // a finger that moved no further than this tapped
constexpr float STOP = 0.02f;        // pixels a millisecond: slower than this stands still
struct Slide {
  float pos = 0, speed = 0;          // pixels, pixels a millisecond
  int end = 0, total = 0;
  bool held = false, moved = false, caught = false;
  void press() { caught = std::fabs(speed) > STOP; held = true; moved = false; total = 0; speed = 0; }
  // The finger went `dy` down the glass in `ms`.
  void drag(int dy, uint32_t ms) {
    if (!held) return;
    total += dy;
    if (!moved) {
      if (std::abs(total) < SLOP) return;
      moved = true;
      dy = total;
    }
    to(pos - dy);
    speed = speed * 0.4f - 0.6f * dy / std::max<uint32_t>(1, ms);
  }
  // Whether the finger that left had tapped: it neither moved the wall nor stopped one that ran.
  bool release() {
    const bool tapped = held && !moved && !caught;
    held = false;
    if (!moved) speed = 0;
    return tapped;
  }
  // The wall runs on by itself, slower each step whatever the steps' length; whether it still runs.
  bool run(uint32_t ms) {
    if (held) return true;
    if (std::fabs(speed) < STOP) { speed = 0; return false; }
    const float was = pos;
    to(pos + speed * ms);
    speed = pos == was ? 0 : speed * std::pow(0.965f, ms / 16.0f);
    return true;
  }
  // Where the wall will stand when it ran out: the sum of what run() still goes, a step of 16 ms at a time.
  int rest() const { return static_cast<int>(std::max(0.0f, std::min(static_cast<float>(end), held ? pos : pos + speed * 16 / (1 - 0.965f)))); }
  void to(float where) { pos = std::max(0.0f, std::min(static_cast<float>(end), where)); }
  void reach(int new_end) { end = new_end; to(pos); }
};

// ---- what the rest of the firmware sees (music_screen.cpp) ----
void open(bool search = false);  // `search`: on the keyboard, and Back from there leaves
void close();
bool visible();
void received(Answer &&answer);
// A page of an artist or an album, asked through the library's question: whether it was this screen's.
bool received(media_library::Answer &&answer);
// What came of a tap that plays.
void said(uint32_t token, bool playing);
bool picture_want(picture_loader::Want &want);
bool art_answer(const std::string &entity, const std::string &url, uint32_t number);
void restyle();
std::string describe();  // what is on the glass, for the render harness
void flick();  // the wall thrown to its other end, as a finger would: to measure it without one
}  // namespace music_screen
