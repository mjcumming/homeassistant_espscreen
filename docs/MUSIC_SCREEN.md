# The music screen

A screen of its own for a Music Assistant library: the lists at the left, a wall of covers that a finger scrolls, the room at the top and what plays there at the foot. A button tile opens it ("Open the music" as what its tap does, or "Search the music" to start on the keyboard).

A player's library card shows Home Assistant's media tree a page at a time and 48 items of a folder, by name. A house with 130 playlists never sees most of them there. The music screen shows the whole list, the last played first.

## Which boards have it

Every board with an ESP32-P4. On an ESP32-S3 a full redraw takes 50 to 110 ms (SWIPE_PROFILE.md), too slow to move a wall of covers, so those boards keep the player's library, which goes by pages.

How smoothly it moves depends on the panel. With an RGB panel (the CrowPanel Advanced 5) the covers are copied onto the glass past LVGL ("The wall"). With a MIPI-DSI panel, which the other P4 boards have, LVGL draws each step. The same way reached about 15 steps a second on the CrowPanel; it has not been measured on a MIPI-DSI board.

The firmware leaves the screen out on other chips (`music_screen.cpp`). `boards.json` says `music_screen` for the same boards (`tools/generate_board_shapes.py`), and the editor offers the button and the settings there only.

## What a finger does

- A tap on a playlist, an album or a radio station plays it in the room at the top. The cover gets a ring and the foot says "Starting" until music plays, or "Did not start".
- A tap on an artist opens its albums. In Favorites it plays radio based on the artist. Holding an album or a playlist opens what is in it. Back goes to the list where it stood.
- It opens in the room of the page it was opened from, when that page has the player of one room. Otherwise it stays in the room it was last in, or goes to the one where music plays.
- The room at the top opens the list of rooms.
- A tap on the list that is open goes back to its top.

## Favorites

The house's own short list, the one to open on: what has a heart in Music Assistant. Playlists come first, then artists, albums and radio stations, each by name and at most 40 of a kind. It's changed in Music Assistant, not on the screen, and shows the change the next time the list opens. Songs with a heart stay out, since hundreds of them would bury the rest.

## Search

The last key at the left opens the keyboard (KEYBOARD.md). "Search" closes it again and the wall shows what was found: up to 3 artists, 6 songs, 6 albums, 6 playlists and 6 radio stations, in that order. A second line under each name says what it is and whose ("Song · Eagles"). It looks in the library and in every music service Music Assistant has.

- A tap plays. An artist plays as radio, and a song goes on with music like it; with a script, those rules are the script's. Holding an artist, an album or a playlist opens it.
- While the keyboard is up, Back or a tap beside it puts it away and starts nothing.
- A button that searches (`{"local": "music_search"}`) opens the screen on the keyboard, and Back from there closes the screen. A firmware without it does nothing on that tap.
- The screen doesn't keep earlier searches, and opens on its first list the next time.

## Settings

The screen's Settings tab, Music screen. They're part of the layout (`layout.music`), so they go with the next save, with undo and with an exported layout. The part shows once a media player is on one of the screen's pages.

| Setting | In the layout | Without it |
|---|---|---|
| Lists and their order; the screen opens on the first | `lists` | playlists, artists, albums, radio |
| Rooms, and one that stands for all of them | `rooms`: `entity`, `name`, `everywhere` | every Music Assistant player on the layout |
| Play with a script | `script` | the player plays the item |

The script gets `uri`, `media_type`, `title`, `player` and `everywhere`. The screen waits for it up to 45 seconds; a script that ends with an error, or a player that isn't playing by then, is a start that failed. A house with one Spotify stream for every room needs this: something has to stop the other rooms first.

## How it works

The screen asks with the events the library already has, so there is no new permission.

| From | Message | What it says |
|---|---|---|
| Screen | `esphome.screen_browse` with `list: open` | The music opened. |
| App | `op: music` with `u` | The first list, the rooms, the lists and the words, from the layout. |
| Screen | `esphome.screen_browse` with `list` and `offset` | The next part of a list. |
| Screen | `esphome.screen_browse` with `list: search`, `query` and `offset` | What was typed, at most 100 bytes. |
| App | `op: music` with `k` and `n` | Items as `[number, title, flags, icon]`, with a second line as the fifth in a search, and where the next part starts (0 at the end). |
| Screen | `esphome.screen_play` with `item` and `room` | A tap. The next tap counts instead of the one before. |
| App | `op: music` with `w` and `ok` | What came of it. |

The lists come from `music_assistant.get_library`, 40 items at a time, and a search from `music_assistant.search`. The search's key shows once the app sends its words (`u.f`), so an app or a firmware without the search works as before. Covers go the way every picture goes (PICTURES.md), two rows as one picture.

### The wall

LVGL draws every cover and name again for each step of a finger. On an 800 x 480 panel that's about 15 steps a second. So the rows near the window are drawn once, into a ring of rows in PSRAM (2.1 MB there), and moving only copies a window of that ring:

- At rest, and wherever something lies over the wall, LVGL shows the ring like any picture.
- Under a finger, on an ESP32-P4 with an RGB panel, the PPA copies the window straight into the panel's frame buffer (`window_glass.h`). Nothing else writes there but LVGL's refresh, on the same loop.
- On a glass that hangs turned, the PPA turns the window on the way, to the place LVGL's own drawing has.
- On a MIPI-DSI panel LVGL draws the ring while it moves, too.

The ring holds the window and twice as much again. The covers of those rows are asked for too, the window's first. On a wall that runs fast, the screen asks for the covers where it will stop, which is known as soon as the finger lets go. Nothing is fetched while a finger drags fast.

### Measured

CrowPanel Advanced 5 (ESP32-P4, RGB, 800 x 480), 2026-12-15:

| How | Steps a second |
|---|---|
| Every cover and name its own LVGL object | 15 |
| One ready picture, moved by LVGL | 13 to 18 |
| One ready picture, copied to the panel | 58 to 60 |
| This screen, 130 items, a flick over half the list | 55, no row drawn late |
| This screen, a real library of more than 100 playlists with their covers | 52, no row drawn late |
| The same, the panel standing up (2026-12-16, 11,900 copies in four minutes of flicks) | 48 to 56, no row drawn late |

The screen logs one such line after each movement.

## What it doesn't do

- Music from anything but Music Assistant.
- Direct copies on a MIPI-DSI panel: those go through LVGL.

## Where it is

| Part | File |
|---|---|
| The list, the wall and the finger, without LVGL | `components/smart_display/music_screen.h`, `tests/test_music_screen.cpp` |
| The screen | `components/smart_display/music_screen.cpp` |
| The copy past LVGL | `components/smart_display/window_glass.h`, `glass_rgb_p4.cpp` |
| The app's side | `screen_manager/app/music_screen.py`, `manager/media.py` (`answer_music`, `answer_music_play`), `tests/test_music_screen.py` |
| The settings | `web/src/components/MusicSettings.vue`, `web/src/model/music.ts` |
