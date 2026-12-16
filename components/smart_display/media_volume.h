#pragma once
// How far one tap on volume down or volume up goes: small steps where it is quiet, larger ones as it gets louder, as an
// ear hears it. One per cent up to 10 %, two up to 20 %, five from there, so 0 to 100 % is 31 taps. The levels are the
// same both ways: a tap up and a tap down end where they began. Pure arithmetic, tests/test_media_volume.cpp.
namespace media_volume {
constexpr int QUIET = 10, LOW = 20;
// The level after a tap from `level` (per cent). One between two levels, which a phone may have set, goes to the next.
constexpr int step(int level, bool up) {
  const int at = level < 0 ? 0 : level > 100 ? 100 : level;
  const int size = (up ? at < QUIET : at <= QUIET) ? 1 : (up ? at < LOW : at <= LOW) ? 2 : 5;
  const int next = up ? (at / size + 1) * size : ((at + size - 1) / size - 1) * size;
  return next < 0 ? 0 : next > 100 ? 100 : next;
}
constexpr unsigned HOLD_STEP_MS = 280;  // a key held down takes the next step this often
}  // namespace media_volume
