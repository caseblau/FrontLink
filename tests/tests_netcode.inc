// Netcode improvements from the research round (reports/Multiplayer mod practices review.md): burst loss, delivery
// notices, lost transforms sent again at once.

static void test_burst_loss()
{
    printf("network: bursts of loss (Gilbert-Elliott) - losses come in runs\n");
    g_now = 0;
    Net net;
    LinkConditions lc;
    lc.burst_enter = 0.02;
    lc.burst_leave = 0.25;
    lc.burst_loss = 1.0;
    ITransport *a = net.make(1, lc);
    ITransport *b = net.make(2, LinkConditions());
    u8 d[8] = {};
    int sent = 4000, got = 0, runs = 0, longest = 0, run_len = 0;
    std::vector<bool> arrived;
    for (int i = 0; i < sent; i++) {
        d[0] = (u8)i;
        memcpy(d, &i, 4);
        a->send(Address::loopback(2), d, sizeof d);
    }
    std::vector<int> seen(sent, 0);
    Address from;
    u8 buf[64];
    for (int k; (k = b->receive(from, buf, sizeof buf)) > 0;) {
        int i;
        memcpy(&i, buf, 4);
        if (i >= 0 && i < sent) seen[i] = 1;
    }
    for (int i = 0; i < sent; i++) {
        got += seen[i];
        if (!seen[i]) run_len++;
        else if (run_len) { runs++; longest = (std::max)(longest, run_len); run_len = 0; }
    }
    double lost = 1.0 - (double)got / sent;
    printf("  %.1f%% lost, in %d runs, the longest %d datagrams\n", lost * 100, runs, longest);
    CHECK(lost > 0.03 && lost < 0.15);                       // about enter / (enter + leave)
    CHECK(runs > 0 && (double)(sent - got) / runs > 2.0);    // in runs, not one by one
}

static void test_delivery_notices()
{
    printf("connection: a tracked unreliable message is reported delivered or lost\n");
    ConnectionConfig cfg;
    Connection a(cfg), b(cfg);
    a.reset(0);
    b.reset(0);
    double now = 0;
    std::vector<u32> tokens;
    int delivered = 0, lost = 0;
    u32 rng = 5;
    for (int step = 0; step < 400; step++) {
        now += 0.02;
        u8 x[20] = { (u8)step };
        if (step < 300) {
            u32 t = a.send_tracked(CH_STATE, 7, x, sizeof x);
            CHECK(t != 0);
            tokens.push_back(t);
        }
        a.write_packets(now, 0, [&](const u8 *p, size_t n) {
            rng = rng * 1664525u + 1013904223u;
            if ((rng >> 24) % 4) b.receive_packet(p, n, now);            // a quarter lost
        });
        b.write_packets(now, 0, [&](const u8 *p, size_t n) { a.receive_packet(p, n, now); });
        ReceivedMessage m;
        while (b.receive(m)) {}
        Connection::Delivery d;
        while (a.take_delivery(d)) (d.delivered ? delivered : lost)++;
    }
    printf("  300 sent, a quarter of packets lost: %d reported delivered, %d lost\n", delivered, lost);
    CHECK(delivered + lost == 300);
    CHECK(lost > 40 && lost < 110);
    CHECK(a.send_tracked(CH_EVENTS, 7, "x", 1) == 0);                   // reliable channels: not this way
}

// A unit that stops: its last place must reach the joining game even when the packet that carried it is lost.
static double rest_error(bool resend, u64 *resent, int *off)
{
    g_now = 0;
    Net net;
    LinkConditions lc;
    lc.latency = 0.05;
    lc.jitter = 0.01;
    lc.loss = 0.03;
    lc.burst_enter = 0.04;
    lc.burst_leave = 0.3;
    lc.burst_loss = 0.9;
    Game host = make_game(net, 1, Role::Host, lc, 200, 0);
    Game c1 = make_game(net, 2, Role::Client, lc, 200, 1101);
    host.session->system<TransformSystem>()->resend_lost = resend;
    host.session->set_phase(Phase::Battle);
    std::vector<Game *> all = { &host, &c1 };
    run(all, 6);
    for (auto &u : host.world->units) {                  // everybody stops where he is
        u.second.lin = Vec3();
        u.second.ang = Vec3();
        host.world->held.insert(u.first);
    }
    run(all, 1.2);
    double worst = 0;
    *off = 0;
    for (auto &u : host.world->units) {
        double e = (c1.world->units[u.first].pos - u.second.pos).length();
        worst = (std::max)(worst, e);
        if (e > 0.05) (*off)++;
    }
    *resent = host.session->system<TransformSystem>()->resent_lost();
    return worst;
}

