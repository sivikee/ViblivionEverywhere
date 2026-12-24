// Save sync over the local network: while the launcher runs, a small web server offers this computer's saves to
// viblivion-mobile, whose menus have a Sync saves button. It is announced with DNS-SD (Bonjour) as _viblivion-save._tcp.
// A device's first sync has to be allowed here; the server remembers it from then on.
//
// HTTP/1.1, one request per connection, plain text (the client is viblivion-mobile's src/Port/Mobile/SaveSync.cpp):
//   GET  /                 a page that says what this is
//   GET  /v1/info          "viblivion-save-sync 1", "id <hex>", "name <computer>", a line each
//   POST /v1/pair          asks to be allowed: 200 allowed, 202 "waiting <code>" (ask again), 403 denied. X-Device-Name:
//                          the device's name, percent-encoded
//   GET  /v1/saves         a line for each file: "<time, Unix seconds> <bytes> <name>"
//   GET  /v1/saves/<name>  the file (the name percent-encoded)
//   PUT  /v1/saves/<name>  writes it, with X-Save-Time as its time; the file it replaces is kept in SaveSyncBackup
//   POST /v1/done          the device is through: "<files it got> <files it sent>"
// All but the first two take "Authorization: Bearer <32 hex digits>", the device's own key.
#pragma once

#include <memory>
#include <string>

namespace ve
{
    class SaveServer
    {
    public:
        // Serves the saves of the game in akGame. Throws gog::Failure when no port can be opened.
        explicit SaveServer(const std::string& akGame);
        ~SaveServer();
        SaveServer(const SaveServer&) = delete;
        SaveServer& operator=(const SaveServer&) = delete;

        int Port() const;
        // A new device waits to be allowed: its key, its name and the code it shows too. Each is returned once.
        struct Request
        {
            std::string kKey, kName, kCode;
        };
        bool TakeRequest(Request& akRequest);
        void Answer(const std::string& akKey, bool abAllow);
        // What a device's finished sync did, for the player; false when there is nothing new.
        bool TakeNews(std::string& akNews);

    private:
        struct Impl;
        std::unique_ptr<Impl> p;
    };
}
