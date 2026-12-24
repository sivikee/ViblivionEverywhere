#include "Announce.h"
#include "Sockets.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>

#ifdef __APPLE__
#include <dns_sd.h>
#endif

namespace ve
{
namespace
{
    const int kPtr = 12, kTxt = 16, kA = 1, kSrv = 33, kAny = 255;
    const uint32_t kMulticast = 0xE00000FB;   // 224.0.0.251
    const int kMdnsPort = 5353;

    struct Interface
    {
        uint32_t uiAddress, uiMask;   // host order
        bool operator==(const Interface& o) const { return uiAddress == o.uiAddress && uiMask == o.uiMask; }
    };

    // This computer's IPv4 addresses on networks that carry multicast, loopback left out.
    std::vector<Interface> Interfaces()
    {
        std::vector<Interface> k;
#ifdef _WIN32
        ULONG uiSize = 32768;
        std::vector<char> kBuffer(uiSize);
        const ULONG uiFlags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
        ULONG uiResult = GetAdaptersAddresses(AF_INET, uiFlags, nullptr, (IP_ADAPTER_ADDRESSES*)kBuffer.data(), &uiSize);
        if (uiResult == ERROR_BUFFER_OVERFLOW)
        {
            kBuffer.resize(uiSize);
            uiResult = GetAdaptersAddresses(AF_INET, uiFlags, nullptr, (IP_ADAPTER_ADDRESSES*)kBuffer.data(), &uiSize);
        }
        if (uiResult != NO_ERROR)
            return k;
        for (auto* p = (IP_ADAPTER_ADDRESSES*)kBuffer.data(); p; p = p->Next)
        {
            if (p->OperStatus != IfOperStatusUp || p->IfType == IF_TYPE_SOFTWARE_LOOPBACK || (p->Flags & IP_ADAPTER_NO_MULTICAST))
                continue;
            for (auto* a = p->FirstUnicastAddress; a; a = a->Next)
            {
                const int iBits = std::min<int>(32, a->OnLinkPrefixLength);
                k.push_back({ntohl(((sockaddr_in*)a->Address.lpSockaddr)->sin_addr.s_addr),
                             iBits ? 0xFFFFFFFFu << (32 - iBits) : 0u});
            }
        }
#else
        struct ifaddrs* pList = nullptr;
        if (getifaddrs(&pList))
            return k;
        for (struct ifaddrs* p = pList; p; p = p->ifa_next)
            if (p->ifa_addr && p->ifa_addr->sa_family == AF_INET && p->ifa_netmask && (p->ifa_flags & IFF_UP) &&
                (p->ifa_flags & IFF_MULTICAST) && !(p->ifa_flags & IFF_LOOPBACK))
                k.push_back({ntohl(((struct sockaddr_in*)p->ifa_addr)->sin_addr.s_addr),
                             ntohl(((struct sockaddr_in*)p->ifa_netmask)->sin_addr.s_addr)});
        freeifaddrs(pList);
#endif
        return k;
    }

    // --- DNS messages: names are lists of labels ---

    typedef std::vector<std::string> Name;

    bool SameName(const Name& a, const Name& b)
    {
        auto Same = [](const std::string& x, const std::string& y) {
            return x.size() == y.size() && std::equal(x.begin(), x.end(), y.begin(), [](unsigned char c, unsigned char d) {
                       return (c >= 'A' && c <= 'Z' ? c + 32 : c) == (d >= 'A' && d <= 'Z' ? d + 32 : d);
                   });
        };
        return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), Same);
    }

    // The name at arAt, which moves past it; false when the message is malformed.
    bool ReadName(const std::string& akMessage, size_t& arAt, Name& arName)
    {
        size_t uiAt = arAt;
        bool bJumped = false;
        for (int iSteps = 0; iSteps < 64; ++iSteps)
        {
            if (uiAt >= akMessage.size())
                return false;
            const unsigned uiLength = (unsigned char)akMessage[uiAt];
            if ((uiLength & 0xC0) == 0xC0)
            {
                if (uiAt + 1 >= akMessage.size())
                    return false;
                if (!bJumped)
                    arAt = uiAt + 2;
                bJumped = true;
                uiAt = (uiLength & 0x3F) << 8 | (unsigned char)akMessage[uiAt + 1];
                continue;
            }
            if (uiLength > 63 || uiAt + 1 + uiLength > akMessage.size())
                return false;
            if (!uiLength)
            {
                if (!bJumped)
                    arAt = uiAt + 1;
                return true;
            }
            arName.push_back(akMessage.substr(uiAt + 1, uiLength));
            uiAt += 1 + uiLength;
        }
        return false;
    }

    void Put16(std::string& arOut, unsigned n)
    {
        arOut += (char)(n >> 8);
        arOut += (char)n;
    }
    void Put32(std::string& arOut, uint32_t n)
    {
        Put16(arOut, n >> 16);
        Put16(arOut, n & 0xFFFF);
    }
    std::string Pack(const Name& akName)
    {
        std::string k;
        for (const std::string& s : akName)
            k += (char)s.size() + s;
        return k + '\0';
    }
    unsigned Get16(const std::string& k, size_t i) { return (unsigned char)k[i] << 8 | (unsigned char)k[i + 1]; }
}

