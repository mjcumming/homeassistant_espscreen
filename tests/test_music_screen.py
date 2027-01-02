"""The music screen's lists (screen_manager/app/music_screen.py): all of a long list, in its order, in messages a screen
can take, and only for a Music Assistant player of its own layout."""
import asyncio
import json
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'screen_manager' / 'app'))
sys.path.insert(0, str(ROOT / 'tests'))
import media_library  # noqa: E402
import music_screen  # noqa: E402
import test_media_library as library  # noqa: E402

PLAYER, ENTRY = library.PLAYER, 'entry1'


def playlists(count):
    """As Music Assistant answers them: Yacht Rock first, for it was played last, and far past 48 in the alphabet."""
    names = ['Yacht Rock Essentials'] + [f'Playlist {n} with a name that goes on for longer than a cover is wide' for n in range(1, count)]
    return [{'media_type': 'playlist', 'uri': f'library://playlist/{n}', 'name': name, 'version': '', 'favorite': False,
             'image': f'https://i.scdn.co/image/{n:040d}'} for n, name in enumerate(names)]


class MusicAssistant:
    def __init__(self, items):
        self.items, self.asked = items, []

    async def __call__(self, domain, service, data):
        self.asked.append((domain, service, dict(data)))
        return {'items': self.items[data['offset']:data['offset'] + data['limit']], 'limit': data['limit'], 'offset': data['offset']}


