#include "Net.h"

#include <algorithm>
#include <ctime>
#include <set>
#include <map>
#include <memory>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <thread>
#include <vector>

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shlobj.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

#ifndef VE_VERSION
#define VE_VERSION "dev"
#endif

namespace fs = std::filesystem;
using gog::Failure;

namespace ve
{
namespace
{
    const char kReleases[] = "https://api.github.com/repos/new-coke/viblivion/releases/latest";
    // viblivion has no iOS release of its own yet: the fork that carries the iOS port publishes it.
    const char kIosReleases[] = "https://api.github.com/repos/sivikee/viblivion-mobile/releases/latest";
    const char kAndroidReleases[] = "https://api.github.com/repos/sivikee/viblivion-mobile/releases?per_page=50";
    // The launcher's own releases (VE_LAUNCHER_RELEASES_URL replaces it: the tests).
    const char kLauncherReleases[] = "https://api.github.com/repos/sivikee/ViblivionEverywhere/releases/latest";
    const char kVersionFile[] = ".viblivion-version";
#ifdef _WIN32
    const char kGameBinary[] = "Oblivion64.exe";
#else
    const char kGameBinary[] = "Oblivion64";
#endif

    struct Release
    {
        std::string kTag, kName, kUrl;
        unsigned long long uiSize = 0;
    };

    std::string Mb(unsigned long long n)
    {
        char ac[32];
        snprintf(ac, sizeof(ac), "%.1f MB", n / 1048576.0);
        return ac;
    }

    std::string TempDir()
    {
#ifdef _WIN32
        const char* p = getenv("TEMP");
        std::string k = p && *p ? p : ".";
#else
        const char* p = getenv("TMPDIR");
        std::string k = p && *p ? p : "/tmp";
#endif
        while (k.size() > 1 && k.back() == '/')
            k.pop_back();
        return k;
    }

    std::string ReadFile(const std::string& akPath)
    {
        std::ifstream f(fs::u8path(akPath), std::ios::binary);
        std::stringstream s;
        s << f.rdbuf();
        return s.str();
    }

    // The JSON string after "akKey": at or after aiFrom; empty when there is none. Enough for GitHub's answer.
    std::string StringAfter(const std::string& akJson, const std::string& akKey, size_t aiFrom, size_t* apAt = nullptr)
    {
        size_t i = akJson.find("\"" + akKey + "\"", aiFrom);
        if (i == std::string::npos)
            return std::string();
        i = akJson.find(':', i);
        i = i == std::string::npos ? i : akJson.find('"', i);
        if (i == std::string::npos)
            return std::string();
        std::string k;
        for (++i; i < akJson.size() && akJson[i] != '"'; ++i)
        {
            if (akJson[i] == '\\' && i + 1 < akJson.size())
                ++i;
            k += akJson[i];
        }
        if (apAt)
            *apAt = i;
        return k;
    }

    // Downloads akUrl to akOut with curl, or wget; Job::Cancel stops it.
    void Fetch(const std::string& akUrl, const std::string& akOut, gog::Job& akJob)
    {
        std::vector<std::string> kArgs;
        if (std::string k = gog::FindTool("curl"); !k.empty())
            kArgs = {k, "-fL", "--silent", "--show-error", "--retry", "2", "--connect-timeout", "15", "-o", akOut, akUrl};
        else if (std::string w = gog::FindTool("wget"); !w.empty())
            kArgs = {w, "-q", "-O", akOut, akUrl};
        else
            throw Failure("Neither curl nor wget is installed, and one is needed to download viblivion.");
        std::string kLast;
        int iCode = gog::RunTool(kArgs, akJob, [&](const std::string& s) { kLast = s; });
        if (akJob.bCancel)
            throw Failure("Cancelled");
        if (iCode)
            throw Failure("Download failed" + (kLast.empty() ? std::string() : ": " + kLast));
    }

    // viblivion's latest release and its asset whose name ends in akSuffix.
    // apUrl: another repository's latest release (the iOS builds').
    Release Latest(const std::string& akSuffix, gog::Job& akJob, const char* apUrl = nullptr)
    {
        const char* pUrl = getenv("VIBLIVION_RELEASES_URL");
        if (apUrl)
            pUrl = apUrl;
        gog::WorkFolder kWork(TempDir(), "viblivion-api-");
        std::string kFile = kWork.kPath + "/latest.json";
        Fetch(pUrl && *pUrl ? pUrl : kReleases, kFile, akJob);
        std::string kJson = ReadFile(kFile);
        Release r;
        r.kTag = StringAfter(kJson, "tag_name", 0);
        if (r.kTag.empty())
            throw Failure("GitHub's answer names no viblivion release.");
        size_t at = 0, prev = 0;
        for (;;)
        {
            size_t i = kJson.find("\"browser_download_url\"", at);
            if (i == std::string::npos)
                break;
            std::string kUrl = StringAfter(kJson, "browser_download_url", i, &at);
            std::string kName = kUrl.substr(kUrl.find_last_of('/') + 1);
            if (kName.size() >= akSuffix.size() && kName.compare(kName.size() - akSuffix.size(), akSuffix.size(), akSuffix) == 0)
            {
                // The asset's size comes before its address in the same object.
                size_t s = kJson.rfind("\"size\"", i);
                if (s != std::string::npos && s > prev)
                    r.uiSize = strtoull(kJson.c_str() + kJson.find(':', s) + 1, nullptr, 10);
                r.kUrl = kUrl;
                r.kName = kName;
                return r;
            }
            prev = i;
        }
        throw Failure("viblivion " + r.kTag + " has no " + akSuffix.substr(1) + " build.");
    }