struct Announcer::Impl
{
    SocketLibrary kLibrary;
    Name kType, kInstance, kHost;
    std::string kId;
    int iPort = 0;
    std::atomic<bool> bStop{false};
    std::thread kThread;
    Socket hSocket = kNoSocket;
    std::vector<Interface> kInterfaces;
#ifdef __APPLE__
    DNSServiceRef pService = nullptr;
#endif

    // The records: what the service is, where, and this computer's address on akInterface. A plain resolver's query
    // (not from port 5353) gets its question back, short lives and no cache-flush bits (RFC 6762, 6.7).
    std::string Answer(const Interface& akInterface, uint32_t auiTtl, bool abLegacy, unsigned auiId, const std::string& akQuestion)
    {
        const unsigned uiFlush = abLegacy ? 1 : 0x8001;
        std::string k;
        Put16(k, abLegacy ? auiId : 0);
        Put16(k, 0x8400);
        Put16(k, akQuestion.empty() ? 0 : 1);
        Put16(k, 4);
        Put32(k, 0);
        k += akQuestion;
        auto Record = [&](const Name& akName, int aiType, unsigned auiClass, const std::string& akData) {
            k += Pack(akName);
            Put16(k, aiType);
            Put16(k, auiClass);
            Put32(k, auiTtl);
            Put16(k, (unsigned)akData.size());
            k += akData;
        };
        Record(kType, kPtr, 1, Pack(kInstance));
        std::string kData;
        Put32(kData, 0);   // priority, weight
        Put16(kData, iPort);
        Record(kInstance, kSrv, uiFlush, kData + Pack(kHost));
        const std::string kText = "id=" + kId;
        Record(kInstance, kTxt, uiFlush, (char)kText.size() + kText);
        kData.clear();
        Put32(kData, akInterface.uiAddress);
        Record(kHost, kA, uiFlush, kData);
        return k;
    }

    void Send(const std::string& akMessage, uint32_t auiTo, int aiPort)
    {
        sockaddr_in kTo = {};
        kTo.sin_family = AF_INET;
        kTo.sin_addr.s_addr = htonl(auiTo);
        kTo.sin_port = htons((unsigned short)aiPort);
        sendto(hSocket, akMessage.data(), (int)akMessage.size(), 0, (sockaddr*)&kTo, sizeof(kTo));
    }

    void Multicast(uint32_t auiTtl)
    {
        for (const Interface& i : kInterfaces)
        {
            in_addr kFrom;
            kFrom.s_addr = htonl(i.uiAddress);
            SetOption(hSocket, IPPROTO_IP, IP_MULTICAST_IF, kFrom);
            Send(Answer(i, auiTtl, false, 0, std::string()), kMulticast, kMdnsPort);
        }
    }

    // Joins the group on every network there is now; true when they changed (Wi-Fi came up).
    bool Join()
    {
        std::vector<Interface> k = Interfaces();
        if (k == kInterfaces)
            return false;
        for (const Interface& i : k)
        {
            ip_mreq kGroup = {};
            kGroup.imr_multiaddr.s_addr = htonl(kMulticast);
            kGroup.imr_interface.s_addr = htonl(i.uiAddress);
            SetOption(hSocket, IPPROTO_IP, IP_ADD_MEMBERSHIP, kGroup);   // fails when already in it: fine
        }
        kInterfaces = k;
        return true;
    }

    // Whether a question in akMessage is for this service; arQuestion is that question as it came.
    bool Asked(const std::string& akMessage, std::string& arQuestion)
    {
        if (akMessage.size() < 12 || (akMessage[2] & 0x80))
            return false;
        size_t uiAt = 12;
        for (unsigned n = Get16(akMessage, 4); n; --n)
        {
            Name kName;
            if (!ReadName(akMessage, uiAt, kName) || uiAt + 4 > akMessage.size())
                return false;
            const int iType = (int)Get16(akMessage, uiAt);
            uiAt += 4;
            const bool bAny = iType == kAny;
            if ((SameName(kName, kType) && (bAny || iType == kPtr)) ||
                (SameName(kName, kInstance) && (bAny || iType == kSrv || iType == kTxt)) ||
                (SameName(kName, kHost) && (bAny || iType == kA)))
            {
                arQuestion = Pack(kName);
                Put16(arQuestion, iType);
                Put16(arQuestion, 1);
                return true;
            }
        }
        return false;
    }

