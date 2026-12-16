// Operation tests (included by tests.cpp): the save handling, and two players through a turn.

struct OpStruct { std::string name; std::vector<std::pair<std::string, u32>> fields; };

// A small operation save: frames, op_stream, the structs, user_orders (orders < 0: no table yet)
static std::vector<u8> make_opsave(const std::string &op, const std::vector<OpStruct> &structs, u32 frames, int orders)
{
    u32 count = 2 + (u32)structs.size() + (orders >= 0 ? 1 : 0);
    std::vector<u8> b(0x40 + count * 0x80, 0);
    memcpy(b.data(), "AZCF", 4);
    auto put32 = [&](size_t o, u32 v) { memcpy(b.data() + o, &v, 4); };
    put32(4, count);
    put32(8, 0x40);
    memcpy(b.data() + 0x20, op.data(), std::min<size_t>(op.size(), 0x1f));
    int i = 0;
    auto node = [&](const std::string &name, u32 type, u32 cols, u32 rows) {
        size_t o = 0x40 + (i++) * 0x80;
        memcpy(b.data() + o, name.data(), std::min<size_t>(name.size(), 0x1f));
        put32(o + 0x20, type);
        put32(o + 0x24, cols);
        put32(o + 0x28, rows);
        put32(o + 0x30, (u32)b.size());
    };
    auto cell = [&](u32 value, u32 kind) {
        size_t o = b.size();
        b.resize(o + 0x20, 0);
        put32(o, value);
        put32(o + 16, kind);
    };
    auto field = [&](const std::string &name, u32 value) {
        cell(value, 4);
        size_t o = b.size();
        b.resize(o + 0x20, 0);
        memcpy(b.data() + o, name.data(), std::min<size_t>(name.size(), 0x1f));
    };
    node("frames", 2, 1, frames);
    for (u32 f = 0; f < frames; f++) cell(f, 4);
    node("op_stream", 1, 1, 2);
    field("turn_phase", 0);
    field("rnd_game", 77);
    for (auto &s : structs) {
        node(s.name, 1, 1, (u32)s.fields.size());
        for (auto &f : s.fields) field(f.first, f.second);
    }
    if (orders >= 0) {
        node("user_orders", 2, 2, (u32)orders);
        for (int r = 0; r < orders; r++) { cell(0x100 + r, 4); cell(1, 4); }
    }
    return b;
}

static size_t op_cell(const std::vector<u8> &b, const std::string &strct, const std::string &fld)
{
    for (auto &n : opsave::nodes(b)) {
        if (n.name != strct || n.type != 1) continue;
        for (u32 r = 0; r < n.rows; r++) {
            size_t c = n.data + (size_t)r * 0x40;
            if (!strncmp((const char *)b.data() + c + 0x20, fld.c_str(), 0x20)) return c;
        }
    }
    return 0;
}
static u32 op_get(const std::vector<u8> &b, const std::string &s, const std::string &f) { size_t c = op_cell(b, s, f); return c ? opsave::u32_at(b, c) : 0xdeadbeef; }
// one more row of `frames` (a turn carried out): its cell put after the last, everything after it moved on
static void op_add_frame(std::vector<u8> &b)
{
    u32 count = opsave::u32_at(b, 4), table = opsave::u32_at(b, 8);
    size_t frames_hdr = 0, at = 0;
    for (u32 i = 0; i < count; i++) {
        size_t h = table + i * 0x80;
        if (!strncmp((const char *)b.data() + h, "frames", 0x20)) { frames_hdr = h; at = opsave::u32_at(b, h + 0x30) + opsave::u32_at(b, h + 0x28) * 0x20; }
    }
    if (!frames_hdr) return;
    for (u32 i = 0; i < count; i++) {
        size_t h = table + i * 0x80;
        u32 d = opsave::u32_at(b, h + 0x30);
        if (h != frames_hdr && d >= at) { d += 0x20; memcpy(b.data() + h + 0x30, &d, 4); }
    }
    u32 rows = opsave::u32_at(b, frames_hdr + 0x28) + 1;
    memcpy(b.data() + frames_hdr + 0x28, &rows, 4);
    std::vector<u8> c(0x20, 0);
    u32 kind = 4;
    memcpy(c.data() + 16, &kind, 4);
    b.insert(b.begin() + at, c.begin(), c.end());
}
static void op_set(std::vector<u8> &b, const std::string &s, const std::string &f, u32 v) { size_t c = op_cell(b, s, f); if (c) memcpy(b.data() + c, &v, 4); }
static void op_add_orders(std::vector<u8> &b, u32 n)           // as the game does: the table grows (moved to the end)
{
    for (auto &nd : opsave::nodes(b)) {
        if (nd.name != "user_orders") continue;
        size_t old = (size_t)nd.rows * nd.cols * 0x20, at = b.size();
        std::vector<u8> block(b.begin() + nd.data, b.begin() + nd.data + old);
        for (u32 k = 0; k < n * nd.cols; k++) { u8 c[0x20] = {}; u32 v = 0x900 + k, kind = 4; memcpy(c, &v, 4); memcpy(c + 16, &kind, 4); block.insert(block.end(), c, c + 0x20); }
        b.insert(b.end(), block.begin(), block.end());
        u32 rows = nd.rows + n, data = (u32)at;
        memcpy(b.data() + nd.header + 0x28, &rows, 4);
        memcpy(b.data() + nd.header + 0x30, &data, 4);
        return;
    }
}

