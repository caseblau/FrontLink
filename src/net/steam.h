// Steam as a transport, and Steam friends as a way to find a host.
//
// MiusPlayer used the old ISteamNetworking v006 (SendP2PPacket / ReadP2PPacket), deprecated by Valve: datagrams went
// straight between the players' PCs when they could, and every Steam peer was folded into a sockaddr_in with a made-up
// address family. Its Steam traffic only flowed while a UDP socket happened to be open, and a host re-accepted every
// friend who played the game every 3 s, in case one of them was the player it waited for.
//
// Here (ISteamNetworkingMessages, through the game's own steam_api64.dll, already started by the game):
//   * traffic goes over Valve's relays: nobody's IP address reaches the other players, no port to forward;
//   * a session request is answered by a rule: the host takes anyone (its own handshake - version, build, password -
//     decides who plays), a joining game only its host. A stranger's datagrams never reach the joining game;
//   * a broken session restarts by itself (the battle program starting after the menu one is a new process);
//   * the host serves UDP and Steam players at once (MultiTransport), each address saying which it is.
//
// SteamApi (engine/steam_api.*) is the real ISteamMessages / ISteamPresence; tests use an in-process stand-in.
#pragma once
#include "transport.h"
#include <set>
#include <string>
#include <vector>

namespace fl {

// ---------------------------------------------------------------- what the transport needs from Steam
class ISteamMessages {
public:
    virtual ~ISteamMessages() {}
    virtual u64 self_id() const = 0;
    virtual bool send(u64 to, const u8 *data, size_t size) = 0;          // unreliable, no delay, restarts a broken session
    virtual int receive(u64 &from, u8 *buf, size_t cap) = 0;             // one message; -1: nothing waiting
    virtual bool next_request(u64 &who) = 0;                             // a peer asking to open a session with us
    virtual bool accept(u64 who) = 0;
    virtual void close(u64 who) = 0;
};

class SteamTransport : public ITransport {
public:
    struct Stats { u64 sent = 0, received = 0, accepted = 0, refused = 0, too_big = 0, send_failed = 0; };
    static const size_t kMaxDatagram = 1200;      // the connection's mtu; bigger unreliable messages would be split

    explicit SteamTransport(ISteamMessages *steam) : steam_(steam) {}
    ~SteamTransport() override;
    void accept_anyone() { anyone_ = true; only_ = 0; }          // host
    void accept_only(u64 host) { anyone_ = false; only_ = host; } // joining game

    bool send(const Address &to, const u8 *data, size_t size) override;
    int receive(Address &from, u8 *buf, size_t cap) override;
    Address local_address() const override { return Address::steam(steam_->self_id()); }
    void forget(const Address &a) override;
    const Stats &stats() const { return stats_; }

private:
    void answer_requests();
    ISteamMessages *steam_;
    bool anyone_ = false;
    u64 only_ = 0;
    std::set<u64> peers_;          // sessions this transport opened or took: closed when it goes
    Stats stats_;
};

// ---------------------------------------------------------------- several transports as one (a host on UDP and Steam)
class MultiTransport : public ITransport {
public:
    void add(ITransport *t, Address::Kind kind) { parts_.push_back({ t, kind }); }
    bool send(const Address &to, const u8 *data, size_t size) override;
    int receive(Address &from, u8 *buf, size_t cap) override;     // takes from each in turn, so none starves another
    Address local_address() const override { return parts_.empty() ? Address() : parts_[0].t->local_address(); }
    void forget(const Address &a) override { for (auto &p : parts_) if (p.kind == a.kind) p.t->forget(a); }

private:
    struct Part { ITransport *t; Address::Kind kind; };
    std::vector<Part> parts_;
    size_t next_ = 0;
};

// ---------------------------------------------------------------- finding a host among Steam friends
struct SteamHost {
    u64 id = 0;
    std::string name, what;        // what: "skirmish", "mission", "operation"
};

class ISteamPresence {
public:
    virtual ~ISteamPresence() {}
    virtual std::string my_name() = 0;
    virtual void announce(const std::string &what) = 0;       // "": not hosting any more
    virtual std::vector<SteamHost> hosts() = 0;               // friends in this game hosting a FrontLink game of ours
    virtual bool take_join_request(u64 &host) = 0;            // the player chose "Join game" on a friend in Steam
    // the host: Steam's overlay dialog to invite friends; one who accepts is started (or, already playing, joins) as
    // by "Join game". False: not there (an older Steam, the overlay off, not hosting)
    virtual bool can_invite() { return false; }
    virtual bool invite() { return false; }
};

// The rich-presence texts. Key "frontlink": "<protocol version> <what>", so a friend with another FrontLink version is
// not listed. Steam's own key "connect": the command line Steam starts the game with when a friend chooses "Join
// game" - a whole program line, as the engine quits on any other ("<program>, <arguments>").
const char *const kPresenceKey = "frontlink";
std::string presence_text(u16 version, const std::string &what);
bool parse_presence(const char *text, u16 version, std::string &what);
std::string connect_text(const std::string &program, u64 host);
bool parse_join(const char *text, u64 &host);            // finds "+fl_join=steam:<id>" in a command line or connect text

}  // namespace fl
