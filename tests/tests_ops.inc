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
    bool on_map() override { return map; }
    bool battles_pending() override { return battles; }
    bool save(std::string &f, std::vector<u8> &b) override { f = file; b = current; return !current.empty(); }
    bool reload(const std::string &f, const std::vector<u8> &b, const OpCarry &c, bool other) override
    {
        reloads.push_back({ f, b, c, other });
        return true;
    }
    bool end_turn() override
    {
        end_turns++;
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

    // the host's program restarts on it and ends the turn; then the tags go back and it restarts once more
    ho->resume(merged.carry);
    ha.current = merged.bytes;
    run(5);
    CHECK(ha.end_turns == 1 && ho->epoch() == 2 && ho->blocks_map());
    run(7);
    CHECK(ha.reloads.size() == 2 && ha.note("sidecar").empty());
    if (ha.reloads.size() != 2) return;
    FakeOpAccess::Reload fixed = ha.reloads[1];
    CHECK(fixed.carry.stage == OpCarry::None && fixed.carry.epoch == 2);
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
    CHECK(!co->next_turn_pressed() && !ho->takes_next_turn());       // nothing to move: the host's turn is his own
    OpEpochMsg forged;
    forged.epoch = 1;
    host->send_msg(host->remote_slots().front(), CH_EVENTS, MSG_OP_COLLECT, forged);
    run(1);
    CHECK(co->stats().moves_sent == 1);
    printf("  a turn with both players' moves: %u orders and %u values from the other player, 3 restarts of the host's map program\n",
           (unsigned)ho->stats().merge_orders, (unsigned)ho->stats().merge_cells);
}
