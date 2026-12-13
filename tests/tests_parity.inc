// What was brought over from MiusPlayer: the host's clock as units are shown by, places between two messages, a speed
// worked up to, states not loaded too early, trucks by their place alone, a slow line's animation, hits and conditions in
// order, soldiers at no station, an order's leftover numbers, the ceasefire in a paused battle and with a lost player.

static void test_play_clock()
{
    printf("clock: the host's time as units are shown by, over a line whose messages wander\n");
    PlayClock c;
    u32 rng = 5;
    auto wander = [&] { rng = rng * 1664525u + 1013904223u; return ((rng >> 8) % 1000) / 1000.0 * 0.02; };     // 0 .. 20 ms late
    double now = 0, sim = 100, worst = 0;
    auto hear = [&](int n, double speed, bool measure) {
        for (int i = 0; i < n; i++) {
            now += 1.0 / 30;
            sim += speed / 30;
            const double at = now + wander();
            c.hear(sim, speed, at);
            if (measure) worst = (std::max)(worst, std::fabs(c.at(at) - (sim + speed * (at - now))));
        }
    };
    hear(90, 1, false);
    hear(150, 1, true);
    printf("  real speed: at most %.3f s off, %.0f ms behind\n", worst, c.delay() * 1000);
    CHECK(c.have() && worst < 0.03 && std::fabs(c.rate() - 1) < 0.1 && c.delay() >= 0.06 && c.delay() < 0.15);
    worst = 0;
    hear(90, 4, false);
    hear(150, 4, true);
    printf("  four times the speed: at most %.3f s of battle off\n", worst);
    CHECK(worst < 0.15 && std::fabs(c.rate() - 4) < 0.4);
}

static void test_places_between()
{
    printf("transforms: a unit between its places, past the newest, and standing\n");
    Transform a, b;
    a.lin.x = b.lin.x = 10;
    b.pos.x = 1;                                            // ten metres a second
    InterpBuffer i;
    i.push(5.0, 1.0, a);
    i.push(5.1, 1.1, b);
    InterpTimes q;
    q.battle = true;
    InterpShown s;
    q.play = 5.05;
    CHECK(i.sample(q, s) && std::fabs(s.t.pos.x - 0.5f) < 0.001f && s.moving && !s.still && !s.ahead);
    q.play = 5.3;                                           // on with its last speed ...
    CHECK(i.sample(q, s) && std::fabs(s.t.pos.x - 3.0f) < 0.001f && s.moving && s.ahead);
    q.play = 7;                                             // ... for run_on, then it stands there
    CHECK(i.sample(q, s) && std::fabs(s.t.pos.x - 5.0f) < 0.001f && !s.moving && s.still && s.t.lin.x == 0);
    // it stood for two seconds and sets off: no slow crawl over those two seconds
    Transform c = b, d = b;
    c.lin.x = 0;
    d.pos.x = 1.3f;
    InterpBuffer w;
    w.push(5.0, 1.0, c);
    w.push(7.0, 3.0, d);
    q.play = 6.5;
    CHECK(w.sample(q, s) && s.t.pos.x == 1.0f);
    // a place from before the battle: there it stands
    InterpBuffer before;
    before.push(-1, 1.0, b);
    CHECK(before.sample(q, s) && s.t.pos.x == 1.0f && s.still && !s.moving);

    // a standing vehicle is left to its own springs, unless it is really off
    RestRule r;
    Transform here, want;
    here.pos.y = 0.1f;
    CHECK(r.leave(here, want));
    here.pos.y = 0.35f;                                     // further: put back for half a second, then left all the same
    int put = 0;
    while (put < 100 && !r.leave(here, want)) put++;
    CHECK(put >= 20 && put <= 30);
    here.pos.y = 2;
    CHECK(!r.leave(here, want));
}