class TheLists(unittest.IsolatedAsyncioTestCase):
    async def walk(self, items):
        """Every answer a screen gets that keeps asking where the last one said, until there is no more."""
        ma, shelf, offset, answers = MusicAssistant(items), media_library.Shelf(), 0, []
        while True:
            read, more = await music_screen.read(ma, ENTRY, 'playlist', 'last_played_desc', offset)
            answers.append(music_screen.message(PLAYER, 'playlist', 'last_played_desc', offset, read, more, shelf))
            offset = answers[-1]['n']
            if not offset:
                return answers, shelf, ma
            self.assertLess(len(answers), 50, 'the screen keeps asking')

    async def test_a_long_list_comes_whole_and_in_its_order(self):
        for count in (1, 39, 40, 41, 80, 130):
            with self.subTest(count=count):
                answers, shelf, ma = await self.walk(playlists(count))
                uris = [shelf.get(PLAYER, row[0])['id'] for answer in answers for row in answer['k']]
                self.assertEqual(uris, [f'library://playlist/{n}' for n in range(count)])
                self.assertEqual(answers[0]['k'][0][1], 'Yacht Rock Essentials')
                self.assertEqual({a[2]['order_by'] for a in ma.asked}, {'last_played_desc'})

    async def test_every_answer_fits_a_message(self):
        answers, _, _ = await self.walk(playlists(130))
        for answer in answers:
            self.assertLess(len(json.dumps(answer, ensure_ascii=False, separators=(',', ':')).encode()), 3500)

    async def test_an_item_a_screen_cannot_use_neither_ends_nor_repeats_the_list(self):
        items = playlists(90)
        for n in (0, 12, 39, 40, 89):
            items[n] = {**items[n], 'name': ''}
        answers, shelf, _ = await self.walk(items)
        uris = [shelf.get(PLAYER, row[0])['id'] for answer in answers for row in answer['k']]
        self.assertEqual(uris, [f'library://playlist/{n}' for n in range(90) if n not in (0, 12, 39, 40, 89)])

    async def test_an_empty_list_and_an_answer_that_is_none(self):
        answers, _, _ = await self.walk([])
        self.assertEqual((answers[0]['k'], answers[0]['n']), ([], 0))
        async def nothing(*_):
            return None
        with self.assertRaises(ValueError):
            await music_screen.read(nothing, ENTRY, 'playlist', 'last_played_desc', 0)

    def test_only_questions_this_app_knows(self):
        self.assertEqual(music_screen.wanted({'list': 'playlist'}), ('playlist', 'last_played_desc', 0))
        self.assertEqual(music_screen.wanted({'list': 'album', 'order': 'sort_name', 'offset': '40'}), ('album', 'sort_name', 40))
        for bad in ({'list': 'frigate'}, {'list': 'playlist', 'order': 'drop'}, {'list': 'playlist', 'offset': '-1'},
                    {'list': 'playlist', 'offset': 'x'}, {'list': 'playlist', 'offset': '999999'}):
            self.assertIsNone(music_screen.wanted(bad), bad)

    def test_what_a_layout_may_say(self):
        good = {'rooms': [{'entity': PLAYER, 'name': 'All', 'everywhere': True}], 'lists': ['album', 'playlist'], 'script': 'script.a'}
        self.assertEqual(music_screen.validate(good), good)
        self.assertEqual(music_screen.validate({}), {})
        for bad in (None, [], {'x': 1}, {'rooms': [{'entity': 'light.a'}]}, {'rooms': [{}]}, {'rooms': [{'entity': PLAYER, 'everywhere': 'yes'}]},
                    {'rooms': [{'entity': PLAYER}] * 9}, {'lists': []}, {'lists': ['album', 'album']}, {'lists': ['frigate']},
                    {'script': 'shell_command.rm'}, {'script': 'script.a b'}):
            with self.assertRaises(ValueError, msg=str(bad)):
                music_screen.validate(bad)

    def test_a_button_may_open_it_wherever_a_press_is_read(self):
        import re
        import button
        known = re.search(r'BUTTON_LOCALS[^=]*= \[(.*?)\]', (ROOT / 'web/src/model/page-validation.ts').read_text())[1]
        self.assertEqual(tuple(re.findall(r"'(\w+)'", known)), button.LOCALS)
        firmware = (ROOT / 'components/smart_display/button_press.h').read_text()
        for word in button.LOCALS:
            self.assertIn(f'word == "{word}"', firmware)

    def test_favorites_are_the_hearts_without_the_songs(self):
        hearts = {'playlist': [('playlist', 'Yacht Rock')], 'artist': [('artist', 'Eagles')], 'album': [], 'radio': [('radio', 'KBIA')]}
        asked = []

        async def ma(domain, service, data):
            asked.append(data)
            return {'items': [{'media_type': kind, 'uri': f'library://{kind}/1', 'name': name} for kind, name in hearts[data['media_type']]]}
        items, more = asyncio.run(music_screen.read(ma, ENTRY, 'favorite', 'last_played_desc', 0))
        self.assertEqual(([item['title'] for item in items], more), (['Yacht Rock', 'Eagles', 'KBIA'], False))
        self.assertTrue(all(item['play'] for item in items) and all(data['favorite'] for data in asked))
        self.assertNotIn('track', [data['media_type'] for data in asked])
        # The rest of a list that took more than one message.
        self.assertEqual([item['title'] for item in asyncio.run(music_screen.read(ma, ENTRY, 'favorite', 'last_played_desc', 2))[0]], ['KBIA'])

    def test_a_favorite_artist_plays_as_radio(self):
        calls = []

        class HA:
            states = {PLAYER: {'state': 'playing'}}

            async def call_service(self, *call):
                calls.append(call)
        item = {'id': 'library://artist/1', 'type': 'artist', 'title': 'Eagles'}
        self.assertTrue(asyncio.run(music_screen.play(HA(), {'entity': PLAYER}, [], item, None)))
        self.assertEqual([(call[:2], call[2]['radio_mode']) for call in calls], [(('music_assistant', 'play_media'), True)])

    def test_only_a_p4_has_it(self):
        # An S3 is too slow to move the wall: it keeps the player's library, in the firmware and in the editor.
        shapes = json.loads((ROOT / 'screen_manager/app/boards.json').read_text()).values()
        self.assertEqual({shape['board'] for shape in shapes if shape['music_screen']},
                         {shape['board'] for shape in shapes if shape['chip'] == 'ESP32-P4'})
        firmware = (ROOT / 'components/smart_display/music_screen.cpp').read_text()
        self.assertIn('(defined(PICTURE_ENGINE_P4) || defined(USE_HOST))', firmware)

    def test_the_firmware_holds(self):
        import subprocess
        with tempfile.TemporaryDirectory() as tmp:
            built = Path(tmp) / 'test'
            subprocess.run(['g++', '-std=c++20', '-Wall', '-Wextra', '-o', built, ROOT / 'tests/test_music_screen.cpp'], check=True)
            subprocess.run([built], check=True, stdout=subprocess.DEVNULL)

    def test_an_opened_folder_drops_the_artist_it_is_about(self):
        def titles(folder, *names, uri='spotify--FCkrWnnS://track/63T7DJ1'):
            made = music_screen.tidy({'title': folder, 'items': [{'title': name, 'id': uri, 'type': 'music'} for name in names]})
            return [item['title'] for item in made['items']], {item['type'] for item in made['items']}
        self.assertEqual(titles('Aftermath', 'The Rolling Stones - Paint It, Black', 'The Rolling Stones - Think'), (['Paint It, Black', 'Think'], {'track'}))
        self.assertEqual(titles('Hits', 'Queen - One', 'Abba - Two')[0], ['Queen - One', 'Abba - Two'])
        self.assertEqual(titles('U2', 'U2 - War', uri='library://album/7'), (['War'], {'album'}))
        self.assertEqual(titles('Live', 'Queen - One')[0], ['Queen - One'])
        self.assertEqual(titles('', 'A', 'A', uri='frigate:clip')[1], {'music'})
        self.assertEqual(titles('X', 'Same', 'Same')[0], ['Same', 'Same'])

    def test_what_an_item_can_do(self):
        of = lambda kind: music_screen.item_of({'media_type': kind, 'uri': f'library://{kind}/1', 'name': 'One', 'image': None})
        self.assertTrue(of('playlist')['play'] and of('playlist')['expand'])
        self.assertEqual((of('artist')['play'], of('artist')['expand']), (False, True))
        self.assertFalse(of('radio')['expand'])
        self.assertIsNone(of('playlist')['thumb'])
        self.assertIsNone(music_screen.item_of({'media_type': 'playlist', 'name': 'No address'}))


