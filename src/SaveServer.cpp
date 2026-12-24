#include "SaveServer.h"
#include "Announce.h"
#include "GogInstall.h"
#include "Net.h"
#include "Sockets.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <random>
#include <set>
#include <sstream>
#include <thread>
#include <vector>

#ifdef __APPLE__
#include <SystemConfiguration/SystemConfiguration.h>
#endif
#include <sys/types.h>
#include <sys/stat.h>

namespace fs = std::filesystem;
using gog::Failure;

namespace ve
{
namespace
{
    const int kUsualPort = 27416;   // a fixed one, for firewalls; the next free one when it is taken
    const unsigned long long kMaxSave = 512ull << 20;
    const int kMaxConnections = 16;
    const int kMaxDenied = 5;       // new devices turned away in one run before the server stops asking
    const char kService[] = "_viblivion-save._tcp";

    std::string Lower(std::string k)
    {
        std::transform(k.begin(), k.end(), k.begin(), [](unsigned char c) { return (char)(c >= 'A' && c <= 'Z' ? c + 32 : c); });
        return k;
    }

    std::string RandomHex()
    {
        std::random_device kRandom;
        std::string k;
        char ac[9];
        for (int i = 0; i < 4; ++i)
        {
            snprintf(ac, sizeof(ac), "%08x", (unsigned)kRandom());
            k += ac;
        }
        return k;
    }

    bool IsKey(const std::string& k)
    {
        return k.size() == 32 && k.find_first_not_of("0123456789abcdef") == std::string::npos;
    }

    // The four digits both sides show for a device's key: the player sees that it's their device asking.
    std::string Code(const std::string& akKey)
    {
        unsigned h = 2166136261u;
        for (unsigned char c : akKey)
            h = (h ^ c) * 16777619u;
        char ac[8];
        snprintf(ac, sizeof(ac), "%04u", h % 10000);
        return ac;
    }

    bool PercentDecode(const std::string& akText, std::string& arOut)
    {
        arOut.clear();
        for (size_t i = 0; i < akText.size(); ++i)
        {
            if (akText[i] != '%')
            {
                arOut += akText[i];
                continue;
            }
            if (i + 2 >= akText.size() || !isxdigit((unsigned char)akText[i + 1]) || !isxdigit((unsigned char)akText[i + 2]))
                return false;
            arOut += (char)strtol(akText.substr(i + 1, 2).c_str(), nullptr, 16);
            i += 2;
        }
        return true;
    }

    // A name for people, out of what a device sent: one line, not too long, whole UTF-8 characters.
    std::string Tidy(std::string k)
    {
        k.erase(std::remove_if(k.begin(), k.end(), [](unsigned char c) { return c < 32 || c == 127; }), k.end());
        if (k.size() > 40)
        {
            size_t n = 40;
            while (n && ((unsigned char)k[n] & 0xC0) == 0x80)
                --n;
            k.resize(n);
        }
        return k.empty() ? "A device" : k;
    }

    // A save's own file name (a .ess, or its OBSE co-save) that every system can hold: never a path.
    bool IsSaveName(const std::string& k)
    {
        if (k.empty() || k.size() > 240 || k[0] == '.' || k[0] == ' ')
            return false;
        for (unsigned char c : k)
            if (c < 32 || strchr("<>:\"/\\|?*", c))
                return false;
        const std::string l = Lower(k);
        auto Ends = [&](const char* e) { return l.size() > strlen(e) && l.compare(l.size() - strlen(e), std::string::npos, e) == 0; };
        return Ends(".ess") || Ends(".obse");
    }

    std::string ComputerName()
    {
        std::string k;
#ifdef _WIN32
        wchar_t aw[256];
        DWORD n = 256;
        if (GetComputerNameExW(ComputerNamePhysicalDnsHostname, aw, &n))
        {
            char ac[1024];
            int i = WideCharToMultiByte(CP_UTF8, 0, aw, (int)n, ac, sizeof(ac), nullptr, nullptr);
            k.assign(ac, i > 0 ? i : 0);
        }
#else
#ifdef __APPLE__
        if (CFStringRef pName = SCDynamicStoreCopyComputerName(nullptr, nullptr))   // "Anna's Mac", as in Finder
        {
            char ac[512];
            if (CFStringGetCString(pName, ac, sizeof(ac), kCFStringEncodingUTF8))
                k = ac;
            CFRelease(pName);
        }
#endif
        char ac[256] = {};
        if (k.empty() && !gethostname(ac, sizeof(ac) - 1))
            k = std::string(ac).substr(0, std::string(ac).find('.'));
#endif
        return k.empty() ? "This computer" : Tidy(k);
    }

