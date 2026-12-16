// A joining player's own squads in a skirmish (included by tests.cpp after tests_setup.inc): sim/force.h and
// sim/systems/force_system.h. The engine's side (the hook, the screen) runs only in the game.

static Force test_force(u32 side, u32 enemy, u32 size)
{
    Force f;
    f.battle = { side, enemy, 2, 1, size };
    f.cost = 3310;
    f.picks = { { 0, "ger_pzgren_43", "", 1 }, { 5, "ger_pak_squad", "pak40_early", 2 }, { 30, "ger_spotter", "nbw42", 0 } };
    return f;
}

static void test_force_table()
{
    printf("own squads: the game's table, what fits a battle, the profile's setup\n");
    CHECK(force_slots(0) == 6 && force_slots(1) == 10 && force_slots(2) == 14 && force_slots(3) == 18 && force_slots(9) == 18);
    Force f = test_force(kSideGermans, kSideSoviets, 0);
    std::vector<u8> t(kForceTable, 0xcd);                                // (what the computer had drawn: all of it goes)
    write_force(t.data(), f.picks);
    CHECK(read_force(t.data(), 0) == f.picks);
    CHECK(t[0] == 13 && t[1] == 0 && !memcmp(&t[2], "ger_pzgren_43", 14) && t[0x40] == 0 && t[0x80] == 1);
    CHECK(t[kForceEntry] == 0 && t[kForceEntry + 0x80] == 1);            // an empty entry: as the game leaves one
    CHECK(t[5 * kForceEntry + 0x40] == 11 && t[5 * kForceEntry + 0x80] == 2);
    // a squad beyond the size's slots does not count; the supports always do
    f.picks.push_back({ 9, "ger_hq", "", 1 });
    write_force(t.data(), f.picks);
    CHECK(read_force(t.data(), 0).size() == 3 && read_force(t.data(), 1).size() == 4);
    // nonsense in the table: a length past the name, control characters, an experience that does not exist
    t[0] = 0xff;
    t[5 * kForceEntry + 0x80] = 77;
    std::vector<ForcePick> odd = read_force(t.data(), 0);
    CHECK(odd.size() == 2 && odd[0].slot == 5 && odd[0].level == 1);
    t[5 * kForceEntry + 3] = 1;
    CHECK(read_force(t.data(), 0).size() == 1);
    // picks from a message that do not belong there write nothing outside the table
    std::vector<u8> guard(kForceTable + 64, 0xee);
    write_force(guard.data(), { { 32, "x", "", 1 }, { 4000, "x", "", 1 }, { 31, std::string(200, 'a'), std::string(200, 'b'), 9 } });
    CHECK(std::all_of(guard.begin() + kForceTable, guard.end(), [](u8 b) { return b == 0xee; }));
    CHECK(read_force(guard.data(), 0).size() == 1 && read_force(guard.data(), 0)[0].squad.size() == kForceName);

    std::string why;
    f = test_force(kSideGermans, kSideSoviets, 0);
    CHECK(force_fits(f, f.battle, why));
    ForceBattle b = f.battle;
    b.size = 3;
    CHECK(force_fits(f, b, why) && why.empty());                         // a bigger battle: still good
    b = f.battle;
    std::swap(b.side, b.enemy);
    CHECK(!force_fits(f, b, why) && why.find("sides") != std::string::npos);
    b = f.battle;
    b.season = 3;
    CHECK(force_fits(f, b, why) && why.find("date") != std::string::npos);      // another date: kept, and said
    f.picks.push_back({ 9, "ger_hq", "", 1 });
    CHECK(force_fits(f, f.battle, why) && why.find("6 squads") != std::string::npos && picks_for(f, 0).size() == 3 && picks_for(f, 1).size() == 4);
    CHECK(force_fits(f, b, why) && why.find("6 squads") != std::string::npos && why.find("date") != std::string::npos && why.size() <= 80);
    Force beyond = f;
    beyond.picks = { { 9, "ger_hq", "", 1 } };
    CHECK(!force_fits(beyond, f.battle, why) && why.find("6 squads") != std::string::npos);      // none of them has room
    f.picks.back().slot = 5;
    CHECK(!force_fits(f, f.battle, why));                                // two squads in one place
    f.picks.clear();
    CHECK(!force_fits(f, f.battle, why));
    CHECK(force_label(test_force(1, 2, 0)) == "3 squads, 3310 points");
}