static const u32 kGER = 0x00524547, kUSSR = 0x52535355, kEN1 = 0x00314e45, kAL1 = 0x00314c41;

static std::vector<u8> sample_operation(int orders)
{
    using F = std::vector<std::pair<std::string, u32>>;
    return make_opsave("07_02_odintsov_ger", {
        { "p_ger", F{ { "side", kGER }, { "ai", opsave::kUser } } },
        { "bg_g1", F{ { "side", kGER }, { "ai", opsave::kUser }, { "vis_mode", 3 }, { "px", 10 }, { "pz", 10 }, { "turn_flags", 0 }, { "uid", 501 } } },
        { "bg_g2", F{ { "side", kGER }, { "ai", opsave::kUser }, { "vis_mode", 3 }, { "px", 30 }, { "pz", 30 }, { "turn_flags", opsave::kFought }, { "uid", 502 } } },
        { "bg_g3", F{ { "side", kGER }, { "ai", opsave::kUser }, { "vis_mode", 3 }, { "px", 70 }, { "pz", 70 }, { "turn_flags", 0 }, { "uid", 503 } } },
        { "p_ally", F{ { "side", kGER }, { "ai", kAL1 } } },
        { "p_sov", F{ { "side", kUSSR }, { "ai", kEN1 } } },
        { "bg_s1", F{ { "side", kUSSR }, { "ai", kEN1 }, { "vis_mode", 1 }, { "px", 11 }, { "pz", 10 }, { "turn_flags", 0 } } },
        { "bg_s2", F{ { "side", kUSSR }, { "ai", kEN1 }, { "vis_mode", 0 }, { "px", 50 }, { "pz", 50 }, { "turn_flags", 0 } } },
    }, 4, orders);
}

