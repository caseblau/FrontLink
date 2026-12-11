// The lobby as the place the battle is set up from (sim/battle_setup.h): what the host's screens say to the players, the
// game type following the screen, the lobby coming back; CHOOSE THE BATTLE and the banner in the overlay.

static void test_battle_setup()
{
    printf("battle setup: the host's screens in every lobby, the lobby back by itself, CHOOSE THE BATTLE\n");
    MenuState m;
    CHECK(setup_screen(m) == SetupScreen::Unknown && setup_line(m).empty());
    m.game_mode = 0;
    m.screen = 0;
    CHECK(setup_screen(m) == SetupScreen::MainMenu && setup_line(m).empty());
    m.screen = 2;
    CHECK(setup_screen(m) == SetupScreen::Operations && setup_line(m) == "Host is choosing an operation");
    m.screen = 3;
    CHECK(setup_screen(m) == SetupScreen::Missions && setup_line(m) == "Host is choosing a custom mission");
    m.screen = 0x11;
    CHECK(setup_screen(m) == SetupScreen::Skirmish && setup_line(m) == "Host is setting up a skirmish");
    m.own_side = kSideSoviets;
    m.enemy_side = kSideGermans;
    m.size = 3;
    m.hour = 6;
    CHECK(setup_line(m) == "Host is setting up a skirmish: Soviets against Germans, size 4 of 4, 06:00");
    CHECK(setup_line(m).size() <= 80);
    MenuState junk = m;                           // what a moved field would read: not shown
    junk.own_side = 0x12345678;
    junk.size = 77;
    junk.hour = -5;
    CHECK(setup_line(junk) == "Host is setting up a skirmish");
    m.game_mode = 8;
    CHECK(setup_screen(m) == SetupScreen::OperationMap && setup_line(m).find("operation's map") != std::string::npos);
    m.game_mode = 3;
    CHECK(setup_screen(m) == SetupScreen::Other);
    LobbyMode lm;
    CHECK(setup_mode(SetupScreen::Missions, lm) && lm == LobbyMode::Mission);
    CHECK(setup_mode(SetupScreen::OperationMap, lm) && lm == LobbyMode::Operation);
    CHECK(!setup_mode(SetupScreen::MainMenu, lm) && !setup_mode(SetupScreen::Other, lm));
    CHECK(battle_line(kSideGermans, kSideSoviets) == "Battle starting: Germans against Soviets");
    CHECK(battle_line(0, kSideSoviets) == "Battle starting");

    // the host: lobby open on the main menu, then CHOOSE THE BATTLE (a skirmish while the lobby says mission)
    auto at = [](int screen, int mode = 0) { MenuState s; s.screen = screen; s.game_mode = mode; return s; };
    SetupHub hub;
    SetupHub::Out o = hub.update(MenuState(), true, true, LobbyMode::Mission);
    CHECK(!o.open_lobby && !o.set_place && !o.set_mode);           // the menu not found yet: nothing
    o = hub.update(at(0), true, true, LobbyMode::Mission);
    CHECK(!o.open_lobby && !o.set_mode && o.set_place && o.place.empty());
    o = hub.update(at(0), true, true, LobbyMode::Mission);
    CHECK(!o.set_place);                                           // said once
    MenuState sk = at(0x11);
    sk.own_side = kSideGermans;
    sk.enemy_side = kSideSoviets;
    sk.size = 1;
    o = hub.update(sk, true, false, LobbyMode::Mission);
    CHECK(o.set_mode && o.mode == LobbyMode::Skirmish && o.set_place && o.place == "Host is setting up a skirmish: Germans against Soviets, size 2 of 4");
    CHECK(hub.setting_up());
    sk.size = 2;
    o = hub.update(sk, true, false, LobbyMode::Skirmish);
    CHECK(!o.set_mode && o.set_place && o.place.find("size 3 of 4") != std::string::npos);
    o = hub.update(sk, true, false, LobbyMode::Skirmish);
    CHECK(!o.set_place && !o.open_lobby);
    o = hub.update(at(0), true, false, LobbyMode::Skirmish);         // back to the main menu: the lobby comes back
    CHECK(o.open_lobby && o.set_place && o.place.empty() && !hub.setting_up());
    o = hub.update(at(0), true, false, LobbyMode::Skirmish);         // (closed again by the host: it stays closed)
    CHECK(!o.open_lobby);
    o = hub.update(at(2), true, false, LobbyMode::Skirmish);         // the host went to OPERATIONS by himself
    CHECK(o.set_mode && o.mode == LobbyMode::Operation && o.place == "Host is choosing an operation");
    o = hub.update(at(0, 8), true, false, LobbyMode::Operation);     // an operation's map: no lobby over it
    CHECK(!o.open_lobby && !o.set_mode && o.place.find("operation's map") != std::string::npos && !hub.setting_up());
    o = hub.update(at(0), true, false, LobbyMode::Operation);
    CHECK(!o.open_lobby);                                          // (from the map, not from a setup screen)
    o = hub.update(at(0x11), true, false, LobbyMode::Operation);
    hub.battle_starting("Battle starting: Germans against Soviets");
    o = hub.update(at(0x11), true, false, LobbyMode::Skirmish);
    CHECK(o.set_place && o.place == "Battle starting: Germans against Soviets");
    o = hub.update(at(0x11), true, false, LobbyMode::Skirmish);
    CHECK(!o.set_place);
    o = hub.update(at(0), true, false, LobbyMode::Skirmish);
    CHECK(o.place.empty() && o.open_lobby);

    // after a battle: every player's lobby comes back once the game is at its main menu, once
    SetupHub back;
    back.after_battle();
    o = back.update(at(0, 8), false, false, LobbyMode::Operation);  // an operation's map first: not over it
    CHECK(!o.open_lobby && !o.set_place && !o.set_mode);             // (a player says nothing to the lobby)
    o = back.update(at(0), false, false, LobbyMode::Operation);
    CHECK(o.open_lobby);
    o = back.update(at(0), false, false, LobbyMode::Operation);
    CHECK(!o.open_lobby);
    SetupHub open_already;
    open_already.after_battle();
    CHECK(!open_already.update(at(0), false, true, LobbyMode::Skirmish).open_lobby);
    CHECK(!open_already.update(at(0), false, false, LobbyMode::Skirmish).open_lobby);   // (it was up: done)

    // the overlay: CHOOSE THE BATTLE for the lobby's game type, the banner over the game's screen, LOBBY back
    UiDriver d;
    d.v.role = UiView::Host;
    d.v.connected = true;
    d.v.mode = LobbyMode::Mission;
    d.v.players = { { "konid", "host", true, true, false, -1, 0, "0.5.0" } };
    d.ui.open(d.v);
    d.idle();
    CHECK(d.last.has("SET UP THE BATTLE") && !d.last.has("CHOOSE THE BATTLE"));   // a build that cannot open screens
    d.v.can_choose = true;
    d.idle();
    CHECK(d.last.has("CHOOSE THE BATTLE") && d.last.has("Missions screen"));
    CHECK(d.click("CHOOSE THE BATTLE") && d.act.last() == "choose mission" && d.ui.screen() == Ui::None);
    d.v.setup_banner = "Choosing a custom mission for the lobby";
    d.idle();
    CHECK(d.last.has("Choosing a custom mission for the lobby: start the battle here"));
    const RecordDraw::T *b = d.last.find("LOBBY");
    CHECK(b != nullptr);
    if (b) {
        UiInput i;
        i.mx = b->x + 2;
        i.my = b->y + b->px * 0.5f;
        d.step(i);
        CHECK(d.ui.blocks_clicks());                               // the game's screen does not get the banner's clicks
    }
    CHECK(d.click("LOBBY") && d.ui.screen() == Ui::Lobby);
    d.idle();
    CHECK(!d.last.has("start the battle here"));                    // (no banner over the lobby)
    UiDriver p;
    p.v.role = UiView::Client;
    p.v.connected = true;
    p.v.place = "Host is setting up a skirmish: Germans against Soviets, size 2 of 4";
    p.v.setup_banner = "x";                                         // (only ever the host's)
    p.ui.open(p.v);
    p.idle();
    CHECK(p.last.has("Germans against Soviets, size 2 of 4") && !p.last.has("CHOOSE THE BATTLE"));
}