// One connection between two games: every kind of traffic shares one packet stream, one acknowledgement scheme, one
// round-trip estimate and one rate controller.
//
// MiusPlayer ran a separate scheme per stream: transforms unacknowledged, unit states with their own ack packets and their
// own rate control, events with their own sequence/ack/resend, images by request/response, so each had its own bugs, its
// own timers and no idea what the others were using. Here:
//
//   * Every packet carries seq, the newest seq received from the other side and 32 bits saying which of the 32 before that
//     arrived. Acks ride on every packet both ways; nothing is acknowledged separately.
//   * Messages travel on channels. A packet holds messages of several channels; when a packet is acknowledged, every
//     reliable message in it is too.
//       Unreliable           sent once, if there is room this tick (the newest state wins anyway)
//       UnreliableSequenced  as above, and the receiver drops anything older than what it already has
//       ReliableOrdered      resent until acknowledged, delivered once and in order; big messages are split into fragments
//   * Separate reliable channels do not block each other: a 40 MB file on the bulk channel never delays an order or a shot
//     on the events channel.
//   * One rate controller (delay- and loss-based, the controller MiusPlayer used for unit states only) budgets every byte.
//     State traffic asks send_budget() how much it may write this tick, so the replication layer picks *which* units to send
//     instead of being cut off at random.
#pragma once
#include "../core/types.h"
#include <deque>
#include <functional>
#include <vector>

namespace fl {

enum class ChannelType : u8 { Unreliable, UnreliableSequenced, ReliableOrdered };

enum Channel : u8 {
    CH_STATE = 0,      // unreliable: unit transforms, animation, gun angles
    CH_LATEST = 1,     // unreliable sequenced: clock, player wishes, roster
    CH_EVENTS = 2,     // reliable ordered: shots, hits, orders, chat, phase changes
    CH_BULK = 3,       // reliable ordered: files (battle description, saves), full unit states, manifests
    CH_COUNT = 4
};

struct ConnectionConfig {
    ChannelType channel_type[CH_COUNT] = { ChannelType::Unreliable, ChannelType::UnreliableSequenced,
                                           ChannelType::ReliableOrdered, ChannelType::ReliableOrdered };
    u32 max_queue[CH_COUNT] = { 512, 64, 4096, 4096 };     // messages waiting per channel; send() refuses beyond
    size_t mtu = 1200;                 // bytes per datagram (headers included): safe on every path, also over Steam relays
    size_t fragment_size = 1024;       // reliable messages larger than this are split
    double keepalive = 0.1;            // send at least this often, even with nothing to say (it carries the acks)
    double timeout = 8.0;              // no packet for this long: the connection is lost
    double max_ack_delay = 0.04;       // the other side acknowledges with its next packet: at most a network tick later
    double rate_initial = 160 * 1024;  // bytes per second
    double rate_min = 24 * 1024;
    double rate_max = 2048 * 1024;
};

struct ConnectionStats {
    double rtt = 0, rtt_min = 0, jitter = 0;   // seconds (smoothed round trip, lowest of the last 30 s, mean deviation)
    double loss = 0;                           // fraction of packets lost, smoothed
    double rate = 0;                           // what the controller allows now, bytes per second
    double send_bps = 0, recv_bps = 0;         // what was actually sent / received, bytes per second
    u64 packets_sent = 0, packets_received = 0, packets_acked = 0, packets_lost = 0, resends = 0;
};

struct ReceivedMessage {
    u8 channel = 0;
    u16 type = 0;
    std::vector<u8> data;
};

class Connection {
public:
    explicit Connection(const ConnectionConfig &cfg = ConnectionConfig());
    void reset(double now);

    // Queue a message. False when it cannot be accepted: the channel is full, or an unreliable message is larger than
    // one packet. (Reliable messages may be up to 255 fragments.)
    bool send(u8 channel, u16 type, const void *data, size_t size);
    bool send(u8 channel, u16 type, const std::vector<u8> &data) { return send(channel, type, data.data(), data.size()); }
    // An unreliable message whose fate the sender wants to know: the token (never 0; 0: not accepted) comes back once in
    // take_delivery - delivered when the packet that carried it is acknowledged, lost when that packet is judged lost
    // or the message never left. (FrontLink's transforms resend what a lost packet carried at once.)
    u32 send_tracked(u8 channel, u16 type, const void *data, size_t size);
    struct Delivery { u32 token = 0; bool delivered = false; };
    bool take_delivery(Delivery &out);
    size_t queued(u8 channel) const;            // messages not yet acknowledged (reliable) or not yet sent
    size_t reliable_window_free(u8 channel) const;