    // Downloads r to akOut, with its progress on the job.
    void Download(const Release& r, const std::string& akWhat, const std::string& akOut, gog::Job& akJob)
    {
        akJob.bLong = true;
        std::atomic<bool> bDone{false};
        std::thread kWatch([&] {
            while (!bDone)
            {
                std::error_code ec;
                unsigned long long n = fs::file_size(fs::u8path(akOut), ec);
                if (ec)
                    n = 0;
                akJob.fProgress = r.uiSize ? std::min(1.f, (float)((double)n / r.uiSize)) : -1.f;
                akJob.SetStage("Downloading " + akWhat + " " + r.kTag + "... " + Mb(n) +
                               (r.uiSize ? " of " + Mb(r.uiSize) : std::string()));
                for (int i = 0; i < 2 && !bDone; ++i)
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
        });
        try
        {
            Fetch(r.kUrl, akOut, akJob);
        }
        catch (...)
        {
            bDone = true;
            kWatch.join();
            throw;
        }
        bDone = true;
        kWatch.join();
    }

    // Opens a .zip (unzip, else Python's zipfile) or .tar.gz (tar) into akDir.
    void Extract(const std::string& akArchive, const std::string& akDir, gog::Job& akJob)
    {
        std::vector<std::string> kArgs;
        bool bZip = akArchive.size() > 4 && akArchive.compare(akArchive.size() - 4, 4, ".zip") == 0;
#ifdef _WIN32
        kArgs = {gog::FindTool("tar"), "-xf", akArchive, "-C", akDir};   // Windows' bsdtar opens zips too
        bZip = false;
        if (false)
#else
        if (!bZip)
#endif
            kArgs = {gog::FindTool("tar"), "-xzf", akArchive, "-C", akDir};
        else if (std::string u = gog::FindTool("unzip"); !u.empty())
            kArgs = {u, "-q", "-o", akArchive, "-d", akDir};
        else if (std::string py = gog::FindTool("python3"); !py.empty())
            kArgs = {py, "-I", "-m", "zipfile", "-e", akArchive, akDir};
        if (kArgs.empty() || kArgs[0].empty())
            throw Failure(std::string("Opening the download needs ") + (bZip ? "unzip" : "tar") + ", which isn't installed.");
        akJob.fProgress = -1.f;
        std::string kLast;
        int iCode = gog::RunTool(kArgs, akJob, [&](const std::string& s) { kLast = s; });
        if (akJob.bCancel)
            throw Failure("Cancelled");
        if (iCode)
            throw Failure("Can't open the download" + (kLast.empty() ? std::string() : ": " + kLast));
    }

    void WriteVersion(const std::string& akDir, const std::string& akTag)
    {
        std::ofstream(fs::u8path(akDir + "/" + kVersionFile)) << akTag << "\n";
    }

    // Copies a file through akDst + ".part", so a stopped copy never leaves a short file under the real name.
    void CopyFile(const std::string& akSrc, const std::string& akDst, gog::Job& akJob,
                  const std::function<void(unsigned long long)>& akBytes)
    {
        fs::path kPart = fs::u8path(akDst + ".part");
        std::error_code ec;
        {
            std::ifstream in(fs::u8path(akSrc), std::ios::binary);
            if (!in)
                throw Failure("Can't read " + akSrc);
            std::ofstream out(kPart, std::ios::binary | std::ios::trunc);
            if (!out)
                throw Failure("Can't write " + kPart.u8string());
            std::vector<char> kBuf(4 << 20);
            std::string kError;
            while (in)
            {
                if (akJob.bCancel)
                {
                    kError = "Cancelled";
                    break;
                }
                in.read(kBuf.data(), (std::streamsize)kBuf.size());
                std::streamsize n = in.gcount();
                if (n <= 0)
                    break;
                if (!out.write(kBuf.data(), n))
                {
                    kError = "Can't write " + akDst + " (is the card full?)";
                    break;
                }
                if (akBytes)
                    akBytes((unsigned long long)n);
            }
            if (kError.empty() && in.bad())
                kError = "Can't read " + akSrc;
            out.close();
            if (kError.empty() && !out)
                kError = "Can't write " + akDst + " (is the card full?)";
            if (!kError.empty())
            {
                out.close();
                fs::remove(kPart, ec);
                throw Failure(kError);
            }
        }
        fs::remove(fs::u8path(akDst), ec);   // Windows won't rename over a file
        fs::rename(kPart, fs::u8path(akDst), ec);
        if (ec)
            throw Failure("Can't write " + akDst + ": " + ec.message());
    }

    // Every regular file under akDir, as (path relative to akDir, bytes).
    std::vector<std::pair<fs::path, unsigned long long>> Files(const std::string& akDir)
    {
        std::vector<std::pair<fs::path, unsigned long long>> k;
        std::error_code ec;
        fs::path kDir = fs::u8path(akDir);
        for (fs::recursive_directory_iterator it(kDir, ec), end; !ec && it != end; it.increment(ec))
            if (it->is_regular_file(ec))
                k.emplace_back(fs::relative(it->path(), kDir, ec), it->file_size(ec));
        std::sort(k.begin(), k.end());
        return k;
    }
}

std::string Platform()
{
#if defined(_WIN32) && (defined(_M_X64) || defined(__x86_64__))
    return "windows-x64";
#elif defined(__APPLE__) && defined(__aarch64__)
    return "macos-arm64";
#elif defined(__linux__) && defined(__x86_64__)
    return "linux-x86_64";
#elif defined(__linux__) && defined(__aarch64__)
    return "linux-aarch64";
#else
    return std::string();
#endif
}

std::string InstalledVersion(const std::string& akGame)
{
    std::string k = ReadFile(akGame + "/" + kVersionFile);
    while (!k.empty() && isspace((unsigned char)k.back()))
        k.pop_back();
    return k;
}

std::string Update(const std::string& akGame, gog::Job& akJob, bool* apUpdated)
{
    *apUpdated = false;
    std::string kPlatform = Platform();
    if (kPlatform.empty())
        throw Failure("viblivion has no build for this computer: it needs 64-bit Windows or Linux, or an Apple silicon Mac.");
    akJob.fProgress = -1.f;
    akJob.SetStage("Checking for the latest viblivion...");
    Release r = Latest("-" + kPlatform + (kPlatform.compare(0, 5, "linux") == 0 ? ".tar.gz" : ".zip"), akJob);
    std::error_code ec;
    if (fs::is_regular_file(fs::u8path(akGame + "/" + kGameBinary), ec) && InstalledVersion(akGame) == r.kTag)
        return r.kTag;
    akJob.Log("Downloading viblivion " + r.kTag + " (" + r.kName + ")");
    // Inside the game folder, so moving the files into place is a rename.
    gog::WorkFolder kWork(akGame, ".viblivion-update-");
    std::string kArchive = kWork.kPath + "/" + r.kName, kOpen = kWork.kPath + "/files";
    Download(r, "viblivion", kArchive, akJob);
    akJob.SetStage("Unpacking viblivion " + r.kTag + "...");
    fs::create_directories(fs::u8path(kOpen));
    Extract(kArchive, kOpen, akJob);
    if (gog::Child(kOpen, kGameBinary).empty())
        throw Failure("The viblivion download " + r.kName + " has no " + kGameBinary + ".");
    gog::MoveInto(kOpen, akGame);
#ifndef _WIN32
    chmod((akGame + "/" + kGameBinary).c_str(), 0755);
#endif
    WriteVersion(akGame, r.kTag);
    akJob.fProgress = 1.f;
    akJob.Log("viblivion " + r.kTag + " is in " + akGame);
    *apUpdated = true;
    return r.kTag;
}

const char* LauncherVersion() { return VE_VERSION; }

namespace
{
    // "v1.2.3" as numbers; empty when it isn't a release tag (a build of one's own: "dev", "dev-<commit>").
    std::vector<unsigned long> TagNumbers(const std::string& akTag)
    {
        std::vector<unsigned long> kOut;
        if (akTag.size() < 2 || akTag[0] != 'v' || !isdigit((unsigned char)akTag[1]))
            return kOut;
        const char* p = akTag.c_str() + 1;
        for (;;)
        {
            char* pEnd = nullptr;
            kOut.push_back(strtoul(p, &pEnd, 10));
            if (*pEnd != '.' || !isdigit((unsigned char)pEnd[1]))
                break;
            p = pEnd + 1;
        }
        return kOut;
    }

    std::string LauncherAsset()
    {
        std::string kPlatform = Platform();
        if (kPlatform.empty())
            throw Failure("ViblivionEverywhere has no build for this computer.");
        return "-" + kPlatform + (kPlatform.compare(0, 5, "linux") == 0 ? ".tar.gz" : ".zip");
    }

