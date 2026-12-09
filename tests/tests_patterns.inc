// Byte patterns for code sites (src/engine/patterns.h) and unknown builds taken by them (gamedb.cpp).

static void fill_random(std::vector<u8> &b, u32 seed)
{
    for (u8 &x : b) {
        seed = seed * 1664525u + 1013904223u;
        x = (u8)(seed >> 24);
        if (x == 0xCC) x = 0x90;
    }
}

static void put_bytes(ModuleImage &img, u32 at, const std::vector<u8> &b) { memcpy(img.bytes.data() + at, b.data(), b.size()); }

// a hooked function: a prologue, a global read (rip), a call, a field read (+0x140), a branch, the end, padding
static std::vector<u8> sample_function(u32 rip, u32 call, u32 field)
{
    std::vector<u8> f = { 0x48, 0x89, 0x5C, 0x24, 0x08, 0x57, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x8B, 0x05 };
    for (int i = 0; i < 4; i++) f.push_back((u8)(rip >> (8 * i)));
    f.push_back(0xE8);
    for (int i = 0; i < 4; i++) f.push_back((u8)(call >> (8 * i)));
    f.insert(f.end(), { 0x48, 0x8B, 0x88 });
    for (int i = 0; i < 4; i++) f.push_back((u8)(field >> (8 * i)));
    f.insert(f.end(), { 0x85, 0xC9, 0x0F, 0x84, 0x10, 0x00, 0x00, 0x00, 0x48, 0x83, 0xC4, 0x20, 0x5F, 0xC3, 0xCC, 0xCC, 0xCC });
    return f;
}

