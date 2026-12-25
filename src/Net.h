// viblivion's builds from its GitHub releases (https://github.com/new-coke/viblivion): keeping the game folder on the
// latest one, and copying the game with the latest Switch build to a Switch's SD card. Downloads go through curl (or
// wget); archives open with unzip and tar. VIBLIVION_RELEASES_URL replaces the releases address (the tests point it at
// a file:// one).
#pragma once

#include "GogInstall.h"

#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace ve
{
    // This computer's viblivion build: "windows-x64", "macos-arm64", "linux-x86_64" or "linux-aarch64"; empty when
    // there is none.
    std::string Platform();

    // The viblivion version in akGame (written when the launcher put it there); empty when unknown.
    std::string InstalledVersion(const std::string& akGame);

    // Install to iPhone or iPad (a Mac with Xcode): downloads viblivion's latest iOS build (sivikee/viblivion-mobile's
    // releases; VIBLIVION_IOS_RELEASES_URL overrides), signs it with the player's own development profile, installs
    // it on the device connected over USB (akDevice's UDID; empty: the first one) and copies akGame's game into it,
    // unless the game is there already from an earlier install (an update: *apKeptGame). Returns the version.
    // Throws gog::Failure.
    std::string InstallToIos(const std::string& akGame, gog::Job& akJob, const std::string& akDevice = std::string(),
                             bool* apKeptGame = nullptr);
    // The iPhones and iPads connected over USB and paired with this Mac, as UDID and name; empty elsewhere.
    std::vector<std::pair<std::string, std::string>> IosDevices(gog::Job& akJob);

    // Install to Android (any computer, over USB with adb): installs viblivion's latest Android build (the newest
    // release of sivikee/viblivion-mobile with an .apk; VIBLIVION_ANDROID_RELEASES_URL overrides) and copies akGame's
    // game into its folder. With the game there already (*apKeptGame) only files the device lacks are added. adb is the
    // computer's own, or else Google's, downloaded to a temporary folder in akGame and removed at the end. akDevice: a
    // serial; empty: the only device connected.
    // Returns the version. Throws gog::Failure.
    std::string InstallToAndroid(const std::string& akGame, gog::Job& akJob, const std::string& akDevice = std::string(),
                                 bool* apKeptGame = nullptr);
    // The Android devices connected and allowed, as serial and model; empty when this computer has no adb.
    std::vector<std::pair<std::string, std::string>> AndroidDevices(gog::Job& akJob);

    // Make an iPhone/iPad .ipa (any computer): viblivion's latest iOS build with akGame's game inside the app
    // (Data, Oblivion_default.ini and Plugins.txt in Oblivion.app/Game), for any sideloading tool to sign and install.
    // Written to akOut, or to akGame/Oblivion-<version>-ios.ipa when akOut is empty. Returns the file. Throws
    // gog::Failure.
    std::string MakeIosIpa(const std::string& akGame, const std::string& akOut, gog::Job& akJob);

    // Data Files: the plugins in akGame/Data (.esm masters first, then .esp, each by date, as the game loads them) and
    // whether Plugins.txt turns each on.
    struct Plugin
    {
        std::string kName;
        bool bMaster = false, bActive = false;
    };
    std::vector<Plugin> ListPlugins(const std::string& akGame);
    // Writes Plugins.txt with the active ones of akPlugins, in that order. Throws gog::Failure.
    void SavePlugins(const std::string& akGame, const std::vector<Plugin>& akPlugins);
    // akText with every line ending in \n alone: the game outside Windows reads a \r left on as part of the name.
    std::string UnixLines(const std::string& akText);

    // Where Sync my saves can go: the connected Switch SD cards (mounted drives with switch/oblivion), iPhones and
    // iPads (macOS with Xcode) and Android devices (adb: the computer's own, or else Google's, kept in a temporary
    // folder in akGame while the result lives). Each device: an ID and a name. kNotes: what was left out, and why.
    struct AdbHome;
    struct SyncDevices
    {
        std::vector<std::pair<std::string, std::string>> kDevices;
        std::vector<std::string> kNotes;
        std::shared_ptr<AdbHome> pAdb;
    };
    // Throws gog::Failure when there's none.
    SyncDevices FindSyncDevices(const std::string& akGame, gog::Job& akJob);

    // Sync my saves: the game's saves here and on akDevices, or only on the one named akOnly (its ID, or that without
    // the "android:" or so before it), made the same both ways. Each save goes where it is
    // missing; where copies differ the newest wins, a save with its OBSE co-save as one. Nothing is deleted, and a
    // save about to be replaced is first kept in <user folder>/SaveSyncBackup. Returns what it did, for the player.
    std::string SyncSaves(const std::string& akGame, const SyncDevices& akDevices, const std::string& akOnly,
                          gog::Job& akJob);
    // Where this computer's install keeps its saves.
    std::string LocalSavesFolder(const std::string& akGame);
    // Held while files in that folder are replaced: by Sync my saves, and by the save server (SaveServer.h).
    std::timed_mutex& SavesLock();

    // Brings viblivion in akGame to its latest release, downloading only when that is newer than what is there.
    // Returns the version akGame has after; *apUpdated says whether it downloaded. Throws gog::Failure.
    std::string Update(const std::string& akGame, gog::Job& akJob, bool* apUpdated);

    // The launcher's own updates, from its GitHub releases (sivikee/ViblivionEverywhere; VE_LAUNCHER_RELEASES_URL
    // replaces the address). This build's version: the release tag it was built for, "dev" for a build of one's own.
    const char* LauncherVersion();
    // akTag is a newer release than akThan; false when either isn't a release tag ("dev").
    bool IsNewerLauncher(const std::string& akTag, const std::string& akThan);
    // The latest release's tag. Throws gog::Failure.
    std::string LatestLauncher(gog::Job& akJob);
    // The running launcher's own file; empty when unknown.
    std::string LauncherPath();
    // Downloads the latest release for this computer and puts its launcher in akExe's place (Windows: the running one
    // moves aside to akExe.old, which CleanUpLauncherUpdate removes on the next start). Returns its tag. Throws
    // gog::Failure.
    std::string UpdateLauncher(const std::string& akExe, gog::Job& akJob);
    void CleanUpLauncherUpdate(const std::string& akExe);

    // akCard has Nintendo/ or switch/ at its root.
    bool LooksLikeSwitchCard(const std::string& akCard);

    // Copies the game in akGame to the Switch SD card at akCard: viblivion's latest Switch build, Data, Plugins.txt and
    // Oblivion_default.ini into switch/oblivion. Data files already there with the same size are kept, so a second
    // run continues. Returns a warning when the Switch build couldn't be downloaded. Throws gog::Failure.
    std::string InstallToSwitch(const std::string& akGame, const std::string& akCard, gog::Job& akJob);
}