    const char* LauncherReleasesUrl()
    {
        const char* p = getenv("VE_LAUNCHER_RELEASES_URL");
        return p && *p ? p : kLauncherReleases;
    }

#ifdef _WIN32
    const char kLauncherExe[] = "ViblivionEverywhere.exe";
#else
    const char kLauncherExe[] = "ViblivionEverywhere";
#endif
}

bool IsNewerLauncher(const std::string& akTag, const std::string& akThan)
{
    std::vector<unsigned long> a = TagNumbers(akTag), b = TagNumbers(akThan);
    return !a.empty() && !b.empty() && a > b;
}

std::string LatestLauncher(gog::Job& akJob)
{
    return Latest(LauncherAsset(), akJob, LauncherReleasesUrl()).kTag;
}

std::string LauncherPath()
{
#ifdef _WIN32
    std::wstring k(32768, L'\0');
    DWORD n = GetModuleFileNameW(nullptr, &k[0], (DWORD)k.size());
    k.resize(n);
    return fs::path(k).u8string();
#elif defined(__APPLE__)
    uint32_t n = 0;
    _NSGetExecutablePath(nullptr, &n);
    std::string k(n, '\0');
    if (_NSGetExecutablePath(&k[0], &n) != 0)
        return std::string();
    k.resize(strlen(k.c_str()));
    std::error_code ec;
    fs::path p = fs::canonical(fs::u8path(k), ec);
    return ec ? k : p.u8string();
#else
    std::error_code ec;
    fs::path p = fs::read_symlink("/proc/self/exe", ec);
    return ec ? std::string() : p.u8string();
#endif
}

void CleanUpLauncherUpdate(const std::string& akExe)
{
    std::error_code ec;
    fs::remove(fs::u8path(akExe + ".old"), ec);   // Windows: the launcher an update replaced
}

std::string UpdateLauncher(const std::string& akExe, gog::Job& akJob)
{
    if (akExe.empty())
        throw Failure("Can't tell where ViblivionEverywhere is, so it can't replace itself.");
    akJob.fProgress = -1.f;
    akJob.SetStage("Checking for the latest ViblivionEverywhere...");
    Release r = Latest(LauncherAsset(), akJob, LauncherReleasesUrl());
    fs::path kExe = fs::u8path(akExe);
    // Beside the launcher, so putting the new one in place is a rename.
    gog::WorkFolder kWork(kExe.parent_path().u8string(), ".ve-launcher-update-");
    std::string kArchive = kWork.kPath + "/" + r.kName, kOpen = kWork.kPath + "/files";
    Download(r, "ViblivionEverywhere", kArchive, akJob);
    akJob.SetStage("Unpacking ViblivionEverywhere " + r.kTag + "...");
    fs::create_directories(fs::u8path(kOpen));
    Extract(kArchive, kOpen, akJob);
    std::string kNew = gog::Child(kOpen, kLauncherExe);
    if (kNew.empty())
        throw Failure("The download " + r.kName + " has no " + kLauncherExe + ".");
    akJob.SetStage("Putting ViblivionEverywhere " + r.kTag + " in place...");
    std::error_code ec;
#ifdef _WIN32
    // A running .exe can't be replaced, but it can be renamed: the old one goes aside until the next start.
    fs::path kOld = fs::u8path(akExe + ".old");
    fs::remove(kOld, ec);
    fs::rename(kExe, kOld, ec);
    if (ec)
        throw Failure("Can't replace " + akExe + ": " + ec.message());
    fs::rename(fs::u8path(kNew), kExe, ec);
    if (ec)
    {
        std::error_code ec2;
        fs::rename(kOld, kExe, ec2);
        throw Failure("Can't replace " + akExe + ": " + ec.message());
    }
#else
    chmod(kNew.c_str(), 0755);
    fs::rename(fs::u8path(kNew), kExe, ec);   // the running launcher keeps its old file until it exits
    if (ec)
        throw Failure("Can't replace " + akExe + ": " + ec.message());
#endif
    akJob.fProgress = 1.f;
    akJob.Log("ViblivionEverywhere " + r.kTag + " is in " + akExe);
    return r.kTag;
}

bool LooksLikeSwitchCard(const std::string& akCard)
{
    return !gog::Child(akCard, "Nintendo").empty() || !gog::Child(akCard, "switch").empty();
}

std::string InstallToSwitch(const std::string& akGame, const std::string& akCard, gog::Job& akJob)
{
    if (!gog::IsGameFolder(akGame))
        throw Failure("There's no game in " + akGame + " to copy: install it first.");
    std::error_code ec;
    fs::path kCard = fs::absolute(fs::u8path(akCard), ec);
    if (!fs::is_directory(kCard, ec))
        throw Failure(kCard.u8string() + " isn't a folder.");
#ifndef _WIN32
    if (access(kCard.c_str(), W_OK) != 0)
        throw Failure("Can't write to " + kCard.string() + ": " + strerror(errno));
#endif
    std::string kSwitch = gog::Child(kCard.u8string(), "switch");
    fs::path kHome = (kSwitch.empty() ? kCard / "switch" : fs::path(kSwitch)) / "oblivion";
    if (std::string k = gog::Child(kHome.parent_path().string(), "oblivion"); !k.empty())
        kHome = k;
    fs::create_directories(kHome, ec);
    if (ec)
        throw Failure("Can't create " + kHome.string() + ": " + ec.message());
    akJob.Log("Switch folder: " + kHome.string());

    // 1. viblivion for Switch, when the card hasn't the latest.
    std::string kWarning;
    akJob.fProgress = -1.f;
    akJob.SetStage("Checking for the latest viblivion for Switch...");
    bool bHasBuild = !gog::Child(kHome.string(), "Oblivion.nro").empty();
    std::string kCardVersion = InstalledVersion(kHome.string());
    try
    {
        Release r = Latest("-switch.zip", akJob);
        if (!bHasBuild || kCardVersion != r.kTag)
        {
            gog::WorkFolder kWork(TempDir(), "viblivion-switch-");
            std::string kArchive = kWork.kPath + "/" + r.kName, kOpen = kWork.kPath + "/files";
            Download(r, "viblivion for Switch", kArchive, akJob);
            akJob.SetStage("Unpacking viblivion for Switch " + r.kTag + "...");
            fs::create_directories(fs::u8path(kOpen));
            Extract(kArchive, kOpen, akJob);
            std::string kFrom = gog::Child(gog::Child(kOpen, "switch"), "oblivion");
            if (kFrom.empty() || gog::Child(kFrom, "Oblivion.nro").empty())
                throw Failure("the download " + r.kName + " has no switch/oblivion/Oblivion.nro");
            akJob.SetStage("Copying viblivion for Switch " + r.kTag + " to the card...");
            for (const auto& f : Files(kFrom))
            {
                fs::create_directories((kHome / f.first).parent_path(), ec);
                CopyFile((fs::path(kFrom) / f.first).string(), (kHome / f.first).string(), akJob, nullptr);
            }
            WriteVersion(kHome.string(), r.kTag);
            akJob.Log("viblivion for Switch " + r.kTag + " is on the card");
        }
        else
            akJob.Log("The card already has viblivion for Switch " + r.kTag);
    }
    catch (const Failure& e)
    {
        if (akJob.bCancel)
            throw Failure("Cancelled");
        kWarning = bHasBuild ? std::string("Couldn't check for a newer viblivion for Switch (") + e.what() +
                                   "), so the card keeps the one it has."
                             : std::string("Couldn't download viblivion for Switch (") + e.what() +
                                   "). Extract viblivion-...-switch.zip from github.com/new-coke/viblivion/releases "
                                   "to the card's root.";
        akJob.Log(kWarning);
    }

    // 2. Data: what isn't on the card at the same size.
    std::string kData = gog::Child(akGame, "Data");
    fs::path kCardData = kHome / "Data";
    if (std::string k = gog::Child(kHome.string(), "Data"); !k.empty())
        kCardData = k;
    std::vector<std::pair<fs::path, unsigned long long>> kCopy;
    unsigned long long uiNeed = 0, uiKept = 0;
    for (const auto& f : Files(kData))
    {
        fs::path d = kCardData / f.first;
        if (fs::is_regular_file(d, ec) && fs::file_size(d, ec) == f.second)
            ++uiKept;
        else
        {
            kCopy.push_back(f);
            uiNeed += f.second;
        }
    }
    fs::space_info kSpace = fs::space(kCard, ec);
    if (!ec && kSpace.available < uiNeed + (64ull << 20))
        throw Failure("The card has " + gog::Gb(kSpace.available) + " free, the game needs " +
                      gog::Gb(uiNeed + (64ull << 20)) + " more.");
    akJob.bLong = true;
    unsigned long long uiDone = 0;
    for (const auto& f : kCopy)
    {
        fs::path d = kCardData / f.first;
        fs::create_directories(d.parent_path(), ec);
        CopyFile((fs::path(kData) / f.first).string(), d.string(), akJob, [&](unsigned long long n) {
            uiDone += n;
            akJob.fProgress = uiNeed ? std::min(0.99f, (float)((double)uiDone / uiNeed)) : 0.99f;
            akJob.SetStage("Copying Data... " + gog::Gb(uiDone) + " of " + gog::Gb(uiNeed));
        });
    }

    // 3. The load order (turns the DLCs on, and the mods Data Files turned on), with \n line ends, and the default
    // ini the Switch build starts its own from.
    std::string kPlugins = gog::PluginsFile(akGame);
    if (!kPlugins.empty())
    {
        std::string kTo = gog::Child(kHome.string(), "Plugins.txt");
        std::ofstream(fs::u8path(kTo.empty() ? (kHome / "Plugins.txt").u8string() : kTo), std::ios::binary)
            << UnixLines(ReadFile(kPlugins));
    }
    std::string kDefault = gog::Child(akGame, "Oblivion_default.ini");
    if (!kDefault.empty() && gog::Child(kHome.string(), "Oblivion_default.ini").empty())
        CopyFile(kDefault, (kHome / "Oblivion_default.ini").string(), akJob, nullptr);

    akJob.SetStage("Finishing writing to the card...");
#ifndef _WIN32
    sync();   // on Windows, ejecting the card finishes the writing
#endif
    akJob.fProgress = 1.f;
    akJob.Log("Copied " + std::to_string(kCopy.size()) + " Data files (" + gog::Gb(uiNeed) + ")" +
              (uiKept ? ", kept " + std::to_string(uiKept) + " already on the card" : std::string()));
    return kWarning;
}

namespace
{
    std::string LowerCase(std::string k)
    {
        std::transform(k.begin(), k.end(), k.begin(), [](unsigned char c) { return (char)std::tolower(c); });
        return k;
    }

    bool EndsWith(const std::string& akLower, const char* apEnd)
    {
        size_t n = strlen(apEnd);
        return akLower.size() > n && akLower.compare(akLower.size() - n, n, apEnd) == 0;
    }

    // The game's Plugins.txt in a temporary copy with \n line ends, for a device (empty when there is none).
    std::string UnixPluginsCopy(const std::string& akGame, const std::string& akDir)
    {
        std::string kPlugins = gog::PluginsFile(akGame);
        if (kPlugins.empty())
            return std::string();
        std::string kOut = akDir + "/Plugins.txt";
        std::ofstream(fs::u8path(kOut), std::ios::binary) << UnixLines(ReadFile(kPlugins));
        return kOut;
    }
}


#ifdef __APPLE__
extern "C" const unsigned char kInstallIosScript[];
extern "C" const unsigned int kInstallIosScriptSize;
#endif

#ifdef __APPLE__
// Runs src/install-ios.sh (built in) from akWork with akArgs: its "STAGE: " lines become the job's stage, the last
// other line lands in akLast. Returns its exit code.
static int RunIosScript(const std::vector<std::string>& akArgs, const std::string& akWork, gog::Job& akJob,
                        std::string& akLast)
{
    std::string kScript = akWork + "/install-ios.sh";
    std::ofstream(fs::u8path(kScript), std::ios::binary).write((const char*)kInstallIosScript, kInstallIosScriptSize);
    std::vector<std::string> kArgs = {"/bin/sh", kScript};
    kArgs.insert(kArgs.end(), akArgs.begin(), akArgs.end());
    return gog::RunTool(kArgs, akJob, [&](const std::string& akLine) {
        if (akLine.compare(0, 7, "STAGE: ") == 0)
            akJob.SetStage(akLine.substr(7));
        else
        {
            akLast = akLine;
            akJob.Log(akLine);
        }
    });
}
#endif

std::vector<std::pair<std::string, std::string>> IosDevices(gog::Job& akJob)
{
    std::vector<std::pair<std::string, std::string>> kDevices;
#ifdef __APPLE__
    gog::WorkFolder kWork(TempDir(), "viblivion-devices-");
    std::string kScript = kWork.kPath + "/install-ios.sh";
    std::ofstream(fs::u8path(kScript), std::ios::binary).write((const char*)kInstallIosScript, kInstallIosScriptSize);
    gog::RunTool({"/bin/sh", kScript, "--devices"}, akJob, [&](const std::string& akLine) {
        if (akLine.compare(0, 8, "DEVICE: ") != 0)
            return;
        std::string k = akLine.substr(8);
        size_t i = k.find(' ');
        kDevices.push_back({k.substr(0, i), i == std::string::npos ? "your iPhone or iPad" : k.substr(i + 1)});
    });
#else
    (void)akJob;
#endif
    return kDevices;
}

std::string InstallToIos(const std::string& akGame, gog::Job& akJob, const std::string& akDevice, bool* apKeptGame)
{
    if (apKeptGame)
        *apKeptGame = false;
#ifndef __APPLE__
    (void)akGame;
    (void)akJob;
    (void)akDevice;
    throw Failure("Installing on an iPhone or iPad needs a Mac with Xcode: Apple lets you sign apps for your own "
                  "devices only through it. Copy this game folder to a Mac and use ViblivionEverywhere there.");
#else
    if (!gog::IsGameFolder(akGame))
        throw Failure("There's no game here to copy yet: install it first.");
    akJob.fProgress = -1.f;
    akJob.SetStage("Checking for the latest viblivion for iOS...");
    const char* pUrl = getenv("VIBLIVION_IOS_RELEASES_URL");
    Release r;
    try
    {
        r = Latest("-ios.ipa", akJob, pUrl && *pUrl ? pUrl : kIosReleases);
    }
    catch (const Failure& e)
    {
        if (akJob.bCancel)
            throw;
        throw Failure(std::string("No iOS build of viblivion to download (") + e.what() + ").");
    }
    gog::WorkFolder kWork(TempDir(), "viblivion-ios-");
    std::string kIpa = kWork.kPath + "/" + r.kName;
    Download(r, "viblivion for iOS", kIpa, akJob);
    akJob.fProgress = -1.f;
    akJob.SetStage("Unpacking viblivion for iOS...");
    std::string kOpen = kWork.kPath + "/open";
    fs::create_directories(fs::u8path(kOpen));
    Extract(kIpa, kOpen, akJob);
    std::string kApp;
    std::error_code ec;
    for (const fs::directory_entry& e : fs::directory_iterator(fs::u8path(gog::Child(kOpen, "Payload")), ec))
        if (e.path().extension() == ".app")
            kApp = e.path().u8string();
    if (kApp.empty())
        throw Failure("The download " + r.kName + " holds no app.");
    std::vector<std::string> kArgs = {"--app", kApp, "--game", akGame};
    if (!akDevice.empty())
    {
        kArgs.push_back("--device");
        kArgs.push_back(akDevice);
    }
    if (std::string kPlugins = UnixPluginsCopy(akGame, kWork.kPath); !kPlugins.empty())
    {
        kArgs.push_back("--plugins");
        kArgs.push_back(kPlugins);
    }
    std::string kLast;
    int iCode = RunIosScript(kArgs, kWork.kPath, akJob, kLast);
    if (akJob.bCancel)
        throw Failure("Cancelled");
    if (iCode)
        throw Failure(kLast.empty() ? "Installing on the device failed." : kLast);
    if (apKeptGame)
        *apKeptGame = kLast.compare(0, 6, "KEPT: ") == 0;
    return r.kTag;
#endif
}


// ---- Android, through adb

namespace
{
#ifdef _WIN32
    const char kAdbName[] = "adb.exe";
#else
    const char kAdbName[] = "adb";
#endif

