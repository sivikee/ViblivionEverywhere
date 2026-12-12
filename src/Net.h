// viblivion's builds from its GitHub releases (https://github.com/new-coke/viblivion): keeping the game folder on the
// latest one, and copying the game with the latest Switch build to a Switch's SD card. Downloads go through curl (or
// wget); archives open with unzip and tar. VIBLIVION_RELEASES_URL replaces the releases address (the tests point it at
// a file:// one).
#pragma once

#include "GogInstall.h"

#include <string>

namespace ve
{
    // This computer's viblivion build: "windows-x64", "macos-arm64", "linux-x86_64" or "linux-aarch64"; empty when
    // there is none.
    std::string Platform();

    // The viblivion version in akGame (written when the launcher put it there); empty when unknown.
    std::string InstalledVersion(const std::string& akGame);

    // Install to iPhone or iPad (a Mac with Xcode): downloads viblivion's latest iOS build (sivikee/viblivion's
    // releases; VIBLIVION_IOS_RELEASES_URL overrides), signs it with the player's own development profile, installs
    // it on the device connected over USB and copies akGame's game into it. Returns the version. Throws gog::Failure.
    std::string InstallToIos(const std::string& akGame, gog::Job& akJob);

    // Brings viblivion in akGame to its latest release, downloading only when that is newer than what is there.
    // Returns the version akGame has after; *apUpdated says whether it downloaded. Throws gog::Failure.
    std::string Update(const std::string& akGame, gog::Job& akJob, bool* apUpdated);

    // akCard has Nintendo/ or switch/ at its root.
    bool LooksLikeSwitchCard(const std::string& akCard);

    // Copies the game in akGame to the Switch SD card at akCard: viblivion's latest Switch build, Data, Plugins.txt and
    // Oblivion_default.ini into switch/oblivion. Data files already there with the same size are kept, so a second
    // run continues. Returns a warning when the Switch build couldn't be downloaded. Throws gog::Failure.
    std::string InstallToSwitch(const std::string& akGame, const std::string& akCard, gog::Job& akJob);
}