    void Run()
    {
        using Clock = std::chrono::steady_clock;
        auto kNextLook = Clock::now();
        int iAnnounce = 0;
        while (!bStop)
        {
            if (Clock::now() >= kNextLook)
            {
                if (Join())
                    iAnnounce = 2;
                if (iAnnounce)
                {
                    Multicast(120);
                    --iAnnounce;
                }
                kNextLook = Clock::now() + std::chrono::seconds(iAnnounce ? 1 : 15);
            }
            if (PollSocket(hSocket, 250) <= 0)
                continue;
            char ac[9000];
            sockaddr_in kFrom = {};
            socklen_t iLength = sizeof(kFrom);
            const int n = (int)recvfrom(hSocket, ac, sizeof(ac), 0, (sockaddr*)&kFrom, &iLength);
            std::string kMessage(ac, n > 0 ? n : 0), kQuestion;
            if (!Asked(kMessage, kQuestion))
                continue;
            if (ntohs(kFrom.sin_port) == kMdnsPort)
            {
                Multicast(120);
                continue;
            }
            const uint32_t uiFrom = ntohl(kFrom.sin_addr.s_addr);
            for (const Interface& i : kInterfaces)
                if ((i.uiAddress & i.uiMask) == (uiFrom & i.uiMask))
                {
                    Send(Answer(i, 10, true, Get16(kMessage, 0), kQuestion), uiFrom, ntohs(kFrom.sin_port));
                    break;
                }
        }
        Multicast(0);   // gone
    }
};

Announcer::Announcer(const std::string& akType, const std::string& akName, const std::string& akId, int aiPort) : p(new Impl)
{
#ifdef __APPLE__
    if (!getenv("VE_OWN_MDNS"))   // the tests: the responder the other systems use
    {
        const std::string kText = "id=" + akId;
        const std::string kRecord = (char)kText.size() + kText;
        if (DNSServiceRegister(&p->pService, 0, 0, akName.c_str(), akType.c_str(), nullptr, nullptr,
                               htons((uint16_t)aiPort), (uint16_t)kRecord.size(), kRecord.data(), nullptr, nullptr))
            p->pService = nullptr;
        return;
    }
#endif
    const size_t uiDot = akType.find('.');
    p->kType = {akType.substr(0, uiDot), akType.substr(uiDot + 1), "local"};
    p->kInstance = p->kType;
    size_t uiEnd = std::min<size_t>(63, akName.size());
    while (uiEnd < akName.size() && uiEnd && ((unsigned char)akName[uiEnd] & 0xC0) == 0x80)   // whole UTF-8 characters
        --uiEnd;
    p->kInstance.insert(p->kInstance.begin(), akName.substr(0, uiEnd));
    p->kHost = {"viblivion-" + akId.substr(0, 12), "local"};
    p->kId = akId;
    p->iPort = aiPort;
    p->hSocket = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (p->hSocket == kNoSocket)
        return;
    KeepPrivate(p->hSocket);
    const int iOn = 1;
    SetOption(p->hSocket, SOL_SOCKET, SO_REUSEADDR, iOn);
#ifdef SO_REUSEPORT
    SetOption(p->hSocket, SOL_SOCKET, SO_REUSEPORT, iOn);
#endif
#ifdef _WIN32
    const DWORD uiTtl = 255;
#else
    const unsigned char uiTtl = 255;
#endif
    SetOption(p->hSocket, IPPROTO_IP, IP_MULTICAST_TTL, uiTtl);
    sockaddr_in kHere = {};
    kHere.sin_family = AF_INET;
    kHere.sin_addr.s_addr = htonl(INADDR_ANY);
    kHere.sin_port = htons(kMdnsPort);
    if (bind(p->hSocket, (sockaddr*)&kHere, sizeof(kHere)))
        return;
    Impl* pImpl = p.get();
    p->kThread = std::thread([pImpl] { pImpl->Run(); });
}

Announcer::~Announcer()
{
    p->bStop = true;
    if (p->kThread.joinable())
        p->kThread.join();
    if (p->hSocket != kNoSocket)
        CloseSocket(p->hSocket);
#ifdef __APPLE__
    if (p->pService)
        DNSServiceRefDeallocate(p->pService);
#endif
}
}
