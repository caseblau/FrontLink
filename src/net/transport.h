// Transports move datagrams; everything above them (handshake, reliability, channels) is the same for all of them.
// MiusPlayer folded Steam ids into a sockaddr with a fake address family; here an Address says what it is.
//
//   UdpTransport       a plain UDP socket (default port 1943, the one the engine's own network settings name)
//   LoopbackHub        in-process datagrams between endpoints - tests, and two sessions inside one test binary
//   SimTransport       wraps any transport with latency / jitter / loss / duplication / bandwidth, for testing a bad line
//   SteamTransport     ISteamNetworkingMessages via the game's own steam_api64.dll (steam.h); MultiTransport: UDP + Steam
#pragma once
#include "../core/types.h"
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace fl {

struct Address {
    enum Kind : u8 { None, IPv4, Loopback, Steam };
    Kind kind = None;
    u8 ip[4] = {};
    u16 port = 0;
    u64 id = 0;           // Steam id or loopback endpoint id

    static Address ipv4(u8 a, u8 b, u8 c, u8 d, u16 port);
    static Address loopback(u64 id);
    static Address steam(u64 steam_id);
    // "1.2.3.4", "1.2.3.4:1943", "host.name:1943" (resolved now), "steam:<Steam id>"
    static bool parse(const char *text, u16 default_port, Address &out);

    bool valid() const { return kind != None; }
    std::string str() const;
    bool operator==(const Address &o) const;
    bool operator!=(const Address &o) const { return !(*this == o); }
    size_t hash_bytes(u8 out[16]) const;     // a canonical byte form, for keyed hashes (connect cookies)
};

class ITransport {
public:
    virtual ~ITransport() {}
    virtual bool send(const Address &to, const u8 *data, size_t size) = 0;
    // one datagram into buf; returns its size, or -1 when nothing is waiting
    virtual int receive(Address &from, u8 *buf, size_t cap) = 0;
    virtual Address local_address() const = 0;
    // the game at this address is gone: whatever the transport holds open to it is closed (Steam), so that its next program
    // gets through at once
    virtual void forget(const Address &) {}
};

class UdpTransport : public ITransport {
public:
    UdpTransport();
    ~UdpTransport() override;
    bool open(u16 port);                     // 0: any free port
    void close();
    bool allow_broadcast();                  // sends to 255.255.255.255 too (finding games on the LAN)
    bool send(const Address &to, const u8 *data, size_t size) override;
    int receive(Address &from, u8 *buf, size_t cap) override;
    Address local_address() const override { return local_; }

private:
    uintptr_t sock_;
    Address local_;
};

// ---------------------------------------------------------------- in-process loopback
class LoopbackHub;
class LoopbackTransport : public ITransport {
public:
    bool send(const Address &to, const u8 *data, size_t size) override;
    int receive(Address &from, u8 *buf, size_t cap) override;
    Address local_address() const override { return self_; }

private:
    friend class LoopbackHub;
    struct Datagram { Address from; std::vector<u8> bytes; };
    LoopbackHub *hub_ = nullptr;
    Address self_;
    std::deque<Datagram> inbox_;
};

class LoopbackHub {
public:
    LoopbackTransport *create(u64 id);
    void deliver(const Address &from, const Address &to, const u8 *data, size_t size);

private:
    std::vector<std::unique_ptr<LoopbackTransport>> endpoints_;
};

// ---------------------------------------------------------------- simulated network conditions
struct LinkConditions {
    double latency = 0;       // one way, seconds
    double jitter = 0;        // +- seconds, uniformly
    double loss = 0;          // 0..1
    double duplicate = 0;     // 0..1
    double kbps = 0;          // bottleneck bandwidth in kilobytes per second, 0: unlimited
    // bursts (Gilbert-Elliott): each datagram, a good line turns bad with burst_enter, a bad one good again with
    // burst_leave; while bad, burst_loss of the datagrams are lost (on top of `loss`). Wi-fi and busy lines lose in runs.
    double burst_enter = 0, burst_leave = 0.25, burst_loss = 0.8;
};

class SimTransport : public ITransport {
public:
    // clock: where "now" comes from (tests pass their own, the game passes now_seconds)
    SimTransport(ITransport *inner, std::function<double()> clock, u32 seed = 1);
    void set_conditions(const LinkConditions &c) { cond_ = c; }
    // nothing sent to this address arrives (one player's line cut, the others' kept)
    void cut(const Address &to, bool cut_it)
    {
        for (size_t i = 0; i < cut_.size(); i++) if (cut_[i] == to) { if (!cut_it) cut_.erase(cut_.begin() + i); return; }
        if (cut_it) cut_.push_back(to);
    }
    bool send(const Address &to, const u8 *data, size_t size) override;
    int receive(Address &from, u8 *buf, size_t cap) override;
    Address local_address() const override { return inner_->local_address(); }
    void forget(const Address &a) override { inner_->forget(a); }
    u64 dropped() const { return dropped_; }

private:
    struct Pending { double at; Address to; std::vector<u8> bytes; };
    void pump();
    double random01();
    ITransport *inner_;
    std::function<double()> clock_;
    LinkConditions cond_;
    std::vector<Pending> queue_;
    double link_free_at_ = 0;
    u32 rng_;
    u64 dropped_ = 0;
    bool bad_ = false;        // in a burst
    std::vector<Address> cut_;
};

}  // namespace fl
