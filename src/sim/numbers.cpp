#include "numbers.h"
#include <map>

namespace fl {

std::unordered_map<u32, u32> match_numbers(const std::vector<DescEntry> &theirs, const std::vector<DescEntry> &mine, MatchStats *stats)
{
    MatchStats st;
    std::unordered_map<u32, int> count_t, count_m;
    std::unordered_map<u32, size_t> where_m;
    for (auto &t : theirs) count_t[t.fingerprint]++;
    for (size_t j = 0; j < mine.size(); j++) {
        count_m[mine[j].fingerprint]++;
        where_m[mine[j].fingerprint] = j;
    }
    const size_t none = (size_t)-1;
    std::vector<size_t> to(theirs.size(), none);         // place in `mine` of each of `theirs`
    std::vector<char> taken(mine.size(), 0);

    // 1. anchors: a fingerprint that is in each table exactly once
    for (size_t i = 0; i < theirs.size(); i++) {
        u32 fp = theirs[i].fingerprint;
        if (!fp || count_t[fp] != 1) continue;
        auto c = count_m.find(fp);
        if (c == count_m.end() || c->second != 1) continue;
        to[i] = where_m[fp];
        taken[to[i]] = 1;
        st.anchors++;
    }
    // 2. the rest by their place in a run, between two anchors b < a.
    //    One stretch here too (their distance is the same in both tables): everything between follows them.
    //    Otherwise a run ends somewhere between: what comes before that point follows b, the rest a. The point is where
    //    most of those between would land on a description that looks alike and fewest on one an anchor already has
    //    (each anchor's partner here is the end of some run); with no such sign, halfway (MiusPlayer
    //    placed all of them from b, which put a whole run's first descriptions in the run before).
    std::vector<size_t> anchors;
    for (size_t i = 0; i < theirs.size(); i++) if (to[i] != none) anchors.push_back(i);
    auto place = [&](size_t i, long long j) {
        if (j < 0 || j >= (long long)mine.size() || taken[(size_t)j]) return;
        to[i] = (size_t)j;
        taken[(size_t)j] = 1;
        st.by_place++;
        if (mine[(size_t)j].fingerprint == theirs[i].fingerprint) st.by_place_alike++;
    };
    auto from = [&](size_t anchor, size_t i) { return (long long)to[anchor] + ((long long)i - (long long)anchor); };
    // evidence for placing i at j: +1 it looks alike there, -1 that place is outside the table or already an anchor's
    // (then the run has ended before i), 0 nothing to tell
    auto alike = [&](size_t i, long long j) -> int {
        if (j < 0 || j >= (long long)mine.size() || taken[(size_t)j]) return -1;
        return mine[(size_t)j].fingerprint == theirs[i].fingerprint ? 1 : 0;
    };
    for (size_t g = 0; g <= anchors.size(); g++) {
        bool has_b = g > 0, has_a = g < anchors.size();
        if (!has_b && !has_a) break;
        size_t lo = has_b ? anchors[g - 1] + 1 : 0, hi = has_a ? anchors[g] : theirs.size();     // [lo, hi) between
        if (lo >= hi) continue;
        if (!has_b || !has_a) {                          // before the first anchor / after the last one
            for (size_t i = lo; i < hi; i++) place(i, from(has_b ? anchors[g - 1] : anchors[g], i));
            continue;
        }
        size_t b = anchors[g - 1], a = anchors[g];
        if (from(b, a) == (long long)to[a]) {
            for (size_t i = lo; i < hi; i++) place(i, from(b, i));
            continue;
        }
        // split k: [lo, k) from b, [k, hi) from a; score = descriptions that land on one that looks alike
        size_t n = hi - lo, best_k = lo + (n + 1) / 2;
        long long score = 0, best = -1;
        for (size_t i = lo; i < hi; i++) score += alike(i, from(a, i));        // k = lo: all from a
        for (size_t k = lo; k <= hi; k++) {
            long long mid_dist = (long long)k - (long long)(lo + (n + 1) / 2);
            if (score > best || (score == best && llabs(mid_dist) < llabs((long long)best_k - (long long)(lo + (n + 1) / 2)))) {
                best = score;
                best_k = k;
            }
            if (k < hi) score += (long long)alike(k, from(b, k)) - (long long)alike(k, from(a, k));
        }
        for (size_t i = lo; i < hi; i++) place(i, from(i < best_k ? b : a, i));
    }
    std::unordered_map<u32, u32> out;
    out.reserve(theirs.size());
    for (size_t i = 0; i < theirs.size(); i++) {
        if (to[i] == none) { st.lost++; continue; }
        out[theirs[i].id] = mine[to[i]].id;
        if (mine[to[i]].id == theirs[i].id) st.same++;
        else st.moved++;
    }
    if (stats) *stats = st;
    return out;
}

}  // namespace fl
