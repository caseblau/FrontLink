// Problem reports (included by tests.cpp): the recorder, cleaning, the report zip, every game's recording gathered at
// the host over a simulated line (a player who sends, one asked, one who declines, an older game that never answers),
// and the overlay's F8 line and question.

static Session *report_session(ITransport *t, IWorld *w, Role role, u64 player, ReportSystem::Share share, const std::string &rec,
                               bool with_reports = true)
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
    if (with_reports) {
        ReportSystem *r = s->add_system<ReportSystem>();
        r->share = share;
        r->version = "0.5.0";
        r->wait = 8;
        r->take_recording = [rec](double, size_t) { return rec; };
        r->utc_now = [] { return std::string("2026-12-11 14:32:05"); };
    }
    s->start(g_now);
    return s;
}

// A game that crashed keeps a dump and its recording; they go to the host of the next game its player joins.
static void test_crash_data()
{
    printf("crash data: a crashed game's dump and recording go to the host of the game its player joins next\n");
    CHECK(is_crash_file(crash_file_id(7)) && !is_report_file(crash_file_id(7)) && !is_crash_file(report_file_id(7)));
    CHECK(crash_file_name("frontlink_crash_tacgame_20261218_152415_17892.dmp", "A Ghost") ==
          "frontlink_crash_from_A_Ghost_tacgame_20261218_152415_17892.dmp");
    CHECK(crash_file_name("frontlink_crash_x.log", "") == "frontlink_crash_from_player_x.log");
    // the name comes from another PC and names a file on this one: nothing but a crash file's passes, and no path
    CHECK(crash_file_name("frontlink_crash_..\\x.dmp", "a").empty() && crash_file_name("frontlink_crash_x.exe", "a").empty());
    CHECK(crash_file_name("..\\frontlink_crash_x.dmp", "a").empty() && crash_file_name("frontlink_crash_.dmp", "a").empty());
    CHECK(crash_file_name("frontlink_crash_x.dmp", "..\\evil") == "frontlink_crash_from____evil_x.dmp");

    struct Disk {                                // a game's out\ folder
        std::map<std::string, std::string> files;
        std::vector<std::string> done;
    };
    auto crashed = [](Session &c, Disk &d) {
        ReportSystem *r = c.system<ReportSystem>();
        r->crash_after = 0.5;
        r->crash_files = [&d] {
            std::vector<std::string> names;
            for (auto &f : d.files) names.push_back(f.first);
            return names;
        };
        r->crash_read = [&d](const std::string &name, std::vector<u8> &data) {
            auto it = d.files.find(name);
            if (it == d.files.end()) return false;
            data.assign(it->second.begin(), it->second.end());
            return true;
        };
        r->crash_done = [&d](const std::string &name) { d.done.push_back(name); };
    };
    // the host and four games that crashed before: p1 sends without asking, p2 is asked and sends, p3 is asked and says
    // no, p4 does not answer
    g_now = 0;
    Net net;
    LinkConditions lc;
    lc.latency = 0.04;
    lc.loss = 0.02;
    MockWorld hw(true), w1(false), w2(false), w3(false), w4(false);
    std::unique_ptr<Session> host(report_session(net.make(1, lc), &hw, Role::Host, 0, ReportSystem::Share::Ask, "h\n"));
    std::unique_ptr<Session> c1(report_session(net.make(2, lc), &w1, Role::Client, 801, ReportSystem::Share::Yes, "a\n"));
    std::unique_ptr<Session> c2(report_session(net.make(3, lc), &w2, Role::Client, 802, ReportSystem::Share::Ask, "b\n"));
    std::unique_ptr<Session> c3(report_session(net.make(4, lc), &w3, Role::Client, 803, ReportSystem::Share::Ask, "c\n"));
    std::unique_ptr<Session> c4(report_session(net.make(5, lc), &w4, Role::Client, 804, ReportSystem::Share::Ask, "d\n"));
    Disk d0, d1, d2, d3, d4;
    std::string dump(60000, 'M');
    for (size_t i = 0; i < dump.size(); i++) dump[i] = (char)(i * 31 + (i >> 8));
    d1.files["frontlink_crash_tacgame_1.dmp"] = dump;
    d1.files["frontlink_crash_tacgame_1.log"] = "    10.000 info  p1's last line, peer 81.2.69.160\n";
    d2.files["frontlink_crash_tacgame_2.dmp"] = "MDMP2";
    d3.files["frontlink_crash_tacgame_3.dmp"] = "MDMP3";
    d4.files["frontlink_crash_tacgame_4.dmp"] = "MDMP4";
    d0.files["frontlink_crash_opgame_0.dmp"] = "MDMP0";             // the host's own crash goes to nobody
    crashed(*host, d0);
    crashed(*c1, d1);
    crashed(*c2, d2);
    crashed(*c3, d3);
    crashed(*c4, d4);
    std::map<std::string, std::string> kept;
    ReportSystem *hr = host->system<ReportSystem>();
    hr->on_crash_file = [&](int, const std::string &name, std::vector<u8> &data) { kept[name] = std::string(data.begin(), data.end()); };
    auto run = [&](double seconds) {
        for (double t = 0; t < seconds; t += 1.0 / 60) {
            g_now += 1.0 / 60;
            host->update(g_now);
            c1->update(g_now);
            c2->update(g_now);
            c3->update(g_now);
            c4->update(g_now);
        }
    };
    run(3);
    ReportSystem *r1 = c1->system<ReportSystem>(), *r2 = c2->system<ReportSystem>(), *r3 = c3->system<ReportSystem>(),
                 *r4 = c4->system<ReportSystem>();
    CHECK(host->remote_slots().size() == 4);
    CHECK(!r1->crash_pending() && d0.done.empty() && !hr->crash_pending());      // p1 is not asked; a host has nobody to send to
    // the others are asked; nothing of theirs has gone
    CHECK(r2->crash_pending() && r3->crash_pending() && r4->crash_pending() && d2.done.empty() && d3.done.empty());
    r2->answer(*c2, true);
    r3->answer(*c3, false);
    CHECK(!r3->crash_pending() && d3.done.size() == 1);                           // said no: kept there, and not asked again
    run(9);
    // p1: both files went without a question, and are not sent again
    CHECK(d1.done.size() == 2 && r1->status(g_now).find("went to the host") != std::string::npos);
    // at the host: p1's two files, whole, the recording cleaned once more, and p2's dump
    CHECK(kept.size() == 3 && kept["frontlink_crash_from_p801_tacgame_1.dmp"] == dump);
    CHECK(kept["frontlink_crash_from_p801_tacgame_1.log"].find("peer x.x.x.160") != std::string::npos);
    CHECK(!r2->crash_pending() && d2.done.size() == 1 && kept["frontlink_crash_from_p802_tacgame_2.dmp"] == "MDMP2");
    CHECK(hr->status(g_now).find("crashed earlier") != std::string::npos && kept.size() == 3);
    CHECK(r4->crash_pending());
    // a file under a crash's id that is not a crash file's name is not kept
    c1->system<FileTransferSystem>()->send_file(*c1, kHostSlot, crash_file_id(99), "..\\evil.dmp", std::vector<u8>(100, 1));
    run(18);
    CHECK(kept.size() == 3);
    CHECK(!r4->crash_pending() && d4.done.empty());                               // not answered: asked again in the next game
    // [report] share = no: it stays where it is, without a question
    {
        Net n2;
        MockWorld a(true), b(false);
        std::unique_ptr<Session> h2(report_session(n2.make(1, lc), &a, Role::Host, 0, ReportSystem::Share::Ask, "h\n"));
        std::unique_ptr<Session> never(report_session(n2.make(2, lc), &b, Role::Client, 805, ReportSystem::Share::No, "e\n"));
        Disk d5;
        d5.files["frontlink_crash_tacgame_5.dmp"] = "MDMP5";
        crashed(*never, d5);
        int came = 0;
        h2->system<ReportSystem>()->on_crash_file = [&](int, const std::string &, std::vector<u8> &) { came++; };
        for (int i = 0; i < 360; i++) {
            g_now += 1.0 / 60;
            h2->update(g_now);
            never->update(g_now);
        }
        CHECK(h2->remote_slots().size() == 1 && came == 0 && d5.done.empty() && !never->system<ReportSystem>()->crash_pending());
    }
}