    // The adb on PATH or in an Android SDK; empty when there is none.
    std::string FindAdb()
    {
        if (std::string k = gog::FindTool("adb"); !k.empty())
            return k;
        std::vector<std::string> kDirs;
        for (const char* v : {"ANDROID_HOME", "ANDROID_SDK_ROOT"})
            if (const char* p = getenv(v); p && *p)
                kDirs.push_back(p);
#ifdef _WIN32
        if (const char* p = getenv("LOCALAPPDATA"))
            kDirs.push_back(std::string(p) + "/Android/Sdk");
#else
        if (const char* p = getenv("HOME"))
            for (const char* s : {"/Library/Android/sdk", "/Android/Sdk"})
                kDirs.push_back(std::string(p) + s);
#endif
        std::error_code ec;
        for (const std::string& d : kDirs)
            if (std::string k = d + "/platform-tools/" + kAdbName; fs::is_regular_file(fs::u8path(k), ec))
                return k;
        return std::string();
    }

}

// An adb, and its folder when it was downloaded for this run: that goes with it.
struct AdbHome
{
    std::string kPath;
    std::unique_ptr<gog::WorkFolder> pFolder;

    ~AdbHome()
    {
        if (!pFolder || kPath.empty())
            return;
        // Its server stops first: running, it would keep the folder from being removed on Windows.
        try
        {
            gog::Job kQuiet;
            gog::RunTool({kPath, "kill-server"}, kQuiet, [](const std::string&) {});
#ifdef _WIN32
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
#endif
        }
        catch (const std::exception&)
        {
        }
    }
};

namespace
{
    // An adb and the device it talks to.
    struct Adb
    {
        gog::Job& kJob;
        std::string kPath, kSerial;
        std::shared_ptr<AdbHome> pHome;

        explicit Adb(gog::Job& akJob) : kJob(akJob) {}
        // Runs it; the output's lines go to akOut. Returns the exit code.
        int Run(const std::vector<std::string>& akArgs, std::vector<std::string>& akOut)
        {
            std::vector<std::string> kArgs = {kPath};
            if (!kSerial.empty())
            {
                kArgs.push_back("-s");
                kArgs.push_back(kSerial);
            }
            kArgs.insert(kArgs.end(), akArgs.begin(), akArgs.end());
            akOut.clear();
            int iCode = gog::RunTool(kArgs, kJob, [&](const std::string& s) {
                std::string k = s;
                while (!k.empty() && (k.back() == '\r' || k.back() == ' '))
                    k.pop_back();
                if (!k.empty() && k[0] != '*')   // "* daemon started successfully"
                    akOut.push_back(k);
            });
            if (kJob.bCancel)
                throw Failure("Cancelled");
            return iCode;
        }
        std::vector<std::string> Shell(const std::string& akCommand)
        {
            std::vector<std::string> k;
            Run({"shell", akCommand}, k);
            return k;
        }
        // For what has to work: throws with adb's last line.
        void Must(const std::vector<std::string>& akArgs, const char* apWhat)
        {
            std::vector<std::string> k;
            if (Run(akArgs, k))
                throw Failure(std::string(apWhat) + (k.empty() ? std::string(" The device may have been disconnected.") : " " + k.back()));
        }
    };

    // Google's platform-tools, downloaded to akDir. Returns the adb in them.
    std::string DownloadAdb(const std::string& akDir, gog::Job& akJob)
    {
#ifdef _WIN32
        const char* pSystem = "windows";
#elif defined(__APPLE__)
        const char* pSystem = "darwin";
#else
        const char* pSystem = "linux";
#ifndef __x86_64__
        if (!getenv("VIBLIVION_PLATFORM_TOOLS_URL"))   // Google has no arm64 Linux build
            throw Failure("Installing on Android needs adb, which isn't on this computer. Install your system's package "
                          "(adb, or android-tools) and try again.");
#endif
#endif
        const char* pUrl = getenv("VIBLIVION_PLATFORM_TOOLS_URL");
        Release r;
        r.kUrl = pUrl && *pUrl ? std::string(pUrl)
                               : std::string("https://dl.google.com/android/repository/platform-tools-latest-") + pSystem + ".zip";
        std::string kZip = akDir + "/platform-tools.zip";
        akJob.fProgress = -1.f;
        akJob.SetStage("Downloading adb (from Google)...");
        try
        {
            Fetch(r.kUrl, kZip, akJob);
        }
        catch (const Failure& e)
        {
            if (akJob.bCancel)
                throw;
            throw Failure(std::string("Installing on Android needs adb, which isn't on this computer and couldn't be "
                                      "downloaded from Google. ") + e.what());
        }
        Extract(kZip, akDir, akJob);
        std::string kAdb = akDir + "/platform-tools/" + kAdbName;
        std::error_code ec;
        if (!fs::is_regular_file(fs::u8path(kAdb), ec))
            throw Failure("The adb downloaded from Google can't be used.");
#ifndef _WIN32
        chmod(kAdb.c_str(), 0755);   // Python's unzip drops the mode
#endif
        akJob.Log("Downloaded adb for this install");
        return kAdb;
    }

    // The computer's adb, or a downloaded one in a temporary folder in akGame.
    std::shared_ptr<AdbHome> OpenAdb(const std::string& akGame, gog::Job& akJob)
    {
        auto p = std::make_shared<AdbHome>();
        p->kPath = FindAdb();
        if (p->kPath.empty())
        {
            p->pFolder = std::make_unique<gog::WorkFolder>(akGame, ".viblivion-adb-");
            p->kPath = DownloadAdb(p->pFolder->kPath, akJob);
        }
        return p;
    }

    struct AndroidDevice
    {
        std::string kSerial, kState, kModel;
    };

    std::vector<AndroidDevice> ListAndroid(Adb& akAdb)
    {
        std::vector<std::string> kLines;
        std::vector<AndroidDevice> kOut;
        akAdb.Run({"devices", "-l"}, kLines);
        for (const std::string& s : kLines)
        {
            // "SERIAL   device usb:1-1 product:x model:SM_S942B device:m1s transport_id:1"
            std::istringstream k(s);
            AndroidDevice d;
            k >> d.kSerial >> d.kState;
            if (d.kState != "device" && d.kState != "unauthorized" && d.kState != "offline" && d.kState != "authorizing")
                continue;
            for (std::string w; k >> w;)
                if (w.compare(0, 6, "model:") == 0)
                    d.kModel = w.substr(6);
            std::replace(d.kModel.begin(), d.kModel.end(), '_', ' ');
            kOut.push_back(d);
        }
        return kOut;
    }

    // akText as one word of the device's shell.
    std::string ShellQuote(const std::string& akText)
    {
        std::string k = "'";
        for (char c : akText)
            k += c == '\'' ? std::string("'\\''") : std::string(1, c);
        return k + "'";
    }

    // Copies a file to the device under a temporary name first, so one cut short never passes for the whole. -a keeps
    // its date: the plugins load by date.
    void PushFile(Adb& akAdb, const std::string& akFrom, const std::string& akTo)
    {
        akAdb.Must({"push", "-a", akFrom, akTo + ".part"}, "Copying to the device failed.");
        const std::string kPart = ShellQuote(akTo + ".part");   // adb's files belong to the shell: open them to the game
        akAdb.Must({"shell", "chmod 666 " + kPart + "; mv -f " + kPart + " " + ShellQuote(akTo)}, "Copying to the device failed.");
    }

