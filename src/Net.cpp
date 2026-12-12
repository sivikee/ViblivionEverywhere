#include "Net.h"

#include <algorithm>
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

#ifndef _WIN32
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;
using gog::Failure;

namespace ve
{
namespace
{
    const char kReleases[] = "https://api.github.com/repos/new-coke/viblivion/releases/latest";
    // viblivion has no iOS release of its own yet: the fork that carries the iOS port publishes it.
    const char kIosReleases[] = "https://api.github.com/repos/sivikee/viblivion/releases/latest";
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

    // 3. The load order (turns the DLCs on) and the default ini the Switch build starts its own from.
    std::string kPlugins = gog::PluginsFile(akGame);
    if (!kPlugins.empty() && gog::Child(kHome.string(), "Plugins.txt").empty())
        CopyFile(kPlugins, (kHome / "Plugins.txt").string(), akJob, nullptr);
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

#ifdef __APPLE__
extern "C" const unsigned char kInstallIosScript[];
extern "C" const unsigned int kInstallIosScriptSize;
#endif

std::string InstallToIos(const std::string& akGame, gog::Job& akJob)
{
#ifndef __APPLE__
    (void)akGame;
    (void)akJob;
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
    std::string kScript = kWork.kPath + "/install-ios.sh";
    std::ofstream(fs::u8path(kScript), std::ios::binary)
        .write((const char*)kInstallIosScript, kInstallIosScriptSize);
    std::vector<std::string> kArgs = {"/bin/sh", kScript, "--app", kApp, "--game", akGame};
    std::string kPlugins = gog::PluginsFile(akGame);
    if (!kPlugins.empty() && fs::exists(fs::u8path(kPlugins), ec))
    {
        kArgs.push_back("--plugins");
        kArgs.push_back(kPlugins);
    }
    std::string kLast;
    int iCode = gog::RunTool(kArgs, akJob, [&](const std::string& akLine) {
        if (akLine.compare(0, 7, "STAGE: ") == 0)
            akJob.SetStage(akLine.substr(7));
        else
        {
            kLast = akLine;
            akJob.Log(akLine);
        }
    });
    if (akJob.bCancel)
        throw Failure("Cancelled");
    if (iCode)
        throw Failure(kLast.empty() ? "Installing on the device failed." : kLast);
    return r.kTag;
#endif
}

}