    // The addresses of home networks (and this computer): nobody from the internet, should the port be reachable there.
    bool IsLocal(uint32_t a)
    {
        return a >> 24 == 10 || a >> 24 == 127 || a >> 20 == 0xAC1 || a >> 16 == 0xC0A8 || a >> 16 == 0xA9FE;
    }

    // Files' times in Unix seconds.
    bool FileStat(const fs::path& akPath, long long& arTime, unsigned long long& arSize)
    {
#ifdef _WIN32
        struct _stat64 k;
        if (_wstat64(akPath.c_str(), &k) || !(k.st_mode & _S_IFREG))
            return false;
#else
        struct stat k;
        if (stat(akPath.c_str(), &k) || !S_ISREG(k.st_mode))
            return false;
#endif
        arTime = (long long)k.st_mtime;
        arSize = (unsigned long long)k.st_size;
        return true;
    }
    void SetFileTime(const fs::path& akPath, long long aiTime)
    {
        std::error_code ec;
        fs::last_write_time(akPath, fs::last_write_time(akPath, ec) + std::chrono::seconds(aiTime - [&] {
            long long t = 0;
            unsigned long long n;
            FileStat(akPath, t, n);
            return t;
        }()), ec);
    }

    struct Reply
    {
        int iStatus = 200;
        std::string kBody, kType = "text/plain; charset=utf-8", kHeaders;
        fs::path kFile;   // sent instead of kBody
    };

    struct Head
    {
        std::string kMethod, kPath;
        std::map<std::string, std::string> kFields;   // names in lower case
        std::string Get(const char* p) const
        {
            auto i = kFields.find(p);
            return i == kFields.end() ? std::string() : i->second;
        }
    };
}

struct SaveServer::Impl
{
    SocketLibrary kLibrary;
    std::string kGame, kSettings, kId, kName;
    int iPort = 0;
    Socket hListen = kNoSocket;
    std::atomic<bool> bStop{false};
    std::thread kAccept;
    std::unique_ptr<Announcer> pAnnouncer;

    std::mutex kLock;   // all below
    std::set<Socket> kOpen;
    int iThreads = 0;
    struct Device
    {
        std::string kName, kStamp;   // kStamp: the sync under way's folder in SaveSyncBackup
    };
    std::map<std::string, Device> kDevices;   // allowed, by key
    std::set<std::string> kDenied;
    Request kPending;                         // waiting for an answer
    bool bPendingTaken = false;
    std::vector<std::string> kNews;

    // --- Settings: this server's id and the devices it knows ---

    void Load()
    {
        std::ifstream f(fs::u8path(kSettings));
        for (std::string s; std::getline(f, s);)
        {
            if (!s.empty() && s.back() == '\r')
                s.pop_back();
            if (s.compare(0, 3, "id ") == 0 && IsKey(s.substr(3)))
                kId = s.substr(3);
            else if (s.compare(0, 7, "device ") == 0 && s.size() > 40 && IsKey(s.substr(7, 32)))
                kDevices[s.substr(7, 32)].kName = s.substr(40);
        }
    }

    void Save()
    {
        std::error_code ec;
        const fs::path kPath = fs::u8path(kSettings), kNew = fs::u8path(kSettings + ".new");
        {
            std::ofstream f(kNew, std::ios::binary | std::ios::trunc);
#ifndef _WIN32
            chmod(kNew.c_str(), 0600);   // the devices' keys
#endif
            f << "# ViblivionEverywhere's save sync. Remove a device's line to have it ask again.\nid " << kId << "\n";
            for (const auto& d : kDevices)
                f << "device " << d.first << " " << d.second.kName << "\n";
            if (!f.flush())
            {
                printf("save sync: can't write %s\n", kSettings.c_str());
                return;
            }
        }
        fs::rename(kNew, kPath, ec);
    }

