#include "file_transfer.h"
#include "../session.h"
#include "../../core/hash.h"
#include "../../core/log.h"
#include "../../core/pack.h"
#include <algorithm>
#include <cstring>

namespace fl {

void FileTransferSystem::send_file(Session &, int slot, u32 id, const std::string &name, std::vector<u8> data)
{
    Outgoing o;
    o.id = id;
    o.name = name;
    o.data = std::move(data);
    out_[slot].push_back(std::move(o));
}

bool FileTransferSystem::sending(int slot, u32 id, Progress *p) const
{
    auto it = out_.find(slot);
    if (it == out_.end()) return false;
    for (const Outgoing &o : it->second)
        if (o.id == id) {
            if (p) { p->done = o.offset; p->size = (u32)o.data.size(); }
            return true;
        }
    return false;
}

void FileTransferSystem::stop_sending(Session &s, int slot, u32 id)
{
    auto it = out_.find(slot);
    if (it == out_.end()) return;
    auto &list = it->second;
    for (size_t i = list.size(); i-- > 0;) {
        if (list[i].id != id) continue;
        if (list[i].begun) {
            FileStopMsg m;
            m.id = id;
            s.send_msg(slot, CH_BULK, MSG_FILE_STOP, m);
        }
        FL_INFO("files: '%s' is not sent on to player %d (%u of %zu bytes were)", list[i].name.c_str(), slot, list[i].offset, list[i].data.size());
        list.erase(list.begin() + i);
    }
}

bool FileTransferSystem::receiving(int from, u32 id, Progress *p) const
{
    auto it = in_.find({ from, id });
    if (it == in_.end()) return false;
    if (p) { p->done = it->second.received; p->size = it->second.size; }
    return true;
}

void FileTransferSystem::on_player_joined(Session &s, int slot, bool)
{
    FileTakesMsg t;
    t.packed = pack_available() ? 1 : 0;
    s.send_msg(slot, CH_EVENTS, MSG_FILE_TAKES, t);
}

void FileTransferSystem::on_player_left(Session &, int slot)
{
    takes_packed_.erase(slot);
    heard_takes_.erase(slot);
    out_.erase(slot);
    for (auto it = in_.begin(); it != in_.end();) it = it->first.first == slot ? in_.erase(it) : ++it;
}

void FileTransferSystem::net_tick(Session &s, double now)
{
    for (auto &entry : out_) {
        int slot = entry.first;
        Connection *c = s.connection(slot);
        if (!c) continue;
        auto &list = entry.second;
        while (!list.empty()) {
            Outgoing &o = list.front();
            if (!o.begun) {
                if (o.data.size() >= kPackFrom && pack_available() && !heard_takes_.count(slot)) {
                    if (o.waits_since < 0) o.waits_since = now;
                    if (now - o.waits_since < kWaitTakes) break;
                }
                if (!o.full && !o.tried && o.data.size() >= kPackFrom && takes_packed(slot)) {
                    std::vector<u8> packed;
                    o.tried = true;
                    if (pack_bytes(o.data, packed)) {
                        o.full = (u32)o.data.size();
                        o.data.swap(packed);
                    }
                }
                FileBeginPackedMsg p;
                p.full = o.full;
                FileBeginMsg &b = p.file;
                b.id = o.id;
                b.name = o.name;
                b.size = (u32)o.data.size();
                b.hash = fnv64(o.data.data(), o.data.size());
                if (!(o.full ? s.send_msg(slot, CH_BULK, MSG_FILE_BEGIN_PACKED, p) : s.send_msg(slot, CH_BULK, MSG_FILE_BEGIN, b))) break;
                o.begun = true;
                if (o.full) packed_sent_++;
                if (o.full) FL_INFO("files: sending '%s' (%u bytes, packed from %u) to player %d", o.name.c_str(), b.size, o.full, slot);
                else FL_INFO("files: sending '%s' (%u bytes) to player %d", o.name.c_str(), b.size, slot);
            }
            // keep the bulk channel fed but never flooded: other bulk messages (states, manifests) still get through
            while (o.offset < o.data.size() && c->queued(CH_BULK) < 128) {
                FileChunkMsg ch;
                ch.id = o.id;
                ch.offset = o.offset;
                size_t n = (std::min)(kChunk, o.data.size() - o.offset);
                ch.data.assign(o.data.begin() + o.offset, o.data.begin() + o.offset + n);
                if (!s.send_msg(slot, CH_BULK, MSG_FILE_CHUNK, ch)) break;
                o.offset += (u32)n;
            }
            if (o.offset < o.data.size()) break;
            list.erase(list.begin());
        }
    }
}

void FileTransferSystem::begin_incoming(int from, const FileBeginMsg &b, u32 full)
{
    size_t count = 0;
    u64 bytes = (u64)b.size + full;
    for (auto &kv : in_)
        if (kv.first.first == from && kv.first.second != b.id) { count++; bytes += (u64)kv.second.size + kv.second.full; }
    if (count >= kMaxIncoming || bytes > kMaxIncomingBytes) {
        FL_WARN("files: player %d sends more than this game takes at once - '%s' refused", from, b.name.c_str());
        return;
    }
    Incoming &in = in_[{ from, b.id }];
    in = Incoming();
    in.name = b.name;
    in.size = b.size;               // the memory is taken as the chunks come, not on the sender's word
    in.full = full;
    in.hash = b.hash;
    if (b.size == 0) {             // an empty file has no chunks: it is complete now
        if (!full) notify(from, b.id, in.name, in.data);
        in_.erase({ from, b.id });
    }
}

bool FileTransferSystem::on_message(Session &, int from, const ReceivedMessage &m)
{
    if (m.type == MSG_FILE_TAKES) {
        FileTakesMsg t;
        if (!decode(m.data, t)) return true;
        heard_takes_.insert(from);
        if (t.packed == 1) takes_packed_.insert(from);
        else takes_packed_.erase(from);
        return true;
    }
    if (m.type == MSG_FILE_BEGIN) {
        FileBeginMsg b;
        if (decode(m.data, b)) begin_incoming(from, b, 0);
        return true;
    }
    if (m.type == MSG_FILE_BEGIN_PACKED) {
        FileBeginPackedMsg p;
        if (decode(m.data, p)) begin_incoming(from, p.file, p.full);
        return true;
    }
    if (m.type == MSG_FILE_STOP) {
        FileStopMsg st;
        if (decode(m.data, st)) in_.erase({ from, st.id });
        return true;
    }
    if (m.type == MSG_FILE_CHUNK) {
        FileChunkMsg c;
        if (!decode(m.data, c)) return true;
        auto it = in_.find({ from, c.id });
        if (it == in_.end()) return true;
        Incoming &in = it->second;
        if ((u64)c.offset + c.data.size() > in.size) {
            FL_WARN("files: chunk outside '%s' from player %d - transfer dropped", in.name.c_str(), from);
            in_.erase(it);
            return true;
        }
        if (in.data.size() < c.offset + c.data.size()) in.data.resize(c.offset + c.data.size());
        memcpy(in.data.data() + c.offset, c.data.data(), c.data.size());
        in.received += (u32)c.data.size();
        if (in.received >= in.size) {
            in.data.resize(in.size);
            bool ok = fnv64(in.data.data(), in.data.size()) == in.hash;
            FL_INFO("files: '%s' (%zu bytes) from player %d %s", in.name.c_str(), in.data.size(), from, ok ? "complete" : "FAILED its hash");
            if (ok && in.full) {
                std::vector<u8> plain;
                ok = unpack_bytes(in.data, in.full, plain);
                if (ok) in.data.swap(plain);
                else FL_WARN("files: '%s' could not be unpacked to its %u bytes - dropped", in.name.c_str(), in.full);
            }
            if (ok) notify(from, c.id, in.name, in.data);
            in_.erase(it);
        }
        return true;
    }
    return false;
}

void FileTransferSystem::notify(int from, u32 id, const std::string &name, std::vector<u8> &data)
{
    if (on_completed) on_completed(from, id, name, data);
    for (auto &l : listeners_) l(from, id, name, data);
}

}  // namespace fl
