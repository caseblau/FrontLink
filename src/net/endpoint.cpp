#include "endpoint.h"
#include "bitstream.h"
#include "../core/log.h"
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <bcrypt.h>
#include <algorithm>
#include <cstring>

#pragma comment(lib, "bcrypt.lib")

namespace fl {

enum PacketType : u8 { PK_CONNECT_REQUEST = 1, PK_CHALLENGE, PK_CHALLENGE_RESPONSE, PK_ACCEPT, PK_REJECT, PK_DATA, PK_DISCONNECT,
                       PK_INFO_REQUEST, PK_INFO,
                       PK_AWAY };      // client: this program ends and the next one comes back for the slot (older hosts ignore it)

static const size_t kHeader = 4 + 1;                 // crc + type
static const size_t kDataHeader = kHeader + 8;       // + session id
static const size_t kRequestSize = 256;
static const double kRetry = 0.25;
static const double kCookieLife = 10;
static const int kInfoPerSecond = 64;
static void seal(u8 *buf, size_t size);
static bool unseal(const u8 *buf, size_t size);

u64 random_u64()
{
    u64 v = 0;
    BCryptGenRandom(nullptr, (PUCHAR)&v, sizeof v, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    return v;
}

const char *reject_text(RejectReason r)
{
    switch (r) {
    case RejectReason::Version: return "a different FrontLink version";
    case RejectReason::Build: return "a different game build";
    case RejectReason::Full: return "the game is full";
    case RejectReason::Password: return "wrong password";
    case RejectReason::Banned: return "not allowed";
    case RejectReason::Locked: return "the host has closed the game to new players";
    case RejectReason::Kicked: return "the host has taken this player out of the game";
    default: return "no reason";
    }
}

std::string reject_advice(RejectReason r, u16 host_protocol)
{
    switch (r) {
    case RejectReason::Version:
        if (host_protocol > kProtocolVersion)
            return "The host has a newer FrontLink. Run FrontLinkSetup.exe to update, then join again.";
        if (host_protocol && host_protocol < kProtocolVersion)
            return "The host has an older FrontLink: the host needs to run FrontLinkSetup.exe to update.";
        return "The host has a different FrontLink version: both of you need the latest (FrontLinkSetup.exe).";
    case RejectReason::Build:
        return "The host's game is a different build (a Steam beta branch?): both games need the same.";
    case RejectReason::Full: return "The game is full.";
    case RejectReason::Password: return "Wrong password.";
    case RejectReason::Banned: return "The host does not let you join this game.";
    case RejectReason::Locked: return "The host has closed this game to new players.";
    case RejectReason::Kicked: return "The host has taken you out of the game. You can join again in half a minute.";
    default: return "The host turned you away.";
    }
}

// ---------------------------------------------------------------- the info question and answer
static void write_text(BitWriter &w, const std::string &s, size_t n)
{
    std::vector<char> b(n, 0);
    memcpy(b.data(), s.data(), (std::min)(s.size(), n));
    w.write_bytes(b.data(), n);
}

static std::string read_text(BitReader &r, size_t n)
{
    std::vector<char> b(n + 1, 0);
    r.read_bytes(b.data(), n);
    for (size_t i = 0; i < n && b[i]; i++) if ((unsigned char)b[i] < 32) b[i] = '?';
    return b.data();
}

size_t write_info_request(u8 *buf, size_t cap, u64 nonce)
{
    if (cap < kInfoRequestSize) return 0;
    memset(buf, 0, kInfoRequestSize);
    BitWriter w(buf + 4, kInfoRequestSize - 4);
    w.write_u8(PK_INFO_REQUEST);
    w.write_u64(nonce);
    w.write_u16(kProtocolVersion);
    w.finish();
    seal(buf, kInfoRequestSize);              // padded to full size on purpose
    return kInfoRequestSize;
}

bool read_info(const u8 *data, size_t size, u64 &nonce, HostInfo &out)
{
    if (!unseal(data, size)) return false;
    BitReader r(data + 4, size - 4);
    if (r.read_u8() != PK_INFO) return false;
    HostInfo h;
    nonce = r.read_u64();
    h.protocol = r.read_u16();
    h.build = r.read_u32();
    h.players = r.read_u8();
    h.max_players = r.read_u8();
    u8 flags = r.read_u8();
    h.mode = r.read_u8();
    h.name = read_text(r, 32);
    h.place = read_text(r, 80);
    h.version = read_text(r, 16);
    if (r.overflowed() || h.mode > 2) return false;
    h.password = flags & 1;
    h.locked = (flags & 2) != 0;
    h.in_battle = (flags & 4) != 0;
    h.versus = (flags & 8) != 0;
    out = h;
    return true;
}

const char *client_state_text(ClientState s)
{
    switch (s) {
    case ClientState::Disconnected: return "disconnected";
    case ClientState::Requesting: return "connecting";
    case ClientState::Responding: return "answering the host";
    case ClientState::Connected: return "connected";
    case ClientState::Rejected: return "turned away";
    case ClientState::TimedOut: return "no answer";
    }
    return "?";
}

// ---------------------------------------------------------------- framing
static void seal(u8 *buf, size_t size)
{
    u32 id = kProtocolId;
    u32 crc = crc32(&id, 4);
    crc = crc32(buf + 4, size - 4, crc);
    memcpy(buf, &crc, 4);
}

static bool unseal(const u8 *buf, size_t size)
{
    if (size < kHeader) return false;
    u32 id = kProtocolId, got;
    memcpy(&got, buf, 4);
    return crc32(buf + 4, size - 4, crc32(&id, 4)) == got;
}

static void write_name(BitWriter &w, const std::string &s)
{
    char name[32] = {};
    strncpy_s(name, s.c_str(), _TRUNCATE);
    w.write_bytes(name, sizeof name);
}

static std::string read_name(BitReader &r)
{
    char name[33] = {};
    r.read_bytes(name, 32);
    for (char &c : name) if (c && (unsigned char)c < 32) c = '?';
    return name;
}

static SipKey password_key(const std::string &pw)
{
    return { fnv64(pw.data(), pw.size()), fnv64(pw.data(), pw.size(), 0x9E3779B97F4A7C15ull) };
}

static u64 password_proof(const std::string &pw, u64 cookie) { return siphash24(password_key(pw), &cookie, 8); }

// ================================================================ server
NetServer::NetServer(ITransport *transport, const ServerConfig &cfg) : transport_(transport), cfg_(cfg)
{
    int n = cfg.max_players > 1 ? cfg.max_players - 1 : 1;
    peers_.resize(n);
    for (auto &p : peers_) p.conn = Connection(cfg.conn);
    secret_ = { random_u64(), random_u64() };
}

u64 NetServer::cookie(const Address &a, u64 salt, u32 t) const
{
    u8 buf[28];
    a.hash_bytes(buf);
    memcpy(buf + 16, &salt, 8);
    memcpy(buf + 24, &t, 4);
    return siphash24(secret_, buf, sizeof buf);
}

void NetServer::send_raw(const Address &to, const u8 *data, size_t size) { transport_->send(to, data, size); }

const Peer *NetServer::peer(int slot) const { return slot >= 1 && slot <= (int)peers_.size() && peers_[slot - 1].used ? &peers_[slot - 1] : nullptr; }

Connection *NetServer::connection(int slot)
{
    return slot >= 1 && slot <= (int)peers_.size() && peers_[slot - 1].connected ? &peers_[slot - 1].conn : nullptr;
}

std::vector<int> NetServer::connected_slots() const
{
    std::vector<int> out;
    for (size_t i = 0; i < peers_.size(); i++) if (peers_[i].connected) out.push_back((int)i + 1);
    return out;
}

void NetServer::set_game_info(u8 mode, bool versus, bool in_battle, const std::string &place)
{
    game_.mode = mode > 2 ? 0 : mode;
    game_.versus = versus;
    game_.in_battle = in_battle;
    game_.place = place;
}

void NetServer::answer_info(const Address &from, u64 nonce)
{
    if ((int)now_ != (int)info_second_) { info_second_ = now_; info_answers_ = 0; }
    if (++info_answers_ > kInfoPerSecond) return;
    int players = 1;
    for (const Peer &p : peers_) players += p.connected;
    u8 out[200];
    BitWriter w(out + 4, sizeof out - 4);
    w.write_u8(PK_INFO);
    w.write_u64(nonce);
    w.write_u16(kProtocolVersion);
    w.write_u32(cfg_.build_hash);
    w.write_u8((u8)players);
    w.write_u8((u8)max_slots());
    w.write_u8((u8)((!cfg_.password.empty() ? 1 : 0) | (locked_ ? 2 : 0) | (game_.in_battle ? 4 : 0) | (game_.versus ? 8 : 0)));
    w.write_u8(game_.mode);
    write_text(w, cfg_.name, 32);
    write_text(w, game_.place, 80);
    write_text(w, cfg_.version, 16);
    size_t len = 4 + w.finish();
    seal(out, len);
    send_raw(from, out, len);
}

bool NetServer::is_banned(const Address &a, u64 player_id) const
{
    for (u64 id : banned_ids_) if (id == player_id) return true;
    for (const Address &b : banned_addrs_) {
        if (a.kind != b.kind) continue;
        if (a.kind == Address::IPv4 ? !memcmp(a.ip, b.ip, 4) : a.id == b.id) return true;
    }
    return false;
}

void NetServer::ban(int slot)
{
    const Peer *p = peer(slot);
    if (!p) return;
    banned_ids_.push_back(p->player_id);
    banned_addrs_.push_back(p->addr);
    FL_INFO("server: %s (%s) banned", p->name.c_str(), p->addr.str().c_str());
    kick(slot);
}

void NetServer::update(double now)
{
    now_ = now;
    u8 buf[2048];
    Address from;
    int n;
    while ((n = transport_->receive(from, buf, sizeof buf)) >= 0) handle(from, buf, (size_t)n, now);
    for (size_t i = 0; i < peers_.size(); i++) {
        Peer &p = peers_[i];
        if (p.connected && p.conn.timed_out(now)) {
            p.connected = false;
            p.lost_at = now;
            transport_->forget(p.addr);
            FL_WARN("server: player %d (%s) timed out - slot kept %.0f s", (int)i + 1, p.name.c_str(), cfg_.resume_grace);
            if (on_disconnect) on_disconnect((int)i + 1, "timed out");
        }
        if (p.used && !p.connected && now - p.lost_at > cfg_.resume_grace) {
            p = Peer();
            p.conn = Connection(cfg_.conn);
            if (on_slot_freed) on_slot_freed((int)i + 1);
        }
    }
}

void NetServer::handle(const Address &from, const u8 *data, size_t size, double now)
{
    if (!unseal(data, size)) return;
    BitReader r(data + 4, size - 4);
    u8 type = r.read_u8();
    switch (type) {
    case PK_CONNECT_REQUEST: {
        if (size < kRequestSize) return;
        u16 version = r.read_u16();
        r.read_u32();       // build: checked on the response, where an answer can be given
        u64 salt = r.read_u64();
        (void)version;
        u32 t = (u32)now;
        u8 out[64];
        BitWriter w(out + 4, sizeof out - 4);
        w.write_u8(PK_CHALLENGE);
        w.write_u64(salt);
        w.write_u32(t);
        w.write_u64(cookie(from, salt, t));
        size_t len = 4 + w.finish();
        seal(out, len);
        send_raw(from, out, len);
        return;
    }
    case PK_INFO_REQUEST: {
        if (size < kInfoRequestSize) return;
        u64 nonce = r.read_u64();
        if (!r.overflowed()) answer_info(from, nonce);
        return;
    }
    case PK_CHALLENGE_RESPONSE: {
        if (size < kRequestSize) return;
        u64 salt = r.read_u64();
        u32 t = r.read_u32();
        u64 ck = r.read_u64();
        u16 version = r.read_u16();
        u32 build = r.read_u32();
        u64 player_id = r.read_u64();
        u8 side = r.read_u8();
        u64 proof = r.read_u64();
        std::string name = read_name(r);
        if (r.overflowed() || ck != cookie(from, salt, t) || now - t > kCookieLife + 1 || t > now + 1) return;   // forged or stale

        auto reply_reject = [&](RejectReason why) {
            u8 out[32];
            BitWriter w(out + 4, sizeof out - 4);
            w.write_u8(PK_REJECT);
            w.write_u64(salt);
            w.write_u8((u8)why);
            w.write_u16(kProtocolVersion);          // (after the reason: a game that does not read it is not bothered)
            size_t len = 4 + w.finish();
            seal(out, len);
            send_raw(from, out, len);
            FL_INFO("server: %s (%s) turned away: %s", name.c_str(), from.str().c_str(), reject_text(why));
        };
        if (version != kProtocolVersion) return reply_reject(RejectReason::Version);
        if (cfg_.build_hash && build != cfg_.build_hash) return reply_reject(RejectReason::Build);
        if (!cfg_.password.empty() && proof != password_proof(cfg_.password, ck)) return reply_reject(RejectReason::Password);
        if (is_banned(from, player_id)) return reply_reject(RejectReason::Banned);
        for (const auto &k : kicked_) if (k.first == player_id && now < k.second) return reply_reject(RejectReason::Kicked);

        // the same response again (the client resends until it hears Accept): answer again, change nothing
        int slot = -1;
        bool resumed = false, repeat = false;
        for (size_t i = 0; i < peers_.size(); i++) {
            Peer &p = peers_[i];
            if (p.used && p.connected && p.client_salt == salt && p.addr == from) { slot = (int)i + 1; repeat = true; break; }
        }
        if (slot < 0)
            for (size_t i = 0; i < peers_.size(); i++)
                if (peers_[i].used && peers_[i].player_id == player_id) { slot = (int)i + 1; resumed = true; break; }
        if (slot < 0 && locked_) return reply_reject(RejectReason::Locked);     // (a returning player still comes back)
        if (slot < 0)
            for (size_t i = 0; i < peers_.size(); i++)
                if (!peers_[i].used) { slot = (int)i + 1; break; }
        if (slot < 0) return reply_reject(RejectReason::Full);

        Peer &p = peers_[slot - 1];
        if (!repeat) {
            if (resumed && p.connected && on_disconnect) on_disconnect(slot, "replaced by a new connection");
            p.used = p.connected = true;
            p.addr = from;
            p.client_salt = salt;
            p.player_id = player_id;
            p.session = random_u64() | 1;
            p.name = name;
            p.wanted_side = side;
            p.conn.reset(now);
            FL_INFO("server: %s (%s) %s slot %d", name.c_str(), from.str().c_str(), resumed ? "is back in" : "joined as", slot);
        }
        u8 out[96];
        BitWriter w(out + 4, sizeof out - 4);
        w.write_u8(PK_ACCEPT);
        w.write_u64(salt);
        w.write_u64(p.session);
        w.write_u8((u8)slot);
        write_name(w, cfg_.name);
        size_t len = 4 + w.finish();
        seal(out, len);
        send_raw(from, out, len);
        if (!repeat && on_connect) on_connect(slot, resumed);
        return;
    }
    case PK_DATA:
    case PK_AWAY:
    case PK_DISCONNECT: {
        u64 session = r.read_u64();
        if (r.overflowed()) return;
        for (size_t i = 0; i < peers_.size(); i++) {
            Peer &p = peers_[i];
            if (!p.connected || p.session != session) continue;
            if (p.addr != from) {         // NAT rebinding: the session id is the proof, follow the new address
                FL_INFO("server: player %d moved %s -> %s", (int)i + 1, p.addr.str().c_str(), from.str().c_str());
                p.addr = from;
            }
            if (type == PK_DISCONNECT) drop((int)i + 1, "left", false);
            else if (type == PK_AWAY) {
                // as for a lost line, but known at once: nothing more goes to the program that ends, and its Steam session is
                // closed - Steam kept the old one for some 10 s, and the next program did not get through until then
                p.connected = false;
                p.lost_at = now;
                transport_->forget(p.addr);
                FL_INFO("server: player %d (%s) restarts his game's program - slot kept %.0f s", (int)i + 1, p.name.c_str(), cfg_.resume_grace);
                if (on_disconnect) on_disconnect((int)i + 1, "his program restarts");
            }
            else p.conn.receive_packet(data + kDataHeader, size - kDataHeader, now);
            return;
        }
        return;
    }
    }
}

void NetServer::flush(double now)
{
    std::vector<u8> pkt;
    for (Peer &p : peers_) {
        if (!p.connected) continue;
        p.conn.write_packets(now, kDataHeader, [&](const u8 *payload, size_t n) {
            pkt.resize(kDataHeader + n);
            pkt[4] = PK_DATA;
            memcpy(&pkt[5], &p.session, 8);
            memcpy(&pkt[kDataHeader], payload, n);
            seal(pkt.data(), pkt.size());
            send_raw(p.addr, pkt.data(), pkt.size());
        });
    }
}

bool NetServer::send(int slot, u8 channel, u16 type, const std::vector<u8> &data)
{
    Connection *c = connection(slot);
    return c && c->send(channel, type, data);
}

bool NetServer::receive(int &slot, ReceivedMessage &msg)
{
    int n = (int)peers_.size();
    for (int k = 0; k < n; k++) {
        int i = (next_slot_scan_ + k) % n;          // round robin: one chatty player cannot starve the others
        if (peers_[i].connected && peers_[i].conn.receive(msg)) {
            slot = i + 1;
            next_slot_scan_ = (i + 1) % n;
            return true;
        }
    }
    return false;
}

void NetServer::drop(int slot, const char *why, bool notify_peer)
{
    Peer &p = peers_[slot - 1];
    if (notify_peer && p.connected) {
        u8 out[16];
        out[4] = PK_DISCONNECT;
        memcpy(out + 5, &p.session, 8);
        seal(out, 13);
        for (int i = 0; i < 3; i++) send_raw(p.addr, out, 13);
    }
    bool was = p.connected;
    p = Peer();
    p.conn = Connection(cfg_.conn);
    if (was && on_disconnect) on_disconnect(slot, why);
    if (on_slot_freed) on_slot_freed(slot);
}

void NetServer::kick(int slot)
{
    if (slot < 1 || slot > (int)peers_.size() || !peers_[slot - 1].used) return;
    const u64 id = peers_[slot - 1].player_id;
    for (size_t i = kicked_.size(); i-- > 0;) if (kicked_[i].first == id || now_ >= kicked_[i].second) kicked_.erase(kicked_.begin() + i);
    kicked_.push_back({ id, now_ + kKickedFor });
    drop(slot, "kicked", true);
}

void NetServer::shutdown()
{
    for (size_t i = 0; i < peers_.size(); i++) if (peers_[i].used) drop((int)i + 1, "host closed", true);
}

void NetServer::going_away()
{
    for (Peer &p : peers_) {
        if (!p.connected) continue;
        u8 out[16];
        out[4] = PK_DISCONNECT;
        memcpy(out + 5, &p.session, 8);
        seal(out, 13);
        for (int i = 0; i < 3; i++) send_raw(p.addr, out, 13);
    }
}

void NetServer::forget_peers()
{
    for (Peer &p : peers_) if (p.connected) transport_->forget(p.addr);
}

// ================================================================ client
NetClient::NetClient(ITransport *transport, const ClientConfig &cfg) : transport_(transport), cfg_(cfg), conn_(cfg.conn) {}

void NetClient::send_raw(const u8 *data, size_t size) { transport_->send(host_, data, size); }

void NetClient::connect(const Address &host, double now)
{
    // (a session from before: the host's program has restarted, or the line was gone)
    if (had_session_) transport_->forget(host_);
    had_session_ = false;
    host_ = host;
    salt_ = random_u64();
    session_ = 0;
    slot_ = -1;
    reject_ = RejectReason::None;
    state_ = ClientState::Requesting;
    started_ = now;
    last_try_ = -1;
    FL_INFO("client: connecting to %s", host.str().c_str());
}

void NetClient::disconnect()
{
    if (state_ == ClientState::Connected) {
        u8 out[16];
        out[4] = PK_DISCONNECT;
        memcpy(out + 5, &session_, 8);
        seal(out, 13);
        for (int i = 0; i < 3; i++) send_raw(out, 13);
    }
    state_ = ClientState::Disconnected;
}

void NetClient::going_away()
{
    if (state_ != ClientState::Connected) return;
    u8 out[16];
    out[4] = PK_AWAY;
    memcpy(out + 5, &session_, 8);
    seal(out, 13);
    for (int i = 0; i < 3; i++) send_raw(out, 13);
}

void NetClient::update(double now)
{
    u8 buf[2048];
    Address from;
    int n;
    while ((n = transport_->receive(from, buf, sizeof buf)) >= 0)
        if (from == host_) handle(buf, (size_t)n, now);

    if (state_ == ClientState::Requesting || state_ == ClientState::Responding) {
        if (now - started_ > cfg_.connect_timeout) {
            state_ = ClientState::TimedOut;
            FL_WARN("client: no answer from %s", host_.str().c_str());
            if (on_disconnected) on_disconnected("no answer from the host");
            return;
        }
        if (last_try_ >= 0 && now - last_try_ < kRetry) return;
        last_try_ = now;
        u8 out[kRequestSize] = {};
        BitWriter w(out + 4, sizeof out - 4);
        if (state_ == ClientState::Requesting) {
            w.write_u8(PK_CONNECT_REQUEST);
            w.write_u16(kProtocolVersion);
            w.write_u32(cfg_.build_hash);
            w.write_u64(salt_);
        } else {
            w.write_u8(PK_CHALLENGE_RESPONSE);
            w.write_u64(salt_);
            w.write_u32(cookie_time_);
            w.write_u64(cookie_);
            w.write_u16(kProtocolVersion);
            w.write_u32(cfg_.build_hash);
            w.write_u64(cfg_.player_id);
            w.write_u8(cfg_.wanted_side);
            w.write_u64(cfg_.password.empty() ? 0 : password_proof(cfg_.password, cookie_));
            write_name(w, cfg_.name);
        }
        seal(out, sizeof out);               // padded to full size on purpose
        send_raw(out, sizeof out);
    } else if (state_ == ClientState::Connected && conn_.timed_out(now)) {
        state_ = ClientState::TimedOut;
        FL_WARN("client: connection to %s lost", host_.str().c_str());
        if (on_disconnected) on_disconnected("connection lost");
    }
}

void NetClient::handle(const u8 *data, size_t size, double now)
{
    if (!unseal(data, size)) return;
    BitReader r(data + 4, size - 4);
    u8 type = r.read_u8();
    switch (type) {
    case PK_CHALLENGE: {
        u64 salt = r.read_u64();
        u32 t = r.read_u32();
        u64 ck = r.read_u64();
        if (r.overflowed() || salt != salt_ || state_ != ClientState::Requesting) return;
        cookie_ = ck;
        cookie_time_ = t;
        state_ = ClientState::Responding;
        last_try_ = -1;
        return;
    }
    case PK_ACCEPT: {
        u64 salt = r.read_u64(), session = r.read_u64();
        u8 slot = r.read_u8();
        std::string name = read_name(r);
        if (r.overflowed() || salt != salt_ || state_ != ClientState::Responding) return;
        session_ = session;
        slot_ = slot;
        host_name_ = name;
        state_ = ClientState::Connected;
        had_session_ = true;
        conn_.reset(now);
        FL_INFO("client: connected to '%s' as slot %d", name.c_str(), slot);
        if (on_connected) on_connected();
        return;
    }
    case PK_REJECT: {
        u64 salt = r.read_u64();
        u8 why = r.read_u8();
        if (r.overflowed() || salt != salt_ || state_ == ClientState::Connected) return;
        u16 hv = r.read_u16();
        host_protocol_ = r.overflowed() ? 0 : hv;
        reject_ = (RejectReason)why;
        state_ = ClientState::Rejected;
        FL_WARN("client: turned away: %s", reject_text(reject_));
        if (on_disconnected) on_disconnected(reject_text(reject_));
        return;
    }
    case PK_DATA:
    case PK_DISCONNECT: {
        u64 session = r.read_u64();
        if (r.overflowed() || state_ != ClientState::Connected || session != session_) return;
        if (type == PK_DATA) conn_.receive_packet(data + kDataHeader, size - kDataHeader, now);
        else {
            state_ = ClientState::Disconnected;
            FL_INFO("client: the host closed the connection");
            if (on_disconnected) on_disconnected("the host closed the connection");
        }
        return;
    }
    }
}

void NetClient::flush(double now)
{
    if (state_ != ClientState::Connected) return;
    std::vector<u8> pkt;
    conn_.write_packets(now, kDataHeader, [&](const u8 *payload, size_t n) {
        pkt.resize(kDataHeader + n);
        pkt[4] = PK_DATA;
        memcpy(&pkt[5], &session_, 8);
        memcpy(&pkt[kDataHeader], payload, n);
        seal(pkt.data(), pkt.size());
        send_raw(pkt.data(), pkt.size());
    });
}

bool NetClient::send(u8 channel, u16 type, const std::vector<u8> &data)
{
    return state_ == ClientState::Connected && conn_.send(channel, type, data);
}

bool NetClient::receive(ReceivedMessage &msg) { return state_ == ClientState::Connected && conn_.receive(msg); }

}  // namespace fl
