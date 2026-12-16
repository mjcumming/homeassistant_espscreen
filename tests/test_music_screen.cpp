// The music screen's lists, wall and finger (components/smart_display/music_screen.h).
#include <cassert>
#include <cstdio>
#include <set>
#include "../components/smart_display/music_screen.h"
using namespace music_screen;

static std::vector<Item> some(unsigned from, unsigned count) {
  std::vector<Item> out;
  for (unsigned i = 0; i < count; ++i) { Item item; item.token = from + i + 1; item.title = "x"; out.push_back(item); }
  return out;
}
static Answer part(const char *list, unsigned offset, unsigned next, unsigned count) {
  Answer a; a.list = list; a.offset = offset; a.next = next; a.items = some(offset, count); return a;
}

int main() {
  // A list takes its parts in order, once each, and ends where the app says so.
  List list; list.kind = "playlist";
  assert(!list.started());
  assert(!list.take(part("album", 0, 40, 30)));      // the list asked before
  assert(list.take(part("playlist", 0, 31, 30)));    // one of the 31 was no item
  assert(!list.take(part("playlist", 0, 31, 30)));   // twice
  assert(!list.take(part("playlist", 40, 80, 30)));  // a gap
  assert(list.take(part("playlist", 31, 0, 9)) && list.ended && list.items.size() == 39);
  assert(!list.take(part("playlist", 0, 31, 30)));
  List broken; broken.kind = "album"; Answer failed = part("album", 0, 0, 0); failed.failed = true;
  assert(broken.take(std::move(failed)) && broken.failed && broken.ended);
  List later; later.kind = "album"; assert(later.take(part("album", 0, 40, 40)));
  failed = part("album", 40, 0, 0); failed.failed = true;
  assert(later.take(std::move(failed)) && !later.failed && later.ended && later.items.size() == 40);
  List folder; folder.folder = 7;
  media_library::Answer page; page.folder = 7; page.page = 0; page.pages = 2; page.items = some(0, 20);
  assert(folder.take(std::move(page)) && !folder.ended);
  page = {}; page.folder = 7; page.page = 1; page.pages = 2; page.items = some(20, 4);
  assert(folder.take(std::move(page)) && folder.ended && folder.items.size() == 24);
  assert(!folder.take(part("", 2, 0, 4)));

  // The CrowPanel's wall: four covers a row, and every line of every window comes from the row that belongs there.
  const Wall wall = wall_of(648, 344, 160, 22, 20);
  assert(wall.columns == 4 && wall.art == 140);
  const size_t count = 130;
  assert(wall.rows(count) == 33 && wall.far_end(8 - 4) == 0);
  for (int pos = 0; pos <= wall.far_end(count); ++pos) {
    Piece p[2]; const int n = pieces(wall, pos, p);
    int lines = 0;
    for (int i = 0; i < n; ++i) {
      assert(p[i].to == lines && p[i].h > 0 && p[i].from >= 0 && p[i].from + p[i].h <= wall.ring_h());
      for (int line = 0; line < p[i].h; line += 7) {
        const int at = pos + p[i].to + line, row = at / wall.pitch_y;
        assert(p[i].from + line == wall.slot(row) * wall.pitch_y + at % wall.pitch_y);
      }
      lines += p[i].h;
    }
    assert(lines == wall.h);
    // The rows on show, with one before and one after, never share a slot.
    std::set<int> slots; int rows = 0;
    for (int row = std::max(0, wall.first(pos) - 1); row <= wall.last(pos) + 1; ++row, ++rows) slots.insert(wall.slot(row));
    assert(static_cast<int>(slots.size()) == rows);
  }
  assert(wall.at(10, 10, 0, count) == 0 && wall.at(647, 10, 0, count) == 3 && wall.at(10, 10, wall.pitch_y, count) == 4);
  assert(wall.at(-1, 10, 0, count) == -1 && wall.at(10, 344, 0, count) == -1);
  assert(wall.at(400, 20, 32 * wall.pitch_y, count) == -1);  // the last row holds two
  // Other glasses: never fewer than two a row, and a cover inside its column.
  for (int w : {200, 320, 480, 1100}) { const Wall o = wall_of(w, 300, 160, 12, 16); assert(o.columns >= 2 && o.art + 2 * RING <= o.pitch_x); }

  // A tap, a finger that trembles, a drag.
  Slide slide; slide.reach(1000);
  slide.press(); slide.drag(3, 16); slide.drag(-4, 16); assert(slide.release() && slide.pos == 0);
  slide.press(); slide.drag(-6, 16); slide.drag(-6, 16); assert(slide.moved && slide.pos == 12);  // nothing of the way is lost
  slide.drag(-20, 16); assert(slide.pos == 32 && slide.speed > 0); assert(!slide.release());
  // It runs on, slower, to a stop; a finger catches it without a tap.
  float last = slide.pos; int steps = 0;
  while (slide.run(16)) { assert(slide.pos >= last); last = slide.pos; assert(++steps < 1000); }
  assert(slide.pos > 60 && slide.pos < 1000);
  slide.speed = 2; slide.press(); assert(!slide.release());
  slide.press(); assert(slide.release());
  // It stops at both ends, and a list that got shorter takes it along.
  slide.speed = 50; while (slide.run(16)) {} assert(slide.pos == 1000);
  slide.speed = -50; while (slide.run(16)) {} assert(slide.pos == 0);
  slide.to(900); slide.reach(300); assert(slide.pos == 300);
  // The same flick goes about as far at 60 steps a second as at 25.
  Slide a, b; a.end = b.end = 100000; a.speed = b.speed = 1.5f;
  while (a.run(16)) {} while (b.run(40)) {}
  assert(std::fabs(a.pos - b.pos) < a.pos * 0.06f);
  // Where it will stop is known while it runs, so the covers there can be asked for.
  for (float speed : {0.6f, 2.0f, 4.0f, -3.0f}) {
    Slide s; s.end = 100000; s.pos = 50000; s.speed = speed;
    const int said = s.rest(); while (s.run(16)) {} assert(std::abs(s.pos - said) < 12);
    s.speed = 500; assert(s.rest() == s.end); s.held = true; assert(s.rest() == static_cast<int>(s.pos));
  }
  // A finger that rests before it leaves does not throw the wall.
  Slide rest; rest.end = 1000; rest.press(); rest.drag(-40, 16); for (int i = 0; i < 8; ++i) rest.drag(0, 16);
  rest.release(); const float stood = rest.pos; while (rest.run(16)) {} assert(rest.pos - stood < 3);
  // The room of the page it opens from, by entity and name; a page of several rooms, or of none, says nothing.
  {
    const std::vector<Room> rooms{{"m.main", "Main Floor"}, {"m.bed", "Bedroom"}, {"m.main", "Everywhere"}};
    assert(room_of_page(rooms, {{"m.bed", "Bedroom"}}) == 1);
    assert(room_of_page(rooms, {{"m.main", "Everywhere"}}) == 2);
    assert(room_of_page(rooms, {{"m.main", "Renamed"}}) == 0);
    assert(room_of_page(rooms, {{"m.tv", "TV"}, {"m.bed", "x"}}) == 1);
    assert(room_of_page(rooms, {{"m.bed", "Bedroom"}, {"m.main", "Main Floor"}}) == 3);
    assert(room_of_page(rooms, {}) == 3 && room_of_page({}, {{"m.bed", "Bedroom"}}) == 0);
  }
  puts("music screen ok");
}
