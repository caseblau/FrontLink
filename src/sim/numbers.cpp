#include "numbers.h"
#include <algorithm>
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
    // an anchor that stands elsewhere than the ones on both sides of it, which agree: two different things that look alike
    {
        size_t p = none, q = none;                       // the last two kept
        for (size_t i = 0; i < theirs.size(); i++) {
            if (to[i] == none) continue;
            if (p != none && q != none) {
                const long long dp = (long long)to[p] - (long long)p, dq = (long long)to[q] - (long long)q, di = (long long)to[i] - (long long)i;
                if (dp == di && dq != di) {
                    taken[to[q]] = 0;
                    to[q] = none;
                    st.anchors--;
                    q = i;
                    continue;
                }
            }
            p = q;
            q = i;
        }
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

// ---------------------------------------------------------------- by pieces
static u64 piece_hash(int column, u16 w)
{
    if (!w) return 0;
    u64 x = (((u64)(column + 1) << 32) | w) * 0x9e3779b97f4a7c15ull;
    return x ^ (x >> 29);
}

// How well a choice of pieces tells which is which: over every pair it makes (a value found once in each table), the pieces
// that agree against those that do not. A counter pairs up everything too - with something else, as its other pieces show.
static long long pair_score(const std::vector<DescWords> &theirs, const std::vector<DescWords> &mine, const std::vector<u64> &ft,
                            const std::vector<u64> &fm)
{
    auto sorted = [](const std::vector<u64> &f) {
        std::vector<std::pair<u64, u32>> v;
        v.reserve(f.size());
        for (size_t i = 0; i < f.size(); i++) if (f[i]) v.push_back({ f[i], (u32)i });
        std::sort(v.begin(), v.end());
        return v;
    };
    const auto a = sorted(ft), b = sorted(fm);
    long long score = 0;
    size_t i = 0, j = 0;
    while (i < a.size() && j < b.size()) {
        if (a[i].first < b[j].first) { i++; continue; }
        if (b[j].first < a[i].first) { j++; continue; }
        const u64 f = a[i].first;
        size_t ni = i, nj = j;
        while (ni < a.size() && a[ni].first == f) ni++;
        while (nj < b.size() && b[nj].first == f) nj++;
        if (ni - i == 1 && nj - j == 1) {
            const DescWords &x = theirs[a[i].second], &y = mine[b[j].second];
            for (int c = 0; c < kDescPieces; c++) {
                if (!x.w[c] && !y.w[c]) continue;
                score += x.w[c] == y.w[c] ? 2 : -1;
            }
        }
        i = ni;
        j = nj;
    }
    return score;
}

std::unordered_map<u32, u32> match_words(const std::vector<DescWords> &theirs, const std::vector<DescWords> &mine, MatchStats *stats, u32 *pieces)
{
    std::vector<u64> ft(theirs.size(), 0), fm(mine.size(), 0);
    u32 chosen = 0;
    long long score = 0;
    for (int round = 0; round < 6; round++) {            // one piece more each round, while it helps
        int best = -1;
        for (int c = 0; c < kDescPieces; c++) {
            if (chosen >> c & 1) continue;
            std::vector<u64> t = ft, m = fm;
            for (size_t i = 0; i < t.size(); i++) t[i] += piece_hash(c, theirs[i].w[c]);
            for (size_t i = 0; i < m.size(); i++) m[i] += piece_hash(c, mine[i].w[c]);
            const long long v = pair_score(theirs, mine, t, m);
            if (v > score) {
                score = v;
                best = c;
            }
        }
        if (best < 0) break;
        chosen |= 1u << best;
        for (size_t i = 0; i < ft.size(); i++) ft[i] += piece_hash(best, theirs[i].w[best]);
        for (size_t i = 0; i < fm.size(); i++) fm[i] += piece_hash(best, mine[i].w[best]);
    }
    if (pieces) *pieces = chosen;
    auto table = [](const std::vector<DescWords> &words, const std::vector<u64> &f) {
        std::vector<DescEntry> out(words.size());
        for (size_t i = 0; i < words.size(); i++) {
            out[i].id = words[i].id;
            out[i].fingerprint = (u32)(f[i] ^ (f[i] >> 32));
        }
        return out;
    };
    return match_numbers(table(theirs, ft), table(mine, fm), stats);
}

std::unordered_set<u32> same_contents(const std::unordered_map<u32, u32> &match, const std::vector<DescWords> &theirs,
                                      const std::vector<DescWords> &mine, u32 pieces)
{
    std::unordered_map<u32, const DescWords *> here;
    for (const DescWords &d : mine) here[d.id] = &d;
    std::unordered_set<u32> out;
    for (const DescWords &d : theirs) {
        auto to = match.find(d.id);
        auto at = to == match.end() ? here.end() : here.find(to->second);
        if (at == here.end()) continue;
        bool any = false, same = true;
        for (int c = 0; c < kDescPieces; c++) {
            if (!(pieces >> c & 1)) continue;
            any = any || d.w[c];
            same = same && d.w[c] == at->second->w[c];
        }
        if (any && same) out.insert(d.id);
    }
    return out;
}

}  // namespace fl
