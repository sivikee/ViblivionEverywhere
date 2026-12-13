#include "GogInstall.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <functional>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <thread>

#include <random>

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#else
#include <csignal>
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace gog
{
namespace
{
    // The files a playable install needs, and the Game of the Year Deluxe ones.
    const char* const kRequired[] = {"Oblivion.esm", "Oblivion - Meshes.bsa", "Oblivion - Textures - Compressed.bsa",
                                     "Oblivion - Sounds.bsa", "Oblivion - Voices1.bsa", "Oblivion - Misc.bsa"};
    const char* const kGoty[] = {"DLCShiveringIsles.esp", "Knights.esp"};
    // Top-level folders innoextract makes for Inno Setup constants other than the game's, and GOG's own.
    const char* const kNotGame[] = {"tmp", "app", "commonappdata", "userappdata", "localappdata", "userdocs", "sys",
                                    "win", "cf", "pf"};

    std::string Lower(std::string s)
    {
        std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)std::tolower(c); });
        return s;
    }

    bool EndsWithNoCase(const std::string& s, const std::string& end)
    {
        return s.size() >= end.size() && Lower(s.substr(s.size() - end.size())) == Lower(end);
    }

    std::string Home()
    {
#ifdef _WIN32
        const char* h = getenv("USERPROFILE");
#else
        const char* h = getenv("HOME");
#endif
        return h ? h : "";
    }

#ifdef _WIN32
    const char kPathSep = ';';
#else
    const char kPathSep = ':';
#endif

    // akDir/akName (akName.exe on Windows) when it is a program there.
    std::string ProgramIn(const std::string& akDir, const std::string& akName)
    {
#ifdef _WIN32
        std::error_code ec;
        for (const std::string& n : {akName + ".exe", akName})
            if (fs::is_regular_file(fs::u8path(akDir + "\\" + n), ec))
                return akDir + "\\" + n;
        return std::string();
#else
        std::string k = akDir + "/" + akName;
        return access(k.c_str(), X_OK) == 0 ? k : std::string();
#endif
    }

    std::string SearchPath(std::string akPath, const std::string& akName)
    {
        size_t i = 0;
        while (i <= akPath.size())
        {
            size_t j = akPath.find(kPathSep, i);
            if (j == std::string::npos)
                j = akPath.size();
            std::string kDir = akPath.substr(i, j - i);
            if (!kDir.empty())
                if (std::string k = ProgramIn(kDir, akName); !k.empty())
                    return k;
            i = j + 1;
        }
        return std::string();
    }

    std::string GbOf(unsigned long long n)
    {
        char ac[32];
        snprintf(ac, sizeof(ac), "%.1f GB", n / 1073741824.0);
        return ac;
    }

    // "name-<n>.bin": n, else 0.
    int PartNumber(const std::string& akFile, const std::string& akStem)
    {
        if (akFile.size() <= akStem.size() + 5 || akFile.compare(0, akStem.size() + 1, akStem + "-") ||
            !EndsWithNoCase(akFile, ".bin"))
            return 0;
        std::string kNum = akFile.substr(akStem.size() + 1, akFile.size() - akStem.size() - 5);
        if (kNum.empty() || kNum.size() > 3 || !std::all_of(kNum.begin(), kNum.end(), ::isdigit))
            return 0;
        return atoi(kNum.c_str());
    }

    unsigned long long SizeOf(const fs::path& akDir)
    {
        unsigned long long n = 0;
        std::error_code ec;
        for (fs::recursive_directory_iterator it(akDir, ec), end; !ec && it != end; it.increment(ec))
        {
            std::error_code ec2;
            if (it->is_regular_file(ec2))
                n += it->file_size(ec2);
        }
        return n;
    }

    // Runs argv, handing each output line (stdout and stderr) to akLine; returns the exit status.
    // Feeds akData's complete lines to akLine, keeping the rest in akBuf.
    void Lines(std::string& akBuf, const char* apData, size_t aiSize, const std::function<void(const std::string&)>& akLine)
    {
        akBuf.append(apData, aiSize);
        size_t i;
        while ((i = akBuf.find('\n')) != std::string::npos)
        {
            std::string kLine = akBuf.substr(0, i);
            akBuf.erase(0, i + 1);
            if (!kLine.empty() && kLine.back() == '\r')
                kLine.pop_back();
            if (!kLine.empty())
                akLine(kLine);
        }
    }

