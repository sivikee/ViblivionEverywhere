# Tests ViblivionEverywhere: Install from GOG against a stand-in innoextract that lays files out as GOG's Oblivion
# installer does (Data/ at the root, __support/1 and 2, tmp/, commonappdata/); the update and Install to Switch against
# stand-in viblivion releases served from file:// addresses; the window drawn with the original launcher's art from a
# stand-in OblivionLauncher.exe (and the dialog before the game is installed); and tools/package.py's archives.
#
#   python3 -I tests/launcher_test.py [-v]      LAUNCHER=path/to/ViblivionEverywhere (default build/)
#
# With GOG_TEST_REAL_INNOEXTRACT=1 it also checks that the innoextract on PATH is 1.8 or newer.
import http.client, io, json, os, pathlib, platform, re, shutil, socket, struct, subprocess, sys, tarfile, tempfile, time
import unittest, zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
WINDOWS = sys.platform == 'win32'
EXE = 'ViblivionEverywhere.exe' if WINDOWS else 'ViblivionEverywhere'
GAME_BINARY = 'Oblivion64.exe' if WINDOWS else 'Oblivion64'
# The stand-in innoextract is a Python script with a #! line: not something Windows runs (and Windows installs from GOG
# with GOG's own installer).
POSIX_ONLY = unittest.skipIf(WINDOWS, 'innoextract stand-in and GOG install through innoextract: Linux and macOS')
LAUNCHER = os.path.abspath(os.environ.get('LAUNCHER') or os.path.join(ROOT, 'build', EXE))
NAME = 'setup_the_elder_scrolls_iv_oblivion_goty_deluxe_1.2.0416_gog_v4_(95015)'
REQUIRED = ('Oblivion.esm', 'Oblivion - Meshes.bsa', 'Oblivion - Textures - Compressed.bsa', 'Oblivion - Sounds.bsa',
            'Oblivion - Voices1.bsa', 'Oblivion - Misc.bsa', 'DLCShiveringIsles.esp', 'Knights.esp')
GAME = ['Data/' + f for f in REQUIRED] + ['Oblivion.exe', 'Oblivion_default.ini', 'Data/Music/Explore/a.mp3']
SUPPORT = ['__support/1/Oblivion.ini', '__support/2/Plugins.txt']
OTHER = ['__redist/DirectX/x.cab', 'app/goggame-1458058109.ico', 'commonappdata/GOG.com/uninstall.dll', 'tmp/a.dll']
# Stands in for innoextract: --version, --list (with sizes), --test, and extraction into --output-dir (-I filters).
FAKE = r'''#!PYTHON
import os, sys, time
a = sys.argv[1:]
files = FILES
if '--version' in a:
    print('innoextract 1.9 + fake'); sys.exit(0)
if os.environ.get('FAKE_FAIL'):
    print('Not a supported Inno Setup installer!'); sys.exit(1)
include = [a[i + 1] for i, x in enumerate(a) if x == '-I']
for f in files:
    if include and not any(f.lower().startswith(i.lower()) for i in include):
        continue
    print(' - "%s" [en-US] (1 KiB)' % f if '--list' in a else ' - "%s"' % f, flush=True)
    if '--output-dir' in a:
        p = os.path.join(a[a.index('--output-dir') + 1], f)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, 'w') as out:
            out.write('new ' + f)
print('Done.')
'''


def write(path, data, mode='w'):
    os.makedirs(os.path.dirname(path) or '.', exist_ok=True)
    with open(path, mode) as f:
        f.write(data)


def read(path, mode='r'):
    with open(path, mode) as f:
        return f.read()


class Base(unittest.TestCase):
    def setUp(self):
        self.assertTrue(os.access(LAUNCHER, os.X_OK), f'build ViblivionEverywhere first ({LAUNCHER})')
        self.tmp = tempfile.mkdtemp(prefix='launcher-test-')
        self.dl = os.path.join(self.tmp, 'dl')
        self.exe = os.path.join(self.dl, NAME + '.exe')
        for p, data in ((self.exe, 'MZ'), (self.bin(1), 'part'), (self.bin(2), 'part')):
            write(p, data)
        bindir = os.path.join(self.tmp, 'bin')
        write(os.path.join(bindir, 'innoextract'),
              FAKE.replace('PYTHON', sys.executable).replace('FILES', repr(GAME + SUPPORT + OTHER)))
        os.chmod(os.path.join(bindir, 'innoextract'), 0o755)
        home = os.path.join(self.tmp, 'home')   # no older build's folder, no TES4_USER_DIR
        self.env = dict(os.environ, PATH=bindir + os.pathsep + os.environ.get('PATH', ''), HOME=home,
                        XDG_DATA_HOME=home)
        self.env.pop('TES4_USER_DIR', None)
        self.dest = os.path.join(self.tmp, 'Oblivion')

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def bin(self, n):
        return os.path.join(self.dl, f'{NAME}-{n}.bin')

    def run_launcher(self, *args, env=None):
        return subprocess.run([LAUNCHER, *args], capture_output=True, text=True, env=env or self.env, timeout=120)

    def install(self, *extra, env=None):
        return self.run_launcher('--install', self.exe, '--dest', self.dest, *extra, env=env)


class Parts(Base):
    def test_finds_the_parts(self):
        r = self.run_launcher('--parts', self.exe)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn('2 data parts found beside it', r.stdout)

    def test_a_bin_leads_to_its_exe(self):
        self.assertEqual(self.run_launcher('--parts', self.bin(2)).returncode, 0)

    def test_no_parts(self):
        os.remove(self.bin(1))
        os.remove(self.bin(2))
        r = self.run_launcher('--parts', self.exe)
        self.assertEqual(r.returncode, 1)
        self.assertRegex(r.stderr, r'No .*-1\.bin beside')

    def test_gap(self):
        os.remove(self.bin(1))
        self.assertRegex(self.run_launcher('--parts', self.exe).stderr, r'Missing .*\(95015\)-1\.bin')

    def test_empty_part(self):
        write(self.bin(2), '')
        self.assertIn('is empty', self.run_launcher('--parts', self.exe).stderr)

    def test_not_an_exe(self):
        other = os.path.join(self.dl, 'readme.txt')
        write(other, 'x')
        self.assertIn('not an installer', self.run_launcher('--parts', other).stderr)

    @POSIX_ONLY
    @unittest.skipIf(any(os.access(os.path.join(d, 'innoextract'), os.X_OK)
                         for d in ('/opt/homebrew/bin', '/usr/local/bin')), 'a real innoextract is installed')
    def test_no_innoextract(self):
        empty = os.path.join(self.tmp, 'empty')   # the launcher needs nothing else from PATH
        os.makedirs(empty)
        r = self.install(env=dict(self.env, PATH=empty))
        self.assertEqual(r.returncode, 1)
        self.assertIn('innoextract was not found', r.stderr)