    // --- HTTP ---

    static bool SendAll(Socket s, const char* p, size_t n)
    {
        while (n)
        {
#ifdef MSG_NOSIGNAL
            const int i = (int)send(s, p, (int)std::min<size_t>(n, 1 << 20), MSG_NOSIGNAL);
#else
            const int i = (int)send(s, p, (int)std::min<size_t>(n, 1 << 20), 0);
#endif
            if (i <= 0)
                return false;
            p += i;
            n -= (size_t)i;
        }
        return true;
    }

    static void SendReply(Socket s, const Reply& r)
    {
        const char* pReason = r.iStatus == 200 ? "OK" : r.iStatus == 202 ? "Accepted" : "Error";
        std::ifstream f;
        unsigned long long uiSize = r.kBody.size();
        if (!r.kFile.empty())
        {
            f.open(r.kFile, std::ios::binary);
            long long t;
            if (!f || !FileStat(r.kFile, t, uiSize))
                return SendReply(s, {404, "no such save\n"});
        }
        std::string kHead = "HTTP/1.1 " + std::to_string(r.iStatus) + " " + pReason + "\r\nContent-Type: " + r.kType +
                            "\r\nContent-Length: " + std::to_string(uiSize) + "\r\nConnection: close\r\nCache-Control: no-store\r\n" +
                            r.kHeaders + "\r\n";
        if (!SendAll(s, kHead.data(), kHead.size()))
            return;
        if (r.kFile.empty())
        {
            SendAll(s, r.kBody.data(), r.kBody.size());
            return;
        }
        std::vector<char> ac(1 << 16);
        while (uiSize)
        {
            f.read(ac.data(), (std::streamsize)std::min<unsigned long long>(ac.size(), uiSize));
            if (f.gcount() <= 0 || !SendAll(s, ac.data(), (size_t)f.gcount()))
                return;   // short of Content-Length: the device sees that it isn't whole
            uiSize -= (unsigned long long)f.gcount();
        }
    }

    // Reads the request's head; arRest is what came of the body with it.
    static bool ReadHead(Socket s, Head& arHead, std::string& arRest)
    {
        std::string k;
        size_t uiEnd;
        const auto kUntil = std::chrono::steady_clock::now() + std::chrono::seconds(15);
        while ((uiEnd = k.find("\r\n\r\n")) == std::string::npos)
        {
            char ac[4096];
            const int n = (int)recv(s, ac, sizeof(ac), 0);
            if (n <= 0 || k.size() > 16384 || std::chrono::steady_clock::now() > kUntil)
                return false;
            k.append(ac, (size_t)n);
        }
        arRest = k.substr(uiEnd + 4);
        std::istringstream f(k.substr(0, uiEnd));
        std::string kLine;
        std::getline(f, kLine);
        std::istringstream kFirst(kLine);
        if (!(kFirst >> arHead.kMethod >> arHead.kPath))
            return false;
        while (std::getline(f, kLine))
        {
            const size_t uiColon = kLine.find(':');
            if (uiColon == std::string::npos)
                continue;
            std::string v = kLine.substr(uiColon + 1);
            const size_t a = v.find_first_not_of(" \t"), b = v.find_last_not_of(" \t\r");
            arHead.kFields[Lower(kLine.substr(0, uiColon))] = a == std::string::npos ? std::string() : v.substr(a, b - a + 1);
        }
        return true;
    }

    Reply Pair(const std::string& akKey, const Head& akHead)
    {
        std::lock_guard<std::mutex> l(kLock);
        if (kDevices.count(akKey))
            return {200, "allowed\n"};
        if (kDenied.count(akKey) || (int)kDenied.size() >= kMaxDenied)
            return {403, "denied\n"};
        if (kPending.kKey.empty())
        {
            std::string kDevice;
            PercentDecode(akHead.Get("x-device-name"), kDevice);
            kPending = {akKey, Tidy(kDevice), Code(akKey)};
            bPendingTaken = false;
        }
        return {202, "waiting " + Code(akKey) + "\n"};   // another device's turn may come first
    }