class TheApp(unittest.IsolatedAsyncioTestCase):
    def setUp(self):
        library.lan_address.base_url.__defaults__[0].clear()

    def manager(self, tmp, platform='music_assistant'):
        ha = library.TheApp().ha()
        ha.registry.append({'entity_id': PLAYER, 'platform': platform, 'config_entry_id': ENTRY})
        ha.platform_of = lambda entity: platform if entity == PLAYER else None
        ma = MusicAssistant(playlists(130))
        async def answer(domain, service, data):
            return await ma(domain, service, data)
        ha.call_answer = answer
        m = library.Manager(library.with_screen_grid(ha), Path(tmp) / 'screens.json')
        self.seed(m)
        return m, ha, ma

    def seed(self, m, music=None):
        inbox, tiles = 'text.d1_tiles', [{'entity': PLAYER, 'name': 'Main Floor'}]
        record = library.seed_layout(m, inbox, library.validate_layout({'title': 'Music', 'tiles': tiles}))
        if music is not None:
            m.store.save(inbox, {**record['layout'], 'music': music}, record['revision'])

    async def ask(self, m, ha, **more):
        ha.log.clear()
        await m.answer_browse({'inbox': 'text.d1_tiles', 'entity': PLAYER, 'list': 'playlist', 'offset': '0', **more})
        return [e[2] for e in ha.log if e[0] == 'send']

    async def test_a_screen_asks_and_gets_the_list_of_its_own_player(self):
        with tempfile.TemporaryDirectory() as tmp:
            m, ha, ma = self.manager(tmp)
            (message,) = await self.ask(m, ha)
            self.assertEqual((message['op'], message['l'], message['k'][0][1]), ('music', 'playlist', 'Yacht Rock Essentials'))
            self.assertEqual(ma.asked[0][2]['config_entry_id'], ENTRY)
            (second,) = await self.ask(m, ha, offset=str(message['n']))
            self.assertEqual(second['o'], message['n'])
            self.assertEqual(await self.ask(m, ha, entity='media_player.not_on_this_screen'), [])
            # Its numbers are the library's: a tap plays the playlist behind it.
            ha.states[PLAYER]['attributes']['supported_features'] = library.PLAYING
            await m.answer_play({'inbox': 'text.d1_tiles', 'entity': PLAYER, 'item': str(message['k'][0][0])})
            played = [e[2] for e in ha.log if e[0] == 'call' and e[1] == 'play_media']
            self.assertEqual([p['media_content_id'] for p in played], ['library://playlist/0'])

    async def test_opening_brings_the_lists_the_rooms_and_the_words(self):
        with tempfile.TemporaryDirectory() as tmp:
            m, ha, ma = self.manager(tmp)
            (message,) = await self.ask(m, ha, list='open')
            self.assertEqual((message['l'], message['o'], message['e']), ('playlist', 0, PLAYER))
            self.assertEqual(message['u']['r'], [[PLAYER, 'Main Floor']])
            self.assertEqual([s[:2] for s in message['u']['s']], [['playlist', 'Playlists'], ['artist', 'Artists'], ['album', 'Albums'], ['radio', 'Radio']])
            self.assertEqual(message['u']['w'], ['Starting', 'Did not start', 'Nothing playing'])
            self.assertEqual(message['u']['f'], ['Search', 'Artist, song, album or playlist', 'Nothing found'])
            self.assertLess(len(json.dumps(message, ensure_ascii=False, separators=(',', ':')).encode()), 4000)
            # What the screen's page says about its music counts.
            ha.states['media_player.patio'] = {'state': 'idle', 'attributes': {'friendly_name': 'Patio'}}
            ha.platform_of = lambda entity: 'music_assistant'
            self.seed(m, music={'lists': ['radio'], 'script': 'script.play_it', 'rooms': [
                {'entity': 'media_player.patio'}, {'entity': PLAYER, 'name': 'Everywhere', 'everywhere': True}]})
            (message,) = await self.ask(m, ha, list='open')
            self.assertEqual((message['l'], message['u']['r']), ('radio', [['media_player.patio', 'Patio'], [PLAYER, 'Everywhere']]))

    async def test_an_opened_artist_names_its_albums_and_they_play(self):
        # As Home Assistant answers for a Music Assistant artist (2026-12).
        album = lambda n, name: {'title': f'The Rolling Stones - {name}', 'media_class': 'album', 'media_content_type': 'music', 'can_play': True,
                                 'media_content_id': f'library://album/{n}', 'can_expand': True, 'thumbnail': f'https://i.scdn.co/image/{n}'}
        with tempfile.TemporaryDirectory() as tmp:
            m, ha, ma = self.manager(tmp)
            ma.items = [{'media_type': 'artist', 'uri': 'library://artist/41', 'name': 'The Rolling Stones', 'image': None}]
            (message,) = await self.ask(m, ha, list='artist')
            async def browse(domain, service, data):
                self.assertEqual((service, data['media_content_id']), ('browse_media', 'library://artist/41'))
                return {PLAYER: {'title': 'The Rolling Stones', 'children': [album(140, 'Sticky Fingers'), album(1, 'The Rolling Stones'), {**album(2, ''), 'title': 'Live'}]}}
            ha.call_answer = browse
            ha.log.clear()
            await m.answer_browse({'inbox': 'text.d1_tiles', 'entity': PLAYER, 'folder': str(message['k'][0][0]), 'page': '0'})
            (opened,) = [e[2] for e in ha.log if e[0] == 'send']
            self.assertEqual([row[1] for row in opened['k']], ['Sticky Fingers', 'The Rolling Stones', 'Live'])
            calls, said = await self.play(m, ha, opened['k'][0][0])
            self.assertEqual(calls[0][1]['media_content_type'], 'album')
            self.assertEqual(said[0]['ok'], 1)

    async def play(self, m, ha, token, room='0'):
        ha.log.clear()
        await m.answer_play({'inbox': 'text.d1_tiles', 'entity': PLAYER, 'item': str(token), 'source': '', 'room': room})
        await asyncio.gather(*m.music_plays.values(), return_exceptions=True)
        return [e[1:] for e in ha.log if e[0] == 'call'], [e[2] for e in ha.log if e[0] == 'send' and 'w' in e[2]]

    async def test_a_tap_plays_in_the_room_and_says_what_came_of_it(self):
        with tempfile.TemporaryDirectory() as tmp:
            m, ha, ma = self.manager(tmp)
            (message,) = await self.ask(m, ha, list='open')
            token = message['k'][0][0]
            calls, said = await self.play(m, ha, token)
            self.assertEqual(calls, [('play_media', {'entity_id': PLAYER, 'media_content_type': 'playlist', 'media_content_id': 'library://playlist/0'})])
            self.assertEqual([(s['w'], s['ok']) for s in said], [(token, 1)])
            # A room this screen has not, an item it was never given: nothing plays.
            for bad in ((token, '1'), (token, 'x'), (9999, '0')):
                self.assertEqual(await self.play(m, ha, *bad), ([], []), bad)

    async def test_a_screen_with_a_script_leaves_the_rules_to_it(self):
        with tempfile.TemporaryDirectory() as tmp:
            m, ha, ma = self.manager(tmp)
            self.seed(m, music={'script': 'script.play_it', 'rooms': [
                {'entity': PLAYER}, {'entity': PLAYER, 'name': 'Everywhere', 'everywhere': True}]})
            (message,) = await self.ask(m, ha, list='open')
            asked = []
            async def request(kind, wait=15, **data):
                asked.append((kind, wait, data))
                ha.states[PLAYER] = {**ha.states[PLAYER], 'state': 'playing'}
            ha.request = request
            calls, said = await self.play(m, ha, message['k'][1][0], room='1')
            self.assertEqual((calls, said[0]['ok']), ([], 1))
            (kind, wait, data), = asked
            self.assertEqual((data['domain'], data['service'], data['service_data']['everywhere'], data['service_data']['uri']),
                             ('script', 'play_it', True, 'library://playlist/1'))
            self.assertGreater(wait, 30)
            # The script ran out of time: the screen hears it.
            async def slow(kind, wait=15, **data):
                raise TimeoutError
            ha.request = slow
            with self.assertLogs('screen_manager', 'INFO'):
                _, said = await self.play(m, ha, message['k'][1][0])
            self.assertEqual(said[0]['ok'], 0)

    async def test_a_search_brings_each_kind_with_what_it_is(self):
        def one(kind, n, name, *artists):
            return {'media_type': kind, 'uri': f'spotify--x://{kind}/{n}', 'name': name, 'image': f'https://i.scdn.co/{kind}{n}',
                    'artists': [{'media_type': 'artist', 'name': artist} for artist in artists]}
        with tempfile.TemporaryDirectory() as tmp:
            m, ha, ma = self.manager(tmp)
            asked, answer = [], {
                'artists': [one('artist', n, f'Artist {n}') for n in range(5)],
                'tracks': [one('track', 1, 'Take It Easy', 'Eagles'), one('track', 1, 'Take It Easy', 'Eagles'), one('track', 2, 'Under', 'Queen', 'Bowie'), {'name': 'no address'}, None],
                'albums': [one('album', 1, 'Aja', 'Steely Dan')], 'playlists': None, 'radio': [one('radio', 1, 'Eagles Radio')]}
            async def found(domain, service, data):
                asked.append((domain, service, data))
                return answer
            ha.call_answer = found
            (message,) = await self.ask(m, ha, list='search', query='  take it easy ')
            self.assertEqual((asked[0][:2], asked[0][2]['name'], asked[0][2]['config_entry_id']), (('music_assistant', 'search'), 'take it easy', ENTRY))
            self.assertEqual([(row[1], row[4]) for row in message['k']], [
                ('Artist 0', 'Artist'), ('Artist 1', 'Artist'), ('Artist 2', 'Artist'), ('Take It Easy', 'Song · Eagles'),
                ('Under', 'Song · Queen, Bowie'), ('Aja', 'Album · Steely Dan'), ('Eagles Radio', 'Radio')])
            self.assertEqual((message['l'], message['n']), ('search', 0))
            self.assertTrue(all(row[2] & media_library.CAN_PLAY for row in message['k']))
            # A song goes on with music like it.
            calls, said = await self.play(m, ha, message['k'][3][0])
            self.assertEqual((calls[0][1]['media_id'], calls[0][1]['media_type'], calls[0][1]['radio_mode']), ('spotify--x://track/1', 'track', True))
            # Nothing found is an answer; no words is no question.
            answer = {}
            (message,) = await self.ask(m, ha, list='search', query='zzz')
            self.assertEqual((message['k'], message.get('x')), ([], None))
            self.assertEqual(await self.ask(m, ha, list='search', query='   '), [])

    async def test_a_long_answer_to_a_search_comes_in_parts(self):
        names = {'artists': 'artist', 'tracks': 'track', 'albums': 'album', 'playlists': 'playlist', 'radio': 'radio'}
        async def found(domain, service, data):
            return {key: [{'uri': f'spotify--x://{kind}/{n}', 'name': f'{kind} {n} ' + 'é' * 40, 'artists': [{'name': 'ü' * 40}]} for n in range(6)] for key, kind in names.items()}
        shelf, offset, rows = media_library.Shelf(), 0, []
        while True:
            items, more = await music_screen.read(found, ENTRY, 'search', 'last_played_desc', offset, query='x')
            message = music_screen.message(PLAYER, 'search', 'last_played_desc', offset, items, more, shelf)
            self.assertLess(len(json.dumps(message, ensure_ascii=False, separators=(',', ':')).encode()), 3500)
            rows += message['k']
            offset = message['n']
            if not offset:
                break
        self.assertEqual(len({row[0] for row in rows}), 27)
        self.assertEqual(len(rows), 27)

    async def test_the_next_tap_counts_instead_of_the_one_before(self):
        with tempfile.TemporaryDirectory() as tmp:
            m, ha, ma = self.manager(tmp)
            (message,) = await self.ask(m, ha, list='open')
            first, second = message['k'][0][0], message['k'][1][0]
            waiting = asyncio.Event()
            async def call(domain, service, data):
                if data['media_content_id'] == 'library://playlist/0':
                    await waiting.wait()
                ha.states[PLAYER] = {**ha.states[PLAYER], 'state': 'playing'}
            ha.call_service = call
            ha.log.clear()
            for token in (first, second):
                await m.answer_play({'inbox': 'text.d1_tiles', 'entity': PLAYER, 'item': str(token), 'room': '0'})
                await asyncio.sleep(0.01)
            await asyncio.gather(*m.music_plays.values())
            self.assertEqual([e[2]['w'] for e in ha.log if e[0] == 'send' and 'w' in e[2]], [second])

    async def test_a_player_of_another_integration_says_so_instead_of_nothing(self):
        with tempfile.TemporaryDirectory() as tmp:
            m, ha, ma = self.manager(tmp, platform='spotify')
            with self.assertLogs('screen_manager', 'INFO'):
                (message,) = await self.ask(m, ha)
            self.assertEqual((message.get('x'), message['k'], message['n'], ma.asked), (1, [], 0, []))


if __name__ == '__main__':
    unittest.main()
