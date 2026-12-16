#include "number_system.h"
#include "../session.h"
#include "../../core/log.h"
#include <algorithm>

namespace fl {

bool NumberSystem::read_table(Session &s, DescTableMsg &t, bool objects)
{
    t.entries.clear();
    IWorld *w = s.world();
    if (!w) return false;
    bool ok = objects ? w->object_places(t.entries) : w->descriptions(t.entries);
    if (!ok || t.entries.empty() || t.entries.size() > kMaxDescriptions) return false;
    t.generation = (u32)t.entries.size();
    return true;
}

// (a list of more than about 13,000 is larger than the 64 KB other messages may have: it was never sent)
static void send_table(Session &s, const std::vector<int> &to, u16 type, DescTableMsg &t)
{
    const std::vector<u8> bytes = encode(t, 512 * 1024);
    for (int slot : to)
        if (bytes.empty() || !s.send(slot, CH_BULK, type, bytes))
            FL_WARN("numbers: a table of %zu (%zu bytes) could not be sent to player %d", t.entries.size(), bytes.size(), slot);
}

bool NumberSystem::send_descriptions(Session &s, const std::vector<int> &to, u32 &count)
{
    DescTableMsg t;
    if (!read_table(s, t, false)) return false;
    count = t.generation;
    send_table(s, to, MSG_DESC_TABLE, t);
    std::vector<DescWords> words;
    if (!s.world()->description_words(words) || words.empty() || words.size() > kMaxDescWords) return true;
    DescWordsMsg w;
    w.generation = t.generation;
    w.total = (u32)words.size();
    for (size_t at = 0; at < words.size(); at += kDescWordsPerMessage) {
        w.first = (u32)at;
        w.entries.assign(words.begin() + at, words.begin() + (std::min)(words.size(), at + kDescWordsPerMessage));
        const std::vector<u8> bytes = encode(w, 256 * 1024);
        for (int slot : to)
            if (bytes.empty() || !s.send(slot, CH_BULK, MSG_DESC_WORDS, bytes))
                FL_WARN("numbers: the descriptions' contents (%zu bytes) could not be sent to player %d", bytes.size(), slot);
    }
    return true;
}

void NumberSystem::on_player_joined(Session &s, int slot, bool)
{
    if (!s.is_host()) {
        got_generation_ = got_obj_generation_ = 0;          // (a host who is back may have fewer than before)
        words_.clear();
        return;
    }
    DescTableMsg t;
    u32 count = 0;
    if (send_descriptions(s, { slot }, count) && !sent_count_) sent_count_ = count;       // (the others get it from net_tick when it grows)
    if (read_table(s, t, true)) {
        send_table(s, { slot }, MSG_OBJECT_TABLE, t);
        if (!sent_objects_) sent_objects_ = t.generation;
    }
}

u32 NumberSystem::count_here(Session &s, bool objects) const
{
    IWorld *w = s.world();
    return !w ? 0 : objects ? w->object_place_count() : w->description_count();
}

void NumberSystem::net_tick(Session &s, double now)
{
    if (s.is_client()) {
        for (int k = 0; k < 2; k++) {
            const bool objects = k == 1;
            Theirs &t = theirs_[k];
            if (t.table.entries.empty() || now < t.again) continue;
            const u32 here = count_here(s, objects);
            const bool whole = objects ? obj_ready_ && !obj_stats_.lost : ready_ && !stats_.lost;
            if (!here || whole || here == t.matched_with) continue;
            t.again = now + t.every;
            t.every = (std::min)(t.every * 2, 60.0);
            take(s, t.table, objects);
        }
        return;
    }
    if (!s.is_host() || now < next_check_) return;
    next_check_ = now + check_every;
    IWorld *w = s.world();
    if (!w || s.remote_slots().empty()) return;
    DescTableMsg t;
    u32 count = w->description_count();
    if (count && count != sent_count_ && send_descriptions(s, s.remote_slots(), count)) {
        if (sent_count_) FL_INFO("numbers: %u descriptions now (were %u) - the table went out again", count, sent_count_);
        sent_count_ = count;
    }
    u32 objects = w->object_place_count();
    if (objects && objects != sent_objects_ && read_table(s, t, true)) {
        send_table(s, s.remote_slots(), MSG_OBJECT_TABLE, t);
        sent_objects_ = objects;
    }
}

void NumberSystem::take(Session &s, const DescTableMsg &theirs, bool objects)
{
    std::vector<DescEntry> mine;
    IWorld *w = s.world();
    const u32 here = count_here(s, objects);
    const char *what = objects ? "objects" : "descriptions";
    if (!w || !(objects ? w->object_places(mine) : w->descriptions(mine)) || mine.empty()) {
        FL_WARN("numbers: this game's %s cannot be read - the host's numbers are taken as they are", what);
        return;
    }
    theirs_[objects ? 1 : 0].matched_with = here;
    MatchStats &st = objects ? obj_stats_ : stats_;
    (objects ? obj_map_ : map_) = match_numbers(theirs.entries, mine, &st);
    if (!objects) sure_.clear();
    std::vector<DescWords> mine_words;
    if (!objects && !words_.empty() && words_.size() == words_total_ && words_generation_ == theirs.generation &&
        w->description_words(mine_words) && mine_words.size() <= kMaxDescWords) {
        MatchStats by_words;
        u32 pieces = 0;
        auto m = match_words(words_, mine_words, &by_words, &pieces);
        FL_INFO("numbers: by their contents (pieces %06x) %u of the host's %zu descriptions are recognised, %u by the fingerprint", pieces,
                by_words.anchors, theirs.entries.size(), st.anchors);
        if (by_words.anchors > st.anchors) {
            map_.swap(m);
            st = by_words;
        }
        sure_ = same_contents(map_, words_, mine_words, pieces);
        FL_INFO("numbers: %zu of them have the same contents here", sure_.size());
    }
    (objects ? obj_ready_ : ready_) = true;
    (objects ? obj_identical_ : identical_) = st.moved == 0 && st.lost == 0 && theirs.entries.size() == mine.size();
    FL_INFO("numbers: %zu %s of the host: %u have the same number here, %u another one, %u could not be placed "
            "(%u matched by what they are, %u by their place in a run - %u of those look alike too; this game has %zu)",
            theirs.entries.size(), what, st.same, st.moved, st.lost, st.anchors, st.by_place, st.by_place_alike, mine.size());
}

bool NumberSystem::on_message(Session &s, int from, const ReceivedMessage &m)
{
    if (m.type == MSG_DESC_WORDS) {
        DescWordsMsg w;
        if (!s.is_client() || from != kHostSlot || !decode(m.data, w) || w.generation != got_generation_) return true;
        if (!w.first) {
            words_.clear();
            words_generation_ = w.generation;
            words_total_ = w.total;
        }
        if (w.first != words_.size() || w.generation != words_generation_ || w.total != words_total_) return true;
        words_.insert(words_.end(), w.entries.begin(), w.entries.end());
        if (words_.size() == words_total_) take(s, theirs_[0].table, false);
        return true;
    }
    if (m.type != MSG_DESC_TABLE && m.type != MSG_OBJECT_TABLE) return false;
    bool objects = m.type == MSG_OBJECT_TABLE;
    DescTableMsg theirs;
    if (!s.is_client() || from != kHostSlot || !decode(m.data, theirs)) return true;
    u32 &got = objects ? got_obj_generation_ : got_generation_;
    if (theirs.generation < got) return true;                        // (an older table overtaken by a newer one)
    got = theirs.generation;
    Theirs &t = theirs_[objects ? 1 : 0];
    t.table = theirs;
    t.every = check_every;
    t.again = s.now() + check_every;
    take(s, t.table, objects);
    return true;
}

}  // namespace fl