static void test_patterns()
{
    printf("patterns: hook sites found by their code, not their address\n");
    CHECK(pattern_text(pattern_from((const u8 *)"\xE8\x01\x02\x03\x04\x90", 6)) == "E8 ?? ?? ?? ?? 90");
    CHECK(pattern_text(pattern_from((const u8 *)"\x0F\x84\x01\x02\x03\x04", 6)) == "0F 84 ?? ?? ?? ??");
    CHECK(pattern_text(pattern_from((const u8 *)"\xFF\x15\x01\x02\x03\x04", 6)) == "FF 15 ?? ?? ?? ??");
    CHECK(pattern_text(pattern_from((const u8 *)"\xF3\x0F\x10\x05\x01\x02\x03\x04", 8)) == "F3 0F 10 05 ?? ?? ?? ??");
    CHECK(pattern_text(pattern_from((const u8 *)"\x48\x8B\x88\x40\x01\x00\x00", 7)) == "48 8B 88 40 01 00 00");   // a field: kept
    CHECK(parse_pattern(" 48 ?? 8B ? ") == std::vector<int>({ 0x48, -1, 0x8B, -1 }));

    // a build with the function at 0x4000, and three others that start the same way
    ModuleImage a;
    a.bytes.assign(0x10000, 0);
    fill_random(a.bytes, 7);
    a.code.push_back({ 0x1000, 0xE000 });
    std::vector<u8> f = sample_function(0x11223344, 0x55667788, 0x140);
    put_bytes(a, 0x4000, f);
    for (u32 at : { 0x2000u, 0x6000u, 0x8000u }) put_bytes(a, at, std::vector<u8>(f.begin(), f.begin() + 18));
    MadePattern m = make_pattern(a, 0x4000);
    printf("  made: %s\n", m.text.c_str());
    CHECK(m.ok && m.offset == 0 && m.text.find("48 8B 05 ?? ?? ?? ?? E8 ?? ?? ?? ??") != std::string::npos);
    CHECK(m.text.find("CC") == std::string::npos);                    // not into the padding after the function

    // the next build: everything moved, the function too, with other call and global addresses - found where it is now
    ModuleImage b = a;
    fill_random(b.bytes, 99);
    put_bytes(b, 0x5a10, sample_function(0x0badf00d, 0x12345678, 0x140));
    std::vector<u32> hits = scan_image(b, parse_pattern(m.text));
    CHECK(hits.size() == 1 && hits[0] == 0x5a10);
    // ... but not where its field moved (the code reads another offset: the layout changed, so stay out)
    ModuleImage c = b;
    put_bytes(c, 0x5a10, sample_function(0x0badf00d, 0x12345678, 0x148));
    if (m.text.find("48 8B 88 40 01") != std::string::npos) CHECK(scan_image(c, parse_pattern(m.text)).empty());

    // the same function twice: told apart by what comes before it
    ModuleImage d = a;
    put_bytes(d, 0x7000, f);
    MadePattern md = make_pattern(d, 0x4000);
    CHECK(md.ok && md.offset > 0);
    if (md.ok) {
        std::vector<u32> h = scan_image(d, parse_pattern(md.text));
        CHECK(h.size() == 1 && h[0] + md.offset == 0x4000);
    }
    // twice, with the same bytes before it too: no pattern, and it says why
    ModuleImage e = d;
    memcpy(e.bytes.data() + 0x7000 - 64, e.bytes.data() + 0x4000 - 64, 64);
    MadePattern me = make_pattern(e, 0x4000);
    CHECK(!me.ok && !me.why.empty());
    CHECK(!make_pattern(a, 0x20).ok);                                 // not in the code

    // A real module: this test program. Its function's pattern, then a database that does not know this "build".
    HMODULE self = GetModuleHandleA(nullptr);
    ModuleImage me_img;
    CHECK(load_image_memory(self, me_img) && !me_img.code.empty());
    char path[MAX_PATH];
    GetModuleFileNameA(self, path, MAX_PATH);
    ModuleImage disk;
    CHECK(load_image_file(path, disk) && disk.stamp == me_img.stamp);
    u32 rva = (u32)((u8 *)(void *)&scan_image - (u8 *)self);
    MadePattern mr = make_pattern(me_img, rva);
    printf("  this program's scan_image: %s (%zu bytes)\n", mr.ok ? "pattern made" : mr.why.c_str(), parse_pattern(mr.text).size());
    CHECK(mr.ok);
    MadePattern mf = make_pattern(disk, rva);                          // the file on disk gives the same
    CHECK(mf.ok && mf.text == mr.text);
    const char *exe = strrchr(path, '\\') ? strrchr(path, '\\') + 1 : path;
    std::string ini = std::string("[database]\nfallback_layout = t\n[layout.t]\nx = 1\n[build.other]\nlayout = t\n") + exe +
                      " = 00000001\n[code.probe]\nmodule = " + exe + "\nrva.other = 0x10\npattern.t = " + mr.text + "\n";
    if (mr.offset) ini += "pattern_offset.t = " + std::to_string(mr.offset) + "\n";
    GameDb db;
    db.load_text(ini.c_str());
    CHECK(db.detect(false) && db.by_patterns() && !db.known() && db.layout_name() == "t");
    CHECK(db.code("probe").address == (u8 *)(void *)&scan_image && db.code("probe").from_pattern);
    GameDb off;
    off.load_text(ini.c_str());
    CHECK(!off.detect(false, false));                                  // auto_unknown_build = 0: stays out
    // one site that does not match: the whole build is refused
    GameDb bad;
    bad.load_text((ini + "[code.gone]\nmodule = " + exe + "\npattern = 0F 0B 0F 0B 0F 0B 0F 0B 0F 0B 0F 0B 0F 0B\n").c_str());
    CHECK(!bad.detect(false) && !bad.by_patterns());
    // the expected bytes are checked where the pattern points
    GameDb wrong;
    wrong.load_text((ini + "expect = 0F 0B\n").c_str());
    CHECK(!wrong.detect(false));
}