    // The app's folder on the device, and the saves in it.
    const char kAndroidHome[] = "/sdcard/Android/data/io.github.viblivion/files";
    const char kAndroidSaves[] = "/sdcard/Android/data/io.github.viblivion/files/My Games/Oblivion/Saves";

    // The newest release with an .apk, from the whole list: "latest" there is the iOS app.
    Release LatestAndroid(gog::Job& akJob)
    {
        const char* pUrl = getenv("VIBLIVION_ANDROID_RELEASES_URL");
        try
        {
            Release r = Latest("-android.apk", akJob, pUrl && *pUrl ? pUrl : kAndroidReleases);
            // The first tag in the list may be another release's: .../releases/download/<tag>/<name>.
            size_t e = r.kUrl.rfind('/'), s = e == std::string::npos || !e ? e : r.kUrl.rfind('/', e - 1);
            if (s != std::string::npos)
                r.kTag = r.kUrl.substr(s + 1, e - s - 1);
            if (r.kTag.compare(0, 8, "android-") == 0)
                r.kTag = r.kTag.substr(8);
            return r;
        }
        catch (const Failure& e)
        {
            if (akJob.bCancel)
                throw;
            throw Failure(std::string("No Android build of viblivion to download (") + e.what() + ").");
        }
    }
}

std::vector<std::pair<std::string, std::string>> AndroidDevices(gog::Job& akJob)
{
    std::vector<std::pair<std::string, std::string>> k;
    Adb kAdb(akJob);
    kAdb.kPath = FindAdb();
    if (!kAdb.kPath.empty())
        for (const AndroidDevice& d : ListAndroid(kAdb))
            if (d.kState == "device")
                k.push_back({d.kSerial, d.kModel.empty() ? d.kSerial : d.kModel});
    return k;
}

std::string InstallToAndroid(const std::string& akGame, gog::Job& akJob, const std::string& akDevice, bool* apKeptGame)
{
    if (apKeptGame)
        *apKeptGame = false;
    if (!gog::IsGameFolder(akGame))
        throw Failure("There's no game here to copy yet: install it first.");
    Adb kAdb(akJob);
    kAdb.pHome = OpenAdb(akGame, akJob);
    kAdb.kPath = kAdb.pHome->kPath;

    // 1. The device, before the downloads.
    akJob.fProgress = -1.f;
    akJob.SetStage("Looking for your Android device...");
    std::vector<AndroidDevice> kDevices = ListAndroid(kAdb);
    const AndroidDevice* pDevice = nullptr;
    size_t uiReady = 0;
    for (const AndroidDevice& d : kDevices)
        if (akDevice.empty() ? d.kState == "device" : d.kSerial == akDevice)
        {
            pDevice = &d;
            ++uiReady;
        }
    if (!pDevice && !kDevices.empty())
        pDevice = &kDevices[0];
    if (!pDevice || (!akDevice.empty() && !uiReady))
        throw Failure("No Android device found. Connect it with a USB cable and unlock it, and turn on USB debugging: in "
                      "Settings, About phone, tap Build number seven times, then turn on USB debugging in Developer "
                      "options."
#ifdef _WIN32
                      " If it still isn't found, install its maker's USB driver (for Samsung, Samsung USB Driver)."
#endif
        );
    if (pDevice->kState != "device")
        throw Failure("Your Android device hasn't allowed this computer yet. Unlock it, tap Allow where it asks about USB "
                      "debugging, then try again.");
    if (uiReady > 1)
        throw Failure("More than one Android device is connected. Leave only the one Oblivion should go on.");
    kAdb.kSerial = pDevice->kSerial;
    const std::string kName = pDevice->kModel.empty() ? std::string("your device") : pDevice->kModel;
    std::vector<std::string> kLines = kAdb.Shell("getprop ro.build.version.sdk; getprop ro.product.cpu.abilist");
    if (kLines.size() < 2)
        throw Failure("Can't talk to " + kName + ". Unlock it and try again.");
    if (atoi(kLines[0].c_str()) < 29 || kLines[1].find("arm64-v8a") == std::string::npos)
        throw Failure("viblivion needs a 64-bit (arm64) device with Android 10 or newer, which " + kName + " isn't.");

    // 2. The app.
    akJob.SetStage("Checking for the latest viblivion for Android...");
    Release r = LatestAndroid(akJob);
    gog::WorkFolder kWork(TempDir(), "viblivion-android-");
    std::string kApk = kWork.kPath + "/" + r.kName;
    Download(r, "viblivion for Android", kApk, akJob);
    akJob.fProgress = -1.f;
    akJob.SetStage("Installing on " + kName + ". Allow it there if it asks...");
    if (kAdb.Run({"install", "-r", kApk}, kLines))
    {
        std::string kAll;
        for (const std::string& s : kLines)
            kAll += s + " ";
        if (kAll.find("INSTALL_FAILED_UPDATE_INCOMPATIBLE") != std::string::npos)
            throw Failure("An Oblivion app from somewhere else is on " + kName + ", signed with another key, so Android won't "
                          "update it. Uninstall it there, then try again. Uninstalling removes its saves: sync or copy "
                          "them first.");
        if (kAll.find("INSTALL_FAILED_VERSION_DOWNGRADE") != std::string::npos)
            throw Failure(kName + " has a newer viblivion than the latest release.");
        throw Failure(kName + " didn't install the app: " + (kLines.empty() ? std::string("adb gave no reason.") : kLines.back()));
    }
    akJob.Log("Installed " + r.kName + " on " + kName);

    // 3. The game, into the app's folder. Oblivion.esm goes last: the app takes it as the sign that all is there.
    const std::string kHome = kAndroidHome, kTo = kHome + "/Data";
    akJob.SetStage("Looking at the files on " + kName + "...");
    kAdb.Must({"shell", "am force-stop io.github.viblivion; mkdir -p " + kTo + " " + kHome + "/Local/Oblivion"
                          " && { chmod 777 " + kHome + " " + kTo + " " + kHome + "/Local " + kHome + "/Local/Oblivion"
                          " 2>/dev/null; true; }"},
              "The app's folder on the device can't be opened. Start Oblivion there once and choose your game folder in it "
              "instead.");
    std::map<std::string, unsigned long long> kThere;
    for (const std::string& s : kAdb.Shell("cd " + kTo + " && find . -type f -exec stat -c '%s %n' {} +"))
        if (size_t i = s.find(" ./"); i != std::string::npos)
            kThere[LowerCase(s.substr(i + 3))] = strtoull(s.c_str(), nullptr, 10);
    const bool bKept = kThere.count("oblivion.esm") != 0;
    const std::string kData = gog::Child(akGame, "Data");
    std::vector<std::pair<fs::path, unsigned long long>> kCopy;
    std::set<std::string> kDirs;
    unsigned long long uiNeed = 0;
    for (const auto& f : Files(kData))
    {
        std::string kRel = f.first.generic_u8string();
        auto it = kThere.find(LowerCase(kRel));
        // A game already there keeps its own files; a first copy that was cut short goes on.
        if (it != kThere.end() && (bKept || it->second == f.second))
            continue;
        kCopy.push_back(f);
        uiNeed += f.second;
        if (size_t i = kRel.rfind('/'); i != std::string::npos)
            kDirs.insert(kRel.substr(0, i));
    }
    std::stable_partition(kCopy.begin(), kCopy.end(),
                          [](const auto& f) { return LowerCase(f.first.generic_u8string()) != "oblivion.esm"; });
    kLines = kAdb.Shell("stat -f -c '%a %S' /sdcard");
    unsigned long long uiBlocks = 0, uiBlock = 0;
    if (!kLines.empty() && (std::istringstream(kLines[0]) >> uiBlocks >> uiBlock) && uiBlocks * uiBlock < uiNeed + (64ull << 20))
        throw Failure(kName + " has " + gog::Gb(uiBlocks * uiBlock) + " free, the game needs " +
                      gog::Gb(uiNeed + (64ull << 20)) + ".");
    for (const std::string& d : kDirs)
        kAdb.Must({"shell", "mkdir -p -m 777 " + ShellQuote(kTo + "/" + d)}, "Copying to the device failed.");
    akJob.bLong = true;
    unsigned long long uiDone = 0;
    auto Progress = [&] {
        akJob.fProgress = uiNeed ? std::min(0.99f, (float)((double)uiDone / uiNeed)) : 0.99f;
        akJob.SetStage("Copying the game... " + gog::Gb(uiDone) + " of " + gog::Gb(uiNeed));
    };
    // The ini before Data, so that a copy that got as far as Oblivion.esm has all it needs.
    std::string kDefault = gog::Child(akGame, "Oblivion_default.ini");
    if (!kDefault.empty() && kAdb.Shell("ls " + kHome + "/Oblivion_default.ini 2>/dev/null").empty())
        PushFile(kAdb, kDefault, kHome + "/Oblivion_default.ini");
    if (std::string kPlugins = UnixPluginsCopy(akGame, kWork.kPath); !kPlugins.empty())
        PushFile(kAdb, kPlugins, kHome + "/Local/Oblivion/Plugins.txt");
    for (const auto& f : kCopy)
    {
        Progress();
        PushFile(kAdb, (fs::u8path(kData) / f.first).u8string(), kTo + "/" + f.first.generic_u8string());
        uiDone += f.second;
    }
    akJob.fProgress = 1.f;
    akJob.Log("Copied " + std::to_string(kCopy.size()) + " Data files (" + gog::Gb(uiNeed) + ")" +
              (bKept ? "; the game was there already" : ""));
    if (apKeptGame)
        *apKeptGame = bKept;
    return r.kTag;
}

std::string UnixLines(const std::string& akText)
{
    std::string k;
    k.reserve(akText.size());
    for (size_t i = 0; i < akText.size(); ++i)
        if (akText[i] != '\r')
            k += akText[i];
        else if (i + 1 >= akText.size() || akText[i + 1] != '\n')
            k += '\n';   // an old Mac's lone \r
    return k;
}

std::vector<Plugin> ListPlugins(const std::string& akGame)
{
    struct Found
    {
        Plugin k;
        fs::file_time_type kTime;
    };
    std::vector<Found> kFound;
    std::error_code ec;
    std::string kData = gog::Child(akGame, "Data");
    for (const fs::directory_entry& e : fs::directory_iterator(fs::u8path(kData), ec))
    {
        if (!e.is_regular_file(ec))
            continue;
        std::string kName = e.path().filename().u8string(), kLower = LowerCase(kName);
        if (!EndsWith(kLower, ".esm") && !EndsWith(kLower, ".esp"))
            continue;
        Found f;
        f.k.kName = kName;
        f.k.bMaster = EndsWith(kLower, ".esm");
        f.kTime = e.last_write_time(ec);
        kFound.push_back(f);
    }
    // The game loads masters first, each kind by date; Oblivion.esm always comes first.
    std::sort(kFound.begin(), kFound.end(), [](const Found& a, const Found& b) {
        bool bA = LowerCase(a.k.kName) == "oblivion.esm", bB = LowerCase(b.k.kName) == "oblivion.esm";
        if (bA != bB)
            return bA;
        if (a.k.bMaster != b.k.bMaster)
            return a.k.bMaster;
        if (a.kTime != b.kTime)
            return a.kTime < b.kTime;
        return LowerCase(a.k.kName) < LowerCase(b.k.kName);
    });
    std::set<std::string> kOn;
    std::istringstream kText(UnixLines(ReadFile(gog::PluginsFile(akGame))));
    for (std::string kLine; std::getline(kText, kLine);)
    {
        while (!kLine.empty() && isspace((unsigned char)kLine.back()))
            kLine.pop_back();
        if (!kLine.empty() && kLine[0] != '#')
            kOn.insert(LowerCase(kLine));
    }
    std::vector<Plugin> kOut;
    for (Found& f : kFound)
    {
        f.k.bActive = kOn.count(LowerCase(f.k.kName)) != 0;
        kOut.push_back(f.k);
    }
    return kOut;
}

void SavePlugins(const std::string& akGame, const std::vector<Plugin>& akPlugins)
{
    std::string kPath = gog::PluginsFileToWrite(akGame);
    if (kPath.empty())
        throw Failure("Can't tell where the game keeps Plugins.txt.");
    std::error_code ec;
    fs::create_directories(fs::u8path(kPath).parent_path(), ec);
    std::string kText = "# This file is used to tell Oblivion which data files to load.\n";
    for (const Plugin& p : akPlugins)
        if (p.bActive)
            kText += p.kName + "\n";
    std::string kPart = kPath + ".part";
    {
        std::ofstream f(fs::u8path(kPart), std::ios::binary | std::ios::trunc);
        f << kText;
        f.close();
        if (!f)
            throw Failure("Can't write " + kPath);
    }
    fs::remove(fs::u8path(kPath), ec);
    fs::rename(fs::u8path(kPart), fs::u8path(kPath), ec);
    if (ec)
        throw Failure("Can't write " + kPath + ": " + ec.message());
}

std::string MakeIosIpa(const std::string& akGame, const std::string& akOut, gog::Job& akJob)
{
    if (!gog::IsGameFolder(akGame))
        throw Failure("There's no game here to put in the app yet: install it first.");
    // The zip tool first, so a missing one is said before a 5 GB copy.
    std::string kZip, kTar, kPython;
#ifdef _WIN32
    // Windows' own bsdtar writes zips; a GNU tar earlier on PATH (Git's) doesn't.
    std::error_code ecTar;
    if (const char* w = getenv("SystemRoot"); w && fs::is_regular_file(fs::u8path(std::string(w) + "\\System32\\tar.exe"), ecTar))
        kTar = std::string(w) + "\\System32\\tar.exe";
    else
        kTar = gog::FindTool("tar");
#else
    kZip = gog::FindTool("zip");
#endif
    if (kZip.empty() && kTar.empty())
        kPython = gog::FindTool("python3");
    if (kZip.empty() && kTar.empty() && kPython.empty())
        throw Failure("Making the .ipa needs zip (sudo apt install zip, or brew install zip), which isn't installed.");
    akJob.fProgress = -1.f;
    akJob.SetStage("Checking for the latest viblivion for iOS...");
    const char* pUrl = getenv("VIBLIVION_IOS_RELEASES_URL");
    Release r;
    try
    {
        r = Latest("-ios.ipa", akJob, pUrl && *pUrl ? pUrl : kIosReleases);
    }
    catch (const Failure& e)
    {
        if (akJob.bCancel)
            throw;
        throw Failure(std::string("No iOS build of viblivion to download (") + e.what() + ").");
    }
    std::string kOut = akOut;
    if (kOut.empty())
        kOut = akGame + "/Oblivion-" + r.kTag + "-ios.ipa";
    std::error_code ec;
    fs::path kOutPath = fs::absolute(fs::u8path(kOut), ec);
    // Beside the game, so the game's files go in as hard links (no copy) where the file system allows.
    gog::WorkFolder kWork(akGame, ".viblivion-ipa-");
    std::string kDownload = kWork.kPath + "/download.zip";
    Download(r, "viblivion for iOS", kDownload, akJob);
    akJob.fProgress = -1.f;
    akJob.SetStage("Unpacking viblivion for iOS...");
    std::string kOpen = kWork.kPath + "/open";
    fs::create_directories(fs::u8path(kOpen));
    Extract(kDownload, kOpen, akJob);
    fs::remove(fs::u8path(kDownload), ec);
    std::string kApp;
    for (const fs::directory_entry& e : fs::directory_iterator(fs::u8path(gog::Child(kOpen, "Payload")), ec))
        if (e.path().extension() == ".app")
            kApp = e.path().u8string();
    if (kApp.empty())
        throw Failure("The download " + r.kName + " holds no app.");

    // The game into Oblivion.app/Game.
    fs::path kGameIn = fs::u8path(kApp) / "Game";
    std::string kData = gog::Child(akGame, "Data");
    std::vector<std::pair<fs::path, unsigned long long>> kFiles = Files(kData);
    unsigned long long uiAll = 0, uiDone = 0;
    for (const auto& f : kFiles)
        uiAll += f.second;
    akJob.bLong = true;
    for (const auto& f : kFiles)
    {
        if (akJob.bCancel)
            throw Failure("Cancelled");
        fs::path d = kGameIn / "Data" / f.first;
        fs::create_directories(d.parent_path(), ec);
        fs::create_hard_link(fs::path(fs::u8path(kData)) / f.first, d, ec);
        if (ec)
            CopyFile((fs::path(fs::u8path(kData)) / f.first).u8string(), d.u8string(), akJob, nullptr);
        uiDone += f.second;
        akJob.fProgress = uiAll ? std::min(0.5f, (float)(0.5 * uiDone / uiAll)) : 0.5f;
        akJob.SetStage("Putting the game in the app... " + gog::Gb(uiDone) + " of " + gog::Gb(uiAll));
    }
    if (std::string k = gog::Child(akGame, "Oblivion_default.ini"); !k.empty())
        CopyFile(k, (kGameIn / "Oblivion_default.ini").u8string(), akJob, nullptr);
    UnixPluginsCopy(akGame, kGameIn.u8string());

    // Zipped back up, stored (the game's archives are compressed already). The progress is the .ipa's size so far.
    std::string kPart = kOutPath.u8string() + ".part";
    fs::remove(fs::u8path(kPart), ec);
    // Payload/ at the zip's root: zip takes paths from the folder it runs in (a shell goes there first), tar from -C,
    // Python's zipfile names a folder by its last part.
    std::vector<std::string> kArgs;
    if (!kZip.empty())
        kArgs = {"/bin/sh", "-c", "cd \"$1\" && shift && exec \"$@\"", "sh", kOpen, kZip, "-0", "-r", "-y", "-q", kPart,
                 "Payload"};
    else if (!kTar.empty())
        kArgs = {kTar, "--format", "zip", "--options", "zip:compression=store", "-cf", kPart, "-C", kOpen, "Payload"};
    else
        kArgs = {kPython, "-I", "-m", "zipfile", "-c", kPart, kOpen + "/Payload"};
    akJob.SetStage("Making the .ipa...");
    std::atomic<bool> bDone{false};
    std::thread kWatch([&] {
        while (!bDone)
        {
            std::error_code e2;
            unsigned long long n = fs::file_size(fs::u8path(kPart), e2);
            if (!e2 && uiAll)
            {
                akJob.fProgress = std::min(0.99f, 0.5f + (float)(0.5 * n / uiAll));
                akJob.SetStage("Making the .ipa... " + gog::Gb(n));
            }
            for (int i = 0; i < 3 && !bDone; ++i)
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    });
    std::string kLast;
    int iCode = gog::RunTool(kArgs, akJob, [&](const std::string& s) { kLast = s; });
    bDone = true;
    kWatch.join();
    if (akJob.bCancel || iCode)
    {
        fs::remove(fs::u8path(kPart), ec);
        throw Failure(akJob.bCancel ? std::string("Cancelled")
                                    : "Making the .ipa failed" + (kLast.empty() ? std::string() : ": " + kLast));
    }
    fs::remove(kOutPath, ec);
    fs::rename(fs::u8path(kPart), kOutPath, ec);
    if (ec)
        throw Failure("Can't write " + kOutPath.u8string() + ": " + ec.message());
    akJob.fProgress = 1.f;
    akJob.Log("Made " + kOutPath.u8string() + " (" + gog::Gb(fs::file_size(kOutPath, ec)) + ")");
    return kOutPath.u8string();
}


std::string LocalSavesFolder(const std::string& akGame)
{
    if (const char* p = getenv("VE_SAVES_DIR"))   // the tests
        return p;
#ifdef _WIN32
    // The Windows build keeps the original game's place: Documents\My Games\Oblivion. UTF-8, as every path here: a
    // user name may have accents.
    wchar_t aw[MAX_PATH];
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_PERSONAL, nullptr, 0, aw)))
        return fs::path(aw).u8string() + "\\My Games\\Oblivion\\Saves";
    return std::string();
#else
    // bUseMyGamesDirectory=0 in the game folder's own Oblivion.ini keeps everything there (as on the Switch).
    std::string kIni = ReadFile(gog::Child(akGame, "Oblivion.ini"));
    std::string kLower = kIni;
    std::transform(kLower.begin(), kLower.end(), kLower.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    size_t i = kLower.find("busemygamesdirectory");
    if (i != std::string::npos && kLower.find_first_not_of(" \t=", i + 20) != std::string::npos &&
        kLower[kLower.find_first_not_of(" \t=", i + 20)] == '0')
        return akGame + "/Saves";
    return gog::UserFolder(akGame) + "/My Games/Oblivion/Saves";
#endif
}

namespace
{
    bool IsSave(const fs::path& akPath)
    {
        std::string e = akPath.extension().u8string();
        std::transform(e.begin(), e.end(), e.begin(), [](unsigned char c) { return (char)std::tolower(c); });
        return e == ".ess" || e == ".obse";
    }

