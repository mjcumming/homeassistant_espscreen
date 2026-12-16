// The steps of the volume keys (media_volume.h): small where it is quiet, the same levels up and down.
#include <cassert>
#include <cstdio>
#include <vector>
#include "components/smart_display/media_volume.h"
using media_volume::step;
int main() {
  std::vector<int> up{0};
  while (up.back() < 100) { const int next = step(up.back(), true); assert(next > up.back()); up.push_back(next); }
  assert(up.size() == 32);  // 31 taps from silence to full
  assert(up[7] == 7 && up[10] == 10 && up[11] == 12 && up[15] == 20 && up[16] == 25 && up[31] == 100);
  // Down over the same levels: a tap up and a tap down end where they began.
  for (size_t i = 1; i < up.size(); ++i) assert(step(up[i], false) == up[i - 1]);
  // A level in between, set from a phone, goes to the next one, never past it.
  assert(step(13, true) == 14 && step(13, false) == 12 && step(11, false) == 10 && step(22, true) == 25 && step(22, false) == 20 && step(99, true) == 100);
  for (int v = 0; v <= 100; ++v) assert((v == 100 || step(v, true) > v) && (v == 0 || step(v, false) < v));
  assert(step(0, false) == 0 && step(100, true) == 100 && step(-5, true) == 1 && step(140, false) == 95);
  std::puts("media_volume: the levels are the same both ways");
}
