"""The music screen's lists: a Music Assistant library by kind, the most recently played first, page by page.

The library of a player's card (media_library.py) shows what Home Assistant's media browser answers: every media source of
the house at its top, a folder by its sort name, and 48 items of it. A house with more playlists than that never sees the
rest. The music screen asks Music Assistant's own action instead (`music_assistant.get_library`), which sorts and pages.

The rest is the library's: a screen gets a short number per item and never an address (media_library.Shelf), its covers
come by that number (picture_sources, `library:`), and a tap plays it by that number (answer_play).

A screen's layout may say what its music screen shows (`music`: validate below); without it every Music Assistant player
on the layout is a room. The screen learns all of it from the answer to its first question (`list: open`), so a change
on the screen's page in Home Assistant is there the next time the music opens, and the firmware knows no setting.
"""
import asyncio
import re
import time

import media_library
from i18n import t

PLATFORM = 'music_assistant'
# The lists a screen may ask for, as Music Assistant names their kind.
KINDS = ('playlist', 'artist', 'album', 'track', 'radio', 'podcast', 'audiobook')
# And the house's own short list: what has a heart in Music Assistant, of these kinds in this order. Songs stay out: a heart
# on a song is a person's liking of it, and hundreds of them would bury the few things a finger is after.
FAVORITE = 'favorite'
FAVORITES = ('playlist', 'artist', 'album', 'radio')
LISTS = (FAVORITE, *KINDS)
# What a person typed, looked for in the library and in every music service Music Assistant has: the kinds in the order they
# show, where Music Assistant's answer keeps them, and how many of each.
SEARCH = 'search'
FOUND = (('artist', 'artists', 3), ('track', 'tracks', 6), ('album', 'albums', 6), ('playlist', 'playlists', 6), ('radio', 'radio', 6))
QUERY_LIMIT = 100    # bytes
ORDERS = ('last_played_desc', 'sort_name', 'timestamp_added_desc', 'play_count_desc')
OPEN = 'open'        # the first question: the first list with the setup beside it
SHOWN = ('playlist', 'artist', 'album', 'radio')   # the lists of a screen that says none
MAX_ROOMS = 8
SCRIPT = re.compile(r'script\.[a-z0-9_]+')
RADIO_ICON = 'F0439'
HEART_ICON = 'F02D1'
PAGE = 40            # items asked of Music Assistant at a time; a message holds as many of them as fit
MAX_OFFSET = 5000    # further than any finger scrolls


START_SECONDS = 45   # how long a tap may take until music plays: a speaker that joins or leaves a group, a slow stream


def validate(value):
    """A layout's `music`: the rooms in their order (a player, its name here, and whether it stands for every room), the
    lists and the script that plays. A house whose rooms share one Spotify stream has rules of its own for a tap, and the
    script is where they stand; without one the player simply plays."""
    wrong = ValueError(t('addon.errors.layout.invalid_setting', setting='music'))
    if not isinstance(value, dict) or set(value) - {'rooms', 'lists', 'script'}:
        raise wrong
    clean = {}
    if 'rooms' in value:
        if not isinstance(value['rooms'], list) or len(value['rooms']) > MAX_ROOMS:
            raise wrong
        clean['rooms'] = []
        for room in value['rooms']:
            if not isinstance(room, dict) or set(room) - {'entity', 'name', 'everywhere'}:
                raise wrong
            entity, name = room.get('entity'), room.get('name', '')
            if not isinstance(entity, str) or not re.fullmatch(r'media_player\.[a-z0-9_]+', entity) or not isinstance(name, str) or len(name.encode()) > 48:
                raise wrong
            if not isinstance(room.get('everywhere', False), bool):
                raise wrong
            clean['rooms'].append({'entity': entity, **({'name': name.strip()} if name.strip() else {}),
                                   **({'everywhere': True} if room.get('everywhere') else {})})
    if 'lists' in value:
        lists = value['lists']
        if not isinstance(lists, list) or not lists or any(kind not in LISTS for kind in lists) or len(set(lists)) != len(lists):
            raise wrong
        clean['lists'] = list(lists)
    if value.get('script'):
        if not isinstance(value['script'], str) or not SCRIPT.fullmatch(value['script']):
            raise wrong
        clean['script'] = value['script']
    return clean


def rooms_of(layout, is_player):
    """The rooms of a layout's music screen, [{'entity', 'name'?, 'everywhere'?}]: those it names, or its own players."""
    named = [room for room in (layout.get('music') or {}).get('rooms', []) if is_player(room['entity'])]
    return named or [{'entity': entity} for entity in players_of(layout, is_player)][:MAX_ROOMS]


