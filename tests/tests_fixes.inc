// Regression tests for the review's findings (included by tests.cpp after tests_ops.inc).

static void test_review_fixes()
{
    printf("review fixes: host restarts, files before their message, the same copy again, what a player may send\n");
    CHECK(safe_battle_of("1942_07:Oskol_07_02, 0, 3") && safe_battle_of("*:*, 0, 1") && safe_battle_of("a:b, 12, 4"));
    CHECK(!safe_battle_of("..:x, 0, 1") && !safe_battle_of("a b:c, 0, 1") && !safe_battle_of("*:x, 0, 1") && !safe_battle_of("a:b, 0, 1x"));
    CHECK(!safe_battle_of("a:.., 0, 1") && !safe_battle_of(":b, 0, 1") && !safe_battle_of("a:b, , 1"));

    // 1. The host's program ends (it starts its battle, or reloads the operation) and the next one hosts again: the
    //    joining game comes back to it by itself (it used to stop for good after the host's goodbye).
    g_now = 0;
    {
        Net net;
        LinkConditions lc;
        lc.latency = 0.03;
        MockWorld hw(true), cw(false);
        RecordLauncher l;
        ITransport *ht = net.make(1, lc);           // (one transport across the restart: the address stays the host's)
        std::unique_ptr<Session> host(lobby_session(ht, &hw, Role::Host, 0, nullptr, false));
        std::unique_ptr<Session> cl(lobby_session(net.make(2, lc), &cw, Role::Client, 801, &l, false));
        auto run = [&](double seconds) {
            for (double t = 0; t < seconds; t += 1.0 / 60) {
                g_now += 1.0 / 60;
                if (host) host->update(g_now);
                else { Address a; u8 b[2048]; while (ht->receive(a, b, sizeof b) >= 0) {} }     // the port, with no program on it
                cl->update(g_now);
            }
        };
        run(2);
        CHECK(cl->connected());
        host->stop();
        host.reset();
        run(1);
        CHECK(!cl->connected());
        double since = 0;
        bool closed = false;
        CHECK(cl->lost(since, closed) && closed && since > 1.5);            // (it knows the host closed it: no drop of the line)
        host.reset(lobby_session(ht, &hw, Role::Host, 0, nullptr, true));
        run(5);
        CHECK(cl->connected());

        // 2. A battle's file complete before its launch message (they travel on different channels): kept for it.
        std::vector<u8> desc = make_battle_file({ { 0x20, { kSideGermans, kTagUser } } }, { "i_techn:tec_00000020" });
        int slot = host->remote_slots().empty() ? -1 : host->remote_slots().front();
        CHECK(slot >= 0);
        if (slot >= 0) {
            host->system<FileTransferSystem>()->send_file(*host, slot, 0x01000005, "tacgame_image.cfgpack", desc);
            run(1);
            LaunchMsg lm;
            lm.epoch = 5;
            lm.desc_id = 0x01000005;
            lm.battle_of = "*:*, 0, 1";
            host->send_msg(slot, CH_EVENTS, MSG_LAUNCH, lm);
            run(1.5);
            CHECK(l.calls == 1 && l.last.desc == desc);

            // 3. What one player may have on the way at once: no more than the limit, whatever he announces.
            for (u32 i = 0; i < 3; i++) {
                FileBeginMsg b;
                b.id = 0x7000 + i;
                b.name = "big";
                b.size = 100u << 20;
                cl->send_msg(kHostSlot, CH_BULK, MSG_FILE_BEGIN, b);
            }
            run(0.5);
            auto *ft = host->system<FileTransferSystem>();
            int me = cl->local_slot();
            CHECK(ft->receiving(me, 0x7000) && ft->receiving(me, 0x7001) && !ft->receiving(me, 0x7002));
        }
    }

    // 3b. The host's program ends while a battle is still on its way to a player, and the next one starts another (counted
    //     from 1 again): he gets that one.
    g_now = 0;
    {
        Net net;
        LinkConditions lc;
        lc.latency = 0.03;
        MockWorld hw(true), cw(false);
        RecordLauncher l;
        ITransport *ht = net.make(1, lc);
        std::unique_ptr<Session> host(lobby_session(ht, &hw, Role::Host, 0, nullptr, false));
        std::unique_ptr<Session> cl(lobby_session(net.make(2, lc), &cw, Role::Client, 803, &l, false));
        auto run = [&](double seconds) {
            for (double t = 0; t < seconds; t += 1.0 / 60) {
                g_now += 1.0 / 60;
                if (host) host->update(g_now);
                else { Address a; u8 b[2048]; while (ht->receive(a, b, sizeof b) >= 0) {} }
                cl->update(g_now);
            }
        };
        run(2);
        std::vector<u8> desc = make_battle_file({ { 0x20, { kSideGermans, kTagUser } } }, { "i_techn:tec_00000020" });
        ExtrasPack big;                                 // (4 MB that do not pack: seconds on the line)
        big.files.push_back({ "1942_07_Oskol_07_02_g1.damsav2", std::vector<u8>(4u << 20) });
        u32 rng = 17;
        for (u8 &b : big.files[0].bytes) { rng = rng * 1664525u + 1013904223u; b = (u8)(rng >> 24); }
        host->system<LobbySystem>()->start_battle(*host, desc, big, "1942_07:Oskol_07_02, 0, 3");
        host->system<LobbySystem>()->start_battle(*host, desc, big, "1942_07:Oskol_07_02, 0, 3");
        run(0.5);
        CHECK(l.calls == 0 && cl->system<LobbySystem>()->receiving(*cl) >= 0);
        host->stop();
        host.reset();
        run(1);
        host.reset(lobby_session(ht, &hw, Role::Host, 0, nullptr, true));
        host->system<LobbySystem>()->start_battle(*host, desc, ExtrasPack(), "*:*, 0, 1");
        run(20);
        CHECK(l.calls == 1 && l.last.epoch == 1 && l.last.desc == desc && l.last.extras.files.empty());
    }

    // 4. The host moves while the other player loads his copy, and the copy is offered again meanwhile: the same copy
    //    goes again, so the merge does not take the host's move back.
    g_now = 0;
    {
        Net net;
        LinkConditions lc;
        lc.latency = 0.03;
        MockWorld hw(true), cw(false);
        std::unique_ptr<Session> host(ops_session(net.make(1, lc), &hw, Role::Host, 0));
        std::unique_ptr<Session> cl(ops_session(net.make(2, lc), &cw, Role::Client, 702));
        FakeOpAccess ha, ca;
        OperationSystem *ho = host->system<OperationSystem>(), *co = cl->system<OperationSystem>();
        ha.sys = ho;
        ca.sys = co;
        ha.current = sample_operation(1);
        ca.map = false;
        ho->set_access(&ha);
        co->set_access(&ca);
        auto run = [&](double seconds) {
            for (double t = 0; t < seconds; t += 1.0 / 60) {
                g_now += 1.0 / 60;
                host->update(g_now);
                cl->update(g_now);
            }
        };
        host->system<LobbySystem>()->set_mode(*host, LobbyMode::Operation);
        run(7);
        CHECK(ca.reloads.size() == 1);
        if (ca.reloads.size() != 1) return;
        op_set(ha.current, "bg_g1", "px", 9);           // the host moves while the copy loads
        run(32);                                        // a slow load: offered again after 30 s
        CHECK(ho->stats().offers == 1);                 // (the same copy, not a new one)
        co->resume(ca.reloads[0].carry);
        ca.current = ca.reloads[0].bytes;
        ca.map = true;
        run(1);
        op_set(ca.current, "bg_s1", "px", 12);
        op_add_orders(ca.current, 1);
        co->next_turn_pressed();
        ho->next_turn_pressed();
        run(2);
        CHECK(ha.reloads.size() == 1);
        if (ha.reloads.size() == 1) {
            CHECK(op_get(ha.reloads[0].bytes, "bg_g1", "px") == 9 && op_get(ha.reloads[0].bytes, "bg_s1", "px") == 12);
            CHECK(opsave::rows_of(ha.reloads[0].bytes, "user_orders") == 2);
        }
    }
}