#ifdef _WIN32
    // One argument as CommandLineToArgvW reads it back.
    std::string Quote(const std::string& s)
    {
        if (!s.empty() && s.find_first_of(" \t\"") == std::string::npos)
            return s;
        std::string r = "\"";
        size_t uiSlashes = 0;
        for (char c : s)
        {
            if (c == '\\')
            {
                ++uiSlashes;
                continue;
            }
            r.append(c == '"' ? uiSlashes * 2 + 1 : uiSlashes, '\\');
            r += c;
            uiSlashes = 0;
        }
        r.append(uiSlashes * 2, '\\');
        return r + "\"";
    }

    int Run(const std::vector<std::string>& akArgs, Job& akJob, const std::function<void(const std::string&)>& akLine)
    {
        SECURITY_ATTRIBUTES kSa = {sizeof(kSa), nullptr, TRUE};
        HANDLE hRead = nullptr, hWrite = nullptr;
        if (!CreatePipe(&hRead, &hWrite, &kSa, 0))
            throw Failure("CreatePipe failed: error " + std::to_string(GetLastError()));
        SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);
        STARTUPINFOA kSi = {};
        kSi.cb = sizeof(kSi);
        kSi.dwFlags = STARTF_USESTDHANDLES;
        kSi.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
        kSi.hStdOutput = kSi.hStdError = hWrite;
        std::string kCmd;
        for (const std::string& a : akArgs)
            kCmd += (kCmd.empty() ? "" : " ") + Quote(a);
        std::vector<char> kLine(kCmd.begin(), kCmd.end());
        kLine.push_back(0);
        PROCESS_INFORMATION kPi = {};
        if (!CreateProcessA(nullptr, kLine.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &kSi, &kPi))
        {
            DWORD e = GetLastError();
            CloseHandle(hRead);
            CloseHandle(hWrite);
            throw Failure("Can't run " + akArgs[0] + ": error " + std::to_string(e));
        }
        CloseHandle(hWrite);
        CloseHandle(kPi.hThread);
        akJob.SetChild((intptr_t)kPi.hProcess);
        std::string kBuf;
        char ac[4096];
        DWORD n = 0;
        while (ReadFile(hRead, ac, sizeof(ac), &n, nullptr) && n)
            Lines(kBuf, ac, n, akLine);
        if (!kBuf.empty())
            akLine(kBuf);
        WaitForSingleObject(kPi.hProcess, INFINITE);
        DWORD uiCode = 1;
        GetExitCodeProcess(kPi.hProcess, &uiCode);
        akJob.SetChild(0);
        CloseHandle(kPi.hProcess);
        CloseHandle(hRead);
        return (int)uiCode;
    }
#else
    int Run(const std::vector<std::string>& akArgs, Job& akJob, const std::function<void(const std::string&)>& akLine)
    {
        int aiPipe[2];
        if (pipe(aiPipe))
            throw Failure(std::string("pipe: ") + strerror(errno));
        pid_t pid = fork();
        if (pid < 0)
            throw Failure(std::string("fork: ") + strerror(errno));
        if (pid == 0)
        {
            dup2(aiPipe[1], 1);
            dup2(aiPipe[1], 2);
            close(aiPipe[0]);
            close(aiPipe[1]);
            std::vector<char*> kArgv;
            for (const std::string& s : akArgs)
                kArgv.push_back(const_cast<char*>(s.c_str()));
            kArgv.push_back(nullptr);
            execv(kArgv[0], kArgv.data());
            _exit(127);
        }
        close(aiPipe[1]);
        akJob.SetChild(pid);
        std::string kBuf;
        char ac[4096];
        ssize_t n;
        while ((n = read(aiPipe[0], ac, sizeof(ac))) != 0)
        {
            if (n < 0)
            {
                if (errno == EINTR)
                    continue;
                break;
            }
            Lines(kBuf, ac, (size_t)n, akLine);
        }
        if (!kBuf.empty())
            akLine(kBuf);
        close(aiPipe[0]);
        int iStatus = 0;
        while (waitpid(pid, &iStatus, 0) < 0 && errno == EINTR)
        {
        }
        akJob.SetChild(0);
        return WIFEXITED(iStatus) ? WEXITSTATUS(iStatus) : 128 + (WIFSIGNALED(iStatus) ? WTERMSIG(iStatus) : 0);
    }
