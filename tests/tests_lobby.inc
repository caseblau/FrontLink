// Lobby and overlay tests (included by tests.cpp).

struct RecordLauncher : ILauncher {
    int calls = 0;
    BattleStart last;
    bool start_battle(const BattleStart &b, std::string &) override { calls++; last = b; return true; }
};

static Session *lobby_session(ITransport *t, IWorld *w, Role role, u64 player, ILauncher *l, bool battle_program)
{
    SessionConfig cfg;
    cfg.role = role;
    cfg.host_address = Address::loopback(1);
    cfg.client.player_id = player;
    cfg.client.name = "p" + std::to_string(player);
    cfg.server.name = "host";
    Session *s = new Session(t, w, cfg);
    s->add_system<ChatSystem>();
    s->add_system<FileTransferSystem>();
    LobbySystem *lobby = s->add_system<LobbySystem>();
    lobby->set_launcher(l);
    lobby->set_in_battle_program(battle_program);
    s->start(g_now);
    return s;
}

// A player picking his side in a skirmish: the wish goes to the host and into the roster; the host turns its battle round
// when the wish asks for it, and a versus player's copy, turned again on his side, is the side he asked for.
static void test_lobby_sides()
{
    printf("lobby: a player picks his side in a skirmish\n");
    const u32 G = kSideGermans, S = kSideSoviets;
    // the battle set up as Germans (user) against Soviets
    CHECK(!turn_for_side(false, G, S, 0) && !turn_for_side(false, G, S, G) && turn_for_side(false, G, S, S));   // together
    CHECK(!turn_for_side(true, G, S, S) && turn_for_side(true, G, S, G));                                      // versus
    CHECK(!turn_for_side(true, G, S, 0x1234) && !turn_for_side(true, G, G, G) && !turn_for_side(true, 0, S, G));
    CHECK(parse_side(" Soviets") == S && parse_side("GERMANS") == G && parse_side("ussr") == S && parse_side("") == 0 && parse_side("x") == 0);
    CHECK(std::string(side_title(0)) == "As set up" && std::string(side_word(G)) == "germans");

    // turned on the host, turned again by a versus player: the host plays the Soviets, the player the Germans he asked for
    std::vector<u8> desc = make_battle_file({ { 0x20, { G, kTagUser } }, { 0x40, { S, kTagEnemy } } },
                                            { "i_techn:tec_00000020", "i_human:hum_00000041" });
    std::vector<u8> host_copy = desc, player_copy;
    CHECK(BattleFile::mirror(host_copy));
    player_copy = host_copy;
    CHECK(BattleFile::mirror(player_copy));
    BattleFile hb, pb;
    CHECK(hb.parse(host_copy) && hb.user_side == S && pb.parse(player_copy) && pb.user_side == G && player_copy == desc);

    g_now = 0;
    Net net;
    LinkConditions lc;
    lc.latency = 0.04;
    lc.loss = 0.05;
    MockWorld hw(true), w1(false);
    RecordLauncher l1;
    std::unique_ptr<Session> host(lobby_session(net.make(1, lc), &hw, Role::Host, 0, nullptr, false));
    std::unique_ptr<Session> c1(lobby_session(net.make(2, lc), &w1, Role::Client, 611, &l1, false));
    auto run_both = [&](double seconds) {
        for (double t = 0; t < seconds; t += 1.0 / 60) {
            g_now += 1.0 / 60;
            host->update(g_now);
            c1->update(g_now);
        }
    };
    LobbySystem *hl = host->system<LobbySystem>(), *ll = c1->system<LobbySystem>();
    ll->set_side(*c1, G);                                   // (before connecting: sent once connected)
    run_both(2);
    int slot = c1->local_slot();
    CHECK(hl->side_wish() == G && hl->side_asker() == slot && hl->side_wish(slot) == G && host->player_wanted_side(slot) == G);
    bool in_roster = false;
    for (auto &e : c1->system<ChatSystem>()->roster().players) in_roster = in_roster || (e.slot == slot && e.side == G);
    CHECK(in_roster);                                       // every player's lobby shows it by his name
    ll->set_side(*c1, 0x99);                                // not a side: as set up
    run_both(1);
    CHECK(hl->side_wish() == 0 && hl->side_asker() == kNoSlot && host->player_wanted_side(slot) == 0);
    ll->set_side(*c1, S);
    run_both(1);
    CHECK(hl->side_wish() == S);
    c1.reset();                                             // he leaves: his wish goes with him
    for (double t = 0; t < 40; t += 1.0 / 30) { g_now += 1.0 / 30; host->update(g_now); }
    CHECK(hl->side_wish() == 0 && host->player_wanted_side(slot) == 0);
}

