"""The music screen's lists: a Music Assistant library by kind, the most recently played first, page by page.

The library of a player's card (media_library.py) shows what Home Assistant's media browser answers: every media source of
the house at its top, a folder by its sort name, and 48 items of it. A house with more playlists than that never sees the
rest. The music screen asks Music Assistant's own action instead (`music_assistant.get_library`), which sorts and pages.

The rest is the library's: a screen gets a short number per item and never an address (media_library.Shelf), its covers
come by that number (picture_sources, `library:`), and a tap plays it by that number (answer_play).
"""
import media_library

PLATFORM = 'music_assistant'
# The lists a screen may ask for, as Music Assistant names their kind.
LISTS = ('playlist', 'artist', 'album', 'track', 'radio', 'podcast', 'audiobook')
ORDERS = ('last_played_desc', 'sort_name', 'timestamp_added_desc', 'play_count_desc')
PAGE = 40            # items asked of Music Assistant at a time; a message holds as many of them as fit
MAX_OFFSET = 5000    # further than any finger scrolls


def wanted(request):
    """(list, order, offset) of a screen's question, or None for one this app does not answer."""
    kind, order = request.get('list'), request.get('order') or ORDERS[0]
    try:
        offset = int(request.get('offset') or 0)
    except (TypeError, ValueError):
        return None
    if kind not in LISTS or order not in ORDERS or not 0 <= offset <= MAX_OFFSET:
        return None
    return kind, order, offset


def item_of(raw):
    """One item of Music Assistant's answer as media_library keeps an item, or None for what a screen cannot use."""
    if not isinstance(raw, dict):
        return None
    uri, kind = raw.get('uri'), raw.get('media_type')
    title = media_library.short(raw.get('name'), media_library.TITLE_LIMIT)
    if not isinstance(uri, str) or not uri or not isinstance(kind, str) or not title:
        return None
    image = raw.get('image')
    return {'title': title, 'id': uri, 'type': kind, 'play': True, 'expand': kind in ('artist', 'album', 'playlist'),
            'thumb': image if isinstance(image, str) and image else None,
            'icon': media_library.icon_of({'media_class': kind}), 'class': kind, 'holds': ''}


async def read(call, entry, kind, order, offset):
    """(items, more) from `offset` on: at most PAGE items, and whether Music Assistant has others after them."""
    answer = await call(PLATFORM, 'get_library', {'config_entry_id': entry, 'media_type': kind, 'order_by': order,
                                                  'limit': PAGE, 'offset': offset})
    raw = answer.get('items') if isinstance(answer, dict) else None
    if not isinstance(raw, list):
        raise ValueError('no list')
    # `more` counts what came, not what a screen can use: an item left out is no end of the list.
    return [item_of(one) for one in raw], len(raw) >= PAGE


def message(entity, kind, order, offset, items, more, shelf, attrs=None, started=None, failed=False):
    """One answer (`op: music`): the list and where it starts (`o`), its items, and where the next question starts (`n`),
    0 at the end. Items this app could not read count in `n`, so no question ever comes back to them."""
    usable = [(at, item) for at, item in enumerate(items) if item]
    rows = media_library.entries({'items': [item for _, item in usable]}, shelf, entity, attrs, started)
    first = media_library.pages(rows)[0]
    cut = len(first) < len(rows)
    then = offset + (usable[len(first)][0] if cut else len(items))
    return {'v': 1, 'op': 'music', 'e': entity, 'l': kind, 's': order, 'o': offset, 'n': then if cut or more else 0,
            'k': first, **({'x': 1} if failed else {})}
