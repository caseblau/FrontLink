// Nobody runs ahead (included by tests.cpp after tests_lobby.inc): the host's start in the lobby, and the Start button in
// deployment and the initial orders (sim/systems/ready_system.h).

// A game with its engine's phase: Start goes through the gate, and the phase steps when the system says so - as the
// plugin does it. A press that is not taken, or a step too many, would be the engine's own Start.
struct ReadyGame {
    std::unique_ptr<MockWorld> world;
    std::unique_ptr<Session> session;
    ReadySystem *ready = nullptr;
    int phase = 0, steps = 0;
    void set_phase(int p)
    {
        phase = p;
        if (session->is_host()) session->set_phase((Phase)p);
        if (ready) ready->engine_phase(p);
    }
    bool press()                                        // true: held for the others
    {
        if (ready && ready->press(*session)) return true;
        set_phase(phase + 1);
        return false;
    }
    void frame()
    {
        session->update(g_now);
        if (ready && ready->step_due(*session, g_now)) { steps++; set_phase(phase + 1); }
    }
    std::string status() const { return ready->status(*session); }
};

static ReadyGame ready_game(Net &net, u64 id, Role role, u64 player, bool with_ready = true)
{
    ReadyGame g;
    g.world.reset(new MockWorld(role == Role::Host));
    SessionConfig cfg;
    cfg.role = role;
    cfg.host_address = Address::loopback(1);
    cfg.client.player_id = player;
    cfg.client.name = "p" + std::to_string(player);
    cfg.server.name = "host";
    cfg.server.resume_grace = 20;
    LinkConditions lc;
    lc.latency = 0.05;
    lc.jitter = 0.01;
    lc.loss = 0.05;
    g.session.reset(new Session(net.make(id, lc), g.world.get(), cfg));
    g.session->add_system<ClockSystem>();
    g.session->add_system<ChatSystem>();
    g.session->add_system<FileTransferSystem>();
    g.session->add_system<LobbySystem>()->set_in_battle_program(true);
    if (with_ready) {
        g.ready = g.session->add_system<ReadySystem>();
        g.ready->set_gated(true);
    }
    g.session->start(g_now);
    g.set_phase(0);
    return g;
}

static void run_ready(const std::vector<ReadyGame *> &games, double seconds)
{
    for (double t = 0; t < seconds; t += 1.0 / 60) {
        g_now += 1.0 / 60;
        for (ReadyGame *g : games) if (g->session) g->frame();
    }
}

// A game that left sends nothing more by itself: its goodbye, still on the simulated line, is let through.
static void flush_line(Net &net, size_t i)
{
    g_now += 0.2;
    Address from;
    u8 buf[2048];
    while (net.sims[i]->receive(from, buf, sizeof buf) >= 0) {}
}

