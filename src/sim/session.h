// A multiplayer session: the host's or a client's side of one game. Owns the endpoint, the authority rules and the
// systems; knows nothing about the engine (the world is an IWorld), so the same code runs in the game and in tests.
#pragma once
#include "authority.h"
#include "system.h"
#include "../net/endpoint.h"
#include "../net/serialize.h"
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace fl {

struct SessionConfig {
    Role role = Role::Offline;
    double net_hz = 30;                 // network ticks a second
    ServerConfig server;                // host
    ClientConfig client;                // client
    Address host_address;               // client
    double first_connect_patience = 0;  // client: seconds to keep trying before the first connection (the host's battle may
                                        // still be loading when the lobby starts this one); 0: one try
};

class Session {
public:
    Session(ITransport *transport, IWorld *world, const SessionConfig &cfg);
    ~Session();

    template <class T, class... A> T *add_system(A &&...args)
    {
        systems_.emplace_back(new T(std::forward<A>(args)...));
        return (T *)systems_.back().get();
    }
    template <class T> T *system()
    {
        for (auto &s : systems_) if (T *t = dynamic_cast<T *>(s.get())) return t;
        return nullptr;
    }

    void start(double now);
    void stop();
    // this program ends at once and the next one goes on with the session (the operation's map loads): the other games are
    // told, so that nobody waits for a timeout. Only before the program ends: the session is of no use after it.
    void going_away();
    // once per frame: network in, messages to systems, network ticks, network out
    void update(double now);
    // before each simulation step
    void pre_step(double sim_time);
    void set_phase(Phase p);
    void set_versus(bool v) { auth_.versus = v; refresh_sides(); }
    void refresh_sides();       // who commands which side: at start, when players join, at each phase

    // ---- for systems
    bool is_host() const { return cfg_.role == Role::Host; }
    bool is_client() const { return cfg_.role == Role::Client; }
    bool connected() const;
    // client: the connection was there and is gone; closed_by_host: the host's program ended it (it did not just go silent)
    bool lost(double &since, bool &closed_by_host) const
    {
        since = lost_at_;
        closed_by_host = host_closed_;
        return lost_at_ >= 0;
    }
    int local_slot() const { return auth_.local_slot; }
    std::vector<int> remote_slots() const;      // host: every connected player; client: { kHostSlot } once connected
    bool send(int slot, u8 channel, u16 type, const std::vector<u8> &data);
    template <class M> bool send_msg(int slot, u8 channel, u16 type, M &m)
    {
        std::vector<u8> bytes = encode(m);
        return !bytes.empty() && send(slot, channel, type, bytes);
    }
    // unreliable channels only: 0 when not sent, else a token every system gets back in on_delivery
    u32 send_tracked(int slot, u8 channel, u16 type, const std::vector<u8> &data);
    template <class M> u32 send_msg_tracked(int slot, u8 channel, u16 type, M &m)
    {
        std::vector<u8> bytes = encode(m);
        return bytes.empty() ? 0 : send_tracked(slot, channel, type, bytes);
    }
    template <class M> void broadcast_msg(u8 channel, u16 type, M &m, int except = kNoSlot)
    {
        std::vector<u8> bytes = encode(m);
        if (bytes.empty()) return;
        for (int s : remote_slots()) if (s != except) send(s, channel, type, bytes);
    }
    Connection *connection(int slot);
    size_t send_budget(int slot);
    std::string player_name(int slot) const;
    u32 player_wanted_side(int slot) const;         // the side a player asks for (lobby), 0: none; shown in the roster
    void set_player_wanted_side(int slot, u32 side);

    Authority &authority() { return auth_; }
    IWorld *world() { return world_; }
    const SessionConfig &config() const { return cfg_; }
    NetServer *server() { return server_.get(); }
    NetClient *client() { return client_.get(); }
    double now() const { return now_; }
    // messages sent and received by type since the last take (the problem recorder's per-second line)
    struct MsgCount { u32 out = 0, in = 0; };
    std::map<u16, MsgCount> take_counts() { std::map<u16, MsgCount> c; c.swap(counts_); return c; }

private:
    void dispatch(int from, const ReceivedMessage &m);
    void deliveries();

    SessionConfig cfg_;
    ITransport *transport_;
    IWorld *world_;
    Authority auth_;
    std::unique_ptr<NetServer> server_;
    std::unique_ptr<NetClient> client_;
    std::vector<std::unique_ptr<ISystem>> systems_;
    double now_ = 0, next_tick_ = 0, lost_at_ = -1, started_at_ = 0;
    bool host_closed_ = false;
    bool started_ = false, ever_connected_ = false;
    std::map<u16, MsgCount> counts_;
    std::map<int, u32> wanted_side_;
};

}  // namespace fl
