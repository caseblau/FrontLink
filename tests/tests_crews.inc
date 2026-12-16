// The fixes from the first operation battles of two players: who leads the units no player leads (sim/commander.h), and
// descriptions matched by their contents in pieces (sim/numbers.h).
#include "../src/sim/commander.h"

static void test_commander_mode()
{
    printf("commander: the computer leads nobody's units in versus, the host's allies in an operation, and all as ever in co-op\n");
    Authority a;
    a.role = Role::Offline;
    CHECK(commander_mode(a, 1, 0) == CommanderMode::Engine);
    a.role = Role::Host;
    a.versus = false;
    for (Phase p : { Phase::Menu, Phase::Deployment, Phase::InitialOrders, Phase::Battle }) {
        a.phase = p;
        CHECK(commander_mode(a, 2, 3) == CommanderMode::Engine);
    }
    a.versus = true;
    for (Phase p : { Phase::Menu, Phase::Deployment, Phase::InitialOrders, Phase::Battle, Phase::Over }) {
        a.phase = p;
        CHECK(commander_mode(a, 2, 0) == CommanderMode::Off);
        CHECK(commander_mode(a, 2, 1) == CommanderMode::OwnSide);
    }
    // nobody has joined yet: no computer's plan for the side he will command; a battle begun without him is the game's own
    a.phase = Phase::Deployment;
    CHECK(commander_mode(a, 1, 0) == CommanderMode::Off);
    a.phase = Phase::Battle;
    CHECK(commander_mode(a, 1, 0) == CommanderMode::Engine);
    a.role = Role::Client;
    CHECK(commander_mode(a, 1, 0) == CommanderMode::Off && commander_mode(a, 2, 5) == CommanderMode::Off);

    CHECK(commander_leads(CommanderMode::Engine, kSideSoviets, kSideGermans));
    CHECK(commander_leads(CommanderMode::OwnSide, kSideGermans, kSideGermans) && !commander_leads(CommanderMode::OwnSide, kSideSoviets, kSideGermans));
    CHECK(!commander_leads(CommanderMode::OwnSide, 0, 0) && !commander_leads(CommanderMode::Off, kSideGermans, kSideGermans));
}

static void test_crews_hold()
{
    printf("gun crews: in versus they stay at their guns under heavy fire; as the game has it everywhere else\n");
    Authority a;
    a.role = Role::Offline;
    a.versus = true;
    CHECK(!crews_hold(a, CommanderMode::Off, true));
    for (Role r : { Role::Host, Role::Client }) {                  // both games alike, with computer-led allies too
        a.role = r;
        a.versus = true;
        CHECK(crews_hold(a, CommanderMode::Off, true) && crews_hold(a, CommanderMode::OwnSide, true));
        CHECK(!crews_hold(a, CommanderMode::Off, false) && !crews_hold(a, CommanderMode::Engine, true));
        a.versus = false;
        CHECK(!crews_hold(a, CommanderMode::Off, true));
    }
    // the game's rule: he runs above 1.4, goes on until below 0.7, and lies down (stays suppressed) from 1.0
    float fire = 1.2f;
    u8 runs = 0;
    CHECK(!keep_at_gun(fire, runs) && fire == 1.2f);               // under fire, but he stays by himself: nothing changed
    fire = 1.4f;
    CHECK(!keep_at_gun(fire, runs));
    fire = 1.5f;
    CHECK(keep_at_gun(fire, runs) && fire < 1.4f && fire > 1.0f && !runs);
    CHECK(!keep_at_gun(fire, runs));                               // once is enough until the next shell
    fire = 0.9f;
    runs = 1;                                                      // already running (the rule came on later): he comes back
    CHECK(keep_at_gun(fire, runs) && !runs && fire == 0.9f);
}