static void test_phases_wait()
{
    printf("ready: deployment and the initial orders end when every player has pressed Start\n");
    CHECK(ReadySystem::parse_players("2bd,2be,,zz,2bd") == std::vector<u64>({ 0x2bd, 0x2be }));
    CHECK(ReadySystem::parse_players("").empty());
    {
        // nobody else in the game: the Start button is the game's own
        g_now = 0;
        Net net;
        ReadyGame host = ready_game(net, 1, Role::Host, 0);
        run_ready({ &host }, 1);
        CHECK(!host.press() && host.phase == 1 && host.status().empty());
    }
    {
        g_now = 0;
        Net net;
        ReadyGame host = ready_game(net, 1, Role::Host, 0), c1, c2;
        host.ready->expect({ 701, 702 }, g_now + 100);
        run_ready({ &host }, 2);
        CHECK(host.ready->absent(*host.session) == 2);
        CHECK(host.press() && host.phase == 0);                           // his battle is up first: the players are loading
        run_ready({ &host }, 5);
        CHECK(host.phase == 0 && host.status() == "You are ready - waiting for 2 players still loading");
        CHECK(ReadySystem::parse_players(host.ready->players_text(*host.session)).size() == 2);

        c1 = ready_game(net, 2, Role::Client, 701);
        run_ready({ &host, &c1 }, 3);
        CHECK(host.ready->absent(*host.session) == 1 && host.status() == "You are ready - waiting for p701 and a player still loading");
        c2 = ready_game(net, 3, Role::Client, 702);
        std::vector<ReadyGame *> all = { &host, &c1, &c2 };
        run_ready(all, 3);
        CHECK(host.ready->absent(*host.session) == 0 && host.phase == 0);
        CHECK(c1.press());
        run_ready(all, 20);                                               // (however long player 2 takes)
        CHECK(host.phase == 0 && c1.phase == 0 && c2.phase == 0);
        CHECK(host.status() == "You are ready - waiting for p702" && c1.status() == "You are ready - waiting for p702");
        CHECK(c2.status() == "Everyone else has finished deployment - press Start");
        CHECK(host.ready->done(c1.session->local_slot()) && !host.ready->done(c2.session->local_slot()) && c2.ready->done(kHostSlot));
        CHECK(c2.press());
        run_ready(all, 2);
        CHECK(host.phase == 1 && c1.phase == 1 && c2.phase == 1);
        CHECK(host.steps == 1 && c1.steps == 1 && c2.steps == 1);

        // the initial orders: the players first, the host last
        CHECK(c1.press() && c2.press());
        run_ready(all, 10);
        CHECK(host.phase == 1 && c1.phase == 1 && c2.phase == 1);         // no game leaves before the host is ready either
        CHECK(host.status() == "Everyone else has finished the initial orders - press Start");
        CHECK(host.press());
        run_ready(all, 10);
        CHECK(host.phase == 2 && c1.phase == 2 && c2.phase == 2);
        CHECK(host.steps == 2 && c1.steps == 2 && c2.steps == 2);         // never once more: in the battle Start is the pause key
        CHECK(host.status().empty() && !host.ready->press(*host.session) && !c1.ready->press(*c1.session));
    }
    {
        // a player who leaves is not waited for; one who is lost is, while his place is kept
        g_now = 0;
        Net net;
        ReadyGame host = ready_game(net, 1, Role::Host, 0), c1 = ready_game(net, 2, Role::Client, 711),
                  c2 = ready_game(net, 3, Role::Client, 712);
        std::vector<ReadyGame *> all = { &host, &c1, &c2 };
        run_ready(all, 3);
        CHECK(host.press() && c1.press());
        run_ready(all, 2);
        CHECK(host.phase == 0);
        c2.session.reset();                                               // left on purpose
        flush_line(net, 2);
        run_ready(all, 3);
        CHECK(host.phase == 1 && c1.phase == 1);
        CHECK(host.press());
        LinkConditions dead;
        dead.loss = 1;
        net.sims[1]->set_conditions(dead);                                // player 1's line is cut before he is done
        net.sims[0]->set_conditions(dead);
        run_ready(all, 14);
        CHECK(!c1.session->connected() && host.phase == 1 && c1.phase == 1);
        CHECK(c1.press() && c1.phase == 1);                               // on his side nobody runs ahead of the host either
        run_ready(all, 25);                                               // his place is gone: the host goes on
        CHECK(host.phase == 2);
        run_ready(all, 10);
        CHECK(c1.phase == 2 && c1.steps == 2);                            // and his game, the host gone for good, on its own
    }
    {
        // a FrontLink without these messages is waited for only until that is plain; a joiner catches the host up
        g_now = 0;
        Net net;
        ReadyGame host = ready_game(net, 1, Role::Host, 0), old = ready_game(net, 2, Role::Client, 721, false), late;
        run_ready({ &host, &old }, 3);
        CHECK(host.press());
        run_ready({ &host, &old }, 5);
        CHECK(host.phase == 0);
        run_ready({ &host, &old }, 12);
        CHECK(host.phase == 1);
        CHECK(host.press());
        run_ready({ &host, &old }, 3);
        CHECK(host.phase == 2);
        late = ready_game(net, 3, Role::Client, 722);
        run_ready({ &host, &old, &late }, 8);
        CHECK(late.phase == 2 && late.steps == 2 && host.steps == 2);
    }
    {
        // players who never come back are waited for a limited time
        g_now = 0;
        Net net;
        ReadyGame host = ready_game(net, 1, Role::Host, 0);
        host.ready->expect({ 731 }, g_now + 30);
        CHECK(host.press());
        run_ready({ &host }, 25);
        CHECK(host.phase == 0);
        run_ready({ &host }, 10);
        CHECK(host.phase == 1 && host.steps == 1);
    }
}