static void test_force_network()
{
    printf("own squads: to the host and back, the host's changes, a player who leaves and one without\n");
    Net net;
    LinkConditions lc;
    lc.latency = 0.05;
    lc.loss = 0.1;
    MockWorld hw(true), w1(false), w2(false);
    auto make = [&](u64 id, MockWorld *w, Role role, u64 player) {
        SessionConfig cfg;
        cfg.role = role;
        cfg.host_address = Address::loopback(1);
        cfg.client.player_id = player;
        cfg.client.name = "p" + std::to_string(player);
        cfg.server.resume_grace = 1;
        std::unique_ptr<Session> s(new Session(net.make(id, lc), w, cfg));
        s->add_system<ForceSystem>();
        s->start(g_now);
        return s;
    };
    auto host = make(1, &hw, Role::Host, 0), c1 = make(2, &w1, Role::Client, 71), c2 = make(3, &w2, Role::Client, 72);
    auto turn = [&](double seconds) {
        for (double t = 0; t < seconds; t += 1.0 / 60) {
            g_now += 1.0 / 60;
            for (Session *s : { host.get(), c1.get(), c2.get() }) if (s) s->update(g_now);
        }
    };
    auto *h = host->system<ForceSystem>();
    auto *f1 = c1->system<ForceSystem>(), *f2 = c2->system<ForceSystem>();
    turn(2);
    CHECK(c1->connected() && c2->connected() && !f1->host_says().open && !h->chosen());

    Force mine = test_force(kSideGermans, kSideSoviets, 1);
    h->set_battle(true, mine.battle);
    turn(1);
    CHECK(f1->host_says().open && f1->host_says().battle == mine.battle && f1->host_says().taken == 0 && f1->host_says().why.empty());
    f1->offer(mine);
    turn(1);
    int slot = kNoSlot;
    const Force *got = h->chosen(&slot);
    CHECK(got && got->picks == mine.picks && got->cost == 3310 && host->player_name(slot) == "p71");
    CHECK(f1->host_says().taken == 3 && f2->host_says().taken == 0);

    // the host takes the other side: the squads are not used, and their player reads why; back again, they are
    ForceBattle turned = mine.battle;
    std::swap(turned.side, turned.enemy);
    h->set_battle(true, turned);
    turn(1);
    CHECK(!h->chosen() && f1->host_says().taken == 0 && f1->host_says().why.find("sides") != std::string::npos);
    h->set_battle(true, mine.battle);
    turn(1);
    CHECK(h->chosen() && f1->host_says().taken == 3 && f1->host_says().why.empty());
    // the host changes the date and the size after they were picked: they stay, and their player reads what stays out
    ForceBattle later = mine.battle;
    later.season = 3;
    h->set_battle(true, later);
    turn(1);
    CHECK(h->chosen() && f1->host_says().taken == 3 && f1->host_says().why.find("date") != std::string::npos);
    Force many = mine;
    many.picks.push_back({ 9, "ger_hq", "", 1 });
    f1->offer(many);
    later.size = 0;
    h->set_battle(true, later);
    turn(1);
    CHECK(h->chosen() && f1->host_says().taken == 3 && f1->host_says().why.find("6 squads") != std::string::npos);
    h->set_battle(false, mine.battle);                                   // together, or an operation
    turn(1);
    CHECK(!h->chosen() && !f1->host_says().open);

    // the host's program after a battle knows nothing: the player's game offers them again as it connects
    h->set_battle(true, mine.battle);
    c1.reset();
    turn(40);
    CHECK(!h->chosen());                                                 // (he is gone, and his squads with him)
    c1 = make(4, &w1, Role::Client, 73);
    c1->system<ForceSystem>()->offer(mine);
    turn(3);
    CHECK(h->chosen() && c1->system<ForceSystem>()->host_says().taken == 3);

    // a player cannot set the battle, and the host's word comes only from the host
    ForceBattleMsg forged;
    forged.open = true;
    c2->send_msg(kHostSlot, CH_EVENTS, MSG_FORCE_BATTLE, forged);
    turn(1);
    CHECK(h->battle() == mine.battle && h->chosen());
}

static void test_force_lobby()
{
    printf("own squads: the lobby's row\n");
    UiDriver p;
    p.v.role = UiView::Client;
    p.v.connected = true;
    p.v.versus = true;
    p.ui.open(p.v);
    p.idle();
    CHECK(!p.last.has("The game picks them at random"));
    p.v.force_line = "The game picks them at random";
    p.v.force_note = "The host's battle is not set up yet";
    p.idle();
    CHECK(p.last.has("The game picks them at random") && !p.last.has("CHOOSE"));
    p.v.can_pick = true;
    p.idle();
    CHECK(p.click("CHOOSE") && p.act.last() == "force" && p.ui.screen() == Ui::None);      // his Skirmish screen is free
    p.v.setup_banner = "Picking your squads";
    p.v.setup_wait = "Pick your squads for the host's battle, then press Start here";
    p.idle();
    CHECK(p.last.has("then press Start here") && p.click("LOBBY") && p.ui.screen() == Ui::Lobby);
    UiDriver h;
    h.v.role = UiView::Host;
    h.v.connected = true;
    h.v.force_note = "anna picked 3 squads, 3310 points";
    h.ui.open(h.v);
    h.idle();
    CHECK(h.last.has("anna picked 3 squads") && !h.last.has("CHOOSE"));
}
