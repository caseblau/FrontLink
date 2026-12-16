#include "session.h"
#include "../core/log.h"
#include <chrono>
#include <thread>

namespace fl {

Session::Session(ITransport *transport, IWorld *world, const SessionConfig &cfg) : cfg_(cfg), transport_(transport), world_(world)
{
    auth_.role = cfg.role;
    auth_.local_slot = cfg.role == Role::Client ? kNoSlot : kHostSlot;
}

Session::~Session() { stop(); }

void Session::refresh_sides()
{
    if (world_) auth_.side_of_unit = [w = world_](EntityKey k) { return w->unit_side(k); };
    u32 user = world_ ? world_->user_side() : 0, enemy = world_ ? world_->enemy_side() : 0;
    if (cfg_.role == Role::Client) {
        // this game's description is its own player's: user_side is his; the host has the other side in versus
        auth_.side_of_slot.clear();
        auth_.side_of_slot[kHostSlot] = auth_.versus ? enemy : user;
        if (auth_.local_slot > 0) auth_.side_of_slot[auth_.local_slot] = user;
    } else {
        std::vector<int> slots = remote_slots();
        if (server_) for (int s = 1; s < server_->max_slots(); s++) if (server_->peer(s)) slots.push_back(s);   // lost ones too
        auth_.assign_sides(user, enemy, slots);
    }
}

void Session::start(double now)
{
    now_ = next_tick_ = started_at_ = now;
    if (cfg_.role == Role::Host) {
        server_.reset(new NetServer(transport_, cfg_.server));
        server_->on_connect = [this](int slot, bool resumed) {
            refresh_sides();
            for (auto &s : systems_) s->on_player_joined(*this, slot, resumed);
        };
        server_->on_disconnect = [this](int slot, const char *why) {
            FL_INFO("session: player %d gone (%s)", slot, why);
            wanted_side_.erase(slot);
            for (auto &s : systems_) s->on_player_left(*this, slot);
        };
    } else if (cfg_.role == Role::Client) {
        client_.reset(new NetClient(transport_, cfg_.client));
        client_->on_connected = [this]() {
            auth_.local_slot = client_->slot();
            refresh_sides();
            for (auto &s : systems_) s->on_player_joined(*this, kHostSlot, false);
        };
        client_->on_disconnected = [this](const char *why) {
            FL_INFO("session: disconnected (%s)", why);
            for (auto &s : systems_) s->on_player_left(*this, kHostSlot);
        };
        client_->connect(cfg_.host_address, now);
    }
    started_ = true;
    refresh_sides();
    for (auto &s : systems_) s->on_start(*this);
}

void Session::stop()
{
    if (!started_) return;
    if (server_) server_->shutdown();
    if (client_) client_->disconnect();
    started_ = false;
}

void Session::going_away()
{
    if (!started_) return;
    if (server_) server_->going_away();
    if (client_) client_->going_away();
    // (closing a Steam session throws away what is still on its way out)
    std::this_thread::sleep_for(std::chrono::milliseconds(120));
    if (server_) server_->forget_peers();
    if (client_) client_->forget_host();
}

bool Session::connected() const
{
    if (server_) return true;
    return client_ && client_->state() == ClientState::Connected;
}

std::vector<int> Session::remote_slots() const
{
    if (server_) return server_->connected_slots();
    if (client_ && client_->state() == ClientState::Connected) return { kHostSlot };
    return {};
}

bool Session::send(int slot, u8 channel, u16 type, const std::vector<u8> &data)
{
    counts_[type].out++;
    if (server_) return server_->send(slot, channel, type, data);
    if (client_ && slot == kHostSlot) return client_->send(channel, type, data);
    return false;
}

Connection *Session::connection(int slot)
{
    if (server_) return server_->connection(slot);
    if (client_ && slot == kHostSlot && client_->state() == ClientState::Connected) return &client_->connection();
    return nullptr;
}

u32 Session::send_tracked(int slot, u8 channel, u16 type, const std::vector<u8> &data)
{
    Connection *c = connection(slot);
    counts_[type].out++;
    return c ? c->send_tracked(channel, type, data.data(), data.size()) : 0;
}

void Session::deliveries()
{
    Connection::Delivery d;
    for (int slot : remote_slots())
        if (Connection *c = connection(slot))
            while (c->take_delivery(d))
                for (auto &s : systems_) s->on_delivery(*this, slot, d.token, d.delivered);
}

size_t Session::send_budget(int slot)
{
    Connection *c = connection(slot);
    return c ? c->send_budget() : 0;
}

std::string Session::player_name(int slot) const
{
    if (slot == kHostSlot) return server_ ? cfg_.server.name : client_ ? client_->host_name() : "host";
    if (server_) if (const Peer *p = server_->peer(slot)) return p->name;
    return slot == auth_.local_slot ? cfg_.client.name : "player " + std::to_string(slot);
}

u32 Session::player_wanted_side(int slot) const
{
    auto it = wanted_side_.find(slot);
    if (it != wanted_side_.end()) return it->second;
    if (server_) if (const Peer *p = server_->peer(slot)) return p->wanted_side;
    return 0;
}

void Session::set_player_wanted_side(int slot, u32 side)
{
    if (side) wanted_side_[slot] = side;
    else wanted_side_.erase(slot);
}

void Session::set_phase(Phase p)
{
    if (auth_.phase == p) return;
    FL_INFO("session: phase %d -> %d", (int)auth_.phase, (int)p);
    auth_.phase = p;
    refresh_sides();            // a new battle has its own description
    for (auto &s : systems_) s->on_phase(*this, p);
}

void Session::dispatch(int from, const ReceivedMessage &m)
{
    counts_[m.type].in++;
    for (auto &s : systems_)
        if (s->on_message(*this, from, m)) return;
    FL_DEBUG("session: message type %u from %d handled by no system", m.type, from);
}

void Session::update(double now)
{
    now_ = now;
    if (!started_) return;
    ReceivedMessage m;
    if (server_) {
        server_->update(now);
        int slot;
        while (server_->receive(slot, m)) dispatch(slot, m);
        deliveries();
    } else if (client_) {
        client_->update(now);
        while (client_->receive(m)) dispatch(kHostSlot, m);
        deliveries();
        // a lost connection is retried for as long as the host keeps the slot (the same player id gets it back)
        ClientState st = client_->state();
        if (st == ClientState::Connected) lost_at_ = -1;
        // (Disconnected too: the host's program ends on purpose when it starts the battle or reloads the operation - its
        // next program has the session again; our own leaving stops the session, which never gets here)
        else if ((st == ClientState::TimedOut || st == ClientState::Disconnected) && ever_connected_) {
            if (lost_at_ < 0) {
                lost_at_ = now;
                host_closed_ = st == ClientState::Disconnected;
            }
            if (now - lost_at_ < cfg_.server.resume_grace) client_->connect(cfg_.host_address, now);
        }
        else if (st == ClientState::TimedOut && !ever_connected_ && now - started_at_ < cfg_.first_connect_patience)
            client_->connect(cfg_.host_address, now);
        if (st == ClientState::Connected) ever_connected_ = true;
    }
    if (now >= next_tick_) {
        double step = 1.0 / cfg_.net_hz;
        next_tick_ = now - next_tick_ > step ? now + step : next_tick_ + step;
        for (auto &s : systems_) s->net_tick(*this, now);
        if (server_) server_->flush(now);
        if (client_) client_->flush(now);
    }
}

void Session::pre_step(double sim_time)
{
    for (auto &s : systems_) s->pre_step(*this, sim_time);
}

}  // namespace fl