static void test_opsave()
{
    printf("operation saves: turned round for the other player, his moves merged in, tags back after the turn\n");
    std::vector<u8> orig = sample_operation(1);
    CHECK(opsave::operation_name(orig) == "07_02_odintsov_ger" && opsave::turns(orig) == 4 && opsave::turn_phase(orig) == 0);
    CHECK(opsave::tagged(orig).size() == 8 && opsave::user_side(orig, opsave::tagged(orig)) == kGER);

    std::vector<u8> m = orig;
    opsave::Sidecar side;
    opsave::Known known;
    known.operation = "07_02_odintsov_ger";
    known.bits["bg_g3"] = 2;                                    // identified in an earlier turn
    u32 changed = 0, ident = 0;
    CHECK(opsave::mirror(m, side, &changed, &known, &ident) && changed == 8 && side.code == kEN1);
    CHECK(op_get(m, "bg_s1", "ai") == opsave::kUser && op_get(m, "bg_s1", "vis_mode") == 3 && op_get(m, "p_sov", "ai") == opsave::kUser);
    CHECK(op_get(m, "bg_g1", "ai") == kEN1 && op_get(m, "p_ally", "ai") == kEN1);       // the host's ally is not his to command
    CHECK(op_get(m, "bg_g1", "vis_mode") == 1);                 // next to one of his groups the host sees: seen
    CHECK(op_get(m, "bg_g2", "vis_mode") == 2 && known.bits["bg_g2"] == 2);    // fought this turn: identified, remembered
    CHECK(op_get(m, "bg_g3", "vis_mode") == 2 && ident == 2);  // identified before: still
    std::vector<u8> back = m;
    CHECK(opsave::unmirror(back, side) && back == orig);

    opsave::Sidecar s2;
    CHECK(s2.parse(side.text()) && s2.code == side.code && s2.ai == side.ai && s2.vis == side.vis);
    CHECK(!s2.parse("0\n") && !s2.parse("5\nbad\x01name 3 3\n"));
    opsave::Known k2;
    CHECK(k2.parse(known.text(), "07_02_odintsov_ger") && k2.bits == known.bits);
    CHECK(!k2.parse(known.text(), "another_op") && k2.bits.empty());

    // both move: he moves bg_s1 and gives two orders (and tries to take the host's group); the host moves bg_g1
    std::vector<u8> theirs = m, mine = orig;
    op_set(theirs, "bg_s1", "px", 12);
    op_set(theirs, "bg_g1", "ai", opsave::kUser);
    op_set(theirs, "op_stream", "rnd_game", 1234);
    op_add_orders(theirs, 2);
    op_set(mine, "bg_g1", "px", 9);
    opsave::MergeResult r;
    CHECK(opsave::merge_turn(mine, m, theirs, side, r) && !r.reversed && r.orders == 2 && r.cells == 1);
    CHECK(op_get(mine, "bg_s1", "px") == 12 && op_get(mine, "bg_g1", "px") == 9);
    CHECK(op_get(mine, "bg_g1", "ai") == opsave::kUser && op_get(mine, "bg_s1", "ai") == kEN1);   // tags are not his to change
    CHECK(op_get(mine, "op_stream", "rnd_game") == 77 && opsave::rows_of(mine, "user_orders") == 3);
    // the host gave no order yet (no table): the merge goes into his save
    std::vector<u8> m0 = sample_operation(-1), mine0 = m0;
    opsave::Sidecar side0;
    opsave::mirror(m0, side0);
    CHECK(!opsave::has_node(m0, "user_orders"));
    std::vector<u8> with_table = sample_operation(0);
    opsave::Sidecar sw;
    opsave::mirror(with_table, sw);
    op_add_orders(with_table, 2);
    op_set(with_table, "bg_s2", "px", 51);
    op_set(mine0, "bg_g1", "px", 8);
    CHECK(opsave::merge_turn(mine0, m0, with_table, sw, r) && r.reversed && r.orders == 2);
    CHECK(op_get(mine0, "bg_s2", "px") == 51 && op_get(mine0, "bg_g1", "px") == 8 && op_get(mine0, "bg_s2", "ai") == kEN1);
    CHECK(opsave::operation_name(mine0) == "07_02_odintsov_ger");

    // the turn: both sides player-led (not the host's ally), then back
    std::vector<u8> t = orig;
    CHECK(opsave::all_player_led(t) == 3 && op_get(t, "bg_s2", "ai") == opsave::kUser && op_get(t, "p_ally", "ai") == kAL1);
    op_set(t, "bg_g1", "vis_mode", 0);
    CHECK(opsave::restore_tags(t, side) == 3 && op_get(t, "bg_s2", "ai") == kEN1 && op_get(t, "bg_g1", "vis_mode") == 3);
    u32 total, seen, idn;
    opsave::knowledge(orig, total, seen, idn);
    CHECK(total == 2 && seen == 1 && idn == 0);
    opsave::Known k3;
    CHECK(opsave::learn_fought(orig, k3) == 1 && opsave::learn_uids(orig, { 503, 999 }, k3) == 1 && k3.bits.size() == 2);

    // names
    CHECK(opsave::counterpart("07_02_odintsov_ger") == "07_02_odintsov_rus" && opsave::counterpart("x_IRAN") == "x_IRAQ" && opsave::counterpart("plain").empty());
    CHECK(opsave::operation_id("1942_07_07_02_odintsov_ger.opsave", "07_02_odintsov_ger") == "1942_07:07_02_odintsov_ger");
    CHECK(opsave::operation_id("odd.opsave", "07_02_odintsov_ger").empty());
    CHECK(opsave::safe_file_name("1942_07_a.opsave") && !opsave::safe_file_name("..\\a.opsave") && !opsave::safe_file_name("a.b.opsave") && !opsave::safe_file_name("x.txt"));
    // broken saves: nothing read past the end
    std::vector<u8> cut = orig;
    cut.resize(cut.size() / 2);
    CHECK(opsave::tagged(cut).size() < 8);
    std::vector<u8> evil = orig;
    u32 huge = 0xfffffff0;
    memcpy(evil.data() + 0x40 + 0x30, &huge, 4);
    CHECK(opsave::turns(evil) == 0 || opsave::turns(evil) == 4);
    std::vector<u8> mm = evil;
    opsave::merge_moves(mm, orig, evil);
    opsave::merge_moves(mm, evil, cut);
}

// ---------------------------------------------------------------- two players through a turn
struct FakeOpAccess : IOperationAccess {
    bool map = true, battles = false;
    std::string file = "1942_07_07_02_odintsov_ger.opsave";
    std::vector<u8> current;
    std::map<std::string, std::string> notes;
    struct Reload { std::string file; std::vector<u8> bytes; OpCarry carry; bool other; };
    std::vector<Reload> reloads;
    OperationSystem *sys = nullptr;
    int end_turns = 0;
    int carry_after = 1;            // the turn ended: it shows in the save from this save on (the game takes a while)
    int saves_since_end = -1;
    int saves = 0;
    bool on_map() override { return map; }
    bool battles_pending() override { return battles; }
    bool save(std::string &f, std::vector<u8> &b) override
    {
        saves++;
        if (saves_since_end >= 0 && ++saves_since_end >= carry_after) {
            op_add_frame(current);                                  // the turn carried out: one more frame
            saves_since_end = -1;
        }
        f = file;
        b = current;
        return !current.empty();
    }
    bool reload(const std::string &f, const std::vector<u8> &b, const OpCarry &c, bool other) override
    {
        reloads.push_back({ f, b, c, other });
        return true;
    }
    bool end_turn() override
    {
        end_turns++;
        saves_since_end = 0;
        sys->turn_ran();
        op_set(current, "bg_g1", "turn_flags", opsave::kFought);       // the turn's battle: his group fought bg_g1
        return true;
    }
    std::string note(const std::string &k) override { return notes.count(k) ? notes[k] : ""; }
    void set_note(const std::string &k, const std::string &t) override { if (t.empty()) notes.erase(k); else notes[k] = t; }
};

