# Packs a built launcher for a release:
#   python3 -I tools/package.py <platform> <version> [--binary build/ViblivionEverywhere[.exe]] [--out dist] [--strip]
# platform: windows-x64, linux-x86_64, linux-aarch64 or macos-arm64. Writes <out>/ViblivionEverywhere-<platform>.zip
# (Windows, macOS) or .tar.gz (Linux), its version in README.txt, laid out to extract into an empty folder (or a game
# folder): the launcher, README.txt and licenses/ (this project's, stb_truetype's, the font's and, in a static build,
# SDL2's).
import argparse, os, shutil, subprocess, sys, tarfile, tempfile, zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PLATFORMS = ('windows-x64', 'linux-x86_64', 'linux-aarch64', 'macos-arm64')
HOW_TO = """ViblivionEverywhere {version}
A launcher for viblivion, the native 64-bit port of The Elder Scrolls IV: Oblivion by new-coke
(https://github.com/new-coke/viblivion), built on SurDno's tes4decomp-public
(https://github.com/SurDno/tes4decomp-public). Needs the original 2006 Oblivion, not Oblivion Remastered.

1. Extract this archive into an empty folder (or the folder that holds your Oblivion Data).
{quarantine}2. Run {exe} there. Each time it starts it downloads viblivion's latest build into that folder.
3. No game yet? Pick Install from GOG and the GOG offline installer's setup_*.exe (its setup_*-1.bin and -2.bin
   parts beside it). {gog}
4. Play.

Install to Switch copies the game and viblivion's latest Switch build to a Switch SD card: start it from the
Homebrew Menu afterwards (hold R while starting a game).

More: https://github.com/sivikee/ViblivionEverywhere
"""


def run(*cmd):
    subprocess.run(cmd, check=True)


def main():
    p = argparse.ArgumentParser()
    p.add_argument('platform', choices=PLATFORMS)
    p.add_argument('version')
    p.add_argument('--binary')
    p.add_argument('--out', default=os.path.join(ROOT, 'dist'))
    p.add_argument('--strip', action='store_true')
    a = p.parse_args()
    mac, win = a.platform.startswith('macos'), a.platform.startswith('windows')
    exe_name = 'ViblivionEverywhere.exe' if win else 'ViblivionEverywhere'
    binary = a.binary or os.path.join(ROOT, 'build', exe_name)
    stage = tempfile.mkdtemp(prefix='ve-package-')
    try:
        exe = os.path.join(stage, exe_name)
        shutil.copy2(binary, exe)
        os.chmod(exe, 0o755)
        if a.strip and not win:
            run('strip', '-S', exe) if mac else run('strip', exe)
        if mac:   # ad-hoc signed, as Apple silicon needs; players clear the quarantine flag (README.txt)
            run('codesign', '--force', '--sign', '-', exe)
        with open(os.path.join(stage, 'README.txt'), 'w', newline='\r\n' if win else '\n') as f:
            if win:
                quarantine = ('   Windows may say it protected your PC (the launcher isn\'t code-signed): More info, then Run anyway.\n')
                gog = 'It runs GOG\'s own installer into that folder.'
            elif mac:
                quarantine = '   On macOS, once: xattr -dr com.apple.quarantine /path/to/that/folder\n'
                gog = 'Needs innoextract: brew install innoextract.'
            else:
                quarantine = ''
                gog = 'Needs innoextract: sudo apt install innoextract, or your distribution\'s package.'
            f.write(HOW_TO.format(version=a.version, quarantine=quarantine, exe=exe_name, gog=gog))
        lic = os.path.join(stage, 'licenses')
        os.makedirs(lic)
        for src, dst in (('LICENSE', 'ViblivionEverywhere-LICENSE.txt'), ('deps/stb/LICENSE', 'stb-LICENSE.txt'),
                         ('deps/uncialantiqua/OFL.txt', 'UncialAntiqua-OFL.txt'),
                         ('build/sdl2/LICENSE.txt', 'SDL2-LICENSE.txt')):
            if os.path.isfile(os.path.join(ROOT, src)):
                shutil.copyfile(os.path.join(ROOT, src), os.path.join(lic, dst))
            elif not src.startswith('build/'):
                sys.exit(f'missing {src}')
        os.makedirs(a.out, exist_ok=True)
        # No version in the name, so releases/latest/download/<name> always gives the newest (the README's buttons).
        name = f'ViblivionEverywhere-{a.platform}'
        # Set here, not taken from the build machine (Windows has no executable bit).
        mode = lambda rel: 0o755 if rel == exe_name else 0o644
        files = sorted(os.path.relpath(os.path.join(d, f), stage) for d, _, fs in os.walk(stage) for f in fs)
        if mac or win:
            out = os.path.join(a.out, name + '.zip')
            with zipfile.ZipFile(out, 'w', zipfile.ZIP_DEFLATED) as z:
                for rel in files:
                    info = zipfile.ZipInfo(rel, (2025, 1, 1, 0, 0, 0))
                    info.external_attr = (mode(rel) | 0o100000) << 16
                    info.compress_type = zipfile.ZIP_DEFLATED
                    with open(os.path.join(stage, rel), 'rb') as f:
                        z.writestr(info, f.read())
        else:
            out = os.path.join(a.out, name + '.tar.gz')
            with tarfile.open(out, 'w:gz') as t:
                for rel in files:
                    info = t.gettarinfo(os.path.join(stage, rel), rel)
                    info.mode = mode(rel)
                    info.uid = info.gid = 0
                    info.uname = info.gname = ''
                    with open(os.path.join(stage, rel), 'rb') as f:
                        t.addfile(info, f)
        print(out)
    finally:
        shutil.rmtree(stage, ignore_errors=True)


if __name__ == '__main__':
    main()