// From MiusPlayer's unreleased fix after 2.8.7: as versus deployment ends the host's game places the joining player's
// units as the computer would. The host puts them back where his game had them, for the first seconds only.
static void test_keep_deployment()
{
    printf("transforms: versus deployment - the joining player's units stay where he placed them when deployment ends\n");
    g_now = 0;
    Net net;
    LinkConditions lc;
    lc.latency = 0.04;
    Game host = make_game(net, 1, Role::Host, lc, 90, 0, true);
    Game c1 = make_game(net, 2, Role::Client, lc, 90, 971, true);
    EntityKey tank = make_key(ENTITY_VEHICLE, 43), german = make_key(ENTITY_VEHICLE, 1);
    host.world->held = { tank, german };
    host.session->set_phase(Phase::Deployment);
    std::vector<Game *> all = { &host, &c1 };
    run(all, 2);
    Transform placed;
    placed.pos = { 300, 2, 120 };
    c1.world->units[tank] = placed;                 // the joining player places his tank
    run(all, 3);
    CHECK((host.world->units[tank].pos - placed.pos).length() < 0.01f);
    Transform ai;
    ai.pos = { 310, 2, 140 };
    host.world->units[tank] = ai;                   // the host's game places it as the computer would
    Transform mine = host.world->units[german];
    host.session->set_phase(Phase::InitialOrders);
    run(all, 1);
    auto *ts = host.session->system<TransformSystem>();
    CHECK((host.world->units[tank].pos - placed.pos).length() < 0.01f && ts->deploy_put_back() >= 1);
    CHECK((host.world->units[german].pos - mine.pos).length() < 0.01f);       // the host's own: untouched
    run(all, 8);
    host.world->units[tank] = ai;                   // after the first seconds the host's game decides again
    run(all, 1);
    CHECK((host.world->units[tank].pos - ai.pos).length() < 0.01f);
    CHECK((c1.world->units[tank].pos - ai.pos).length() < 0.5f);             // and the joining game follows it
}