static void test_battle_start_waits()
{
    printf("ready: no battle starts before every player has pressed READY\n");
    g_now = 0;
    Net net;
    LinkConditions lc;
    lc.latency = 0.05;
    MockWorld hw(true), w1(false), w2(false), hw2(true);
    RecordLauncher l1, l2;
    // (the ready system goes in after lobby_session has started the session: it needs no on_start)
    std::unique_ptr<Session> host(lobby_session(net.make(1, lc), &hw, Role::Host, 0, nullptr, false));
    ReadySystem *rs = host->add_system<ReadySystem>();
    CHECK(rs->start_blocker(*host).empty());                // alone: he may play
    std::unique_ptr<Session> c1(lobby_session(net.make(2, lc), &w1, Role::Client, 751, &l1, false));
    std::unique_ptr<Session> c2(lobby_session(net.make(3, lc), &w2, Role::Client, 752, &l2, false));
    auto run_all = [&](double seconds) {
        for (double t = 0; t < seconds; t += 1.0 / 60) {
            g_now += 1.0 / 60;
            host->update(g_now);
            if (c1) c1->update(g_now);
            if (c2) c2->update(g_now);
        }
    };
    LobbySystem *hl = host->system<LobbySystem>(), *l1s = c1->system<LobbySystem>(), *l2s = c2->system<LobbySystem>();
    run_all(2);
    std::string who = rs->start_blocker(*host);
    CHECK(who.find("Waiting for ") == 0 && who.find("p751 (not ready)") != std::string::npos && who.find("p752 (not ready)") != std::string::npos);
    CHECK(rs->start_blocker(*host, false).empty());         // (a battle out of a turn both have ended: they are there)
    l1s->set_ready(*c1, true);
    run_all(1);
    CHECK(rs->start_blocker(*host) == "Waiting for p752 (not ready)");
    l2s->set_ready(*c2, true);
    run_all(1);
    CHECK(rs->start_blocker(*host).empty());
    l2s->set_ready(*c2, false);                             // taken back
    run_all(1);
    CHECK(rs->start_blocker(*host) == "Waiting for p752 (not ready)");
    c2.reset();                                             // he leaves: the battle is not his any more
    flush_line(net, 2);
    run_all(1);
    CHECK(rs->start_blocker(*host).empty());
    rs->expect({ 777 }, g_now + 50);                        // a player of the last battle, his game not back yet
    CHECK(rs->start_blocker(*host).find("Waiting for a player still on the way (") == 0);
    run_all(51);
    CHECK(rs->start_blocker(*host).empty());

    // a game that cannot prepare the battle says so; the host's next program counts its battles from 1 again, and that
    // game takes its battle - after another READY
    hl->set_versus(*host, true);
    run_all(1);
    std::vector<u8> bad = make_battle_file({ { 0x20, { kSideGermans, kTagUser } } }, { "i_techn:tec_00000020" });
    bad.resize(bad.size() / 2);
    hl->start_battle(*host, bad, ExtrasPack(), "*:*, 0, 1");
    run_all(3);
    int slot = c1->local_slot();
    CHECK(hl->refused() == 1 && hl->cannot_start(slot) && l1.calls == 0 && !l1s->error().empty());
    host.reset();
    host.reset(lobby_session(net.sims[0].get(), &hw2, Role::Host, 0, nullptr, false));      // (the same address)
    rs = host->add_system<ReadySystem>();
    hl = host->system<LobbySystem>();
    hl->set_versus(*host, true);
    run_all(30);
    CHECK(c1->connected() && rs->start_blocker(*host) == "Waiting for p751 (not ready)" && l1s->error().empty());
    l1s->set_ready(*c1, true);
    run_all(1);
    CHECK(rs->start_blocker(*host).empty());
    std::vector<u8> desc = make_battle_file({ { 0x20, { kSideGermans, kTagUser } }, { 0x40, { kSideSoviets, kTagEnemy } } },
                                            { "i_techn:tec_00000020", "i_human:hum_00000041" });
    hl->start_battle(*host, desc, ExtrasPack(), "*:*, 0, 1");
    run_all(4);
    CHECK(hl->refused() == 0 && !hl->cannot_start(c1->local_slot()) && l1.calls == 1);

    // the banner over the host's setup screen says who the battle waits for
    UiDriver d;
    d.v.role = UiView::Host;
    d.v.connected = true;
    d.v.setup_banner = "Setting up a skirmish for the lobby";
    d.v.setup_wait = "The battle cannot start yet. Waiting for anna (not ready)";
    d.idle();
    CHECK(d.last.has("Waiting for anna (not ready)") && !d.last.has("start the battle here"));
}