static void test_speed_worked_up()
{
    printf("clock: a faster battle is worked up to, and held while a game draws few frames\n");
    g_now = 0;
    Net net;
    LinkConditions lc;
    lc.latency = 0.04;
    Game host = make_game(net, 1, Role::Host, lc, 8, 0), c1 = make_game(net, 2, Role::Client, lc, 8, 1511);
    c1.world->takes_time = true;
    auto *hc = host.session->system<ClockSystem>(), *cc = c1.session->system<ClockSystem>();
    host.session->set_phase(Phase::Battle);
    auto play = [&](double seconds) {
        for (double t = 0; t < seconds; t += 1.0 / 60) {
            g_now += 1.0 / 60;
            drive_game(host, 1.0 / 60);
            drive_game(c1, 1.0 / 60);
        }
    };
    hc->set_fps(60);
    cc->set_fps(20);
    play(3);
    ask(host, false, 8);
    play(5);
    CHECK(hc->speed() < 1.1f);                              // his PC has all it can do as it is
    cc->set_fps(60);
    play(5);
    float part = hc->speed();
    play(25);
    printf("  x8 asked for: x%.1f after 5 s, x%.1f after 30 s\n", part, hc->speed());
    CHECK(part > 3 && part < 7.5f && hc->speed() == 8);
    ask(host, false, 1);                                    // back to normal: at once
    play(0.2);
    CHECK(hc->speed() == 1);
}

static void test_state_settles()
{
    printf("state: nothing loaded into a battle still settling; trucks go by their place alone\n");
    g_now = 0;
    Net net;
    LinkConditions lc;
    lc.latency = 0.04;
    const EntityKey truck = make_key(ENTITY_VEHICLE, 4), tank = make_key(ENTITY_VEHICLE, 7);
    Game host = make_game(net, 1, Role::Host, lc, 30, 0);
    Game c1 = make_game(net, 2, Role::Client, lc, 30, 1512);
    for (Game *g : { &host, &c1 }) {
        fill_tables(*g);
        g->world->truck = truck;
    }
    MockStates sh(*host.world, 1), s1(*c1.world, 2);
    s1.expect_numbers = true;
    StateSystem *t1 = c1.session->system<StateSystem>();
    host.session->system<StateSystem>()->set_access(&sh);
    t1->set_access(&s1);
    t1->settle_seconds = 8;
    host.session->set_phase(Phase::Battle);
    run({ &host, &c1 }, 6);
    CHECK(t1->stats().received > 0 && s1.loads.empty());   // the states are here and wait
    run({ &host, &c1 }, 6);
    printf("  %zu units loaded after it settled\n", s1.loads.size());
    CHECK(s1.same_as(sh, tank) && s1.loads.size() == 29 && !s1.loads.count(truck));

    std::vector<u8> file = make_battle_file({ { 0x20, { kSideGermans, kTagUser } } }, { "i_techn:tec_00000020", "i_techn:tec_00000021" },
                                            { "Opel_Blitz_36", "pz3_l" });
    BattleFile bf;
    CHECK(bf.parse(file) && bf.units.size() == 2 && bf.units[make_key(ENTITY_VEHICLE, 0x20)].model == "Opel_Blitz_36");
    CHECK(position_only_model("Opel_Blitz_36") && position_only_model("gaz_aa_truck") && position_only_model("zis5") && !position_only_model("pz3_l"));
}

static void test_poses_slow_line()
{
    printf("poses: a line whose share for a tick is less than one message still shows every soldier\n");
    g_now = 0;
    Net net;
    LinkConditions lc;
    lc.latency = 0.05;
    Game host = make_game(net, 1, Role::Host, lc, 90, 0);
    Game c1 = make_game(net, 2, Role::Client, lc, 90, 1513);
    MockPoses mh(*host.world, 1), m1(*c1.world, 2);
    PoseSystem *ph = host.session->system<PoseSystem>();
    host.session->set_phase(Phase::Battle);
    run({ &host, &c1 }, 1);
    Connection *line = host.session->connection(1);
    CHECK(line != nullptr);
    if (!line) return;
    ph->budget_share = 150.0 * host.session->config().net_hz / line->stats().rate;       // 150 bytes a tick
    ph->set_access(&mh);
    c1.session->system<PoseSystem>()->set_access(&m1);
    const double share = ph->budget_share * line->stats().rate;
    for (int i = 0; i < 24; i++) {                                                         // (the line is tried faster: 150 all the same)
        ph->budget_share = share / line->stats().rate;
        run({ &host, &c1 }, 0.5);
    }
    size_t same = 0;
    for (auto &kv : mh.poses) same += m1.poses[kv.first].want == kv.second.want && m1.poses[kv.first].group == kv.second.group;
    printf("  %zu of %zu soldiers as the host has them\n", same, mh.poses.size());
    CHECK(same == mh.poses.size());
}