static void test_crews_near_guns()
{
    printf("gun crews: a man who keeps his seat gets no further from his gun than its crew's places, whatever sends him\n");
    const float dt = 0.1f, gx = 100, gz = -50;
    CrewLead l;
    float x = gx + 2, z = gz;
    CHECK(!keep_near_gun(l, gx, gz, 0, 0.2f, dt, x, z) && l.held && x == gx + 2);
    float furthest = 0;
    int put_back = 0;
    for (int i = 0; i < 600; i++) {                                // he runs for a minute
        x += 0.3f;
        z += 0.2f;
        put_back += keep_near_gun(l, gx, gz, 0, 20, dt, x, z);
        furthest = (std::max)(furthest, std::hypot(x - gx, z - gz));
    }
    CHECK(put_back > 500 && furthest < kCrewReach + 0.01f && l.held);
    x = gx + 3;                                                    // and comes back by himself: nothing is done to him
    z = gz;
    CHECK(!keep_near_gun(l, gx, gz, 0, 2, dt, x, z) && x == gx + 3);

    // on his way to the gun for the first time he is let walk; so is one the game, or a player, put somewhere else
    CrewLead fresh;
    x = gx + 40;
    CHECK(!keep_near_gun(fresh, gx, gz, 0, 38, dt, x, z) && x == gx + 40 && !fresh.held);
    CHECK(!keep_near_gun(l, gx, gz, 0, 38, dt, x, z) && x == gx + 40 && !l.held);
    // a gun on the move takes its crew with it as the game has it
    CrewLead tow;
    x = gx + 2;
    keep_near_gun(tow, gx, gz, 0, 0, dt, x, z);
    x = gx + 8;
    CHECK(!keep_near_gun(tow, gx, gz, 2, 6, dt, x, z) && x == gx + 8 && !tow.held);
    // a long gun: his own place is 9 m from its middle
    CrewLead far_place;
    x = gx + 9;
    CHECK(!keep_near_gun(far_place, gx, gz, 0, 0.1f, dt, x, z) && far_place.held && far_place.reach > 10.9f);
    x = gx + 11.5f;
    CHECK(keep_near_gun(far_place, gx, gz, 0, 2.5f, dt, x, z) && x < gx + 11.01f);
    x = std::nanf("");
    CHECK(!keep_near_gun(far_place, gx, gz, 0, 0, dt, x, z));

    // his player's order lets him go; some minutes back at the gun and he is held again
    CrewLead o;
    x = gx + 1;
    keep_near_gun(o, gx, gz, 0, 0, dt, x, z);
    crew_ordered(o);
    x = gx + 8;
    CHECK(!keep_near_gun(o, gx, gz, 0, 7, dt, x, z) && x == gx + 8);
    x = gx + 1;
    for (int i = 0; i < 100; i++) keep_near_gun(o, gx, gz, 0, 0, dt, x, z);
    CHECK(!o.held);
    for (int i = 0; i < 3000; i++) keep_near_gun(o, gx, gz, 0, 0, dt, x, z);
    CHECK(o.held);
    CHECK(order_takes_crew(0, gx + 60, gz, gx, gz) && order_takes_crew(1, gx, gz + 60, gx, gz) && order_takes_crew(9, gx, gz, gx, gz));
    CHECK(!order_takes_crew(0, gx + 5, gz, gx, gz) && !order_takes_crew(1, gx, gz, gx, gz));          // dig in here
    for (u32 k : { 2u, 3u, 4u, 5u, 6u, 11u, 12u, 17u, 36u }) CHECK(!order_takes_crew(k, gx + 60, gz, gx, gz));      // targets, sector, fire ...
}

// A game's descriptions as the builds of late 2026 have them: a name and a few numbers, and around them values of this run
// alone (two random ones, and the description's own number).
static std::vector<DescWords> words_of_game(const DescGame &g, u32 seed)
{
    auto piece = [](u32 v) { v = mix32(v) >> 16; return (u16)(v ? v : 1); };
    std::vector<DescWords> out;
    for (const DescEntry &e : g.table) {
        const u32 ident = g.identity.at(e.id);
        DescWords d;
        d.id = e.id;
        d.w[0] = piece(ident % 17 == 0 ? 7 : ident);             // (every 17th has the name of many others)
        d.w[2] = piece((ident * 31) ^ seed);
        d.w[3] = piece((ident * 77) ^ (seed << 8));
        d.w[4] = piece(100 + ident % 5);
        d.w[6] = piece(200 + ident % 40);
        d.w[7] = piece(5000 + e.id);
        if (ident % 3 == 0) d.w[9] = piece(300 + ident % 9);
        d.w[11] = 1;
        out.push_back(d);
    }
    return out;
}

