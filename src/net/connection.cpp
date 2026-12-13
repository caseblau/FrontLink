// Packet payload (after the session header that NetServer / NetClient put in front):
//
//   u16 seq, u16 ack, u32 ack_bits          bit i of ack_bits: packet ack-1-i was received
//   then messages until the end:
//     u8  head        bits 0-1 channel, bit 2 fragment, bits 3-7 zero
//     u16 type
//     u16 id          not on Unreliable channels
//     u8  index, u8 count                   fragments only
//     varuint length, then the bytes
#include "connection.h"
#include "bitstream.h"
#include <algorithm>
#include <cmath>

namespace fl {

static size_t varuint_size(size_t v)
{
    size_t n = 1;
    while (v >= 0x80) { v >>= 7; n++; }
    return n;
}

static const size_t kPacketHeader = 8;
static const size_t kUdpOverhead = 28;       // IPv4 + UDP headers, counted against the rate

Connection::Connection(const ConnectionConfig &cfg) : cfg_(cfg) { reset(0); }

void Connection::reset(double now)
{
    for (auto &c : ch_) {
        c = ChannelState();
        c.in.assign(kRecvWindow, InMessage());
    }
    inbox_.clear();
    deliveries_.clear();
    next_seq_ = loss_scan_seq_ = 0;
    for (auto &p : sent_) p = SentPacket();
    for (u32 i = 0; i < kPacketWindow; i++) recv_have_[i] = false;
    recv_latest_ = 0;
    recv_any_ = ack_owed_ = false;
    last_send_ = -1;
    last_receive_ = now;
    stats_ = ConnectionStats();
    stats_.rate = cfg_.rate_initial;
    tokens_ = cfg_.rate_initial * 0.1;
    last_token_time_ = rate_check_at_ = window_start_ = rtt_bucket_start_ = now;
    limited_since_check_ = false;
    acked_since_check_ = lost_since_check_ = 0;
    for (double &b : rtt_min_bucket_) b = 0;
    rtt_bucket_ = 0;
    rttvar_ = 0;
    have_rtt_ = false;
    bytes_sent_window_ = bytes_recv_window_ = 0;
}

u32 Connection::send_tracked(u8 channel, u16 type, const void *data, size_t size)
{
    if (channel >= CH_COUNT || cfg_.channel_type[channel] == ChannelType::ReliableOrdered) return 0;
    if (!send(channel, type, data, size)) return 0;
    u32 token = next_token_++;
    if (!next_token_) next_token_ = 1;
    ch_[channel].out.back().token = token;
    return token;
}

void Connection::notify(u32 token, bool delivered)
{
    if (deliveries_.size() >= 4096) deliveries_.pop_front();         // (nobody reading: the oldest go)
    deliveries_.push_back({ token, delivered });
}

bool Connection::take_delivery(Delivery &out)
{
    if (deliveries_.empty()) return false;
    out = deliveries_.front();
    deliveries_.pop_front();
    return true;
}

bool Connection::send(u8 channel, u16 type, const void *data, size_t size)
{
    if (channel >= CH_COUNT) return false;
    ChannelState &c = ch_[channel];
    ChannelType t = cfg_.channel_type[channel];
    const u8 *p = (const u8 *)data;
    if (t != ChannelType::ReliableOrdered) {
        if (size + 16 + kPacketHeader + 32 > cfg_.mtu || c.out.size() >= cfg_.max_queue[channel]) return false;
        OutMessage m;
        m.type = type;
        m.data.assign(p, p + size);
        if (t == ChannelType::UnreliableSequenced) m.id = c.next_send_id++;
        c.out.push_back(std::move(m));
        return true;
    }
    size_t frags = size <= cfg_.fragment_size ? 1 : (size + cfg_.fragment_size - 1) / cfg_.fragment_size;
    if (frags > 255 || c.out.size() + frags > cfg_.max_queue[channel]) return false;
    for (size_t i = 0; i < frags; i++) {
        OutMessage m;
        m.id = c.next_send_id++;
        m.type = type;
        m.frag_index = (u8)i;
        m.frag_count = (u8)frags;
        size_t off = i * cfg_.fragment_size, n = (std::min)(cfg_.fragment_size, size - off);
        m.data.assign(p + off, p + off + n);
        c.out.push_back(std::move(m));
    }
    return true;
}

size_t Connection::queued(u8 channel) const { return channel < CH_COUNT ? ch_[channel].out.size() : 0; }

size_t Connection::reliable_window_free(u8 channel) const
{
    if (channel >= CH_COUNT) return 0;
    size_t used = ch_[channel].out.size();
    return used >= cfg_.max_queue[channel] ? 0 : cfg_.max_queue[channel] - used;
}

size_t Connection::send_budget() const { return tokens_ > 0 ? (size_t)tokens_ : 0; }

double Connection::resend_delay() const
{
    if (!have_rtt_) return 0.25;
    return clamp(stats_.rtt + 4 * rttvar_ + 0.03, 0.1, 1.5);
}

// ---------------------------------------------------------------- receiving
void Connection::receive_packet(const u8 *data, size_t size, double now)
{
    if (size < kPacketHeader) return;
    BitReader r(data, size);
    u16 seq = r.read_u16(), ack = r.read_u16();
    u32 ack_bits = r.read_u32();
    // implausible numbers are junk (found by fuzzing): a packet far ahead of the newest would make every real one after it
    // "too old", an acknowledgement of a packet never sent would judge every packet in flight
    if (recv_any_ && seq_greater(seq, recv_latest_) && (u16)(seq - recv_latest_) >= kPacketWindow - 64) return;
    if (ack != 0xffff && stats_.packets_sent && !seq_less(ack, next_seq_)) return;
    last_receive_ = now;
    stats_.packets_received++;
    bytes_recv_window_ += size + kUdpOverhead;
    process_acks(ack, ack_bits, now);

    u32 slot = seq % kPacketWindow;
    if (recv_have_[slot] && recv_seq_[slot] == seq) return;                         // a duplicate
    if (recv_any_ && seq_less(seq, recv_latest_) && (u16)(recv_latest_ - seq) >= kPacketWindow - 64) return;   // too old
    if (!recv_any_ || seq_greater(seq, recv_latest_)) {
        if (recv_any_) {
            u16 gap = (u16)(seq - recv_latest_);
            if (gap >= kPacketWindow) for (u32 i = 0; i < kPacketWindow; i++) recv_have_[i] = false;
            else for (u16 s = (u16)(recv_latest_ + 1); s != seq; s++) recv_have_[s % kPacketWindow] = false;
        }
        recv_latest_ = seq;
        recv_any_ = true;
    }
    recv_have_[slot] = true;
    recv_seq_[slot] = seq;
    ack_owed_ = true;

    bool touched[CH_COUNT] = {};
    while (r.bytes_remaining() > 0) {
        u8 head = r.read_u8();
        if (head & 0xf8) break;                     // not a message head: the rest is garbage
        u8 ch = head & 3;
        bool frag = (head & 4) != 0;
        u16 type = r.read_u16();
        ChannelType t = cfg_.channel_type[ch];
        u16 id = t != ChannelType::Unreliable ? r.read_u16() : 0;
        u8 fi = 0, fc = 1;
        if (frag) { fi = r.read_u8(); fc = r.read_u8(); }
        u32 len = r.read_varuint();
        if (r.overflowed() || fc == 0 || fi >= fc || len > r.bytes_remaining()) break;
        std::vector<u8> bytes(len);
        if (len && !r.read_bytes(bytes.data(), len)) break;

        ChannelState &c = ch_[ch];
        if (t == ChannelType::Unreliable) {
            inbox_.push_back({ ch, type, std::move(bytes) });
        } else if (t == ChannelType::UnreliableSequenced) {
            if (!c.any_seq_received || seq_greater(id, c.last_seq_received)) {
                c.last_seq_received = id;
                c.any_seq_received = true;
                inbox_.push_back({ ch, type, std::move(bytes) });
            }
        } else {
            if (seq_less(id, c.next_recv_id) || (u16)(id - c.next_recv_id) >= kRecvWindow) continue;
            InMessage &m = c.in[id % kRecvWindow];
            if (m.valid && m.id == id) continue;
            m.valid = true;
            m.id = id;
            m.type = type;
            m.frag_index = fi;
            m.frag_count = fc;
            m.data = std::move(bytes);
            touched[ch] = true;
        }
    }
    for (u8 ch = 0; ch < CH_COUNT; ch++) if (touched[ch]) deliver_reliable(ch);
}

void Connection::deliver_reliable(u8 chn)
{
    ChannelState &c = ch_[chn];
    for (;;) {
        InMessage &first = c.in[c.next_recv_id % kRecvWindow];
        if (!first.valid || first.id != c.next_recv_id) return;
        if (first.frag_count == 1) {
            inbox_.push_back({ chn, first.type, std::move(first.data) });
            first.valid = false;
            c.next_recv_id++;
            continue;
        }
        u8 n = first.frag_count;
        if (first.frag_index != 0) {                 // a protocol error by the sender: skip it rather than stall forever
            first.valid = false;
            c.next_recv_id++;
            continue;
        }
        for (u8 k = 1; k < n; k++) {
            const InMessage &m = c.in[(u16)(c.next_recv_id + k) % kRecvWindow];
            if (!m.valid || m.id != (u16)(c.next_recv_id + k)) return;     // still waiting for a fragment
        }
        ReceivedMessage out{ chn, first.type, {} };
        for (u8 k = 0; k < n; k++) {
            InMessage &m = c.in[(u16)(c.next_recv_id + k) % kRecvWindow];
            out.data.insert(out.data.end(), m.data.begin(), m.data.end());
            m.valid = false;
            m.data.clear();
        }
        inbox_.push_back(std::move(out));
        c.next_recv_id = (u16)(c.next_recv_id + n);
    }
}

bool Connection::receive(ReceivedMessage &out)
{
    if (inbox_.empty()) return false;
    out = std::move(inbox_.front());
    inbox_.pop_front();
    return true;
}

// ---------------------------------------------------------------- acknowledgements and round trip
void Connection::process_acks(u16 ack, u32 ack_bits, double now)
{
    if (!stats_.packets_sent) return;
    for (int i = 0; i <= 32; i++) {
        if (i > 0 && !(ack_bits & (1u << (i - 1)))) continue;
        u16 s = (u16)(ack - i);
        SentPacket &p = sent_[s % kPacketWindow];
        if (p.valid && p.seq == s && !p.acked) on_packet_acked(p, now);
    }
    // A packet older than one acknowledged now, and still not acknowledged a round trip (and its variation) after it
    // went, was lost (QUIC's time threshold: reordering by jitter is not loss). Waiting for 33 newer packets, as before,
    // took a second or more at FrontLink's packet rates - a stopped unit's last place, if lost, waited that long.
    // Anything sent before the 33 packets just described is lost whatever the time.
    u16 horizon = (u16)(ack - 32);
    double wait = (have_rtt_ ? stats_.rtt * 1.125 + 4 * rttvar_ : 0.25) + cfg_.max_ack_delay;
    while (loss_scan_seq_ != next_seq_ && seq_less(loss_scan_seq_, ack)) {
        SentPacket &p = sent_[loss_scan_seq_ % kPacketWindow];
        bool open = p.valid && p.seq == loss_scan_seq_ && !p.acked;
        if (open && !seq_less(loss_scan_seq_, horizon) && now - p.time < wait) break;      // may still come
        if (open) forget_sent(p);
        loss_scan_seq_++;
    }
}

void Connection::forget_sent(SentPacket &p)
{
    stats_.packets_lost++;
    lost_since_check_++;
    // fast resend: the reliable messages it carried go again on the next packet instead of waiting for their timer
    for (const MessageRef &ref : p.refs) {
        ChannelState &c = ch_[ref.channel];
        if (c.out.empty()) continue;
        u16 idx = (u16)(ref.id - c.out.front().id);
        if (idx < c.out.size() && !c.out[idx].acked) c.out[idx].last_sent = -1;
    }
    for (u32 tok : p.tokens) notify(tok, false);
    p.valid = false;
    p.refs.clear();
    p.tokens.clear();
}

void Connection::on_packet_acked(SentPacket &p, double now)
{
    p.acked = true;
    stats_.packets_acked++;
    acked_since_check_++;
    double sample = now - p.time;
    if (sample >= 0) {
        if (!have_rtt_) {
            stats_.rtt = sample;
            rttvar_ = sample / 2;
            have_rtt_ = true;
        } else {
            rttvar_ = 0.75 * rttvar_ + 0.25 * std::fabs(sample - stats_.rtt);
            stats_.rtt = 0.875 * stats_.rtt + 0.125 * sample;
        }
        stats_.jitter = rttvar_;
        if (now - rtt_bucket_start_ >= 5.0) {
            rtt_bucket_ = (rtt_bucket_ + 1) % 6;
            rtt_min_bucket_[rtt_bucket_] = 0;
            rtt_bucket_start_ = now;
        }
        double &b = rtt_min_bucket_[rtt_bucket_];
        if (b == 0 || sample < b) b = sample;
        double m = 0;
        for (double v : rtt_min_bucket_) if (v > 0 && (m == 0 || v < m)) m = v;
        stats_.rtt_min = m;
    }
    for (const MessageRef &ref : p.refs) {
        ChannelState &c = ch_[ref.channel];
        if (c.out.empty()) continue;
        u16 idx = (u16)(ref.id - c.out.front().id);
        if (idx < c.out.size()) c.out[idx].acked = true;
    }
    for (u32 tok : p.tokens) notify(tok, true);
    p.refs.clear();
    p.tokens.clear();
    for (auto &c : ch_)
        while (!c.out.empty() && c.out.front().acked) c.out.pop_front();
}

// ---------------------------------------------------------------- rate control
// Every 250 ms: the round trip above the lowest of the last 30 s is time spent in queues. Queues growing (or heavy loss)
// mean the line is full: back off to 70%. Short queues while we had more to send than we were allowed: probe upward.
void Connection::update_rate(double now)
{
    if (now < rate_check_at_) return;
    rate_check_at_ = now + 0.25;
    // loss is judged over at least 16 packets, and smoothed: 4 of 16 lost on a 5% line is chance, not a full line
    u32 total = acked_since_check_ + lost_since_check_;
    bool judged = total >= 16;
    double sample = judged ? (double)lost_since_check_ / total : 0;
    if (judged) stats_.loss = stats_.loss * 0.8 + sample * 0.2;
    double queuing = have_rtt_ ? stats_.rtt - stats_.rtt_min : 0;
    double &rate = stats_.rate;
    if (have_rtt_ && (queuing > 0.15 || stats_.loss > 0.15)) rate *= 0.7;
    else if (limited_since_check_ && queuing < 0.08) rate = rate * 1.1 + 6 * 1024;
    // (units' places only go out less often without it: 2% a look, and no further once anything queues. At the pace above a
    // slow line filled up again and again, and every unit was shown up to 0.8 s late)
    else if (have_rtt_ && wants_more_ && queuing < (std::min)(0.08, 0.03 + 3 * rttvar_)) rate = rate * 1.02 + 512;
    rate = clamp(rate, cfg_.rate_min, cfg_.rate_max);
    limited_since_check_ = wants_more_ = false;
    if (judged) acked_since_check_ = lost_since_check_ = 0;

    if (now - window_start_ >= 1.0) {
        double span = now - window_start_;
        stats_.send_bps = bytes_sent_window_ / span;
        stats_.recv_bps = bytes_recv_window_ / span;
        bytes_sent_window_ = bytes_recv_window_ = 0;
        window_start_ = now;
    }
}

// ---------------------------------------------------------------- sending
void Connection::write_packets(double now, size_t header_room, const std::function<void(const u8 *, size_t)> &out)
{
    update_rate(now);
    double dt = now - last_token_time_;
    last_token_time_ = now;
    if (dt > 0) tokens_ = (std::min)(tokens_ + stats_.rate * dt, (std::max)(stats_.rate * 0.1, (double)cfg_.mtu * 4));

    static const u8 order[CH_COUNT] = { CH_EVENTS, CH_LATEST, CH_STATE, CH_BULK };    // what goes first into a packet
    const double resend = resend_delay();
    const size_t cap = cfg_.mtu > header_room + kPacketHeader ? cfg_.mtu - header_room : 0;
    std::vector<u8> buf(cfg_.mtu);

    auto has_due = [&]() {
        for (u8 ch = 0; ch < CH_COUNT; ch++) {
            const ChannelState &c = ch_[ch];
            if (cfg_.channel_type[ch] != ChannelType::ReliableOrdered) {
                for (const OutMessage &m : c.out) if (m.last_sent < 0) return true;
                continue;
            }
            size_t n = (std::min)(c.out.size(), (size_t)kSendWindow);
            for (size_t i = 0; i < n; i++)
                if (!c.out[i].acked && (c.out[i].last_sent < 0 || now - c.out[i].last_sent >= resend)) return true;
        }
        return false;
    };

    for (int packets = 0; packets < 64; packets++) {
        bool due = has_due();
        bool must = packets == 0 && (ack_owed_ || last_send_ < 0 || now - last_send_ >= cfg_.keepalive);
        if (!due && !must) break;
        if (tokens_ <= 0 && !must) { limited_since_check_ = true; break; }

        BitWriter w(buf.data(), cap);
        u16 seq = next_seq_;
        u32 ack_bits = 0;
        for (int i = 1; i <= 32; i++) {
            u16 s = (u16)(recv_latest_ - i);
            if (recv_any_ && recv_have_[s % kPacketWindow] && recv_seq_[s % kPacketWindow] == s) ack_bits |= 1u << (i - 1);
        }
        w.write_u16(seq);
        w.write_u16(recv_any_ ? recv_latest_ : (u16)0xffff);
        w.write_u32(ack_bits);

        SentPacket &slot = sent_[seq % kPacketWindow];
        if (slot.valid && !slot.acked) forget_sent(slot);       // never acknowledged in 1024 packets
        slot = SentPacket();
        bool wrote = false;
        for (u8 ch : order) {
            ChannelState &c = ch_[ch];
            ChannelType t = cfg_.channel_type[ch];
            size_t n = t == ChannelType::ReliableOrdered ? (std::min)(c.out.size(), (size_t)kSendWindow) : c.out.size();
            for (size_t i = 0; i < n; i++) {
                OutMessage &m = c.out[i];
                if (t == ChannelType::ReliableOrdered && (m.acked || (m.last_sent >= 0 && now - m.last_sent < resend))) continue;
                if (t != ChannelType::ReliableOrdered && m.last_sent >= 0) continue;           // already went this tick
                bool frag = m.frag_count > 1;
                size_t need = 1 + 2 + (t != ChannelType::Unreliable ? 2 : 0) + (frag ? 2 : 0) + varuint_size(m.data.size()) + m.data.size();
                if (w.bytes_written() + need > cap) continue;
                w.write_u8((u8)(ch | (frag ? 4 : 0)));
                w.write_u16(m.type);
                if (t != ChannelType::Unreliable) w.write_u16(m.id);
                if (frag) { w.write_u8(m.frag_index); w.write_u8(m.frag_count); }
                w.write_varuint((u32)m.data.size());
                if (!m.data.empty()) w.write_bytes(m.data.data(), m.data.size());
                if (t == ChannelType::ReliableOrdered) {
                    if (m.last_sent >= 0) stats_.resends++;
                    slot.refs.push_back({ ch, m.id });
                } else if (m.token) {
                    slot.tokens.push_back(m.token);
                }
                m.last_sent = now;
                wrote = true;
            }
        }
        size_t len = w.finish();
        slot.valid = true;
        slot.seq = seq;
        slot.time = now;
        slot.bytes = (u32)len;
        next_seq_++;
        stats_.packets_sent++;
        out(buf.data(), len);
        double cost = (double)(len + header_room + kUdpOverhead);
        tokens_ -= cost;
        bytes_sent_window_ += cost;
        last_send_ = now;
        ack_owed_ = false;
        if (!wrote) break;          // an ack/keepalive only packet
    }
    // unreliable messages that did not fit this tick are dropped: the next tick has newer ones
    for (u8 ch = 0; ch < CH_COUNT; ch++)
        if (cfg_.channel_type[ch] != ChannelType::ReliableOrdered) {
            for (const OutMessage &m : ch_[ch].out)
                if (m.token && m.last_sent < 0) notify(m.token, false);           // never left
            ch_[ch].out.clear();
        }
}

}  // namespace fl