    // One place saves live: a folder here or on a card, or an app's on a device (pulled into a folder, pushed back
    // after).
    struct SavePlace
    {
        std::string kName, kDir;
        std::string kPush;     // a device: the folder with what goes back to it
        std::string kDevice;   // ...its UDID or serial
        bool bAndroid = false;
    };

    // Pulls the Android app's saves into akDir, with their dates.
    void PullAndroidSaves(Adb& akAdb, const std::string& akDir, const std::string& akName)
    {
        const std::string kFailed = "Couldn't read the saves on " + akName + ".";
        std::vector<std::string> kLines;
        if (akAdb.Run({"shell", std::string("if cd '") + kAndroidSaves + "' 2>/dev/null; then find . -maxdepth 1 -type f; fi"}, kLines))
            throw Failure(kFailed + (kLines.empty() ? std::string() : " " + kLines.back()));
        std::vector<std::string> kNames;
        for (const std::string& s : kLines)
            if (s.compare(0, 2, "./") == 0 && IsSave(fs::u8path(s.substr(2))))
                kNames.push_back(s.substr(2));
        for (size_t i = 0; i < kNames.size();)
        {
            std::vector<std::string> kArgs = {"pull", "-a"};   // some at a time: a command line has its limits
            for (size_t n = 0; n < 40 && i < kNames.size(); ++n, ++i)
                kArgs.push_back(std::string(kAndroidSaves) + "/" + kNames[i]);
            kArgs.push_back(akDir);
            akAdb.Must(kArgs, kFailed.c_str());
        }
    }

