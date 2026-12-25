# ViblivionEverywhere

[![Download for Windows](https://img.shields.io/badge/Download-Windows_x64-6E6E73?style=for-the-badge&logo=windows&logoColor=white)](https://github.com/sivikee/ViblivionEverywhere/releases/latest/download/ViblivionEverywhere-windows-x64.zip)
[![Download for macOS](https://img.shields.io/badge/Download-macOS_%28Apple_silicon%29-6E6E73?style=for-the-badge&logo=apple&logoColor=white)](https://github.com/sivikee/ViblivionEverywhere/releases/latest/download/ViblivionEverywhere-macos-arm64.zip)
[![Download for Linux x86_64](https://img.shields.io/badge/Download-Linux_x86__64-6E6E73?style=for-the-badge&logo=linux&logoColor=white)](https://github.com/sivikee/ViblivionEverywhere/releases/latest/download/ViblivionEverywhere-linux-x86_64.tar.gz)
[![Download for Linux ARM64](https://img.shields.io/badge/Download-Linux_ARM64-6E6E73?style=for-the-badge&logo=linux&logoColor=white)](https://github.com/sivikee/ViblivionEverywhere/releases/latest/download/ViblivionEverywhere-linux-aarch64.tar.gz)
[![Latest release](https://img.shields.io/github/v/release/sivikee/ViblivionEverywhere?style=for-the-badge&label=Latest&color=8B2A1E)](https://github.com/sivikee/ViblivionEverywhere/releases/latest)

A launcher for [viblivion](https://github.com/new-coke/viblivion), the native 64-bit port of The Elder Scrolls IV:
Oblivion, on Windows, Linux and macOS. It keeps viblivion up to date, installs the game from GOG's offline installer,
turns mods on and off, copies the game to a Nintendo Switch or puts it on an iPhone or iPad, and syncs your saves with
them and with Android over Wi-Fi, in the style of the original game's launcher.

Needs the original 2006 Oblivion (Game of the Year Deluxe, GOG or Steam), not Oblivion Remastered. No game data or
game art is included.

| No game yet | Getting viblivion | Installing from GOG | Ready | Data Files |
|---|---|---|---|---|
| ![Dialog](docs/1-dialog.png) | ![Downloading](docs/2-downloading.png) | ![Installing](docs/3-installing.png) | ![Launcher](docs/4-launcher-menu.png) | ![Data Files](docs/5-data-files.png) |

## Credits

- **[viblivion](https://github.com/new-coke/viblivion)** by **new-coke**: the game port this launcher runs. Each
  build it downloads is theirs, from their releases.
- **[tes4decomp-public](https://github.com/SurDno/tes4decomp-public)** by **SurDno**: the source reconstruction of
  Oblivion that viblivion is built on. All decompilation credit goes to that project.
- **ViblivionEverywhere** and **[viblivion-mobile](https://github.com/sivikee/viblivion-mobile)**, viblivion's iOS and Android port, by
  **sivikee**, made together with Claude.
- [Uncial Antiqua](https://github.com/google/fonts/tree/main/ofl/uncialantiqua) (SIL Open Font License) for the
  labels the original launcher has no art for, [stb_truetype](https://github.com/nothings/stb) to draw them, and
  [SDL2](https://www.libsdl.org) for the window.

The launcher credits viblivion and tes4decomp on every screen too.

## Using it

1. Download your platform's archive with the buttons above (or from
   [Releases](https://github.com/sivikee/ViblivionEverywhere/releases)) and extract it into an empty folder, or into
   the folder that holds your Oblivion Data.
2. macOS only, once: `xattr -dr com.apple.quarantine /path/to/that/folder`. Windows: the launcher isn't
   code-signed, so SmartScreen may say it protected your PC; pick More info, then Run anyway.
3. Run `ViblivionEverywhere` (`ViblivionEverywhere.exe` on Windows) there.

Each time it starts, it checks viblivion's latest release and downloads it into that folder when it's newer than what
the folder has. Offline, it keeps the version already there. **Update viblivion** checks again on demand, with its
progress on the loading bar; the line under the menu shows the version you have.

It also checks for a newer ViblivionEverywhere (from v0.1.3 on) and, when there is one, asks whether to update: the new
launcher is downloaded, put in place of this one and started.

- **Install from GOG.** Pick the offline installer's `setup_*.exe` (its `setup_*-1.bin` and `-2.bin` parts beside
  it). On Linux and macOS the game unpacks into the folder, with GOG's `Plugins.txt` (which turns the DLCs on) and
  `Oblivion.ini` where viblivion reads them. That needs [innoextract](https://constexpr.org/innoextract/):
  `brew install innoextract` or `sudo apt install innoextract`. Files already in the folder are kept, and Cancel
  leaves nothing behind. On Windows it runs GOG's own installer into the folder instead: its window shows the
  progress and has the Cancel. (The Windows install path is built and tested on GitHub Actions only so far; reports
  from a real install are welcome.) Once the game is there the button reads **Reinstall from GOG**, which replaces
  the game's files with the installer's; saves and settings stay.
- **Install to Switch.** Pick the Switch's SD card (mounted on this computer). It downloads viblivion's latest Switch
  build to `switch/oblivion` on the card and copies Data, `Plugins.txt` and `Oblivion_default.ini` next to it. Data
  files already on the card are kept, so running it again only copies what's missing (and brings the Switch build up
  to date). Then start Oblivion from the Homebrew Menu (hold R while starting a game).
- **Install to iPhone/iPad** (a Mac with [Xcode](https://apps.apple.com/app/xcode/id497799835), signed in to your
  Apple ID; the button shows only on a Mac). Connect the device with a cable and unlock it; with more than one
  connected, it asks which one. It downloads the latest iOS build of viblivion (the
  iOS port, [viblivion-mobile](https://github.com/sivikee/viblivion-mobile), published in
  [its releases](https://github.com/sivikee/viblivion-mobile/releases)), signs it with your own developer profile,
  installs it, and copies Data, `Oblivion_default.ini` and `Plugins.txt` into the app. Run it again for a new iOS
  build: with the game already on the device, it only updates the app and keeps the game files and saves there. The first time, trust your
  developer certificate on the device (Settings, General, VPN & Device Management) and turn on Developer Mode if it
  asks. On the device, touch controls show in play while no controller is connected, menus take taps, a tap skips
  a movie, and text fields bring up the keyboard. It needs a provisioning profile that covers the app's bundle ID
  (`io.github.viblivion`) on your device: with a paid developer account Xcode makes a wildcard one; with a free
  Apple ID, make an empty iOS app with that bundle ID in Xcode and run it on the device once. Apps signed with a
  free Apple ID stop opening after 7 days; install again to renew. An update also brings the load order set in Data
  Files and any new files at the top of Data (mods' .esp, .esm and .bsa) to the device.
- **Install to Android.** Connect the phone or tablet with a USB cable, unlock it, turn on USB debugging (Settings,
  About phone, tap Build number seven times; then Developer options, USB debugging) and tap Allow when it asks about
  this computer. It installs the latest Android build of
  [viblivion-mobile](https://github.com/sivikee/viblivion-mobile/releases) and copies Data, `Oblivion_default.ini` and
  `Plugins.txt` to the device (about 5.5 GB). Run it again for a new build: the game files and saves there stay, and
  only files the device lacks (new mods) and the load order are added. It needs a 64-bit device with Android 10 or
  newer. It uses `adb`, Google's tool for this. If this computer has none, the launcher downloads it into a temporary
  folder in its own folder and removes it afterwards (on arm64 Linux, install your system's `adb` package).
- **Make an iPhone/iPad .ipa** (Windows and Linux; on a Mac, Install to iPhone/iPad offers it too). Downloads the
  latest iOS build and puts this game inside the app (`Oblivion.app/Game`: Data, `Oblivion_default.ini`,
  `Plugins.txt`), written to the game folder as `Oblivion-<version>-ios.ipa` (about 5.5 GB). Sign and install it
  with a sideloading tool such as Sideloadly or AltStore: no Mac or Xcode, and nothing to copy afterwards. Saves and
  settings stay in the app's Documents folder. Needs `zip` on Linux (`sudo apt install zip`).
- **Data Files.** The plugins in Data (masters first, each kind by date, as the game loads them), with a box for
  each that says whether it loads, as in the original launcher: click one (or Enter) to turn it on or off, OK to save
  `Plugins.txt`. Install to Switch, Install to iPhone/iPad and Install to Android take the load
  order along.
- **Sync my saves.** Makes the saves the same on this computer and on the devices connected to it with Oblivion on them:
  a Switch's SD card (mounted here: in a card reader, or over USB with hekate's USB storage), Android phones and tablets
  over USB (with USB debugging on, as for Install to Android) and, on a Mac, iPhones and iPads over USB. With more than
  one connected, it asks whether to sync with one of them or all. Each save goes where it's missing; where copies differ, the newest wins (a save and its OBSE
  co-save move together). Nothing is deleted, and a save about to be replaced is first kept in the game's
  `SaveSyncBackup` folder.
- **Save sync with viblivion-mobile** (iPhone, iPad and Android), over your Wi-Fi. While the launcher is open (Play closes it), it serves this
  computer's saves on the local network. In viblivion-mobile, tap **Sync saves** in the main or pause menu: it finds the
  launcher by itself. The first time, the launcher asks whether to allow that device; check that both show the same code.
  The rules are Sync my saves': the newest copy of each save wins, nothing is deleted, and a replaced save is first kept
  in `SaveSyncBackup`. Windows asks once whether ViblivionEverywhere may use the network: allow it on private networks
  (your Wi-Fi must be set to Private there). A Linux firewall needs TCP 27416 and UDP 5353 open. The saves travel
  unencrypted, so use it on a network you trust. The allowed devices are in the game folder's `SaveSync.txt`; remove a
  line there to forget one. With `VIBLIVION_NO_SAVE_SERVER=1` in the environment the launcher doesn't serve.
- **Play** starts viblivion's `Oblivion64` and closes the launcher.

Before the game is installed it's a small dialog with Install from GOG and Exit. Once you pick the installer, it
unpacks the original launcher's art (`OblivionLauncher.exe`) and music from it first, then becomes the launcher. The
art is always read from your own copy of the game at run time; none of it is in this repository. Without that file
(a game copied from elsewhere), the launcher draws a plain frame.

From a terminal:

```
ViblivionEverywhere --update                  bring viblivion in the game folder to its latest release
ViblivionEverywhere --update-launcher         replace this launcher with its latest release
ViblivionEverywhere --install setup_*.exe     install from GOG (--force replaces files already there)
ViblivionEverywhere --check setup_*.exe       test a GOG download against its checksums
ViblivionEverywhere --to-switch /path/to/card copy the game and the latest Switch build to an SD card
ViblivionEverywhere --sync-saves [--device ID]
                                              make the saves here and on the connected devices (a Switch card,
                                              iPhones, iPads, Android) the same, or only on that one
ViblivionEverywhere --serve-saves             only the save sync for viblivion-mobile, until Ctrl+C
ViblivionEverywhere --to-ios [--device UDID]  sign and install the iOS build on the connected iPhone or iPad
                                              (the first one, without --device), and copy the game into it
                                              (macOS with Xcode)
ViblivionEverywhere --to-android [--device SERIAL]
                                              install the Android build on the connected device, and copy the
                                              game to it
ViblivionEverywhere --make-ipa [OUT.ipa]      the latest iOS build with the game inside, for a sideloading tool
--game DIR                                    the game folder, instead of the launcher's own
```

Downloads use `curl` (or `wget`); archives open with `unzip` and `tar`, which macOS and most Linux desktops have, and
which come with Windows 10 (1803) and 11. The Windows build needs 64-bit Windows 10 or 11 and nothing else. Linux
builds need glibc 2.35 or newer (Ubuntu 22.04, Debian 12, Fedora 36) and nothing else; macOS builds need
macOS 13.3 or newer on Apple silicon (viblivion has no Intel Mac build).

## Building

CMake, Ninja, a C++17 compiler, Python 3 and SDL2's development files (`brew install cmake ninja sdl2`,
`sudo apt install clang cmake ninja-build libsdl2-dev`). On Windows: Visual Studio 2022 (C++ workload), CMake and
Python, with SDL2 built in:

```
python -I tools/get_deps.py --sdl
python -I tools/build_sdl.py
cmake -G "Visual Studio 17 2022" -A x64 -B build -DVE_STATIC_SDL=ON
cmake --build build --config Release
python -I tests/launcher_test.py
```

Elsewhere:

```
python3 -I tools/get_deps.py
cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=Release
ninja -C build
python3 -I tests/launcher_test.py
```

`tools/get_deps.py` fetches stb_truetype and the font, checked against pinned SHA-256 sums, into `deps/`. Release
builds put SDL2 inside the binary: `tools/get_deps.py --sdl`, `tools/build_sdl.py`, then configure with
`-DVE_STATIC_SDL=ON`; `tools/package.py` makes the archives. Pushing a `v*` tag runs all of that on GitHub Actions
(`.github/workflows/release.yml`) and publishes the release.

## License

MIT for this repository's code ([LICENSE](LICENSE)). viblivion and tes4decomp-public keep their own terms (viblivion's
builds bring their licence texts in `viblivion-licenses/`). The font's, stb_truetype's and SDL2's licences ship in each
release's `licenses/` folder. The Elder Scrolls IV: Oblivion belongs to Bethesda; you need your own copy.