def players_of(layout, is_player):
    """The Music Assistant players on a layout, each once. The first is whose library the screen shows: a screen may ask
    only about what stands on it (player_request)."""
    entities = [tile['entity'] for tile in layout.get('tiles', []) if tile['entity'].startswith('media_player.')]
    return [entity for entity in dict.fromkeys(entities) if is_player(entity)]


def setup(layout, is_player, name_of, say):
    """What a screen is told when its music opens (`u` of the first answer), or None without a Music Assistant player.
    `name_of` names a player, `say` writes a text in the screen's language."""
    players = players_of(layout, is_player)
    if not players:
        return None
    return {'h': players[0],
            's': [[kind, media_library.short(say(f'addon.music.{kind}'), 32), HEART_ICON if kind == FAVORITE else media_library.CLASS_ICONS.get(kind, RADIO_ICON)]
                  for kind in (layout.get('music') or {}).get('lists') or SHOWN],
            'r': [[room['entity'], media_library.short(room.get('name') or name_of(room['entity']), 32)]
                  for room in rooms_of(layout, is_player)],
            # The search: its key in the rail, the hint in its field and what it says when nothing was found.
            'f': [media_library.short(say(f'addon.music.{word}'), 40) for word in ('search', 'search_hint', 'search_none')],
            'w': [media_library.short(say(f'addon.music.{word}'), 40) for word in ('starting', 'failed', 'nothing')]}


async def play(ha, room, others, item, script, seconds=START_SECONDS, sleep=asyncio.sleep, clock=time.monotonic):
    """Play an item in a room, by the screen's script when it has one; whether music plays there in the end. `others`:
    the players of the other rooms, for a room that stands for all of them."""
    entity, until = room['entity'], clock() + seconds
    if script:
        # A script's action comes back when the script is done, after the wait of any other question.
        await ha.request('call_service', wait=seconds, domain='script', service=script.split('.', 1)[1],
                         service_data={'uri': item['id'], 'media_type': item['type'], 'title': item['title'], 'player': entity,
                                       'everywhere': bool(room.get('everywhere'))})
    else:
        if room.get('everywhere') and others:
            await ha.call_service('media_player', 'join', {'entity_id': entity, 'group_members': others})
        if item['type'] in ('artist', 'track'):
            # An artist plays as radio, the artist and music like it, and a song goes on with music like it.
            await ha.call_service(PLATFORM, 'play_media', {'entity_id': entity, 'media_id': item['id'], 'media_type': item['type'],
                                                           'enqueue': 'replace', 'radio_mode': True})
        else:
            await ha.call_service('media_player', 'play_media', {'entity_id': entity, 'media_content_type': item['type'],
                                                                 'media_content_id': item['id']})
    while (ha.states.get(entity) or {}).get('state') != 'playing':
        if clock() >= until:
            return False
        await sleep(0.25)
    return True


def said(entity, token, playing):
    """What came of a tap (`op: music` with `w`, the item's number)."""
    return {'v': 1, 'op': 'music', 'e': entity, 'w': token, 'ok': 1 if playing else 0}


def wanted(request):
    """(list, order, offset) of a screen's question, or None for one this app does not answer. A search needs its words
    (query_of)."""
    kind, order = request.get('list'), request.get('order') or ORDERS[0]
    try:
        offset = int(request.get('offset') or 0)
    except (TypeError, ValueError):
        return None
    if kind not in (*LISTS, SEARCH) or order not in ORDERS or not 0 <= offset <= MAX_OFFSET:
        return None
    if kind == SEARCH and not query_of(request):
        return None
    return kind, order, offset


def query_of(request):
    """What a screen's search is for, as typed but for the spaces round it; '' without any."""
    query = request.get('query')
    return media_library.short(query, QUERY_LIMIT) if isinstance(query, str) else ''


def item_of(raw):
    """One item of Music Assistant's answer as media_library keeps an item, or None for what a screen cannot use."""
    if not isinstance(raw, dict):
        return None
    uri, kind = raw.get('uri'), raw.get('media_type')
    title = media_library.short(raw.get('name'), media_library.TITLE_LIMIT)
    if not isinstance(uri, str) or not uri or not isinstance(kind, str) or not title:
        return None
    image = raw.get('image')
    # A tap on what plays plays it and a hold opens it (media_library.h, tap_of). An artist only opens: "play" is no one
    # thing for it, and its albums are what a finger is after.
    return {'title': title, 'id': uri, 'type': kind, 'play': kind != 'artist', 'expand': kind in ('artist', 'album', 'playlist'),
            'thumb': image if isinstance(image, str) and image else None,
            'icon': media_library.icon_of({'media_class': kind}), 'class': kind, 'holds': ''}


KIND = re.compile(r'[^:/]+://([a-z]+)/')   # library://album/140, spotify--FCkrWnnS://track/63T7