#endif

    // innoextract's file lines: ` - "Data/Oblivion.esm" [en-US] (1.2 MiB)`; --list adds the size.
    bool FileLine(const std::string& akLine, std::string& akName, unsigned long long* apSize)
    {
        if (akLine.compare(0, 4, " - \""))
            return false;
        size_t e = akLine.find('"', 4);
        if (e == std::string::npos)
            return false;
        akName = akLine.substr(4, e - 4);
        if (apSize)
        {
            *apSize = 0;
            size_t o = akLine.rfind('('), c = akLine.rfind(')');
            if (o != std::string::npos && c != std::string::npos && o > e && c > o)
            {
                double f = atof(akLine.c_str() + o + 1);
                std::string kUnit = akLine.substr(akLine.find(' ', o) + 1, c - akLine.find(' ', o) - 1);
                double fMul = kUnit == "KiB" ? 1024.0 : kUnit == "MiB" ? 1048576.0 : kUnit == "GiB" ? 1073741824.0 : 1.0;
                *apSize = (unsigned long long)std::llround(f * fMul);
            }
        }
        return true;
    }

    std::vector<std::string> Base(const std::string& akExe, const char* apMode)
    {
        return {akExe, apMode, "--gog", "--exclude-temp", "--color=0", "--progress=0"};
    }

    void RunInnoextract(std::vector<std::string> akArgs, Job& akJob,
                        const std::function<void(const std::string&)>& akFile = nullptr)
    {
        if (akJob.bCancel)
            throw Failure("Cancelled");
        std::vector<std::string> kTail;
        int iCode = Run(akArgs, akJob, [&](const std::string& s) {
            akJob.Log(s);
            kTail.push_back(s);
            if (kTail.size() > 5)
                kTail.erase(kTail.begin());
            std::string kName;
            if (akFile && FileLine(s, kName, nullptr))
                akFile(kName);
        });
        if (akJob.bCancel)
            throw Failure("Cancelled");
        if (iCode)
        {
            std::string kMsg = "innoextract failed:";
            for (const std::string& s : kTail)
                kMsg += "\n" + s;
            throw Failure(kMsg);
        }
    }

    // (name, bytes) of every file the installer holds, temporary ones left out.
    std::vector<std::pair<std::string, unsigned long long>> Listing(const std::string& akExe, const std::string& akInstaller,
                                                                    Job& akJob)
    {
        std::vector<std::pair<std::string, unsigned long long>> kFiles;
        std::vector<std::string> kArgs = Base(akExe, "--list");
        kArgs.push_back(akInstaller);
        std::string kErr;
        int iCode = Run(kArgs, akJob, [&](const std::string& s) {
            std::string kName;
            unsigned long long n;
            if (FileLine(s, kName, &n))
                kFiles.emplace_back(kName, n);
            else
                kErr = s;
        });
        if (iCode)
            throw Failure("innoextract can't read this installer:\n" + kErr);
        return kFiles;
    }

    // The shallowest folder under akTop that holds Data/Oblivion.esm.
    std::string FindGameFolder(const fs::path& akTop)
    {
        std::vector<fs::path> kLevel{akTop};
        for (int iDepth = 0; iDepth < 6 && !kLevel.empty(); ++iDepth)
        {
            std::vector<fs::path> kNext;
            for (const fs::path& d : kLevel)
            {
                if (IsGameFolder(d.string()))
                    return d.string();
                std::error_code ec;
                for (const fs::directory_entry& e : fs::directory_iterator(d, ec))
                    if (e.is_directory(ec) && !e.is_symlink(ec))
                        kNext.push_back(e.path());
            }
            kLevel.swap(kNext);
        }
        return std::string();
    }

    struct Counts
    {
        unsigned uiMoved = 0, uiKept = 0;
    };

    unsigned CountFiles(const fs::path& akDir)
    {
        unsigned n = 0;
        std::error_code ec;
        for (fs::recursive_directory_iterator it(akDir, ec), end; !ec && it != end; it.increment(ec))
            n += it->is_regular_file(ec) ? 1 : 0;
        return n;
    }

    // Moves akSrc's contents into akDst, matching names case-insensitively; keeps akDst's files unless abForce.
    void Merge(const fs::path& akSrc, const fs::path& akDst, bool abForce, Counts& akCounts, bool abTop)
    {
        fs::create_directories(akDst);
        std::vector<fs::path> kNames;
        for (const fs::directory_entry& e : fs::directory_iterator(akSrc))
            kNames.push_back(e.path());
        std::sort(kNames.begin(), kNames.end());
        for (const fs::path& s : kNames)
        {
            std::string kName = s.filename().string();
            if (abTop && (kName.compare(0, 2, "__") == 0 ||
                          std::any_of(std::begin(kNotGame), std::end(kNotGame),
                                      [&](const char* p) { return Lower(kName) == p; })))
                continue;
            std::string kExisting = Child(akDst.string(), kName);
            fs::path d = kExisting.empty() ? akDst / kName : fs::path(kExisting);
            std::error_code ec;
            bool bExists = fs::exists(d, ec);
            if (fs::is_directory(s) && !fs::is_symlink(s))
            {
                if (bExists && !fs::is_directory(d))
                    throw Failure(d.string() + " is a file, the installer has a folder there");
                if (!bExists)
                {
                    fs::rename(s, d);
                    akCounts.uiMoved += CountFiles(d);
                }
                else
                    Merge(s, d, abForce, akCounts, false);
            }
            else if (bExists && !abForce)
                ++akCounts.uiKept;
            else
            {
                if (fs::is_directory(d))
                    throw Failure(d.string() + " is a folder, the installer has a file there");
                fs::rename(s, d);
                ++akCounts.uiMoved;
            }
        }
    }

    // Where the port keeps the ini, Plugins.txt and saves for a game in akDest: SHGetFolderPathA in
    // Port/Posix/FilesPosix.cpp without the Proton case (TES4_USER_DIR, an older build's folder, else the game).
    std::string UserFolderOf(const std::string& akDest)
    {
        if (const char* p = getenv("TES4_USER_DIR"))
            if (*p)
                return p;
#ifdef __APPLE__
        std::string kLegacy = Home() + "/Library/Application Support/viblivion";
#else
        const char* x = getenv("XDG_DATA_HOME");
        std::string kLegacy = (x && *x ? std::string(x) : Home() + "/.local/share") + "/viblivion";
#endif
        std::error_code ec;
        return fs::is_directory(kLegacy, ec) ? kLegacy : akDest;
    }

    // GOG's __support/1 goes to My Games/Oblivion and __support/2 to Local/Oblivion, as its installer does on
    // Windows: Oblivion.ini, and Plugins.txt, which turns the DLCs on. Files already there stay.
    void PlaceSupport(const std::string& akSupport, const std::string& akDest, Job& akJob)
    {
        if (akSupport.empty())
            return;
        const std::string kBase = UserFolderOf(akDest);
        const std::pair<const char*, const char*> kMap[] = {{"1", "My Games/Oblivion"}, {"2", "Local/Oblivion"}};
        for (const auto& m : kMap)
        {
            std::string kSrc = Child(akSupport, m.first);
            if (kSrc.empty())
                continue;
            fs::path kTo = fs::path(kBase) / m.second;
            for (const fs::directory_entry& e : fs::directory_iterator(kSrc))
            {
                if (!e.is_regular_file())
                    continue;
                fs::create_directories(kTo);
                std::string kName = e.path().filename().string();
                if (!Child(kTo.string(), kName).empty())
                    akJob.Log("Kept your " + (kTo / kName).string());
                else
                {
                    fs::copy_file(e.path(), kTo / kName);
                    akJob.Log("Added " + (kTo / kName).string());
                }
            }
        }
    }

    void CheckGame(const std::string& akDest, Job& akJob)
    {
        std::string kData = Child(akDest, "Data");
        std::string kMissing;
        for (const char* p : kRequired)
            if (kData.empty() || Child(kData, p).empty())
                kMissing += (kMissing.empty() ? "" : ", ") + std::string(p);
        if (!kMissing.empty())
            throw Failure("The extracted game is missing " + kMissing);
        for (const char* p : kGoty)
            if (Child(kData, p).empty())
            {
                akJob.Log("Note: this is not the Game of the Year Deluxe edition (no Shivering Isles or Knights of "
                          "the Nine).");
                break;
            }
    }

}