static void test_number_words()
{
    printf("numbers: matched by their contents in pieces, where every fingerprint differs between the games\n");
    std::mt19937 rng(11);
    auto runs = make_runs(rng, 50);
    std::vector<int> order(runs.size()), other;
    for (size_t i = 0; i < runs.size(); i++) order[i] = (int)i;
    other = order;
    std::shuffle(other.begin(), other.end(), rng);
    DescGame h = make_desc_game(runs, order, 111), c = make_desc_game(runs, other, 222);
    for (DescEntry &e : h.table) e.fingerprint = mix32(e.id * 3 + 1);
    for (DescEntry &e : c.table) e.fingerprint = mix32(e.id * 5 + 0x700000);
    for (int i = 0; i < 13; i++) h.table[i * 200].fingerprint = c.table[c.id_of[h.identity[h.table[i * 200].id]] - 1].fingerprint = 0x1000 + i;

    auto right = [&](const std::function<u32(u32)> &to) {
        size_t n = 0;
        for (const DescEntry &e : h.table) n += to(e.id) == c.id_of[h.identity[e.id]];
        return n;
    };
    auto plain = match_numbers(h.table, c.table);
    const size_t before = right([&](u32 id) { auto it = plain.find(id); return it == plain.end() ? 0 : it->second; });
    MatchStats st;
    u32 pieces = 0;
    auto map = match_words(words_of_game(h, 901), words_of_game(c, 902), &st, &pieces);
    const size_t after = right([&](u32 id) { auto it = map.find(id); return it == map.end() ? 0 : it->second; });
    printf("  %zu descriptions: %zu right by 13 anchors, %zu right by their contents (%u anchors, pieces %06x)\n", h.table.size(), before, after,
           st.anchors, pieces);
    CHECK(before < h.table.size() / 2 && after >= h.table.size() * 98 / 100 && st.anchors > h.table.size() / 2);
    CHECK((pieces & 1) && !(pieces & (1u << 2 | 1u << 3 | 1u << 7)));          // the name; not what is this run's alone
    const auto wh = words_of_game(h, 901), wc = words_of_game(c, 902);
    const auto sure = same_contents(map, wh, wc, pieces);
    size_t sure_wrong = 0;
    for (u32 id : sure) sure_wrong += map.at(id) != c.id_of[h.identity[id]];
    printf("  %zu of them known to be the same, %zu of those wrongly\n", sure.size(), sure_wrong);
    CHECK(sure.size() > h.table.size() * 9 / 10 && sure_wrong < h.table.size() / 100);
    auto turned = map;                                                            // every number one further: nothing is sure
    for (auto &kv : turned) kv.second = kv.second % (u32)c.table.size() + 1;
    CHECK(same_contents(turned, wh, wc, pieces).size() < h.table.size() / 50 && same_contents(map, wh, wc, 0).empty());
    CHECK(match_words({}, words_of_game(c, 902)).empty() && match_words(words_of_game(h, 901), {}).empty());

    // the same over a line, in several messages; a host that does not send them is matched as before
    g_now = 0;
    Net net;
    LinkConditions lc;
    lc.latency = 0.05;
    lc.loss = 0.03;
    Game host = make_game(net, 1, Role::Host, lc, 5, 0, true), c1 = make_game(net, 2, Role::Client, lc, 5, 1518, true);
    host.world->descs = h.table;
    c1.world->descs = c.table;
    host.world->words = words_of_game(h, 901);
    c1.world->words = words_of_game(c, 902);
    CHECK(host.world->words.size() > kDescWordsPerMessage);
    host.session->set_phase(Phase::Battle);
    NumberSystem *n = c1.session->system<NumberSystem>();
    CHECK(n->sure(kNoDesc) && !n->sure(h.table[0].id));
    for (double t = 0; t < 60 && !n->sure(*sure.begin()); t += 1) run({ &host, &c1 }, 1);
    const size_t session = right([&](u32 id) { return n->to_local(id); });
    printf("  in a session: %zu right\n", session);
    CHECK(n->ready() && session == after);
    DescWordsMsg m, b;
    m.generation = m.total = 2;
    m.entries = { host.world->words[0], host.world->words[1] };
    CHECK(decode(encode(m), b) && b.entries.size() == 2 && !memcmp(b.entries[1].w, m.entries[1].w, sizeof m.entries[1].w));
    m.first = 1;                                                                // (more than there are)
    CHECK(encode(m).empty());
}