    void PushAndroidSaves(Adb& akAdb, const std::string& akDir, const std::string& akName)
    {
        const std::string kFailed = "Couldn't copy the saves to " + akName + ".";
        const std::string kHome = kAndroidHome;
        // Folders made here belong to adb: open them to the game. Those the game made stay as they are.
        akAdb.Must({"shell", "cd " + kHome + " && for d in 'My Games' 'My Games/Oblivion' 'My Games/Oblivion/Saves'; do "
                             "[ -d \"$d\" ] || mkdir -m 777 \"$d\" || exit 1; done"}, kFailed.c_str());
        for (const auto& f : Files(akDir))
            PushFile(akAdb, (fs::u8path(akDir) / f.first).u8string(), std::string(kAndroidSaves) + "/" + f.first.generic_u8string());
    }

    // Mounted drives that hold the Switch build's folder (Install to Switch puts it in switch/oblivion).
    std::vector<std::string> SwitchCards()
    {
        if (const char* p = getenv("VE_SYNC_CARD"))   // the tests: this one, or none
            return *p ? std::vector<std::string>{p} : std::vector<std::string>();
        std::vector<std::string> kRoots, kCards;
#ifdef _WIN32
        DWORD uiDrives = GetLogicalDrives();
        for (int i = 3; i < 26; ++i)   // D: on
            if (uiDrives & (1u << i))
                kRoots.push_back(std::string(1, (char)('A' + i)) + ":\\");
#else
        std::vector<std::string> kParents;
#ifdef __APPLE__
        kParents.push_back("/Volumes");
#else
        const char* pUser = getenv("USER");
        if (pUser)
        {
            kParents.push_back(std::string("/run/media/") + pUser);
            kParents.push_back(std::string("/media/") + pUser);
        }
        kParents.push_back("/media");
        kParents.push_back("/mnt");
#endif
        std::error_code ec;
        for (const std::string& p : kParents)
            for (const fs::directory_entry& e : fs::directory_iterator(fs::u8path(p), ec))
                if (e.is_directory(ec))
                    kRoots.push_back(e.path().u8string());
#endif
        for (const std::string& r : kRoots)
        {
            std::string kSwitch = gog::Child(r, "switch");
            std::string kHome = kSwitch.empty() ? std::string() : gog::Child(kSwitch, "oblivion");
            if (!kHome.empty() && (!gog::Child(kHome, "Oblivion.nro").empty() || !gog::Child(kHome, "Data").empty()))
                kCards.push_back(kHome);
        }
        return kCards;
    }

    struct SaveFile
    {
        fs::file_time_type kTime;
        unsigned long long uiSize = 0;
    };

    // A place's saves, by file name.
    std::map<std::string, SaveFile> ListSaves(const std::string& akDir)
    {
        std::map<std::string, SaveFile> k;
        std::error_code ec;
        for (const fs::directory_entry& e : fs::directory_iterator(fs::u8path(akDir), ec))
            if (e.is_regular_file(ec) && IsSave(e.path()))
                k[e.path().filename().u8string()] = {e.last_write_time(ec), e.file_size(ec)};
        return k;
    }

