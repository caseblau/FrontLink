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
    // (its deployment asks the same: in versus it never places another player's formation, nor puts his squads under AI control)
    CHECK(!commander_leads(CommanderMode::Off, kSideSoviets, kSideGermans) && !commander_leads(CommanderMode::OwnSide, kSideSoviets, kSideGermans));
    // the two orders for that setting travel like the others
    CHECK(std::string(issue_kind_name(19)) == "ai_ctrl" && std::string(issue_kind_name(38)) == "ai_maneuver");
    CHECK(std::string(issue_kind_name(39)) == "noai_maneuver" && std::string(issue_kind_name(40)) == "?");
}

// Reported 2026-12-16: "the units are not there where host has them". A man with a seat was never placed from the network,
// and never compared: right for one inside a vehicle, wrong for a gun's crew, whom the game steps like men on foot.
static void test_crew_places()
{
    printf("crew places: a gun's crew stands where the host has it; a man inside a vehicle is his seat's\n");
    // the rule
    CHECK(!seat_places(false, 1, true) && !seat_places(false, 0, false));       // on foot: never his seat's
    CHECK(seat_places(true, 0, true) && seat_places(true, 0, false));           // inside a vehicle: always
    CHECK(!seat_places(true, 1, true));                                         // a gun's crew: by place
    CHECK(seat_places(true, 1, false));                                         // ...not when switched off
    CHECK(seat_places(true, -1, true) && seat_places(true, 7, true));           // the mark not known, or not one: as before
    CHECK(parked_place({ 20000, 0, 0 }) && parked_place({ 0, 0, -30000 }) && !parked_place({ 14000, 900, -14000 }));
    CHECK(parked_place({ std::nanf(""), 0, 0 }));
    // the mark is trusted only where it reads as it must: every man on foot is stepped
    CHECK(own_step_fits(40, 40, 0) && own_step_fits(40, 37, 0));
    CHECK(!own_step_fits(40, 20, 0) && !own_step_fits(40, 40, 1) && !own_step_fits(3, 3, 0) && !own_step_fits(0, 0, 0));

    g_now = 0;
    Net net;
    LinkConditions lc;
    lc.latency = 0.04;
    Game host = make_game(net, 1, Role::Host, lc, 60, 0);
    Game c1 = make_game(net, 2, Role::Client, lc, 60, 701);
    Game c2 = make_game(net, 3, Role::Client, lc, 60, 702);
    c2.session->system<TransformSystem>()->crews_by_place = false;              // ([session] crew_places = 0)
    c2.world->set_crews_by_place(false);                                        // (the setting is there before the session starts)
    std::vector<Game *> all = { &host, &c1, &c2 };
    // three soldiers who move in the host's game: a gun's crew member, a rider, and one on foot
    EntityKey crew = 0, rider = 0, walker = 0;
    for (auto &u : host.world->units) {
        const u32 i = key_id(u.first) - 1;
        if (key_kind(u.first) != ENTITY_SOLDIER || i % 4 == 0) continue;
        if (!crew) crew = u.first;
        else if (!rider) rider = u.first;
        else if (!walker) walker = u.first;
    }
    CHECK(crew && rider && walker);
    if (!crew || !rider || !walker) return;
    for (Game *g : { &c1, &c2 }) {
        g->world->open_crew.insert(crew);
        g->world->inside.insert(rider);
    }
    const Vec3 crew_before = c2.world->units[crew].pos, rider_before = c1.world->units[rider].pos;
    host.session->set_phase(Phase::InitialOrders);
    run(all, 6);
    // before the battle too (0.5.8: in the battle alone)
    CHECK(c1.world->crews_by_place && host.world->crews_by_place && !c2.world->crews_by_place);
    const float early_off = (c1.world->units[crew].pos - host.world->units[crew].pos).length();
    printf("  in the initial orders: the crew member is %.2f m from the host's place\n", early_off);
    CHECK(early_off < 2.0f);
    host.session->set_phase(Phase::Battle);
    run(all, 8);
    CHECK(c1.world->crews_by_place && host.world->crews_by_place && !c2.world->crews_by_place);
    const double shown = c1.session->system<TransformSystem>()->shown_time();
    const float crew_off = (c1.world->units[crew].pos - MockWorld::at(crew, shown).pos).length();
    const float walker_off = (c1.world->units[walker].pos - MockWorld::at(walker, shown).pos).length();
    printf("  in the battle: the crew member is %.2f m from the host's place, a man on foot %.2f m; the rider was not moved\n",
           crew_off, walker_off);
    CHECK(crew_off < 1.0f && walker_off < 1.0f);                                // where the host has him, like the man on foot
    CHECK((c1.world->units[rider].pos - rider_before).length() == 0);          // the rider is his seat's
    CHECK((c2.world->units[crew].pos - crew_before).length() == 0);            // switched off: as up to 0.5.7
    CHECK((crew_before - MockWorld::at(crew, shown).pos).length() > 2.0f);      // (and the host's man has walked on)
    // a place off the map (he rides in the host's game, and has an open place here) is never written
    Transform far_off = c1.world->units[crew];
    const Vec3 crew_now = far_off.pos;
    far_off.pos = { 50000, 0, 50000 };
    CHECK(!c1.world->write_transform(crew, far_off) && (c1.world->units[crew].pos - crew_now).length() == 0);
    CHECK(c1.world->write_transform(walker, far_off));                          // (a man on foot: as it always was)
}