static Session *ops_session(ITransport *t, IWorld *w, Role role, u64 player)
{
    SessionConfig cfg;
    cfg.role = role;
    cfg.host_address = Address::loopback(1);
    cfg.client.player_id = player;
    cfg.client.name = role == Role::Host ? "host" : "anna";
    cfg.server.name = "host";
    Session *s = new Session(t, w, cfg);
    s->add_system<ChatSystem>();
    s->add_system<FileTransferSystem>();
    s->add_system<LobbySystem>();
    s->add_system<OperationSystem>();
    s->start(g_now);
    return s;
}

static void test_operation_turn()
{
    printf("operation: the map for the other player, next turn for two, his moves into the host's turn\n");
    g_now = 0;
    Net net;
    LinkConditions lc;
    lc.latency = 0.04;
    lc.loss = 0.05;
    MockWorld hw(true), cw(false);
    std::unique_ptr<Session> host(ops_session(net.make(1, lc), &hw, Role::Host, 0));
    std::unique_ptr<Session> cl(ops_session(net.make(2, lc), &cw, Role::Client, 701));
    FakeOpAccess ha, ca;
    OperationSystem *ho = host->system<OperationSystem>(), *co = cl->system<OperationSystem>();
    ha.sys = ho;
    ca.sys = co;
    ha.current = sample_operation(1);
    ca.map = false;                                    // the joining game is in its menu
    ho->set_access(&ha);
    co->set_access(&ca);
    auto run = [&](double seconds) {
        for (double t = 0; t < seconds; t += 1.0 / 60) {
            g_now += 1.0 / 60;
            host->update(g_now);
            cl->update(g_now);
        }
    };
    CHECK(ho->takes_next_turn() == false);             // not an operation session yet
    host->system<LobbySystem>()->set_mode(*host, LobbyMode::Operation);
    run(3);
    CHECK(ca.reloads.empty());                         // the host's map has not been up long enough
    run(4);
    CHECK(ca.reloads.size() == 1 && ho->stats().offers == 1);
    if (ca.reloads.size() != 1) return;
    FakeOpAccess::Reload given = ca.reloads[0];
    CHECK(given.carry.stage == OpCarry::Given && given.carry.epoch == 1 && given.other && given.file == ha.file);
    CHECK(op_get(given.bytes, "bg_s1", "ai") == opsave::kUser && op_get(given.bytes, "bg_g1", "ai") == kEN1);
    CHECK(!ho->takes_next_turn());                     // he is not on the map yet: the host's control is the game's

    // his game restarts on it (the same session here: resume() is what the new process does)
    co->resume(given.carry);
    ca.current = given.bytes;
    ca.map = true;
    run(1);
    CHECK(ho->takes_next_turn() && co->takes_next_turn());
    // he moves and gives two orders, the host moves; both press next turn; he takes it back once
    op_set(ca.current, "bg_s1", "px", 12);
    op_add_orders(ca.current, 2);
    op_set(ha.current, "bg_g1", "px", 9);
    CHECK(!co->next_turn_pressed());
    CHECK(!co->next_turn_pressed());
    CHECK(!ho->next_turn_pressed());
    run(1);
    CHECK(ha.reloads.empty() && ho->status() == "Turn ended - waiting for the other player");
    CHECK(!co->next_turn_pressed());
    run(2);
    CHECK(co->stats().moves_sent == 1 && ho->stats().merges == 1 && ha.reloads.size() == 1);
    if (ha.reloads.size() != 1) return;
    FakeOpAccess::Reload merged = ha.reloads[0];
    CHECK(merged.carry.stage == OpCarry::EndTurn && merged.carry.epoch == 1 && !merged.other);
    CHECK(op_get(merged.bytes, "bg_s1", "px") == 12 && op_get(merged.bytes, "bg_g1", "px") == 9 && opsave::rows_of(merged.bytes, "user_orders") == 3);
    CHECK(op_get(merged.bytes, "bg_s1", "ai") == opsave::kUser && op_get(merged.bytes, "p_ally", "ai") == kAL1);   // player-led for the turn
    CHECK(!ha.note("sidecar").empty() && co->blocks_map());

    // the host's program restarts on it and ends the turn; then the tags go back and it restarts once more. This turn
    // takes the game a while: the save shows it only from its third look (10 s after it was ended) - the tags wait
    ho->resume(merged.carry);
    ha.current = merged.bytes;
    ha.carry_after = 3;
    u32 turns_before = opsave::turns(merged.bytes);
    run(5);
    CHECK(ha.end_turns == 1 && ho->epoch() == 2 && ho->blocks_map());
    run(4);
    CHECK(ha.reloads.size() == 1 && !ha.note("sidecar").empty() && ho->blocks_map() && ha.saves_since_end >= 1);   // looked at: not yet
    run(4);
    CHECK(ha.reloads.size() == 2 && ha.note("sidecar").empty());
    if (ha.reloads.size() != 2) return;
    FakeOpAccess::Reload fixed = ha.reloads[1];
    CHECK(fixed.carry.stage == OpCarry::None && fixed.carry.epoch == 2 && opsave::turns(fixed.bytes) == turns_before + 1);
    CHECK(op_get(fixed.bytes, "bg_s1", "ai") == kEN1 && op_get(fixed.bytes, "bg_g1", "ai") == opsave::kUser && op_get(fixed.bytes, "bg_s1", "px") == 12);
    opsave::Known k;
    CHECK(k.parse(ha.note("known_07_02_odintsov_ger"), "07_02_odintsov_ger") && (k.bits["bg_g1"] & 2));    // fought him: identified
    ho->resume(fixed.carry);
    ha.current = fixed.bytes;
    run(6);
    CHECK(ca.reloads.size() == 2 && ca.reloads.back().carry.epoch == 2 && ca.reloads.back().carry.stage == OpCarry::Given);
    if (ca.reloads.size() == 2) CHECK(op_get(ca.reloads.back().bytes, "bg_g1", "vis_mode") & 2);

    // the turn's battles: the copy is to look at; a forged collect for an old map does nothing
    co->resume(ca.reloads.back().carry);
    ca.current = ca.reloads.back().bytes;
    run(1);
    ha.battles = true;
    run(6);
    CHECK(ca.reloads.size() == 3 && ca.reloads.back().carry.stage == OpCarry::View && ca.reloads.back().carry.epoch == 3);
    co->resume(ca.reloads.back().carry);
    run(1);
    CHECK(co->blocks_map());                                         // (no orders, no battle started on a copy to look at)
    CHECK(!co->next_turn_pressed() && !ho->takes_next_turn());       // nothing to move: the host's turn is his own
    OpEpochMsg forged;
    forged.epoch = 1;
    host->send_msg(host->remote_slots().front(), CH_EVENTS, MSG_OP_COLLECT, forged);
    run(1);
    CHECK(co->stats().moves_sent == 1);
    printf("  a turn with both players' moves: %u orders and %u values from the other player, 3 restarts of the host's map program\n",
           (unsigned)ho->stats().merge_orders, (unsigned)ho->stats().merge_cells);
}