def tidy(folder):
    """An opened artist or album of Music Assistant's media tree, as its own lists name things. The tree calls an album or
    a song "The Rolling Stones - Sticky Fingers", which leaves room for the artist alone under every cover: an artist
    that is the folder's own name, or that stands before every item, goes. Its type there is "music", which Music
    Assistant's play action does not take; the address says what it is."""
    fronts = {item['title'].partition(' - ')[0] for item in folder['items']}
    front = f"{fronts.pop() if len(fronts) == 1 and len(folder['items']) > 1 else folder['title']} - "
    items = []
    for item in folder['items']:
        found, title = KIND.match(item['id']), item['title']
        if title.startswith(front) and title[len(front):].strip():
            title = title[len(front):].strip()
        items.append({**item, 'title': title, **({'type': found[1]} if found and found[1] in LISTS else {})})
    return {**folder, 'items': items}


async def favorites(call, entry):
    """What has a heart in Music Assistant, kind by kind and each by name, at most PAGE of a kind: whole every time, for it is
    short. A tap plays an artist here, as radio; in the list of artists it opens the albums."""
    found = []
    for kind in FAVORITES:
        answer = await call(PLATFORM, 'get_library', {'config_entry_id': entry, 'media_type': kind, 'order_by': 'sort_name',
                                                      'favorite': True, 'limit': PAGE, 'offset': 0})
        raw = answer.get('items') if isinstance(answer, dict) else None
        if not isinstance(raw, list):
            raise ValueError('no list')
        found += [item and {**item, 'play': True} for item in map(item_of, raw)]
    return found


def found_item(raw, kind, say):
    """One item a search found: as in a list, with what it is and whose under its name. A tap plays an artist too, as in the
    favorites, and a hold opens it."""
    item = item_of({**raw, 'media_type': kind}) if isinstance(raw, dict) else None
    if not item:
        return None
    artists = raw.get('artists') if isinstance(raw.get('artists'), list) else []
    names = [one['name'] for one in artists if isinstance(one, dict) and isinstance(one.get('name'), str) and one['name']]
    word = say(f'addon.screen.media.{kind}') if kind != 'radio' else say('addon.music.radio')
    return {**item, 'play': True, 'under': media_library.short(' · '.join([word, *([', '.join(names)] if names else [])]), media_library.TITLE_LIMIT)}


async def search(call, entry, query, say):
    """What Music Assistant finds for the words, whole every time as the favorites are: a search of few things, and the same
    words asked again come from its own memory. One that stands in the library and in a service too is there once."""
    answer = await call(PLATFORM, 'search', {'config_entry_id': entry, 'name': query, 'media_type': [kind for kind, _, _ in FOUND],
                                             'limit': max(most for _, _, most in FOUND)})
    if not isinstance(answer, dict):
        raise ValueError('no answer')
    found = []
    for kind, key, most in FOUND:
        raw = answer.get(key)
        items = [item for item in (found_item(one, kind, say) for one in (raw if isinstance(raw, list) else [])) if item]
        found += list({item['id']: item for item in items}.values())[:most]
    return found


async def read(call, entry, kind, order, offset, query='', say=str):
    """(items, more) from `offset` on: at most PAGE items, and whether Music Assistant has others after them."""
    if kind == SEARCH:
        return (await search(call, entry, query, say))[offset:], False
    if kind == FAVORITE:
        return (await favorites(call, entry))[offset:], False
    answer = await call(PLATFORM, 'get_library', {'config_entry_id': entry, 'media_type': kind, 'order_by': order,
                                                  'limit': PAGE, 'offset': offset})
    raw = answer.get('items') if isinstance(answer, dict) else None
    if not isinstance(raw, list):
        raise ValueError('no list')
    # `more` counts what came, not what a screen can use: an item left out is no end of the list.
    return [item_of(one) for one in raw], len(raw) >= PAGE


def message(entity, kind, order, offset, items, more, shelf, attrs=None, started=None, failed=False, opening=None):
    """One answer (`op: music`): the list and where it starts (`o`), its items, and where the next question starts (`n`),
    0 at the end; with the first one the setup (`u`). Items this app could not read count in `n`, so no question ever comes back to them."""
    usable = [(at, item) for at, item in enumerate(items) if item]
    rows = media_library.entries({'items': [item for _, item in usable]}, shelf, entity, attrs, started)
    # A second line under the name, where an item has one: a fifth part only for a screen that searched.
    rows = [row + [item['under']] if item.get('under') else row for row, (_, item) in zip(rows, usable)]
    first = media_library.pages(rows)[0]
    cut = len(first) < len(rows)
    then = offset + (usable[len(first)][0] if cut else len(items))
    return {'v': 1, 'op': 'music', 'e': entity, 'l': kind, 's': order, 'o': offset, 'n': then if cut or more else 0,
            'k': first, **({'x': 1} if failed else {}), **({'u': opening} if opening else {})}