// ---------------------------------------------------------------------------------------------------------------

WorkFolder::WorkFolder(const std::string& akParent, const char* apPrefix)
{
    std::random_device kRandom;
    std::error_code ec;
    for (int i = 0; i < 100; ++i)
    {
        char ac[16];
        snprintf(ac, sizeof(ac), "%06x", (unsigned)(kRandom() & 0xffffff));
        std::string k = akParent + "/" + apPrefix + ac;
        if (fs::create_directory(fs::u8path(k), ec))
        {
            kPath = k;
            return;
        }
        if (ec)
            break;
    }
    throw Failure("Can't write in " + akParent + (ec ? ": " + ec.message() : std::string()));
}

WorkFolder::~WorkFolder()
{
    std::error_code ec;
    fs::remove_all(fs::u8path(kPath), ec);
}

std::string FindTool(const std::string& akName)
{
    std::string kPath = getenv("PATH") ? getenv("PATH") : "";
#ifdef _WIN32
    if (const char* w = getenv("SystemRoot"))   // curl.exe and tar.exe come with Windows 10 and 11
        kPath += std::string(";") + w + "\\System32";
#else
    kPath += ":/usr/bin:/bin";
#endif
    return SearchPath(kPath, akName);
}

std::string PluginsFile(const std::string& akGame)
{
#ifdef _WIN32
    const char* p = getenv("LOCALAPPDATA");   // the Windows build reads the original game's place
    return p ? Child(Child(p, "Oblivion"), "Plugins.txt") : std::string();
#else
    return Child(Child(Child(UserFolderOf(akGame), "Local"), "Oblivion"), "Plugins.txt");
#endif
}