// The other player's game restarts to load a map and comes back (bug report of 2026-12-16): he is not sent the map he is
// on, files go packed from the first one, and the next state of the operation does not wait behind an older one.
static void test_operation_rejoin()
{
    printf("operation: the other player's game restarts on its map - the same one is not sent again, the next one at once\n");
    g_now = 0;
    Net net;
    LinkConditions lc;
    lc.latency = 0.055;
    lc.loss = 0.02;
    MockWorld hw(true), cw(false);
    FakeOpAccess ha, ca, cb;
    ha.current = sample_operation(1);
    for (u32 i = 0; i < 100000; i++) for (int k = 0; k < 4; k++) ha.current.push_back((u8)((i / 16) >> (k * 8)));   // as big saves are
    ha.battles = true;
    ca.map = false;
    std::unique_ptr<Session> host(ops_session(net.make(1, lc), &hw, Role::Host, 0));
    std::unique_ptr<Session> cl(ops_session(net.make(2, lc), &cw, Role::Client, 701));
    OperationSystem *ho = host->system<OperationSystem>(), *co = cl->system<OperationSystem>();
    auto *files = host->system<FileTransferSystem>();
    ha.sys = ho;
    ca.sys = co;
    ho->set_access(&ha);
    co->set_access(&ca);
    host->system<LobbySystem>()->set_mode(*host, LobbyMode::Operation);
    auto run = [&](double seconds) {
        for (double t = 0; t < seconds; t += 1.0 / 60) {
            g_now += 1.0 / 60;
            host->update(g_now);
            if (cl) cl->update(g_now);
        }
    };
    run(9);
    CHECK(ca.reloads.size() == 1 && files->packed_sent() == 1);
    if (ca.reloads.size() != 1) return;
    FakeOpAccess::Reload view = ca.reloads[0];
    CHECK(view.carry.stage == OpCarry::View && view.carry.epoch == 1);

    // his program ends; the next one is on that map. The turn's battles are over meanwhile
    cl->going_away();
    run(0.2);
    CHECK(host->remote_slots().empty());
    cl.reset();
    run(5);
    ha.battles = false;
    cl.reset(ops_session(net.make(3, lc), &cw, Role::Client, 701));
    co = cl->system<OperationSystem>();
    cb.sys = co;
    cb.current = view.bytes;
    co->set_access(&cb);
    co->resume(view.carry);
    run(2);
    CHECK(cl->connected() && co->blocks_map() && ho->stats().again == 0 && files->packed_sent() == 1);
    double from = g_now;
    for (int i = 0; i < 100 && cb.reloads.empty(); i++) run(0.1);
    CHECK(cb.reloads.size() == 1 && cb.reloads.back().carry.stage == OpCarry::Given && cb.reloads.back().carry.epoch == 2);
    printf("  the map to give orders on is there %.1f s after he is back\n", g_now - from + 2);
    CHECK(g_now - from < 5 && files->packed_sent() == 2 && ho->stats().again == 0 && ho->stats().offers == 2);
    if (cb.reloads.empty()) return;
    co->resume(cb.reloads.back().carry);
    run(1);
    CHECK(!co->blocks_map() && co->takes_next_turn() && ho->takes_next_turn());

    // one who comes back without it (his game crashed): the same map again, the same base for his moves
    cl->going_away();
    run(0.2);
    cl.reset(ops_session(net.make(4, lc), &cw, Role::Client, 701));
    FakeOpAccess cc;
    cc.map = false;
    cc.sys = cl->system<OperationSystem>();
    cc.sys->set_access(&cc);
    run(6);
    CHECK(cc.reloads.size() == 1 && cc.reloads.back().carry.epoch == 2 && ho->stats().again == 1 && ho->stats().offers == 2);
    if (cc.reloads.size() == 1) CHECK(cc.reloads.back().bytes == cb.reloads.back().bytes);
}