    // Bytes the rate controller lets this connection send now. Producers of unreliable state size their output to it.
    size_t send_budget() const;
    // The caller had more to send than that. Who sizes its output to the budget never runs into it: without this word the
    // rate, once lowered by a bad patch, would not be tried upward again. (Gently: see update_rate.)
    void want_more() { wants_more_ = true; }

    // Decode one datagram's payload (the part after the session header). Bad data is ignored.
    void receive_packet(const u8 *data, size_t size, double now);
    // Build and hand over this tick's datagrams (payload only; the caller adds the session header).
    void write_packets(double now, size_t header_room, const std::function<void(const u8 *, size_t)> &out);
    bool receive(ReceivedMessage &out);

    bool timed_out(double now) const { return now - last_receive_ > cfg_.timeout; }
    double last_receive() const { return last_receive_; }
    const ConnectionStats &stats() const { return stats_; }
    const ConnectionConfig &config() const { return cfg_; }

private:
    struct OutMessage {
        u16 id = 0, type = 0;
        u8 frag_index = 0, frag_count = 1;
        std::vector<u8> data;
        double last_sent = -1;
        bool acked = false;
        u32 token = 0;                         // unreliable, tracked
    };
    struct InMessage {
        bool valid = false;
        u16 id = 0, type = 0;
        u8 frag_index = 0, frag_count = 1;
        std::vector<u8> data;
    };
    struct MessageRef { u8 channel; u16 id; };
    struct SentPacket {
        bool valid = false, acked = false;
        u16 seq = 0;
        double time = 0;
        u32 bytes = 0;
        std::vector<MessageRef> refs;
        std::vector<u32> tokens;
    };
    struct ChannelState {
        std::deque<OutMessage> out;            // reliable: ids ascending from out.front().id; unreliable: this tick's
        u16 next_send_id = 0;
        // receive side
        std::vector<InMessage> in;             // reliable ring, kRecvWindow entries
        u16 next_recv_id = 0;
        u16 last_seq_received = 0xffff;        // unreliable sequenced
        bool any_seq_received = false;
    };

    static const u32 kPacketWindow = 1024, kRecvWindow = 1024, kSendWindow = 256;

    void process_acks(u16 ack, u32 ack_bits, double now);
    void on_packet_acked(SentPacket &p, double now);
    void deliver_reliable(u8 ch);
    void update_rate(double now);
    double resend_delay() const;
    void forget_sent(SentPacket &p);

    ConnectionConfig cfg_;
    ChannelState ch_[CH_COUNT];
    std::deque<ReceivedMessage> inbox_;
    std::deque<Delivery> deliveries_;
    u32 next_token_ = 1;
    void notify(u32 token, bool delivered);

    // packets
    u16 next_seq_ = 0;
    u16 loss_scan_seq_ = 0;                // oldest sent packet not yet judged received or lost
    SentPacket sent_[kPacketWindow];
    bool recv_have_[kPacketWindow] = {};
    u16 recv_seq_[kPacketWindow] = {};
    u16 recv_latest_ = 0;
    bool recv_any_ = false;
    bool ack_owed_ = false;

    // timing and rate
    double last_send_ = -1, last_receive_ = 0;
    double tokens_ = 0, last_token_time_ = 0;
    double rate_check_at_ = 0;
    bool limited_since_check_ = false, wants_more_ = false;
    u32 acked_since_check_ = 0, lost_since_check_ = 0;
    double rtt_min_bucket_[6] = {};
    double rtt_bucket_start_ = 0;
    int rtt_bucket_ = 0;
    double rttvar_ = 0;
    bool have_rtt_ = false;
    double bytes_sent_window_ = 0, bytes_recv_window_ = 0, window_start_ = 0;

    ConnectionStats stats_;
};

}  // namespace fl