static void test_lobby()
{
    printf("lobby: battle files, the battle started in every game, a late joiner, versus\n");
    ExtrasPack ep;
    ep.files.push_back({ "1942_07_Oskol_07_02_g1.damsav2", std::vector<u8>(3000, 7) });
    ep.files.push_back({ "1942_07_Oskol_07_02_g1.damsav2.prev", std::vector<u8>(10, 9) });
    ExtrasPack back;
    CHECK(back.unpack(ep.pack()) && back.files.size() == 2 && back.files[0].bytes == ep.files[0].bytes && back.files[1].name == ep.files[1].name);
    for (const char *bad : { "..\\x.damsav2", "a/b_c.damsav2", "readme.txt", "x.damsav2" }) {
        ExtrasPack b = ep;
        b.files[0].name = bad;
        CHECK(!back.unpack(b.pack()));
    }
    std::vector<u8> cut = ep.pack();
    cut.resize(cut.size() - 1);
    CHECK(!back.unpack(cut));
    std::string cl = "\"C:\\Games\\starter_x64.exe\" root\\programs\\tacgame.progpack, data\\common\\shared\\config\\tacgame_image.cfgpack, "
                     "users\\profiles, cloud, 1942_07:Oskol_07_02, 0, 3";
    CHECK(battle_of_command_line(cl) == "1942_07:Oskol_07_02, 0, 3");
    CHECK(battle_of_command_line("root\\programs\\tacgame.progpack, x.cfgpack") == "*:*, 0, 1");
    CHECK(extras_prefix("1942_07:Oskol_07_02, 0, 3") == "1942_07_Oskol_07_02_" && extras_prefix("*:*, 0, 1").empty());
    CHECK(safe_battle_of("*:*, 0, 1") && !safe_battle_of("a, 0, 1 & del x") && !safe_battle_of("a, 0"));

    // a host in its menu, game 1 in its menu, game 2 started into the battle already (its battle program)
    g_now = 0;
    Net net;
    LinkConditions lc;
    lc.latency = 0.05;
    lc.loss = 0.05;
    MockWorld hw(true), w1(false), w2(false), w3(false);
    RecordLauncher l1, l2, l3;
    std::unique_ptr<Session> host(lobby_session(net.make(1, lc), &hw, Role::Host, 0, nullptr, false));
    std::unique_ptr<Session> c1(lobby_session(net.make(2, lc), &w1, Role::Client, 601, &l1, false));
    std::unique_ptr<Session> c2(lobby_session(net.make(3, lc), &w2, Role::Client, 602, &l2, true));
    std::unique_ptr<Session> c3;
    auto run_all = [&](double seconds) {
        for (double t = 0; t < seconds; t += 1.0 / 60) {
            g_now += 1.0 / 60;
            host->update(g_now);
            c1->update(g_now);
            c2->update(g_now);
            if (c3) c3->update(g_now);
        }
    };
    LobbySystem *hl = host->system<LobbySystem>(), *l1s = c1->system<LobbySystem>();
    hl->set_mode(*host, LobbyMode::Operation);
    hl->set_versus(*host, true);
    hl->set_place(*host, "Oskol, July 1942");
    l1s->set_ready(*c1, true);
    run_all(2);
    CHECK(l1s->state().mode == LobbyMode::Operation && l1s->state().versus && l1s->state().place == "Oskol, July 1942");
    CHECK(c1->authority().versus);                          // the session's sides follow the lobby
    CHECK(hl->ready(c1->local_slot()) && !hl->ready(c2->local_slot()));
    CHECK(c2->system<LobbySystem>()->ready(c1->local_slot()));

    std::vector<u8> desc = make_battle_file({ { 0x20, { kSideGermans, kTagUser } }, { 0x40, { kSideSoviets, kTagEnemy } } },
                                            { "i_techn:tec_00000020", "i_human:hum_00000041" });
    hl->start_battle(*host, desc, ep, "1942_07:Oskol_07_02, 0, 3");
    std::vector<int> waiting = hl->waiting_for();
    CHECK(waiting.size() == 1 && waiting[0] == c1->local_slot());       // game 2 runs the battle already
    double start = g_now;
    int seen_progress = -1;
    for (int i = 0; i < 100 && !hl->waiting_for().empty(); i++) {
        run_all(0.1);
        int p = l1s->receiving(*c1);
        if (p > 0 && p < 100) seen_progress = p;
    }
    run_all(1);
    CHECK(hl->waiting_for().empty() && hl->refused() == 0);
    CHECK(l1.calls == 1 && l1s->launched() && l2.calls == 0);
    BattleFile bf;
    CHECK(bf.parse(l1.last.desc) && bf.user_side == kSideSoviets);       // versus: game 1's copy is turned round
    CHECK(l1.last.extras.files.size() == 2 && l1.last.extras.files[0].bytes == ep.files[0].bytes);
    CHECK(l1.last.battle_of == "1942_07:Oskol_07_02, 0, 3" && l1.last.versus && l1.last.epoch == 1);
    CHECK(hl->state().in_battle && hl->state().ready == 0);              // ready marks are for the next battle
    printf("  game 1 had the battle and its ground (%zu KB) %.1f s after the host started it; game 2 (in the battle already) was sent nothing\n",
           (desc.size() + ep.total()) / 1024, g_now - start);

    // a player whose game is in the menu joins while the battle runs: he gets it
    c3.reset(lobby_session(net.make(4, lc), &w3, Role::Client, 603, &l3, false));
    run_all(4);
    CHECK(l3.calls == 1 && l3.last.epoch == 1 && l3.last.desc.size() == desc.size());

    // a joining game cannot set the lobby: its lobby message is ignored by the host
    LobbyMsg forged;
    forged.mode = LobbyMode::Skirmish;
    forged.versus = false;
    c1->send_msg(kHostSlot, CH_EVENTS, MSG_LOBBY, forged);
    LaunchMsg forged_launch;
    forged_launch.epoch = 9;
    c1->send_msg(kHostSlot, CH_EVENTS, MSG_LAUNCH, forged_launch);
    run_all(1);
    CHECK(hl->state().mode == LobbyMode::Operation && hl->state().versus && hl->state().epoch == 1);
    (void)seen_progress;
}