// The turn's battle starts before the command tags are back: the program after the battle puts them back, once its map is
// up, and only in the operation they belong to.
static void test_operation_battle_before_tags()
{
    printf("operation: a battle before the command tags are back - they go back on the map after it\n");
    g_now = 0;
    Net net;
    LinkConditions lc;
    std::vector<u8> op = sample_operation(1), copy = op, led = op;
    opsave::Sidecar side;
    CHECK(opsave::mirror(copy, side) && opsave::all_player_led(led) > 0 && op_get(led, "bg_s1", "ai") == opsave::kUser);
    int made = 0;
    // a program of the host's, started with `stage`
    auto program = [&](FakeOpAccess &a, MockWorld &w, OpCarry::Stage stage) {
        std::unique_ptr<Session> s(ops_session(net.make(10 + made++, lc), &w, Role::Host, 0));
        OperationSystem *o = s->system<OperationSystem>();
        a.sys = o;
        a.current = led;
        a.notes["sidecar"] = side.text();
        if (!a.notes.count("sidecar_op")) a.notes["sidecar_op"] = opsave::operation_name(op);
        o->set_access(&a);
        s->system<LobbySystem>()->set_mode(*s, LobbyMode::Operation);
        OpCarry c;
        c.stage = stage;
        c.epoch = 2;
        o->resume(c);
        return s;
    };
    auto run = [&](Session &s, double seconds) {
        for (double t = 0; t < seconds; t += 1.0 / 60) {
            g_now += 1.0 / 60;
            s.update(g_now);
        }
    };
    {   // the turn is ended and its battle starts at once: the tags are still to go back
        MockWorld w(true);
        FakeOpAccess a;
        std::unique_ptr<Session> s = program(a, w, OpCarry::EndTurn);
        run(*s, 5);
        CHECK(a.end_turns == 1 && a.reloads.empty() && a.sys->tags_pending());
    }
    {   // after the battle: the main menu or a loading screen first (no save, its clicks are its own), then the map
        MockWorld w(true);
        FakeOpAccess a;
        a.map = false;
        std::unique_ptr<Session> s = program(a, w, OpCarry::FixTags);
        run(*s, 8);
        CHECK(a.saves == 0 && a.reloads.empty() && a.sys->tags_pending() && !a.sys->blocks_map());
        a.map = true;
        run(*s, 3);
        CHECK(a.saves == 0 && a.reloads.empty() && a.sys->blocks_map());        // the map is still being set up
        run(*s, 3);
        CHECK(a.reloads.size() == 1 && !a.sys->tags_pending() && a.note("sidecar").empty() && a.note("sidecar_op").empty());
        if (a.reloads.size() == 1) {
            CHECK(op_get(a.reloads[0].bytes, "bg_s1", "ai") == kEN1 && op_get(a.reloads[0].bytes, "bg_g1", "ai") == opsave::kUser);
            CHECK(a.reloads[0].carry.stage == OpCarry::None && a.reloads[0].carry.epoch == 2);
        }
    }
    {   // another operation opened instead: its save is left alone
        MockWorld w(true);
        FakeOpAccess a;
        a.notes["sidecar_op"] = "09_12_kolomak_rus";
        std::unique_ptr<Session> s = program(a, w, OpCarry::FixTags);
        run(*s, 12);
        CHECK(a.reloads.empty() && !a.sys->tags_pending() && !a.note("sidecar").empty());
    }
}