std::string PluginsFileToWrite(const std::string& akGame)
{
    if (std::string k = PluginsFile(akGame); !k.empty())
        return k;
#ifdef _WIN32
    const char* p = getenv("LOCALAPPDATA");
    if (!p)
        return std::string();
    std::string kBase = p;
#else
    std::string kBase = UserFolderOf(akGame);
    if (std::string k = Child(kBase, "Local"); !k.empty())
        kBase = k;
    else
        kBase += "/Local";
#endif
    std::string kDir = Child(kBase, "Oblivion");
    return (kDir.empty() ? kBase + "/Oblivion" : kDir) + "/Plugins.txt";
}

int RunTool(const std::vector<std::string>& akArgs, Job& akJob, const std::function<void(const std::string&)>& akLine)
{
    return Run(akArgs, akJob, akLine);
}

void MoveInto(const std::string& akSrc, const std::string& akDst)
{
    Counts kCounts;
    Merge(akSrc, akDst, true, kCounts, false);
}

std::string UserFolder(const std::string& akGame) { return UserFolderOf(akGame); }
std::string Gb(unsigned long long uiBytes) { return GbOf(uiBytes); }
unsigned long long FolderSize(const std::string& akDir) { return SizeOf(akDir); }

std::string Child(const std::string& akDir, const std::string& akName)
{
    std::error_code ec;
    const std::string kWant = Lower(akName);
    for (const fs::directory_entry& e : fs::directory_iterator(akDir, ec))
        if (Lower(e.path().filename().string()) == kWant)
            return e.path().string();
    return std::string();
}

