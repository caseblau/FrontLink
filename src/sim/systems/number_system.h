// Numbers that mean different things in two games (numbers.h): description numbers, and objects' places in the object
// manager's list (a saved unit state names other objects by place - state.h).
//   Host:   sends both tables to each player who joins, and again to all when they grew (checked every few seconds: an
//           operation battle registers reinforcements' equipment and objects later).
//           The descriptions' table is followed by their contents in pieces, which match better.
//   Client: matches each table it gets with its own; to_local() / object_place() then give this game's number. One that
//           could not be matched whole is tried again as this game's own grows (a battle still being built has few).
// Until a table has arrived, or where this game cannot read its own, numbers are taken as they are - right in a skirmish.
#pragma once
#include "../system.h"
#include "../messages.h"
#include "../numbers.h"
#include "../state.h"

namespace fl {

class NumberSystem : public ISystem, public INumberTranslator {
public:
    const char *name() const override { return "numbers"; }
    void on_player_joined(Session &s, int slot, bool resumed) override;
    bool on_message(Session &s, int from, const ReceivedMessage &m) override;
    void net_tick(Session &s, double now) override;

    u32 to_local(u32 host_number) const { return look(map_, ready_, host_number); }
    // is this game's description of that number known to be the same thing? (none at all: nothing to be wrong)
    bool sure(u32 host_number) const { return host_number == 0xffffffffu || sure_.count(host_number) != 0; }
    u32 description(u32 theirs) const override { return to_local(theirs); }
    u32 object_place(u32 theirs) const override { return look(obj_map_, obj_ready_, theirs); }
    bool ready() const { return ready_; }
    bool objects_ready() const { return obj_ready_; }
    // every host number is this game's too (a skirmish): what this game saves reads right in the host's
    bool identical() const { return ready_ && obj_ready_ && identical_ && obj_identical_; }
    const MatchStats &last_match() const { return stats_; }
    const MatchStats &last_object_match() const { return obj_stats_; }

    double check_every = 3;          // host: seconds between looks at the counts; client: to the first new try, then twice as long each

private:
    static u32 look(const std::unordered_map<u32, u32> &m, bool ready, u32 n)
    {
        if (!ready || n == 0xffffffffu) return n;
        auto it = m.find(n);
        return it == m.end() ? n : it->second;
    }
    bool read_table(Session &s, DescTableMsg &t, bool objects);
    void take(Session &s, const DescTableMsg &theirs, bool objects);
    bool send_descriptions(Session &s, const std::vector<int> &to, u32 &count);
    u32 count_here(Session &s, bool objects) const;
    struct Theirs { DescTableMsg table; u32 matched_with = 0; double again = 0, every = 3; };
    Theirs theirs_[2];               // client: the host's tables as they came (descriptions, objects)
    std::vector<DescWords> words_;   // client: the host's descriptions in pieces, as far as they have come
    u32 words_generation_ = 0, words_total_ = 0;
    std::unordered_set<u32> sure_;   // the host's numbers whose contents are the same here
    std::unordered_map<u32, u32> map_, obj_map_;
    MatchStats stats_, obj_stats_;
    bool ready_ = false, obj_ready_ = false, identical_ = false, obj_identical_ = false;
    u32 sent_count_ = 0, sent_objects_ = 0, got_generation_ = 0, got_obj_generation_ = 0;
    double next_check_ = 0;
};

}  // namespace fl