static void test_rest_after_loss()
{
    printf("transforms: units that stop, over a line losing packets in bursts - their last place arrives\n");
    u64 resent_on = 0, resent_off = 0;
    int off_on = 0, off_off = 0;
    double worst_off = rest_error(false, &resent_off, &off_off);
    double worst_on = rest_error(true, &resent_on, &off_on);
    printf("  1.2 s after 200 units stop: without resending lost packets %d units more than 5 cm off (worst %.2f m);"
           " with it %d (worst %.3f m, %llu units sent again)\n", off_off, worst_off, off_on, worst_on, (unsigned long long)resent_on);
    CHECK(resent_off == 0 && resent_on > 0);
    CHECK(off_on == 0 && worst_on < 0.05);
    CHECK(off_on <= off_off);
}

// The line turns bad mid-battle (a scripted condition change): the playout delay follows up within a second, and
// comes back down slowly once it is quiet again.
static void test_playout_follows_line()
{
    printf("transforms: the line gets jittery mid-battle, then quiet again - the playout delay follows\n");
    g_now = 0;
    Net net;
    LinkConditions quiet;
    quiet.latency = 0.04;
    quiet.jitter = 0.003;
    Game host = make_game(net, 1, Role::Host, quiet, 60, 0);
    Game c1 = make_game(net, 2, Role::Client, quiet, 60, 1201);
    host.session->set_phase(Phase::Battle);
    std::vector<Game *> all = { &host, &c1 };
    run(all, 6);
    auto *t1 = c1.session->system<TransformSystem>();
    double before = t1->playout_delay();
    LinkConditions rough = quiet;
    rough.jitter = 0.06;
    for (auto &sim : net.sims) sim->set_conditions(rough);
    run(all, 1.5);
    double rose = t1->playout_delay();
    run(all, 6);
    double high = t1->playout_delay();
    for (auto &sim : net.sims) sim->set_conditions(quiet);
    run(all, 1.5);
    double after_quiet = t1->playout_delay();
    printf("  playout delay: %.0f ms quiet; %.0f ms 1.5 s into the jitter (%.0f ms after 7.5 s); still %.0f ms 1.5 s after it calms\n",
           before * 1000, rose * 1000, high * 1000, after_quiet * 1000);
    CHECK(rose > before + 0.6 * (high - before));        // most of the way up at once
    CHECK(after_quiet > before + 0.25 * (high - before)); // and not straight down again
}
// A player lost from a battle: the host waits for him (paused, every game shows why), and goes on when he is back - or
// when it has waited wait_for_lost seconds.
static void test_wait_for_lost()
{
    printf("clock: a player drops out of the battle - the battle waits for him, at most wait_for_lost\n");
    for (int pass = 0; pass < 2; pass++) {
        g_now = 0;
        Net net;
        LinkConditions lc;
        lc.latency = 0.03;
        Game host = make_game(net, 1, Role::Host, lc, 40, 0);
        Game c1 = make_game(net, 2, Role::Client, lc, 40, 1301);
        Game c2 = make_game(net, 3, Role::Client, lc, 40, 1302);
        auto *clock = host.session->system<ClockSystem>();
        clock->wait_for_lost = pass == 0 ? 60 : 4;
        host.session->set_phase(Phase::Battle);
        std::vector<Game *> all = { &host, &c1, &c2 };
        run(all, 3);
        int slot2 = c2.session->local_slot();
        net.sims[0]->cut(Address::loopback(3), true);         // game 2's line cut both ways
        net.sims[2]->cut(Address::loopback(1), true);
        run(all, 10);                                          // (8 s until the host calls him lost)
        double t0 = host.world->t;
        run(all, 2);
        double moved = host.world->t - t0;
        std::string seen = c1.session->system<ClockSystem>()->waiting_text();
        printf("  pass %d (waits %.0f s): 2 s after the loss the battle ran %.2f s; game 1 shows \"%s\"\n", pass, clock->wait_for_lost,
               moved, seen.c_str());
        if (pass == 0) {
            CHECK(moved < 0.01 && clock->waiting() == 1 && seen.find("Waiting for a player") == 0);
            CHECK(clock->waiting_text().find("p1302") != std::string::npos);
            net.sims[0]->cut(Address::loopback(3), false);
            net.sims[2]->cut(Address::loopback(1), false);
            run(all, 8);
            CHECK(c2.session->connected() && host.session->server()->peer(slot2) && host.session->server()->peer(slot2)->connected);
            t0 = host.world->t;
            run(all, 2);
            printf("  he is back: the battle ran %.2f s in the next 2 s; game 1 shows \"%s\"\n", host.world->t - t0,
                   c1.session->system<ClockSystem>()->waiting_text().c_str());
            CHECK(host.world->t - t0 > 1.9 && clock->waiting() == 0 && c1.session->system<ClockSystem>()->waiting_text().empty());
        } else {
            run(all, 3);                                       // past the 4 s wait
            t0 = host.world->t;
            run(all, 2);
            printf("  after waiting 4 s the battle goes on: it ran %.2f s in 2 s, while he is still away\n", host.world->t - t0);
            CHECK(host.world->t - t0 > 1.9 && clock->waiting() == 0 && !c2.session->connected());
        }
    }
}