// ---------------------------------------------------------------- the overlay's logic
struct RecordDraw : IDraw {
    struct T { float x, y, px; std::string s; };
    std::vector<T> texts;
    int rects = 0;
    void rect(float, float, float, float, u32) override { rects++; }
    void text(float x, float y, float px, bool, u32, const std::string &s) override { texts.push_back({ x, y, px, s }); }
    float text_width(float px, bool, const std::string &s) override { return px * 0.5f * s.size(); }
    const T *find(const std::string &s) const
    {
        for (auto &t : texts) if (t.s == s) return &t;
        return nullptr;
    }
    bool has(const std::string &part) const
    {
        for (auto &t : texts) if (t.s.find(part) != std::string::npos) return true;
        return false;
    }
};

struct RecordActions : IUiActions {
    std::vector<std::string> calls;
    void host(LobbyMode m, u16 port, const std::string &pw) override { calls.push_back(std::string("host ") + mode_word(m) + " " + std::to_string(port) + " " + pw); }
    void join(const std::string &a, const std::string &pw) override { calls.push_back("join " + a + " " + pw); }
    void leave() override { calls.push_back("leave"); }
    void set_ready(bool r) override { calls.push_back(r ? "ready" : "not ready"); }
    void set_versus(bool v) override { calls.push_back(v ? "versus" : "together"); }
    void set_mode(LobbyMode m) override { calls.push_back(std::string("mode ") + mode_word(m)); }
    void say(const std::string &t) override { calls.push_back("say " + t); }
    void toggle_truce() override { calls.push_back("truce"); }
    void panel_docked(bool d) override { calls.push_back(d ? "docked" : "shown"); }
    void kick(int s) override { calls.push_back("kick " + std::to_string(s)); }
    void ban(int s) override { calls.push_back("ban " + std::to_string(s)); }
    void set_locked(bool l) override { calls.push_back(l ? "locked 1" : "locked 0"); }
    void steam_invite() override { calls.push_back("invite"); }
    void copy_text(const std::string &s) override { calls.push_back("copy " + s); }
    void report(const std::string &note) override { calls.push_back("report " + note); }
    void report_answer(bool send, bool always) override { calls.push_back(std::string("answer ") + (always ? "always" : send ? "send" : "no")); }
    void choose_battle(LobbyMode m) override { calls.push_back(std::string("choose ") + mode_word(m)); }
    void next_side() override { calls.push_back("side"); }
    void choose_force() override { calls.push_back("force"); }
    void next_skirmish_option(int w) override { calls.push_back("option " + std::to_string(w)); }
    std::string last() const { return calls.empty() ? "" : calls.back(); }
};