bool IsGameFolder(const std::string& akDir)
{
    std::string kData = Child(akDir, "Data");
    std::error_code ec;
    return !kData.empty() && fs::is_directory(kData, ec) && !Child(kData, "Oblivion.esm").empty();
}

void Job::Log(const std::string& akLine)
{
    if (bEcho)
        printf("%s\n", akLine.c_str());
    std::lock_guard<std::mutex> l(kLock);
    kLines.push_back(akLine);
}

void Job::SetStage(const std::string& akStage)
{
    std::lock_guard<std::mutex> l(kLock);
    kStage = akStage;
}

std::string Job::Stage()
{
    std::lock_guard<std::mutex> l(kLock);
    return kStage;
}

std::vector<std::string> Job::TakeLog()
{
    std::lock_guard<std::mutex> l(kLock);
    std::vector<std::string> k;
    k.swap(kLines);
    return k;
}

void Job::Cancel()
{
    bCancel = true;
#ifdef _WIN32
    if (intptr_t h = iChild)
        TerminateProcess((HANDLE)h, 1);
#else
    if (intptr_t pid = iChild)
        kill((pid_t)pid, SIGTERM);
#endif
}

Parts FindParts(const std::string& akPath)
{
    std::error_code ec;
    fs::path p = fs::absolute(akPath, ec);
    if (EndsWithNoCase(p.string(), ".bin"))
    {
        // A part: the .exe beside it, named as the part without "-<n>.bin".
        std::string kName = p.filename().string();
        size_t d = kName.rfind('-');
        std::string kStem = d == std::string::npos ? kName : kName.substr(0, d);
        fs::path kExe;
        for (const fs::directory_entry& e : fs::directory_iterator(p.parent_path(), ec))
        {
            std::string f = e.path().filename().string();
            if (f.size() == kStem.size() + 4 && !f.compare(0, kStem.size(), kStem) && EndsWithNoCase(f, ".exe"))
                kExe = e.path();
        }
        if (kExe.empty())
            throw Failure(kName + " is one of the installer's data parts, and its setup .exe is not beside it");
        p = kExe;
    }
    if (!fs::is_regular_file(p, ec))
        throw Failure(p.string() + " does not exist");
    if (!EndsWithNoCase(p.string(), ".exe"))
        throw Failure(p.filename().string() + " is not an installer: pick the setup_*.exe from GOG");

    const std::string kStem = p.stem().string();
    std::map<int, fs::path> kParts;
    for (const fs::directory_entry& e : fs::directory_iterator(p.parent_path(), ec))
        if (int n = PartNumber(e.path().filename().string(), kStem))
            kParts[n] = e.path();
    // GOG's Oblivion installer is a small .exe and several GB of .bin parts, numbered from 1.
    if (kParts.empty())
        throw Failure("No " + kStem + "-1.bin beside " + p.filename().string() +
                      ": download every part of the offline installer from GOG and keep them in one folder");
    std::string kGaps, kEmpty;
    for (int i = 1; i <= kParts.rbegin()->first; ++i)
        if (!kParts.count(i))
            kGaps += (kGaps.empty() ? "" : ", ") + kStem + "-" + std::to_string(i) + ".bin";
    if (!kGaps.empty())
        throw Failure("Missing " + kGaps + " beside " + p.filename().string());
    Parts k;
    k.kExe = p.string();
    k.uiBytes = fs::file_size(p, ec);
    for (const auto& kv : kParts)
    {
        unsigned long long n = fs::file_size(kv.second, ec);
        if (!n)
            kEmpty += (kEmpty.empty() ? "" : ", ") + kv.second.filename().string();
        k.kBins.push_back(kv.second.string());
        k.uiBytes += n;
    }
    if (!kEmpty.empty())
        throw Failure(kEmpty + " is empty: download it again");
    return k;
}

std::string Describe(const Parts& akParts)
{
    size_t n = akParts.kBins.size();
    return std::to_string(n) + (n == 1 ? " data part" : " data parts") + " found beside it, " + GbOf(akParts.uiBytes);
}

