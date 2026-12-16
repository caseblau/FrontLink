#include "steam.h"
#include "../core/log.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

namespace fl {

// ---------------------------------------------------------------- SteamTransport
SteamTransport::~SteamTransport()
{
    // Closing throws away what is still on its way out: the goodbye was lost, and the other game waited 8 s for an answer
    // and then kept the place for a player who had left.
    if (!peers_.empty()) std::this_thread::sleep_for(std::chrono::milliseconds(120));
    for (u64 p : peers_) steam_->close(p);
}

void SteamTransport::forget(const Address &a)
{
    if (a.kind == Address::Steam && peers_.erase(a.id)) steam_->close(a.id);
}

void SteamTransport::answer_requests()
{
    u64 who = 0;
    while (steam_->next_request(who)) {
        if (anyone_ || (only_ && who == only_)) {
            if (steam_->accept(who)) {
                peers_.insert(who);
                stats_.accepted++;
                FL_INFO("steam: session with %llu accepted", (unsigned long long)who);
            }
        } else {
            stats_.refused++;
            FL_DEBUG("steam: session request from %llu refused (not our host)", (unsigned long long)who);
        }
    }
}

bool SteamTransport::send(const Address &to, const u8 *data, size_t size)
{
    if (to.kind != Address::Steam || !to.id) return false;
    if (size > kMaxDatagram) { stats_.too_big++; return false; }
    if (!steam_->send(to.id, data, size)) { stats_.send_failed++; return false; }
    peers_.insert(to.id);            // sending opens (or accepts) the session with that peer
    stats_.sent++;
    return true;
}

int SteamTransport::receive(Address &from, u8 *buf, size_t cap)
{
    answer_requests();
    for (;;) {
        u64 who = 0;
        int n = steam_->receive(who, buf, cap);
        if (n < 0) return -1;
        if (!anyone_ && who != only_) { stats_.refused++; continue; }      // a session this game opened to someone else
        stats_.received++;
        from = Address::steam(who);
        return n;
    }
}

// ---------------------------------------------------------------- MultiTransport
bool MultiTransport::send(const Address &to, const u8 *data, size_t size)
{
    for (auto &p : parts_) if (p.kind == to.kind) return p.t->send(to, data, size);
    return false;
}

int MultiTransport::receive(Address &from, u8 *buf, size_t cap)
{
    for (size_t i = 0; i < parts_.size(); i++) {
        Part &p = parts_[(next_ + i) % parts_.size()];
        int n = p.t->receive(from, buf, cap);
        if (n >= 0) {
            next_ = (next_ + i + 1) % parts_.size();
            return n;
        }
    }
    return -1;
}

// ---------------------------------------------------------------- presence texts
std::string presence_text(u16 version, const std::string &what)
{
    if (what.empty()) return std::string();
    char buf[64];
    sprintf_s(buf, "%u %.40s", version, what.c_str());
    return buf;
}

bool parse_presence(const char *text, u16 version, std::string &what)
{
    if (!text || !*text) return false;
    char *end = nullptr;
    unsigned long v = strtoul(text, &end, 10);
    if (end == text || *end != ' ' || v != version) return false;
    what = end + 1;
    if (what.empty() || what.size() > 40) return false;
    for (char c : what) if (c < 'a' || c > 'z') return false;
    return true;
}

std::string connect_text(const std::string &program, u64 host)
{
    char buf[64];
    sprintf_s(buf, ", +fl_join=steam:%llu", (unsigned long long)host);
    return program + buf;
}

bool parse_join(const char *text, u64 &host)
{
    if (!text) return false;
    const char *p = strstr(text, "+fl_join=steam:");
    if (!p) return false;
    p += 15;
    if (*p < '0' || *p > '9') return false;
    host = strtoull(p, nullptr, 10);
    return host != 0;
}

}  // namespace fl
