# Fetches the launcher's third-party files into deps/ (not in git), each checked against its SHA-256:
#   stb_truetype (public domain or MIT) and Uncial Antiqua (SIL OFL 1.1), always;
#   SDL2's source, with --sdl, for a release build with SDL2 built in (tools/build_sdl.py).
#
#   python3 -I tools/get_deps.py [--sdl]
import hashlib, os, sys, time, urllib.error, urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DEPS = os.path.join(ROOT, 'deps')
STB = '9f755b604db3492df2cbeb39bf84b81e3e3932e3'
FONTS = 'e2eaacb618fed23ddaa826fc66198b619359ce53'
SDL = '2.30.12'
FILES = {
    'stb': {
        'stb_truetype.h': (f'https://raw.githubusercontent.com/nothings/stb/{STB}/stb_truetype.h',
                           '428cfe93520f2aed5e413a220b0db5bba5b17e2ebe5a64e4a8efa9eeeb67ec5f'),
        'LICENSE': (f'https://raw.githubusercontent.com/nothings/stb/{STB}/LICENSE',
                    'eb36e45c704dd0b59730115523e089b051852625b4db0a6fe76c991900af20e7'),
    },
    'uncialantiqua': {
        'UncialAntiqua-Regular.ttf': (
            f'https://raw.githubusercontent.com/google/fonts/{FONTS}/ofl/uncialantiqua/UncialAntiqua-Regular.ttf',
            '33a5128b59d1c95d4f3788164f4ab3a1196f0a982263cb2cd278c47418366766'),
        'OFL.txt': (f'https://raw.githubusercontent.com/google/fonts/{FONTS}/ofl/uncialantiqua/OFL.txt',
                    '244ca4ef7b106d8c660e9a00cecf5d581b6a222f447d7d59a8f61711b2ad3400'),
    },
}
SDL_FILES = {
    'sdl': {
        f'SDL2-{SDL}.tar.gz': (f'https://github.com/libsdl-org/SDL/releases/download/release-{SDL}/SDL2-{SDL}.tar.gz',
                               'ac356ea55e8b9dd0b2d1fa27da40ef7e238267ccf9324704850d5d47375b48ea'),
    },
}


def sha256(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for block in iter(lambda: f.read(1 << 20), b''):
            h.update(block)
    return h.hexdigest()


def fetch(folder, name, url, digest):
    dest = os.path.join(DEPS, folder, name)
    if os.path.isfile(dest) and sha256(dest) == digest:
        return
    os.makedirs(os.path.dirname(dest), exist_ok=True)
    print('fetching', url)
    tmp = dest + '.part'
    for wait in (5, 15, 30, 60, 0):   # a busy server (5xx) or a dropped connection: again, five tries in all
        try:
            with urllib.request.urlopen(url, timeout=60) as r, open(tmp, 'wb') as f:
                while block := r.read(1 << 20):
                    f.write(block)
            break
        except OSError as e:   # URLError and timeouts are OSErrors too
            if not wait or (isinstance(e, urllib.error.HTTPError) and e.code < 500 and e.code != 429):
                raise
            print(f'{e}; trying again in {wait} s', flush=True)
            time.sleep(wait)
    got = sha256(tmp)
    if got != digest:
        os.remove(tmp)
        sys.exit(f'{name}: SHA-256 {got}, expected {digest}')
    os.replace(tmp, dest)


def main():
    sets = [FILES] + ([SDL_FILES] if '--sdl' in sys.argv[1:] else [])
    for files in sets:
        for folder, entries in files.items():
            for name, (url, digest) in entries.items():
                fetch(folder, name, url, digest)
    print('deps ready in', DEPS)


if __name__ == '__main__':
    main()