// The host's skirmish options from the lobby, into the profile's Skirmish setup (ccombat.cfgpack) for the screen to read.
static void test_skirmish_choice()
{
    printf("setup: the host's skirmish options from the lobby, into the profile's Skirmish setup\n");
    SkirmishChoice c;
    CHECK(!c.any() && option_label(c, SkirmishOption::Side) == "As on the screen");
    next_option(c, SkirmishOption::Side);
    CHECK(c.own_side == kSideGermans && option_label(c, SkirmishOption::Side) == "Germans");
    next_option(c, SkirmishOption::Side);
    next_option(c, SkirmishOption::Side);
    CHECK(c.own_side == 0);                                           // round again
    for (int i = 0; i < 4; i++) next_option(c, SkirmishOption::Size);
    CHECK(c.size == 3 && option_label(c, SkirmishOption::Size) == "4 of 4: 18 squads");
    next_option(c, SkirmishOption::Size);
    CHECK(c.size == -1);
    next_option(c, SkirmishOption::Hour);
    next_option(c, SkirmishOption::Hour);
    CHECK(c.hour == 6 && option_label(c, SkirmishOption::Hour) == "06:00");
    for (int i = 0; i < 6; i++) next_option(c, SkirmishOption::Hour);
    CHECK(c.hour == 0 && option_label(c, SkirmishOption::Hour) == "00:00");       // midnight, the last
    next_option(c, SkirmishOption::Hour);
    CHECK(c.hour == -1);
    SkirmishChoice p = parse_choice("Soviets", "2", "18");
    CHECK(p.own_side == kSideSoviets && p.size == 1 && p.hour == 18 && p.any());
    SkirmishChoice bad = parse_choice("x", "9", "25");
    CHECK(!bad.any());

    // a profile's setup as the game writes it (the default branch's ccombat.cfgpack, its fields in their order)
    std::vector<u8> f = make_opsave("", { { "i_opgame:opgame", { { "year", 4 }, { "period", 2 }, { "hour", 12 }, { "weather", 0 },
                                                                    { "user_side", kSideSoviets }, { "enemy_side", kSideGermans },
                                                                    { "bat_type", 2 }, { "bat_size", 3 }, { "expir", 1 } } } }, 1, -1);
    std::vector<u8> was = f;
    SkirmishChoice none;
    std::string what;
    CHECK(apply_choice(f, none, &what) && f == was && what.empty());   // nothing chosen: nothing changes
    SkirmishChoice h;
    h.own_side = kSideGermans;
    h.hour = 6;
    CHECK(apply_choice(f, h, &what) && what == "Germans against Soviets, 06:00");
    u32 v = 0;
    CHECK(BattleFile::get_number(f, "i_opgame:opgame", "user_side", v) && v == kSideGermans);
    CHECK(BattleFile::get_number(f, "i_opgame:opgame", "enemy_side", v) && v == kSideSoviets);
    CHECK(BattleFile::get_number(f, "i_opgame:opgame", "hour", v) && v == 6);
    CHECK(BattleFile::get_number(f, "i_opgame:opgame", "bat_size", v) && v == 3);           // left as it was
    CHECK(BattleFile::get_number(f, "i_opgame:opgame", "year", v) && v == 4 && f.size() == was.size());
    // the battle the other player picks his squads for, from that setup and the lobby's options (sim/force.h)
    ForceBattle b;
    SkirmishChoice size;
    size.size = 1;
    CHECK(force_battle(was, none, b) && b.side == kSideGermans && b.enemy == kSideSoviets && b.year == 4 && b.season == 2 && b.size == 3);
    CHECK(force_battle(was, h, b) && b.side == kSideSoviets && b.enemy == kSideGermans);
    CHECK(force_battle(was, size, b) && b.size == 1);
    CHECK(!force_battle(std::vector<u8>(300, 0x41), none, b) && !force_battle({}, none, b));
    // not a Skirmish setup (a battle description, junk): refused, untouched
    std::vector<u8> other = make_opsave("", { { "i_gamespec:gamespec", { { "user_side", kSideGermans } } } }, 1, -1), other_was = other;
    CHECK(!apply_choice(other, h) && other == other_was);
    std::vector<u8> junk(300, 0x41);
    CHECK(!apply_choice(junk, h));
}
// The layout check on live units (game/layout_check.h): right offsets pass, shifted ones fail.
static void test_layout_check()
{
    printf("layout: units read through the layout - right offsets pass, moved ones fail\n");
    std::mt19937 rng(11);
    std::uniform_real_distribution<float> u(-1, 1);
    // a unit object as memory: rotation rows (4 floats each), the inverse, then place, speeds, condition
    auto make_unit = [&](std::vector<float> &mem) {
        mem.assign(64, 0);
        Quat q = Quat{ u(rng), u(rng), u(rng), u(rng) + 2 }.normalized();
        float rows[3][4];
        rows_from_quat(q, rows);
        for (int r = 0; r < 3; r++)
            for (int c = 0; c < 4; c++) { mem[r * 4 + c] = rows[r][c]; mem[12 + r * 4 + c] = c < 3 ? rows[c][r] : 0; }
        for (int i = 0; i < 3; i++) { mem[24 + i] = u(rng) * 2000; mem[28 + i] = u(rng) * 8; mem[32 + i] = u(rng) * 0.5f; }
        mem[36] = (u(rng) + 1) / 2;
    };
    auto read = [](const std::vector<float> &mem, int shift, bool soldier) {      // shift: the layout off by that many floats
        LayoutSample s;
        auto at = [&](int i) { int j = i + shift; return j >= 0 && j < (int)mem.size() ? mem[j] : 0.0f; };
        for (int r = 0; r < 3; r++)
            for (int c = 0; c < 4; c++) { s.rot[r][c] = at(r * 4 + c); s.inv[r][c] = at(12 + r * 4 + c); }
        for (int i = 0; i < 3; i++) { s.pos[i] = at(24 + i); s.lin[i] = at(28 + i); s.ang[i] = at(32 + i); }
        s.soldier = soldier;
        s.has_life = true;
        s.life = at(36);
        return s;
    };
    std::vector<std::vector<float>> units(40);
    for (auto &m : units) make_unit(m);
    for (int shift : { 0, 1, 2, 4, -4, 8 }) {
        std::vector<LayoutSample> s;
        for (size_t i = 0; i < units.size(); i++) s.push_back(read(units[i], shift, i % 3 != 0));
        LayoutVerdict v = check_layout(s);
        if (!shift) printf("  right layout: %s\n", v.text.c_str());
        CHECK(v.checked && v.ok == (shift == 0));
    }
    // a few odd units (a soldier half dead past 1, one far off) do not fail it; too few units say nothing
    std::vector<LayoutSample> s;
    for (size_t i = 0; i < units.size(); i++) s.push_back(read(units[i], 0, true));
    s[3].life = 1.5f;
    s[7].pos[0] = 1e7f;
    s[9].lin[2] = NAN;
    LayoutVerdict v = check_layout(s);
    CHECK(v.ok && v.bad_life == 1 && v.bad_pos == 1 && v.bad_speed == 1);
    std::vector<LayoutSample> few(s.begin(), s.begin() + 5);
    for (auto &f : few) f.rot[0][0] = 7;
    LayoutVerdict vf = check_layout(few);
    CHECK(!vf.checked && vf.ok);
    // a mirror image is no rotation
    LayoutSample m = read(units[0], 0, false);
    for (int c = 0; c < 3; c++) { m.rot[2][c] = -m.rot[2][c]; m.inv[c][2] = -m.inv[c][2]; }
    std::vector<LayoutSample> mirrored(10, m);
    CHECK(!check_layout(mirrored).ok);
    // what stands at the inverse is counted only: the real game keeps something else there (62 of 64 units, a known build)
    std::vector<LayoutSample> other;
    for (size_t i = 0; i < units.size(); i++) {
        other.push_back(read(units[i], 0, true));
        other.back().inv[0][0] += 3;
    }
    CHECK(check_layout(other).ok && check_layout(other).bad_inv == 40);
}
// frontlink.ini: an empty value with a note after it is empty (upload_url was read as its own note)
static void test_config_empty_values()
{
    printf("config: an empty value followed by a note is empty\n");
    Config c;
    c.load_string("[report]\nupload_url =                   ; the developer's report server (https)\n"
                  "[skirmish]\nside =  # germans | soviets\nsize=;1..4\nhour = 6 ; o'clock\n[net]\npassword =#secret\nmask = 0x1;\n");
    CHECK(c.find("report", "upload_url") && c.get_str("report", "upload_url", "x").empty());
    CHECK(c.get_str("skirmish", "side", "x").empty() && c.get_str("skirmish", "hour") == "6");
    CHECK(c.get_str("skirmish", "size") == ";1..4");                 // no space before it: a value, as before
    CHECK(c.get_str("net", "password") == "#secret" && c.get_str("net", "mask") == "0x1;");
    // and the shipped file reads as meant: nothing set where it says "empty"
    Config f;
    if (f.load_file("frontlink.ini")) {
        CHECK(f.get_str("report", "upload_url").empty() && f.get_str("skirmish", "side").empty());
        SkirmishChoice k = parse_choice(f.get_str("skirmish", "side"), f.get_str("skirmish", "size"), f.get_str("skirmish", "hour"));
        CHECK(!k.any());
    }
}