std::string FindInnoextract()
{
    std::string kPath = getenv("PATH") ? getenv("PATH") : "";
#ifndef _WIN32
    // Where Homebrew and pip put it, which a process started from Finder or a file manager may not have on PATH.
    for (std::string kExtra : {std::string("/opt/homebrew/bin"), std::string("/usr/local/bin"), Home() + "/.local/bin"})
        kPath += ":" + kExtra;
#endif
    if (std::string k = SearchPath(kPath, "innoextract"); !k.empty())
        return k;
#if defined(_WIN32)
    throw Failure("innoextract was not found (Windows needs it only for --check: Install from GOG runs GOG's installer).");
#elif defined(__APPLE__)
    throw Failure("innoextract was not found. Install it with Homebrew: brew install innoextract");
#else
    throw Failure("innoextract was not found. Install it from your package manager, for example: "
                  "sudo apt install innoextract");
#endif
}

std::string Check(const std::string& akInstaller, Job& akJob)
{
    std::string kExe = FindInnoextract();
    Parts kParts = FindParts(akInstaller);
    akJob.Log(Describe(kParts));
    akJob.SetStage("Reading the installer...");
    auto kFiles = Listing(kExe, kParts.kExe, akJob);
    std::map<std::string, unsigned long long> kSizes(kFiles.begin(), kFiles.end());
    unsigned long long uiTotal = 1, uiDone = 0;
    for (const auto& f : kFiles)
        uiTotal += f.second;
    std::string kLast;
    std::vector<std::string> kArgs = Base(kExe, "--test");
    kArgs.push_back(kParts.kExe);
    RunInnoextract(kArgs, akJob, [&](const std::string& akName) {   // a file's line comes as it starts
        if (!kLast.empty())
            uiDone += kSizes[kLast];
        kLast = akName;
        akJob.fProgress = (float)uiDone / uiTotal;
        akJob.SetStage("Verifying... " + GbOf(uiDone) + " of " + GbOf(uiTotal));
    });
    akJob.fProgress = 1.f;
    return "Every one of its " + std::to_string(kFiles.size()) + " files matches its checksum.";
}

void ExtractLauncherFiles(const std::string& akInstaller, const std::string& akDir, Job& akJob)
{
    std::string kExe = FindInnoextract();
    Parts kParts = FindParts(akInstaller);
    std::vector<std::string> kArgs = Base(kExe, "--extract");
    for (const char* p : {"-I", "OblivionLauncher.exe", "-I", "LauncherMusic.wav", "--output-dir"})
        kArgs.push_back(p);
    kArgs.push_back(akDir);
    kArgs.push_back(kParts.kExe);
    RunInnoextract(kArgs, akJob);
}

