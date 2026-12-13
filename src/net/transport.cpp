#include "transport.h"
#include "../core/log.h"
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <mstcpip.h>
#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif
#include <cstdio>
#include <cstring>
#include <algorithm>

#pragma comment(lib, "ws2_32.lib")

namespace fl {

// ---------------------------------------------------------------- Address
Address Address::ipv4(u8 a, u8 b, u8 c, u8 d, u16 port)
{
    Address r;
    r.kind = IPv4;
    r.ip[0] = a; r.ip[1] = b; r.ip[2] = c; r.ip[3] = d;
    r.port = port;
    return r;
}

Address Address::loopback(u64 id)
{
    Address r;
    r.kind = Loopback;
    r.id = id;
    return r;
}

Address Address::steam(u64 steam_id)
{
    Address r;
    r.kind = Steam;
    r.id = steam_id;
    return r;
}

static bool winsock_up()
{
    static bool ok = [] { WSADATA w; return WSAStartup(MAKEWORD(2, 2), &w) == 0; }();
    return ok;
}

bool Address::parse(const char *text, u16 default_port, Address &out)
{
    if (!text || !*text) return false;
    if (!strncmp(text, "steam:", 6)) {           // a Steam player, by his Steam id
        char *end = nullptr;
        unsigned long long id = strtoull(text + 6, &end, 10);
        if (!id || end == text + 6 || *end) return false;
        out = steam(id);
        return true;
    }
    if (!winsock_up()) return false;
    std::string host(text);
    u16 port = default_port;
    size_t colon = host.rfind(':');
    if (colon != std::string::npos) {
        port = (u16)atoi(host.c_str() + colon + 1);
        host.resize(colon);
    }
    addrinfo hints = {}, *res = nullptr;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    if (getaddrinfo(host.c_str(), nullptr, &hints, &res) || !res) return false;
    const sockaddr_in *sin = (const sockaddr_in *)res->ai_addr;
    const u8 *b = (const u8 *)&sin->sin_addr;
    out = ipv4(b[0], b[1], b[2], b[3], port);
    freeaddrinfo(res);
    return true;
}

std::string Address::str() const
{
    char buf[64];
    switch (kind) {
    case IPv4: sprintf_s(buf, "%u.%u.%u.%u:%u", ip[0], ip[1], ip[2], ip[3], port); break;
    case Loopback: sprintf_s(buf, "loop:%llu", (unsigned long long)id); break;
    case Steam: sprintf_s(buf, "steam:%llu", (unsigned long long)id); break;
    default: strcpy_s(buf, "none");
    }
    return buf;
}

bool Address::operator==(const Address &o) const
{
    if (kind != o.kind) return false;
    if (kind == IPv4) return !memcmp(ip, o.ip, 4) && port == o.port;
    return id == o.id;
}

size_t Address::hash_bytes(u8 out[16]) const
{
    memset(out, 0, 16);
    out[0] = kind;
    memcpy(out + 1, ip, 4);
    memcpy(out + 5, &port, 2);
    memcpy(out + 7, &id, 8);
    return 16;
}

// ---------------------------------------------------------------- UDP
UdpTransport::UdpTransport() : sock_((uintptr_t)INVALID_SOCKET) {}
UdpTransport::~UdpTransport() { close(); }

bool UdpTransport::open(u16 port)
{
    close();
    if (!winsock_up()) return false;
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) return false;
    u_long nonblocking = 1;
    ioctlsocket(s, FIONBIO, &nonblocking);
    // Windows reports an ICMP "port unreachable" from an earlier send as WSAECONNRESET on the next recvfrom, which would
    // look like a dead socket. Turn that off.
    BOOL no_reset = FALSE;
    DWORD ret = 0;
    WSAIoctl(s, SIO_UDP_CONNRESET, &no_reset, sizeof no_reset, nullptr, 0, &ret, nullptr, nullptr);
    int buf = 4 << 20;
    setsockopt(s, SOL_SOCKET, SO_RCVBUF, (const char *)&buf, sizeof buf);
    setsockopt(s, SOL_SOCKET, SO_SNDBUF, (const char *)&buf, sizeof buf);
    sockaddr_in sin = {};
    sin.sin_family = AF_INET;
    sin.sin_port = htons(port);
    if (bind(s, (sockaddr *)&sin, sizeof sin)) {
        FL_ERROR("udp: bind to port %u failed (%d)", port, WSAGetLastError());
        closesocket(s);
        return false;
    }
    int len = sizeof sin;
    getsockname(s, (sockaddr *)&sin, &len);
    local_ = Address::ipv4(0, 0, 0, 0, ntohs(sin.sin_port));
    sock_ = (uintptr_t)s;
    FL_INFO("udp: listening on port %u", local_.port);
    return true;
}

void UdpTransport::close()
{
    if ((SOCKET)sock_ != INVALID_SOCKET) closesocket((SOCKET)sock_);
    sock_ = (uintptr_t)INVALID_SOCKET;
}

