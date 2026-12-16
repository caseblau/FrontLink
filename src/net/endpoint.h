// Host and client endpoints: the handshake, player slots, reconnection, and the session header on every datagram.
//
// Datagram:  u32 crc32(protocol id + rest) | u8 type | body
//   ConnectRequest     client -> host   version, build, client salt; padded to 256 bytes so the (short) answer can never be
//                                       used to amplify traffic toward a forged address
//   Challenge          host -> client   a cookie: keyed hash of (address, salt, time). The host keeps no state for it.
//   ChallengeResponse  client -> host   the cookie back, player id, name, side wanted, password proof
//   Accept / Reject    host -> client   session id and slot, or why not
//   Data               both             u64 session id, then the Connection payload
//   Disconnect         both             u64 session id
//   InfoRequest        anyone -> host   a nonce; padded to 256 bytes as ConnectRequest (the answer is shorter)
//   Info               host -> asker    the nonce, then what the game is (HostInfo): the list of games on the LAN and of
//                                       recent hosts, before joining. Older hosts do not answer it (and are listed so)
//
// The host's game is slot 0; joining players get slots 1..max. A player whose connection is lost keeps his slot for
// resume_grace seconds and gets it back (with on_connect(slot, resumed = true)) when the same player id connects again,
// the way MiusPlayer's host waited 90 s for a lost joiner - but with any number of players and without matching names.
#pragma once
#include "connection.h"
#include "transport.h"
#include "../core/hash.h"
#include <string>

namespace fl {

static const u32 kProtocolId = 0x4B4E4C46;        // "FLNK"
static const u16 kProtocolVersion = 2;     // 2: the clock says whom the host waits for; MSG_STATE_SAME
static const u16 kDefaultPort = 1943;

enum class RejectReason : u8 { None = 0, Version, Build, Full, Password, Banned, Locked, Kicked };
const char *reject_text(RejectReason r);
// What a turned-away player is told: why, in words, and what to do about it. host_protocol: the host's network
// version, as its answer said (0: it did not say)
std::string reject_advice(RejectReason r, u16 host_protocol);

// A host's answer to "what game is this?"
struct HostInfo {
    u16 protocol = 0;                   // its network version: joinable when it is ours
    u32 build = 0;                      // its game build's hash
    u8 players = 0, max_players = 0;    // the host counted in
    bool password = false, locked = false, in_battle = false, versus = false;
    u8 mode = 0;                        // LobbyMode
    std::string name, place, version;   // the host's player name, what it set up, its FrontLink version ("0.4.0")
};
static const size_t kInfoRequestSize = 256;
size_t write_info_request(u8 *buf, size_t cap, u64 nonce);       // cap >= kInfoRequestSize
bool read_info(const u8 *data, size_t size, u64 &nonce, HostInfo &out);

struct ServerConfig {
    int max_players = 8;                // including the host
    std::string name = "FrontLink host";
    std::string password;               // empty: none
    u32 build_hash = 0;                 // the game build; a client with another one is turned away
    double resume_grace = 90;           // seconds a lost player's slot is kept
    std::string version;                // FrontLink's, for the info answer
    ConnectionConfig conn;
};

struct ClientConfig {
    std::string name = "player";
    std::string password;
    u64 player_id = 0;                  // stable per player across his game's programs (opgame -> tacgame)
    u32 build_hash = 0;
    u8 wanted_side = 0;                 // 0: whichever the host does not play
    double connect_timeout = 10;
    ConnectionConfig conn;
};

struct Peer {
    bool used = false, connected = false;
    Address addr;
    u64 session = 0, client_salt = 0, player_id = 0;
    std::string name;
    u8 wanted_side = 0;
    double lost_at = 0;
    Connection conn;
};

class NetServer {
public:
    NetServer(ITransport *transport, const ServerConfig &cfg);
    void update(double now);            // read every waiting datagram, handle handshakes, notice lost players
    void flush(double now);             // send every connection's packets
    bool send(int slot, u8 channel, u16 type, const std::vector<u8> &data);
    bool receive(int &slot, ReceivedMessage &msg);
    // out of the game, and turned away for kKickedFor seconds: his game takes it for a lost connection and comes straight
    // back - the refusal ends that. After it he may join again by himself.
    void kick(int slot);
    static constexpr double kKickedFor = 30;
    // kicked, and turned away from now on: his player id and his address (its IP, any port; a Steam id)
    void ban(int slot);
    size_t banned() const { return banned_ids_.size(); }
    // locked: nobody new may join; a player whose slot is kept for him (resume_grace) still comes back
    void set_locked(bool locked) { locked_ = locked; }
    bool locked() const { return locked_; }
    // the lobby's part of the info answer (mode, sides, a battle running, what is set up)
    void set_game_info(u8 mode, bool versus, bool in_battle, const std::string &place);
    void shutdown();
    // this program ends and the next one takes the session up again: every player's game is told (it starts to reconnect at
    // once), nothing else changes here. forget_peers: what the transport holds open to them, once that is on its way
    void going_away();
    void forget_peers();