struct UiDriver {
    Ui ui;
    UiView v;
    RecordActions act;
    RecordDraw last;
    double now = 100;
    UiInput in;
    void step(UiInput i)
    {
        now += 1.0 / 60;
        ui.frame(i, now, v, act);
        last = RecordDraw();
        ui.render(last, 1920, 1080, v, now);
        in = i;
    }
    void idle() { step(quiet()); }
    UiInput quiet() const { UiInput i = in; i.keys.clear(); i.typed.clear(); i.pasted.clear(); return i; }
    void key(int vk) { UiInput i = quiet(); i.keys = { vk }; step(i); }
    void type(const std::string &s) { UiInput i = quiet(); i.typed = s; step(i); }
    bool click(const std::string &label)
    {
        const RecordDraw::T *t = last.find(label);
        if (!t) return false;
        UiInput i;
        i.mx = t->x + 2;
        i.my = t->y + t->px * 0.5f;
        i.down = true;
        step(i);
        i.down = false;
        step(i);          // released: the click; the render picks the widget
        idle();           // the action runs in the next frame
        return true;
    }
    void click_at(float x, float y)
    {
        UiInput i;
        i.mx = x;
        i.my = y;
        i.down = true;
        step(i);
        i.down = false;
        step(i);
        idle();
    }
};

