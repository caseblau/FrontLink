// The battle's clock as the game's timer runs it (ClockSystem::drive, every frame), the kick that keeps a player out, and
// the shipped database's layouts.

// the engine's side of it (engine_clock.cpp): asked every frame, the world then runs as told. power: how fast this PC can
// simulate at most (1 = real time)
static bool drive_game(Game &g, double dt, double power = 100)
{
    g.session->update(g_now);
    ClockDrive d;
    bool shared = g.session->system<ClockSystem>()->drive(*g.session, g.world->sim_time(), d);
    g.world->paused = shared && d.paused;
    g.world->scale = shared ? (float)(std::min)((double)d.speed * d.scale, power) : 1.0f;
    g.world->step(dt);
    return shared;
}

static void ask(Game &g, bool pause, float speed)
{
    PlayerWishMsg w;
    w.want_pause = pause;
    w.want_speed = speed;
    g.session->system<ClockSystem>()->set_local_wish(w);
}

static void test_shared_clock()
{
    printf("clock: driven every frame - the host's time taken over, his pause and speed for everyone\n");
    g_now = 0;
    Net net;
    LinkConditions lc;
    lc.latency = 0.05;
    lc.jitter = 0.005;
    Game host = make_game(net, 1, Role::Host, lc, 8, 0), c1 = make_game(net, 2, Role::Client, lc, 8, 1501);
    c1.world->takes_time = true;
    auto *hc = host.session->system<ClockSystem>(), *cc = c1.session->system<ClockSystem>();
    const double dt = 1.0 / 60;
    bool both = false;
    auto play = [&](double seconds) {
        for (double t = 0; t < seconds; t += dt) {
            g_now += dt;
            bool a = drive_game(host, dt), b = drive_game(c1, dt);
            both = a && b;
        }
    };
    host.world->t = 300;                                   // the host's battle is five minutes old, the other one's is new
    host.session->set_phase(Phase::Battle);
    play(3);
    printf("  after 3 s the host is at %.2f s, the player at %.2f s\n", host.world->t, c1.world->t);
    CHECK(both && std::fabs(host.world->t - c1.world->t) < 0.1);
    CHECK(hc->status(*host.session).empty() && cc->status(*c1.session).empty());

    ask(c1, true, 1);                                      // a player's pause key is a question: the battle goes on
    play(1);
    double t0 = host.world->t;
    play(1);
    CHECK(host.world->t - t0 > 0.9);
    CHECK(hc->status(*host.session).find("p1501 asks for a pause") == 0 && cc->status(*c1.session).find("You asked ") == 0);
    ask(host, true, 1);                                    // the host's: it stands still, in both games
    play(1);
    t0 = host.world->t;
    double t1 = c1.world->t;
    play(2);
    CHECK(host.world->t == t0 && c1.world->t == t1 && std::fabs(t0 - t1) < 0.3);
    CHECK(hc->status(*host.session).find("You paused the battle") == 0 && cc->status(*c1.session).find("paused the battle") != std::string::npos);
    ask(c1, false, 1);                                     // the player cannot end it
    play(1);
    CHECK(host.world->t == t0);
    ask(host, false, 1);                                   // the host does (a standing timer is asked too)
    play(1);
    t0 = host.world->t;
    play(2);
    CHECK(host.world->t - t0 > 1.9 && std::fabs(host.world->t - c1.world->t) < 0.15);

    ask(c1, false, 4);
    play(1);
    CHECK(hc->speed() == 1 && hc->status(*host.session).find("p1501 asks for another speed") == 0);
    ask(c1, false, 1);
    ask(host, false, 2);                                   // the host's speed, whatever the player has set (worked up to)
    play(20);
    t0 = host.world->t;
    play(2);
    printf("  the host sets x2: the battle ran %.2f s in 2 s, the games are %.3f s apart\n", host.world->t - t0,
           std::fabs(host.world->t - c1.world->t));
    CHECK(host.world->t - t0 > 3.8 && host.world->t - t0 < 4.2 && std::fabs(host.world->t - c1.world->t) < 0.3);
    CHECK(hc->status(*host.session).empty() && cc->status(*c1.session).empty());

    c1.session->stop();                                    // he leaves: the host's clock is its own again
    flush_line(net, 1);
    play(1);
    ClockDrive d;
    CHECK(!hc->drive(*host.session, host.world->t, d));
}

static void test_slow_game()
{
    printf("clock: a player's PC simulates at half the speed - the host's game waits for it\n");
    g_now = 0;
    Net net;
    LinkConditions lc;
    lc.latency = 0.04;
    Game host = make_game(net, 1, Role::Host, lc, 8, 0), c1 = make_game(net, 2, Role::Client, lc, 8, 1502);
    c1.world->takes_time = true;
    host.session->set_phase(Phase::Battle);
    const double dt = 1.0 / 60;
    auto play = [&](double seconds, double power) {
        double worst = 0;
        for (double t = 0; t < seconds; t += dt) {
            g_now += dt;
            drive_game(host, dt);
            drive_game(c1, dt, power);
            worst = (std::max)(worst, host.world->t - c1.world->t);
        }
        return worst;
    };
    play(3, 100);
    double t0 = host.world->t, behind = play(20, 0.5), ran = host.world->t - t0;
    std::string said = host.session->system<ClockSystem>()->status(*host.session);
    printf("  in 20 s the host ran %.1f s, the player was at most %.2f s behind; \"%s\"\n", ran, behind, said.c_str());
    CHECK(behind < 1.2 && ran > 9 && ran < 12.5);
    play(5, 100);                                          // his PC keeps up again: full speed, together
    t0 = host.world->t;
    play(3, 100);
    CHECK(host.world->t - t0 > 2.9 && std::fabs(host.world->t - c1.world->t) < 0.15);
}

