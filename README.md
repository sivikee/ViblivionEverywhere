# ViblivionEverywhere

[![Download for macOS](https://img.shields.io/badge/Download-macOS_%28Apple_silicon%29-6E6E73?style=for-the-badge&logo=apple&logoColor=white)](https://github.com/sivikee/ViblivionEverywhere/releases/latest/download/ViblivionEverywhere-macos-arm64.zip)
[![Download for Linux x86_64](https://img.shields.io/badge/Download-Linux_x86__64-6E6E73?style=for-the-badge&logo=linux&logoColor=white)](https://github.com/sivikee/ViblivionEverywhere/releases/latest/download/ViblivionEverywhere-linux-x86_64.tar.gz)
[![Download for Linux ARM64](https://img.shields.io/badge/Download-Linux_ARM64-6E6E73?style=for-the-badge&logo=linux&logoColor=white)](https://github.com/sivikee/ViblivionEverywhere/releases/latest/download/ViblivionEverywhere-linux-aarch64.tar.gz)
[![Latest release](https://img.shields.io/github/v/release/sivikee/ViblivionEverywhere?style=for-the-badge&label=Latest&color=8B2A1E)](https://github.com/sivikee/ViblivionEverywhere/releases/latest)

A launcher for [viblivion](https://github.com/new-coke/viblivion), the native 64-bit port of The Elder Scrolls IV:
Oblivion, on Linux and macOS. It keeps viblivion up to date, installs the game from GOG's Windows installer and
copies it to a Nintendo Switch, in the style of the original game's launcher.

Needs the original 2006 Oblivion (Game of the Year Deluxe, GOG or Steam), not Oblivion Remastered. No game data or
game art is included.

| No game yet | Getting viblivion | Installing from GOG | Ready |
|---|---|---|---|
| ![Dialog](docs/1-dialog.png) | ![Downloading](docs/2-downloading.png) | ![Installing](docs/3-installing.png) | ![Launcher](docs/4-launcher.png) |

## Credits

- **[viblivion](https://github.com/new-coke/viblivion)** by **new-coke**: the game port this launcher runs. Each
  build it downloads is theirs, from their releases.
- **[tes4decomp-public](https://github.com/SurDno/tes4decomp-public)** by **SurDno**: the source reconstruction of
  Oblivion that viblivion is built on. All decompilation credit goes to that project.
- [Uncial Antiqua](https://github.com/google/fonts/tree/main/ofl/uncialantiqua) (SIL Open Font License) for the
  labels the original launcher has no art for, [stb_truetype](https://github.com/nothings/stb) to draw them, and
  [SDL2](https://www.libsdl.org) for the window.

The launcher credits viblivion and tes4decomp on every screen too.

## Using it

1. Download your platform's archive with the buttons above (or from
   [Releases](https://github.com/sivikee/ViblivionEverywhere/releases)) and extract it into an empty folder, or into
   the folder that holds your Oblivion Data.
2. macOS only, once: `xattr -dr com.apple.quarantine /path/to/that/folder`.
3. Run `ViblivionEverywhere` there.

Each time it starts, it checks viblivion's latest release and downloads it into that folder when it's newer than what
the folder has. Offline, it keeps the version already there. **Update viblivion** checks again on demand, with its
progress on the loading bar; the line under the menu shows the version you have.

- **Install from GOG.** GOG's installer only runs on Windows. Pick the offline installer's `setup_*.exe` (its
  `setup_*-1.bin` and `-2.bin` parts beside it) and the game unpacks into the folder, with GOG's `Plugins.txt`
  (which turns the DLCs on) and `Oblivion.ini` where viblivion reads them. Needs
  [innoextract](https://constexpr.org/innoextract/): `brew install innoextract` or `sudo apt install innoextract`.
  Files already in the folder are kept, and Cancel leaves nothing behind.
- **Install to Switch.** Pick the Switch's SD card (mounted on this computer). It downloads viblivion's latest Switch
  build to `switch/oblivion` on the card and copies Data, `Plugins.txt` and `Oblivion_default.ini` next to it. Data
  files already on the card are kept, so running it again only copies what's missing (and brings the Switch build up
  to date). Then start Oblivion from the Homebrew Menu (hold R while starting a game).
- **Play** starts viblivion's `Oblivion64` and closes the launcher.

Before the game is installed it's a small dialog with Install from GOG and Exit. Once you pick the installer, it
unpacks the original launcher's art (`OblivionLauncher.exe`) and music from it first, then becomes the launcher. The
art is always read from your own copy of the game at run time; none of it is in this repository. Without that file
(a game copied from elsewhere), the launcher draws a plain frame.

From a terminal:

```
ViblivionEverywhere --update                  bring viblivion in the game folder to its latest release
ViblivionEverywhere --install setup_*.exe     install from GOG (--force replaces files already there)
ViblivionEverywhere --check setup_*.exe       test a GOG download against its checksums
ViblivionEverywhere --to-switch /path/to/card copy the game and the latest Switch build to an SD card
--game DIR                                    the game folder, instead of the launcher's own
```

Downloads use `curl` (or `wget`); archives open with `unzip` and `tar`, which macOS and most Linux desktops have.
Linux builds need glibc 2.35 or newer (Ubuntu 22.04, Debian 12, Fedora 36) and nothing else; macOS builds need
macOS 13.3 or newer on Apple silicon (viblivion has no Intel Mac build).

## Building

CMake, Ninja, a C++17 compiler, Python 3 and SDL2's development files (`brew install cmake ninja sdl2`,
`sudo apt install clang cmake ninja-build libsdl2-dev`).

```
python3 -I tools/get_deps.py
cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=Release
ninja -C build
python3 -I tests/launcher_test.py
```

`tools/get_deps.py` fetches stb_truetype and the font, checked against pinned SHA-256 sums, into `deps/`. Release
builds put SDL2 inside the binary: `tools/get_deps.py --sdl`, `sh tools/build_sdl.sh`, then configure with
`-DVE_STATIC_SDL=ON`; `tools/package.py` makes the archives. Pushing a `v*` tag runs all of that on GitHub Actions
(`.github/workflows/release.yml`) and publishes the release.

## License

MIT for this repository's code ([LICENSE](LICENSE)). viblivion and tes4decomp-public keep their own terms (viblivion's
builds bring their licence texts in `viblivion-licenses/`). The font's, stb_truetype's and SDL2's licences ship in each
release's `licenses/` folder. The Elder Scrolls IV: Oblivion belongs to Bethesda; you need your own copy.
