// Installing the game from GOG's offline Oblivion installer (setup_*.exe and its setup_*-N.bin parts) with
// innoextract on Linux and macOS, where the installer won't run, and with the installer itself on Windows. No SDL here: Launcher.cpp draws it, and
// ViblivionEverywhere --install runs it from a terminal.
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

namespace gog
{
    struct Failure : std::runtime_error
    {
        using std::runtime_error::runtime_error;
    };

    // The installer's .exe and its .bin parts, in order, checked to be all there.
    struct Parts
    {
        std::string kExe;
        std::vector<std::string> kBins;
        unsigned long long uiBytes = 0;   // .exe and parts together
    };

    // From a path to the .exe or to one of its parts; throws Failure when a part is missing or empty.
    Parts FindParts(const std::string& akPath);
    std::string Describe(const Parts& akParts);

    // How a running job reports and is stopped; the worker writes, the window or terminal reads.
    class Job
    {
    public:
        std::atomic<float> fProgress{0.f};   // 0..1; negative while the length is unknown
        std::atomic<bool> bCancel{false};
        std::atomic<bool> bLong{false};      // a long step (a download, a copy) is under way: the window shows it
        bool bEcho = false;                  // also print the log (the terminal)

        void Log(const std::string& akLine);
        void SetStage(const std::string& akStage);
        std::string Stage();
        std::vector<std::string> TakeLog();   // lines since the last call
        void Cancel();
        void SetChild(intptr_t aiChild) { iChild = aiChild; }   // a pid, or a process HANDLE on Windows

    private:
        std::mutex kLock;
        std::string kStage;
        std::vector<std::string> kLines;
        std::atomic<intptr_t> iChild{0};
    };

    // innoextract on PATH or where Homebrew and pip put it; throws Failure with how to install it.
    std::string FindInnoextract();

    // Unpacks installer's game into akDest (kept files there unless abForce), with GOG's Oblivion.ini and
    // Plugins.txt where the port reads them. Throws Failure; "Cancelled" after Job::Cancel. On Windows it runs GOG's
    // own installer (silently, into akDest), which puts those two files where the Windows build reads them.
    void Install(const std::string& akInstaller, const std::string& akDest, bool abForce, Job& akJob);

    // Tests every file in the installer against its checksum without writing any; returns a summary.
    std::string Check(const std::string& akInstaller, Job& akJob);

    // Just OblivionLauncher.exe and LauncherMusic.wav, into akDir: the launcher's art before the game is in.
    void ExtractLauncherFiles(const std::string& akInstaller, const std::string& akDir, Job& akJob);

    // akDir holds Data/Oblivion.esm (names compared case-insensitively).
    bool IsGameFolder(const std::string& akDir);

    // akDir's entry named akName, compared case-insensitively; empty when there is none.
    std::string Child(const std::string& akDir, const std::string& akName);

    // --- Shared with the updater and the Switch copy (Net.cpp) ---

    // A program on PATH (or /usr/bin, /bin); empty when there is none.
    std::string FindTool(const std::string& akName);
    // Runs akArgs[0] (a full path) with its output a line at a time to akLine; Job::Cancel stops it. Its exit code.
    int RunTool(const std::vector<std::string>& akArgs, Job& akJob, const std::function<void(const std::string&)>& akLine);
    // Moves akSrc's contents into akDst (one file system), replacing files there; names matched case-insensitively.
    void MoveInto(const std::string& akSrc, const std::string& akDst);
    // Where the port keeps the ini, Plugins.txt and saves for the game in akGame.
    std::string UserFolder(const std::string& akGame);
    // The game's Plugins.txt (its load order), where the port reads it; empty when there is none.
    std::string PluginsFile(const std::string& akGame);
    // Where the game's Plugins.txt is, or goes when there is none yet (Data Files writes it); empty when unknown.
    std::string PluginsFileToWrite(const std::string& akGame);
    std::string Gb(unsigned long long uiBytes);
    unsigned long long FolderSize(const std::string& akDir);

    // A fresh hidden folder in akParent (akPrefix + random), removed with everything in it when this goes.
    struct WorkFolder
    {
        std::string kPath;
        WorkFolder(const std::string& akParent, const char* apPrefix);
        ~WorkFolder();
        WorkFolder(const WorkFolder&) = delete;
        WorkFolder& operator=(const WorkFolder&) = delete;
    };
}