    std::string Stem(const std::string& akName) { return akName.substr(0, akName.find_last_of('.')); }
}

std::timed_mutex& SavesLock()
{
    static std::timed_mutex s_k;
    return s_k;
}

SyncDevices FindSyncDevices(const std::string& akGame, gog::Job& akJob)
{
    akJob.fProgress = -1.f;
    akJob.SetStage("Looking for your devices...");
    SyncDevices k;
    std::vector<std::string> kCards = SwitchCards();
    for (const std::string& c : kCards)
    {
        std::string kName = "Switch's SD card";
        if (kCards.size() > 1)   // told apart by the drive's name
        {
            fs::path kRoot = fs::u8path(c).parent_path().parent_path();
            kName += " " + (kRoot.has_filename() ? kRoot.filename() : kRoot).u8string();
        }
        k.kDevices.push_back({"card:" + c, kName});
    }
    if (!getenv("VE_SYNC_CARD"))
        for (const auto& d : IosDevices(akJob))
            k.kDevices.push_back({"ios:" + d.first, d.second});
    if (akJob.bCancel)
        throw Failure("Cancelled");
    try
    {
        k.pAdb = OpenAdb(akGame, akJob);
        akJob.fProgress = -1.f;
        akJob.SetStage("Looking for your devices...");
        Adb kAdb(akJob);
        kAdb.kPath = k.pAdb->kPath;
        for (const AndroidDevice& d : ListAndroid(kAdb))
        {
            const std::string kName = d.kModel.empty() ? "Android device " + d.kSerial : d.kModel;
            if (d.kState != "device")
            {
                k.kNotes.push_back(kName + " hasn't allowed this computer yet: unlock it and tap Allow where it asks about "
                                   "USB debugging.");
                continue;
            }
            kAdb.kSerial = d.kSerial;
            std::string kAll;
            for (const std::string& s : kAdb.Shell("pm path io.github.viblivion"))
                kAll += s;
            kAdb.kSerial.clear();
            if (kAll.find("package:") != std::string::npos)
                k.kDevices.push_back({"android:" + d.kSerial, kName});
            else
                k.kNotes.push_back("Oblivion isn't on " + kName + " (Install to Android first).");
        }
    }
    catch (const Failure& e)
    {
        if (akJob.bCancel)
            throw;
        k.kNotes.push_back(std::string("Android devices weren't looked for. ") + e.what());   // the others still sync
    }
    // The names tell the devices apart, and are folders in SaveSyncBackup.
    std::set<std::string> kNames;
    for (auto& d : k.kDevices)
    {
        for (char& c : d.second)
            if (strchr("/\\:*?\"<>|", c))
                c = '-';
        const std::string kBase = d.second;
        for (int n = 2; !kNames.insert(d.second).second; ++n)
            d.second = kBase + " (" + std::to_string(n) + ")";
    }
    if (k.kDevices.empty())
    {
        std::string kMsg = "Nothing to sync with. Connect an Android device with Oblivion on it over USB (with USB debugging "
                           "on), a Switch's SD card (an SD card reader, or a USB storage mode such as hekate's) or, on a "
                           "Mac, an iPhone or iPad with Oblivion on it.";
        for (const std::string& n : k.kNotes)
            kMsg += "\n\n" + n;
        throw Failure(kMsg);
    }
    return k;
}

std::string SyncSaves(const std::string& akGame, const SyncDevices& akDevices, const std::string& akOnly, gog::Job& akJob)
{
    std::lock_guard<std::timed_mutex> kSavesHeld(SavesLock());
    akJob.fProgress = -1.f;
    akJob.SetStage("Looking for your saves...");
    std::vector<SavePlace> kPlaces;
    std::string kLocal = LocalSavesFolder(akGame);
    if (kLocal.empty())
        throw Failure("Couldn't find this computer's saves folder.");
    std::error_code ec;
    fs::create_directories(fs::u8path(kLocal), ec);
    kPlaces.push_back({"this computer", kLocal});
    gog::WorkFolder kWork(TempDir(), "viblivion-saves-");
    std::vector<std::string> kSkipped;
    if (akOnly.empty())
        kSkipped = akDevices.kNotes;
    bool bFound = false;
    for (const auto& d : akDevices.kDevices)
    {
        const size_t c = d.first.find(':');
        const std::string kKind = d.first.substr(0, c), kId = d.first.substr(c + 1);
        if (!akOnly.empty() && akOnly != d.first && akOnly != kId)
            continue;
        bFound = true;
        if (akJob.bCancel)
            throw Failure("Cancelled");
        if (kKind == "card")
        {
            std::string kSaves = gog::Child(kId, "Saves");
            if (kSaves.empty())
                kSaves = kId + "/Saves";
            fs::create_directories(fs::u8path(kSaves), ec);
            kPlaces.push_back({d.second, kSaves});
            continue;
        }
        SavePlace p;
        p.kName = d.second;
        p.kDevice = kId;
        p.kDir = kWork.kPath + "/pull" + std::to_string(kPlaces.size());
        p.kPush = kWork.kPath + "/push" + std::to_string(kPlaces.size());
        akJob.SetStage("Reading the saves on " + p.kName + "...");
        if (kKind == "android")
        {
            fs::create_directories(fs::u8path(p.kDir), ec);
            p.bAndroid = true;
            Adb kAdb(akJob);
            kAdb.kPath = akDevices.pAdb->kPath;
            kAdb.kSerial = kId;
            PullAndroidSaves(kAdb, p.kDir, p.kName);
        }
#ifdef __APPLE__
        else
        {
            std::string kLast;
            int iCode = RunIosScript({"--device", kId, "--pull-saves", p.kDir}, kWork.kPath, akJob, kLast);
            if (akJob.bCancel)
                throw Failure("Cancelled");
            if (iCode == 4)
                kSkipped.push_back("Oblivion isn't on " + p.kName + " (Install to iPhone/iPad first).");
            else if (iCode == 3)
                kSkipped.push_back(p.kName + " isn't connected any more.");
            else if (iCode)
                throw Failure(kLast.empty() ? "Couldn't read the saves on " + p.kName + "." : kLast);
            if (iCode)
                continue;
        }
#endif
        fs::create_directories(fs::u8path(p.kPush), ec);
        kPlaces.push_back(p);
    }
    if (!bFound)
    {
        std::string k = "No device " + akOnly + " to sync with. Connected:";
        for (const auto& d : akDevices.kDevices)
            k += "\n  " + d.first.substr(d.first.find(':') + 1) + "  " + d.second;
        throw Failure(k);
    }
    if (kPlaces.size() < 2)
    {
        std::string k = "Nothing to sync with.";
        for (const std::string& s : kSkipped)
            k += "\n\n" + s;
        throw Failure(k);
    }

    // Saves by stem (a save and its OBSE co-save go together): the newest copy, by its newest file, wins.
    std::vector<std::map<std::string, SaveFile>> kLists;
    std::set<std::string> kStems;
    for (const SavePlace& p : kPlaces)
    {
        kLists.push_back(ListSaves(p.kDir));
        for (const auto& f : kLists.back())
            kStems.insert(Stem(f.first));
    }
    auto Newest = [&](size_t i, const std::string& akStem, bool* apHas) {
        fs::file_time_type t = fs::file_time_type::min();
        *apHas = false;
        for (const auto& f : kLists[i])
            if (Stem(f.first) == akStem)
            {
                *apHas = true;
                t = std::max(t, f.second.kTime);
            }
        return t;
    };
    char acStamp[32];
    time_t uiNow = time(nullptr);
    strftime(acStamp, sizeof(acStamp), "%Y-%m-%d %H-%M-%S", localtime(&uiNow));
    std::string kBackup = gog::UserFolder(akGame) + "/SaveSyncBackup/" + acStamp;
    std::vector<unsigned> kCopied(kPlaces.size(), 0);
    unsigned uiBackedUp = 0, uiDone = 0;
    const auto kSlack = std::chrono::seconds(2);   // FAT on the Switch's card keeps times to 2 seconds
    for (const std::string& kStem : kStems)
    {
        akJob.fProgress = (float)uiDone++ / kStems.size();
        akJob.SetStage("Syncing saves... " + kStem);
        size_t iFrom = 0;
        fs::file_time_type kBest = fs::file_time_type::min();
        for (size_t i = 0; i < kPlaces.size(); ++i)
        {
            bool bHas;
            fs::file_time_type t = Newest(i, kStem, &bHas);
            if (bHas && t > kBest)
            {
                kBest = t;
                iFrom = i;
            }
        }
        for (size_t i = 0; i < kPlaces.size(); ++i)
        {
            if (i == iFrom)
                continue;
            bool bHas;
            fs::file_time_type t = Newest(i, kStem, &bHas);
            if (bHas && t + kSlack >= kBest)
                continue;   // as new as the newest
            for (const auto& f : kLists[iFrom])
            {
                if (Stem(f.first) != kStem)
                    continue;
                if (akJob.bCancel)
                    throw Failure("Cancelled");
                fs::path kSrc = fs::u8path(kPlaces[iFrom].kDir) / fs::u8path(f.first);
                fs::path kDst = fs::u8path(kPlaces[i].kPush.empty() ? kPlaces[i].kDir : kPlaces[i].kPush) / fs::u8path(f.first);
                fs::path kOld = fs::u8path(kPlaces[i].kDir) / fs::u8path(f.first);
                if (fs::exists(kOld, ec))
                {
                    fs::path kKeep = fs::u8path(kBackup) / fs::u8path(kPlaces[i].kName) / fs::u8path(f.first);
                    fs::create_directories(kKeep.parent_path(), ec);
                    fs::copy_file(kOld, kKeep, fs::copy_options::overwrite_existing, ec);
                    if (ec)
                        throw Failure("Couldn't keep a copy of " + f.first + " before replacing it: " + ec.message());
                    ++uiBackedUp;
                }
                fs::copy_file(kSrc, kDst, fs::copy_options::overwrite_existing, ec);
                if (ec)
                    throw Failure("Couldn't copy " + f.first + " to " + kPlaces[i].kName + ": " + ec.message());
                fs::last_write_time(kDst, f.second.kTime, ec);   // so the next sync sees them as equal
            }
            ++kCopied[i];
        }
    }
    for (const SavePlace& p : kPlaces)
    {
        if (p.kPush.empty() || fs::is_empty(fs::u8path(p.kPush), ec))
            continue;
        akJob.SetStage("Copying saves to " + p.kName + "...");
        if (p.bAndroid)
        {
            Adb kAdb(akJob);
            kAdb.kPath = akDevices.pAdb->kPath;
            kAdb.kSerial = p.kDevice;
            PushAndroidSaves(kAdb, p.kPush, p.kName);
        }
#ifdef __APPLE__
        else
        {
            std::string kLast;
            if (RunIosScript({"--device", p.kDevice, "--push-saves", p.kPush}, kWork.kPath, akJob, kLast))
                throw Failure(kLast.empty() ? "Couldn't copy the saves to " + p.kName + "." : kLast);
        }
#endif
    }
    akJob.fProgress = 1.f;
    std::string kOut;
    for (size_t i = 0; i < kPlaces.size(); ++i)
        kOut += (kOut.empty() ? "" : "\n") + std::string(kCopied[i] ? std::to_string(kCopied[i]) : "No") +
                (kCopied[i] == 1 ? " save" : " saves") + " copied to " + kPlaces[i].kName + ".";
    kOut = std::to_string(kStems.size()) + (kStems.size() == 1 ? " save" : " saves") + " across " +
           std::to_string(kPlaces.size()) + " places, now the same in all of them.\n" + kOut;
    if (uiBackedUp)
        kOut += "\nThe " + std::to_string(uiBackedUp) + " replaced files are kept in " + kBackup + ".";
    for (const std::string& k : kSkipped)
        kOut += "\n\n" + k;
    return kOut;
}

}