// The report of 2026-12-18 (0.5.8, both games): when the battle began the host's game had the joining player's gun crews in
// the map's far corner, 22 km from their guns - his deployment had moved the guns there and not the men, who have a seat -
// and they ran for the guns; in his own game the same men ran off from the guns they stood at.
static float crew_after_deployment(bool crew_places, float *rider_moved, float *in_battle)
{
    g_now = 0;
    Net net;
    LinkConditions lc;
    lc.latency = 0.04;
    Game host = make_game(net, 1, Role::Host, lc, 90, 0, true);
    Game c1 = make_game(net, 2, Role::Client, lc, 90, 961, true);
    host.session->system<TransformSystem>()->crews_by_place = crew_places;      // ([session] crew_places)
    c1.session->system<TransformSystem>()->crews_by_place = crew_places;
    host.world->set_crews_by_place(crew_places);                                // (the setting is there before the session starts)
    c1.world->set_crews_by_place(crew_places);
    std::vector<Game *> all = { &host, &c1 };
    // two of the joining player's soldiers: one of a gun's crew, one who rides inside a vehicle
    EntityKey crew = 0, rider = 0;
    for (auto &u : host.world->units) {
        if (key_kind(u.first) != ENTITY_SOLDIER || host.world->unit_side(u.first) != kSideSoviets) continue;
        if (!crew) crew = u.first;
        else if (!rider) rider = u.first;
    }
    CHECK(crew && rider);
    if (!crew || !rider) return -1;
    const Vec3 corner = { 16384, 0, 16384 }, at_gun = { 1810.25f, 72, -371.75f }, at_vehicle = { 1263.25f, 60, 208.5f };
    for (Game *g : all) {
        g->world->open_crew.insert(crew);
        g->world->inside.insert(rider);
        g->world->held.insert(crew);                 // (no game walks them about in this test)
        g->world->held.insert(rider);
    }
    host.world->units[crew].pos = host.world->units[rider].pos = corner;        // the host's game: not placed yet
    c1.world->units[crew].pos = at_gun;                                         // their player's game: where he put them
    c1.world->units[rider].pos = at_vehicle;
    host.session->set_phase(Phase::Deployment);
    run(all, 4);
    const float off = (host.world->units[crew].pos - at_gun).length();
    *rider_moved = (host.world->units[rider].pos - corner).length();
    host.session->set_phase(Phase::InitialOrders);
    run(all, 3);
    host.session->set_phase(Phase::Battle);
    run(all, 3);
    // the battle: the host's game decides him, and the joining game shows him there
    *in_battle = (c1.world->units[crew].pos - host.world->units[crew].pos).length();
    CHECK((c1.world->units[crew].pos - at_gun).length() < 0.5f);                // never moved from his gun in his own game
    return off;
}

static void test_crew_deployment()
{
    printf("crew places: versus deployment - the joining player's gun crew stands at its gun in the host's game too\n");
    float rider_moved = -1, in_battle = -1;
    const float off = crew_after_deployment(true, &rider_moved, &in_battle);
    printf("  after deployment the host has the crew member %.2f m from where his player put him; the rider was moved %.2f m; "
           "in the battle the two games have him %.2f m apart\n", off, rider_moved, in_battle);
    CHECK(off >= 0 && off < 0.5f);                 // at his gun
    CHECK(rider_moved == 0);                       // the man inside a vehicle is his seat's
    CHECK(in_battle >= 0 && in_battle < 0.5f);     // nobody has anywhere to run to
    // switched off, as up to 0.5.7 - and what 0.5.8 did before the battle: left in the corner
    const float off_before = crew_after_deployment(false, &rider_moved, &in_battle);
    printf("  with crew_places = 0 the host has him %.0f m from his gun when the battle begins\n", off_before);
    CHECK(off_before > 20000 && rider_moved == 0);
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
