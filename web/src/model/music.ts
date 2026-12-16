// A screen's music screen as its settings show it (docs/MUSIC_SCREEN.md): which lists, which rooms and the script that
// plays. What a layout does not say is the add-on's to choose (music_screen.py), and the settings show that choice.
import { t } from "../i18n";
import type { MusicList, MusicRoom, MusicSettings, PageLayout } from "../types";

/** The lists there are, in the order they are offered, and those of a screen that says none. */
export const MUSIC_LISTS: readonly MusicList[] = ["favorite", "playlist", "artist", "album", "radio", "track", "podcast", "audiobook"];
export const USUAL_LISTS: readonly MusicList[] = ["playlist", "artist", "album", "radio"];

/** The players on a layout, each once, with the name of its first tile that has one. */
export function players(layout: PageLayout | null): { entity: string; name: string }[] {
  const found = new Map<string, string>();
  for (const page of layout?.pages ?? []) for (const tile of page.tiles) {
    if (tile.content.kind !== "entity" || !tile.content.entityId.startsWith("media_player.")) continue;
    const { entityId } = tile.content;
    found.set(entityId, found.get(entityId) || tile.appearance.label || "");
  }
  return [...found].map(([entity, name]) => ({ entity, name }));
}
export const hasPlayers = (layout: PageLayout | null) => players(layout).length > 0;
export const listsOf = (music?: MusicSettings): readonly MusicList[] => (music?.lists?.length ? music.lists : USUAL_LISTS);
export const roomsOf = (layout: PageLayout | null): MusicRoom[] =>
  layout?.music?.rooms?.length ? layout.music.rooms : players(layout).map(({ entity }) => ({ entity }));

/** The same settings without what is empty or as the add-on would choose it; nothing left is no settings at all. */
export function clean(layout: PageLayout, music: MusicSettings): MusicSettings | undefined {
  const usual = (a: unknown, b: unknown) => JSON.stringify(a) === JSON.stringify(b);
  const out: MusicSettings = {};
  if (music.rooms?.length && !usual(music.rooms, players(layout).map(({ entity }) => ({ entity })))) out.rooms = music.rooms;
  if (music.lists?.length && !usual(music.lists, USUAL_LISTS)) out.lists = music.lists;
  if (music.script) out.script = music.script;
  return Object.keys(out).length ? out : undefined;
}
/** One more list or one less; never none. */
export function withList(lists: readonly MusicList[], list: MusicList, on: boolean): MusicList[] {
  if (on) return lists.includes(list) ? [...lists] : [...lists, list];
  const left = lists.filter((one) => one !== list);
  return left.length ? left : [...lists];
}
/** The list the screen opens on is its first. */
export const opensOn = (lists: readonly MusicList[], first: MusicList): MusicList[] => [first, ...lists.filter((one) => one !== first)];
/** A room in or out; never none. "Everywhere" is the first room's player, for all of them. */
export function withRoom(rooms: readonly MusicRoom[], entity: string, on: boolean): MusicRoom[] {
  const single = rooms.filter((room) => !room.everywhere), all = rooms.filter((room) => room.everywhere);
  const next = on ? [...single, ...(single.some((room) => room.entity === entity) ? [] : [{ entity }])] : single.filter((room) => room.entity !== entity);
  if (!next.length) return [...rooms];
  return [...next, ...all.map((room) => (next.some((one) => one.entity === room.entity) ? room : { ...room, entity: next[0].entity }))];
}
export function withEverywhere(rooms: readonly MusicRoom[], on: boolean, name: string): MusicRoom[] {
  const single = rooms.filter((room) => !room.everywhere);
  return on && single.length ? [...single, { entity: single[0].entity, name, everywhere: true }] : single;
}
export const musicLine = (layout: PageLayout | null) => listsOf(layout?.music).map((list) => t(`addon.music.${list}`)).join(" · ");