@POSIX_ONLY
class Install(Base):
    def test_installs_the_game(self):
        r = self.install()
        self.assertEqual(r.returncode, 0, r.stderr)
        for f in GAME:
            self.assertTrue(os.path.isfile(os.path.join(self.dest, f)), f)
        for f in ('__support', '__redist', 'app', 'commonappdata', 'tmp'):
            self.assertFalse(os.path.exists(os.path.join(self.dest, f)), f)
        self.assertEqual([f for f in os.listdir(self.dest) if f.startswith('.viblivion-gog-')], [])
        # GOG's __support files go where the port reads them for a game folder.
        self.assertTrue(os.path.isfile(os.path.join(self.dest, 'My Games', 'Oblivion', 'Oblivion.ini')))
        self.assertTrue(os.path.isfile(os.path.join(self.dest, 'Local', 'Oblivion', 'Plugins.txt')))

    def test_keeps_existing_files_unless_forced(self):
        mine = os.path.join(self.dest, 'data', 'Oblivion.esm')   # another case on a case-sensitive file system
        write(mine, 'mine')
        plugins = os.path.join(self.dest, 'Local', 'Oblivion', 'Plugins.txt')
        write(plugins, 'my mods')
        r = self.install()
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(read(mine), 'mine')
        self.assertNotIn('Data', os.listdir(self.dest))   # merged into data, not beside it
        self.assertIn('kept 1 already there', r.stdout)
        self.assertEqual(self.install('--force').returncode, 0)
        self.assertEqual(read(mine), 'new Data/Oblivion.esm')
        self.assertEqual(read(plugins), 'my mods')   # the player's load order, even with --force

    def test_tes4_user_dir(self):
        user = os.path.join(self.tmp, 'user')
        self.assertEqual(self.install(env=dict(self.env, TES4_USER_DIR=user)).returncode, 0)
        self.assertTrue(os.path.isfile(os.path.join(user, 'Local', 'Oblivion', 'Plugins.txt')))

    def test_innoextract_failure_leaves_nothing(self):
        r = self.install(env=dict(self.env, FAKE_FAIL='1'))
        self.assertEqual(r.returncode, 1)
        self.assertIn('Not a supported Inno Setup installer', r.stderr)
        self.assertEqual(os.listdir(self.dest), [])

    def test_check(self):
        r = self.run_launcher('--check', self.exe)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn(f'Every one of its {len(GAME + SUPPORT + OTHER)} files matches its checksum', r.stdout)


# --- A stand-in OblivionLauncher.exe: a PE file with the bitmap resources the launcher reads ---------------------

BACK = (200, 180, 140)   # background colour (RGB)
INK = (20, 10, 5)


def dib(w, h, pixel):
    """A 24-bit BITMAPINFOHEADER bitmap, bottom-up; pixel(x, y) gives RGB with y from the top."""
    stride = (w * 3 + 3) & ~3
    rows = []
    for y in range(h - 1, -1, -1):
        row = b''.join(bytes((b, g, r)) for r, g, b in (pixel(x, y) for x in range(w)))
        rows.append(row + b'\0' * (stride - len(row)))
    return struct.pack('<IiiHHIIiiII', 40, w, h, 1, 24, 0, stride * h, 2835, 2835, 0, 0) + b''.join(rows)


def stand_in_launcher_exe(path):
    def button(x, y):   # parchment like the background at its original spot, with a dark bar as the lettering
        return INK if 100 <= x < 150 and 12 <= y < 28 else BACK
    bitmaps = {257: dib(640, 480, lambda x, y: BACK)}
    for i in (273, 274, 275, 266, 267, 268):
        bitmaps[i] = dib(250, 40, button)
    # .rsrc layout: root (type 2) -> id directory -> one language each -> data entries -> bitmap data.
    ids = sorted(bitmaps)
    root = struct.pack('<IIHHHH', 0, 0, 0, 0, 0, 1) + struct.pack('<II', 2, 0x80000000 | 24)
    id_dir_size = 16 + 8 * len(ids)
    lang_base = 24 + id_dir_size
    id_dir = struct.pack('<IIHHHH', 0, 0, 0, 0, 0, len(ids))
    langs, entries, blobs = b'', b'', b''
    entry_base = lang_base + 24 * len(ids)
    blob_base = entry_base + 16 * len(ids)
    rva = 0x1000
    for n, i in enumerate(ids):
        id_dir += struct.pack('<II', i, 0x80000000 | (lang_base + 24 * n))
        langs += struct.pack('<IIHHHH', 0, 0, 0, 0, 0, 1) + struct.pack('<II', 1033, entry_base + 16 * n)
        entries += struct.pack('<IIII', rva + blob_base + len(blobs), len(bitmaps[i]), 0, 0)
        blobs += bitmaps[i] + b'\0' * (-len(bitmaps[i]) % 4)
    rsrc = root + id_dir + langs + entries + blobs
    pe = 0x80
    opt = struct.pack('<HBBIIIIII', 0x10b, 0, 0, 0, 0, 0, 0x1000, 0, 0x400000) + b'\0' * (96 - 28)
    dirs = b''.join(struct.pack('<II', rva if d == 2 else 0, len(rsrc) if d == 2 else 0) for d in range(16))
    header = struct.pack('<4sHHIIIHH', b'PE\0\0', 0x14c, 1, 0, 0, 0, len(opt + dirs), 0x102) + opt + dirs
    section = struct.pack('<8sIIIIIIHHI', b'.rsrc', len(rsrc), rva, len(rsrc), 0x200, 0, 0, 0, 0, 0x40000040)
    image = bytearray(b'MZ' + b'\0' * 0x3a + struct.pack('<I', pe))
    image += b'\0' * (pe - len(image)) + header + section
    image += b'\0' * (0x200 - len(image)) + rsrc
    write(path, bytes(image), 'wb')


