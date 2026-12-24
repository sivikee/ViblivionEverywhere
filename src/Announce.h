// Announces a TCP service on the local network with DNS-SD over multicast DNS: the system's responder on a Mac, a small
// one of its own elsewhere (Windows and Linux have none that is always there).
#pragma once

#include <memory>
#include <string>

namespace ve
{
    class Announcer
    {
    public:
        // akType "_name._tcp"; akName is what people see; akId goes in the TXT record as id=.
        Announcer(const std::string& akType, const std::string& akName, const std::string& akId, int aiPort);
        ~Announcer();
        Announcer(const Announcer&) = delete;
        Announcer& operator=(const Announcer&) = delete;

    private:
        struct Impl;
        std::unique_ptr<Impl> p;
    };
}