#ifdef _WIN32
void Install(const std::string& akInstaller, const std::string& akDest, bool, Job& akJob)
{
    Parts kParts = FindParts(akInstaller);
    akJob.Log(Describe(kParts));
    std::error_code ec;
    fs::path kDest = fs::absolute(fs::u8path(akDest), ec);
    fs::create_directories(kDest, ec);
    if (ec)
        throw Failure("Can't create " + kDest.u8string() + ": " + ec.message());
    unsigned long long uiNeed = kParts.uiBytes + kParts.uiBytes / 20;
    fs::space_info kSpace = fs::space(kDest, ec);
    if (!ec && kSpace.available < uiNeed)
        throw Failure(kDest.u8string() + " has " + GbOf(kSpace.available) + " free, the game needs " + GbOf(uiNeed));
    akJob.Log("Game folder: " + kDest.u8string());
    akJob.fProgress = -1.f;
    akJob.SetStage("GOG's installer is running...");
    // GOG's own installer, silently into the folder: its window shows its progress (and its Cancel). Through the
    // shell, so its administrator prompt can appear.
    std::string kParams = Quote("/DIR=" + kDest.u8string()) + " /SILENT /SUPPRESSMSGBOXES /NORESTART /SP- /NOICONS";
    SHELLEXECUTEINFOA kSei = {};
    kSei.cbSize = sizeof(kSei);
    kSei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
    kSei.lpFile = kParts.kExe.c_str();
    kSei.lpParameters = kParams.c_str();
    kSei.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExA(&kSei) || !kSei.hProcess)
    {
        DWORD e = GetLastError();
        if (e == ERROR_CANCELLED)   // the administrator prompt was declined
            throw Failure("Cancelled");
        throw Failure("GOG's installer didn't start: error " + std::to_string(e));
    }
    akJob.SetChild((intptr_t)kSei.hProcess);
    WaitForSingleObject(kSei.hProcess, INFINITE);
    DWORD uiCode = 1;
    GetExitCodeProcess(kSei.hProcess, &uiCode);
    akJob.SetChild(0);
    CloseHandle(kSei.hProcess);
    if (akJob.bCancel || uiCode == 2 || uiCode == 5)   // Inno Setup: cancelled before or while installing
        throw Failure("Cancelled");
    if (uiCode)
        throw Failure("GOG's installer stopped with exit code " + std::to_string(uiCode) + ".");
    akJob.SetStage("Checking the game...");
    CheckGame(kDest.u8string(), akJob);
    akJob.fProgress = 1.f;
}
#else
void Install(const std::string& akInstaller, const std::string& akDest, bool abForce, Job& akJob)
{
    std::string kExe = FindInnoextract();
    Parts kParts = FindParts(akInstaller);
    akJob.Log(Describe(kParts));
    std::error_code ec;
    fs::path kDest = fs::absolute(akDest, ec);
    fs::create_directories(kDest, ec);
    if (ec)
        throw Failure("Can't create " + kDest.string() + ": " + ec.message());
    akJob.SetStage("Reading the installer...");
    akJob.fProgress = -1.f;
    unsigned long long uiNeed = 1;
    for (const auto& f : Listing(kExe, kParts.kExe, akJob))
        uiNeed += f.second;
    fs::space_info kSpace = fs::space(kDest, ec);
    if (!ec && kSpace.available < uiNeed + uiNeed / 20)
        throw Failure(kDest.string() + " has " + GbOf(kSpace.available) + " free, the game needs " +
                      GbOf(uiNeed + uiNeed / 20));
    akJob.Log("Game folder: " + kDest.string());

    // Unpack beside the destination, so moving the files into it is a rename and not a copy.
    WorkFolder kWork(kDest.string(), ".viblivion-gog-");
    std::atomic<bool> bDone{false};
    std::thread kWatch([&] {   // the installer's files are mostly stored, so the unpacked size tracks progress
        while (!bDone)
        {
            unsigned long long n = SizeOf(kWork.kPath);
            akJob.fProgress = std::min(0.99f, (float)((double)n / uiNeed));
            akJob.SetStage("Unpacking... " + GbOf(n) + " of " + GbOf(uiNeed));
            for (int i = 0; i < 4 && !bDone; ++i)
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    });
    try
    {
        std::vector<std::string> kArgs = Base(kExe, "--extract");
        kArgs.push_back("--output-dir");
        kArgs.push_back(kWork.kPath);
        kArgs.push_back(kParts.kExe);
        RunInnoextract(kArgs, akJob);
    }
    catch (...)
    {
        bDone = true;
        kWatch.join();
        throw;
    }
    bDone = true;
    kWatch.join();

    akJob.SetStage("Moving files into place...");
    akJob.fProgress = 0.995f;
    std::string kRoot = FindGameFolder(kWork.kPath);
    if (kRoot.empty())
        throw Failure("The installer holds no Data/Oblivion.esm: is it the 2006 Oblivion (not Remastered)?");
    Counts kCounts;
    Merge(kRoot, kDest, abForce, kCounts, fs::equivalent(kRoot, kWork.kPath, ec));
    akJob.Log("Placed " + std::to_string(kCounts.uiMoved) + " files" +
              (kCounts.uiKept ? ", kept " + std::to_string(kCounts.uiKept) + " already there (--force replaces them)"
                              : std::string()));
    PlaceSupport(Child(kWork.kPath, "__support"), kDest.string(), akJob);
    akJob.SetStage("Checking the game...");
    CheckGame(kDest.string(), akJob);
    akJob.fProgress = 1.f;
}
#endif
}
