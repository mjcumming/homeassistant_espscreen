<script setup lang="ts">
// The music screen's settings, a part of the screen's Settings tab (docs/MUSIC_SCREEN.md): the lists at its left and the one
// it opens on, the rooms it plays in, and the script that plays where a house has rules of its own. They are part of the
// draft (the layout's `music`), so they undo, go with a copied layout and reach the screen with the next save.
import { computed } from "vue";
import { t } from "../i18n";
import SwitchRow from "./ui/SwitchRow.vue";
import UiSelect from "./ui/UiSelect.vue";
import { MUSIC_LISTS, clean, listsOf, opensOn, players, roomsOf, withEverywhere, withList, withRoom } from "../model/music";
import type { MusicList, MusicSettings } from "../types";
import { useDocumentStore } from "../stores/document";
import { useInventoryStore } from "../stores/inventory";

const doc = useDocumentStore();
const inv = useInventoryStore();
const lists = computed(() => listsOf(doc.document?.music));
const rooms = computed(() => roomsOf(doc.document));
const everywhere = computed(() => rooms.value.some((room) => room.everywhere));
const here = computed(() => players(doc.document).map(({ entity, name }) => ({ entity,
  name: name || inv.inventory.entities.find((one) => one.id === entity)?.name || entity })));
const listName = (list: MusicList) => t(`addon.music.${list}`);
const script = computed(() => doc.document?.music?.script ?? "");
const scripts = computed<[string, string][]>(() => {
  const found = inv.inventory.entities.filter((one) => one.id.startsWith("script.")).map((one) => [one.id, one.name || one.id] as [string, string]);
  if (script.value && !found.some(([id]) => id === script.value)) found.push([script.value, script.value]);
  return [["", t("editor.music.script_none")], ...found.sort((a, b) => a[1].localeCompare(b[1]))];
});
function change(next: MusicSettings) {
  doc.editDocument((draft) => {
    const music = clean(draft, { ...draft.music, ...next });
    if (music) draft.music = music; else delete draft.music;
  });
}
</script>

<template>
  <section class="set-card music-card" id="music-lists">
    <h4>{{ t("editor.music.lists") }}</h4>
    <p class="hint">{{ t("editor.music.hint") }}</p>
    <SwitchRow v-for="list in MUSIC_LISTS" :id="`music-list-${list}`" :key="list" :label="listName(list)" :model-value="lists.includes(list)"
      :disabled="lists.length === 1 && lists.includes(list)" @update:model-value="(on) => change({ lists: withList(lists, list, on) })" />
    <div class="music-row">
      <span>{{ t("editor.music.opens_on") }}</span>
      <UiSelect id="music-opens" :model-value="lists[0]" :options="lists.map((list) => [list, listName(list)] as const)"
        @update:model-value="(list) => change({ lists: opensOn(lists, list) })" />
    </div>
  </section>
  <section class="set-card music-card" id="music-rooms">
    <h4>{{ t("editor.music.rooms") }}</h4>
    <p class="hint">{{ t("editor.music.rooms_hint") }}</p>
    <SwitchRow v-for="{ entity, name } in here" :key="entity" :label="name" :model-value="rooms.some((room) => room.entity === entity && !room.everywhere)"
      @update:model-value="(on) => change({ rooms: withRoom(rooms, entity, on) })" />
    <SwitchRow v-if="here.length > 1" id="music-everywhere" :label="t('editor.music.everywhere')" :description="t('editor.music.everywhere_hint')"
      :model-value="everywhere" @update:model-value="(on) => change({ rooms: withEverywhere(rooms, on, t('editor.music.everywhere')) })" />
  </section>
  <section class="set-card music-card" id="music-script">
    <h4>{{ t("editor.music.script") }}</h4>
    <p class="hint">{{ t("editor.music.script_hint") }}</p>
    <UiSelect id="music-script-choice" :model-value="script" :options="scripts" @update:model-value="(id) => change({ script: id })" />
  </section>
</template>

<style scoped>
.music-card > :deep(.switch-row) { min-height: 36px; }
.music-row { display: flex; align-items: center; justify-content: space-between; gap: 12px; margin-top: 8px; white-space: nowrap; }
.music-row > :deep(.ui-select) { flex: 0 1 220px; }
</style>
