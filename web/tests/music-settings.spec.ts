// The music screen's settings (docs/MUSIC_SCREEN.md): what a layout says of it, and nothing where the add-on chooses.
import { flushPromises, mount } from "@vue/test-utils";
import { beforeEach, describe, expect, it } from "vitest";
import MusicSettings from "../src/components/MusicSettings.vue";
import ButtonPressWizard from "../src/components/inspector/ButtonPressWizard.vue";
import { clean, opensOn, players, roomsOf, withEverywhere, withList, withRoom } from "../src/model/music";
import { kindOf } from "../src/model/button";
import { validatePageShape } from "../src/model/page-validation";
import * as pages from "../src/model/pages";
import { useDocumentStore } from "../src/stores/document";
import { useInventoryStore } from "../src/stores/inventory";
import { useScreenStore } from "../src/stores/screen";
import type { Inventory, PageLayout } from "../src/types";

const MAIN = "media_player.main", BED = "media_player.bed";
const tile = (id: string, entity: string, label: string, row: number) => ({ id, content: { kind: "entity", entityId: entity }, appearance: { label },
  interaction: {}, placement: { row, column: 0, columns: 1, rows: 1 } });
function layout(): PageLayout {
  const made = pages.emptyLayout("Music");
  made.pages[0].tiles = [tile("t1", MAIN, "Main Floor", 0), tile("t2", BED, "", 1)] as any;
  return made;
}

describe("what a layout says of its music", () => {
  it("finds the players once each, and says nothing that the add-on would choose anyway", () => {
    const here = layout();
    expect(players(here)).toEqual([{ entity: MAIN, name: "Main Floor" }, { entity: BED, name: "" }]);
    expect(roomsOf(here)).toEqual([{ entity: MAIN }, { entity: BED }]);
    expect(clean(here, { rooms: roomsOf(here), lists: ["playlist", "artist", "album", "radio"], script: "" })).toBeUndefined();
    expect(clean(here, { lists: ["radio"], script: "script.a" })).toEqual({ lists: ["radio"], script: "script.a" });
  });
  it("keeps a list and a room at least", () => {
    expect(withList(["radio"], "radio", false)).toEqual(["radio"]);
    expect(withList(["radio"], "album", true)).toEqual(["radio", "album"]);
    expect(opensOn(["playlist", "album"], "album")).toEqual(["album", "playlist"]);
    expect(withRoom([{ entity: MAIN }], MAIN, false)).toEqual([{ entity: MAIN }]);
  });
  it("hands Everywhere to a room that is left", () => {
    const all = withEverywhere([{ entity: MAIN }, { entity: BED }], true, "Everywhere");
    expect(all[2]).toEqual({ entity: MAIN, name: "Everywhere", everywhere: true });
    expect(withRoom(all, MAIN, false)).toEqual([{ entity: BED }, { entity: BED, name: "Everywhere", everywhere: true }]);
    expect(withEverywhere(all, false, "Everywhere")).toEqual([{ entity: MAIN }, { entity: BED }]);
  });
  it("is a part of the document, and a button opens it", () => {
    expect(() => validatePageShape({ ...layout(), music: { lists: ["radio"] } })).not.toThrow();
    expect(kindOf({ local: "music" })).toBe("music");
    expect(kindOf({ local: "music_search" })).toBe("music_search");
  });
});

describe("a layout with a button that opens the music", () => {
  it("is a layout the editor takes, as it came", () => {
    const from = layout();
    from.pages[0].tiles.push({ id: "t3", content: { kind: "builtin", name: "button" }, appearance: { label: "Browse" },
      interaction: { button: { tap: { local: "music" } } }, placement: { row: 2, column: 0, columns: 1, rows: 1 } } as any);
    from.pages[0].tiles.push({ id: "t4", content: { kind: "builtin", name: "button" }, appearance: { label: "Search" },
      interaction: { button: { tap: { local: "music_search" } } }, placement: { row: 2, column: 1, columns: 1, rows: 1 } } as any);
    from.music = { lists: ["playlist"], rooms: [{ entity: MAIN }, { entity: MAIN, name: "Everywhere", everywhere: true }], script: "script.play" };
    const kept = pages.validatePages(pages.clone(from), { columns: 4, rows: 5 } as any);
    expect(kept.music).toEqual(from.music);
    expect((kept.pages[0].tiles.find((one) => one.appearance.label === "Browse") as any).interaction.button).toEqual({ tap: { local: "music" } });
    expect((kept.pages[0].tiles.find((one) => one.appearance.label === "Search") as any).interaction.button).toEqual({ tap: { local: "music_search" } });
  });
});

describe("its settings", () => {
  beforeEach(() => {
    useInventoryStore().inventory = { csrf: "t", connected: true, entities: [{ id: BED, name: "Bedroom speaker" }, { id: "script.play", name: "Play it" }], screens: [] } as unknown as Inventory;
    const doc = useDocumentStore();
    doc.document = layout();
    doc.documentGrid = { columns: 4, rows: 5 } as any;
  });
  it("shows the rooms by their names and changes the draft", async () => {
    const view = mount(MusicSettings), doc = useDocumentStore();
    expect(view.find("#music-rooms").text()).toContain("Main Floor");
    expect(view.find("#music-lists").text()).toContain("Playlists");
    expect(view.find("#music-rooms").text()).toContain("Bedroom speaker");
    const switches = () => view.find("#music-rooms").findAll("[role=switch]");
    await switches()[2].trigger("click");
    await flushPromises();
    expect(doc.document!.music).toEqual({ rooms: [{ entity: MAIN }, { entity: BED }, { entity: MAIN, name: "Everywhere", everywhere: true }] });
    await switches()[2].trigger("click");
    await flushPromises();
    expect(doc.document!.music).toBeUndefined();
    await view.find("#music-lists").findAll("[role=switch]")[4].trigger("click");
    expect(doc.document!.music).toEqual({ lists: ["playlist", "artist", "album"] });
  });
});

describe("the button that opens the music", () => {
  it.each([[true, 1], [false, 0]])("is offered where the board has the music screen (%s)", async (has, offered) => {
    useInventoryStore().inventory = { csrf: "t", connected: true, entities: [], screens: [{ id: "s", name: "S", online: true, music_screen: has }] } as unknown as Inventory;
    useScreenStore().selected = "s";
    const view = mount(ButtonPressWizard, { props: { which: "tap", pages: [["p", "Home"]] } });
    await view.find("button").trigger("click");
    await flushPromises();
    expect(view.findAll(".wiz-kind-settings")).toHaveLength(1);
    expect(view.findAll(".wiz-kind-music")).toHaveLength(offered);
  });
});