    Reply List(const fs::path& akSaves)
    {
        Reply r;
        std::error_code ec;
        for (const fs::directory_entry& e : fs::directory_iterator(akSaves, ec))
        {
            const std::string k = e.path().filename().u8string();
            long long t;
            unsigned long long n;
            if (IsSaveName(k) && FileStat(e.path(), t, n) && n)
                r.kBody += std::to_string(t) + " " + std::to_string(n) + " " + k + "\n";
        }
        return r;
    }

    // Takes the body into a file beside the saves, then puts it in place at once: a save is never half there.
    Reply Put(Socket s, const Head& akHead, std::string akRest, const fs::path& akSaves, const std::string& akFile,
              const Device& akDevice)
    {
        const std::string kLength = akHead.Get("content-length"), kTime = akHead.Get("x-save-time");
        auto Digits = [](const std::string& k) {
            return !k.empty() && k.size() < 13 && k.find_first_not_of("0123456789") == std::string::npos;
        };
        if (!Digits(kLength) || !Digits(kTime))
            return {400, "needs Content-Length and X-Save-Time\n"};
        unsigned long long uiLeft = std::stoull(kLength);
        if (!uiLeft || uiLeft > kMaxSave || akRest.size() > uiLeft)
            return {413, "not a save's size\n"};
        std::error_code ec;
        fs::create_directories(akSaves, ec);
        const fs::path kTo = akSaves / fs::u8path(akFile), kPart = akSaves / fs::u8path(".sync-" + RandomHex() + ".part");
        struct Remove
        {
            fs::path k;
            ~Remove()
            {
                std::error_code e;
                fs::remove(k, e);
            }
        } kRemove{kPart};
        {
            std::ofstream f(kPart, std::ios::binary | std::ios::trunc);
            f.write(akRest.data(), (std::streamsize)akRest.size());
            uiLeft -= akRest.size();
            std::vector<char> ac(1 << 16);
            while (f && uiLeft)
            {
                const int n = (int)recv(s, ac.data(), (int)std::min<unsigned long long>(ac.size(), uiLeft), 0);
                if (n <= 0)
                    return {400, "the save didn't arrive whole\n"};
                f.write(ac.data(), n);
                uiLeft -= (unsigned long long)n;
            }
            f.close();
            if (!f)
                return {507, "couldn't write the save\n"};
        }
        SetFileTime(kPart, std::stoll(kTime));
        std::unique_lock<std::timed_mutex> kSaves(SavesLock(), std::chrono::seconds(5));
        if (!kSaves)
            return {503, "the saves are being synced here\n"};
        if (fs::exists(kTo, ec))
        {
            const fs::path kKeep = fs::u8path(gog::UserFolder(kGame) + "/SaveSyncBackup/" + akDevice.kStamp);
            fs::create_directories(kKeep, ec);
            fs::copy_file(kTo, kKeep / fs::u8path(akFile), fs::copy_options::overwrite_existing, ec);
            if (ec)
                return {507, "couldn't keep a copy of the save it replaces\n"};
        }
        fs::rename(kPart, kTo, ec);
        if (ec)
            return {507, "couldn't write the save\n"};
        return {200, "saved\n"};
    }

