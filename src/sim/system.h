// A multiplayer feature is a System: it reacts to session events and messages, writes remote state into the world before
// each simulation step, and produces its outgoing messages on network ticks. Systems never touch sockets or engine memory.
#pragma once
#include "../core/types.h"
#include "../net/connection.h"
#include "../game/world.h"
#include <vector>

namespace fl {

class Session;

class ISystem {
public:
    virtual ~ISystem() {}
    virtual const char *name() const = 0;
    virtual void on_start(Session &) {}
    virtual void on_player_joined(Session &, int /*slot*/, bool /*resumed*/) {}
    virtual void on_player_left(Session &, int /*slot*/) {}
    virtual void on_phase(Session &, Phase /*phase*/) {}
    // a message for this system; return true when it was one of its types
    virtual bool on_message(Session &, int /*from_slot*/, const ReceivedMessage &) { return false; }
    // before every simulation step (the engine's p_ctrl pipeline): put remote state into the world
    virtual void pre_step(Session &, double /*sim_time*/) {}
    // a network tick (net_hz times a second): queue outgoing messages
    virtual void net_tick(Session &, double /*now*/) {}
    // a message sent with Session::send_msg_tracked arrived, or was lost (token: what send_msg_tracked returned)
    virtual void on_delivery(Session &, int /*slot*/, u32 /*token*/, bool /*delivered*/) {}
};

}  // namespace fl
