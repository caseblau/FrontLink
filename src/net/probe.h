// Asking hosts what game they run, before joining: the JOIN GAME page's list of games on the LAN and of recent hosts.
//
// One InfoRequest datagram (endpoint.h) to an address - or to the LAN's broadcast address on the usual ports - and the
// hosts' Info answers, matched to the question by its nonce, timed for the ping. A host that does not answer (an older
// FrontLink, a firewall, no host there) is simply not listed; joining it by address still works as before.
#pragma once
#include "endpoint.h"
#include <vector>

namespace fl {

class HostProbe {
public:
    struct Found {
        Address addr;
        HostInfo info;
        int ping_ms = -1;
        bool lan = false;            // answered a broadcast
        double seen = 0;
    };
    explicit HostProbe(ITransport *t) : t_(t) {}
    void ask(const Address &host, double now, bool lan = false);
    // every port first..first+count-1 at 255.255.255.255 (the transport must allow broadcast)
    void ask_lan(u16 first, int count, double now);
    void update(double now);                     // reads the answers
    void forget_older(double now, double age);   // hosts that stopped answering go
    const std::vector<Found> &found() const { return found_; }

private:
    struct Asked { u64 nonce; double at; bool lan; };
    ITransport *t_;
    std::vector<Asked> asked_;
    std::vector<Found> found_;
};

}  // namespace fl