    int max_slots() const { return (int)peers_.size() + 1; }
    const Peer *peer(int slot) const;
    Connection *connection(int slot);
    std::vector<int> connected_slots() const;

    std::function<void(int slot, bool resumed)> on_connect;
    std::function<void(int slot, const char *why)> on_disconnect;      // the slot stays reserved during resume_grace
    std::function<void(int slot)> on_slot_freed;                       // grace over: the slot is free again

private:
    void handle(const Address &from, const u8 *data, size_t size, double now);
    void send_raw(const Address &to, const u8 *data, size_t size);
    void drop(int slot, const char *why, bool notify_peer);
    u64 cookie(const Address &a, u64 salt, u32 t) const;

    ITransport *transport_;
    ServerConfig cfg_;
    void answer_info(const Address &from, u64 nonce);
    bool is_banned(const Address &a, u64 player_id) const;

    std::vector<Peer> peers_;           // slot = index + 1
    SipKey secret_;
    double now_ = 0;
    int next_slot_scan_ = 0;
    bool locked_ = false;
    std::vector<u64> banned_ids_;
    std::vector<std::pair<u64, double>> kicked_;        // player id, until when
    std::vector<Address> banned_addrs_;
    HostInfo game_;                      // mode, versus, in_battle, place
    double info_second_ = -1;
    int info_answers_ = 0;               // this second's (at most kInfoPerSecond: no amplifier, no busy loop)
};

enum class ClientState { Disconnected, Requesting, Responding, Connected, Rejected, TimedOut };
const char *client_state_text(ClientState s);

class NetClient {
public:
    NetClient(ITransport *transport, const ClientConfig &cfg);
    void connect(const Address &host, double now);
    void disconnect();
    void going_away();          // this program ends, the next one comes back for the slot: the host keeps it
    void forget_host() { transport_->forget(host_); }
    void update(double now);
    void flush(double now);
    bool send(u8 channel, u16 type, const std::vector<u8> &data);
    bool receive(ReceivedMessage &msg);

    ClientState state() const { return state_; }
    RejectReason reject_reason() const { return reject_; }
    u16 host_protocol() const { return host_protocol_; }     // the refusing host's network version (0: it did not say)
    int slot() const { return slot_; }
    const std::string &host_name() const { return host_name_; }
    Connection &connection() { return conn_; }
    const Address &host() const { return host_; }

    std::function<void()> on_connected;
    std::function<void(const char *why)> on_disconnected;

private:
    void handle(const u8 *data, size_t size, double now);
    void send_raw(const u8 *data, size_t size);

    ITransport *transport_;
    ClientConfig cfg_;
    ClientState state_ = ClientState::Disconnected;
    RejectReason reject_ = RejectReason::None;
    u16 host_protocol_ = 0;
    Address host_;
    u64 salt_ = 0, session_ = 0, cookie_ = 0;
    u32 cookie_time_ = 0;
    int slot_ = -1;
    std::string host_name_;
    double started_ = 0, last_try_ = -1;
    bool had_session_ = false;          // connected since the last connect()
    Connection conn_;
};

// Random 64-bit value (BCryptGenRandom): salts, secrets, player ids.
u64 random_u64();

}  // namespace fl