static void test_hits_order()
{
    printf("hits: a condition sent before a hit does not undo it, one sent after it stands\n");
    g_now = 0;
    Net net;
    LinkConditions lc;
    lc.latency = 0.03;
    Game host = make_game(net, 1, Role::Host, lc, 30, 0);
    Game c1 = make_game(net, 2, Role::Client, lc, 30, 1514);
    RecordingHits r;                                        // (its wound: 0.3)
    r.world = c1.world.get();
    HitSystem *hh = host.session->system<HitSystem>();
    c1.session->system<HitSystem>()->set_executor(&r);
    host.session->set_phase(Phase::Battle);
    run({ &host, &c1 }, 3);
    const EntityKey man = make_key(ENTITY_SOLDIER, 2);
    float c = 0;
    // the host's game wounds him less than this one's: its word comes after the hit, though nothing else changed
    host.world->cond[man] = 0.5f;
    hh->record(hit_event(1, man, 40));
    run({ &host, &c1 }, 2);
    CHECK(r.got.size() == 1 && c1.world->read_condition(man, c) && c == 0.5f);
    hh->record(hit_event(2, man, 40));
    run({ &host, &c1 }, 2);
    CHECK(r.got.size() == 2 && c1.world->read_condition(man, c) && c == 0.5f);
    // a hit that waits for the host's numbers: the condition after it waits as well
    c1.session->system<HitSystem>()->wait_for_numbers = 2;
    host.world->cond[man] = 0.2f;
    hh->record(hit_event(3, man, 40));
    run({ &host, &c1 }, 1);
    CHECK(r.got.size() == 2 && c1.world->read_condition(man, c) && c == 0.5f);
    run({ &host, &c1 }, 3);
    CHECK(r.got.size() == 3 && c1.world->read_condition(man, c) && c == 0.2f);
}

static void test_numbers_late()
{
    printf("numbers: a game that joins while its battle is still being built matches the host's numbers later\n");
    g_now = 0;
    Net net;
    LinkConditions lc;
    lc.latency = 0.03;
    Game host = make_game(net, 1, Role::Host, lc, 5, 0);
    Game c1 = make_game(net, 2, Role::Client, lc, 5, 1515);
    fill_tables(host);
    NumberSystem *n = c1.session->system<NumberSystem>();
    host.session->set_phase(Phase::Battle);
    run({ &host, &c1 }, 1);
    CHECK(c1.session->connected() && !n->ready() && !n->objects_ready());
    fill_tables(c1);
    const std::vector<DescEntry> descs = c1.world->descs, places = c1.world->places;
    c1.world->descs.resize(20);
    c1.world->places.resize(20);
    run({ &host, &c1 }, 4);
    CHECK(n->ready() && n->objects_ready() && !n->identical());
    c1.world->descs = descs;
    c1.world->places = places;
    run({ &host, &c1 }, 15);
    CHECK(n->identical());

    // a list too long for an ordinary message
    Game big = make_game(net, 3, Role::Client, lc, 5, 1517);
    fill_tables(big);
    for (u32 i = 50; i < 30000; i++)
        for (Game *g : { &host, &c1, &big }) g->world->places.push_back({ i, mix32(i + 5000) });
    run({ &host, &c1, &big }, 8);
    const MatchStats &all = big.session->system<NumberSystem>()->last_object_match();
    CHECK(big.session->system<NumberSystem>()->objects_ready() && all.same == 30000 && all.lost == 0);
    CHECK(n->last_object_match().same == 30000);
}

