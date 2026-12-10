#include "probe.h"

namespace fl {

void HostProbe::ask(const Address &host, double now, bool lan)
{
    if (!t_ || !host.valid()) return;
    u8 buf[kInfoRequestSize];
    Asked a = { random_u64(), now, lan };
    size_t n = write_info_request(buf, sizeof buf, a.nonce);
    if (n && t_->send(host, buf, n)) asked_.push_back(a);
    while (asked_.size() > 64) asked_.erase(asked_.begin());
}

void HostProbe::ask_lan(u16 first, int count, double now)
{
    for (int i = 0; i < count; i++) ask(Address::ipv4(255, 255, 255, 255, (u16)(first + i)), now, true);
}

void HostProbe::update(double now)
{
    if (!t_) return;
    u8 buf[512];
    Address from;
    int n;
    while ((n = t_->receive(from, buf, sizeof buf)) >= 0) {
        u64 nonce = 0;
        HostInfo info;
        if (!read_info(buf, (size_t)n, nonce, info)) continue;
        const Asked *a = nullptr;
        for (const Asked &q : asked_) if (q.nonce == nonce) { a = &q; break; }
        if (!a) continue;                        // not ours, or too old
        Found *f = nullptr;
        for (Found &g : found_) if (g.addr == from) { f = &g; break; }
        if (!f) { found_.push_back(Found()); f = &found_.back(); f->addr = from; }
        f->info = info;
        f->ping_ms = (int)((now - a->at) * 1000 + 0.5);
        f->lan = f->lan || a->lan;
        f->seen = now;
    }
    // answers to a broadcast keep coming from several hosts: a question is dropped only once it is old
    while (!asked_.empty() && now - asked_.front().at > 5) asked_.erase(asked_.begin());
}

void HostProbe::forget_older(double now, double age)
{
    for (size_t i = found_.size(); i-- > 0;)
        if (now - found_[i].seen > age) found_.erase(found_.begin() + i);
}

}  // namespace fl