static void test_host_lost_clock()
{
    printf("clock: the host is lost - a player's battle stands still for it, at most wait_for_lost, then goes on\n");
    g_now = 0;
    Net net;
    LinkConditions lc;
    lc.latency = 0.03;
    Game host = make_game(net, 1, Role::Host, lc, 8, 0), c1 = make_game(net, 2, Role::Client, lc, 8, 1503);
    c1.world->takes_time = true;
    auto *cc = c1.session->system<ClockSystem>();
    cc->wait_for_lost = 6;
    host.session->set_phase(Phase::Battle);
    const double dt = 1.0 / 60;
    auto play = [&](double seconds) {
        for (double t = 0; t < seconds; t += dt) {
            g_now += dt;
            drive_game(host, dt);
            drive_game(c1, dt);
        }
    };
    play(2);
    net.sims[0]->cut(Address::loopback(2), true);
    net.sims[1]->cut(Address::loopback(1), true);
    while (c1.session->connected() && g_now < 60) play(0.1);
    play(1);
    double t0 = c1.world->t;
    play(2);
    CHECK(c1.world->t == t0 && cc->status(*c1.session).find("The host is lost") == 0);
    play(6);
    t0 = c1.world->t;
    play(2);
    CHECK(!c1.session->connected() && c1.world->t - t0 > 1.9 && cc->status(*c1.session).empty());
}

static void test_kick()
{
    printf("kick: the player is out and does not come straight back; later he may join again\n");
    g_now = 0;
    Net net;
    LinkConditions lc;
    lc.latency = 0.03;
    Game host = make_game(net, 1, Role::Host, lc, 8, 0), c1 = make_game(net, 2, Role::Client, lc, 8, 1504);
    run({ &host, &c1 }, 2);
    int slot = c1.session->local_slot();
    CHECK(c1.session->connected() && slot > 0);
    host.session->server()->kick(slot);
    CHECK(!host.session->server()->peer(slot));            // his place is free at once: nothing waits for him
    run({ &host, &c1 }, 10);
    CHECK(!c1.session->connected() && c1.session->client()->state() == ClientState::Rejected &&
          c1.session->client()->reject_reason() == RejectReason::Kicked && host.session->remote_slots().empty());
    run({ &host }, 25);
    c1.session->client()->connect(Address::loopback(1), g_now);      // JOIN pressed again, half a minute later
    run({ &host, &c1 }, 3);
    CHECK(c1.session->connected());

    // the battle's player panel: the host picks a player and kicks him; a player cannot
    UiDriver b;
    b.v.role = UiView::Host;
    b.v.connected = true;
    b.v.battle_program = true;
    b.v.players = { { "konid", "host", true, true, false, -1, 0, "" }, { "anna", "Soviets", false, true, false, 80, 1, "" } };
    b.idle();
    CHECK(b.last.find("anna  [Soviets]") && !b.last.find("KICK"));
    CHECK(b.click("anna  [Soviets]") && b.last.find("KICK"));
    CHECK(b.click("KICK") && b.act.last() == "kick 1" && !b.last.find("KICK"));
    b.v.role = UiView::Client;
    CHECK(b.click("anna  [Soviets]"));
    CHECK(!b.last.find("KICK"));
}

// Every layout knows every field an older one has: up to 0.5.3 the 2026 layout lacked 64 that had not moved, and the end
// of the battle, ground, map objects, fires, trenches, statistics, poses and gun angles silently stayed off.
static void test_layouts_complete()
{
    printf("database: no layout lacks a field of another\n");
    Config db;
    bool loaded = db.load_file("offsets\\gtmf.ini") || db.load_file("..\\offsets\\gtmf.ini");
    CHECK(loaded);
    if (!loaded) return;
    auto known = [&db](std::string layout, const std::string &field) {
        for (int depth = 0; depth < 8 && !layout.empty(); depth++) {
            if (db.find("layout." + layout, field)) return true;
            layout = db.get_str("layout." + layout, "base");
        }
        return false;
    };
    const auto *oldest = db.entries("layout.2024");
    CHECK(oldest && oldest->size() > 150);
    int missing = 0;
    for (const std::string &sec : db.sections("layout."))
        if (oldest)
            for (const auto &field : *oldest)
                if (!known(sec.substr(7), field.first)) { missing++; printf("  %s lacks %s\n", sec.c_str(), field.first.c_str()); }
    CHECK(missing == 0);
    // the battle's timer: all of it, in every layout
    for (const std::string &sec : db.sections("layout."))
        for (const char *f : { "ctrltimer.speed", "ctrltimer.speed_now", "ctrltimer.pause", "ctrltimer.auto" }) CHECK(known(sec.substr(7), f));
}