bool UdpTransport::allow_broadcast()
{
    BOOL on = TRUE;
    return (SOCKET)sock_ != INVALID_SOCKET && setsockopt((SOCKET)sock_, SOL_SOCKET, SO_BROADCAST, (const char *)&on, sizeof on) == 0;
}

bool UdpTransport::send(const Address &to, const u8 *data, size_t size)
{
    if ((SOCKET)sock_ == INVALID_SOCKET || to.kind != Address::IPv4) return false;
    sockaddr_in sin = {};
    sin.sin_family = AF_INET;
    memcpy(&sin.sin_addr, to.ip, 4);
    sin.sin_port = htons(to.port);
    return sendto((SOCKET)sock_, (const char *)data, (int)size, 0, (sockaddr *)&sin, sizeof sin) == (int)size;
}

int UdpTransport::receive(Address &from, u8 *buf, size_t cap)
{
    if ((SOCKET)sock_ == INVALID_SOCKET) return -1;
    for (;;) {
        sockaddr_in sin = {};
        int len = sizeof sin;
        int n = recvfrom((SOCKET)sock_, (char *)buf, (int)cap, 0, (sockaddr *)&sin, &len);
        if (n < 0) {
            int e = WSAGetLastError();
            if (e == WSAEMSGSIZE) continue;      // too big for us: not ours, skip it
            return -1;
        }
        const u8 *b = (const u8 *)&sin.sin_addr;
        from = Address::ipv4(b[0], b[1], b[2], b[3], ntohs(sin.sin_port));
        return n;
    }
}

// ---------------------------------------------------------------- loopback
LoopbackTransport *LoopbackHub::create(u64 id)
{
    endpoints_.emplace_back(new LoopbackTransport());
    LoopbackTransport *t = endpoints_.back().get();
    t->hub_ = this;
    t->self_ = Address::loopback(id);
    return t;
}

void LoopbackHub::deliver(const Address &from, const Address &to, const u8 *data, size_t size)
{
    for (auto &e : endpoints_)
        if (e->self_ == to) {
            e->inbox_.push_back({ from, std::vector<u8>(data, data + size) });
            return;
        }
}

bool LoopbackTransport::send(const Address &to, const u8 *data, size_t size)
{
    hub_->deliver(self_, to, data, size);
    return true;
}

int LoopbackTransport::receive(Address &from, u8 *buf, size_t cap)
{
    while (!inbox_.empty()) {
        Datagram d = std::move(inbox_.front());
        inbox_.pop_front();
        if (d.bytes.size() > cap) continue;
        from = d.from;
        memcpy(buf, d.bytes.data(), d.bytes.size());
        return (int)d.bytes.size();
    }
    return -1;
}

// ---------------------------------------------------------------- simulated conditions
SimTransport::SimTransport(ITransport *inner, std::function<double()> clock, u32 seed)
    : inner_(inner), clock_(std::move(clock)), rng_(seed ? seed : 1) {}

double SimTransport::random01()
{
    rng_ ^= rng_ << 13;
    rng_ ^= rng_ >> 17;
    rng_ ^= rng_ << 5;
    return (rng_ & 0xffffff) / (double)0x1000000;
}

bool SimTransport::send(const Address &to, const u8 *data, size_t size)
{
    double now = clock_();
    for (const Address &c : cut_) if (c == to) { dropped_++; return true; }
    // (a line that has no bursts any more is out of the one it was in)
    bad_ = cond_.burst_enter > 0 && (bad_ ? random01() >= cond_.burst_leave : random01() < cond_.burst_enter);
    if (random01() < cond_.loss || (bad_ && random01() < cond_.burst_loss)) { dropped_++; return true; }
    double at = now;
    if (cond_.kbps > 0) {        // a bottleneck: datagrams queue behind each other, the queue is what makes delay grow
        link_free_at_ = (std::max)(link_free_at_, now) + size / (cond_.kbps * 1024.0);
        if (link_free_at_ - now > 1.0) { dropped_++; return true; }      // router buffer full
        at = link_free_at_;
    }
    at += cond_.latency + (random01() * 2 - 1) * cond_.jitter;
    int copies = random01() < cond_.duplicate ? 2 : 1;
    for (int i = 0; i < copies; i++) queue_.push_back({ at + i * 0.001, to, std::vector<u8>(data, data + size) });
    pump();
    return true;
}

void SimTransport::pump()
{
    double now = clock_();
    std::sort(queue_.begin(), queue_.end(), [](const Pending &a, const Pending &b) { return a.at < b.at; });
    size_t i = 0;
    for (; i < queue_.size() && queue_[i].at <= now; i++) inner_->send(queue_[i].to, queue_[i].bytes.data(), queue_[i].bytes.size());
    queue_.erase(queue_.begin(), queue_.begin() + i);
}

int SimTransport::receive(Address &from, u8 *buf, size_t cap)
{
    pump();
    return inner_->receive(from, buf, cap);
}

}  // namespace fl
