// Joining features (included by tests.cpp): the host's info answer and the JOIN GAME list, ban and lock, every
// player's FrontLink version in the lobby, refusals in plain words, and the overlay's new rows.

static void test_join_features()
{
    printf("joining: the host's info answer, the games list, ban, lock, versions, refusals in words, lobby chat\n");
    CHECK(reject_advice(RejectReason::Version, kProtocolVersion + 1).find("newer FrontLink") != std::string::npos);
    CHECK(reject_advice(RejectReason::Version, kProtocolVersion - 1).find("older FrontLink") != std::string::npos);
    CHECK(reject_advice(RejectReason::Locked, 0).find("closed") != std::string::npos && !strcmp(reject_text(RejectReason::Locked), "the host has closed the game to new players"));
    CHECK(reject_advice(RejectReason::Banned, 0) == "The host does not let you join this game.");

    // the info answer: what a host tells before anyone joins
    g_now = 0;
    Net net;
    LinkConditions lc;
    lc.latency = 0.01;
    ServerConfig sc;
    sc.name = "konid";
    sc.password = "pw";
    sc.version = "0.4.0";
    sc.max_players = 4;
    NetServer server(net.make(1, lc), sc);
    server.set_game_info(2, true, false, "Oskol, July 1942");
    HostProbe probe(net.make(9, lc));
    probe.ask(Address::loopback(1), g_now);
    probe.ask(Address::loopback(77), g_now);              // nobody there: nothing listed
    auto tick = [&](NetClient *c) {
        g_now += 1.0 / 60;
        server.update(g_now);
        probe.update(g_now);
        if (c) c->update(g_now);
        server.flush(g_now);
        if (c) c->flush(g_now);
    };
    (void)tick;
    for (int i = 0; i < 30; i++) tick(nullptr);
    CHECK(probe.found().size() == 1);
    if (probe.found().size() == 1) {
        const HostProbe::Found &f = probe.found()[0];
        CHECK(f.addr == Address::loopback(1) && f.info.name == "konid" && f.info.version == "0.4.0" && f.info.place == "Oskol, July 1942");
        CHECK(f.info.players == 1 && f.info.max_players == 4 && f.info.password && !f.info.locked && f.info.mode == 2 && f.info.versus);
        CHECK(f.info.protocol == kProtocolVersion && f.ping_ms >= 10 && f.ping_ms < 100);
    }
    // a short request (an amplifier's) and a forged answer are not taken
    {
        u8 req[kInfoRequestSize];
        write_info_request(req, sizeof req, 42);
        ITransport *x = net.make(10, lc);
        x->send(Address::loopback(1), req, 64);
        for (int i = 0; i < 10; i++) tick(nullptr);
        Address from;
        u8 buf[512];
        CHECK(x->receive(from, buf, sizeof buf) <= 0);
        HostInfo hi;
        u64 nonce = 0;
        CHECK(!read_info(req, sizeof req, nonce, hi));       // a request is not an answer
    }
    probe.forget_older(g_now + 100, 7);
    CHECK(probe.found().empty());

    // ban: kicked, and turned away when he comes back
    ClientConfig cc;
    cc.password = "pw";
    cc.player_id = 11;
    cc.name = "anna";
    ITransport *ta = net.make(2, lc);
    NetClient a(ta, cc);
    a.connect(Address::loopback(1), g_now);
    for (int i = 0; i < 60; i++) tick(&a);
    CHECK(a.state() == ClientState::Connected);
    server.ban(a.slot());
    for (int i = 0; i < 30; i++) tick(&a);
    CHECK(server.banned() == 1 && a.state() != ClientState::Connected);
    a.connect(Address::loopback(1), g_now);
    for (int i = 0; i < 60; i++) tick(&a);
    CHECK(a.state() == ClientState::Rejected && a.reject_reason() == RejectReason::Banned);
    // ... under another player id too (the same address)
    ClientConfig ca2 = cc;
    ca2.player_id = 99;
    NetClient a2(ta, ca2);
    a2.connect(Address::loopback(1), g_now);
    for (int i = 0; i < 60; i++) tick(&a2);
    CHECK(a2.reject_reason() == RejectReason::Banned);

    // lock: nobody new; a player whose slot is kept still comes back
    ClientConfig cb = cc;
    cb.player_id = 12;
    cb.name = "boris";
    NetClient b(net.make(3, lc), cb);
    b.connect(Address::loopback(1), g_now);
    for (int i = 0; i < 60; i++) tick(&b);
    CHECK(b.state() == ClientState::Connected);
    server.set_locked(true);
    ClientConfig cw = cc;
    cw.player_id = 13;
    cw.name = "wolf";
    NetClient w(net.make(4, lc), cw);
    w.connect(Address::loopback(1), g_now);
    for (int i = 0; i < 60; i++) tick(&w);
    CHECK(w.state() == ClientState::Rejected && w.reject_reason() == RejectReason::Locked);
    for (int i = 0; i < 60 * 10; i++) tick(nullptr);          // boris's line goes quiet: lost, his slot kept
    CHECK(server.connected_slots().empty());
    NetClient b2(net.make(5, lc), cb);                       // his game again (another program, the same player)
    b2.connect(Address::loopback(1), g_now);
    for (int i = 0; i < 60; i++) tick(&b2);
    CHECK(b2.state() == ClientState::Connected);
    probe.ask(Address::loopback(1), g_now);
    for (int i = 0; i < 30; i++) tick(&b2);
    CHECK(probe.found().size() == 1 && probe.found()[0].info.locked && probe.found()[0].info.players == 2);

    // the games list's rows
    HostInfo hi;
    hi.protocol = kProtocolVersion;
    hi.build = 7;
    hi.players = 2;
    hi.max_players = 8;
    hi.name = "konid";
    hi.version = "0.4.0";
    UiGame g = describe_game("85.12.40.7:1943", &hi, 35, false, 7);
    CHECK(g.joinable && g.name == "konid  85.12.40.7:1943" && g.summary == "skirmish, together, 2/8 players, 35 ms");
    hi.password = hi.in_battle = true;
    g = describe_game("10.0.0.5:1943", &hi, -1, true, 7);
    CHECK(g.joinable && g.name == "konid  (this network)" && g.summary.find("in a battle, password") != std::string::npos);
    hi.protocol = kProtocolVersion + 1;
    g = describe_game("x:1", &hi, 5, false, 7);
    CHECK(!g.joinable && g.button == "UPDATE" && g.why_not.find("newer FrontLink (0.4.0)") != std::string::npos);
    hi.protocol = kProtocolVersion;
    CHECK(!describe_game("x:1", &hi, 5, false, 8).joinable);          // another game build
    hi.locked = true;
    CHECK(describe_game("x:1", &hi, 5, false, 7).why_not.find("closed") != std::string::npos);
    hi.locked = false;
    hi.players = 8;
    CHECK(describe_game("x:1", &hi, 5, false, 7).why_not == "The game is full");
    g = describe_game("1.2.3.4:1943", nullptr, -1, false, 7);
    CHECK(g.joinable && g.name == "1.2.3.4:1943" && g.summary.find("no answer") == 0);

    // every player's FrontLink version, from the lobby (a game that says none: an older FrontLink)
    {
        g_now = 0;
        Net n2;
        LinkConditions l2;
        l2.latency = 0.03;
        MockWorld hw(true), w1(false), w2(false);
        std::unique_ptr<Session> host(lobby_session(n2.make(1, l2), &hw, Role::Host, 0, nullptr, false));
        std::unique_ptr<Session> c1(lobby_session(n2.make(2, l2), &w1, Role::Client, 701, nullptr, false));
        std::unique_ptr<Session> c2(lobby_session(n2.make(3, l2), &w2, Role::Client, 702, nullptr, false));
        host->system<LobbySystem>()->set_version("0.4.0");
        c1->system<LobbySystem>()->set_version("0.4.1-beta");
        for (int i = 0; i < 120; i++) {
            g_now += 1.0 / 60;
            host->update(g_now);
            c1->update(g_now);
            c2->update(g_now);
        }
        LobbySystem *h = host->system<LobbySystem>(), *v2 = c2->system<LobbySystem>();
        CHECK(h->version_of(kHostSlot) == "0.4.0" && h->version_of(c1->local_slot()) == "0.4.1-beta" && h->version_of(c2->local_slot()).empty());
        CHECK(v2->version_of(kHostSlot) == "0.4.0" && v2->version_of(c1->local_slot()) == "0.4.1-beta");
        // the host's info answer follows the lobby
        host->system<LobbySystem>()->set_mode(*host, LobbyMode::Mission);
        host->system<LobbySystem>()->set_place(*host, "Hill 112");
        HostProbe p2(n2.make(9, l2));
        p2.ask(Address::loopback(1), g_now);
        for (int i = 0; i < 30; i++) {
            g_now += 1.0 / 60;
            host->update(g_now);
            p2.update(g_now);
        }
        CHECK(p2.found().size() == 1 && p2.found()[0].info.mode == 1 && p2.found()[0].info.place == "Hill 112" && p2.found()[0].info.players == 3);
        int s1 = c1->local_slot();
        c1->stop();
        for (int i = 0; i < 60; i++) {
            g_now += 1.0 / 60;
            host->update(g_now);
            c2->update(g_now);
        }
        CHECK(h->version_of(s1) == "0.4.1-beta");            // his slot is kept a while: he may come back
        for (int i = 0; i < 60 * 95; i++) {
            g_now += 1.0 / 60;
            host->update(g_now);
            c2->update(g_now);
        }
        CHECK(s1 > 0 && h->version_of(s1).empty() && v2->version_of(s1).empty());     // then gone with his slot
    }

    // the overlay: the games list joins, the host kicks / bans / locks / copies, the lobby's chat
    UiDriver d;
    d.v.on_main_menu = true;
    d.v.games = { describe_game("10.0.0.5:1943", &hi, 3, true, 7), describe_game("85.12.40.7:1943", nullptr, -1, false, 7) };
    d.idle();
    d.click("MULTIPLAYER");
    CHECK(d.click("JOIN GAME") && d.ui.screen() == Ui::Join);
    CHECK(d.last.has("konid  (this network)") && d.last.find("FULL") && d.last.find("85.12.40.7:1943"));
    int joins = 0;
    for (auto &t : d.last.texts) joins += t.s == "JOIN";
    CHECK(joins == 1);                                         // the full game's row offers none
    d.ui.set_field(Ui::Password, "pw");
    CHECK(d.click("JOIN") && d.act.last() == "join 85.12.40.7:1943 pw" && d.ui.screen() == Ui::Lobby);

    UiDriver l;
    l.v.role = UiView::Host;
    l.v.connected = true;
    l.v.invite = "85.12.40.7:1943";
    l.v.where = "Players join at 85.12.40.7:1943";
    l.v.can_invite = true;
    l.v.players = { { "konid", "host", true, true, false, -1, 0, "0.4.0" }, { "anna", "Soviets", false, true, true, 80, 1, "" } };
    l.v.chat = { { "anna", "hello", 1 } };
    l.ui.open(l.v);
    l.idle();
    CHECK(l.last.has("FrontLink 0.4.0") && l.last.has("an older FrontLink") && l.last.find("anna: hello"));
    CHECK(!l.last.find("KICK") && l.click("anna") && l.last.find("KICK"));
    CHECK(l.click("KICK") && l.act.last() == "kick 1" && !l.last.find("KICK"));
    CHECK(l.click("anna") && l.click("BAN") && l.act.last() == "ban 1");
    CHECK(!l.click("konid") || !l.last.find("KICK"));          // the host himself: nothing to pick
    CHECK(l.click("Welcome") && l.act.last() == "locked 1");
    l.v.locked = true;
    l.idle();
    CHECK(l.click("Kept out") && l.act.last() == "locked 0");
    CHECK(l.click("COPY") && l.act.last() == "copy 85.12.40.7:1943" && l.last.find("COPIED"));
    CHECK(l.click("INVITE") && l.act.last() == "invite");
    l.key(0x0d);                                               // Enter: the chat line
    CHECK(l.ui.chat_open());
    l.type("gg");
    l.key(0x0d);
    CHECK(l.act.last() == "say gg" && l.ui.chat_open());       // still open for the next line
    l.type("wp");
    CHECK(l.click("SEND") && l.act.last() == "say wp");
    l.key(0x1b);                                               // Esc: the line closes, the lobby stays
    CHECK(!l.ui.chat_open() && l.ui.screen() == Ui::Lobby);
}