static void test_reports()
{
    printf("reports: the recorder, cleaning, the zip, every game's log gathered at the host, the overlay\n");
    // the recorder keeps the last minutes, at most so many bytes, the newest first to stay
    recorder_clear();
    recorder_limits(60, 1000);
    for (int i = 0; i < 100; i++) recorder_add(1000 + i, "line " + std::to_string(i));
    CHECK(recorder_bytes() <= 1000);
    std::string last = recorder_take(1099, 5.5, 1 << 20);
    CHECK(last == "line 94\nline 95\nline 96\nline 97\nline 98\nline 99\n");
    CHECK(recorder_take(1099, 100, 16) == "line 98\nline 99\n");          // the newest that fit
    recorder_add(2000, "much later");
    CHECK(recorder_take(2000, 1000, 1 << 20) == "much later\n");          // older than a minute: gone
    recorder_clear();
    recorder_limits(630, 6u << 20);
    FL_DEBUG("detail the log file leaves out");
    CHECK(recorder_take(now_seconds(), 10, 1 << 20).find("detail the log file leaves out") != std::string::npos);

    // cleaning: secrets, public addresses and Steam ids out; times, versions and LAN addresses stay
    std::string raw = "  12.345 info  session: password = hunter2\n"
                      "  12.400 info  joined from 81.2.69.160:1943 and 192.168.1.20:1943, steam 76561198000000077\n"
                      "  12.500 info  FrontLink 0.4.0, rtt 0.035, token: abc\n"
                      "  12.600 info  again 76561198000000077, 10.0.0.5 and 300.1.1.1";
    std::string c = clean_log(raw);
    CHECK(c.find("hunter2") == std::string::npos && c.find("password = (removed)") != std::string::npos);
    CHECK(c.find("81.2.69.160") == std::string::npos && c.find("x.x.x.160:1943") != std::string::npos && c.find("192.168.1.20:1943") != std::string::npos);
    CHECK(c.find("76561198000000077") == std::string::npos && c.find("token: (removed)") != std::string::npos);
    size_t s1 = c.find("steam-"), s2 = c.find("steam-", s1 + 1);
    CHECK(s1 != std::string::npos && s2 != std::string::npos && c.compare(s1, 12, c, s2, 12) == 0);     // the same id, the same name
    CHECK(c.find("  12.345 info") == 0 && c.find("FrontLink 0.4.0, rtt 0.035") != std::string::npos && c.find("10.0.0.5") != std::string::npos &&
          c.find("300.1.1.1") != std::string::npos);

    // the zip: stored entries any unzip reads
    std::vector<ZipEntry> files = { { "a.txt", "hello" }, { "dir/b.log", std::string(70000, 'x') }, { "empty", "" } };
    std::vector<ZipEntry> back;
    CHECK(zip_read_stored(zip_store(files), back) && back.size() == 3 && back[1].name == "dir/b.log" && back[1].data == files[1].data && back[2].data.empty());
    std::vector<u8> broken = zip_store(files);
    broken[37] ^= 1;                                                          // a byte of "hello"
    CHECK(!zip_read_stored(broken, back));

    // a session: the host and three games - p1 sends without asking, p2 is asked, p3 never sends; p4 an older game
    g_now = 0;
    Net net;
    LinkConditions lc;
    lc.latency = 0.04;
    lc.loss = 0.02;
    MockWorld hw(true), w1(false), w2(false), w3(false), w4(false);
    std::unique_ptr<Session> host(report_session(net.make(1, lc), &hw, Role::Host, 0, ReportSystem::Share::Ask, "  10.000 info  host line, peer 81.2.69.160\n"));
    std::unique_ptr<Session> c1(report_session(net.make(2, lc), &w1, Role::Client, 801, ReportSystem::Share::Yes, std::string(200000, 'a') + "\n"));
    std::unique_ptr<Session> c2(report_session(net.make(3, lc), &w2, Role::Client, 802, ReportSystem::Share::Ask, "  10.000 info  p2 line\n"));
    std::unique_ptr<Session> c3(report_session(net.make(4, lc), &w3, Role::Client, 803, ReportSystem::Share::No, "  10.000 info  p3 line\n"));
    std::unique_ptr<Session> c4(report_session(net.make(5, lc), &w4, Role::Client, 804, ReportSystem::Share::Yes, "", false));
    auto run = [&](double seconds) {
        for (double t = 0; t < seconds; t += 1.0 / 60) {
            g_now += 1.0 / 60;
            host->update(g_now);
            c1->update(g_now);
            c2->update(g_now);
            c3->update(g_now);
            c4->update(g_now);
        }
    };
    std::vector<Report> got;
    ReportSystem *hr = host->system<ReportSystem>();
    hr->on_report = [&](Report &r) { got.push_back(r); };
    run(2);
    CHECK(host->remote_slots().size() == 4);
    auto counts = host->take_counts();
    CHECK(!counts.empty() && counts[MSG_ROSTER].out > 0);                    // what went over the line, by type
    hr->report(*host, "tank jumped near the village");
    CHECK(hr->collecting());
    run(1);
    ReportSystem *r2 = c2->system<ReportSystem>();
    CHECK(r2->pending_from() == "host" && c3->system<ReportSystem>()->pending_from().empty());
    r2->answer(*c2, true);
    run(10);                                                                 // the older game never answers: `wait` ends it
    CHECK(got.size() == 1 && !hr->collecting());
    if (got.size() == 1) {
        const Report &r = got[0];
        CHECK(r.note == "tank jumped near the village" && r.by == "host" && r.parts.size() == 5 && r.created == "2026-12-11 14:32:05");
        std::map<std::string, const ReportPart *> by;
        for (auto &p : r.parts) by[p.who] = &p;
        CHECK(by["host"] && by["host"]->status == "sent" && by["host"]->text.find("x.x.x.160") != std::string::npos);
        CHECK(by["p801"] && by["p801"]->status == "sent" && by["p801"]->text.size() == 200001 && by["p801"]->version == "0.5.0");
        CHECK(by["p801"] && fabs(by["p801"]->offset) < 0.1);                 // one clock in the test: offsets near 0
        CHECK(by["p802"] && by["p802"]->status == "sent" && by["p802"]->text == "  10.000 info  p2 line\n");
        CHECK(by["p803"] && by["p803"]->status == "declined");
        CHECK(by["p804"] && by["p804"]->status.find("no answer") == 0);
        std::vector<ZipEntry> z;
        CHECK(zip_read_stored(report_zip(r), z) && z.size() == 5 && z[0].name == "report.json" && z[1].name == "summary.txt");
        CHECK(z.size() == 5 && z[0].data.find("\"note\": \"tank jumped near the village\"") != std::string::npos &&
              z[0].data.find("\"status\": \"declined\", \"offset\": 0.000, \"file\": null") != std::string::npos);
        CHECK(z.size() == 5 && z[2].name == "00_host_host.log" && z[3].name == "01_player_p801.log");
        CHECK(z.size() == 5 && z[1].data.find("What was wrong: tank jumped near the village") != std::string::npos);
    }
    // a player reports: the host gathers; his own game sends without asking him, though he would be asked otherwise
    got.clear();
    c2->system<ReportSystem>()->report(*c2, "units froze for 3 s");
    CHECK(c2->system<ReportSystem>()->status(g_now).find("gathers") != std::string::npos);
    run(10);
    CHECK(got.size() == 1);
    if (got.size() == 1) {
        CHECK(got[0].by == "p802" && got[0].note == "units froze for 3 s");
        for (auto &p : got[0].parts) if (p.who == "p802") CHECK(p.status == "sent");
        for (auto &p : got[0].parts) if (p.who == "p801") CHECK(p.status == "sent");
    }
    CHECK(c2->system<ReportSystem>()->pending_from().empty() && hr->status(g_now).find("Report saved") == 0);
    // a question not answered in time is declined (the host waits longer than a player is asked)
    got.clear();
    hr->wait = 20;
    hr->report(*host, "again");
    run(1);
    CHECK(r2->pending_from() == "host");
    run(22);
    CHECK(r2->pending_from().empty() && got.size() == 1);
    if (got.size() == 1) for (auto &p : got[0].parts) if (p.who == "p802") CHECK(p.status == "declined");
    // alone (nobody joined): saved at once
    {
        Net n2;
        MockWorld w(true);
        std::unique_ptr<Session> alone(report_session(n2.make(1, lc), &w, Role::Host, 0, ReportSystem::Share::Ask, "x\n"));
        int reports = 0;
        alone->system<ReportSystem>()->on_report = [&](Report &r) { reports++; CHECK(r.parts.size() == 1); };
        alone->system<ReportSystem>()->report(*alone, "solo");
        CHECK(reports == 1);
    }

    // FL_SAMPLE_REPORT=<path>: a made-up report of a lag spike, to look at in tools/report_view.html
    if (const char *path = getenv("FL_SAMPLE_REPORT")) {
        Report r;
        r.id = 7;
        r.note = "units jumped around for a few seconds";
        r.by = "anna";
        r.created = "2026-12-11 14:32:05";
        r.host_time = 1000;
        r.game_build = "public_beta-26834468";
        r.mode = "skirmish";
        r.frontlink = "0.5.0";
        const char *who[3] = { "konid", "anna", "wolf" };
        for (int g = 0; g < 3; g++) {
            ReportPart p;
            p.slot = g;
            p.who = who[g];
            p.version = "0.5.0";
            p.status = "sent";
            p.offset = g == 0 ? 0 : 3.25 * g;              // each game's own clock: put on the host's by the offset
            for (int sec = -150; sec <= 20; sec++) {
                double local = 1000 + sec - p.offset;
                bool spike = g == 1 && sec >= -8 && sec <= -2;
                int rtt = spike ? 650 + 40 * (sec + 8) : 60 + 10 * g + (sec % 7);
                double loss = spike ? 12.5 : 0.3 * g;
                int behind = spike ? 900 : 110 + 5 * g;
                char t[512];
                if (g == 0)
                    sprintf_s(t, "%10.3f debug sample: fps 58; anna: %d ms (lowest 55), jitter 4 ms, loss %.1f%%, up 38.0 KB/s, down 3.1 KB/s; "
                                 "wolf: 82 ms (lowest 75), jitter 3 ms, loss 0.6%%, up 36.0 KB/s, down 3.0 KB/s; Units sent: 1200, 3 again after a lost packet; "
                                 "drift checks 40, groups differing 0, units off 0, missing 0; clock speed 1.00; msgs out 65:60 32:30; in 33:60",
                              local, rtt, loss);
                else
                    sprintf_s(t, "%10.3f debug sample: fps %d; Host: %d ms (lowest 55), jitter 4 ms, loss %.1f%%, up 3.0 KB/s, down 38.0 KB/s; "
                                 "Units drawn %d ms behind the host, 4%% of moving ones by their last speed; drift checks 40, groups differing %d, units off %d, missing 0; "
                                 "clock speed 1.00; msgs out 33:30; in 65:60 32:30",
                              local, spike ? 41 : 60, rtt, loss, behind, spike && sec == -2 ? 3 : 0, g == 1 && sec >= -2 ? 14 : 0);
                p.text += t;
                p.text += "\n";
                if (g == 1 && sec == -3) {
                    sprintf_s(t, "%10.3f WARN  drift: 14 units are elsewhere than on the host (worst 18.2 m: tank 112)\n", local);
                    p.text += t;
                }
                if (g == 0 && sec == -6) {
                    sprintf_s(t, "%10.3f info  connection anna: 9 packets lost in a row, resending\n", local);
                    p.text += t;
                }
                if (g == 1 && sec == 0) {
                    sprintf_s(t, "%10.3f WARN  report 7 by anna: \"units jumped around for a few seconds\"\n", local);
                    p.text += t;
                }
            }
            r.parts.push_back(p);
        }
        ReportPart old;
        old.slot = 3;
        old.who = "boris";
        old.status = "no answer (an older FrontLink, or the player did not answer)";
        r.parts.push_back(old);
        std::vector<u8> z = report_zip(r);
        FILE *f = nullptr;
        if (!fopen_s(&f, path, "wb") && f) { fwrite(z.data(), 1, z.size(), f); fclose(f); }
    }

    // the overlay: F8 anywhere, a note, Enter; REPORT in the lobby; the host's question
    UiDriver d;
    d.v.battle_program = true;
    d.v.role = UiView::Client;
    d.v.connected = true;
    d.idle();
    d.key(0x77);                                               // F8
    CHECK(d.ui.report_open() && d.ui.blocks_input() && d.last.has("Report a problem"));
    d.type("tank teleported");
    d.key(0x0d);
    CHECK(d.act.last() == "report tank teleported" && !d.ui.report_open());
    d.key(0x77);
    d.type("never mind");
    d.key(0x1b);                                               // Esc: nothing reported
    CHECK(!d.ui.report_open() && d.act.last() == "report tank teleported");
    d.key(0x0d);                                               // (Enter right after: the chat line, as before)
    d.v.report_ask = "anna";
    d.idle();
    CHECK(d.last.has("anna reports a problem"));
    CHECK(d.click("SEND") && d.act.last() == "answer send");
    CHECK(d.click("ALWAYS") && d.act.last() == "answer always");
    CHECK(d.click("NO") && d.act.last() == "answer no");
    d.v.report_ask.clear();
    d.v.report_crash = true;                                   // an earlier crash: the same box, its own question
    d.idle();
    CHECK(d.last.has("Your game crashed last time") && !d.last.has("reports a problem"));
    CHECK(d.click("SEND") && d.act.last() == "answer send");
    d.v.report_crash = false;
    d.v.report_status = "Report saved: out\\frontlink_reports\\x.zip";
    d.idle();
    CHECK(d.last.has("Report saved"));
    UiDriver l;
    l.v.role = UiView::Host;
    l.v.connected = true;
    l.v.players = { { "konid", "host", true, true, false, -1, 0, "0.5.0" } };
    l.ui.open(l.v);
    l.idle();
    CHECK(l.click("REPORT") && l.ui.report_open());
    l.type("desync");
    l.key(0x0d);
    CHECK(l.act.last() == "report desync" && l.ui.screen() == Ui::Lobby);
}