static void test_crash_dumps()
{
    printf("crash dumps: a small dump beside the log, the newest 5 kept\n");
    char tmp[MAX_PATH];
    GetTempPathA(MAX_PATH, tmp);
    std::string dir = std::string(tmp) + "frontlink_dump_test_" + std::to_string(GetCurrentProcessId());
    std::string file;
    CHECK(write_crash_dump(dir, "test", nullptr, &file));
    WIN32_FILE_ATTRIBUTE_DATA fa = {};
    CHECK(GetFileAttributesExA(file.c_str(), GetFileExInfoStandard, &fa) && fa.nFileSizeLow > 1000);
    printf("  one dump: %lu KB\n", fa.nFileSizeLow / 1024);
    CHECK(fa.nFileSizeHigh == 0 && fa.nFileSizeLow < (16u << 20));        // stacks, not the whole memory
    for (int i = 0; i < 7; i++) {
        char name[MAX_PATH];
        sprintf_s(name, "%s\\frontlink_crash_old_%d.dmp", dir.c_str(), i);
        HANDLE h = CreateFileA(name, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
        FILETIME old = { (DWORD)i, 0x01000000 };          // long ago, each a little later
        SetFileTime(h, nullptr, nullptr, &old);
        CloseHandle(h);
    }
    CHECK(prune_crash_dumps(dir, 5) == 5);
    CHECK(GetFileAttributesA(file.c_str()) != INVALID_FILE_ATTRIBUTES);    // the real (newest) one stays
    prune_crash_dumps(dir, 0);
    RemoveDirectoryA(dir.c_str());
}
static void test_drift()
{
    printf("drift: the joining game logs the units its game has somewhere else than the host\n");
    g_now = 0;
    Net net;
    LinkConditions lc;
    lc.latency = 0.03;
    Game host = make_game(net, 1, Role::Host, lc, 90, 0);
    Game c1 = make_game(net, 2, Role::Client, lc, 90, 981);
    host.session->set_phase(Phase::Battle);
    std::vector<Game *> all = { &host, &c1 };
    run(all, 6);
    auto *dc = c1.session->system<DriftSystem>();
    run(all, 12);                                                     // probes come, nothing differs
    printf("  in step: %llu probes, %llu groups checked, %llu differed (by rounding), %llu units off\n",
           (unsigned long long)dc->stats().probes, (unsigned long long)dc->stats().groups_checked,
           (unsigned long long)dc->stats().groups_differ, (unsigned long long)dc->stats().units_off);
    CHECK(dc->stats().probes >= 1 && dc->stats().groups_checked >= 1 && dc->stats().units_off == 0);
    // a standing vehicle stuck elsewhere in the joining game
    EntityKey tank = make_key(ENTITY_VEHICLE, 1);
    c1.world->stuck.insert(tank);
    c1.world->units[tank].pos.x += 5;
    run(all, 21);
    std::set<EntityKey> keys;
    for (const DriftSystem::Report &r : dc->reports()) keys.insert(r.key);
    printf("  stuck 5 m away: %llu reports, about %zu unit(s)\n", (unsigned long long)dc->stats().units_off, keys.size());
    CHECK(dc->stats().units_off >= 1 && keys.size() == 1 && keys.count(tank));
    if (!dc->reports().empty()) CHECK(std::fabs(dc->reports().back().off - 5) < 0.1f);
}

static void test_hold_back_unseen()
{
    printf("transforms: versus - enemies the other player has not spotted are not sent to him\n");
    g_now = 0;
    Net net;
    LinkConditions lc;
    lc.latency = 0.03;
    Game host = make_game(net, 1, Role::Host, lc, 90, 0, true);
    Game c1 = make_game(net, 2, Role::Client, lc, 90, 991, true);
    auto *ts = host.session->system<TransformSystem>();
    int slot = -1;
    host.session->set_phase(Phase::Battle);
    std::vector<Game *> all = { &host, &c1 };
    run(all, 2);
    if (!host.session->remote_slots().empty()) slot = host.session->remote_slots()[0];
    CHECK(slot > 0);
    // no sight list for him yet: everything is sent (nothing known to hold back)
    EntityKey german = make_key(ENTITY_VEHICLE, 1), soviet = make_key(ENTITY_VEHICLE, 43);
    CHECK(ts->shown_to(*host.session, slot, german) && ts->shown_to(*host.session, slot, soviet));
    CHECK(ts->held_back() == 0);
    // his side has spotted one German soldier of two
    MockSight mh, m1;
    host.session->system<SightSystem>()->set_access(&mh);
    c1.session->system<SightSystem>()->set_access(&m1);
    EntityKey seen = make_key(ENTITY_SOLDIER, 3), unseen = make_key(ENTITY_SOLDIER, 2);
    mh.spotted[0] = { { seen, 1500, 0 } };
    mh.gen++;
    run(all, 1);
    CHECK(ts->shown_to(*host.session, slot, seen) && !ts->shown_to(*host.session, slot, unseen) && ts->shown_to(*host.session, slot, soviet));
    Vec3 seen0 = c1.world->units[seen].pos, unseen0 = c1.world->units[unseen].pos;
    run(all, 2);
    float moved_seen = (c1.world->units[seen].pos - seen0).length(), moved_unseen = (c1.world->units[unseen].pos - unseen0).length();
    printf("  2 s: the spotted soldier moved %.2f m in his game, the unseen one %.2f m (kept where last seen)\n", moved_seen, moved_unseen);
    CHECK(moved_seen > 0.5f && moved_unseen < 0.01f && ts->held_back() > 0);
    // spotted now: he is sent again, and is where the host has him
    mh.spotted[0].push_back({ unseen, 1200, 0 });
    mh.gen++;
    run(all, 1);
    Transform h;
    host.world->read_transform(unseen, h);
    CHECK((c1.world->units[unseen].pos - h.pos).length() < 1.0f);
}
static void test_update_notice()
{
    printf("updates: versions compared by number, GitHub's answer read, kept for a day; a refusal names the host's version\n");
    CHECK(compare_versions("v0.10.0", "0.9.9") > 0 && compare_versions("0.1.0", "v0.1") == 0 && compare_versions("1.2", "1.10") < 0);
    CHECK(compare_versions("v0.2.0-beta", "0.2.0") == 0 && compare_versions("", "0.0.1") < 0);
    CHECK(release_tag("{\"url\":\"x\",\"tag_name\": \"v0.2.0\",\"name\":\"FrontLink 0.2.0\"}") == "v0.2.0");
    CHECK(release_tag("{\"message\":\"Not Found\"}").empty() && release_tag("{\"tag_name\":\"v1\\\"; evil\"}").empty());
    std::string tag;
    time_t now = 1765300000;
    CHECK(cached_tag("1765290000 v0.3.0\n", now, tag) && tag == "v0.3.0");
    CHECK(!cached_tag("1765200000 v0.3.0\n", now, tag));              // more than a day old: asked again
    CHECK(!cached_tag("garbage", now, tag) && !cached_tag("", now, tag) && !cached_tag("1765400000 v9", now, tag));
    std::string t1 = unsupported_title("Graviteam Tactics", "");
    std::string t2 = unsupported_title(t1, "FrontLink 0.2.0 is out");
    CHECK(t1 == "Graviteam Tactics - FrontLink is off: this game build is not supported yet");
    CHECK(t2 == t1 + " (FrontLink 0.2.0 is out)" && unsupported_title(t2, "", true) == "Graviteam Tactics");
    UpdateCheck none;
    none.start("C:\\nowhere", "OWNER/FrontLink", "0.1.0");             // no repository set: nothing asked, nothing said
    CHECK(none.notice().empty());

    // the host turns a player away: its network version comes with the reason
    g_now = 0;
    Net net;
    LinkConditions lc;
    lc.latency = 0.02;
    ServerConfig sc;
    sc.password = "right";
    NetServer server(net.make(1, lc), sc);
    ClientConfig cc;
    cc.password = "wrong";
    cc.player_id = 5;
    NetClient client(net.make(2, lc), cc);
    client.connect(Address::loopback(1), g_now);
    for (int i = 0; i < 120 && client.state() != ClientState::Rejected; i++) {
        g_now += 1.0 / 60;
        server.update(g_now);
        client.update(g_now);
    }
    CHECK(client.state() == ClientState::Rejected && client.reject_reason() == RejectReason::Password && client.host_protocol() == kProtocolVersion);
}