def bmp_pixel(data, x, y):
    off, w, h, bpp = struct.unpack_from('<I', data, 10)[0], *struct.unpack_from('<iiH', data, 18)[:2], \
        struct.unpack_from('<H', data, 28)[0]
    stride = (w * bpp // 8 + 3) & ~3
    row = (h - 1 - y) if h > 0 else y
    o = off + row * stride + x * bpp // 8
    if bpp == 32:   # SDL saves RGBA32 surfaces with BI_BITFIELDS masks; read them
        masks = struct.unpack_from('<IIII', data, 54)
        v = struct.unpack_from('<I', data, o)[0]
        return tuple((v & m) >> ((m & -m).bit_length() - 1) for m in masks[:3])
    return data[o + 2], data[o + 1], data[o]


class Window(Base):
    def render(self, folder, size=(640, 480)):
        shutil.copy2(LAUNCHER, folder)
        out = os.path.join(folder, 'out.bmp')
        r = subprocess.run([os.path.join(folder, EXE), '--render', out], capture_output=True, text=True,
                           env=dict(self.env, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy'), timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr)
        data = read(out, 'rb')
        self.assertEqual(struct.unpack_from('<ii', data, 18), size)
        return data

    def test_dialog_before_the_game(self):
        folder = os.path.join(self.tmp, 'plain')
        os.makedirs(folder)
        data = self.render(folder, (460, 220))   # Install from GOG and Exit, without the original's art
        self.assertEqual(bmp_pixel(data, 0, 0), (81, 45, 23))        # its edge
        self.assertEqual(bmp_pixel(data, 8, 210), (233, 215, 179))   # parchment

    def test_plain_frame_for_a_game_without_launcher_art(self):
        folder = os.path.join(self.tmp, 'game')
        write(os.path.join(folder, 'Data', 'Oblivion.esm'), 'esm')
        data = self.render(folder)   # the full menu on a plain frame
        self.assertEqual(bmp_pixel(data, 2, 2), (92, 58, 30))

    def test_data_files(self):
        folder = os.path.join(self.tmp, 'mods')
        stand_in_launcher_exe(os.path.join(folder, 'OblivionLauncher.exe'))
        for name in ('Oblivion.esm', 'Knights.esp', 'Mod.esp'):
            write(os.path.join(folder, 'Data', name), 'x')
        write(os.path.join(folder, 'Local', 'Oblivion', 'Plugins.txt'), b'Oblivion.esm\r\nMod.esp\r\n', 'wb')
        self.env['VE_RENDER_SCREEN'] = 'data-files'
        data = self.render(folder)   # the list over the original's background
        self.assertEqual(bmp_pixel(data, 20, 20), BACK)

    def test_original_art(self):
        folder = os.path.join(self.tmp, 'art')
        stand_in_launcher_exe(os.path.join(folder, 'OblivionLauncher.exe'))
        data = self.render(folder)
        self.assertEqual(bmp_pixel(data, 20, 20), BACK)                        # the background bitmap
        # Play's lettering moved from its original row (y 103) to the first menu row (142), Exit's from 342 to the
        # fifth (302), below Install from GOG, Install to Switch and Update viblivion.
        self.assertEqual(bmp_pixel(data, 302 + 120, 142 + 20), INK)
        self.assertEqual(bmp_pixel(data, 302 + 120, 302 + 20), INK)
        self.assertEqual(bmp_pixel(data, 302 + 120, 103 + 20), BACK)
        self.assertEqual(bmp_pixel(data, 302 + 120, 342 + 20), BACK)
        # Around the lettering only the background shows: the bitmaps' parchment is cut away.
        self.assertEqual(bmp_pixel(data, 302 + 30, 142 + 20), BACK)


# --- Stand-in viblivion releases ------------------------------------------------------------------------------------

def this_platform():
    m = platform.machine().lower()
    if WINDOWS:
        return 'windows-x64.zip' if m in ('amd64', 'x86_64') else None
    if sys.platform == 'darwin':
        return 'macos-arm64.zip' if m in ('arm64', 'aarch64') else None
    return {'x86_64': 'linux-x86_64.tar.gz', 'amd64': 'linux-x86_64.tar.gz',
            'aarch64': 'linux-aarch64.tar.gz', 'arm64': 'linux-aarch64.tar.gz'}.get(m)


def make_archive(path, files):
    """files: {name: (bytes, mode)} into a .zip or .tar.gz at path."""
    os.makedirs(os.path.dirname(path), exist_ok=True)
    if path.endswith('.zip'):
        with zipfile.ZipFile(path, 'w') as z:
            for name, (data, mode) in files.items():
                info = zipfile.ZipInfo(name)
                info.external_attr = (mode | 0o100000) << 16
                z.writestr(info, data)
    else:
        with tarfile.open(path, 'w:gz') as t:
            for name, (data, mode) in files.items():
                info = tarfile.TarInfo(name)
                info.size, info.mode = len(data), mode
                t.addfile(info, io.BytesIO(data))


def publish(folder, tag, assets):
    """A GitHub-style latest-release answer in folder, its assets as file:// addresses; returns its address."""
    entries = []
    for name, path in assets.items():
        entries.append({'name': name, 'uploader': {'login': 'x'}, 'size': os.path.getsize(path),
                        'browser_download_url': file_url(path)})
    answer = os.path.join(folder, 'latest.json')
    write(answer, json.dumps({'tag_name': tag, 'assets': entries}, indent=2))
    return file_url(answer)


def file_url(path):
    return pathlib.Path(path).absolute().as_uri()


@unittest.skipUnless(shutil.which('curl'), 'needs curl')
class Releases(Base):
    def setUp(self):
        super().setUp()
        self.rel = os.path.join(self.tmp, 'releases')
        self.game = os.path.join(self.tmp, 'game')
        os.makedirs(self.game)

    def release(self, tag, game_text='game', switch_text='nro'):
        assets = {}
        suffix = this_platform()
        if suffix:
            name = f'viblivion-{tag}-{suffix}'
            make_archive(os.path.join(self.rel, tag, name), {
                GAME_BINARY: (game_text.encode(), 0o755), 'libvulkan.1.dylib': (b'lib', 0o644),
                'viblivion-licenses/LICENSE.txt': (b'l', 0o644)})
            assets[name] = os.path.join(self.rel, tag, name)
        name = f'viblivion-{tag}-switch.zip'
        make_archive(os.path.join(self.rel, tag, name), {
            'switch/oblivion/Oblivion.nro': (switch_text.encode(), 0o644),
            'switch/oblivion/VkShaders/pipelines.manifest': (b'm', 0o644)})
        assets[name] = os.path.join(self.rel, tag, name)
        self.env['VIBLIVION_RELEASES_URL'] = publish(os.path.join(self.rel, tag), tag, assets)
        return assets


@unittest.skipUnless(this_platform(), 'viblivion has no build for this computer')
class Update(Releases):
    def test_downloads_then_keeps_the_latest(self):
        self.release('v1.0.0')
        r = self.run_launcher('--update', '--game', self.game)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn('(downloaded)', r.stdout)
        self.assertEqual(read(os.path.join(self.game, GAME_BINARY)), 'game')
        self.assertTrue(os.access(os.path.join(self.game, GAME_BINARY), os.X_OK))
        self.assertEqual(read(os.path.join(self.game, '.viblivion-version')).strip(), 'v1.0.0')
        self.assertEqual([f for f in os.listdir(self.game) if f.startswith('.viblivion-update-')], [])
        # The same release again: nothing downloaded (its archive is gone, so a download would fail).
        for f in os.listdir(os.path.join(self.rel, 'v1.0.0')):
            if f.startswith('viblivion-'):
                os.remove(os.path.join(self.rel, 'v1.0.0', f))
        r = self.run_launcher('--update', '--game', self.game)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn('(the latest)', r.stdout)

    def test_a_newer_release_replaces_viblivion_and_keeps_the_game(self):
        self.release('v1.0.0')
        self.assertEqual(self.run_launcher('--update', '--game', self.game).returncode, 0)
        write(os.path.join(self.game, 'Data', 'Oblivion.esm'), 'esm')
        self.release('v1.1.0', game_text='newer')
        r = self.run_launcher('--update', '--game', self.game)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(read(os.path.join(self.game, GAME_BINARY)), 'newer')
        self.assertEqual(read(os.path.join(self.game, 'Data', 'Oblivion.esm')), 'esm')
        self.assertEqual(read(os.path.join(self.game, '.viblivion-version')).strip(), 'v1.1.0')

    def test_offline(self):
        self.env['VIBLIVION_RELEASES_URL'] = file_url(os.path.join(self.tmp, 'nothing.json'))
        r = self.run_launcher('--update', '--game', self.game)
        self.assertEqual(r.returncode, 1)
        self.assertIn('Download failed', r.stderr)
        self.assertNotIn(GAME_BINARY, os.listdir(self.game))


@unittest.skipUnless(shutil.which('curl') and this_platform(), 'needs curl and a launcher build for this computer')
class LauncherUpdate(Base):
    """--update-launcher: the latest ViblivionEverywhere release in place of a copy of the launcher."""
    def setUp(self):
        super().setUp()
        self.bin = os.path.join(self.tmp, 'launcher')
        os.makedirs(self.bin)
        self.copy = os.path.join(self.bin, EXE)
        shutil.copy2(LAUNCHER, self.copy)

    def release(self, tag):
        name = 'ViblivionEverywhere-' + this_platform()
        path = os.path.join(self.tmp, 'launcher-releases', name)
        make_archive(path, {EXE: (b'new launcher', 0o755), 'README.txt': (b'readme', 0o644)})
        self.env['VE_LAUNCHER_RELEASES_URL'] = publish(os.path.dirname(path), tag, {name: path})

    def update(self):
        return subprocess.run([self.copy, '--update-launcher'], capture_output=True, text=True, env=self.env,
                              timeout=120)

    def test_replaces_itself(self):
        self.release('v999.0.0')   # newer than any build
        r = self.update()
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn('ViblivionEverywhere v999.0.0 is in', r.stdout)
        self.assertEqual(read(self.copy), 'new launcher')
        self.assertTrue(os.access(self.copy, os.X_OK))
        left = sorted(os.listdir(self.bin))
        # Windows moves the running launcher aside; the next start removes it.
        self.assertEqual(left, [EXE, EXE + '.old'] if WINDOWS else [EXE])

    def test_offline_keeps_it(self):
        self.env['VE_LAUNCHER_RELEASES_URL'] = file_url(os.path.join(self.tmp, 'nothing.json'))
        before = pathlib.Path(self.copy).read_bytes()
        r = self.update()
        self.assertEqual(r.returncode, 1)
        self.assertIn('Download failed', r.stderr)
        self.assertEqual(pathlib.Path(self.copy).read_bytes(), before)
        self.assertEqual(os.listdir(self.bin), [EXE])


class Switch(Releases):
    def setUp(self):
        super().setUp()
        for rel, data in (('Data/Oblivion.esm', 'esm'), ('Data/Music/Explore/a.mp3', 'mp3'),
                          ('Local/Oblivion/Plugins.txt', 'Oblivion.esm\nKnights.esp\n'),
                          ('Oblivion_default.ini', '[General]\n')):
            write(os.path.join(self.game, rel), data)
        if WINDOWS:   # the Windows build reads the original game's place, %LOCALAPPDATA%\Oblivion
            self.env['LOCALAPPDATA'] = os.path.join(self.tmp, 'localappdata')
            write(os.path.join(self.env['LOCALAPPDATA'], 'Oblivion', 'Plugins.txt'), 'Oblivion.esm\nKnights.esp\n')
        self.card = os.path.join(self.tmp, 'card')
        os.makedirs(os.path.join(self.card, 'Nintendo'))
        self.home = os.path.join(self.card, 'switch', 'oblivion')

    def to_switch(self):
        return self.run_launcher('--to-switch', self.card, '--game', self.game)

    def test_copies_the_game_and_the_switch_build(self):
        self.release('v2.0.0')
        r = self.to_switch()
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(read(os.path.join(self.home, 'Oblivion.nro')), 'nro')
        self.assertTrue(os.path.isfile(os.path.join(self.home, 'VkShaders', 'pipelines.manifest')))
        self.assertEqual(read(os.path.join(self.home, 'Data', 'Oblivion.esm')), 'esm')
        self.assertEqual(read(os.path.join(self.home, 'Data', 'Music', 'Explore', 'a.mp3')), 'mp3')
        self.assertEqual(read(os.path.join(self.home, 'Plugins.txt')), 'Oblivion.esm\nKnights.esp\n')
        self.assertEqual(read(os.path.join(self.home, 'Oblivion_default.ini')), '[General]\n')
        self.assertEqual(read(os.path.join(self.home, '.viblivion-version')).strip(), 'v2.0.0')
        parts = [f for _, _, fs in os.walk(self.card) for f in fs if f.endswith('.part')]
        self.assertEqual(parts, [])

    def test_again_keeps_what_is_there_and_updates_the_build(self):
        self.release('v2.0.0')
        self.assertEqual(self.to_switch().returncode, 0)
        write(os.path.join(self.home, 'Data', 'Oblivion.esm'), 'ESM')   # same size: kept
        write(os.path.join(self.home, 'Plugins.txt'), 'old')
        self.release('v2.1.0', switch_text='newer')
        r = self.to_switch()
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn('kept 2 already on the card', r.stdout)
        self.assertEqual(read(os.path.join(self.home, 'Data', 'Oblivion.esm')), 'ESM')
        # The load order set here (Data Files) goes to the card each time.
        self.assertEqual(read(os.path.join(self.home, 'Plugins.txt')), 'Oblivion.esm\nKnights.esp\n')
        self.assertEqual(read(os.path.join(self.home, 'Oblivion.nro')), 'newer')

    def test_plugins_txt_goes_with_unix_line_ends(self):
        # Saved on Windows, \r\n: outside Windows the game took the \r as part of each name.
        for path in self.plugins_files():
            write(path, b'Oblivion.esm\r\nKnights.esp\r\nMod.esp', 'wb')
        self.release('v2.0.0')
        self.assertEqual(self.to_switch().returncode, 0)
        self.assertEqual(read(os.path.join(self.home, 'Plugins.txt'), 'rb'), b'Oblivion.esm\nKnights.esp\nMod.esp')

    def plugins_files(self):
        if WINDOWS:
            return [os.path.join(self.env['LOCALAPPDATA'], 'Oblivion', 'Plugins.txt')]
        return [os.path.join(self.game, 'Local', 'Oblivion', 'Plugins.txt')]

    def test_offline_still_copies_the_game(self):
        self.env['VIBLIVION_RELEASES_URL'] = file_url(os.path.join(self.tmp, 'nothing.json'))
        r = self.to_switch()
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("Couldn't download viblivion for Switch", r.stderr)
        self.assertEqual(read(os.path.join(self.home, 'Data', 'Oblivion.esm')), 'esm')

    def test_no_game(self):
        r = self.run_launcher('--to-switch', self.card, '--game', os.path.join(self.tmp, 'empty'))
        self.assertEqual(r.returncode, 1)
        self.assertIn('install it first', r.stderr)


@unittest.skipUnless(shutil.which('zip') or WINDOWS, 'needs zip')
class Ipa(Releases):
    """--make-ipa: the latest iOS build with the game inside the app, for a sideloading tool."""
    def setUp(self):
        super().setUp()
        for rel, data in (('Data/Oblivion.esm', 'esm'), ('Data/Music/Explore/a.mp3', 'mp3'),
                          ('Oblivion_default.ini', '[General]\n')):
            write(os.path.join(self.game, rel), data)
        plugins = (os.path.join(self.tmp, 'localappdata', 'Oblivion', 'Plugins.txt') if WINDOWS
                   else os.path.join(self.game, 'Local', 'Oblivion', 'Plugins.txt'))
        if WINDOWS:
            self.env['LOCALAPPDATA'] = os.path.join(self.tmp, 'localappdata')
        write(plugins, b'Oblivion.esm\r\nMod.esp\r\n', 'wb')
        name = 'viblivion-v0.2.0-ios.ipa'
        path = os.path.join(self.rel, 'ios', name)
        make_archive(path + '.zip', {'Payload/Oblivion.app/Oblivion': (b'app', 0o755),
                                     'Payload/Oblivion.app/Info.plist': (b'plist', 0o644)})
        os.rename(path + '.zip', path)
        self.env['VIBLIVION_IOS_RELEASES_URL'] = publish(os.path.dirname(path), 'v0.2.0', {name: path})

    def test_makes_the_ipa_with_the_game_inside(self):
        r = self.run_launcher('--make-ipa', '--game', self.game)
        self.assertEqual(r.returncode, 0, r.stderr)
        ipa = os.path.join(self.game, 'Oblivion-v0.2.0-ios.ipa')
        with zipfile.ZipFile(ipa) as z:
            names = set(z.namelist())
            self.assertIn('Payload/Oblivion.app/Oblivion', names)
            self.assertEqual(z.read('Payload/Oblivion.app/Game/Data/Oblivion.esm'), b'esm')
            self.assertEqual(z.read('Payload/Oblivion.app/Game/Data/Music/Explore/a.mp3'), b'mp3')
            self.assertEqual(z.read('Payload/Oblivion.app/Game/Oblivion_default.ini'),
                             read(os.path.join(self.game, 'Oblivion_default.ini'), 'rb'))   # as it is
            self.assertEqual(z.read('Payload/Oblivion.app/Game/Plugins.txt'), b'Oblivion.esm\nMod.esp\n')
        self.assertEqual([f for f in os.listdir(self.game) if f.startswith('.viblivion-ipa-') or f.endswith('.part')], [])
        self.assertEqual(read(os.path.join(self.game, 'Data', 'Oblivion.esm')), 'esm')   # the game itself untouched

    def test_no_game(self):
        r = self.run_launcher('--make-ipa', '--game', os.path.join(self.tmp, 'empty'))
        self.assertEqual(r.returncode, 1)
        self.assertIn('install it first', r.stderr)


# Stands in for adb: DEVICE is a folder that holds the device's /sdcard; every call is appended to calls.txt in it.
FAKE_ADB = r'''#!PYTHON
import os, shutil, subprocess, sys
device, a = DEVICE, sys.argv[1:]
state = open(os.path.join(device, 'state')).read()
with open(os.path.join(device, 'calls.txt'), 'a') as f:
    f.write(' '.join(a) + '\n')
if a[0] == 'kill-server':
    sys.exit(0)
if a[0] == 'devices':
    print('* daemon started successfully\nList of devices attached')
    for s in state.split():
        print(s.split(':')[0] + '   ' + s.split(':')[1] + ' usb:1 product:p model:SM_S942B device:d transport_id:1')
    sys.exit(0)
assert a[0] == '-s', a
a = a[2:]
here = lambda p: p.replace('/sdcard', os.path.join(device, 'sdcard'))
if a[0] == 'install':
    if os.path.exists(os.path.join(device, 'refuse')):
        print('Failure [INSTALL_FAILED_UPDATE_INCOMPATIBLE: signatures do not match]'); sys.exit(1)
    shutil.copy(a[2], os.path.join(device, 'app.apk')); print('Success')
elif a[0] == 'push':
    assert a[1] == '-a'
    shutil.copy2(a[2], here(a[3])); print('1 file pushed')
elif a[0] == 'pull':
    assert a[1] == '-a'
    for p in a[2:-1]:
        shutil.copy2(here(p), a[-1])
elif a[1].startswith('pm path'):
    if os.path.exists(os.path.join(device, 'no-app')):
        sys.exit(1)
    print('package:/data/app/base.apk')
elif a[1].startswith('getprop'):
    print('37\r\narm64-v8a\r')
elif a[1].startswith('stat -f'):
    print(open(os.path.join(device, 'free')).read())
elif 'find . -type f -exec' in a[1]:
    top = here(a[1].split()[1])
    for d, _, fs in os.walk(top):
        for f in fs:
            p = os.path.join(d, f)
            print(os.path.getsize(p), './' + os.path.relpath(p, top))
else:
    sys.exit(subprocess.call(['sh', '-c', here(a[1].replace('am force-stop io.github.viblivion; ', ''))]))
'''


@unittest.skipIf(WINDOWS, 'the adb stand-in is a script with a #! line')
class Android(Releases):
    """--to-android, with a stand-in adb."""
    def setUp(self):
        super().setUp()
        for rel, data in (('Data/Oblivion.esm', 'esm'), ("Data/Music/It's (1)/a b.mp3", 'mp3'), ('Data/Mod.esp', 'esp'),
                          ('Local/Oblivion/Plugins.txt', 'Oblivion.esm\r\nMod.esp\r\n'),
                          ('Oblivion_default.ini', '[General]\n')):
            write(os.path.join(self.game, rel), data.encode(), 'wb')
        os.utime(os.path.join(self.game, 'Data', 'Mod.esp'), (1000000000, 1000000000))
        self.device = os.path.join(self.tmp, 'device')
        self.files = os.path.join(self.device, 'sdcard/Android/data/io.github.viblivion/files')
        os.makedirs(os.path.join(self.device, 'sdcard'))
        self.set('state', 'S1:device')
        self.set('free', '10000000 4096')
        self.adb = FAKE_ADB.replace('PYTHON', sys.executable).replace('DEVICE', repr(self.device))
        # Only this adb: none of the computer's own.
        self.bindir = os.path.join(self.tmp, 'adb-bin')
        write(os.path.join(self.bindir, 'adb'), self.adb)
        os.chmod(os.path.join(self.bindir, 'adb'), 0o755)
        self.env['PATH'] = self.bindir + ':/usr/bin:/bin'
        for v in ('ANDROID_HOME', 'ANDROID_SDK_ROOT'):
            self.env.pop(v, None)
        self.apk('v0.2.0')

    def set(self, name, text):
        write(os.path.join(self.device, name), text)

    def apk(self, tag):
        """The list of releases, an iOS one first, as on GitHub."""
        folder = os.path.join(self.rel, 'download', 'android-' + tag)
        name = f'viblivion-{tag}-android.apk'
        write(os.path.join(folder, name), 'apk ' + tag)
        ipa = os.path.join(self.rel, 'download', 'ios-v9.0.0', 'viblivion-v9.0.0-ios.ipa')
        write(ipa, 'ipa')
        def entry(tag, path):
            return {'tag_name': tag, 'assets': [{'name': os.path.basename(path), 'size': os.path.getsize(path),
                                                 'browser_download_url': file_url(path)}]}
        answer = os.path.join(self.rel, 'list.json')
        write(answer, json.dumps([entry('ios-v9.0.0', ipa), entry('android-' + tag, os.path.join(folder, name))]))
        self.env['VIBLIVION_ANDROID_RELEASES_URL'] = file_url(answer)

    def to_android(self, *args):
        return self.run_launcher('--to-android', '--game', self.game, *args)

    def calls(self):
        return read(os.path.join(self.device, 'calls.txt'))

    def test_installs_the_app_and_the_game(self):
        r = self.to_android()
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn('viblivion v0.2.0', r.stdout)
        self.assertEqual(read(os.path.join(self.device, 'app.apk')), 'apk v0.2.0')
        self.assertEqual(read(os.path.join(self.files, "Data/Music/It's (1)/a b.mp3")), 'mp3')
        self.assertEqual(os.path.getmtime(os.path.join(self.files, 'Data', 'Mod.esp')), 1000000000)
        self.assertEqual(read(os.path.join(self.files, 'Oblivion_default.ini')), '[General]\n')
        self.assertEqual(read(os.path.join(self.files, 'Local/Oblivion/Plugins.txt'), 'rb'), b'Oblivion.esm\nMod.esp\n')
        self.assertEqual([f for _, _, fs in os.walk(self.device) for f in fs if f.endswith('.part')], [])
        last = [c for c in self.calls().splitlines() if ' push ' in c][-1]
        self.assertIn('Oblivion.esm', last)   # the sign that everything is there
        self.assertNotIn('kill-server', self.calls())   # not our adb

    def test_again_updates_the_app_and_keeps_the_game(self):
        self.assertEqual(self.to_android().returncode, 0)
        write(os.path.join(self.files, 'Data', 'Mod.esp'), 'changed there')
        write(os.path.join(self.files, 'My Games/Oblivion/Saves/a.ess'), 'save')
        write(os.path.join(self.game, 'Data', 'New.esp'), 'new')
        self.apk('v0.3.0')
        r = self.to_android()
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn('were kept', r.stdout)
        self.assertEqual(read(os.path.join(self.device, 'app.apk')), 'apk v0.3.0')
        self.assertEqual(read(os.path.join(self.files, 'Data', 'Mod.esp')), 'changed there')
        self.assertEqual(read(os.path.join(self.files, 'Data', 'New.esp')), 'new')
        self.assertEqual(read(os.path.join(self.files, 'My Games/Oblivion/Saves/a.ess')), 'save')

    def test_a_cut_off_copy_goes_on(self):
        write(os.path.join(self.files, 'Data', 'Mod.esp'), 'e')   # short, and no Oblivion.esm yet
        self.assertEqual(self.to_android().returncode, 0)
        self.assertEqual(read(os.path.join(self.files, 'Data', 'Mod.esp')), 'esp')

    def test_downloads_adb_when_there_is_none(self):
        os.remove(os.path.join(self.bindir, 'adb'))
        if shutil.which('adb', path='/usr/bin:/bin'):
            self.skipTest('adb is in /usr/bin')
        tools = os.path.join(self.tmp, 'tools.zip')
        make_archive(tools, {'platform-tools/adb': (self.adb.encode(), 0o755)})
        self.env['VIBLIVION_PLATFORM_TOOLS_URL'] = file_url(tools)
        before = sorted(os.listdir(self.game))
        r = self.to_android()
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(read(os.path.join(self.files, 'Data', 'Oblivion.esm')), 'esm')
        self.assertTrue(self.calls().endswith('kill-server\n'))
        self.assertEqual(sorted(os.listdir(self.game)), before)   # its folder is gone
        self.env['VIBLIVION_PLATFORM_TOOLS_URL'] = file_url(os.path.join(self.tmp, 'none.zip'))
        r = self.to_android()
        self.assertEqual(r.returncode, 1)
        self.assertIn("couldn't be downloaded from Google", r.stderr)
        self.assertEqual(sorted(os.listdir(self.game)), before)

    def test_says_what_is_wrong(self):
        for state, message in (('', 'No Android device found'), ('S1:unauthorized', 'tap Allow'),
                               ('S1:device S2:device', 'More than one')):
            self.set('state', state)
            r = self.to_android()
            self.assertEqual(r.returncode, 1)
            self.assertIn(message, r.stderr)
        self.assertEqual(self.to_android('--device', 'S2').returncode, 0)
        self.assertIn('-s S2 install', self.calls())

    def sync(self, *args, card=''):
        self.saves = os.path.join(self.tmp, 'saves')
        os.makedirs(self.saves, exist_ok=True)
        self.env.update(VE_SAVES_DIR=self.saves, VE_SYNC_CARD=card)   # no real card, iPhone or iPad
        return self.run_launcher('--sync-saves', '--game', self.game, *args)

    def save(self, folder, name, text, age):
        write(os.path.join(folder, name), text)
        os.utime(os.path.join(folder, name), (1700000000 - age, 1700000000 - age))

    def test_sync_saves_both_ways(self):
        there = os.path.join(self.files, 'My Games/Oblivion/Saves')
        here = os.path.join(self.tmp, 'saves')
        name = "Save 1 - It's (H\u00e9ro), Level 2"
        self.save(there, name + '.ess', 'newer there', 0)
        self.save(there, name + '.obse', 'newer co', 0)
        self.save(here, name + '.ess', 'older here', 100)
        self.save(there, 'b.ess', 'older there', 100)
        self.save(here, 'b.ess', 'newer here', 0)
        self.save(here, 'only here.ess', 'x', 0)
        write(os.path.join(there, 'note.txt'), 'not a save')
        r = self.sync()
        self.assertEqual(r.returncode, 0, r.stderr)
        for folder in (here, there):
            self.assertEqual(read(os.path.join(folder, name + '.ess')), 'newer there')
            self.assertEqual(read(os.path.join(folder, name + '.obse')), 'newer co')
            self.assertEqual(read(os.path.join(folder, 'b.ess')), 'newer here')
            self.assertEqual(os.path.getmtime(os.path.join(folder, 'b.ess')), 1700000000)
            self.assertEqual(read(os.path.join(folder, 'only here.ess')), 'x')
        self.assertFalse(os.path.exists(os.path.join(here, 'note.txt')))
        kept = {os.path.relpath(os.path.join(d, f), os.path.join(self.game, 'SaveSyncBackup')).split(os.sep, 1)[1]
                for d, _, fs in os.walk(os.path.join(self.game, 'SaveSyncBackup')) for f in fs}
        self.assertEqual(kept, {'this computer/' + name + '.ess', 'SM S942B/b.ess'})
        self.assertIn('2 saves copied to SM S942B', r.stdout)
        r = self.sync()   # nothing left to do
        self.assertIn('No saves copied to SM S942B', r.stdout)

    def test_sync_makes_the_folder_on_a_device_without_saves(self):
        os.makedirs(self.files)
        self.save(os.path.join(self.tmp, 'saves'), 'a.ess', 'a', 0)
        self.assertEqual(self.sync().returncode, 0)
        folder = os.path.join(self.files, 'My Games/Oblivion/Saves')
        self.assertEqual(read(os.path.join(folder, 'a.ess')), 'a')
        self.assertEqual(os.stat(folder).st_mode & 0o777, 0o777)   # the game writes there too

    def test_sync_with_one_of_several(self):
        card = os.path.join(self.tmp, 'card', 'switch', 'oblivion')
        os.makedirs(self.files)
        self.save(os.path.join(card, 'Saves'), 'card.ess', 'c', 0)
        self.save(os.path.join(self.tmp, 'saves'), 'a.ess', 'a', 0)
        r = self.sync('--device', 'S1', card=card)
        self.assertEqual(r.returncode, 0, r.stderr)
        there = os.path.join(self.files, 'My Games/Oblivion/Saves')
        self.assertEqual(os.listdir(there), ['a.ess'])
        self.assertEqual(os.listdir(os.path.join(card, 'Saves')), ['card.ess'])   # left alone
        r = self.sync('--device', 'nope', card=card)
        self.assertEqual(r.returncode, 1)
        self.assertIn('S1  SM S942B', r.stderr)
        r = self.sync(card=card)   # all of them
        self.assertEqual(r.returncode, 0, r.stderr)
        for folder in (there, os.path.join(card, 'Saves'), self.saves):
            self.assertEqual(sorted(os.listdir(folder)), ['a.ess', 'card.ess'])

    def test_sync_says_what_is_left_out(self):
        self.set('state', 'S1:unauthorized')
        r = self.sync()
        self.assertEqual(r.returncode, 1)
        self.assertIn("SM S942B hasn't allowed this computer", r.stderr)
        self.set('state', 'S1:device')
        self.set('no-app', '')
        r = self.sync()
        self.assertEqual(r.returncode, 1)
        self.assertIn("Oblivion isn't on SM S942B", r.stderr)

    def test_no_room_or_another_key(self):
        self.set('free', '10 4096')
        r = self.to_android()
        self.assertEqual(r.returncode, 1)
        self.assertIn('free, the game needs', r.stderr)
        self.set('refuse', '')
        r = self.to_android()
        self.assertEqual(r.returncode, 1)
        self.assertIn('signed with another key', r.stderr)


class SaveServer(Base):
    """--serve-saves, as viblivion-mobile talks to it."""
    KEY = '0123456789abcdef' * 2
    ESS = 'Save 12 - H\u00e9ro - Weye, Level 3.ess'

    def setUp(self):
        super().setUp()
        self.saves = os.path.join(self.tmp, 'saves')
        os.makedirs(self.saves)
        write(os.path.join(self.dest, 'Data', 'Oblivion.esm'), 'esm')
        self.env.update(VE_SAVES_DIR=self.saves, VE_SAVE_SERVER_PORT='0', VE_OWN_MDNS='1')
        self.start()

    def start(self):
        self.server = subprocess.Popen([LAUNCHER, '--serve-saves', '--game', self.dest], env=self.env, text=True,
                                       stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        self.port = int(re.search(r'on port (\d+)', self.server.stdout.readline()).group(1))

    def stop(self):
        self.server.kill()
        self.server.communicate()

    def tearDown(self):
        self.stop()
        super().tearDown()

    def ask(self, method, path, body=None, key=KEY, **headers):
        c = http.client.HTTPConnection('127.0.0.1', self.port, timeout=20)
        h = {k.replace('_', '-'): v for k, v in headers.items()}
        if key:
            h['Authorization'] = 'Bearer ' + key
        try:
            c.request(method, path, body, h)
            r = c.getresponse()
            return r.status, r.read()
        finally:
            c.close()

    def pair(self, answer='y'):
        status, body = self.ask('POST', '/v1/pair', X_Device_Name='S%C3%A1ndor%0As%20phone')
        self.assertEqual(status, 202)
        code = re.fullmatch(rb'waiting (\d{4})\n', body).group(1).decode()
        self.assertIn(f'(code {code})', self.server.stdout.readline())
        self.server.stdin.write(answer + '\n')
        self.server.stdin.flush()
        self.server.stdout.readline()
        return self.ask('POST', '/v1/pair')

    @staticmethod
    def url(name):
        from urllib.parse import quote
        return '/v1/saves/' + quote(name, safe='')

    def test_a_device_must_be_allowed(self):
        self.assertEqual(self.ask('GET', '/', key=None)[0], 200)
        self.assertRegex(self.ask('GET', '/v1/info', key=None)[1], rb'^viblivion-save-sync 1\nid [0-9a-f]{32}\nname .+\n$')
        for key in (None, 'short', self.KEY):
            self.assertEqual(self.ask('GET', '/v1/saves', key=key)[0], 401)
            self.assertEqual(self.ask('PUT', self.url('a.ess'), b'x', key=key, X_Save_Time='1')[0], 401)
        self.assertEqual(self.pair('n')[0], 403)
        self.assertEqual(self.ask('GET', '/v1/saves')[0], 401)
        self.assertEqual(os.listdir(self.saves), [])

    def test_allowed_once_is_remembered(self):
        self.assertEqual(self.pair(), (200, b'allowed\n'))
        self.stop()
        self.start()
        self.assertEqual(self.ask('POST', '/v1/pair'), (200, b'allowed\n'))
        if not WINDOWS:
            self.assertEqual(os.stat(os.path.join(self.dest, 'SaveSync.txt')).st_mode & 0o777, 0o600)

    def test_saves_go_both_ways(self):
        self.pair()
        path = os.path.join(self.saves, self.ESS)
        old, new = os.urandom(300000), os.urandom(5000000)
        write(path, old, 'wb')
        os.utime(path, (1700000000, 1700000000))
        write(os.path.join(self.saves, 'notes.txt'), 'not a save')
        self.assertEqual(self.ask('GET', '/v1/saves')[1].decode(), f'1700000000 300000 {self.ESS}\n')
        self.assertEqual(self.ask('GET', self.url(self.ESS)), (200, old))
        self.assertEqual(self.ask('PUT', self.url(self.ESS), new, X_Save_Time='1710000000')[0], 200)
        self.assertEqual(read(path, 'rb'), new)
        self.assertEqual(int(os.stat(path).st_mtime), 1710000000)
        kept = list(pathlib.Path(self.dest, 'SaveSyncBackup').rglob('*.ess'))
        self.assertEqual([k.read_bytes() for k in kept], [old])
        self.assertEqual(sorted(os.listdir(self.saves)), sorted([self.ESS, 'notes.txt']))   # no .part left
        self.ask('POST', '/v1/done', b'1 1')
        self.assertIn('Saves synced with S\u00e1ndors phone.' if not WINDOWS else 'Saves synced with', self.server.stdout.readline())

    def test_only_saves_and_only_there(self):
        self.pair()
        for name in ('../x.ess', '..\\x.ess', 'C:x.ess', 'x.exe', '.ess', '.x.ess', 'a\nb.ess', '/etc/x.ess'):
            self.assertEqual(self.ask('PUT', self.url(name), b'x', X_Save_Time='1')[0], 400, name)
        self.assertEqual(self.ask('GET', '/v1/saves/../../Data/Oblivion.esm')[0], 400)
        self.assertEqual(self.ask('GET', self.url('none.ess'))[0], 404)
        self.assertEqual(self.ask('PUT', self.url('a.ess'), b'x')[0], 400)   # no time
        self.assertEqual(os.listdir(self.saves), [])

    def test_a_cut_off_save_changes_nothing(self):
        self.pair()
        write(os.path.join(self.saves, 'a.ess'), 'whole')
        with socket.create_connection(('127.0.0.1', self.port), 20) as s:
            s.sendall(f'PUT /v1/saves/a.ess HTTP/1.1\r\nAuthorization: Bearer {self.KEY}\r\nX-Save-Time: 5\r\n'
                      'Content-Length: 100\r\n\r\nhalf'.encode())
            s.shutdown(socket.SHUT_WR)
            self.assertIn(b' 400 ', s.recv(4096))
        self.assertEqual(os.listdir(self.saves), ['a.ess'])
        self.assertEqual(read(os.path.join(self.saves, 'a.ess')), 'whole')

    def test_found_on_the_network(self):
        """The launcher's own mDNS responder answers a plain query, as the Android app sends it."""
        name = b''.join(bytes([len(p)]) + p for p in (b'_viblivion-save', b'_tcp', b'local')) + b'\0'
        query = struct.pack('>6H', 77, 0, 1, 0, 0, 0) + name + struct.pack('>2H', 12, 1)
        id = re.search(rb'id ([0-9a-f]+)', self.ask('GET', '/v1/info', key=None)[1]).group(1)
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
            s.settimeout(1)
            for _ in range(8):
                try:
                    s.sendto(query, ('224.0.0.251', 5353))
                    end = time.time() + 1
                    while time.time() < end:
                        r = s.recv(9000)
                        if b'id=' + id in r:   # another launcher may be on this network
                            self.assertEqual(r[:2], b'\0\x4d')
                            self.assertIn(struct.pack('>3H', 0, 0, self.port), r)
                            return
                except socket.timeout:
                    pass
                except OSError as e:
                    self.skipTest(f'no multicast here: {e}')
        self.fail('no answer')


class Package(unittest.TestCase):
    """tools/package.py: the launcher (executable), README.txt and the licences, at the archive's root."""

    def check(self, plat):
        tmp = tempfile.mkdtemp(prefix='ve-pkg-')
        try:
            fake = os.path.join(tmp, 'ViblivionEverywhere.exe' if plat.startswith('windows') else 'ViblivionEverywhere')
            write(fake, '#!/bin/sh\n')
            os.chmod(fake, 0o755)
            env = dict(os.environ)
            bindir = os.path.join(tmp, 'bin')   # codesign would reject the stand-in binary
            write(os.path.join(bindir, 'codesign'), '#!/bin/sh\n')
            os.chmod(os.path.join(bindir, 'codesign'), 0o755)
            env['PATH'] = bindir + os.pathsep + env.get('PATH', '')
            out = subprocess.run([sys.executable, '-I', os.path.join(ROOT, 'tools', 'package.py'), plat, 'v9',
                                  '--binary', fake, '--out', os.path.join(tmp, 'dist')],
                                 check=True, env=env, capture_output=True, text=True).stdout.strip()
            if out.endswith('.zip'):
                with zipfile.ZipFile(out) as z:
                    names = z.namelist()
                    exe = 'ViblivionEverywhere.exe' if plat.startswith('windows') else 'ViblivionEverywhere'
                    mode = z.getinfo(exe).external_attr >> 16
                    readme = z.read('README.txt').decode()
            else:
                with tarfile.open(out) as t:
                    names = t.getnames()
                    mode = t.getmember('ViblivionEverywhere').mode
                    readme = t.extractfile('README.txt').read().decode()
            self.assertTrue(mode & 0o111, oct(mode))
            for name in ('licenses/ViblivionEverywhere-LICENSE.txt', 'licenses/stb-LICENSE.txt',
                         'licenses/UncialAntiqua-OFL.txt'):
                self.assertIn(name, names)
            self.assertTrue(os.path.basename(out).startswith('ViblivionEverywhere-' + plat + '.'), out)
            self.assertIn('v9', readme)
            self.assertIn('new-coke', readme)
            self.assertIn('tes4decomp', readme)
        finally:
            shutil.rmtree(tmp, ignore_errors=True)

    def test_linux(self):
        self.check('linux-x86_64')

    @unittest.skipIf(WINDOWS, 'the codesign stand-in is a shell script')
    def test_macos(self):
        self.check('macos-arm64')

    def test_windows(self):
        self.check('windows-x64')


@POSIX_ONLY
@unittest.skipUnless(os.environ.get('GOG_TEST_REAL_INNOEXTRACT'), 'set GOG_TEST_REAL_INNOEXTRACT=1')
class RealInnoextract(unittest.TestCase):
    def test_new_enough(self):
        out = subprocess.run(['innoextract', '--version'], capture_output=True, text=True).stdout
        m = re.search(r'innoextract (\d+)\.(\d+)', out)
        self.assertTrue(m, out)
        self.assertGreaterEqual((int(m.group(1)), int(m.group(2))), (1, 8))


if __name__ == '__main__':
    unittest.main()
