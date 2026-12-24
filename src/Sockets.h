// BSD sockets and Winsock under one set of names. Only for .cpp files.
#pragma once

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <windows.h>
typedef SOCKET Socket;
const Socket kNoSocket = INVALID_SOCKET;
inline void CloseSocket(Socket s) { closesocket(s); }
inline void ShutSocket(Socket s) { shutdown(s, SD_BOTH); }
inline int PollSocket(Socket s, int aiMs)
{
    WSAPOLLFD k = {s, POLLRDNORM, 0};
    return WSAPoll(&k, 1, aiMs);
}
struct SocketLibrary
{
    SocketLibrary()
    {
        WSADATA k;
        WSAStartup(MAKEWORD(2, 2), &k);
    }
    ~SocketLibrary() { WSACleanup(); }
};
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
typedef int Socket;
const Socket kNoSocket = -1;
inline void CloseSocket(Socket s) { close(s); }
inline void ShutSocket(Socket s) { shutdown(s, SHUT_RDWR); }
inline int PollSocket(Socket s, int aiMs)
{
    struct pollfd k = {s, POLLIN, 0};
    return poll(&k, 1, aiMs);
}
struct SocketLibrary
{
};
#endif

// Not passed on to programs the launcher starts (the game would keep the port open).
inline void KeepPrivate(Socket s)
{
#ifdef _WIN32
    SetHandleInformation((HANDLE)s, HANDLE_FLAG_INHERIT, 0);
#else
    fcntl(s, F_SETFD, FD_CLOEXEC);
#endif
}

template <class T>
inline bool SetOption(Socket s, int aiLevel, int aiName, const T& akValue)
{
    return setsockopt(s, aiLevel, aiName, (const char*)&akValue, sizeof(akValue)) == 0;
}