static void test_rate_recovers()
{
    printf("rate: lowered by a bad patch, it is tried upward again for a battle that needs more\n");
    g_now = 0;
    Net net;
    LinkConditions lc, bad;
    lc.latency = bad.latency = 0.04;
    bad.loss = 0.4;
    Game host = make_game(net, 1, Role::Host, lc, 400, 0);
    Game c1 = make_game(net, 2, Role::Client, lc, 400, 1516);
    host.session->set_phase(Phase::Battle);
    run({ &host, &c1 }, 3);
    for (auto &s : net.sims) s->set_conditions(bad);
    run({ &host, &c1 }, 8);
    Connection *line = host.session->connection(1);
    CHECK(line != nullptr);
    if (!line) return;
    const double low = line->stats().rate;
    for (auto &s : net.sims) s->set_conditions(lc);
    run({ &host, &c1 }, 25);
    line = host.session->connection(1);
    const double after = line ? line->stats().rate : 0;
    printf("  %.0f KB/s in the bad patch, %.0f KB/s after it\n", low / 1024, after / 1024);
    CHECK(low < 60 * 1024 && after > 2 * low);
}

static void test_seats_and_orders_odds()
{
    printf("seats: in a vehicle at no station; orders: what the interface leaves behind in unused numbers\n");
    SeatsMsg m, b;
    Seat aboard;
    aboard.vehicle = make_key(ENTITY_VEHICLE, 1);
    m.entries.push_back({ make_key(ENTITY_SOLDIER, 2), aboard });
    CHECK(aboard.station == kNoStation && decode(encode(m), b) && b.entries.size() == 1 && b.entries[0].seat == aboard);

    Order o = move_order({ make_key(ENTITY_SOLDIER, 0x1a41) }, 100, 200);
    const float bad[2] = { std::nanf(""), 1e30f };
    memcpy(o.issue.record + 12, &bad[0], 4);                // the fourth number of the place
    memcpy(o.issue.record + 0x20, &bad[1], 4);              // the fifth word, naming nobody
    Order was = o;
    OrderSystem::tidy(o);
    CHECK(OrderSystem::check_form(o) == OrderRefusal::None && !memcmp(o.issue.record, was.issue.record, 12) && o.issue.kind() == was.issue.kind());
    Order g;
    g.kind = OrderKind::GroundTarget;
    g.units = { make_key(ENTITY_VEHICLE, 5) };
    g.aim.point[0] = 100;
    g.aim.vec[0] = 1;
    g.aim.vec[3] = bad[0];
    g.aim.point[3] = bad[1];
    OrderSystem::tidy(g);
    Order gb;
    CHECK(decode(encode(g), gb) && OrderSystem::check_form(gb) == OrderRefusal::None && gb.aim.point[0] == 100);
    Order s;
    s.kind = OrderKind::Support;
    s.support.squad = 0x1a40;
    memcpy(&s.support.arg, &bad[0], 4);                     // what it means is not known: it travels bit for bit
    Order sb;
    CHECK(decode(encode(s), sb) && !memcmp(&sb.support.arg, &s.support.arg, 4));
}

