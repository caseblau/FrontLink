// Soak: ten minutes of battle with players coming and going (leaving, dropping without a word, coming back as
// themselves, new ones joining late) over a line whose conditions change every 15 s. Nothing may pile up (queues,
// memory), and once the line is quiet every game present has every unit where the host has it.
#include <psapi.h>

static size_t soak_memory()
{
    PROCESS_MEMORY_COUNTERS pmc = {};
    pmc.cb = sizeof pmc;
    return GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof pmc) ? pmc.WorkingSetSize : 0;
}

static void test_soak()
{
    const int kUnits = 80;
    const double kMinutes = 10;
    printf("soak: %.0f minutes of battle, players leaving, dropping, coming back and joining late, the line changing\n", kMinutes);
    DWORD wall0 = GetTickCount();
    g_now = 0;
    Net net;
    u32 rng = 4242;
    auto rnd = [&](u32 n) { rng = rng * 1664525u + 1013904223u; return (rng >> 8) % n; };
    LinkConditions lc;
    lc.latency = 0.05;
    Game host = make_game(net, 1, Role::Host, lc, kUnits, 0);
    host.session->set_phase(Phase::Battle);
    struct Player { std::unique_ptr<Game> g; u64 id; ITransport *line; bool cut; };
    std::vector<Player> players;
    u64 next_addr = 2, next_player = 5001;
    int joins = 0, leaves = 0, drops = 0, returns = 0;
    std::vector<u64> gone_ids;                    // players who left or dropped: some come back as themselves
    std::vector<ITransport *> said_goodbye;       // (the test's line delivers only when polled: a real one sends at once)
    auto join = [&](u64 player) {
        Player p;
        p.id = player;
        p.g.reset(new Game(make_game(net, next_addr++, Role::Client, lc, kUnits, player)));
        p.g->world->takes_time = true;            // (as the game: a late player takes the host's battle time over)
        p.line = net.sims.back().get();
        p.cut = false;
        players.push_back(std::move(p));
        joins++;
    };
    join(next_player++);
    join(next_player++);
    size_t mem_half = 0;
    double next_event = 20, next_line = 15;
    const double dt = 1.0 / 30;
    for (double t = 0; t < kMinutes * 60; t += dt) {
        g_now += dt;
        host.session->update(g_now);
        host.session->pre_step(host.world->sim_time());
        host.world->step(dt);
        for (ITransport *l : said_goodbye) {
            Address a;
            u8 b[2048];
            while (l->receive(a, b, sizeof b) > 0) {}
        }
        for (auto &p : players) {
            p.g->session->update(g_now);
            ClockDrive drive;                      // (the game's timer asks every frame)
            p.g->session->system<ClockSystem>()->drive(*p.g->session, p.g->world->sim_time(), drive);
            p.g->session->pre_step(p.g->world->sim_time());
            p.g->world->step(dt);
        }
        if (t >= next_line) {                      // the line changes: calm, laggy, lossy, bursty
            next_line += 15;
            LinkConditions c;
            c.latency = 0.02 + rnd(180) / 1000.0;
            c.jitter = rnd(30) / 1000.0;
            c.loss = rnd(8) / 100.0;
            if (rnd(3) == 0) { c.burst_enter = 0.02; c.burst_leave = 0.3; c.burst_loss = 0.9; }
            for (auto &s : net.sims) s->set_conditions(c);
        }
        if (t >= next_event && t < kMinutes * 60 - 40) {
            next_event += 8 + rnd(10);
            // something that can happen now: with few players someone comes, with many someone goes
            u32 what = players.size() <= 1 ? rnd(2) : players.size() >= 4 ? 2 + rnd(2) : rnd(4);
            if (what == 1 && gone_ids.empty()) what = 0;
            if (what == 0 && players.size() < 4) {                         // someone new, late
                join(next_player++);
            } else if (what == 1 && !gone_ids.empty() && players.size() < 4) {   // someone back, as himself
                u64 id = gone_ids[rnd((u32)gone_ids.size())];
                bool present = false;
                for (auto &p : players) present = present || p.id == id;
                if (!present) {
                    gone_ids.erase(std::find(gone_ids.begin(), gone_ids.end(), id));
                    join(id);
                    returns++;
                }
            } else if (what == 2 && players.size() > 1) {                  // someone leaves (his game stops)
                size_t k = rnd((u32)players.size());
                gone_ids.push_back(players[k].id);
                players[k].g->session->stop();
                said_goodbye.push_back(players[k].line);
                players.erase(players.begin() + k);
                leaves++;
            } else if (what == 3 && players.size() > 1) {                  // someone's line dies: no goodbye
                size_t k = rnd((u32)players.size());
                gone_ids.push_back(players[k].id);
                players.erase(players.begin() + k);   // (his game is gone with it; the host finds out by timing out)
                drops++;
            }
        }
        if (!mem_half && t >= kMinutes * 30) mem_half = soak_memory();
    }
    // the last 40 s were quiet of comings and goings; now quiet on the line too
    u64 lost_before = 0, lost_quiet = 0;
    for (auto &s : net.sims) { s->set_conditions(lc); lost_before += s->dropped(); }
    run([&] { std::vector<Game *> v{ &host }; for (auto &p : players) v.push_back(p.g.get()); return v; }(), 6);
    for (auto &s : net.sims) lost_quiet += s->dropped();
    CHECK(lost_quiet == lost_before);                  // (quiet: nothing is lost any more)
    size_t mem_end = soak_memory();

    int in_sync = 0, connected = 0;
    double worst = 0, apart = 0;
    for (auto &p : players) {
        if (!p.g->session->connected()) continue;
        connected++;
        auto *tr = p.g->session->system<TransformSystem>();
        double shown = tr->shown_time();
        apart = (std::max)(apart, std::fabs(p.g->world->t - host.world->t));
        double w = 0;
        for (auto &u : p.g->world->units) w = (std::max)(w, (double)(u.second.pos - MockWorld::at(u.first, shown).pos).length());
        worst = (std::max)(worst, w);
        in_sync += tr->unit_count() == (size_t)kUnits && w < 1.0;
    }
    size_t backlog = 0;
    for (int slot : host.session->remote_slots())
        if (Connection *c = host.session->connection(slot)) backlog = (std::max)(backlog, c->queued(CH_EVENTS) + c->queued(CH_BULK));
    printf("  %d joins (%d of them coming back), %d left, %d dropped; at the end %d games in the battle, %d with every unit in place"
           " (worst %.2f m), battle clocks at most %.3f s apart\n", joins, returns, leaves, drops, connected, in_sync, worst, apart);
    printf("  battle time %.0f s of %.0f (%u waits for the lost, %.0f s); host's reliable backlog to any player: %zu messages; memory %.1f MB at half time, %.1f MB at the end; %.1f s of real time\n",
           host.world->t, g_now, host.session->system<ClockSystem>()->waits(), host.session->system<ClockSystem>()->waited(), backlog, mem_half / 1048576.0, mem_end / 1048576.0, (GetTickCount() - wall0) / 1000.0);
    CHECK(joins >= 12 && returns >= 3 && leaves >= 3 && drops >= 3);
    CHECK(connected == (int)players.size() && in_sync == connected);
    CHECK(apart < 0.5);
    CHECK(host.session->remote_slots().size() == players.size());
    CHECK(backlog < 64);
    CHECK(mem_end < mem_half + (48u << 20));        // (the second half adds no more than a little)
    CHECK(host.session->system<ClockSystem>()->waits() <= (u32)drops + 2);   // only the dropped are waited for
}