    Reply Handle(Socket s, const Head& akHead, const std::string& akRest)
    {
        const bool bGet = akHead.kMethod == "GET", bPost = akHead.kMethod == "POST", bPut = akHead.kMethod == "PUT";
        const std::string& kPath = akHead.kPath;
        if (bGet && kPath == "/")
            return {200, "<!doctype html><meta charset=utf-8><meta name=viewport content='width=device-width'>"
                         "<title>ViblivionEverywhere</title><body style='font:18px Georgia,serif;max-width:32em;margin:3em auto;"
                         "padding:0 1em;color:#512d17;background:#e9d7b3'><h1>Save sync is on</h1><p>ViblivionEverywhere is sharing "
                         "this computer's Oblivion saves with viblivion-mobile on this network. On your phone or tablet, open "
                         "the game's main or pause menu and tap <b>Sync saves</b>.</p>",
                    "text/html; charset=utf-8"};
        if (bGet && kPath == "/v1/info")
            return {200, "viblivion-save-sync 1\nid " + kId + "\nname " + kName + "\n"};
        const std::string kAuth = akHead.Get("authorization");
        const std::string kKey = kAuth.compare(0, 7, "Bearer ") == 0 ? kAuth.substr(7) : std::string();
        if (!IsKey(kKey))
            return {401, "needs a device's key\n"};
        if (bPost && kPath == "/v1/pair")
            return Pair(kKey, akHead);
        Device kDevice;
        {
            std::lock_guard<std::mutex> l(kLock);
            auto i = kDevices.find(kKey);
            if (i == kDevices.end())
                return {401, "not allowed yet\n"};
            if ((bGet && kPath == "/v1/saves") || i->second.kStamp.empty())   // a sync starts
            {
                char ac[32];
                const time_t t = time(nullptr);
                strftime(ac, sizeof(ac), "%Y-%m-%d %H-%M-%S", localtime(&t));
                i->second.kStamp = ac;
            }
            kDevice = i->second;
        }
        if (bPost && kPath == "/v1/done")
        {
            std::string kBody = akRest;
            const size_t uiWant = (size_t)std::min(64, std::max(0, atoi(akHead.Get("content-length").c_str())));
            char ac[64];
            for (int n; kBody.size() < uiWant && (n = (int)recv(s, ac, sizeof(ac), 0)) > 0;)
                kBody.append(ac, (size_t)n);
            unsigned uiGot = 0, uiSent = 0;
            if (sscanf(kBody.c_str(), "%u %u", &uiGot, &uiSent) != 2)
                return {400, "needs two numbers\n"};
            std::lock_guard<std::mutex> l(kLock);
            kNews.push_back("Saves synced with " + kDevice.kName + (uiGot + uiSent ? "." : ": nothing new."));
            return {200, "bye\n"};
        }
        const std::string kFolder = LocalSavesFolder(kGame);
        if (kFolder.empty())
            return {500, "no saves folder on this computer\n"};
        const fs::path kSaves = fs::u8path(kFolder);
        if (bGet && kPath == "/v1/saves")
            return List(kSaves);
        std::string kFile;
        if (kPath.compare(0, 10, "/v1/saves/") != 0 || !(bGet || bPut))
            return {404, "nothing here\n"};
        if (!PercentDecode(kPath.substr(10), kFile) || !IsSaveName(kFile))
            return {400, "not a save's name\n"};
        if (bPut)
            return Put(s, akHead, akRest, kSaves, kFile, kDevice);
        Reply r;
        r.kFile = kSaves / fs::u8path(kFile);
        r.kType = "application/octet-stream";
        return r;
    }

    void Serve(Socket s)
    {
        Head kHead;
        std::string kRest;
        if (ReadHead(s, kHead, kRest))
        {
            Reply r;
            try
            {
                r = Handle(s, kHead, kRest);
            }
            catch (const std::exception& e)   // a name this system can't hold
            {
                r = {400, std::string(e.what()) + "\n"};
            }
            SendReply(s, r);
            // Closing with some of the request unread resets the connection, and the reply is lost with it: let the
            // device finish first.
#ifdef _WIN32
            shutdown(s, SD_SEND);
#else
            shutdown(s, SHUT_WR);
#endif
            const auto kUntil = std::chrono::steady_clock::now() + std::chrono::seconds(10);
            std::vector<char> ac(1 << 16);
            while (!bStop && std::chrono::steady_clock::now() < kUntil && recv(s, ac.data(), (int)ac.size(), 0) > 0)
            {
            }
        }
    }