static void test_overlay_ui()
{
    printf("overlay: menu, host, join (address, Steam friend), lobby, chat, ceasefire, what the game must not see\n");
    UiDriver d;
    d.v.on_main_menu = true;
    d.idle();
    CHECK(d.last.find("MULTIPLAYER") && d.ui.screen() == Ui::None && !d.ui.blocks_input());
    CHECK(d.click("MULTIPLAYER") && d.ui.screen() == Ui::Main && d.ui.blocks_input());
    CHECK(!d.last.find("BACK"));                        // as the game's pages: no BACK in the panel...
    d.click_at(15, 1080 - 15);                          // ...but the icon in the bottom left corner
    CHECK(d.ui.screen() == Ui::None);
    CHECK(d.click("MULTIPLAYER") && d.ui.screen() == Ui::Main);

    // the page as the game's CONTROLS: two sections, HOST GAME open
    CHECK(d.last.find("HOST GAME") && d.last.find("JOIN GAME") && d.last.find("Game type") && !d.last.find("CONNECT"));
    d.type("2a0b0c1");                                  // the port field takes digits only
    CHECK(d.ui.field(Ui::Port) == "2001");
    d.key(0x09);                                        // Tab: to the password
    d.type("s3cret");
    CHECK(d.click("Skirmish") && d.ui.host_mode() == LobbyMode::Mission && d.act.calls.empty());     // a setting, not an action
    CHECK(d.click("Custom mission") && d.ui.host_mode() == LobbyMode::Operation && d.ui.host_versus());  // (an operation: versus)
    CHECK(d.click("Versus") && !d.ui.host_versus());
    CHECK(d.click("Operation") && d.ui.host_mode() == LobbyMode::Skirmish && !d.ui.host_versus());
    CHECK(d.click("Together (co-op)") && d.ui.host_versus());
    CHECK(d.click("START HOSTING") && d.act.calls.size() == 2 && d.act.calls[0] == "host skirmish 2001 s3cret" &&
          d.act.last() == "versus" && d.ui.screen() == Ui::Lobby);
    d.act.calls.clear();

    d.v.role = UiView::Host;
    d.v.connected = true;
    d.v.players = { { "host", "host, Germans", true, true, false, -1 }, { "anna", "Soviets", false, true, true, 80 } };
    d.idle();
    CHECK(d.last.find("MULTIPLAYER LOBBY - Skirmish") && d.last.find("anna") && d.last.find("READY"));
    d.v.side_note = "anna asks to play Soviets: everyone plays it";
    d.idle();
    CHECK(d.last.has("anna asks to play Soviets") && !d.last.find("You play"));       // the host sees it; no choice of his own
    d.v.side_note.clear();
    d.v.sk_side = "As on the screen";                  // the host's skirmish options
    d.v.sk_size = "3 of 4";
    d.v.sk_hour = "06:00";
    d.idle();
    CHECK(d.last.find("Your side") && d.click("3 of 4") && d.act.last() == "option 1");
    CHECK(d.click("06:00") && d.act.last() == "option 2" && d.click("As on the screen") && d.act.last() == "option 0");
    d.v.sk_side.clear();
    d.v.sk_size.clear();
    d.v.sk_hour.clear();
    d.idle();
    CHECK(!d.last.find("Battle size"));
    {   // a host who leaves his versus lobby and hosts again hosts versus again
        UiDriver h;
        h.v.role = UiView::Host;
        h.v.connected = h.v.versus = true;
        h.idle();
        CHECK(h.ui.host_versus());
        h.v.versus = false;                             // changed in the lobby
        h.idle();
        CHECK(!h.ui.host_versus());
        h.v.versus = true;
        h.idle();
        h.v.role = UiView::None;                        // left
        h.v.connected = h.v.versus = false;
        h.idle();
        CHECK(h.ui.host_versus());
    }
    {   // the player's lobby: his side, clicked through
        UiDriver p;
        p.v.role = UiView::Client;
        p.v.connected = true;
        p.v.players = { { "host", "host", false, true, false, 40 }, { "anna", "you", true, true, false, -1 } };
        p.v.my_side = "As set up";
        p.v.side_note = "the side the host's battle gives you";
        p.key(0x78);
        CHECK(p.ui.screen() == Ui::Lobby && p.last.find("You play") && p.last.has("the host's battle gives you"));
        CHECK(p.click("As set up") && p.act.last() == "side");
        p.v.my_side.clear();                                // not a skirmish: no choice
        p.v.side_note.clear();
        p.idle();
        CHECK(!p.last.find("You play"));
    }
    CHECK(d.click("Together (co-op)") && d.act.last() == "versus");
    CHECK(d.click("Skirmish") && d.act.last() == "mode mission");
    CHECK(d.click("SET UP THE BATTLE") && d.ui.screen() == Ui::None);
    CHECK(d.ui.blocks_input());                         // the closing click does not reach the game...
    for (int i = 0; i < 20; i++) d.idle();
    CHECK(!d.ui.blocks_input());                        // ...and then the game has its input back
    CHECK(d.last.find("anna  [Soviets]"));              // the player panel
    d.key(0x7a);                                        // F11
    CHECK(d.act.last() == "docked" && !d.last.find("anna  [Soviets]"));
    d.key(0x78);                                        // F9: the lobby again
    CHECK(d.ui.screen() == Ui::Lobby && d.click("LEAVE") && d.act.last() == "leave" && d.ui.screen() == Ui::Main);


    // joining: by address (pasted), and a Steam friend
    d.v.role = UiView::None;
    d.key(0x1b);                                        // Esc closes the page, F9 opens it again
    CHECK(d.ui.screen() == Ui::None);
    d.key(0x78);
    CHECK(d.ui.screen() == Ui::Main);
    d.v.steam = true;
    d.v.steam_hosts = { { 76561198000000077ull, "Boris", "operation" } };
    CHECK(d.click("JOIN GAME") && d.ui.screen() == Ui::Join && d.last.find("CONNECT") && !d.last.find("START HOSTING"));
    UiInput paste = d.quiet();
    paste.pasted = "10.0.0.5:2001 ";
    d.step(paste);
    CHECK(d.ui.field(Ui::Address) == "10.0.0.5:2001");
    d.key(0x0d);                                        // Enter: connect
    CHECK(d.act.last() == "join 10.0.0.5:2001 s3cret" && d.ui.screen() == Ui::Lobby);
    for (int i = 0; i < 40; i++) d.idle();             // no session came up (role None): back to the menu, with the reason
    CHECK(d.ui.screen() == Ui::Main);
    CHECK(d.click("JOIN GAME") && d.last.find("Boris") && d.last.find("hosts an operation"));
    CHECK(d.click("JOIN") && d.act.last() == "join steam:76561198000000077 s3cret");

    // the battle program: chat with Enter, the ceasefire button under the ESC menu
    UiDriver b;
    b.v.battle_program = true;
    b.v.role = UiView::Client;
    b.v.connected = true;
    b.v.players = { { "host", "host", false, true, false, 40 }, { "me", "you", true, true, false, -1 } };
    b.idle();
    b.key(0x78);
    CHECK(b.ui.screen() == Ui::None);                   // no lobby in a battle
    b.key(0x0d);
    CHECK(b.ui.chat_open() && b.ui.blocks_input());
    b.type("hello all");
    b.key(0x0d);
    CHECK(b.act.last() == "say hello all" && !b.ui.chat_open());
    b.v.chat = { { "me", "hello all", b.now } };
    b.idle();
    CHECK(b.last.find("me: hello all"));
    b.now += 20;
    b.idle();
    CHECK(!b.last.find("me: hello all"));               // old lines fade after 15 s
    // a player on a Cyrillic keyboard (the reports' "chat doesn't work for players": up to 0.5.1 only ASCII was taken)
    const std::string privet = "\xd0\xbf\xd1\x80\xd0\xb8\xd0\xb2\xd0\xb5\xd1\x82";     // "privet" in Cyrillic, UTF-8
    b.key(0x0d);
    b.type(privet + "!");
    b.key(0x08);                                         // Backspace: the "!"
    b.key(0x08);                                         // and a whole letter (two bytes), never half of one
    b.key(0x0d);
    CHECK(b.act.last() == "say " + privet.substr(0, privet.size() - 2));
    b.now += 1;                                          // (Enter just after a line was sent does not open it again)
    b.key(0x0d);
    b.type(std::string("\xd1", 1) + "ok");               // a broken sequence is dropped, the rest kept
    b.key(0x0d);
    CHECK(b.act.last() == "say ok");
    // the menus (the skirmish screen, the operation's map), the lobby closed: Enter opens the chat line there too, and the
    // other players' lines are shown over the game (up to 0.5.1 only in a battle - "the chats are not visible")
    UiDriver mc;
    mc.v.role = UiView::Client;
    mc.v.connected = true;
    mc.v.players = { { "host", "host", false, true, false, 40 }, { "me", "you", true, true, false, -1 } };
    mc.idle();
    CHECK(mc.ui.screen() == Ui::None);
    mc.v.chat = { { "host", "pick the Soviets", mc.now } };
    mc.idle();
    CHECK(mc.last.find("host: pick the Soviets") && mc.last.has("Enter: chat"));
    mc.key(0x0d);
    CHECK(mc.ui.chat_open() && mc.ui.blocks_input());
    mc.type("ok");
    mc.key(0x0d);
    CHECK(mc.act.last() == "say ok" && !mc.ui.chat_open());
    mc.v.connected = false;
    mc.now += 1;
    mc.key(0x0d);
    CHECK(!mc.ui.chat_open());                           // no session: no chat line
    UiDriver m;                                          // addresses stay ASCII
    m.key(0x78);
    CHECK(m.click("JOIN GAME"));
    m.type(privet + "10.0.0.9");
    CHECK(m.ui.field(Ui::Address) == "10.0.0.9");
    // the helpers: never half a character
    CHECK(utf8_cut(privet, 5) == privet.substr(0, 4) && utf8_cut(privet, 4) == privet.substr(0, 4) && utf8_cut("abc", 9) == "abc");
    const wchar_t wide[] = { 0x43f, L'a', 0xd83d, 0xde00, 0xd83d, 0x0007 };    // a letter, a, an emoji, half a pair, a bell
    CHECK(utf8_from_wide(wide, 6) == "\xd0\xbf" "a" "\xf0\x9f\x98\x80");
    b.v.esc_menu_open = true;
    b.v.truce = 1;
    b.idle();
    const RecordDraw::T *cf = b.last.find("CEASEFIRE");
    CHECK(cf != nullptr);
    if (cf) {
        UiInput over;
        over.mx = cf->x + 2;
        over.my = cf->y + 5;
        b.step(over);
        b.step(over);
        CHECK(b.ui.blocks_clicks() && !b.ui.blocks_input());     // the mouse is on the button: the click is ours
    }
    CHECK(b.click("CEASEFIRE") && b.act.last() == "truce");
    b.v.truce = 4;
    b.idle();
    CHECK(b.last.find("CEASEFIRE AGREED"));
}