static void test_ceasefire()
{
    printf("endgame: the ceasefire is every player's - in a paused battle, with a player lost, and taken up again when he is back\n");
    g_now = 0;
    Net net;
    LinkConditions lc;
    lc.latency = 0.04;
    Game host = make_game(net, 1, Role::Host, lc, 30, 0);
    Game c1 = make_game(net, 2, Role::Client, lc, 30, 1515);
    Game c2 = make_game(net, 3, Role::Client, lc, 30, 1516);
    MockTrigman th(kSideGermans, kSideSoviets), t1(kSideGermans, kSideSoviets), t2(kSideGermans, kSideSoviets);
    EndgameSystem *eh = host.session->system<EndgameSystem>(), *e1 = c1.session->system<EndgameSystem>(),
                  *e2 = c2.session->system<EndgameSystem>();
    th.sys = eh, t1.sys = e1, t2.sys = e2;
    eh->set_access(&th), e1->set_access(&t1), e2->set_access(&t2);
    Session &sh = *host.session, &s1 = *c1.session, &s2 = *c2.session;
    sh.set_phase(Phase::Battle);
    std::vector<Game *> all = { &host, &c1, &c2 };
    auto idle = [&](double seconds) {                       // (a paused battle: no simulation step runs)
        for (double t = 0; t < seconds; t += 1.0 / 60) {
            g_now += 1.0 / 60;
            for (Game *g : all) g->session->update(g_now);
        }
    };
    run(all, 2);
    CHECK(eh->truce_state(sh) == 1 && e1->truce_state(s1) == 1 && eh->status(sh).empty());

    // a player asks, then the host: both see whose word is missing
    ask(host, true, 1);
    idle(0.5);
    CHECK(sh.system<ClockSystem>()->paused());
    t1.truce_box(true);
    idle(0.5);
    printf("  host: \"%s\"; the one who asked: \"%s\"\n", eh->status(sh).c_str(), e1->status(s1).c_str());
    CHECK(eh->truce_state(sh) == 3 && e1->truce_state(s1) == 2 && e2->truce_state(s2) == 3);
    CHECK(eh->status(sh).find("p1515 proposes a ceasefire") == 0 && e1->status(s1).find("Ceasefire proposed - waiting for ") == 0);

    // the line of the third player drops: it is not agreed without him while his place is kept
    net.sims[2]->cut(Address::loopback(1), true);
    net.sims[0]->cut(Address::loopback(3), true);
    for (double t = 0; t < 20 && sh.remote_slots().size() > 1; t += 0.5) idle(0.5);
    CHECK(sh.remote_slots().size() == 1);
    th.truce_box(true);
    idle(1);
    CHECK(th.mask_ == 0 && t1.mask_ == 0 && eh->status(sh).find("p1516") != std::string::npos);
    net.sims[2]->cut(Address::loopback(1), false);
    net.sims[0]->cut(Address::loopback(3), false);
    for (double t = 0; t < 20 && sh.remote_slots().size() < 2; t += 0.5) idle(0.5);
    CHECK(sh.remote_slots().size() == 2);

    // the last word: agreed while the battle is paused - and the pause ends, or the last seconds would never run
    t2.truce_box(true);
    idle(1);
    printf("  agreed in a paused battle: \"%s\"\n", eh->status(sh).c_str());
    CHECK(th.mask_ == 3 && t1.mask_ == 3 && t2.mask_ == 3 && th.count <= 5);
    CHECK(eh->truce_state(sh) == 4 && e1->truce_state(s1) == 4 && eh->status(sh).find("Ceasefire agreed") == 0);
    CHECK(!sh.system<ClockSystem>()->paused());

    // taken back by one: the battle goes on, and the host's pause with it
    t1.truce_box(false);
    idle(1);
    CHECK((th.mask_ & 1) == 0 && eh->truce_state(sh) == 2 && sh.system<ClockSystem>()->paused());

    // a player whose connection was gone for a while: his word stands again when he is back
    ask(host, false, 1);
    t1.truce_box(true);
    t2.truce_box(false);
    run(all, 1);
    net.sims[1]->cut(Address::loopback(1), true);
    net.sims[0]->cut(Address::loopback(2), true);
    for (double t = 0; t < 20 && sh.remote_slots().size() > 1; t += 0.5) run(all, 0.5);
    net.sims[1]->cut(Address::loopback(1), false);
    net.sims[0]->cut(Address::loopback(2), false);
    for (double t = 0; t < 20 && sh.remote_slots().size() < 2; t += 0.5) run(all, 0.5);
    run(all, 1);
    CHECK((eh->words() >> s1.local_slot() & 1) && eh->truce_state(sh) == 2);

    // the host's clock says "over" before the host's result is here: the battle is ended all the same
    sh.set_phase(Phase::Over);
    run(all, 0.5);
    int closed = 0;
    e1->before_end = [&closed]() { closed++; };
    EndOver o;
    o.result = 3;
    o.host_side = kSideGermans;
    for (u32 side : { kSideGermans, kSideSoviets }) { SideNumbers n; th.numbers(side, n); o.sides.push_back(n); }
    th.done = true;
    eh->ended(o);
    run(all, 1);
    CHECK(t1.done && t2.done && t1.result == 3 && closed == 1 && e1->truce_state(s1) == 0);
}