    void Accept()
    {
        while (!bStop)
        {
            if (PollSocket(hListen, 250) <= 0)
                continue;
            sockaddr_in kFrom = {};
            socklen_t iLength = sizeof(kFrom);
            const Socket s = accept(hListen, (sockaddr*)&kFrom, &iLength);
            if (s == kNoSocket)
                continue;
            KeepPrivate(s);
#ifdef _WIN32
            const DWORD kWait = 15000;
            u_long uiBlocking = 0;
            ioctlsocket(s, FIONBIO, &uiBlocking);
#else
            const struct timeval kWait = {15, 0};
#endif
            SetOption(s, SOL_SOCKET, SO_RCVTIMEO, kWait);
            SetOption(s, SOL_SOCKET, SO_SNDTIMEO, kWait);
#ifdef SO_NOSIGPIPE
            const int iOn = 1;
            SetOption(s, SOL_SOCKET, SO_NOSIGPIPE, iOn);
#endif
            std::lock_guard<std::mutex> l(kLock);
            if (!IsLocal(ntohl(kFrom.sin_addr.s_addr)) || iThreads >= kMaxConnections)
            {
                CloseSocket(s);
                continue;
            }
            ++iThreads;
            kOpen.insert(s);
            std::thread([this, s] {
                Serve(s);
                std::lock_guard<std::mutex> l2(kLock);
                kOpen.erase(s);
                CloseSocket(s);
                --iThreads;
            }).detach();
        }
    }
};

SaveServer::SaveServer(const std::string& akGame) : p(new Impl)
{
    p->kGame = akGame;
    p->kSettings = gog::UserFolder(akGame) + "/SaveSync.txt";
    p->kName = ComputerName();
    p->Load();
    if (p->kId.empty())
    {
        p->kId = RandomHex();
        p->Save();
    }
    p->hListen = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (p->hListen == kNoSocket)
        throw Failure("Save sync: no network.");
    KeepPrivate(p->hListen);
#ifndef _WIN32   // Windows would share the port with whoever has it
    const int iOn = 1;
    SetOption(p->hListen, SOL_SOCKET, SO_REUSEADDR, iOn);
#endif
    sockaddr_in kHere = {};
    kHere.sin_family = AF_INET;
    kHere.sin_addr.s_addr = htonl(INADDR_ANY);
    const char* pPort = getenv("VE_SAVE_SERVER_PORT");   // the tests: 0, any
    bool bOpen = false;
    for (int iTry : {pPort ? atoi(pPort) : kUsualPort, 0})
    {
        kHere.sin_port = htons((unsigned short)iTry);
        if ((bOpen = !bind(p->hListen, (sockaddr*)&kHere, sizeof(kHere))))
            break;
    }
    socklen_t iLength = sizeof(kHere);
    if (!bOpen || listen(p->hListen, 16) || getsockname(p->hListen, (sockaddr*)&kHere, &iLength))
    {
        CloseSocket(p->hListen);
        throw Failure("Save sync: couldn't open a port for it.");
    }
    p->iPort = ntohs(kHere.sin_port);
    Impl* pImpl = p.get();
    p->kAccept = std::thread([pImpl] { pImpl->Accept(); });
    p->pAnnouncer.reset(new Announcer(kService, p->kName, p->kId, p->iPort));
}

SaveServer::~SaveServer()
{
    p->pAnnouncer.reset();
    p->bStop = true;
    p->kAccept.join();
    CloseSocket(p->hListen);
    for (;;)   // the connections still open end now
    {
        {
            std::lock_guard<std::mutex> l(p->kLock);
            if (!p->iThreads)
                break;
            for (Socket s : p->kOpen)
                ShutSocket(s);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

int SaveServer::Port() const { return p->iPort; }

bool SaveServer::TakeRequest(Request& akRequest)
{
    std::lock_guard<std::mutex> l(p->kLock);
    if (p->kPending.kKey.empty() || p->bPendingTaken)
        return false;
    p->bPendingTaken = true;
    akRequest = p->kPending;
    return true;
}

void SaveServer::Answer(const std::string& akKey, bool abAllow)
{
    std::lock_guard<std::mutex> l(p->kLock);
    if (p->kPending.kKey != akKey)
        return;
    if (abAllow)
    {
        p->kDevices[akKey].kName = p->kPending.kName;
        p->Save();
    }
    else
        p->kDenied.insert(akKey);
    p->kPending = Request();
}

bool SaveServer::TakeNews(std::string& akNews)
{
    std::lock_guard<std::mutex> l(p->kLock);
    if (p->kNews.empty())
        return false;
    akNews = p->kNews.front();
    p->kNews.erase(p->kNews.begin());
    return true;
}
}
