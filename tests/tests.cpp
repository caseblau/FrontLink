// Headless tests: every layer below the engine, including whole sessions (a host and clients in one process over a
// simulated bad network). Runs in seconds; build.bat runs it after every build.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "../src/core/config.h"
#include "../src/core/utf8.h"
#include "../src/game/layout_check.h"
#include "../src/core/hash.h"
#include "../src/core/log.h"
#include "../src/engine/gamedb.h"
#include "../src/engine/patterns.h"
#include "../src/engine/crash_dump.h"
#include "../src/engine/update_check.h"
#include "../src/game/battle_file.h"
#include "../src/sim/battle_setup.h"
#include "../src/sim/orders.h"
#include "../src/sim/systems/order_system.h"
#include "../src/sim/systems/number_system.h"
#include "../src/sim/systems/shot_system.h"
#include "../src/sim/systems/hit_system.h"
#include "../src/sim/systems/damage_system.h"
#include "../src/sim/systems/state_system.h"
#include "../src/sim/systems/seat_system.h"
#include "../src/sim/systems/pose_system.h"
#include "../src/sim/systems/sight_system.h"
#include "../src/sim/systems/endgame_system.h"
#include "../src/sim/systems/drift_system.h"
#include "../src/sim/systems/ground_system.h"
#include "../src/sim/systems/mapobj_system.h"
#include "../src/sim/systems/fire_system.h"
#include "../src/sim/systems/trench_system.h"
#include "../src/sim/trench.h"
#include "../src/sim/drift.h"
#include "../src/sim/systems/stats_system.h"
#include <set>
#include <functional>
#include <iterator>
#include <thread>
#include "../src/net/connection.h"
#include "../src/net/endpoint.h"
#include "../src/net/probe.h"
#include "../src/core/clock.h"
#include "../src/core/recorder.h"
#include "../src/core/zip.h"
#include "../src/core/pack.h"
#include "../src/sim/report.h"
#include "../src/sim/unit_log.h"
#include "../src/sim/systems/report_system.h"
#include "../src/net/quant.h"
#include "../src/net/steam.h"
#include "../src/sim/systems/lobby_system.h"
#include "../src/sim/systems/force_system.h"
#include "../src/ui/ui.h"
#include "../src/sim/opsave.h"
#include "../src/sim/systems/operation_system.h"
#include "../src/sim/messages.h"
#include "../src/sim/session.h"
#include "../src/sim/net_detail.h"
#include "../src/ui/game_font.h"
#include "../src/sim/systems/chat_system.h"
#include "../src/sim/systems/clock_system.h"
#include "../src/sim/systems/ready_system.h"
#include "../src/sim/systems/file_transfer.h"
#include "../src/sim/systems/transform_system.h"
#include <cmath>
#include <cstdio>
#include <map>
#include <random>

using namespace fl;

static int g_checks, g_failures;
#define CHECK(cond)                                                                       \
    do {                                                                                  \
        g_checks++;                                                                       \
        if (!(cond)) { g_failures++; printf("  FAILED %s:%d: %s\n", __FILE__, __LINE__, #cond); } \
    } while (0)

static double g_now;
static double clock_now() { return g_now; }

// ---------------------------------------------------------------- a world without the game
class MockWorld : public IWorld {
public:
    explicit MockWorld(bool authoritative, int n = 0) : authoritative_(authoritative)
    {
        for (int i = 0; i < n; i++) units[make_key(i % 3 == 0 ? ENTITY_VEHICLE : ENTITY_SOLDIER, i + 1)] = Transform();
        animate();
    }
    static Transform at(EntityKey key, double t)
    {
        u32 i = key_id(key) - 1;
        Transform tr;
        float base = (float)i * 10.0f;
        if (i % 4 == 0) {                       // every fourth unit stands still
            tr.pos = { base, 2.0f, 0 };
            return tr;
        }
        float w = 0.3f, a = (float)(t * w + i);
        tr.pos = { base + 5 * std::cos(a), 2.0f, 5 * std::sin(a) };
        tr.lin = { -5 * w * std::sin(a), 0, 5 * w * std::cos(a) };
        float yaw = a + 1.5707963f;
        tr.rot = { 0, std::sin(-yaw / 2), 0, std::cos(-yaw / 2) };
        tr.ang = { 0, -w, 0 };
        return tr;
    }
    void step(double dt)
    {
        if (paused) return;
        t += dt * scale;
        if (authoritative_) animate();
    }
    void animate()
    {
        for (auto &u : units) if (!held.count(u.first)) u.second = at(u.first, t);
    }
    std::set<EntityKey> held;                   // units this game's own simulation leaves where they are
    std::set<EntityKey> stuck;                  // units whose places from the network do not take here
    std::set<EntityKey> inside;                 // soldiers who ride inside a vehicle here: their seat places them
    std::set<EntityKey> open_crew;              // soldiers with a seat at an open place (a gun's crew): stepped like men on foot
    bool crews_by_place = false;
    void set_crews_by_place(bool on) override { crews_by_place = on; }
    bool rides(EntityKey k) override
    {
        return seat_places(inside.count(k) || open_crew.count(k), open_crew.count(k) ? 1 : 0, crews_by_place);
    }
    EntityKey truck = 0;                        // goes by its place alone
    bool position_only(EntityKey k) const override { return truck && k == truck; }
    bool in_battle() const override { return battle; }
    void list_units(std::vector<UnitInfo> &out) override
    {
        out.clear();
        for (auto &u : units) { UnitInfo i; i.key = u.first; out.push_back(i); }
    }
    bool read_transform(EntityKey key, Transform &out) override
    {
        auto it = units.find(key);
        if (it == units.end()) return false;
        out = it->second;
        return true;
    }
    bool write_transform(EntityKey key, const Transform &tr) override
    {
        auto it = units.find(key);
        if (it == units.end() || rides(key)) return false;
        if (key_kind(key) == ENTITY_SOLDIER && parked_place(tr.pos) && (inside.count(key) || open_crew.count(key))) return false;
        writes++;
        if (stuck.count(key)) return true;      // this game's own simulation keeps it where it is
        it->second = tr;
        return true;
    }
    u64 placed = 0;                             // units put somewhere at once, a vehicle's wheels with it
    bool place_unit(EntityKey key, const Transform &tr) override
    {
        placed++;
        return write_transform(key, tr);
    }
    double sim_time() const override { return t; }
    void set_time_scale(float s, bool p) override { scale = s; paused = p; }
    bool takes_time = false;                    // a client's world that can take the host's battle time over
    bool set_sim_time(double v) override { if (takes_time) t = v; return takes_time; }
    u32 user_side() const override { return user; }
    u32 enemy_side() const override { return enemy; }
    // squads of 32: even squads German, odd ones Soviet
    u32 unit_side(EntityKey k) const override { return units.count(k) ? ((key_id(k) >> 5) % 2 ? kSideSoviets : kSideGermans) : 0; }

    bool descriptions(std::vector<DescEntry> &out) override
    {
        out = descs;
        return !descs.empty();
    }
    u32 description_count() override { return (u32)descs.size(); }
    bool description_words(std::vector<DescWords> &out) override
    {
        out = words;
        return !words.empty();
    }
    bool read_condition(EntityKey k, float &out) override
    {
        if (key_kind(k) != ENTITY_SOLDIER || !units.count(k)) return false;
        auto it = cond.find(k);
        out = it == cond.end() ? 1.0f : it->second;
        return true;
    }
    bool write_condition(EntityKey k, float c) override
    {
        if (key_kind(k) != ENTITY_SOLDIER || !units.count(k)) return false;
        cond[k] = c;
        return true;
    }
    std::map<EntityKey, float> cond;
    bool object_places(std::vector<DescEntry> &out) override
    {
        out = places;
        return !places.empty();
    }
    u32 object_place_count() override { return (u32)places.size(); }

    u32 user = kSideGermans, enemy = kSideSoviets;
    std::vector<DescEntry> descs, places;
    std::vector<DescWords> words;
    std::map<EntityKey, Transform> units;
    double t = 0;
    float scale = 1;
    bool paused = false, battle = true;
    u64 writes = 0;

private:
    bool authoritative_;
};

// ---------------------------------------------------------------- serialization
static void test_bitstream()
{
    printf("bitstream\n");
    u8 buf[64];
    BitWriter w(buf, sizeof buf);
    w.write_bits(5, 3);
    w.write_bits(0x1234, 13);
    w.write_varuint(300);
    w.write_u64(0x0123456789abcdefull);
    w.write_bytes("abc", 3);
    size_t n = w.finish();
    BitReader r(buf, n);
    CHECK(r.read_bits(3) == 5);
    CHECK(r.read_bits(13) == 0x1234);
    CHECK(r.read_varuint() == 300);
    CHECK(r.read_u64() == 0x0123456789abcdefull);
    char abc[3];
    CHECK(r.read_bytes(abc, 3) && !memcmp(abc, "abc", 3));
    CHECK(!r.overflowed());
    r.read_u32();
    CHECK(r.overflowed());                     // reading past the end is flagged, never a crash

    u8 tiny[2];
    BitWriter o(tiny, sizeof tiny);
    o.write_u32(1);
    CHECK(o.overflowed());
}

static void test_quant()
{
    printf("quantisation\n");
    std::mt19937 rng(7);
    std::uniform_real_distribution<float> d(-1, 1);
    float worst_pos = 0, worst_ang = 0;
    for (int i = 0; i < 2000; i++) {
        Transform t;
        t.pos = { d(rng) * 8000, d(rng) * 300 + 200, d(rng) * 8000 };
        t.rot = Quat{ d(rng), d(rng), d(rng), d(rng) }.normalized();
        t.lin = { d(rng) * 20, d(rng) * 2, d(rng) * 20 };
        t.ang = { d(rng), d(rng), d(rng) };
        t.steer = i % 2 ? d(rng) * 0.6f : 0;
        u8 buf[64];
        WriteStream ws(buf, sizeof buf);
        CHECK(serialize_transform(ws, t));
        size_t n = ws.finish();
        CHECK(n <= 26);
        ReadStream rs(buf, n);
        Transform back;
        CHECK(serialize_transform(rs, back));
        worst_pos = (std::max)(worst_pos, (back.pos - t.pos).length());
        worst_ang = (std::max)(worst_ang, quat_angle(back.rot, t.rot));
        CHECK(std::fabs(back.steer - t.steer) < 0.01f);
    }
    printf("  worst position error %.4f m, worst rotation error %.5f rad\n", worst_pos, worst_ang);
    CHECK(worst_pos < 0.01f);
    CHECK(worst_ang < 0.001f);

    Transform rest;
    u8 buf[64];
    WriteStream ws(buf, sizeof buf);
    serialize_transform(ws, rest);
    CHECK(ws.finish() <= 14);                  // a unit standing still

    float rows[3][4];
    Quat q = Quat{ 0.3f, -0.5f, 0.1f, 0.8f }.normalized();
    rows_from_quat(q, rows);
    CHECK(quat_angle(quat_from_rows(rows), q) < 1e-4f);
}

static void test_messages()
{
    printf("messages\n");
    TransformsMsg m;
    m.epoch = 3;
    m.host_time = 12.345;
    for (u32 idx : { 0u, 1u, 2u, 7u, 100u, 5000u, 5001u }) {
        TransformEntry e;
        e.index = idx;
        e.t.pos = { (float)idx, 1, 2 };
        m.entries.push_back(e);
    }
    std::vector<u8> bytes = encode(m);
    CHECK(!bytes.empty());
    TransformsMsg back;
    CHECK(decode(bytes, back));
    CHECK(back.entries.size() == m.entries.size());
    for (size_t i = 0; i < back.entries.size(); i++) CHECK(back.entries[i].index == m.entries[i].index);
    CHECK(std::fabs(back.host_time - 12.345) < 0.001);

    RosterMsg r;
    RosterEntry e;
    e.slot = 2;
    e.name = "Ivan";
    e.ping_ms = 87;
    r.players.push_back(e);
    RosterMsg r2;
    CHECK(decode(encode(r), r2) && r2.players.size() == 1 && r2.players[0].name == "Ivan" && r2.players[0].ping_ms == 87);

    // hostile input: truncated and random bytes decode to failure, not to garbage in the game
    bytes.resize(bytes.size() / 2);
    CHECK(!decode(bytes, back));
    std::mt19937 rng(1);
    int accepted = 0;
    for (int i = 0; i < 500; i++) {
        std::vector<u8> junk(rng() % 64);
        for (auto &b : junk) b = (u8)rng();
        ChatMsg c;
        if (decode(junk, c)) { accepted++; CHECK(c.text.size() <= 200); }
    }
    (void)accepted;
}

// ---------------------------------------------------------------- connection
static void test_connection_reliability()
{
    printf("connection: reliable ordered delivery at 20%% loss, 5%% duplicates, reordering\n");
    ConnectionConfig cfg;
    Connection a(cfg), b(cfg);
    a.reset(0);
    b.reset(0);
    std::mt19937 rng(42);
    std::uniform_real_distribution<double> u(0, 1);
    struct InFlight { double at; bool to_b; std::vector<u8> bytes; };
    std::vector<InFlight> wire;

    std::vector<std::vector<u8>> sent_events, sent_bulk;
    for (int i = 0; i < 600; i++) {
        size_t size = i % 50 == 0 ? 20000 + rng() % 30000 : rng() % 300;    // some messages need many fragments
        std::vector<u8> m(size);
        for (auto &x : m) x = (u8)rng();
        if (i % 3 == 0) { CHECK(a.send(CH_BULK, 7, m)); sent_bulk.push_back(m); }
        else { CHECK(a.send(CH_EVENTS, 9, m)); sent_events.push_back(m); }
    }
    size_t got_events = 0, got_bulk = 0;
    bool in_order = true;
    double t = 0;
    double all_delivered_at = -1;
    for (int step = 0; step < 6000 && (a.queued(CH_EVENTS) || a.queued(CH_BULK) || got_events < sent_events.size() ||
                                       got_bulk < sent_bulk.size()); step++) {
        if (all_delivered_at < 0 && got_events == sent_events.size() && got_bulk == sent_bulk.size()) all_delivered_at = t;
        t += 1.0 / 60;
        auto out_a = [&](const u8 *p, size_t n) {
            if (u(rng) < 0.2) return;
            double at = t + 0.05 + u(rng) * 0.03;
            wire.push_back({ at, true, std::vector<u8>(p, p + n) });
            if (u(rng) < 0.05) wire.push_back({ at + 0.01, true, std::vector<u8>(p, p + n) });
        };
        auto out_b = [&](const u8 *p, size_t n) {
            if (u(rng) < 0.2) return;
            wire.push_back({ t + 0.05 + u(rng) * 0.03, false, std::vector<u8>(p, p + n) });
        };
        a.write_packets(t, 13, out_a);
        b.write_packets(t, 13, out_b);
        for (size_t i = 0; i < wire.size();) {
            if (wire[i].at <= t) {
                (wire[i].to_b ? b : a).receive_packet(wire[i].bytes.data(), wire[i].bytes.size(), t);
                wire.erase(wire.begin() + i);
            } else i++;
        }
        ReceivedMessage m;
        while (b.receive(m)) {
            if (m.channel == CH_EVENTS) { in_order = in_order && got_events < sent_events.size() && m.data == sent_events[got_events]; got_events++; }
            if (m.channel == CH_BULK) { in_order = in_order && got_bulk < sent_bulk.size() && m.data == sent_bulk[got_bulk]; got_bulk++; }
        }
    }
    printf("  delivered %zu/%zu events, %zu/%zu bulk in %.1f s, all acknowledged by %.1f s; rtt %.0f ms, loss %.0f%%, resends %llu\n",
           got_events, sent_events.size(), got_bulk, sent_bulk.size(), all_delivered_at, t, a.stats().rtt * 1000, a.stats().loss * 100,
           (unsigned long long)a.stats().resends);
    CHECK(got_events == sent_events.size());
    CHECK(got_bulk == sent_bulk.size());
    CHECK(in_order);
    CHECK(a.queued(CH_EVENTS) == 0 && a.queued(CH_BULK) == 0);    // everything acknowledged
}

// ---------------------------------------------------------------- endpoints
struct Net {
    LoopbackHub hub;
    std::vector<std::unique_ptr<SimTransport>> sims;
    ITransport *make(u64 id, const LinkConditions &lc)
    {
        sims.emplace_back(new SimTransport(hub.create(id), clock_now, (u32)id * 7919 + 1));
        sims.back()->set_conditions(lc);
        return sims.back().get();
    }
};

static void test_handshake()
{
    printf("handshake: slots, password, full game, forged packets\n");
    g_now = 0;
    Net net;
    LinkConditions lc;
    lc.latency = 0.03;
    ServerConfig sc;
    sc.max_players = 2;              // the host and one more
    sc.password = "secret";
    NetServer server(net.make(1, lc), sc);

    ClientConfig good;
    good.password = "secret";
    good.player_id = 111;
    good.name = "good";
    NetClient c1(net.make(2, lc), good);
    ClientConfig bad = good;
    bad.password = "wrong";
    bad.player_id = 222;
    NetClient c2(net.make(3, lc), bad);
    ClientConfig third = good;
    third.player_id = 333;
    NetClient c3(net.make(4, lc), third);

    int joined = 0;
    server.on_connect = [&](int, bool) { joined++; };
    c1.connect(Address::loopback(1), g_now);
    c2.connect(Address::loopback(1), g_now);
    for (int i = 0; i < 120; i++) {
        g_now += 1.0 / 60;
        server.update(g_now); c1.update(g_now); c2.update(g_now);
        server.flush(g_now); c1.flush(g_now); c2.flush(g_now);
    }
    CHECK(c1.state() == ClientState::Connected && c1.slot() == 1);
    CHECK(c2.state() == ClientState::Rejected && c2.reject_reason() == RejectReason::Password);
    c3.connect(Address::loopback(1), g_now);
    for (int i = 0; i < 120; i++) {
        g_now += 1.0 / 60;
        server.update(g_now); c1.update(g_now); c3.update(g_now);
        server.flush(g_now); c1.flush(g_now); c3.flush(g_now);
    }
    CHECK(c3.state() == ClientState::Rejected && c3.reject_reason() == RejectReason::Full);
    CHECK(joined == 1);

    // a datagram with a broken checksum, or a data packet with a made-up session, changes nothing
    ITransport *attacker = net.make(9, LinkConditions());
    u8 junk[300] = { 1, 2, 3, 4, 6 };
    attacker->send(Address::loopback(1), junk, sizeof junk);
    for (int i = 0; i < 10; i++) { g_now += 0.016; server.update(g_now); }
    CHECK(server.connected_slots().size() == 1);
}

// ---------------------------------------------------------------- whole sessions
struct Game {
    std::unique_ptr<MockWorld> world;
    std::unique_ptr<Session> session;
};

static Game make_game(Net &net, u64 id, Role role, const LinkConditions &lc, int units, u64 player, bool versus = false)
{
    Game g;
    g.world.reset(new MockWorld(role == Role::Host, units));
    if (versus && role == Role::Client) std::swap(g.world->user, g.world->enemy);     // a joiner's description is mirrored
    SessionConfig cfg;
    cfg.role = role;
    cfg.host_address = Address::loopback(1);
    cfg.client.player_id = player;
    cfg.client.name = "p" + std::to_string(player);
    cfg.server.name = "host";
    cfg.server.resume_grace = 30;
    g.session.reset(new Session(net.make(id, lc), g.world.get(), cfg));
    g.session->add_system<ClockSystem>();
    g.session->add_system<TransformSystem>();
    g.session->add_system<ChatSystem>();
    g.session->add_system<FileTransferSystem>();
    g.session->add_system<OrderSystem>();
    g.session->add_system<NumberSystem>();
    g.session->add_system<StateSystem>();
    g.session->add_system<ShotSystem>();
    g.session->add_system<HitSystem>();
    g.session->add_system<DamageSystem>();
    g.session->add_system<SeatSystem>();
    g.session->add_system<SightSystem>();
    g.session->add_system<PoseSystem>();
    g.session->add_system<GroundSystem>();
    g.session->add_system<MapObjectSystem>();
    g.session->add_system<FireSystem>();
    g.session->add_system<TrenchSystem>();
    g.session->add_system<StatsSystem>();
    g.session->add_system<EndgameSystem>();
    g.session->add_system<DriftSystem>();
    g.session->set_versus(versus);
    g.session->start(g_now);
    return g;
}

static u32 mix32(u32 x);
static void fill_tables(Game &g)                // the descriptions and objects of a game's world, numbered alike in all
{
    for (u32 i = 0; i < 50; i++) {
        g.world->descs.push_back({ i + 1, mix32(i) });
        g.world->places.push_back({ i, mix32(i + 5000) });
    }
}

static void run(std::vector<Game *> games, double seconds, double fps = 60)
{
    double dt = 1.0 / fps;
    for (double t = 0; t < seconds; t += dt) {
        g_now += dt;
        for (Game *g : games) {
            g->session->update(g_now);
            g->session->pre_step(g->world->sim_time());
            g->world->step(dt);
        }
    }
}

static void test_session()
{
    const int kUnits = 400;
    printf("session: host + 2 clients, %d units, 80 ms one way, +-15 ms jitter, 5%% loss\n", kUnits);
    g_now = 0;
    Net net;
    LinkConditions lc;
    lc.latency = 0.08;
    lc.jitter = 0.015;
    lc.loss = 0.05;
    Game host = make_game(net, 1, Role::Host, lc, kUnits, 0);
    Game c1 = make_game(net, 2, Role::Client, lc, kUnits, 101);
    Game c2 = make_game(net, 3, Role::Client, lc, kUnits, 102);
    host.session->set_phase(Phase::Battle);
    run({ &host, &c1, &c2 }, 12);

    CHECK(c1.session->connected() && c2.session->connected());
    auto *t1 = c1.session->system<TransformSystem>();
    CHECK(t1->unit_count() == (size_t)kUnits);
    CHECK(c1.session->authority().phase == Phase::Battle);

    // clocks: each client's battle time follows the host's
    printf("  battle time: host %.3f, client 1 %.3f, client 2 %.3f\n", host.world->t, c1.world->t, c2.world->t);
    CHECK(std::fabs(c1.world->t - host.world->t) < 0.25);
    CHECK(std::fabs(c2.world->t - host.world->t) < 0.25);

    // positions: what client 1 shows against where the unit really was at the time shown
    double shown = t1->shown_time();
    double sum = 0, worst = 0;
    int n = 0;
    for (auto &u : c1.world->units) {
        Transform truth = MockWorld::at(u.first, shown);
        double e = (u.second.pos - truth.pos).length();
        sum += e;
        worst = (std::max)(worst, e);
        n++;
    }
    Connection *hc = host.session->connection(1);
    printf("  client 1 error: mean %.3f m, worst %.3f m; playout delay %.0f ms; host -> client 1: %.1f KB/s, rtt %.0f ms\n",
           sum / n, worst, t1->playout_delay() * 1000, hc->stats().send_bps / 1024, hc->stats().rtt * 1000);
    printf("  client 1 drew %.1f%% of moving units past their newest snapshot (guessing ahead)\n", t1->extrapolated_share() * 100);
    {   // the overlay's network detail
        std::vector<std::string> mine = net_detail_lines(*c1.session), hosts = net_detail_lines(*host.session);
        for (auto &l : mine) printf("  detail (client 1): %s\n", l.c_str());
        printf("  detail (host): %s\n", hosts.empty() ? "-" : hosts[0].c_str());
        CHECK(mine.size() >= 2 && mine[0].find("Host: ") == 0 && mine[0].find("loss") != std::string::npos);
        CHECK(hosts.size() >= 3 && hosts[0].find("p101: ") == 0 && hosts[2].find("Units sent") == 0);
    }
    CHECK(sum / n < 0.15);
    CHECK(worst < 1.0);

    // chat: a client's line reaches the other client through the host, stamped with the real sender
    c1.session->system<ChatSystem>()->say(*c1.session, "hello from one");
    run({ &host, &c1, &c2 }, 1);
    auto &lines = c2.session->system<ChatSystem>()->lines();
    CHECK(!lines.empty() && lines.back().text == "hello from one" && lines.back().from == 1);
    CHECK(c2.session->system<ChatSystem>()->roster().players.size() == 3);
    // the host's line reaches both players; a line in another alphabet arrives whole, a long one cut between letters
    host.session->system<ChatSystem>()->say(*host.session, "from the host");
    std::string ru;
    for (int i = 0; i < 150; i++) ru += "\xd0\xb4";                    // 300 bytes of one Cyrillic letter
    c2.session->system<ChatSystem>()->say(*c2.session, ru);
    run({ &host, &c1, &c2 }, 1);
    auto has = [](const Game &g, const std::string &t) {
        for (auto &l : g.session->system<ChatSystem>()->lines()) if (l.text == t) return true;
        return false;
    };
    CHECK(has(c1, "from the host") && has(c2, "from the host") && has(host, "hello from one"));
    CHECK(has(host, ru.substr(0, 200)) && has(c1, ru.substr(0, 200)) && has(c2, ru.substr(0, 200)));

    // a 3 MB file under the same loss, while transforms keep flowing
    std::vector<u8> file(3 << 20);
    for (size_t i = 0; i < file.size(); i++) file[i] = (u8)(i * 2654435761u >> 13);
    bool done = false;
    c2.session->system<FileTransferSystem>()->on_completed = [&](int from, u32 id, const std::string &name, std::vector<u8> &data) {
        done = from == kHostSlot && id == 5 && name == "tacgame_image.cfgpack" && data == file;
    };
    host.session->system<FileTransferSystem>()->send_file(*host.session, 2, 5, "tacgame_image.cfgpack", file);
    double start = g_now;
    for (int i = 0; i < 600 && !done; i++) run({ &host, &c1, &c2 }, 0.1);
    printf("  3 MB file to client 2 in %.1f s\n", g_now - start);
    CHECK(done);
}

static void test_reconnect()
{
    printf("session: a client loses the line for 12 s and gets its slot back\n");
    g_now = 0;
    Net net;
    LinkConditions lc;
    lc.latency = 0.03;
    Game host = make_game(net, 1, Role::Host, lc, 50, 0);
    Game c1 = make_game(net, 2, Role::Client, lc, 50, 777);
    host.session->set_phase(Phase::Battle);
    run({ &host, &c1 }, 3);
    CHECK(c1.session->connected() && c1.session->local_slot() == 1);
    LinkConditions dead = lc;
    dead.loss = 1.0;
    net.sims[0]->set_conditions(dead);           // the line between them is cut, both ways
    net.sims[1]->set_conditions(dead);
    run({ &host, &c1 }, 12);
    CHECK(!c1.session->connected());
    CHECK(host.session->remote_slots().empty());
    CHECK(host.session->server()->peer(1) != nullptr);    // ...but the host keeps the slot for him
    net.sims[0]->set_conditions(lc);
    net.sims[1]->set_conditions(lc);
    run({ &host, &c1 }, 15);
    CHECK(c1.session->connected() && c1.session->local_slot() == 1);
    CHECK(host.session->remote_slots().size() == 1);
    CHECK(c1.session->system<TransformSystem>()->unit_count() == 50);
}

// ---------------------------------------------------------------- rules
static void test_rules()
{
    printf("authority: who decides what\n");
    Authority auth;
    auth.role = Role::Client;
    auth.local_slot = 1;
    auth.versus = true;
    auth.side_of_unit = [](EntityKey k) { return key_id(k) < 100 ? kSideGermans : kSideSoviets; };
    auth.side_of_slot = { { 0, kSideGermans }, { 1, kSideSoviets } };
    EntityKey mine = make_key(ENTITY_VEHICLE, 150), theirs = make_key(ENTITY_VEHICLE, 50);
    auth.phase = Phase::Deployment;
    CHECK(auth.gate(mine) == Verdict::RunAndReplicate);    // versus deployment: each places his own units
    CHECK(auth.gate(theirs) == Verdict::Drop);
    auth.phase = Phase::Battle;
    CHECK(auth.gate(mine) == Verdict::Drop);               // in battle the host decides everything
    {
        Authority::Injecting replaying;
        CHECK(auth.gate(mine) == Verdict::RunLocal);       // the host's outcome replayed through the engine
    }
    CHECK(auth.gate() == Verdict::Drop);

    // co-op: everyone commands the host's side; versus: unknown sides are refused to joining players
    Authority coop;
    coop.versus = false;
    coop.side_of_unit = [](EntityKey k) { return key_id(k) < 100 ? kSideGermans : 0u; };
    coop.assign_sides(kSideGermans, kSideSoviets, { 1, 2 });
    CHECK(coop.commands(2, theirs) && coop.commands(0, theirs));
    CHECK(coop.commands(2, make_key(ENTITY_VEHICLE, 200)));    // side unknown: allowed in co-op
    CHECK(coop.commander_of(theirs) == kNoSlot);               // several players command it
    auth.side_of_unit = [](EntityKey) { return 0u; };
    CHECK(!auth.commands(1, mine) && auth.commands(0, mine));
}

static void test_gamedb()
{
    printf("game database\n");
    std::vector<int> p = parse_pattern("48 8B ?? 24 ?");
    CHECK(p.size() == 5 && p[0] == 0x48 && p[2] == -1 && p[4] == -1);
    u8 code[] = { 0x48, 0x8b, 0x05, 0x24, 0x10 };
    CHECK(bytes_match(code, p));
    code[3] = 0x25;
    CHECK(!bytes_match(code, p));

    // recognise "the game" by kernel32's stamp, then read a layout and find a code site by pattern in it
    HMODULE k32 = GetModuleHandleA("kernel32.dll");
    char text[1024];
    sprintf_s(text, "[build.testbuild]\nlayout = L\nkernel32.dll = %08x\n[layout.L]\nunit.pos = 0x1c0\n"
                    "[code.k32_header]\nmodule = kernel32.dll\npattern = 4D 5A\nlength = 14\n", module_stamp(k32));
    GameDb db;
    db.load_text(text);
    CHECK(db.detect(false) && db.build() == "testbuild");
    CHECK(db.field("unit.pos") == 0x1c0);
    CHECK(!db.has_field("unit.missing"));
    CodeSite site = db.code("k32_header");
    CHECK(!site.address && !site.problem.empty());         // "MZ" is not in an executable section
    CHECK(!db.code("not_there").address);

    // a layout built on another; per-layout expect lines; an rva whose bytes do not match is refused
    const u8 *base = (const u8 *)k32;
    auto *nt = (const IMAGE_NT_HEADERS *)(base + ((const IMAGE_DOS_HEADER *)base)->e_lfanew);
    const u8 *entry = base + nt->OptionalHeader.AddressOfEntryPoint;
    char hex[64] = "", wrong[64] = "";
    for (int i = 0; i < 4; i++) {
        sprintf_s(hex + i * 3, 4, "%02X ", entry[i]);
        sprintf_s(wrong + i * 3, 4, "%02X ", (u8)(entry[i] ^ 0xff));
    }
    char text2[2048];
    sprintf_s(text2, "[build.b2]\nlayout = child\nkernel32.dll = %08x\n[layout.parent]\nunit.pos = 0x1c0\nsquad.size = 0x560\n"
                     "[layout.child]\nbase = parent\nsquad.size = 0x580\n"
                     "[code.entry]\nmodule = kernel32.dll\nrva.b2 = 0x%lx\nexpect = %s\nexpect.child = %s\nlength = 14\n"
                     "[code.entry_parent_bytes]\nmodule = kernel32.dll\nrva.b2 = 0x%lx\nexpect.parent = %s\nlength = 14\n",
              module_stamp(k32), nt->OptionalHeader.AddressOfEntryPoint, wrong, hex, nt->OptionalHeader.AddressOfEntryPoint, wrong);
    GameDb db2;
    db2.load_text(text2);
    CHECK(db2.detect(false));
    CHECK(db2.field("unit.pos") == 0x1c0 && db2.field("squad.size") == 0x580);   // inherited, and overridden
    CHECK(db2.code("entry").address == entry);                                     // expect.child wins over expect
    CHECK(!db2.code("entry_parent_bytes").address);                                // the base layout's expect applies too

    // which build: a program loads only some of the game's modules (the menu program no battle modules) - those not
    // loaded are not held against it; base_shell and base_main always say which build it is. (Up to 0.5.0 every listed
    // module had to be loaded: the real game was never recognised, and ran as an unknown build with the beta's layout.)
    Config builds;
    builds.load_string("[build.new]\nlayout = 2026\nbase_shell.codelib = 6b01a91e\nbase_main.codelib = 6b01a90b\n"
                       "adv_game.codelib = 6b01a9e6\nadv_opgame.codelib = 6b01a9c5\n"
                       "[build.beta]\nlayout = 2026n\nbase_shell.codelib = 6b03951a\nbase_main.codelib = 6b039504\n"
                       "adv_game.codelib = 6b0395db\nadv_opgame.codelib = 6b0395bb\n");
    std::map<std::string, u32> loaded;
    StampOf stamp_of = [&](const std::string &m, u32 &s) {
        auto it = loaded.find(m);
        if (it == loaded.end()) return false;
        s = it->second;
        return true;
    };
    std::string skipped, nearest;
    loaded = { { "base_shell.codelib", 0x6b01a91e }, { "base_main.codelib", 0x6b01a90b }, { "adv_opgame.codelib", 0x6b01a9c5 } };
    CHECK(match_build(builds, stamp_of, &skipped, &nearest) == "new" && skipped == "adv_game.codelib");    // the menu program
    loaded = { { "base_shell.codelib", 0x6b01a91e }, { "base_main.codelib", 0x6b01a90b }, { "adv_game.codelib", 0x6b01a9e6 } };
    CHECK(match_build(builds, stamp_of) == "new");                                                         // a battle
    loaded = { { "base_shell.codelib", 0x6b03951a }, { "base_main.codelib", 0x6b039504 }, { "adv_game.codelib", 0x6b0395db },
               { "adv_opgame.codelib", 0x6b0395bb } };
    CHECK(match_build(builds, stamp_of) == "beta");
    loaded = { { "base_shell.codelib", 0x6b01a91e }, { "base_main.codelib", 0x6b01a90b }, { "adv_game.codelib", 0x6b1af111 } };
    nearest.clear();
    CHECK(match_build(builds, stamp_of, nullptr, &nearest).empty());                    // one module of it changed
    CHECK(nearest.find("adv_game.codelib is 6b1af111, not 6b01a9e6") != std::string::npos);
    loaded = { { "base_shell.codelib", 0x6b1af0fe }, { "base_main.codelib", 0x6b1af0e2 } };
    CHECK(match_build(builds, stamp_of).empty());                                       // a new build
    loaded = { { "adv_game.codelib", 0x6b01a9e6 } };
    CHECK(match_build(builds, stamp_of).empty());                                       // base_shell missing: never taken
    loaded.clear();
    CHECK(match_build(builds, stamp_of).empty());
}

// ---------------------------------------------------------------- orders
static Order move_order(const std::vector<EntityKey> &units, float x, float z)
{
    Order o;
    o.kind = OrderKind::Issue;
    o.units = units;
    float rec[12] = { x, 10, z, 1, 1, 0, 0, 0, 0, 0, 0, 0 };
    memcpy(o.issue.record, rec, 48);
    u32 kind = 0;                                  // move
    memcpy(o.issue.record + 0x28, &kind, 4);
    o.issue.has_settings = true;
    for (int i = 0; i < 20; i++) o.issue.settings[i] = (u8)i;
    o.issue.queue = true;
    return o;
}

static void test_order_messages()
{
    printf("orders: encoding and form checks\n");
    std::vector<EntityKey> squad;
    for (u32 i = 0; i < 12; i++) squad.push_back(make_key(i % 3 ? ENTITY_SOLDIER : ENTITY_VEHICLE, 0x1a40 + i));
    Order o = move_order(squad, 1234.5f, -987.25f);
    o.serial = 77;
    EntityKey target = make_key(ENTITY_VEHICLE, 0x2b07);
    memcpy(o.issue.record + 16, &target, 8);        // word 2 names a unit
    o.issue.unit_words = 1u << 2;
    o.issue.reverse = true;
    std::vector<u8> bytes = encode(o);
    printf("  a 12-unit move order: %zu bytes (MiusPlayer: 2 records of 220 bytes)\n", bytes.size());
    CHECK(bytes.size() < 120);
    Order back;
    CHECK(decode(bytes, back));
    CHECK(back.serial == 77 && back.kind == OrderKind::Issue && back.units == squad);
    CHECK(!memcmp(back.issue.record, o.issue.record, 48) && back.issue.unit_words == 4 && back.issue.reverse && back.issue.queue);
    CHECK(back.issue.has_settings && !memcmp(back.issue.settings, o.issue.settings, 20) && back.issue.arg == -1);

    Order g;
    g.kind = OrderKind::GroundTarget;
    g.units = { make_key(ENTITY_VEHICLE, 5) };
    g.aim.point[0] = 100; g.aim.point[2] = 200; g.aim.vec[0] = 1;
    g.aim.tag = 3;
    Order gb;
    CHECK(decode(encode(g), gb) && gb.aim.point[2] == 200 && gb.aim.tag == 3);

    Order s;
    s.kind = OrderKind::Support;
    s.support.squad = 0x1a40;
    s.support.rounds = 12;
    s.support.flags = 0x100000001ull;
    s.support.strip[4] = 55;
    Order sb;
    CHECK(decode(encode(s), sb) && sb.support.squad == 0x1a40 && sb.support.rounds == 12 && sb.support.flags == 0x100000001ull &&
          sb.support.strip[4] == 55);

    // form checks: what never reaches the engine
    CHECK(OrderSystem::check_form(o) == OrderRefusal::None);
    Order bad = o;
    u32 kind = 99;
    memcpy(bad.issue.record + 0x28, &kind, 4);
    CHECK(OrderSystem::check_form(bad) == OrderRefusal::Malformed);       // an order kind the engine does not have
    bad = o;
    float off_map = 1e9f;
    memcpy(bad.issue.record, &off_map, 4);
    CHECK(OrderSystem::check_form(bad) == OrderRefusal::Malformed);       // a place far off every map
    bad = o;
    bad.units.clear();
    CHECK(OrderSystem::check_form(bad) == OrderRefusal::Malformed);
    bad = o;
    float nan = std::nanf("");
    memcpy(bad.issue.record + 4, &nan, 4);
    CHECK(OrderSystem::check_form(bad) == OrderRefusal::Malformed);   // the record is raw bytes: the form check finds NaN
    Order nan_aim = g;
    nan_aim.aim.point[1] = nan;
    CHECK(!decode(encode(nan_aim), gb));           // a float field with NaN does not even decode
}

// A tiny AZCF writer: gamespec, squads, units - enough for the reader and the mirror.
static std::vector<u8> make_battle_file(const std::vector<std::pair<u32, std::pair<u32, u32>>> &squads, const std::vector<std::string> &unit_names,
                                        const std::vector<std::string> &models = {})
{
    std::vector<u8> b(0x40 + 3 * 0x80, 0);
    memcpy(b.data(), "AZCF", 4);
    auto put32 = [&](size_t o, u32 v) { memcpy(b.data() + o, &v, 4); };
    put32(4, 3);
    put32(8, 0x40);
    auto node = [&](int i, const char *name, u32 type, u32 cols, u32 rows) {
        size_t o = 0x40 + i * 0x80;
        strcpy_s((char *)b.data() + o, 0x20, name);
        put32(o + 0x20, type);
        put32(o + 0x24, cols);
        put32(o + 0x28, rows);
        put32(o + 0x30, (u32)b.size());
    };
    auto cell = [&](u32 value, u32 kind, u32 str = 0) {
        size_t o = b.size();
        b.resize(o + 0x20, 0);
        put32(o, value);
        put32(o + 4, str);
        put32(o + 16, kind);
    };
    node(0, "i_gamespec:gamespec", 1, 1, 2);
    const char *fields[2] = { "user_side", "enemy_side" };
    u32 values[2] = { kSideGermans, kSideSoviets };
    for (int i = 0; i < 2; i++) {
        cell(values[i], 4);
        size_t o = b.size();
        b.resize(o + 0x20, 0);
        strcpy_s((char *)b.data() + o, 0x20, fields[i]);
    }
    node(1, "squads", 2, 4, (u32)squads.size());
    for (auto &s : squads) { cell(0, 4); cell(s.first, 4); cell(s.second.first, 4); cell(s.second.second, 4); }
    const size_t cols = models.empty() ? 1 : 3;            // (name, a number, model)
    node(2, "units", 2, (u32)cols, (u32)unit_names.size());
    size_t first_cell = b.size();
    for (size_t i = 0; i < unit_names.size(); i++)
        for (size_t c = 0; c < cols; c++) cell(0, c == 1 ? 4 : 2);
    auto text = [&](size_t at, const std::string &t) {
        put32(first_cell + at * 0x20 + 4, (u32)b.size());
        b.insert(b.end(), t.begin(), t.end());
        b.push_back(0);
    };
    for (size_t i = 0; i < unit_names.size(); i++) {
        text(i * cols, unit_names[i]);
        if (cols == 3) text(i * cols + 2, models[i]);
    }
    return b;
}

static void test_battle_file()
{
    printf("battle description: sides, mirror, hostile files\n");
    std::vector<u8> file = make_battle_file({ { 0x20, { kSideGermans, kTagUser } }, { 0x40, { kSideSoviets, kTagEnemy } } },
                                            { "i_techn:tec_00000020", "i_human:hum_00000021", "i_human:hum_00000041" });
    BattleFile bf;
    CHECK(bf.parse(file));
    CHECK(bf.user_side == kSideGermans && bf.enemy_side == kSideSoviets && bf.units.size() == 3);
    CHECK(bf.side_of(make_key(ENTITY_VEHICLE, 0x20)) == kSideGermans);
    CHECK(bf.side_of(make_key(ENTITY_SOLDIER, 0x41)) == kSideSoviets);
    CHECK(bf.units[make_key(ENTITY_SOLDIER, 0x21)].tag == kTagUser);

    std::vector<u8> mirrored = file;
    CHECK(BattleFile::mirror(mirrored));
    BattleFile mb;
    CHECK(mb.parse(mirrored));
    CHECK(mb.user_side == kSideSoviets && mb.enemy_side == kSideGermans);
    CHECK(mb.units[make_key(ENTITY_SOLDIER, 0x41)].tag == kTagUser && mb.units[make_key(ENTITY_SOLDIER, 0x21)].tag == kTagEnemy);
    CHECK(mb.side_of(make_key(ENTITY_SOLDIER, 0x41)) == kSideSoviets);   // ids and sides do not move

    // an operation's battle made before the command tags went back: 'USER' on both sides. Put right for the host, and
    // turned round for the other player it is the same as from a right one (it could not be turned round at all)
    std::vector<u8> both = make_battle_file({ { 0x20, { kSideGermans, kTagUser } }, { 0x40, { kSideSoviets, kTagUser } } },
                                            { "i_techn:tec_00000020", "i_human:hum_00000021", "i_human:hum_00000041" });
    std::vector<u8> both_mirrored = both, right = both;
    CHECK(BattleFile::mirror(both_mirrored) && both_mirrored == mirrored);
    CHECK(BattleFile::opponent_not_user(right) == 1 && right == file);
    CHECK(BattleFile::opponent_not_user(right) == 0 && right == file);       // a right one stays as it is

    // cut short, or with offsets pointing anywhere: refused or partial, never a crash
    std::mt19937 rng(3);
    for (int i = 0; i < 300; i++) {
        std::vector<u8> junk = file;
        junk.resize(rng() % junk.size());
        for (int k = 0; k < 8 && !junk.empty(); k++) junk[rng() % junk.size()] = (u8)rng();
        BattleFile j;
        j.parse(junk);
        BattleFile::opponent_not_user(junk);
    }
    CHECK(true);
}

struct RecordingExecutor : IOrderExecutor {
    std::vector<std::pair<Order, std::vector<EntityKey>>> done;
    bool always_replay = true;
    Outcome execute(const Order &o, const std::vector<EntityKey> &units) override
    {
        always_replay = always_replay && Authority::injecting_depth() > 0;
        done.push_back({ o, units });
        Outcome r;
        r.ok = true;
        r.units_done = (u16)units.size();
        return r;
    }
};

static std::vector<EntityKey> squad_of(MockWorld &w, u32 squad)
{
    std::vector<EntityKey> out;
    for (auto &u : w.units) if (key_id(u.first) >> 5 == squad) out.push_back(u.first);
    return out;
}

static void test_orders_session()
{
    printf("orders: versus, host + 2 joining players (Soviets), 60 ms one way, 5%% loss\n");
    g_now = 0;
    Net net;
    LinkConditions lc;
    lc.latency = 0.06;
    lc.loss = 0.05;
    Game host = make_game(net, 1, Role::Host, lc, 200, 0, true);
    Game c1 = make_game(net, 2, Role::Client, lc, 200, 201, true);
    Game c2 = make_game(net, 3, Role::Client, lc, 200, 202, true);
    RecordingExecutor exec;
    host.session->system<OrderSystem>()->set_executor(&exec);
    std::vector<OrderResultMsg> results1;
    c1.session->system<OrderSystem>()->on_result = [&](const OrderResultMsg &r) { results1.push_back(r); };
    host.session->set_phase(Phase::Battle);
    run({ &host, &c1, &c2 }, 3);
    CHECK(c1.session->connected() && c2.session->connected());
    OrderSystem *o1 = c1.session->system<OrderSystem>(), *o2 = c2.session->system<OrderSystem>();
    std::vector<EntityKey> soviet = squad_of(*host.world, 1), german = squad_of(*host.world, 0), soviet3 = squad_of(*host.world, 3);

    // 1. his own squad: carried out with every unit; a unit named in the record arrives as its key
    Order mv = move_order(soviet, 500, 600);
    memcpy(mv.issue.record + 16, &soviet3[0], 8);
    mv.issue.unit_words = 1u << 2;
    CHECK(o1->submit(*c1.session, mv));
    // 2. his squad and an enemy squad: only his units leave his game
    std::vector<EntityKey> mixed = soviet3;
    mixed.insert(mixed.end(), german.begin(), german.end());
    CHECK(o1->submit(*c1.session, move_order(mixed, 1, 2)));
    // 3. only enemy units: not even sent
    CHECK(!o1->submit(*c1.session, move_order(german, 1, 2)));
    // 4. a modified client sending enemy units anyway: the host refuses
    Order forged = move_order(german, 1, 2);
    forged.serial = 9001;
    c1.session->send_msg(kHostSlot, CH_EVENTS, MSG_ORDER, forged);
    // 5. garbage as an order
    std::vector<u8> junk = { 1, 2, 3 };
    c1.session->send(kHostSlot, CH_EVENTS, MSG_ORDER, junk);
    // 6. off-map support: for his squad, and for an enemy squad (forged)
    Order sup;
    sup.kind = OrderKind::Support;
    sup.support.squad = 3 << 5;
    sup.support.rounds = 8;
    CHECK(o1->submit(*c1.session, sup));
    Order sup_forged = sup;
    sup_forged.support.squad = 2 << 5;
    sup_forged.serial = 9002;
    c1.session->send_msg(kHostSlot, CH_EVENTS, MSG_ORDER, sup_forged);
    // 7. the other joining player's ground target
    Order gt;
    gt.kind = OrderKind::GroundTarget;
    gt.units = squad_of(*c2.world, 5);
    gt.aim.point[0] = 300;
    CHECK(o2->submit(*c2.session, gt));
    run({ &host, &c1, &c2 }, 2);

    CHECK(exec.done.size() == 4);
    CHECK(exec.always_replay);                       // the engine call happens inside Authority::Injecting
    if (exec.done.size() == 4) {
        // one player's orders keep their order; the other player's may come in between
        std::vector<std::pair<Order, std::vector<EntityKey>>> from1, from2;
        for (auto &d : exec.done) (d.first.kind == OrderKind::GroundTarget ? from2 : from1).push_back(d);
        CHECK(from1.size() == 3 && from2.size() == 1);
        if (from1.size() == 3 && from2.size() == 1) {
            CHECK(from1[0].second == soviet && from1[0].first.issue.unit_words == 4);
            EntityKey named;
            memcpy(&named, from1[0].first.issue.record + 16, 8);
            CHECK(named == soviet3[0]);
            CHECK(from1[1].second == soviet3);         // the German units never left the joining game
            CHECK(from1[2].first.kind == OrderKind::Support && from1[2].first.support.squad == (3u << 5));
            CHECK(from2[0].second == squad_of(*host.world, 5));
        }
    }
    int refused_not_his = 0, malformed = 0, done_ok = 0;
    for (auto &r : results1) {
        if (r.refused == OrderRefusal::NotYourUnits) refused_not_his++;
        if (r.refused == OrderRefusal::Malformed) malformed++;
        if (r.refused == OrderRefusal::None) done_ok++;
    }
    printf("  client 1: %d carried out, %d refused as not his, %d malformed\n", done_ok, refused_not_his, malformed);
    CHECK(done_ok == 3 && refused_not_his == 2 && malformed == 1);

    // 8. flooding: 300 orders at once, most refused, the line keeps working
    results1.clear();
    for (int i = 0; i < 300; i++) o1->submit(*c1.session, move_order(soviet, (float)i, 0));
    run({ &host, &c1, &c2 }, 3);
    int too_many = 0;
    for (auto &r : results1) if (r.refused == OrderRefusal::TooMany) too_many++;
    printf("  300 orders at once: %zu answered, %d refused as too many\n", results1.size(), too_many);
    CHECK(results1.size() == 300);
    CHECK(too_many >= 200 && too_many <= 245);
    // serials of carried-out orders arrive at the engine in the order they were given
    bool ordered = true;
    for (size_t i = 1; i < exec.done.size(); i++)
        if (exec.done[i].first.kind == OrderKind::Issue && exec.done[i - 1].first.kind == OrderKind::Issue && exec.done[i].first.serial < exec.done[i - 1].first.serial)
            ordered = false;
    CHECK(ordered);

    // 9. outside a battle the host refuses
    host.session->set_phase(Phase::Over);
    run({ &host, &c1, &c2 }, 1);
    results1.clear();
    run({ &host, &c1, &c2 }, 1);
    CHECK(o1->submit(*c1.session, move_order(soviet, 1, 1)));
    run({ &host, &c1, &c2 }, 1);
    CHECK(results1.size() == 1 && results1[0].refused == OrderRefusal::NotInBattle);

    printf("orders: co-op, the joining player commands the host's side\n");
    g_now = 0;
    Net net2;
    Game h2 = make_game(net2, 1, Role::Host, lc, 100, 0, false);
    Game j2 = make_game(net2, 2, Role::Client, lc, 100, 301, false);
    RecordingExecutor exec2;
    h2.session->system<OrderSystem>()->set_executor(&exec2);
    h2.session->set_phase(Phase::Battle);
    run({ &h2, &j2 }, 3);
    CHECK(j2.session->system<OrderSystem>()->submit(*j2.session, move_order(squad_of(*h2.world, 0), 5, 5)));
    run({ &h2, &j2 }, 2);
    CHECK(exec2.done.size() == 1 && exec2.done[0].second == squad_of(*h2.world, 0));
}

// ---------------------------------------------------------------- shots
static ShotEvent launch_event(u32 i, u32 ammo, EntityKey shooter)
{
    ShotEvent e;
    e.kind = ShotKind::Launch;
    e.ammo = ammo;
    e.weapon = ammo + 1;
    e.check.two[0] = 0.5f + (float)(ammo % 7);
    e.check.two[1] = 800;
    e.check.code = 0x4c4c4548 + ammo;
    e.shooter = shooter;
    e.flags = 1;
    e.arg6 = i;
    e.has_pos = true;
    float place[4] = { 100.0f + i, 2.5f, -40.0f - i, 1 };
    memcpy(e.pos, place, 16);
    float rec[kLaunchRecord / 4] = {};
    rec[0] = place[0]; rec[1] = 3.1f; rec[2] = place[2]; rec[3] = 1;        // place
    rec[4] = 0.6f; rec[5] = 0.02f; rec[6] = 0.8f;                           // direction
    rec[12] = 720;                                                          // speed
    u32 side = kSideGermans, count = 1;
    memcpy(&rec[0x68 / 4], &side, 4);
    memcpy(&rec[0x70 / 4], &count, 4);
    memcpy(e.record, rec, kLaunchRecord);
    return e;
}

static void test_shot_messages()
{
    printf("shots: encoding\n");
    ShotsMsg m;
    m.events.push_back(launch_event(7, 1234, make_key(ENTITY_VEHICLE, 0x1a40)));
    m.events[0].time_ms = 61234;
    ShotEvent x;
    x.kind = ShotKind::Explosion;
    x.time_ms = 61240;
    x.weapon = 55;
    x.ammo = 56;
    x.check.code = 9;
    x.shooter = make_key(ENTITY_VEHICLE, 0x1a41);
    float place[4] = { 10, 20, 30, 1 };
    memcpy(x.record, place, 16);
    m.events.push_back(x);
    ShotEvent f;
    f.kind = ShotKind::Flare;
    f.time_ms = 61300;
    f.pos[0] = 300; f.pos[1] = 2; f.pos[2] = -300;
    f.dir[1] = 35;
    f.flare_kind = 4;
    f.side = kSideSoviets;
    f.flare_arg = -1;
    f.has_params = true;
    f.params[3] = 0x42;
    m.events.push_back(f);
    ShotsMsg single;
    single.events.push_back(m.events[0]);
    std::vector<u8> one = encode(single), bytes = encode(m);
    printf("  one launch: %zu bytes (MiusPlayer: 220); launch + explosion + flare: %zu bytes\n", one.size(), bytes.size());
    CHECK(one.size() < 110);
    ShotsMsg back;
    CHECK(decode(bytes, back) && back.events.size() == 3);
    if (back.events.size() == 3) {
        const ShotEvent &l = back.events[0];
        CHECK(l.time_ms == 61234 && l.ammo == 1234 && l.weapon == 1235 && l.desc3 == kNoDesc && l.check == m.events[0].check);
        CHECK(l.shooter == m.events[0].shooter && !l.obj2 && l.arg6 == 7 && l.has_pos && !memcmp(l.pos, m.events[0].pos, 16));
        CHECK(!memcmp(l.record, m.events[0].record, kLaunchRecord));
        const ShotEvent &e = back.events[1];
        CHECK(e.kind == ShotKind::Explosion && e.time_ms == 61240 && e.weapon == 55 && e.ammo == 56 && e.check.code == 9 && !memcmp(e.record, place, 16));
        const ShotEvent &g = back.events[2];
        CHECK(g.kind == ShotKind::Flare && g.pos[2] == -300 && g.dir[1] == 35 && g.side == kSideSoviets && g.flare_arg == -1 && g.has_params && g.params[3] == 0x42);
    }
    // anything at all as a message: read or refused, never a crash
    std::mt19937 rng(11);
    int read = 0;
    for (int i = 0; i < 2000; i++) {
        std::vector<u8> junk(rng() % 300);
        for (auto &b : junk) b = (u8)rng();
        ShotsMsg j;
        if (decode(junk, j)) read++;
    }
    printf("  2000 random messages: %d read as shots (the stream has no checksum of its own: the connection's seal is that)\n", read);
    CHECK(true);
}

// Descriptions as two games of one operation battle register them: the same runs (one per kind of unit), the runs in
// another order. Every other description looks different in each game; every 17th looks like many others.
struct DescGame {
    std::vector<DescEntry> table;
    std::unordered_map<u32, u32> id_of;       // identity -> this game's number
    std::unordered_map<u32, u32> identity;    // number -> identity
};

static u32 mix32(u32 x)
{
    x ^= x >> 16; x *= 0x7feb352d; x ^= x >> 15; x *= 0x846ca68b; x ^= x >> 16;
    return x | 1;
}

static DescGame make_desc_game(const std::vector<std::vector<u32>> &runs, const std::vector<int> &order, u32 seed)
{
    DescGame g;
    u32 id = 1;
    for (int r : order)
        for (u32 ident : runs[r]) {
            DescEntry e;
            e.id = id++;
            e.fingerprint = ident % 17 == 0 ? 0xc0ffee : ident % 2 ? mix32(mix32(ident) ^ (seed * 0x9e3779b9u)) : mix32(ident);
            g.table.push_back(e);
            g.id_of[ident] = e.id;
            g.identity[e.id] = ident;
        }
    return g;
}

static std::vector<std::vector<u32>> make_runs(std::mt19937 &rng, int count)
{
    std::vector<std::vector<u32>> runs(count);
    u32 ident = 1;
    for (auto &r : runs) for (u32 n = 10 + rng() % 110; n; n--) r.push_back(ident++);
    return runs;
}

static void test_number_match()
{
    printf("numbers: matching two operation games' descriptions\n");
    std::mt19937 rng(5);
    auto runs = make_runs(rng, 40);
    std::vector<int> host_order(runs.size()), client_order;
    for (size_t i = 0; i < runs.size(); i++) host_order[i] = (int)i;
    client_order = host_order;
    std::shuffle(client_order.begin(), client_order.end(), rng);
    DescGame host = make_desc_game(runs, host_order, 111), client = make_desc_game(runs, client_order, 222);
    MatchStats st;
    auto map = match_numbers(host.table, client.table, &st);
    size_t right = 0, wrong = 0;
    for (auto &e : host.table) {
        auto it = map.find(e.id);
        if (it == map.end()) continue;
        if (it->second == client.id_of[host.identity[e.id]]) right++;
        else wrong++;
    }
    printf("  %zu descriptions: %zu right, %zu wrong, %u not placed (%u anchors, %u by place); same number before: %u\n",
           host.table.size(), right, wrong, st.lost, st.anchors, st.by_place, st.same);
    CHECK(right >= host.table.size() * 95 / 100);
    CHECK(wrong <= host.table.size() / 50);
    // the same order in both games (a skirmish): every number is its own
    auto same = match_numbers(host.table, host.table, &st);
    size_t own = 0;
    for (auto &p : same) if (p.first == p.second) own++;
    CHECK(own == host.table.size());
    DescTableMsg t;
    t.generation = 3;
    t.entries = host.table;
    std::vector<u8> bytes = encode(t);
    DescTableMsg tb;
    CHECK(decode(bytes, tb) && tb.entries.size() == host.table.size() && tb.entries.back().id == host.table.back().id &&
          tb.entries[5].fingerprint == host.table[5].fingerprint);
    printf("  the table: %zu bytes for %zu descriptions\n", bytes.size(), host.table.size());
}

struct RecordingShots : IShotExecutor {
    std::vector<ShotEvent> got;
    bool always_replay = true;
    Result replay(const ShotEvent &e) override
    {
        always_replay = always_replay && Authority::injecting_depth() > 0;
        got.push_back(e);
        return Result::Done;
    }
};

static void test_shots_session()
{
    printf("shots: host + 2 joining games, 50 ms one way, 5%% loss, descriptions numbered differently\n");
    g_now = 0;
    Net net;
    LinkConditions lc;
    lc.latency = 0.05;
    lc.loss = 0.05;
    Game host = make_game(net, 1, Role::Host, lc, 120, 0);
    Game c1 = make_game(net, 2, Role::Client, lc, 120, 401);
    Game c2 = make_game(net, 3, Role::Client, lc, 120, 402);
    std::mt19937 rng(9);
    auto runs = make_runs(rng, 30);
    std::vector<int> order(runs.size());
    for (size_t i = 0; i < runs.size(); i++) order[i] = (int)i;
    DescGame dh = make_desc_game(runs, order, 1);
    std::shuffle(order.begin(), order.end(), rng);
    DescGame d1 = make_desc_game(runs, order, 2);
    std::shuffle(order.begin(), order.end(), rng);
    DescGame d2 = make_desc_game(runs, order, 3);
    host.world->descs = dh.table;
    c1.world->descs = d1.table;
    c2.world->descs = d2.table;
    RecordingShots e1, e2;
    ShotSystem *hs = host.session->system<ShotSystem>(), *s1 = c1.session->system<ShotSystem>();
    s1->set_executor(&e1);
    c2.session->system<ShotSystem>()->set_executor(&e2);
    EntityKey unit = make_key(ENTITY_VEHICLE, 1);

    // who fires: before it has a host a joining game fires for itself
    CHECK(s1->verdict(*c1.session, unit) == Verdict::RunLocal);
    host.session->set_phase(Phase::Battle);
    run({ &host, &c1, &c2 }, 3);
    CHECK(c1.session->connected() && c2.session->connected());
    CHECK(hs->verdict(*host.session, unit) == Verdict::RunAndReplicate && hs->verdict(*host.session, 0) == Verdict::RunAndReplicate);
    CHECK(s1->verdict(*c1.session, unit) == Verdict::Drop && s1->verdict(*c1.session, 0) == Verdict::Drop);
    {
        Authority::Injecting replaying;
        CHECK(s1->verdict(*c1.session, unit) == Verdict::Drop);          // a fragment of a replayed shell: the host sends it
        CHECK(hs->verdict(*host.session, unit) == Verdict::RunAndReplicate);  // the host carrying out an order still decides
    }
    CHECK(c1.session->system<NumberSystem>()->ready() && c2.session->system<NumberSystem>()->ready());

    // 1500 events over 5 s of battle, as a heavy firefight makes them
    std::vector<u32> identities;
    std::vector<ShotEvent> sent;
    const int kEvents = 1500;
    for (int i = 0; i < kEvents; i++) {
        u32 ident = runs[rng() % runs.size()][0] + (u32)(rng() % 10);
        ShotEvent e = launch_event((u32)i, dh.id_of[ident], make_key(i % 3 ? ENTITY_SOLDIER : ENTITY_VEHICLE, 1 + rng() % 120));
        if (i % 10 == 3) { e.kind = ShotKind::Explosion; e.shooter = 0; }
        if (i % 10 == 7) { e.kind = ShotKind::Flare; e.flare_arg = i; }
        identities.push_back(ident);
        sent.push_back(e);
    }
    // a joining game cannot make shots: what it sends is not taken
    ShotsMsg forged;
    forged.events.push_back(sent[0]);
    c1.session->send_msg(kHostSlot, CH_EVENTS, MSG_SHOTS, forged);
    size_t at = 0;
    for (int frame = 0; frame < 300; frame++) {
        for (int k = 0; k < kEvents / 300; k++, at++) {
            sent[at].time_ms = (u32)(host.world->sim_time() * 1000);
            hs->record(*host.session, sent[at]);
        }
        run({ &host, &c1, &c2 }, 1.0 / 60);
    }
    run({ &host, &c1, &c2 }, 3);

    CHECK(hs->stats().not_from_host == 1);
    CHECK(e1.got.size() == (size_t)kEvents && e2.got.size() == (size_t)kEvents);
    CHECK(e1.always_replay && e2.always_replay);
    for (auto *pair : { &e1, &e2 }) {
        DescGame &mine = pair == &e1 ? d1 : d2;
        bool in_order = true, same_values = true;
        size_t right = 0, launches = 0;
        for (size_t i = 0; i < pair->got.size() && i < sent.size(); i++) {
            const ShotEvent &g = pair->got[i], &s = sent[i];
            if (g.kind != s.kind) in_order = false;
            else if (g.kind == ShotKind::Flare ? g.flare_arg != s.flare_arg
                     : g.kind == ShotKind::Explosion ? memcmp(g.record, s.record, kExplosionDesc1) != 0
                     : g.arg6 != s.arg6)
                in_order = false;
            if (g.kind == ShotKind::Launch) {
                launches++;
                if (g.shooter != s.shooter || memcmp(g.record, s.record, kLaunchRecord) || g.check != s.check) same_values = false;
                if (g.ammo == mine.id_of[identities[i]]) right++;
            }
        }
        CHECK(in_order && same_values);
        printf("  joining game %d: %zu events in the host's order; ammunition numbers right after translation: %zu of %zu launches\n",
               pair == &e1 ? 1 : 2, pair->got.size(), right, launches);
        CHECK(right >= launches * 95 / 100);
    }
    const ShotSystem::Stats &st = hs->stats();
    printf("  host: %llu events in %llu bytes (%.1f a shot)\n", st.sent_events, st.sent_bytes, (double)st.sent_bytes / (st.sent_events ? st.sent_events : 1));
    CHECK(st.sent_events == (u64)kEvents);           // (each event once, to every joining game)
}

// ---------------------------------------------------------------- hits
static HitEvent hit_event(u32 i, EntityKey unit, u32 ammo)
{
    HitEvent h;
    h.unit = unit;
    h.vehicle = key_kind(unit) == ENTITY_VEHICLE;
    h.kind = 2;
    h.number = i;
    h.seed = 0x9e3779b9u * (i + 1);
    h.local = true;
    float v[12] = { 0.4f, 1.1f, -1.9f, 1, 0, 0, 1, 0, 0.7f, 0, 0.7f, 0 };     // place, direction, normal in the unit's frame
    memcpy(h.numbers, v, sizeof v);
    float strike[4] = { 0.0762f, 615, 42, 0.3f };                            // calibre, speed, what went through ...
    memcpy(h.numbers + 0x30, strike, sizeof strike);
    h.part = i % 3 == 0 ? PartRef::None : i % 3 == 1 ? PartRef::Index : PartRef::Raw;
    h.part_index = 5;
    h.part_value = h.part == PartRef::Index ? 0x123 : 0x5c0d;
    h.ammo = ammo;
    h.desc2 = ammo + 1;
    h.check.two[0] = 1.5f;
    h.check.code = 0x7777;
    h.attacker = make_key(ENTITY_VEHICLE, 1);
    h.shooter = make_key(ENTITY_VEHICLE, 1);
    return h;
}

static void test_hit_messages()
{
    printf("hits: encoding\n");
    HitsMsg m;
    for (u32 i = 0; i < 3; i++) m.hits.push_back(hit_event(i, make_key(ENTITY_SOLDIER, 0x1a41 + i), 300 + i));
    HitsMsg one;
    one.hits.push_back(m.hits[1]);
    std::vector<u8> b1 = encode(one), b3 = encode(m);
    printf("  one hit: %zu bytes (MiusPlayer: 220); three: %zu\n", b1.size(), b3.size());
    CHECK(b1.size() < 100);
    HitsMsg back;
    CHECK(decode(b3, back) && back.hits.size() == 3);
    if (back.hits.size() == 3)
        for (int i = 0; i < 3; i++) {
            const HitEvent &a = m.hits[i], &b = back.hits[i];
            CHECK(a.unit == b.unit && a.vehicle == b.vehicle && a.kind == b.kind && a.number == b.number && a.seed == b.seed && b.local);
            CHECK(!memcmp(a.numbers, b.numbers, kHitNumbers) && a.part == b.part && a.ammo == b.ammo && a.desc2 == b.desc2 && a.check == b.check);
            CHECK(b.attacker == a.attacker && b.shooter == a.shooter);
            if (a.part != PartRef::None) CHECK(b.part_value == a.part_value);
            if (a.part == PartRef::Index) CHECK(b.part_index == 5);
        }
    ConditionsMsg c;
    c.entries.push_back({ make_key(ENTITY_SOLDIER, 2), 0.0999f });
    c.entries.push_back({ make_key(ENTITY_SOLDIER, 3), 0.95f });
    ConditionsMsg cb;
    CHECK(decode(encode(c), cb) && cb.entries.size() == 2 && cb.entries[0].condition == 0.0999f && condition_band(cb.entries[0].condition) == 0);
    c.entries[1].condition = 7;
    CHECK(!decode(encode(c), cb));                   // no such condition
    c.entries[1].condition = std::nanf("");
    CHECK(!decode(encode(c), cb));
}

struct RecordingHits : IHitExecutor {
    MockWorld *world = nullptr;
    std::vector<HitEvent> got;
    bool always_replay = true;
    Result apply(const HitEvent &h) override
    {
        always_replay = always_replay && Authority::injecting_depth() > 0;
        got.push_back(h);
        if (!h.vehicle) world->write_condition(h.unit, 0.3f);      // as the engine's wound would
        return Result::Done;
    }
};

static void test_hits_session()
{
    printf("hits: host + 2 joining games, 60 ms one way, 5%% loss, hits from two threads\n");
    g_now = 0;
    Net net;
    LinkConditions lc;
    lc.latency = 0.06;
    lc.loss = 0.05;
    Game host = make_game(net, 1, Role::Host, lc, 90, 0);
    Game c1 = make_game(net, 2, Role::Client, lc, 90, 501);
    Game c2 = make_game(net, 3, Role::Client, lc, 90, 502);
    RecordingHits r1, r2;
    r1.world = c1.world.get();
    r2.world = c2.world.get();
    HitSystem *hh = host.session->system<HitSystem>(), *h1 = c1.session->system<HitSystem>();
    h1->set_executor(&r1);
    c2.session->system<HitSystem>()->set_executor(&r2);
    CHECK(h1->verdict() == Verdict::RunLocal);       // no host yet: this game's own battle goes on
    host.session->set_phase(Phase::Battle);
    run({ &host, &c1, &c2 }, 3);
    CHECK(c1.session->connected() && c2.session->connected());
    CHECK(hh->verdict() == Verdict::RunAndReplicate && h1->verdict() == Verdict::Drop);
    {
        Authority::Injecting replaying;
        CHECK(h1->verdict() == Verdict::Drop);       // a crew member struck inside a replayed hit: the host sends that one
    }

    // 600 hits on the simulation's thread, 400 at the same time from another one
    EntityKey wounded = make_key(ENTITY_SOLDIER, 2), healthy = make_key(ENTITY_SOLDIER, 3);
    std::thread worker([&] {
        for (u32 i = 0; i < 400; i++) {
            HitEvent h = hit_event(100000 + i, make_key(ENTITY_VEHICLE, 1 + 3 * (i % 30)), 50);
            hh->record(h);
            if (i % 50 == 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    });
    bool reverted = false;
    for (int frame = 0; frame < 300; frame++) {
        for (u32 k = 0; k < 2; k++) {
            u32 i = (u32)frame * 2 + k;
            hh->record(hit_event(i, i == 300 ? wounded : make_key(i % 2 ? ENTITY_SOLDIER : ENTITY_VEHICLE, 3 + 3 * (i % 25) - (i % 2 ? 1 : 0)), 40));
            if (i == 300) host.world->cond[wounded] = 0.3f;      // the host's own routine wounded him
        }
        run({ &host, &c1, &c2 }, 1.0 / 60);
        // once the hit has been carried out in a joining game, the soldier is never put back to unhurt there
        for (auto *r : { &r1, &r2 }) {
            bool applied = false;
            for (auto &h : r->got) if (h.unit == wounded && h.number >= 300) applied = true;      // (the ones before: no wound in the host's game)
            float c = 1;
            r->world->read_condition(wounded, c);
            if (applied && c > 0.5f) reverted = true;
        }
    }
    worker.join();
    // a joining game's soldier made different by its own simulation: the host's condition comes back next step
    c1.world->cond[healthy] = 0.05f;
    run({ &host, &c1, &c2 }, 2);
    CHECK(!reverted);
    size_t main_hits = 0;
    bool in_order = true;
    u32 last = 0;
    for (auto &h : r1.got) {
        if (h.number >= 100000) continue;
        if (main_hits && h.number != last + 1) in_order = false;
        last = h.number;
        main_hits++;
    }
    printf("  joining game 1: %zu hits carried out (%zu of the simulation thread's, in order), %zu in game 2\n", r1.got.size(), main_hits, r2.got.size());
    CHECK(r1.got.size() == 1000 && r2.got.size() == 1000 && main_hits == 600 && in_order);
    CHECK(r1.always_replay && r2.always_replay);
    float c = 0;
    CHECK(c1.world->read_condition(wounded, c) && c == 0.3f);
    CHECK(c1.world->read_condition(healthy, c) && c == 1.0f);
    CHECK(c2.world->read_condition(wounded, c) && c == 0.3f);
    const HitSystem::Stats &st = hh->stats();
    printf("  host: %llu hits in %llu bytes (%.1f a hit), %llu conditions sent\n", st.sent_hits, st.sent_bytes,
           (double)st.sent_bytes / (st.sent_hits ? st.sent_hits : 1), st.conditions_sent);

    // a player who joins later gets every soldier's condition at once
    Game c3 = make_game(net, 4, Role::Client, lc, 90, 503);
    run({ &host, &c1, &c2, &c3 }, 3);
    CHECK(c3.session->connected() && c3.world->read_condition(wounded, c) && c == 0.3f);
}

// ---------------------------------------------------------------- vehicle damage
static VehicleDamage fresh_vehicle(u32 modules = 40, u32 second = 12, u32 tracks = 2)
{
    VehicleDamage d;
    d.modules.assign(modules, 0.0f);
    d.left.assign(second, 1.0f);
    d.gone.assign(second, 0);
    d.tracks.resize(tracks);
    return d;
}

static void test_damage_messages()
{
    printf("damage: encoding\n");
    VehicleDamage a = fresh_vehicle(), b = a;
    b.modules[7] = 0.25f;
    b.modules[31] = 1.0f;
    b.left[3] = 0.4f;
    b.gone[11] = 1;
    b.buttoned = 1;
    b.tracks[1].flags[0] = 1;
    b.tracks[1].repair = 2.5f;
    DamageUpdate full = damage_diff(make_key(ENTITY_VEHICLE, 4), nullptr, b), part = damage_diff(make_key(ENTITY_VEHICLE, 4), &a, b);
    CHECK(full.full && full.modules.size() == 40 && !part.full && part.modules.size() == 2 && part.second.size() == 2);
    DamageMsg mf, mp;
    mf.vehicles.push_back(full);
    mp.vehicles.push_back(part);
    std::vector<u8> bf = encode(mf), bp = encode(mp);
    printf("  a vehicle whole: %zu bytes; two modules and two parts changed: %zu (MiusPlayer: the whole vehicle at each change)\n", bf.size(), bp.size());
    CHECK(bp.size() < 50);
    DamageMsg back;
    CHECK(decode(bf, back) && back.vehicles.size() == 1);
    VehicleDamage got;
    CHECK(!damage_apply(got, part));                 // a change for a state not here
    if (back.vehicles.size() == 1) CHECK(damage_apply(got, back.vehicles[0]));
    CHECK(decode(bp, back) && back.vehicles.size() == 1 && damage_apply(got, back.vehicles[0]));
    CHECK(got.modules == b.modules && got.left == b.left && got.gone == b.gone && got.buttoned == 1 && got.tracks.size() == 2 && got.tracks[1] == b.tracks[1]);
    VehicleDamage c = b;
    c.modules.push_back(0);                          // another model: sent whole again
    CHECK(damage_diff(4, &b, c).full);
    // refused: an index past the end, a NaN, a whole one that is short
    DamageMsg bad = mp;
    bad.vehicles[0].modules[1].first = 40;
    CHECK(!decode(encode(bad), back));
    bad = mp;
    bad.vehicles[0].modules[0].second = std::nanf("");
    CHECK(!decode(encode(bad), back));
    bad = mf;
    bad.vehicles[0].modules.pop_back();
    CHECK(!decode(encode(bad), back));
    TrackBreaksMsg tb, tbb;
    tb.breaks.push_back({ make_key(ENTITY_VEHICLE, 7), 1, 5 });
    CHECK(decode(encode(tb), tbb) && tbb.breaks.size() == 1 && tbb.breaks[0].vehicle == tb.breaks[0].vehicle && tbb.breaks[0].wheel == 5);
    tb.breaks[0].track = 9;
    CHECK(!decode(encode(tb), tbb));
}

// A game's vehicles: their damage, tracks that break through make_break / the game's own break, and a vehicle step that
// repairs a broken track once its repair progress reaches the repair time.
struct MockVehicles : IVehicleDamage {
    std::map<EntityKey, VehicleDamage> v;
    DamageSystem *sys = nullptr;
    u64 own_repairs = 0;
    explicit MockVehicles(const MockWorld &w)
    {
        for (auto &u : w.units)
            if (key_kind(u.first) == ENTITY_VEHICLE) v[u.first] = fresh_vehicle();
    }
    bool read(EntityKey k, VehicleDamage &out) override
    {
        auto it = v.find(k);
        if (it == v.end()) return false;
        out = it->second;
        return true;
    }
    bool read_tracks(EntityKey k, std::vector<TrackState> &out) override
    {
        auto it = v.find(k);
        if (it == v.end()) return false;
        out = it->second.tracks;
        return true;
    }
    bool write(EntityKey k, const VehicleDamage &want) override
    {
        auto it = v.find(k);
        if (it == v.end() || it->second.modules.size() != want.modules.size() || it->second.left.size() != want.left.size()) return false;
        it->second.modules = want.modules;
        it->second.left = want.left;
        it->second.gone = want.gone;
        it->second.buttoned = want.buttoned;
        return true;
    }
    float repair_time(EntityKey k) override { return key_id(k) == 1 ? 6.0f : 100.0f; }
    bool set_repair(EntityKey k, u32 t, float p) override
    {
        auto it = v.find(k);
        if (it == v.end() || t >= it->second.tracks.size()) return false;
        it->second.tracks[t].repair = p;
        return true;
    }
    bool make_break(EntityKey k, u32 t, u32) override
    {
        auto it = v.find(k);
        if (it == v.end() || t >= it->second.tracks.size() || it->second.tracks[t].broken()) return false;
        it->second.tracks[t].flags[0] = 1;
        it->second.tracks[t].repair = 0;
        return true;
    }
    bool finish_repair(EntityKey k, u32 t) override
    {
        auto it = v.find(k);
        if (it == v.end() || t >= it->second.tracks.size()) return false;
        it->second.tracks[t] = TrackState();
        return true;
    }
    // the game's own break routine, through the hook
    void own_break(EntityKey k, u32 t, u32 wheel)
    {
        Verdict verdict = sys->verdict();
        if (verdict == Verdict::Drop) { sys->note_dropped_break(); return; }
        if (make_break(k, t, wheel) && verdict == Verdict::RunAndReplicate) sys->record_break({ k, t, wheel });
    }
    void step(double dt)
    {
        for (auto &kv : v)
            for (auto &t : kv.second.tracks) {
                if (!t.broken()) continue;
                t.repair += (float)dt;
                if (t.repair >= repair_time(kv.first)) { t = TrackState(); own_repairs++; }
            }
    }
};

static void test_damage_session()
{
    printf("damage: host + 2 joining games, 70 ms one way, 5%% loss; modules, parts, hatches, a track broken and repaired\n");
    g_now = 0;
    Net net;
    LinkConditions lc;
    lc.latency = 0.07;
    lc.loss = 0.05;
    Game host = make_game(net, 1, Role::Host, lc, 90, 0);
    Game c1 = make_game(net, 2, Role::Client, lc, 90, 601);
    Game c2 = make_game(net, 3, Role::Client, lc, 90, 602);
    MockVehicles vh(*host.world), v1(*c1.world), v2(*c2.world);
    EntityKey odd = make_key(ENTITY_VEHICLE, 7), tracked = make_key(ENTITY_VEHICLE, 1), late = make_key(ENTITY_VEHICLE, 4);
    v2.v[odd] = fresh_vehicle(41);                   // another model in game 2
    DamageSystem *dh = host.session->system<DamageSystem>(), *d1 = c1.session->system<DamageSystem>(), *d2 = c2.session->system<DamageSystem>();
    vh.sys = dh, v1.sys = d1, v2.sys = d2;
    dh->set_access(&vh);
    d1->set_access(&v1);
    d2->set_access(&v2);
    CHECK(d1->verdict() == Verdict::RunLocal);
    host.session->set_phase(Phase::Battle);
    std::vector<Game *> all = { &host, &c1, &c2 };
    std::vector<MockVehicles *> vs = { &vh, &v1, &v2 };
    auto frames = [&](int n, const std::function<void(int)> &each) {
        for (int f = 0; f < n; f++) {
            if (each) each(f);
            run(all, 1.0 / 60);
            for (auto *m : vs) m->step(1.0 / 60);
        }
    };
    frames(180, nullptr);
    CHECK(c1.session->connected() && c2.session->connected() && d1->verdict() == Verdict::Drop && dh->verdict() == Verdict::RunAndReplicate);

    // 20 s of fighting: modules and parts damaged, hatches opened and shut, game 1 drifting on its own
    u32 rng = 12345;
    auto next = [&] { rng = rng * 1664525u + 1013904223u; return rng >> 8; };
    bool early_repair = false;
    frames(1200, [&](int f) {
        for (int k = 0; k < 3; k++) {
            auto it = vh.v.begin();
            std::advance(it, next() % vh.v.size());
            VehicleDamage &d = it->second;
            u32 m = next() % d.modules.size();
            d.modules[m] = (std::min)(1.0f, d.modules[m] + 0.05f * (1 + next() % 5));
            if (next() % 7 == 0) d.left[next() % d.left.size()] *= 0.5f;
            if (next() % 31 == 0) d.gone[next() % d.gone.size()] = 1;
            if (next() % 13 == 0) d.buttoned ^= 1;
        }
        if (f == 60) vh.own_break(tracked, 0, 3);                    // a shell on the first track's fourth wheel
        if (f == 90) v1.own_break(tracked, 1, 0);                    // game 1 breaks one of its own: left to the host
        if (f % 50 == 0) v1.v[late].modules[f / 50 % 40] = 0.9f;     // game 1's own reckoning
        if (vh.v[tracked].tracks[0].broken() && v1.v[tracked].tracks[0].broken() == false && f > 120 && d1->stats().breaks_made) early_repair = true;
    });
    frames(120, nullptr);
    size_t same = 0, vehicles = 0;
    bool tracks_same = true;
    for (auto &kv : vh.v) {
        for (auto *m : { &v1, &v2 }) {
            if (m == &v2 && kv.first == odd) continue;
            const VehicleDamage &h = kv.second, &c = m->v[kv.first];
            vehicles++;
            if (h.modules == c.modules && h.left == c.left && h.gone == c.gone && h.buttoned == c.buttoned) same++;
            for (size_t t = 0; t < h.tracks.size(); t++)
                if (h.tracks[t].broken() != c.tracks[t].broken()) tracks_same = false;
        }
    }
    const DamageSystem::Stats &sh = dh->stats(), &s1 = d1->stats(), &s2 = d2->stats();
    printf("  %zu of %zu joining vehicles as the host's; host sent %llu vehicle changes (%llu whole) in %.1f KB\n", same, vehicles,
           sh.vehicles_sent, sh.full_sent, sh.bytes / 1024.0);
    printf("  game 1: %llu breaks made, %llu own breaks dropped, %llu repairs by its own step; game 2: %llu updates not matched\n",
           s1.breaks_made, d1->dropped_breaks(), v1.own_repairs, s2.mismatched);
    CHECK(same == vehicles && tracks_same);
    CHECK(sh.breaks_sent == 1 && s1.breaks_made == 1 && s2.breaks_made == 1 && d1->dropped_breaks() == 1);
    CHECK(!early_repair && v1.own_repairs == 1 && v2.own_repairs == 1 && s1.repairs_done == 0);     // finished when the host did
    CHECK(!vh.v[tracked].tracks[0].broken() && !v1.v[tracked].tracks[1].broken());
    CHECK(s2.mismatched > 0 && v2.v[odd].modules.size() == 41);
    CHECK(sh.full_sent <= vh.v.size());               // whole once per vehicle, then changes alone

    // forged damage from a joining game: ignored
    DamageMsg forged;
    forged.vehicles.push_back(damage_diff(tracked, nullptr, fresh_vehicle()));
    c1.session->send_msg(kHostSlot, CH_EVENTS, MSG_DAMAGE, forged);
    frames(30, nullptr);
    CHECK(dh->stats().not_from_host == 1);

    // a track broken before a player joins: the late one has no break event, makes it from the state after 2 s
    vh.own_break(late, 1, 2);
    frames(30, nullptr);
    Game c3 = make_game(net, 4, Role::Client, lc, 90, 603);
    MockVehicles v3(*c3.world);
    DamageSystem *d3 = c3.session->system<DamageSystem>();
    v3.sys = d3;
    d3->set_access(&v3);
    all.push_back(&c3);
    vs.push_back(&v3);
    frames(360, nullptr);
    size_t same3 = 0;
    for (auto &kv : vh.v) {
        const VehicleDamage &h = kv.second, &c = v3.v[kv.first];
        if (h.modules == c.modules && h.left == c.left && h.gone == c.gone && h.buttoned == c.buttoned) same3++;
    }
    printf("  late joiner: %zu of %zu vehicles as the host's, %llu break made from the state\n", same3, vh.v.size(), d3->stats().breaks_late);
    CHECK(c3.session->connected() && same3 == vh.v.size() && v3.v[late].tracks[1].broken() && d3->stats().breaks_late == 1);
}

// ---------------------------------------------------------------- full unit state
static void test_state_codec()
{
    printf("state: difference coding\n");
    u32 rng = 777;
    auto next = [&] { rng = rng * 1664525u + 1013904223u; return rng >> 8; };
    bool all_right = true;
    size_t small_delta = 0, raw = 0;
    for (int round = 0; round < 300; round++) {
        Blob base(round % 7 == 0 ? 0 : 2000 + next() % 3000), cur;
        for (auto &b : base) b = (u8)next();
        cur = base;
        cur.resize(round % 5 == 0 ? base.size() + next() % 500 : round % 5 == 1 ? base.size() / 2 : base.size());
        for (size_t k = base.size(); k < cur.size(); k++) cur[k] = (u8)next();
        int changes = (int)(next() % 40);
        for (int c = 0; c < changes && !cur.empty(); c++) cur[next() % cur.size()] ^= (u8)(1 + next() % 255);
        Blob d, back;
        encode_delta(base, cur, d);
        if (!decode_delta(base, d.data(), d.size(), (u32)cur.size(), back) || back != cur) all_right = false;
        if (round % 5 >= 2 && !base.empty()) {
            small_delta += d.size();
            raw += cur.size();
        }
    }
    printf("  300 random pairs right: %s; a few changed bytes: %.1f%% of the state\n", all_right ? "yes" : "NO", 100.0 * small_delta / (raw ? raw : 1));
    CHECK(all_right && small_delta * 20 < raw);
    Blob base(100, 1), cur(100, 1), d, back;
    cur[50] = 9;
    encode_delta(base, cur, d);
    CHECK(!decode_delta(base, d.data(), d.size() - 1, 100, back));        // cut short
    CHECK(!decode_delta(base, d.data(), d.size(), 40, back));              // past the size it claims
    CHECK(!decode_delta(base, d.data(), d.size(), kMaxStateBytes + 1, back));
    UnitStateMsg m, mb;
    m.key = make_key(ENTITY_VEHICLE, 7);
    m.version = 5;
    m.base = 4;
    m.raw_size = 100;
    m.delta = d;
    CHECK(decode(encode(m), mb) && mb.key == m.key && mb.version == 5 && mb.base == 4 && mb.delta == d);
    m.base = 5;
    CHECK(!decode(encode(m), mb));                                         // built on itself
}

// A game's units' saved states: the first 32 bytes are motion (changing every save), the rest the unit's state.
struct MockStates : IUnitState {
    std::map<EntityKey, Blob> unit;              // what this game's simulation has
    std::map<EntityKey, u32> loads;
    u32 motion_counter = 0;
    bool views_kept = true, translated = true;
    bool expect_numbers = false;
    explicit MockStates(const MockWorld &w, u32 seed)
    {
        for (auto &u : w.units) {
            Blob b(key_kind(u.first) == ENTITY_VEHICLE ? 6000 : 3000);
            u32 r = key_id(u.first) * 2654435761u;          // the same battle: the same states in every game ...
            for (auto &x : b) { r = r * 1664525u + 1013904223u; x = (u8)(r >> 24); }
            b[100] = (u8)seed;                               // ... but for one byte of this game's own
            unit[u.first] = b;
        }
    }
    bool save(EntityKey k, Blob &out) override
    {
        auto it = unit.find(k);
        if (it == unit.end()) return false;
        out = it->second;
        motion_counter++;
        memcpy(out.data(), &motion_counter, 4);
        return true;
    }
    LoadResult load(EntityKey k, const Blob &st, const LoadOptions &opt) override
    {
        auto it = unit.find(k);
        if (it == unit.end()) return LoadResult::NoSuchUnit;
        Blob own_motion(it->second.begin(), it->second.begin() + 32);
        it->second = st;
        memcpy(it->second.data(), own_motion.data(), 32);
        loads[k]++;
        views_kept = views_kept && opt.keep_view;
        translated = translated && (opt.numbers != nullptr) == expect_numbers;
        return LoadResult::Loaded;
    }
    size_t motion_bytes() const override { return 32; }
    void change(EntityKey k, u32 at, u8 v) { unit[k][32 + at % (unit[k].size() - 32)] = v; }
    bool same_as(const MockStates &o, EntityKey k) const
    {
        const Blob &a = unit.at(k), &b = o.unit.at(k);
        return a.size() == b.size() && !memcmp(a.data() + 32, b.data() + 32, a.size() - 32);
    }
};

static void test_state_session()
{
    printf("state: host + 2 joining games, 60 ms one way, 5%% loss; 90 units, a few changing at a time\n");
    g_now = 0;
    Net net;
    LinkConditions lc;
    lc.latency = 0.06;
    lc.loss = 0.05;
    Game host = make_game(net, 1, Role::Host, lc, 90, 0);
    Game c1 = make_game(net, 2, Role::Client, lc, 90, 701);
    Game c2 = make_game(net, 3, Role::Client, lc, 90, 702);
    MockStates sh(*host.world, 1), s1(*c1.world, 2), s2(*c2.world, 3);
    s1.expect_numbers = s2.expect_numbers = true;
    for (Game *g : { &host, &c1, &c2 }) fill_tables(*g);    // (no state is loaded before the numbers are matched)
    StateSystem *th = host.session->system<StateSystem>(), *t1 = c1.session->system<StateSystem>(), *t2 = c2.session->system<StateSystem>();
    th->set_access(&sh);
    t1->set_access(&s1);
    t2->set_access(&s2);
    host.session->set_phase(Phase::Battle);
    std::vector<Game *> all = { &host, &c1, &c2 };
    u32 rng = 99;
    auto next = [&] { rng = rng * 1664525u + 1013904223u; return rng >> 8; };
    std::vector<EntityKey> keys;
    for (auto &kv : sh.unit) keys.push_back(kv.first);
    // 10 s: two units a frame get a few bytes changed (an order, a gun's state, ammunition ...); game 1 drifts too
    for (int f = 0; f < 600; f++) {
        for (int k = 0; k < 2; k++) {
            EntityKey key = keys[next() % keys.size()];
            for (int b = 0; b < 6; b++) sh.change(key, next(), (u8)next());
        }
        if (f % 20 == 0) s1.change(keys[next() % keys.size()], next(), 0xee);
        if (f == 300) {                            // a difference for a base game 1 does not hold: it asks for the whole state
            UnitStateMsg forged;
            forged.key = keys[5];
            forged.version = 1000;
            forged.base = 999;
            forged.raw_size = 3000;
            host.session->send_msg(c1.session->authority().local_slot, CH_BULK, MSG_UNIT_STATE, forged);
        }
        run(all, 1.0 / 60);
    }
    run(all, 4);                                   // still: every unit's newest state goes out within the "still" interval
    size_t same1 = 0, same2 = 0;
    for (EntityKey k : keys) {
        same1 += s1.same_as(sh, k);
        same2 += s2.same_as(sh, k);
    }
    const StateSystem::Stats &a = th->stats(), &b1 = t1->stats();
    printf("  %zu and %zu of %zu units as the host's; host sent %llu states (%llu whole) in %.1f KB for %.1f KB of state, "
           "%llu unchanged\n", same1, same2, keys.size(), a.versions_sent, a.full_sent, a.bytes / 1024.0, a.raw_bytes / 1024.0, a.unchanged);
    printf("  game 1: %llu loaded, %llu built on a version not held, %llu asked whole again; host got %llu such asks\n",
           b1.results[(size_t)LoadResult::Loaded], b1.wrong_base, b1.resyncs_sent, a.resyncs_got);
    printf("  game 1 put back %llu units its own simulation had changed (the host: still the same version)\n", t1->stats().put_back);
    CHECK(same1 == keys.size() && same2 == keys.size());
    CHECK(t1->stats().put_back > 0 && t2->stats().put_back == 0);
    CHECK(a.bytes * 4 < a.raw_bytes && a.unchanged > 0 && a.full_sent >= 2 * keys.size());
    CHECK(b1.bad == 0 && b1.not_owner == 0 && b1.resyncs_sent >= 1 && a.resyncs_got >= 1);
    CHECK(s1.views_kept == false && s1.translated);                     // co-op: what the player sees is the host's too
    bool motion_blank = true;
    for (EntityKey k : keys) {
        const Blob *h = t1->held(k);
        if (!h || h->size() < 32) { motion_blank = false; continue; }
        for (int i = 0; i < 32; i++) if ((*h)[i]) motion_blank = false;
    }
    CHECK(motion_blank && th->held(keys[0]) == nullptr);                // (the host holds none: it decides them all)

    // a player who joins later: every unit whole
    Game c3 = make_game(net, 4, Role::Client, lc, 90, 703);
    fill_tables(c3);
    MockStates s3(*c3.world, 4);
    s3.expect_numbers = true;
    c3.session->system<StateSystem>()->set_access(&s3);
    all.push_back(&c3);
    run(all, 6);
    size_t same3 = 0;
    for (EntityKey k : keys) same3 += s3.same_as(sh, k);
    printf("  late joiner: %zu of %zu units as the host's\n", same3, keys.size());
    CHECK(same3 == keys.size());
}

// Co-op deployment (the first two-player test: "when the player moves units in deployment the host doesn't see"): placing
// units is no order - a player's game moves them on its own screen. Those placements reach the host and the others.
static void test_coop_deployment()
{
    printf("transforms: co-op deployment - a player's placements on his own screen reach the host and the others\n");
    {   // a paused battle's clock stands still: a newer place for the same moment replaces the last one
        InterpBuffer b;
        Transform a, c;
        a.pos.x = 1;
        c.pos.x = 7;
        b.push(5, 1, a);
        b.push(5, 1.1, c);
        b.push(4, 1.2, a);                                      // (older: still dropped)
        InterpTimes q;
        InterpShown out;
        q.battle = true;
        q.play = 4.9;
        CHECK(b.sample(q, out) && out.t.pos.x == 7);
        q.play = 5;
        CHECK(b.sample(q, out) && out.t.pos.x == 7);
    }
    g_now = 0;
    Net net;
    LinkConditions lc;
    lc.latency = 0.05;
    lc.loss = 0.03;
    Game host = make_game(net, 1, Role::Host, lc, 90, 0);
    Game c1 = make_game(net, 2, Role::Client, lc, 90, 901);
    Game c2 = make_game(net, 3, Role::Client, lc, 90, 902);
    std::vector<Game *> all = { &host, &c1, &c2 };
    for (auto &u : host.world->units) host.world->held.insert(u.first);   // deployment: nothing moves by itself
    host.session->set_phase(Phase::Deployment);
    run(all, 3);
    EntityKey mine = 0, nudged = 0, hosts = 0, enemy = 0;
    for (auto &u : host.world->units) {
        if (host.world->unit_side(u.first) == host.world->user_side()) {
            if (!mine) mine = u.first;
            else if (!nudged) nudged = u.first;
            else if (!hosts) hosts = u.first;
        } else if (!enemy) enemy = u.first;
    }
    CHECK(mine && nudged && hosts && enemy);
    if (!mine || !nudged || !hosts || !enemy) return;
    const Transform was = host.world->units[mine], enemy_was = host.world->units[enemy], nudged_was = host.world->units[nudged];
    CHECK((c1.world->units[mine].pos - was.pos).length() < 0.05f);          // the players see the host's deployment
    Transform placed = c1.world->units[mine];
    placed.pos.x += 40;
    placed.pos.z += 15;
    c1.world->units[mine] = placed;                                          // the player drags one of his units
    c1.world->units[nudged].pos.x += 0.4f;                                   // (a nudge is no placement)
    c1.world->units[enemy].pos.x += 50;                                      // and an enemy one: not his to place
    host.world->units[hosts].pos.z += 30;                                    // the host places one of his own
    const Transform host_placed = host.world->units[hosts];
    run(all, 3);
    TransformSystem *th = host.session->system<TransformSystem>(), *t1 = c1.session->system<TransformSystem>();
    printf("  placed by the player: %zu; taken by the host: %llu\n", t1->placed_here(), (unsigned long long)th->placements_taken());
    CHECK(t1->placed_here() == 1 && th->placements_taken() == 1);
    CHECK((host.world->units[mine].pos - placed.pos).length() < 0.05f);     // the host has it where the player put it
    CHECK((c2.world->units[mine].pos - placed.pos).length() < 0.05f);       // and so does the third game
    CHECK((c1.world->units[mine].pos - placed.pos).length() < 0.05f);       // the player's own stays put
    CHECK((host.world->units[enemy].pos - enemy_was.pos).length() < 0.05f);
    CHECK((c1.world->units[enemy].pos - enemy_was.pos).length() < 0.05f);   // (the host's place again)
    CHECK((c1.world->units[nudged].pos - nudged_was.pos).length() < 0.05f);
    CHECK((c1.world->units[hosts].pos - host_placed.pos).length() < 0.05f && (c2.world->units[hosts].pos - host_placed.pos).length() < 0.05f);
    // deployment over: the host's game has every unit again, the player's placement where he left it
    host.session->set_phase(Phase::InitialOrders);
    run(all, 2);
    CHECK(t1->placed_here() == 0);
    CHECK((host.world->units[mine].pos - placed.pos).length() < 0.05f && (c1.world->units[mine].pos - placed.pos).length() < 0.05f);
    Transform nudge = host.world->units[mine];
    nudge.pos.x -= 5;
    host.world->units[mine] = nudge;                                         // (the game re-places it as deployment ends:
    run(all, 0.5);                                                           // the player's place is kept a while)
    CHECK((host.world->units[mine].pos - placed.pos).length() < 0.6f);
    run(all, host.session->system<TransformSystem>()->keep_deploy_seconds);
    Transform later = host.world->units[mine];
    later.pos.x -= 20;
    host.world->units[mine] = later;                                         // the battle moves it: everyone follows the host
    run(all, 2);
    CHECK((c1.world->units[mine].pos - later.pos).length() < 0.05f);
}

static void test_state_versus()
{
    printf("state: versus deployment - each player's own units from his game, while the numbers agree\n");
    for (int differ = 0; differ < 2; differ++) {
        g_now = 0;
        Net net;
        LinkConditions lc;
        lc.latency = 0.04;
        Game host = make_game(net, 1, Role::Host, lc, 90, 0, true);
        Game c1 = make_game(net, 2, Role::Client, lc, 90, 801, true);
        for (u32 i = 0; i < 200; i++) {
            host.world->descs.push_back({ i + 1, mix32(i) });
            c1.world->descs.push_back({ i + 1, mix32(i) });
            host.world->places.push_back({ i, mix32(i + 5000) });
            c1.world->places.push_back({ i, mix32((differ ? (i + 7) % 200 : i) + 5000) });   // differ: objects made in another order
        }
        MockStates sh(*host.world, 1), s1(*c1.world, 2);
        s1.expect_numbers = true;
        StateSystem *th = host.session->system<StateSystem>(), *t1 = c1.session->system<StateSystem>();
        th->set_access(&sh);
        t1->set_access(&s1);
        host.session->set_phase(Phase::Deployment);
        std::vector<Game *> all = { &host, &c1 };
        run(all, 2);
        EntityKey german = make_key(ENTITY_SOLDIER, 2), soviet = make_key(ENTITY_SOLDIER, 41);
        CHECK(c1.session->authority().owner_of(soviet) == c1.session->authority().local_slot);
        sh.change(german, 10, 0x55);
        s1.change(soviet, 10, 0x66);                   // the joining player sets up his own
        run(all, 3);
        NumberSystem *n1 = c1.session->system<NumberSystem>();
        printf("  objects %s: host has the joining player's unit as his: %s; numbers identical: %s; %llu states held back\n",
               differ ? "numbered otherwise" : "numbered alike", sh.same_as(s1, soviet) ? "yes" : "no", n1->identical() ? "yes" : "no",
               t1->stats().numbers_differ);
        CHECK(s1.same_as(sh, german) && s1.views_kept && s1.translated);
        if (!differ) CHECK(n1->identical() && sh.same_as(s1, soviet) && t1->stats().versions_sent > 0 && th->stats().not_owner == 0);
        else CHECK(!n1->identical() && !sh.same_as(s1, soviet) && t1->stats().versions_sent == 0 && t1->stats().numbers_differ > 0);
        if (differ) {
            // the host's object places as this game numbers them
            bool right = true;
            for (u32 i = 0; i < 200; i++) right = right && n1->object_place(i) == (i + 200 - 7) % 200;
            CHECK(right && n1->objects_ready());
        }
    }
}

// ---------------------------------------------------------------- seats
static void test_seat_messages()
{
    printf("seats: encoding\n");
    SeatsMsg m, b;
    m.entries.push_back({ make_key(ENTITY_SOLDIER, 2), { make_key(ENTITY_VEHICLE, 1), 3 } });
    m.entries.push_back({ make_key(ENTITY_SOLDIER, 3), Seat() });
    std::vector<u8> bytes = encode(m);
    printf("  two seats: %zu bytes (MiusPlayer: 7 in a shot record of its own)\n", bytes.size());
    CHECK(decode(bytes, b) && b.entries.size() == 2 && b.entries[0].seat == m.entries[0].seat && b.entries[1].seat == Seat() &&
          b.entries[0].soldier == m.entries[0].soldier);
    SeatsMsg bad = m;
    bad.entries[0].seat.vehicle = make_key(ENTITY_SOLDIER, 9);          // a soldier is no vehicle
    CHECK(!decode(encode(bad), b));
    bad = m;
    bad.entries[0].soldier = make_key(ENTITY_VEHICLE, 4);
    CHECK(!decode(encode(bad), b));
}

// A game's seats: stations hold one soldier each; boarding a held station puts its soldier on foot.
struct MockSeats : ISeats {
    const MockWorld *world;
    std::map<EntityKey, Seat> seat;
    std::map<std::pair<EntityKey, int>, EntityKey> held;
    std::set<EntityKey> leaving, stubborn;
    std::map<EntityKey, int> tries;
    explicit MockSeats(const MockWorld &w) : world(&w) {}
    bool read(EntityKey k, Seat &out) override
    {
        if (key_kind(k) != ENTITY_SOLDIER || !world->units.count(k)) return false;
        auto it = seat.find(k);
        out = it == seat.end() ? Seat() : it->second;
        return true;
    }
    void put(EntityKey k, const Seat &want)
    {
        Seat now;
        read(k, now);
        if (now.vehicle) held.erase({ now.vehicle, now.station });
        if (want.vehicle) {
            auto h = held.find({ want.vehicle, want.station });
            if (h != held.end() && h->second != k) seat[h->second] = Seat();
            held[{ want.vehicle, want.station }] = k;
        }
        seat[k] = want;
        leaving.erase(k);
    }
    SeatResult seat_to(EntityKey k, const Seat &want) override
    {
        Seat now;
        if (!read(k, now)) return SeatResult::Failed;
        if (now == want) return SeatResult::There;
        tries[k]++;
        if (stubborn.count(k)) return SeatResult::Failed;
        put(k, want);
        return SeatResult::Moved;
    }
    bool cancel_leave(EntityKey k) override { return leaving.erase(k) != 0; }
};

static void test_seats_session()
{
    printf("seats: host + 2 joining games, 50 ms one way, 5%% loss; soldiers boarding, leaving, changing places\n");
    g_now = 0;
    Net net;
    LinkConditions lc;
    lc.latency = 0.05;
    lc.loss = 0.05;
    Game host = make_game(net, 1, Role::Host, lc, 90, 0);
    Game c1 = make_game(net, 2, Role::Client, lc, 90, 901);
    Game c2 = make_game(net, 3, Role::Client, lc, 90, 902);
    MockSeats mh(*host.world), m1(*c1.world), m2(*c2.world);
    SeatSystem *sh = host.session->system<SeatSystem>(), *s1 = c1.session->system<SeatSystem>(), *s2 = c2.session->system<SeatSystem>();
    sh->set_access(&mh);
    s1->set_access(&m1);
    s2->set_access(&m2);
    host.session->set_phase(Phase::Battle);
    std::vector<Game *> all = { &host, &c1, &c2 };
    run(all, 2);
    std::vector<EntityKey> soldiers, vehicles;
    for (auto &u : host.world->units) (key_kind(u.first) == ENTITY_SOLDIER ? soldiers : vehicles).push_back(u.first);
    EntityKey stubborn = soldiers[0];
    m1.stubborn.insert(stubborn);
    mh.put(stubborn, { vehicles[6], 0 });          // (a station nobody else takes)
    u32 rng = 4242;
    auto next = [&] { rng = rng * 1664525u + 1013904223u; return rng >> 8; };
    for (int f = 0; f < 900; f++) {
        if (f % 3 == 0) {                          // somebody gets in, out, or changes places (taking a held station: its man out)
            EntityKey k = soldiers[1 + next() % (soldiers.size() - 1)];
            if (next() % 3 == 0) mh.put(k, Seat());
            else mh.put(k, { vehicles[next() % 6], (int)(next() % 4) });
        }
        if (f % 40 == 0) {                         // game 1's own simulation takes a rider out
            for (auto &kv : m1.seat)
                if (kv.second.vehicle && kv.first != stubborn) { m1.put(kv.first, Seat()); break; }
        }
        if (f % 30 == 0)                           // game 2's own simulation is about to take its riders out
            for (auto &kv : m2.seat) if (kv.second.vehicle) m2.leaving.insert(kv.first);
        run(all, 1.0 / 60);
    }
    run(all, 2);
    size_t same1 = 0, same2 = 0, riding = 0;
    for (EntityKey k : soldiers) {
        Seat h, a, b;
        mh.read(k, h);
        m1.read(k, a);
        m2.read(k, b);
        riding += h.vehicle != 0;
        same1 += h == a || k == stubborn;
        same2 += h == b;
    }
    const SeatSystem::Stats &st = sh->stats(), &t1 = s1->stats(), &t2 = s2->stats();
    printf("  %zu and %zu of %zu soldiers seated as the host has them (%zu riding); host sent %llu seats\n", same1, same2, soldiers.size(),
           riding, st.sent);
    printf("  game 1: %llu seated, %llu taken out, %llu could not be, tried %d times for the one it cannot seat; game 2: %llu kept riding\n",
           t1.seated, t1.taken_out, t1.failed, m1.tries[stubborn], t2.held);
    CHECK(same1 == soldiers.size() && same2 == soldiers.size() && riding > 10);
    CHECK(m1.tries[stubborn] == 3 && t1.gave_up == 1 && t2.held > 0);
    bool leaves_cancelled = true;              // (a rider seated as the host has him keeps no pending leave)
    for (EntityKey k : m2.leaving) { Seat h; mh.read(k, h); if (h.vehicle && h == m2.seat[k]) leaves_cancelled = false; }
    CHECK(leaves_cancelled);

    // forged: a joining game sends a seat for a host's soldier
    SeatsMsg forged;
    forged.entries.push_back({ soldiers[5], { vehicles[1], 0 } });
    c1.session->send_msg(kHostSlot, CH_EVENTS, MSG_SEATS, forged);
    run(all, 0.5);
    CHECK(sh->stats().not_owner == 1);

    // a late joiner: every seat
    Game c3 = make_game(net, 4, Role::Client, lc, 90, 903);
    MockSeats m3(*c3.world);
    c3.session->system<SeatSystem>()->set_access(&m3);
    all.push_back(&c3);
    run(all, 3);
    size_t same3 = 0;
    for (EntityKey k : soldiers) {
        Seat h, a;
        mh.read(k, h);
        m3.read(k, a);
        same3 += h == a;
    }
    printf("  late joiner: %zu of %zu soldiers seated as the host has them\n", same3, soldiers.size());
    CHECK(same3 == soldiers.size());
}

static void test_seats_versus()
{
    printf("seats: versus deployment - the joining player seats his own men; the host keeps them so when deployment ends\n");
    g_now = 0;
    Net net;
    LinkConditions lc;
    lc.latency = 0.04;
    Game host = make_game(net, 1, Role::Host, lc, 90, 0, true);
    Game c1 = make_game(net, 2, Role::Client, lc, 90, 951, true);
    MockSeats mh(*host.world), m1(*c1.world);
    host.session->system<SeatSystem>()->set_access(&mh);
    c1.session->system<SeatSystem>()->set_access(&m1);
    host.session->set_phase(Phase::Deployment);
    std::vector<Game *> all = { &host, &c1 };
    run(all, 2);
    EntityKey soviet = make_key(ENTITY_SOLDIER, 41), soviet_tank = make_key(ENTITY_VEHICLE, 43), german = make_key(ENTITY_SOLDIER, 2);
    m1.put(soviet, { soviet_tank, 1 });
    mh.put(german, { make_key(ENTITY_VEHICLE, 1), 0 });
    run(all, 1);
    Seat h, c;
    Seat tank_seat;
    tank_seat.vehicle = soviet_tank;
    tank_seat.station = 1;
    CHECK(mh.read(soviet, h) && h == tank_seat);
    CHECK(m1.read(german, c) && c.vehicle == make_key(ENTITY_VEHICLE, 1));
    mh.put(soviet, Seat());                        // the host's own simulation took him out just before deployment ended
    host.session->set_phase(Phase::InitialOrders);
    CHECK(mh.read(soviet, h) && h == tank_seat && host.session->system<SeatSystem>()->stats().put_back == 1);
    run(all, 1);
    CHECK(m1.read(soviet, c) && c == h);           // and from now on the host's word goes for him in both games
    // the host's game places the other side again as the initial orders begin: back once more, and then he is free to go
    mh.put(soviet, Seat());
    run(all, 0.5);
    CHECK(mh.read(soviet, h) && h == tank_seat && host.session->system<SeatSystem>()->stats().put_back == 2);
    mh.put(soviet, Seat());
    run(all, 0.5);
    CHECK(mh.read(soviet, h) && !h.vehicle && host.session->system<SeatSystem>()->stats().put_back == 2);
}

// ---------------------------------------------------------------- animation and guns
static void test_pose_messages()
{
    printf("poses: encoding\n");
    PosesMsg m, b;
    m.stamp = 123456;
    SoldierPose p;
    p.want = 7;
    p.play = 2;
    p.variant = 0xffffffffu;
    p.a = 1.25f;
    p.d4 = 0;
    p.group = "crew_t34_driver";
    p.dir8 = 3;
    p.heading[0] = 1.5f;
    p.heading[1] = -0.25f;
    p.lie[2] = 0.1f;
    p.facing_valid = 31;
    m.soldiers.push_back({ make_key(ENTITY_SOLDIER, 5), p });
    GunAngles g;
    g.n = 2;
    g.a[0][0] = 0.5f;
    g.a[1][1] = -0.1f;
    m.guns.push_back({ make_key(ENTITY_VEHICLE, 3), g });
    std::vector<u8> bytes = encode(m);
    printf("  a soldier and a two-gun vehicle: %zu bytes (MiusPlayer: 104 a soldier, 24 the vehicle)\n", bytes.size());
    CHECK(decode(bytes, b) && b.stamp == m.stamp && b.soldiers.size() == 1 && b.guns.size() == 1);
    CHECK(b.soldiers[0].second.same(p) && b.soldiers[0].second.group == p.group && b.soldiers[0].second.variant == p.variant);
    CHECK(!b.guns[0].second.moved(g, 0) && b.guns[0].first == m.guns[0].first);
    PosesMsg bad = m;
    bad.soldiers[0].first = make_key(ENTITY_VEHICLE, 5);
    CHECK(!decode(encode(bad), b));
    bad = m;
    bad.guns[0].second.n = kMaxGuns + 1;
    CHECK(!decode(encode(bad), b));
    bad = m;
    bad.soldiers[0].second.group = std::string(40, 'x');           // a name too long is refused
    CHECK(!decode(encode(bad), b));
    SoldierPose nan = p;
    nan.heading[1] = std::numeric_limits<float>::quiet_NaN();
    nan.sanitize();
    CHECK(nan.facing_valid == 15 && nan.heading[1] == 0);
    CHECK(std::fabs(angle_toward(3.0f, -3.0f, 0.5f) - 3.1416f) < 0.01f);     // the short way round
}

// A game's soldiers' animation records and vehicles' guns. Its own soldier code (simulate) sets every soldier it is not
// held back from - the other games' soldiers too, unless follow() named them.
struct MockPoses : IPoses {
    const MockWorld *world;
    std::map<EntityKey, SoldierPose> poses;
    std::map<EntityKey, GunAngles> guns;
    std::set<EntityKey> followed;
    u32 rng;
    MockPoses(const MockWorld &w, u32 seed) : world(&w), rng(seed)
    {
        for (auto &u : w.units) {
            if (key_kind(u.first) == ENTITY_SOLDIER) {
                SoldierPose p;
                p.facing_valid = 31;
                p.dir8 = 0;
                poses[u.first] = p;
            } else {
                GunAngles g;
                g.n = 1 + key_id(u.first) % 3;
                guns[u.first] = g;
            }
        }
    }
    u32 next() { rng = rng * 1664525u + 1013904223u; return rng >> 8; }
    bool read_pose(EntityKey k, SoldierPose &out) override
    {
        auto it = poses.find(k);
        if (it == poses.end()) return false;
        out = it->second;
        return true;
    }
    bool write_pose(EntityKey k, const SoldierPose &p) override
    {
        auto it = poses.find(k);
        if (it == poses.end()) return false;
        it->second = p;
        return true;
    }
    void follow(const std::vector<EntityKey> &soldiers) override { followed = std::set<EntityKey>(soldiers.begin(), soldiers.end()); }
    bool read_guns(EntityKey k, GunAngles &out) override
    {
        auto it = guns.find(k);
        if (it == guns.end()) return false;
        out = it->second;
        return true;
    }
    bool write_guns(EntityKey k, const GunAngles &g) override
    {
        auto it = guns.find(k);
        if (it == guns.end()) return false;
        it->second = g;
        return true;
    }
    // this game's soldier code: what it would have each soldier do, unless held back
    void simulate(double t, double dt, bool all_moving)
    {
        for (auto &kv : poses) {
            if (followed.count(kv.first)) continue;
            SoldierPose &p = kv.second;
            if (next() % 240 == 0) p.want = next() % 6;                      // stand, lie, run, crawl ... (every 4 s or so)
            if (next() % 200 == 0) { p.group = next() % 2 ? "crew_seat" : ""; p.play = p.group.empty() ? 0 : 1 + next() % 3; }
            if (all_moving) {
                p.heading[0] = (float)std::fmod(p.heading[0] + dt * 0.4 + 3.14159, 6.28318) - 3.14159f;
                p.a = 0.8f + 0.2f * (float)std::sin(t + key_id(kv.first));
            }
        }
    }
    void turn_guns(double t, EntityKey only = 0)
    {
        for (auto &kv : guns) {
            if (only && kv.first != only) continue;
            for (u32 k = 0; k < kv.second.n; k++) {
                kv.second.a[k][0] = (float)std::fmod(t * 0.5 + k, 6.28318) - 3.14159f;
                kv.second.a[k][1] = 0.1f * (float)std::sin(t);
            }
        }
    }
};

static void test_poses_session()
{
    printf("poses: host + 2 joining games, 50 ms one way, 5%% loss; soldiers running, lying, turning; turrets traversing\n");
    g_now = 0;
    Net net;
    LinkConditions lc;
    lc.latency = 0.05;
    lc.loss = 0.05;
    Game host = make_game(net, 1, Role::Host, lc, 90, 0);
    Game c1 = make_game(net, 2, Role::Client, lc, 90, 911);
    Game c2 = make_game(net, 3, Role::Client, lc, 90, 912);
    MockPoses mh(*host.world, 1), m1(*c1.world, 2), m2(*c2.world, 3);
    PoseSystem *ph = host.session->system<PoseSystem>(), *p1 = c1.session->system<PoseSystem>(), *p2 = c2.session->system<PoseSystem>();
    ph->set_access(&mh);
    p1->set_access(&m1);
    p2->set_access(&m2);
    host.session->set_phase(Phase::Battle);
    std::vector<Game *> all = { &host, &c1, &c2 };
    run(all, 2);
    size_t soldiers = mh.poses.size();
    printf("  soldiers followed: host %zu, game 1 %zu of %zu\n", ph->followed(), p1->followed(), soldiers);
    CHECK(ph->followed() == 0 && p1->followed() == soldiers && p2->followed() == soldiers);
    // 20 s of battle: sampled every half second, how many soldiers does a joining game show in another state?
    size_t samples = 0, wrong = 0;
    double worst_gun = 0, gun_err = 0;
    size_t gun_samples = 0;
    u64 bytes0 = ph->stats().bytes;
    double t0 = g_now;
    for (int f = 0; f < 1200; f++) {
        double t = g_now;
        mh.simulate(t, 1.0 / 60, true);
        m1.simulate(t, 1.0 / 60, true);
        m2.simulate(t, 1.0 / 60, true);
        mh.turn_guns(t);
        run(all, 1.0 / 60);
        if (f % 30 == 29) {
            for (auto &kv : mh.poses) {
                samples++;
                wrong += m1.poses[kv.first].want != kv.second.want;
            }
            for (auto &kv : mh.guns) {
                float d = std::fabs(angle_toward(m1.guns[kv.first].a[0][0], kv.second.a[0][0], 1) - m1.guns[kv.first].a[0][0]);
                worst_gun = std::max(worst_gun, (double)d);
                gun_err += d;
                gun_samples++;
            }
        }
    }
    double secs = g_now - t0;
    printf("  joining game shows %.1f%% of soldiers in another state than the host (each game deciding for itself: 27-35%% in MiusPlayer's measurement)\n",
           100.0 * wrong / samples);
    printf("  turret traverse 0.5 rad/s: mean %.3f rad behind, worst %.3f; host sent %.1f KB/s to two games\n", gun_err / gun_samples,
           worst_gun, (ph->stats().bytes - bytes0) / 1024.0 / secs);
    CHECK((double)wrong / samples < 0.05);
    CHECK(gun_err / gun_samples < 0.1 && worst_gun < 0.25);       // (0.5 rad/s x (50 ms + a send interval or two))
    // everything stops: within a few seconds every number is exactly as the host has it (a lost last message: the repeat)
    run(all, 5);
    size_t exact1 = 0, exact2 = 0, guns1 = 0;
    for (auto &kv : mh.poses) {
        exact1 += m1.poses[kv.first].same(kv.second) && m1.poses[kv.first].group == kv.second.group;
        exact2 += m2.poses[kv.first].same(kv.second) && m2.poses[kv.first].group == kv.second.group;
    }
    for (auto &kv : mh.guns) guns1 += !m1.guns[kv.first].moved(kv.second, 0);
    printf("  still: %zu and %zu of %zu soldiers exactly as the host has them, %zu of %zu vehicles' guns\n", exact1, exact2, soldiers,
           guns1, mh.guns.size());
    CHECK(exact1 == soldiers && exact2 == soldiers && guns1 == mh.guns.size());
    u64 sent_before = ph->stats().soldiers_sent;
    run(all, 2);
    printf("  still for 2 s: %llu soldiers sent again (the 3 s repeat)\n", ph->stats().soldiers_sent - sent_before);
    CHECK(ph->stats().soldiers_sent - sent_before < soldiers * 2);

    // forged: a joining game sends a pose for one of the host's soldiers
    PosesMsg forged;
    SoldierPose lie;
    lie.want = 99;
    forged.soldiers.push_back({ mh.poses.begin()->first, lie });
    c1.session->send_msg(kHostSlot, CH_STATE, MSG_POSES, forged);
    run(all, 0.5);
    CHECK(ph->stats().not_owner >= 1 && mh.poses.begin()->second.want != 99);
}

static void test_poses_versus()
{
    printf("poses: versus deployment - the joining player's own soldiers are his game's to animate; the rest the host's\n");
    g_now = 0;
    Net net;
    LinkConditions lc;
    lc.latency = 0.04;
    Game host = make_game(net, 1, Role::Host, lc, 90, 0, true);
    Game c1 = make_game(net, 2, Role::Client, lc, 90, 961, true);
    MockPoses mh(*host.world, 5), m1(*c1.world, 6);
    host.session->system<PoseSystem>()->set_access(&mh);
    c1.session->system<PoseSystem>()->set_access(&m1);
    host.session->set_phase(Phase::Deployment);
    std::vector<Game *> all = { &host, &c1 };
    run(all, 2);
    EntityKey soviet = make_key(ENTITY_SOLDIER, 41), german = make_key(ENTITY_SOLDIER, 2), soviet_tank = make_key(ENTITY_VEHICLE, 43);
    size_t h_follow = host.session->system<PoseSystem>()->followed(), c_follow = c1.session->system<PoseSystem>()->followed();
    printf("  followed: host %zu, joining game %zu of %zu soldiers\n", h_follow, c_follow, mh.poses.size());
    CHECK(h_follow > 0 && c_follow > 0 && h_follow + c_follow == mh.poses.size());
    m1.poses[soviet].want = 4;
    m1.poses[soviet].heading[0] = 2.0f;
    m1.turn_guns(1.0, soviet_tank);
    mh.poses[german].want = 5;
    for (int f = 0; f < 60; f++) {
        mh.simulate(g_now, 1.0 / 60, false);         // each game's soldier code works on what it is not held back from
        m1.simulate(g_now, 1.0 / 60, false);
        run(all, 1.0 / 60);
    }
    mh.poses[german].want = 5;
    m1.poses[soviet].want = 4;
    run(all, 1);
    CHECK(mh.poses[soviet].want == 4 && mh.poses[soviet].heading[0] == 2.0f && !mh.guns[soviet_tank].moved(m1.guns[soviet_tank], 0));
    CHECK(m1.poses[german].want == 5);
    // deployment ends: the host decides every soldier, the joining game follows all of them
    host.session->set_phase(Phase::InitialOrders);
    run(all, 1.5);
    printf("  after deployment: host follows %zu, joining game %zu\n", host.session->system<PoseSystem>()->followed(),
           c1.session->system<PoseSystem>()->followed());
    CHECK(host.session->system<PoseSystem>()->followed() == 0 && c1.session->system<PoseSystem>()->followed() == mh.poses.size());
}

// ---------------------------------------------------------------- spotting
static void test_sight_messages()
{
    printf("sight: encoding\n");
    SightMsg m, b;
    m.list = 77;
    m.whole = true;
    m.entries.push_back({ make_key(ENTITY_SOLDIER, 40), 1000, 0 });
    m.entries.push_back({ make_key(ENTITY_VEHICLE, 43), 2350, 1200 });
    m.entries.push_back({ make_key(ENTITY_SOLDIER, 44), 0, 0 });
    std::vector<u8> bytes = encode(m);
    printf("  three entries: %zu bytes (MiusPlayer: 20 bytes an entry, the whole list every second)\n", bytes.size());
    CHECK(decode(bytes, b) && b.list == 77 && b.whole && b.entries.size() == 3 && b.entries[1] == m.entries[1] && b.entries[2] == m.entries[2]);
    SightMsg empty;
    CHECK(encode(empty).empty() || !decode(encode(empty), b));     // nothing and not whole: not a message
    empty.whole = true;
    CHECK(decode(encode(empty), b) && b.whole && b.entries.empty());   // (an empty list is one)
}

// A game's visibility manager: on the host, what each side has spotted (set by the test, rebuilt every half second); on a
// joining game, the list it has been told to use.
struct MockSight : ISight {
    u32 gen = 0;
    std::vector<SightEntry> spotted[2];          // [own side]
    int built[2] = { 0, 0 };
    bool using_list = false;
    std::vector<SightEntry> used;
    u32 generation() override { return gen; }
    bool build(bool own_side, std::vector<SightEntry> &out) override
    {
        built[own_side]++;
        out = spotted[own_side];
        return true;
    }
    void use(const std::vector<SightEntry> *list) override
    {
        using_list = list != nullptr;
        if (list) used = *list;
        else used.clear();
    }
    static bool same(std::vector<SightEntry> a, std::vector<SightEntry> b)
    {
        auto by = [](const SightEntry &x, const SightEntry &y) { return x.unit < y.unit; };
        std::sort(a.begin(), a.end(), by);
        std::sort(b.begin(), b.end(), by);
        return a == b;
    }
};

static void test_sight_session()
{
    printf("sight: co-op, host + 2 joining games, 50 ms one way, 5%% loss; the host's side spotting and losing enemies\n");
    g_now = 0;
    Net net;
    LinkConditions lc;
    lc.latency = 0.05;
    lc.loss = 0.05;
    Game host = make_game(net, 1, Role::Host, lc, 90, 0);
    Game c1 = make_game(net, 2, Role::Client, lc, 90, 921);
    Game c2 = make_game(net, 3, Role::Client, lc, 90, 922);
    MockSight mh, m1, m2;
    SightSystem *sh = host.session->system<SightSystem>(), *s1 = c1.session->system<SightSystem>();
    sh->set_access(&mh);
    s1->set_access(&m1);
    c2.session->system<SightSystem>()->set_access(&m2);
    host.session->set_phase(Phase::Battle);
    std::vector<Game *> all = { &host, &c1, &c2 };
    run(all, 2);
    // the enemies: units of the Soviet side
    std::vector<EntityKey> enemies;
    for (auto &u : host.world->units)
        if (host.world->unit_side(u.first) == kSideSoviets) enemies.push_back(u.first);
    u32 rng = 99;
    auto next = [&] { rng = rng * 1664525u + 1013904223u; return rng >> 8; };
    std::map<EntityKey, SightEntry> spotted;
    size_t samples = 0, agreed = 0, whole_list_bytes = 0;
    for (int step = 0; step < 60; step++) {        // 30 s: a list every half second
        for (int k = 0; k < 3; k++) {
            EntityKey e = enemies[next() % enemies.size()];
            if (next() % 3 == 0) spotted.erase(e);
            else spotted[e] = { e, (u16)(1000 + next() % 3000), (u16)(next() % 2 ? 0 : 1000 + next() % 500) };
        }
        mh.spotted[1].clear();
        for (auto &kv : spotted) mh.spotted[1].push_back(kv.second);
        whole_list_bytes += 2 * (8 + 20 * mh.spotted[1].size());
        mh.gen++;
        for (int f = 0; f < 30; f++) {
            run(all, 1.0 / 60);
            samples++;
            agreed += m1.using_list && MockSight::same(m1.used, mh.spotted[1]);
        }
    }
    run(all, 1);
    const SightSystem::Stats &st = sh->stats();
    printf("  host: %llu lists built, %llu changes sent to two games (%llu messages); MiusPlayer's whole list at every build: ~%.1f KB, "
           "here ~%.1f KB\n", st.lists_built, st.entries_sent, st.sent, whole_list_bytes / 1024.0, st.entries_sent * 6 / 1024.0);
    printf("  joining game used the host's newest list %.1f%% of the time (the rest: on the way); %zu enemies spotted at the end\n",
           100.0 * agreed / samples, spotted.size());
    CHECK(mh.built[1] == 60 && mh.built[0] == 0);                  // co-op: the host's own side's list, built once for both
    CHECK(m1.using_list && MockSight::same(m1.used, mh.spotted[1]) && m2.using_list && MockSight::same(m2.used, mh.spotted[1]));
    CHECK((double)agreed / samples > 0.8);

    // forged: a joining game sends a list to the host
    SightMsg forged;
    forged.whole = true;
    c1.session->send_msg(kHostSlot, CH_EVENTS, MSG_SIGHT, forged);
    run(all, 0.5);
    CHECK(sh->stats().not_host == 1);

    // a late joiner gets the list whole with the next build
    Game c3 = make_game(net, 4, Role::Client, lc, 90, 923);
    MockSight m3;
    c3.session->system<SightSystem>()->set_access(&m3);
    all.push_back(&c3);
    run(all, 2);
    mh.gen++;
    run(all, 1);
    printf("  late joiner: %zu of %zu spotted enemies in the list it uses\n", m3.used.size(), mh.spotted[1].size());
    CHECK(m3.using_list && MockSight::same(m3.used, mh.spotted[1]));

    // the host goes: a joining game spots for itself again
    host.session->stop();
    std::vector<Game *> left = { &c1, &c2, &c3 };
    run(left, 20);
    printf("  host gone: game 1 %s\n", m1.using_list ? "still uses the host's list" : "spots for itself again");
    CHECK(!m1.using_list && s1->stats().own_again == 1);
}

static void test_sight_versus()
{
    printf("sight: versus - the joining player gets the other side's list; soldiers he has not spotted are animated sparingly\n");
    g_now = 0;
    Net net;
    LinkConditions lc;
    lc.latency = 0.04;
    Game host = make_game(net, 1, Role::Host, lc, 90, 0, true);
    Game c1 = make_game(net, 2, Role::Client, lc, 90, 971, true);
    MockSight mh, m1;
    MockPoses ph(*host.world, 11), p1(*c1.world, 12);
    SightSystem *sh = host.session->system<SightSystem>();
    sh->set_access(&mh);
    c1.session->system<SightSystem>()->set_access(&m1);
    host.session->system<PoseSystem>()->set_access(&ph);
    c1.session->system<PoseSystem>()->set_access(&p1);
    host.session->set_phase(Phase::Battle);
    std::vector<Game *> all = { &host, &c1 };
    run(all, 2);
    EntityKey german = make_key(ENTITY_SOLDIER, 2), german2 = make_key(ENTITY_SOLDIER, 3);
    mh.spotted[0] = { { german2, 1500, 0 } };      // the Soviet side has spotted one of the two
    mh.gen++;
    run(all, 0.5);
    CHECK(mh.built[0] == 1 && mh.built[1] == 0 && MockSight::same(m1.used, mh.spotted[0]));
    int slot = c1.session->authority().local_slot;
    CHECK(sh->other_sees(*host.session, slot, german) == 0 && sh->other_sees(*host.session, slot, german2) == 1 &&
          sh->other_sees(*host.session, slot, make_key(ENTITY_SOLDIER, 41)) == 1);       // (his own: always)
    // both turn all the time for 6 s: the unseen one goes only with the repeat
    u64 sent0 = host.session->system<PoseSystem>()->stats().soldiers_sent;
    int changes_seen = 0, changes_unseen = 0;
    SoldierPose last_seen = p1.poses[german2], last_unseen = p1.poses[german];
    for (int f = 0; f < 360; f++) {
        ph.poses[german].heading[0] += 0.02f;
        ph.poses[german2].heading[0] += 0.02f;
        run(all, 1.0 / 60);
        if (!p1.poses[german2].same(last_seen)) { changes_seen++; last_seen = p1.poses[german2]; }
        if (!p1.poses[german].same(last_unseen)) { changes_unseen++; last_unseen = p1.poses[german]; }
    }
    printf("  6 s of turning: %d updates for the spotted soldier, %d for the unseen one (%llu soldiers sent in all)\n", changes_seen,
           changes_unseen, host.session->system<PoseSystem>()->stats().soldiers_sent - sent0);
    CHECK(changes_seen > 40 && changes_unseen <= 3);
    // spotted: everything at once
    mh.spotted[0].push_back({ german, 1200, 0 });
    mh.gen++;
    run(all, 0.25);
    CHECK(p1.poses[german].same(ph.poses[german]));
    // lost again: still drawn for keep_seen seconds, so still sent as a seen one
    mh.spotted[0].clear();
    mh.gen++;
    run(all, 1);
    CHECK(m1.using_list && m1.used.empty() && sh->other_sees(*host.session, slot, german) == 1);

    // full unit states: one he has not spotted every 3 s, and at once when he does
    for (u32 i = 0; i < 200; i++) {
        host.world->descs.push_back({ i + 1, mix32(i) });
        c1.world->descs.push_back({ i + 1, mix32(i) });
        host.world->places.push_back({ i, mix32(i + 5000) });
        c1.world->places.push_back({ i, mix32(i + 5000) });
    }
    MockStates th(*host.world, 1), t1(*c1.world, 2);
    t1.expect_numbers = true;
    StateSystem *st = host.session->system<StateSystem>(), *sc = c1.session->system<StateSystem>();
    st->set_access(&th);
    sc->set_access(&t1);
    sh->keep_seen = 0.5;                           // (lost sight of: unseen after half a second here)
    mh.spotted[0] = { { german2, 1500, 0 } };
    mh.gen++;
    for (int k = 0; k < 40; k++) { mh.gen++; run(all, 0.25); }    // (every unit's first state, whole: ~400 KB; a list every 0.25 s)
    int loads_seen = 0, loads_unseen = 0;
    for (int f = 0; f < 720; f++) {                // 12 s, both changing ten times a second (standing: 1.6 s apart when seen)
        if (f % 15 == 0) mh.gen++;
        if (f % 6 == 0) {
            th.change(german, f, (u8)f);
            th.change(german2, f, (u8)f);
        }
        auto was_seen = t1.unit[german2], was_unseen = t1.unit[german];
        run(all, 1.0 / 60);
        loads_seen += t1.unit[german2] != was_seen;
        loads_unseen += t1.unit[german] != was_unseen;
    }
    printf("  unit states in 12 s: the spotted soldier's taken %d times, the unseen one's %d\n", loads_seen, loads_unseen);
    CHECK(loads_seen >= 6 && loads_unseen <= 4);
    mh.spotted[0].push_back({ german, 1300, 0 });
    mh.gen++;
    run(all, 0.6);
    CHECK(t1.same_as(th, german));                 // spotted: at once (within the cursor's round)
}

// ---------------------------------------------------------------- the end of a battle
static void test_endgame_messages()
{
    printf("endgame: encoding\n");
    EndEventMsg e, b;
    e.kind = EndKind::Over;
    e.over.result = 5;
    e.over.host_side = kSideGermans;
    e.over.fled = { kSideSoviets };
    e.over.trigger_side = kSideSoviets;
    e.over.trigger_flag = true;
    SideNumbers n;
    n.side = kSideGermans;
    n.begin[0] = 1000;
    n.end[0] = 640;
    e.over.sides = { n };
    std::vector<u8> bytes = encode(e);
    printf("  the host's last word: %zu bytes\n", bytes.size());
    CHECK(decode(bytes, b) && b.kind == EndKind::Over && b.over.result == 5 && b.over.fled.size() == 1 && b.over.trigger_flag &&
          b.over.sides.size() == 1 && b.over.sides[0].end[0] == 640);
    EndEventMsg bad = e;
    bad.over.result = 7;
    CHECK(!decode(encode(bad), b));
    bad = e;
    bad.over.host_side = 0;
    CHECK(!decode(encode(bad), b));
    EndEventMsg f;
    f.kind = EndKind::Flee;
    f.side = kSideSoviets;
    f.flag = true;
    f.seconds = 60;
    CHECK(decode(encode(f), b) && b.kind == EndKind::Flee && b.side == kSideSoviets && b.flag && b.seconds == 60);
}

// A game's trigger manager. The "routines" change it as the engine's do; the "hooks" ask the system as EngineEndgame's do.
// forces[i]: what this game counts of side i (this player's first).
struct MockTrigman : IEndgame {
    EndgameSystem *sys = nullptr;
    u32 code[2];
    bool left[2] = { false, false };
    float count = -1, forces[2] = { 100, 100 };
    u32 mask_ = 0;
    bool truce_count = false, done = false;
    u32 result = 99, evaluated = 0, ended_by_host = 0;
    std::map<u32, SideNumbers> peer;
    bool have_final = false;
    SideNumbers fin[2];
    MockTrigman(u32 mine, u32 other) { code[0] = mine; code[1] = other; }
    int idx(u32 s) const { return s == code[0] ? 0 : s == code[1] ? 1 : -1; }
    // the engine's routines
    void flee_routine(int i) { left[i] = true; count = 60; truce_count = false; }
    void truce_routine(int i, bool want)
    {
        mask_ = want ? mask_ | 1u << i : mask_ & ~(1u << i);
        if ((mask_ & 3) == 3 && !truce_count) { count = 30; truce_count = true; }
    }
    float side_force(int i) const               // the adding-up: the host's count where it has said one
    {
        if (have_final) return fin[i].end[0];
        auto it = peer.find(code[i]);
        return it != peer.end() ? it->second.end[0] : forces[i];
    }
    void evaluate_routine()
    {
        evaluated++;
        float own = side_force(0), other = side_force(1);
        u32 r = left[0] ? 0 : left[1] ? 6 : own > other * 1.2f ? 5 : other > own * 1.2f ? 1 : 3;
        done = true;
        result = sys ? sys->result_here(r) : r;     // (the end routine, past its hook)
        count = -1;
    }
    // the hooks
    void flee_hook(int i, bool manual)
    {
        if (!sys->flee_allowed(code[i], manual)) return;
        bool was = left[i];
        flee_routine(i);
        if (!was) sys->fled(code[i], manual, count);
    }
    void truce_box(bool want) { sys->word(want); }
    void step(float dt)
    {
        if (done || count < 0) return;
        count -= dt;
        if (count > 0) return;
        if (!sys->may_end()) { count = 0.5f; return; }      // (the caller puts the countdown back)
        evaluate_routine();
        EndOver o;
        o.result = result;
        o.host_side = code[0];
        for (int i = 0; i < 2; i++) if (left[i]) o.fled.push_back(code[i]);
        for (int i = 0; i < 2; i++) { SideNumbers n; numbers(code[i], n); n.end[0] = side_force(i); o.sides.push_back(n); }
        sys->ended(o);
    }
    // IEndgame
    bool ready() override { return true; }
    u32 side(int which) override { return code[which]; }
    bool fled(u32 s) override { int i = idx(s); return i >= 0 && left[i]; }
    float countdown() override { return count; }
    bool truce(u32 s) override { int i = idx(s); return i >= 0 && (mask_ >> i & 1); }
    bool numbers(u32 s, SideNumbers &out) override
    {
        int i = idx(s);
        if (i < 0) return false;
        out.side = s;
        out.begin[0] = 100;
        out.end[0] = forces[i];
        return true;
    }
    bool over() override { return done; }
    void flee(u32 s, float seconds) override { int i = idx(s); if (i >= 0) { flee_routine(i); if (seconds > 0) count = seconds; } }
    void set_truce(u32 s, bool want) override { int i = idx(s); if (i >= 0) truce_routine(i, want); }
    void shorten(float seconds) override { if (truce_count && count > seconds) count = seconds; }
    void use_numbers(const SideNumbers &n) override { peer[n.side] = n; }
    void end_now(const EndOver &host) override
    {
        ended_by_host++;
        for (int i = 0; i < 2; i++) {
            left[i] = false;
            for (u32 f : host.fled) left[i] = left[i] || f == code[i];
        }
        int found = 0;
        for (const SideNumbers &n : host.sides) { int i = idx(n.side); if (i >= 0) { fin[i] = n; found |= 1 << i; } }
        have_final = found == 3;
        count = -1;
        truce_count = false;
        evaluate_routine();
    }
};

static void run_battle(std::vector<Game *> &all, std::vector<MockTrigman *> tms, double seconds)
{
    for (double t = 0; t < seconds; t += 1.0 / 60) {
        for (MockTrigman *m : tms) m->step(1.0f / 60);
        run(all, 1.0 / 60);
    }
}

static void test_endgame_coop()
{
    printf("endgame: co-op, host + 2 joining games - a ceasefire needs every player's word; the host's game ends the battle\n");
    g_now = 0;
    Net net;
    LinkConditions lc;
    lc.latency = 0.05;
    lc.loss = 0.05;
    Game host = make_game(net, 1, Role::Host, lc, 30, 0);
    Game c1 = make_game(net, 2, Role::Client, lc, 30, 931);
    Game c2 = make_game(net, 3, Role::Client, lc, 30, 932);
    MockTrigman th(kSideGermans, kSideSoviets), t1(kSideGermans, kSideSoviets), t2(kSideGermans, kSideSoviets);
    EndgameSystem *eh = host.session->system<EndgameSystem>(), *e1 = c1.session->system<EndgameSystem>(),
                  *e2 = c2.session->system<EndgameSystem>();
    th.sys = eh;
    t1.sys = e1;
    t2.sys = e2;
    eh->set_access(&th);
    e1->set_access(&t1);
    e2->set_access(&t2);
    host.session->set_phase(Phase::Battle);
    std::vector<Game *> all = { &host, &c1, &c2 };
    std::vector<MockTrigman *> tms = { &th, &t1, &t2 };
    run_battle(all, tms, 2);
    // a joining game's own trigger manager would have the side withdraw: not acted on
    t1.flee_hook(0, false);
    run_battle(all, tms, 0.5);
    CHECK(!t1.left[0] && !th.left[0] && e1->stats().flees_dropped == 1);
    // a joining game's own countdown runs out: it waits for the host's game
    t1.count = 0.1f;
    run_battle(all, tms, 1);
    CHECK(!t1.done && e1->stats().waited >= 1);
    t1.count = -1;
    // two of three players want a ceasefire: nothing yet
    t1.truce_box(true);
    th.truce_box(true);
    run_battle(all, tms, 1);
    printf("  two words of three: ceasefire bits host %u, game 2 %u; words %x\n", th.mask_, t2.mask_, e2->words());
    CHECK(th.mask_ == 0 && t1.mask_ == 0 && t2.mask_ == 0 && e2->words() != 0);
    // the third: the players' side asks, the computer's accepts, the countdown is cut to five seconds everywhere
    t2.truce_box(true);
    run_battle(all, tms, 1);
    printf("  three words: bits %u %u %u, countdowns %.1f %.1f %.1f\n", th.mask_, t1.mask_, t2.mask_, th.count, t1.count, t2.count);
    CHECK(th.mask_ == 3 && t1.mask_ == 3 && t2.mask_ == 3 && th.count <= 5 && t1.count <= 5 && t2.count <= 5);
    // game 2 counts the enemy otherwise (its own verdict would be another); it works the result out from the host's numbers
    t2.forces[1] = 40;
    run_battle(all, tms, 6);
    printf("  over: host result %u; games 1 and 2 %u and %u (verdicts replaced: %llu); "
           "game 1 waited %llu times\n", th.result, t1.result, t2.result, e2->stats().verdicts_replaced, e1->stats().waited);
    CHECK(th.done && t1.done && t2.done && th.result == 3 && t1.result == 3 && t2.result == 3);
    CHECK(t2.have_final && t1.ended_by_host == 1 && t2.ended_by_host == 1 && th.evaluated == 1);
}

static void test_endgame_versus()
{
    printf("endgame: versus - the host's game counts both sides' force, each game withdraws its own side; the host ends the battle\n");
    g_now = 0;
    Net net;
    LinkConditions lc;
    lc.latency = 0.04;
    Game host = make_game(net, 1, Role::Host, lc, 30, 0, true);
    Game c1 = make_game(net, 2, Role::Client, lc, 30, 981, true);
    MockTrigman th(kSideGermans, kSideSoviets), t1(kSideSoviets, kSideGermans);
    EndgameSystem *eh = host.session->system<EndgameSystem>(), *e1 = c1.session->system<EndgameSystem>();
    th.sys = eh;
    t1.sys = e1;
    eh->set_access(&th);
    e1->set_access(&t1);
    host.session->set_phase(Phase::Battle);
    std::vector<Game *> all = { &host, &c1 };
    std::vector<MockTrigman *> tms = { &th, &t1 };
    run_battle(all, tms, 2);
    // the host's count is every game's: the joining game has not carried out every hit (99 for the 70 left of its own side)
    th.forces[0] = 80;
    th.forces[1] = 70;
    t1.forces[0] = 99;
    t1.forces[1] = 90;
    run_battle(all, tms, 1.5);
    printf("  the host counts the Soviet force as %.0f; the joining game has %.0f for its own side (99 by its own count) and %.0f\n",
           th.side_force(1), t1.side_force(0), t1.side_force(1));
    CHECK(th.side_force(1) == 70 && t1.side_force(0) == 70 && t1.side_force(1) == 80);
    // a joining game of an older version still sends its own count: not used
    SideNumbersMsg old;
    SideNumbers its;
    t1.numbers(kSideSoviets, its);
    old.sides.push_back(its);
    c1.session->send_msg(kHostSlot, CH_LATEST, MSG_SIDE_NUMBERS, old);
    run_battle(all, tms, 0.5);
    CHECK(th.peer.empty() && th.side_force(1) == 70);
    // the host's trigger manager would have the Soviets withdraw: theirs to decide
    th.flee_hook(1, false);
    run_battle(all, tms, 0.5);
    CHECK(!th.left[1] && !t1.left[0]);
    // the Soviet player's game has its side withdraw: carried out in the host's game, the same countdown
    t1.flee_hook(0, false);
    run_battle(all, tms, 0.5);
    printf("  Soviets withdraw: host's countdown %.1f, joining game's %.1f\n", th.count, t1.count);
    CHECK(th.left[1] && t1.left[0] && std::fabs(th.count - t1.count) < 0.2f);
    // forged: a joining game says the battle is over
    EndEventMsg forged;
    forged.kind = EndKind::Over;
    forged.over.host_side = kSideSoviets;
    forged.over.result = 6;
    c1.session->send_msg(kHostSlot, CH_EVENTS, MSG_END_EVENT, forged);
    run_battle(all, tms, 61);
    printf("  over: host result %u (the Soviets left), joining game %u (6 - the host's), its final German force %.0f\n", th.result,
           t1.result, t1.side_force(1));
    CHECK(eh->stats().not_host == 1 && th.done && t1.done && th.result == 6 && t1.result == 0 && t1.ended_by_host == 1);
    CHECK(t1.side_force(1) == 80 && t1.side_force(0) == 70);
    // should its own numbers have given another verdict, the host's stands
    CHECK(e1->result_here(4) == 0 && e1->stats().verdicts_replaced == 1);
}

// ---------------------------------------------------------------- ground
static const u32 kNeutral = 0x5455454e;            // 'NEUT'

static void test_ground_messages()
{
    printf("ground: encoding\n");
    GroundMsg m, b;
    m.cells = 400;
    m.holders = { kSideGermans, kSideSoviets };
    m.changes = { { 3u, (u8)0 }, { 4u, (u8)1 }, { 250u, (u8)0 }, { 399u, (u8)1 } };
    std::vector<u8> bytes = encode(m);
    printf("  four cells changing hands: %zu bytes (MiusPlayer: a 220-byte record per block of 32 cells)\n", bytes.size());
    CHECK(decode(bytes, b) && b.cells == 400 && !b.whole && b.changes == m.changes && b.holders == m.holders);
    GroundMsg bad = m;
    bad.changes.push_back({ 400u, (u8)0 });        // beyond the map
    CHECK(!decode(encode(bad), b));
    bad = m;
    bad.changes[1].second = 2;                     // a holder not named
    CHECK(!decode(encode(bad), b));
    bad = m;
    std::swap(bad.changes[0], bad.changes[1]);     // not ascending
    CHECK(!decode(encode(bad), b));
}

// A game's cells. Its own scan (capture_own) is the game's capture called by the game: refused while following unless it
// confirms the holder.
struct MockGround : IGround {
    std::vector<u32> cell;
    bool following = false;
    u64 refused = 0, captures = 0;
    explicit MockGround(u32 n) : cell(n, kNeutral) {}
    void capture_own(u32 i, u32 side)
    {
        if (following && cell[i] != side) { refused++; return; }
        cell[i] = side;
        captures++;
    }
    bool cells(std::vector<u32> &out) override { out = cell; return true; }
    void follow(bool on) override { following = on; }
    u32 hold(const u32 *want, u32 count) override
    {
        if (count != cell.size()) return 0;
        u32 n = 0;
        for (u32 i = 0; i < count; i++)
            if (want[i] && cell[i] != want[i]) { cell[i] = want[i]; n++; }
        return n;
    }
};

// A trigger manager that looks at a cell as it ends its battle by the host's word.
struct GroundCheckTrigman : MockTrigman {
    MockGround *ground = nullptr;
    u32 at = 0, want = 0;
    bool had_it = false;
    GroundCheckTrigman(u32 a, u32 b) : MockTrigman(a, b) {}
    void end_now(const EndOver &host) override
    {
        had_it = ground->cell[at] == want;
        MockTrigman::end_now(host);
    }
};

static void test_ground_session()
{
    printf("ground: host + 2 joining games, 50 ms one way, 5%% loss, 400 cells; platoons taking ground on both sides\n");
    g_now = 0;
    Net net;
    LinkConditions lc;
    lc.latency = 0.05;
    lc.loss = 0.05;
    Game host = make_game(net, 1, Role::Host, lc, 30, 0);
    Game c1 = make_game(net, 2, Role::Client, lc, 30, 941);
    Game c2 = make_game(net, 3, Role::Client, lc, 30, 942);
    const u32 kCells = 400;
    MockGround gh(kCells), g1(kCells), g2(kCells);
    GroundSystem *sh = host.session->system<GroundSystem>(), *s1 = c1.session->system<GroundSystem>();
    sh->set_access(&gh);
    s1->set_access(&g1);
    c2.session->system<GroundSystem>()->set_access(&g2);
    host.session->set_phase(Phase::Battle);
    std::vector<Game *> all = { &host, &c1, &c2 };
    run(all, 2);
    u32 rng = 4711;
    auto next = [&] { rng = rng * 1664525u + 1013904223u; return rng >> 8; };
    u64 mius = 0;
    size_t samples = 0, cells_same = 0;
    for (int f = 0; f < 1800; f++) {               // 30 s
        if (f % 6 == 0) {                          // the host's scan: a cell changes hands now and then
            u32 i = next() % kCells;
            u32 to = next() % 2 ? kSideGermans : kSideSoviets;
            gh.capture_own(i, to);
        }
        if (f % 4 == 0) {                          // the joining games' own scans see it otherwise
            g1.capture_own(next() % kCells, next() % 2 ? kSideGermans : kSideSoviets);
            g2.capture_own(next() % kCells, next() % 2 ? kSideGermans : kSideSoviets);
        }
        std::vector<u32> before = gh.cell;
        run(all, 1.0 / 60);
        if (f % 15 == 0) {                         // (MiusPlayer: a record per block of 32 with a change, at its 0.25 s scan)
            static std::vector<u32> last(kCells, kNeutral);
            for (u32 blk = 0; blk < kCells; blk += 32) {
                bool ch = false;
                for (u32 k = blk; k < std::min(kCells, blk + 32); k++) ch = ch || last[k] != gh.cell[k];
                mius += ch ? 2 * 220 : 0;
            }
            last = gh.cell;
        }
        samples += kCells;
        for (u32 i = 0; i < kCells; i++) cells_same += g1.cell[i] == gh.cell[i];
    }
    run(all, 1);
    size_t same1 = 0, same2 = 0;
    for (u32 i = 0; i < kCells; i++) { same1 += g1.cell[i] == gh.cell[i]; same2 += g2.cell[i] == gh.cell[i]; }
    const GroundSystem::Stats &st = sh->stats();
    printf("  %zu and %zu of %u cells held as on the host; game 1 matched it %.2f%% of the time; its own captures left to the "
           "host: %llu\n", same1, same2, kCells, 100.0 * cells_same / samples, g1.refused);
    printf("  host sent %llu changes in %llu messages (MiusPlayer's blocks: ~%.1f KB)\n", st.changes_sent, st.messages, mius / 1024.0);
    CHECK(same1 == kCells && same2 == kCells && g1.refused > 100 && g1.following);
    CHECK((double)cells_same / samples > 0.99);

    // forged: a joining game sends cells to the host
    GroundMsg forged;
    forged.cells = kCells;
    forged.whole = true;
    c1.session->send_msg(kHostSlot, CH_EVENTS, MSG_GROUND, forged);
    run(all, 0.5);
    CHECK(sh->stats().not_host == 1);

    // a late joiner: every cell
    Game c3 = make_game(net, 4, Role::Client, lc, 30, 943);
    MockGround g3(kCells);
    c3.session->system<GroundSystem>()->set_access(&g3);
    all.push_back(&c3);
    run(all, 2);
    CHECK(g3.cell == gh.cell);

    // the end of the battle: the host's last capture goes before its end, and the joining game has it before its result
    MockTrigman th(kSideGermans, kSideSoviets);
    GroundCheckTrigman t1(kSideGermans, kSideSoviets);
    EndgameSystem *eh = host.session->system<EndgameSystem>(), *e1 = c1.session->system<EndgameSystem>();
    th.sys = eh;
    t1.sys = e1;
    eh->set_access(&th);
    e1->set_access(&t1);
    t1.ground = &g1;
    run(all, 0.5);
    t1.at = 17;
    t1.want = gh.cell[17] == kSideGermans ? kSideSoviets : kSideGermans;
    gh.capture_own(17, t1.want);
    th.count = 0.001f;                             // the host's battle runs out in this very step
    std::vector<MockTrigman *> tms = { &th, &t1 };
    std::vector<Game *> two = { &host, &c1 };
    run_battle(two, tms, 1);
    printf("  host's last capture %s the joining game when it ended its battle\n", t1.had_it ? "was in" : "had NOT reached");
    CHECK(th.done && t1.done && t1.had_it);
    eh->set_access(nullptr);
    e1->set_access(nullptr);

    // the host goes: a joining game takes its own ground again
    host.session->stop();
    std::vector<Game *> left = { &c1, &c2, &c3 };
    run(left, 20);
    CHECK(!g1.following);
}

// ---------------------------------------------------------------- map objects
static void test_objects_messages()
{
    printf("objects: encoding\n");
    ObjectsMsg m, b;
    ObjectState ruin, tree;
    ruin.cell = 12; ruin.id = 0x1234567; ruin.state = ObjectState::kGone | ObjectState::kChanged; ruin.level = 3; ruin.health = 0;
    tree.cell = 200; tree.id = 77; tree.state = ObjectState::kChanged; tree.health = 40;
    for (int i = 0; i < 12; i++) tree.matrix[i] = 0.5f * i;
    m.list = { ruin, tree };
    std::vector<u8> bytes = encode(m);
    printf("  a ruin and a bent tree: %zu bytes (MiusPlayer: a 220-byte record)\n", bytes.size());
    CHECK(decode(bytes, b) && b.list.size() == 2 && b.list[0].caught_up(ruin) && b.list[1].caught_up(tree) && b.list[1].matrix[11] == 5.5f);
    CHECK(b.list[0].signature() == ruin.signature() && b.list[1].signature() == tree.signature());
    ObjectsMsg bad = m;
    bad.list[0].id = 0;                            // no object
    CHECK(!decode(encode(bad), b));
    ObjectState lower = ruin;
    lower.level = 2;
    CHECK(!lower.caught_up(ruin) && ruin.caught_up(lower));
}

// A game's map objects, as the engine's behave: a building collapses a damage level a moment after a hit that takes its
// health to nothing (three levels and it is a ruin); another object breaks at no health, bends from a strong hit.
struct MockObjects : IMapObjects {
    struct Obj { ObjectState s; bool building = false; };
    struct Later { double at; u32 index; int levels; };
    std::vector<Obj> obj;
    std::vector<Later> later;
    std::vector<u32> hit_list;
    std::map<u64, u32> by_key;
    bool following = false;
    u64 dropped = 0, own = 0;
    static constexpr float kHealth0 = 100;
    explicit MockObjects(u32 n)
    {
        obj.resize(n);
        for (u32 i = 0; i < n; i++) {
            ObjectState &s = obj[i].s;
            s.cell = (u8)(i % 200);
            s.id = i * 7919u + 1;
            s.health = kHealth0;
            s.matrix[0] = s.matrix[4] = s.matrix[8] = 1;
            s.matrix[9] = (float)i;
            s.matrix[11] = 0.5f * i;
            obj[i].building = i % 10 == 0;
            by_key[(u64)s.id << 8 | s.cell] = i;
        }
    }
    void step(double now)
    {
        for (size_t k = 0; k < later.size();) {
            if (now < later[k].at) { k++; continue; }
            ObjectState &s = obj[later[k].index].s;
            s.level = (u8)std::min(3, s.level + later[k].levels);
            s.state |= ObjectState::kChanged;
            s.health = s.level >= 3 ? 0 : kHealth0;
            if (s.level >= 3) s.state |= ObjectState::kGone;
            later.erase(later.begin() + k);
        }
    }
    void damage(u32 i, float energy, double now)
    {
        Obj &o = obj[i];
        if (o.s.gone()) return;
        if (o.building) {
            o.s.health -= energy;
            if (o.s.health <= 0) {                 // (a collapse: a level for every 100 beyond)
                int levels = 1 + (int)(-o.s.health / kHealth0);
                o.s.health = 0;
                later.push_back({ now + 0.3, i, levels });
            }
            return;
        }
        o.s.health -= energy;
        if (o.s.health <= 0) { o.s.health = 0; o.s.state |= ObjectState::kGone; return; }
        if (energy > 40) bend(i, energy);
    }
    void bend(u32 i, float how)
    {
        ObjectState &s = obj[i].s;
        if (s.gone()) return;
        s.state |= ObjectState::kChanged;
        s.matrix[1] += how * 0.001f;
        s.matrix[3] -= how * 0.001f;
    }
    void shell(u32 i, float energy, double now)    // a hit of this game's own
    {
        if (following) { dropped++; return; }
        own++;
        damage(i, energy, now);
        hit_list.push_back(i);
    }
    u32 count() override { return (u32)obj.size(); }
    int read(u32 i, ObjectState &s) override
    {
        if (i >= obj.size()) return -1;
        s = obj[i].s;
        return (s.state & 0x2c) || s.level || s.health < kHealth0 - 0.01f ? 1 : 0;
    }
    void hits(std::vector<u32> &out) override { out.swap(hit_list); hit_list.clear(); }
    void follow(bool on) override { following = on; }
    bool find(u8 cell, u32 id, u32 &index) override
    {
        auto it = by_key.find((u64)id << 8 | cell);
        if (it == by_key.end()) return false;
        index = it->second;
        return true;
    }
    u32 apply(u32 i, const ObjectState &host) override
    {
        Obj &o = obj[i];
        if (host.level > o.s.level || (host.gone() && !o.s.gone())) {
            if (o.building) {
                if (o.s.gone()) return 0;
                damage(i, o.s.health * 1.05f + 1, g_now);    // (exactly one level)
                return kObjCollapsed;
            }
            o.s.state |= ObjectState::kGone;
            return kObjHidden;
        }
        u32 did = 0;
        if (host.moved() && host.level == o.s.level) {
            o.s.state |= ObjectState::kChanged;
            if (memcmp(o.s.matrix, host.matrix, sizeof host.matrix)) { memcpy(o.s.matrix, host.matrix, sizeof host.matrix); did |= kObjMoved; }
        }
        if (host.health < o.s.health - 0.01f) { o.s.health = host.health; did |= kObjHealth; }
        return did;
    }
    // objects not as the host has them
    size_t differ(MockObjects &host)
    {
        size_t n = 0;
        for (u32 i = 0; i < obj.size(); i++) {
            ObjectState h, here;
            int rh = host.read(i, h), r = read(i, here);
            n += rh == 1 ? !here.caught_up(h) || here.level > h.level : r == 1;      // (a level beyond the host's: hit twice)
        }
        return n;
    }
};

static void test_objects_session()
{
    printf("objects: host + 2 joining games, 50 ms one way, 5%% loss, 20000 objects; shells on every side, tanks bending trees\n");
    g_now = 0;
    Net net;
    LinkConditions lc;
    lc.latency = 0.05;
    lc.loss = 0.05;
    Game host = make_game(net, 1, Role::Host, lc, 30, 0);
    Game c1 = make_game(net, 2, Role::Client, lc, 30, 951);
    Game c2 = make_game(net, 3, Role::Client, lc, 30, 952);
    const u32 kObjects = 20000;
    MockObjects oh(kObjects), o1(kObjects), o2(kObjects);
    MapObjectSystem *sh = host.session->system<MapObjectSystem>(), *s1 = c1.session->system<MapObjectSystem>();
    sh->set_access(&oh);
    s1->set_access(&o1);
    c2.session->system<MapObjectSystem>()->set_access(&o2);
    host.session->set_phase(Phase::Battle);
    std::vector<Game *> all = { &host, &c1, &c2 };
    std::vector<MockObjects *> mocks = { &oh, &o1, &o2 };
    run(all, 2);
    u32 rng = 8191;
    auto next = [&] { rng = rng * 1664525u + 1013904223u; return rng >> 8; };
    const float kEnergy[] = { 20, 60, 150, 350 };
    size_t samples = 0, matched = 0;
    double mius = 0;
    for (int f = 0; f < 1800; f++) {               // 30 s
        if (f % 3 == 0) oh.shell(next() % kObjects, kEnergy[next() % 4], g_now);
        if (f % 30 == 0) oh.bend(next() % kObjects, 50);           // (no hit: found by the pass)
        if (f % 4 == 0) {
            o1.shell(next() % kObjects, kEnergy[next() % 4], g_now);
            o2.shell(next() % kObjects, kEnergy[next() % 4], g_now);
        }
        for (MockObjects *m : mocks) m->step(g_now);
        run(all, 1.0 / 60);
        if (f % 60 == 59) {
            size_t damaged = 0;
            for (u32 i = 0; i < kObjects; i++) {
                ObjectState h, here;
                if (oh.read(i, h) != 1) continue;
                damaged++;
                o1.read(i, here);
                matched += here.caught_up(h);
            }
            samples += damaged;
        }
        if (f % 600 == 599) {                      // (MiusPlayer sent every damaged object again every 10 s)
            size_t damaged = 0;
            ObjectState h;
            for (u32 i = 0; i < kObjects; i++) damaged += oh.read(i, h) == 1;
            mius += damaged * 110.0 * 2;
        }
    }
    for (int f = 0; f < 300; f++) { for (MockObjects *m : mocks) m->step(g_now); run(all, 1.0 / 60); }
    const MapObjectSystem::Stats &st = sh->stats(), &r1 = s1->stats();
    mius += st.sent * 110.0;
    size_t damaged = 0;
    ObjectState tmp;
    for (u32 i = 0; i < kObjects; i++) damaged += oh.read(i, tmp) == 1;
    size_t d1 = o1.differ(oh), d2 = o2.differ(oh);
    printf("  %zu objects damaged on the host; %zu and %zu not as there in the joining games; game 1 had the host's %.1f%% of the time\n",
           damaged, d1, d2, 100.0 * matched / std::max<size_t>(1, samples));
    printf("  game 1: %llu collapsed, %llu hidden, %llu moved, %llu damaged; %llu tried again, %llu left; its own hits left to the host: %llu\n",
           r1.collapsed, r1.hidden, r1.moved, r1.damaged, r1.retried, r1.gave_up, o1.dropped);
    printf("  host sent %llu states, %.1f KB (MiusPlayer: ~%.1f KB)\n", st.sent, st.bytes / 1024.0, mius / 1024.0);
    CHECK(damaged > 500 && d1 == 0 && d2 == 0 && r1.gave_up == 0 && o1.dropped > 100 && o1.own == 0 && o1.following);
    CHECK(r1.collapsed > 0 && r1.hidden > 0 && r1.moved > 0 && r1.retried > 0 && s1->waiting() == 0);
    CHECK((double)matched / samples > 0.97);

    // forged: a joining game sends objects to the host
    ObjectsMsg forged;
    forged.list.push_back(oh.obj[5].s);
    forged.list[0].state = ObjectState::kGone;
    c1.session->send_msg(kHostSlot, CH_EVENTS, MSG_OBJECTS, forged);
    run(all, 0.5);
    CHECK(sh->stats().not_host == 1 && !oh.obj[5].s.gone());

    // a late joiner: every damaged object
    Game c3 = make_game(net, 4, Role::Client, lc, 30, 953);
    MockObjects o3(kObjects);
    c3.session->system<MapObjectSystem>()->set_access(&o3);
    all.push_back(&c3);
    mocks.push_back(&o3);
    for (int f = 0; f < 600; f++) { for (MockObjects *m : mocks) m->step(g_now); run(all, 1.0 / 60); }
    size_t d3 = o3.differ(oh);
    printf("  a player who joined late: %zu not as on the host after 10 s\n", d3);
    CHECK(d3 == 0);

    // the host goes: a joining game hits its own objects again
    host.session->stop();
    std::vector<Game *> left = { &c1, &c2, &c3 };
    run(left, 20);
    CHECK(!o1.following);
}

// ---------------------------------------------------------------- fires
static FireStart make_fire(float x, float z, bool big, u32 flags)
{
    FireStart f;
    float place[4] = { x, 0.5f, z, 1 }, value = big ? 2.5f : 1.0f;
    memcpy(f.desc, place, sizeof place);
    f.desc[4] = flags;
    f.desc[5] = 3;
    f.desc[8] = 0x3f800000;
    memcpy(&f.value, &value, 4);
    f.has_flame = f.has_smoke = true;
    f.flame = big ? "flame_big" : "flame_sm";
    f.smoke = big ? "smoke" : "smoke_sm";
    return f;
}

static void test_fires_messages()
{
    printf("fires: encoding\n");
    FiresMsg m, b;
    for (int i = 0; i < 6; i++) m.fires.push_back(make_fire(100.0f + i, 250.0f - i, i % 3 == 0, 0x11));
    m.fires[5].has_smoke = false;
    m.fires[5].smoke.clear();
    std::vector<u8> bytes = encode(m);
    printf("  a fire wave of six: %zu bytes (MiusPlayer: six 220-byte records)\n", bytes.size());
    CHECK(decode(bytes, b) && b.fires.size() == 6 && b.fires[0] == m.fires[0] && b.fires[1] == m.fires[1] && b.fires[5] == m.fires[5]);
    FiresMsg bad = m;
    bad.fires[2].flame = std::string(30, 'x');     // a name longer than the game's
    CHECK(encode(bad).empty() || !decode(encode(bad), b));
}

// A game's fire manager: its spread draws from a generator of its own (seeded otherwise in each game).
struct MockFires : IFires {
    std::vector<FireStart> burning, out;
    u64 tied = 0, dropped = 0, own = 0;
    bool following = false;
    u32 rng;
    explicit MockFires(u32 seed) : rng(seed) {}
    u32 next() { rng = rng * 1664525u + 1013904223u; return rng >> 8; }
    void spread()                                  // a fire wave: a few spots around what burns
    {
        int n = 1 + next() % 6;
        for (int i = 0; i < n; i++) {
            FireStart f = make_fire((float)(next() % 2000), (float)(next() % 2000), next() % 4 == 0, 0x11);
            if (following) { dropped++; continue; }
            own++;
            burning.push_back(f);
            out.push_back(f);
        }
    }
    void vehicle_burns() { tied++; }               // (tied to something: each game's own, never sent)
    void started(std::vector<FireStart> &o) override { o.swap(out); out.clear(); }
    void follow(bool on) override { following = on; }
    bool start(const FireStart &f) override { burning.push_back(f); return true; }
};

static void test_fires_session()
{
    printf("fires: host + 2 joining games, 50 ms one way, 5%% loss; a fire wave every 0.5 s in every game\n");
    g_now = 0;
    Net net;
    LinkConditions lc;
    lc.latency = 0.05;
    lc.loss = 0.05;
    Game host = make_game(net, 1, Role::Host, lc, 30, 0);
    Game c1 = make_game(net, 2, Role::Client, lc, 30, 961);
    Game c2 = make_game(net, 3, Role::Client, lc, 30, 962);
    MockFires fh(1), f1(2), f2(3);
    FireSystem *sh = host.session->system<FireSystem>(), *s1 = c1.session->system<FireSystem>();
    sh->set_access(&fh);
    s1->set_access(&f1);
    c2.session->system<FireSystem>()->set_access(&f2);
    std::vector<Game *> all = { &host, &c1, &c2 };
    run(all, 2);
    // a game not in the battle (yet): the host's fires are not started there
    c1.world->battle = c2.world->battle = false;
    fh.spread();
    run(all, 0.5);
    CHECK(f1.burning.empty() && f2.burning.empty() && s1->stats().late > 0);
    fh.burning.clear();
    c1.world->battle = c2.world->battle = true;
    host.session->set_phase(Phase::Battle);
    run(all, 1);
    for (int f = 0; f < 1800; f++) {               // 30 s
        if (f % 30 == 0) { fh.spread(); f1.spread(); f2.spread(); }
        if (f % 300 == 0) { fh.vehicle_burns(); f1.vehicle_burns(); }
        run(all, 1.0 / 60);
    }
    run(all, 1);
    const FireSystem::Stats &st = sh->stats();
    printf("  host started %zu fires on open ground; games 1 and 2 have %zu and %zu, in the host's order: %s; their own spread "
           "left to the host: %llu; burning vehicles each game's own: %llu\n", fh.burning.size(), f1.burning.size(), f2.burning.size(),
           f1.burning == fh.burning && f2.burning == fh.burning ? "yes" : "NO", f1.dropped, f1.tied);
    printf("  host sent %llu fires in %llu messages, %.1f KB (MiusPlayer: %.1f KB)\n", st.sent, st.messages, st.bytes / 1024.0,
           st.sent * 220 / 1024.0);
    CHECK(fh.burning.size() > 100 && f1.burning == fh.burning && f2.burning == fh.burning);
    CHECK(f1.own == 0 && f1.dropped > 100 && f1.tied == 6 && s1->stats().failed == 0);

    // forged: a joining game sends fires to the host
    FiresMsg forged;
    forged.fires.push_back(make_fire(1, 1, true, 0));
    c1.session->send_msg(kHostSlot, CH_EVENTS, MSG_FIRES, forged);
    size_t before = fh.burning.size();
    run(all, 0.5);
    CHECK(sh->stats().not_host == 1 && fh.burning.size() == before);

    // the host goes: a joining game burns its own fields again
    host.session->stop();
    std::vector<Game *> left = { &c1, &c2 };
    run(left, 20);
    f1.spread();
    CHECK(!f1.following && f1.own > 0);
}

// ---------------------------------------------------------------- trenches and craters
static void test_trench_messages()
{
    printf("trench: encoding\n");
    DigsMsg m, b;
    DigRecord d;
    d.squad = 64;
    d.has_pos = true;
    float pos[4] = { 120.5f, 3, -40.25f, 1 };
    memcpy(d.pos, pos, 16);
    d.flags = 1; d.type = 2; d.seed = 0xdeadbeef; d.switch1 = d.switch2 = 1; d.dir = 5; d.cell = 300; d.tile = 12; d.cover = 7;
    d.has_leader = true;
    d.leader = make_key(ENTITY_SOLDIER, 65);
    d.at = { 120, 3, -40 };
    d.stamped = true;
    d.gen = { 12, 300, 2, 5, 3, 0x1d, true, false };
    m.list = { d };
    std::vector<u8> bytes = encode(m);
    printf("  a squad's dig: %zu bytes (MiusPlayer: a 220-byte record)\n", bytes.size());
    CHECK(decode(bytes, b) && b.list.size() == 1 && b.list[0].squad == 64 && !memcmp(b.list[0].pos, d.pos, 16) && b.list[0].gen.cell == 300 &&
          b.list[0].gen.with_squad && b.list[0].leader == d.leader && b.list[0].at.z == -40);
    CratersMsg cm, cb;
    Crater c;
    c.pos[0] = 0x42c80000;
    c.kind = 3;
    c.seed = 77;
    cm.list = { c, c };
    CHECK(decode(encode(cm), cb) && cb.list.size() == 2 && cb.list[1] == c);
    StampsMsg sm, sb;
    sm.list = { Stamp{ 1, 2, 3, 4, 5, 0x23 } };
    CHECK(decode(encode(sm), sb) && sb.list[0] == sm.list[0]);
    DigsMsg bad;
    bad.list = { DigRecord() };                     // no squad
    CHECK(!decode(encode(bad), b));
}

// A game's trench manager. A squad's record says where its trench goes: the game of the player who places the squad
// keeps it up to date, the others still have the battle's first place. The direction a placed squad faces, and a
// crater's shape, come from the manager's random numbers (seeded otherwise in every game).
struct MockTrenches : ITrenches {
    struct Rec {
        u32 flags = 1, type = 2, dir = 0, cell = 0, tile = 0, cover = 0;
        bool operator==(const Rec &o) const { return flags == o.flags && type == o.type && dir == o.dir && cell == o.cell && tile == o.tile && cover == o.cover; }
    };
    std::map<u32, Rec> squads;
    std::vector<Stamp> ground;
    std::set<u64> taken;                           // cells with a trench in them
    std::vector<std::pair<u64, u32>> craters;      // a crater's place and kind, its shape
    std::vector<DigRecord> out_digs;
    std::vector<Stamp> out_stamps;
    std::vector<Crater> out_craters;
    std::set<u64> have, logged;
    std::map<u64, int> listed, mine, theirs;
    ITrenchPolicy *policy = nullptr;
    u32 seed;
    bool ready = true, building = false;          // (building: the battle's own craters, alike in every game)
    u64 dropped = 0, craters_dropped = 0, twice = 0, digs = 0;
    explicit MockTrenches(u32 s) : seed(s)
    {
        for (u32 sq = 32; sq <= 128; sq += 32) squads[sq] = { 1, 2, 0, sq * 3, sq / 32, 0 };
    }
    u32 next() { seed = seed * 1664525u + 1013904223u; return seed >> 8; }
    void put(const Stamp &st) { ground.push_back(st); have.insert(st.key()); taken.insert((u64)st.tile << 32 | st.cell); }
    void dig_here(u32 squad, const float *pos, const GenCall *use, bool injected)
    {
        Rec &r = squads[squad];
        Verdict v = injected || !policy ? Verdict::RunLocal : policy->dig(squad);
        if (v == Verdict::Drop) { dropped++; return; }
        digs++;
        DigRecord d;
        d.squad = squad;
        d.has_pos = pos != nullptr;
        if (pos) memcpy(d.pos, pos, 16);
        d.flags = r.flags; d.type = r.type; d.dir = r.dir; d.cell = r.cell; d.tile = r.tile; d.cover = r.cover; d.seed = seed;
        GenCall c{ r.tile, r.cell, r.type, r.dir, (r.cell + r.dir) % 4, 0x1d, true, false };
        bool free = !taken.count((u64)r.tile << 32 | r.cell);
        if (injected) {
            if (use) put(Stamp{ use->tile, use->cell, use->type, use->dir, use->variant, use->flags });
        } else if ((r.flags & 1) && free) {
            put(Stamp{ c.tile, c.cell, c.type, c.dir, c.variant, c.flags });
            d.stamped = true;
            d.gen = c;
        }
        if (v == Verdict::RunAndReplicate) out_digs.push_back(d);
    }
    void place(u32 squad, float x, float z)        // this game's player puts a squad somewhere
    {
        Rec &r = squads[squad];
        if (!policy || policy->dig(squad) != Verdict::Drop) {
            r.cell = (u32)(x / 32) * 64 + (u32)(z / 32);
            r.tile = 1;
            r.dir = next() % 8;
        }
        float pos[4] = { x, 0, z, 1 };
        dig_here(squad, pos, nullptr, false);
    }
    void dig_all() { for (auto &s : squads) dig_here(s.first, nullptr, nullptr, false); }
    void stamp_outside(const Stamp &st)            // the battle being built asks for a trench
    {
        auto l = listed.find(st.key());
        if (l != listed.end()) { twice++; listed.erase(l); return; }
        if (logged.insert(st.key()).second) out_stamps.push_back(st);
        put(st);
    }
    void shell(float x, float z, u32 kind)
    {
        Verdict v = policy ? policy->crater() : Verdict::RunLocal;
        if (v == Verdict::Drop) { craters_dropped++; return; }
        Crater c;
        memcpy(&c.pos[0], &x, 4);
        memcpy(&c.pos[2], &z, 4);
        c.kind = kind;
        c.seed = seed;
        craters.push_back({ c.key(), building ? (u32)(c.key() % 16) : (next() >> 4) % 16 });
        if (v == Verdict::RunAndReplicate) out_craters.push_back(c);
        else mine[c.key()]++;
    }
    void set_policy(ITrenchPolicy *p) override { policy = p; }
    void made(std::vector<DigRecord> &d, std::vector<Stamp> &s, std::vector<Crater> &c) override
    {
        d.swap(out_digs); out_digs.clear();
        s.swap(out_stamps); out_stamps.clear();
        c.swap(out_craters); out_craters.clear();
    }
    GroundDone dig(const DigRecord &d) override
    {
        if (!ready) return GroundDone::NotReady;
        auto it = squads.find(d.squad);
        if (it == squads.end()) return GroundDone::Missing;
        it->second = { d.flags, d.type, d.dir, d.cell, d.tile, d.cover };
        seed = d.seed;
        dig_here(d.squad, d.has_pos ? (const float *)d.pos : nullptr, d.stamped ? &d.gen : nullptr, true);
        return GroundDone::Done;
    }
    GroundDone stamp(const Stamp &s) override
    {
        if (!ready) return GroundDone::NotReady;
        if (have.count(s.key())) return GroundDone::Had;
        listed[s.key()]++;
        put(s);
        return GroundDone::Done;
    }
    GroundDone crater(const Crater &c) override
    {
        if (!ready) return GroundDone::NotReady;
        u64 k = c.key();
        auto own = mine.find(k);
        if (own != mine.end() && ++theirs[k] <= own->second) return GroundDone::Had;
        seed = c.seed;
        craters.push_back({ k, (next() >> 4) % 16 });
        return GroundDone::Done;
    }
    std::vector<u64> ground_keys() const
    {
        std::vector<u64> k;
        for (const Stamp &s : ground) k.push_back(s.key());
        std::sort(k.begin(), k.end());
        return k;
    }
    std::vector<std::pair<u64, u32>> crater_list() const
    {
        auto c = craters;
        std::sort(c.begin(), c.end());
        return c;
    }
};

static void test_trench_versus()
{
    printf("trench: versus, host (Germans) + a joining game (Soviets); each places its own squads in deployment\n");
    g_now = 0;
    Net net;
    LinkConditions lc;
    lc.latency = 0.05;
    lc.loss = 0.05;
    Game host = make_game(net, 1, Role::Host, lc, 160, 0, true);
    Game c1 = make_game(net, 2, Role::Client, lc, 160, 971, true);
    MockTrenches th(11), t1(22);
    TrenchSystem *sh = host.session->system<TrenchSystem>(), *s1 = c1.session->system<TrenchSystem>();
    sh->set_access(&th);
    s1->set_access(&t1);
    std::vector<Game *> all = { &host, &c1 };
    // while the battles are built every game digs for every squad itself (and the joining game shells a little)
    host.world->battle = c1.world->battle = false;
    th.dig_all();
    t1.dig_all();
    th.building = t1.building = true;
    th.shell(500, 500, 2);
    t1.shell(500, 500, 2);
    th.building = t1.building = false;                         // (the same crater from the same cause: not made twice)
    run(all, 2);
    CHECK(th.dropped == 0 && t1.dropped == 0 && th.ground_keys() == t1.ground_keys());
    host.world->battle = c1.world->battle = true;
    host.session->set_phase(Phase::Deployment);
    run(all, 1);
    // deployment: each player places his own squads, again and again; the game also asks for digs of the others'
    for (int round = 0; round < 6; round++) {
        th.place(64, 100.0f + 40 * round, 200);
        th.place(128, 300, 100.0f + 35 * round);
        t1.place(32, 900.0f - 40 * round, 800);
        t1.place(96, 700, 900.0f - 35 * round);
        t1.place(64, 50, 50);                      // (the host's squad: dropped here)
        run(all, 0.5);
    }
    th.dig_all();                                  // deployment ends: every game digs for every squad once more
    t1.dig_all();
    run(all, 1);
    // forged: the joining game says it dug one of the host's squads
    DigsMsg forged;
    DigRecord fd;
    fd.squad = 128;
    fd.cell = 1;
    forged.list = { fd };
    c1.session->send_msg(kHostSlot, CH_EVENTS, MSG_DIGS, forged);
    run(all, 0.5);
    // the battle: the host's craters; the joining game's own are dropped
    host.session->set_phase(Phase::Battle);
    run(all, 1);
    for (int i = 0; i < 40; i++) {
        th.shell(10.0f * i, 7.5f * i, i % 4);
        t1.shell(5.0f * i, 3.0f * i, i % 4);
        run(all, 0.1);
    }
    run(all, 1);
    const TrenchSystem::Stats &a = sh->stats(), &b = s1->stats();
    printf("  %zu trenches in the host's ground, %zu in the joining game's: the same %s; squad 32's record alike: %s\n",
           th.ground.size(), t1.ground.size(), th.ground_keys() == t1.ground_keys() ? "yes" : "NO",
           th.squads[32].cell == t1.squads[32].cell && th.squads[32].dir == t1.squads[32].dir ? "yes" : "NO");
    printf("  digs: host sent %llu, joining game sent %llu; host dropped %llu of the Soviets', joining game %llu of the Germans'; "
           "refused %llu\n", a.digs_sent, b.digs_sent, th.dropped, t1.dropped, a.digs_refused);
    printf("  craters: %zu and %zu, the same: %s; the joining game's own dropped: %llu, one it had made itself: %llu\n",
           th.craters.size(), t1.craters.size(), th.crater_list() == t1.crater_list() ? "yes" : "NO", t1.craters_dropped, b.craters_had);
    CHECK(th.ground_keys() == t1.ground_keys() && th.squads == t1.squads);
    CHECK(a.digs_refused == 1 && th.dropped >= 1 && t1.dropped >= 7 && b.digs_done > 10 && a.digs_done > 10);
    CHECK(th.crater_list() == t1.crater_list() && t1.craters_dropped == 40 && b.craters_had == 1 && th.craters.size() == 41);
}

static void test_trench_coop()
{
    printf("trench: co-op, host + a joining game, then a player who joins late; an operation's battle with old trenches\n");
    g_now = 0;
    Net net;
    LinkConditions lc;
    lc.latency = 0.05;
    lc.loss = 0.05;
    Game host = make_game(net, 1, Role::Host, lc, 160, 0);
    Game c1 = make_game(net, 2, Role::Client, lc, 160, 981);
    MockTrenches th(11), t1(22);
    TrenchSystem *sh = host.session->system<TrenchSystem>(), *s1 = c1.session->system<TrenchSystem>();
    sh->set_access(&th);
    s1->set_access(&t1);
    std::vector<Game *> all = { &host, &c1 };
    host.world->battle = false;
    // the host's battle is built with the operation's trenches (only the host's battle belongs to the operation)
    for (u32 i = 0; i < 12; i++) th.stamp_outside(Stamp{ 3, 1000 + i, 1, i % 8, i % 4, 0x23 });
    th.dig_all();
    c1.world->battle = false;
    run(all, 2);                                   // (the joining game connects while it builds: what came waits)
    CHECK(t1.ground.empty() && s1->stats().stamped == 0);
    t1.dig_all();
    c1.world->battle = host.world->battle = true;
    run(all, 0.5);
    // deployment ends in the joining game too: its battle asks for the operation's trenches with their places for
    // soldiers - those it has made on the host's word already are not made again
    for (u32 i = 0; i < 12; i++) t1.stamp_outside(Stamp{ 3, 1000 + i, 1, i % 8, i % 4, 0x23 });
    host.session->set_phase(Phase::Deployment);
    run(all, 1);
    // co-op: every squad is placed in the host's game (a joining player's placements reach it as orders)
    for (int round = 0; round < 4; round++) {
        for (u32 sq = 32; sq <= 128; sq += 32) th.place(sq, 100.0f * round + sq, 400.0f - sq);
        t1.place(32, 999, 999);                    // (its own dig: dropped, the host's comes)
        run(all, 0.5);
    }
    host.session->set_phase(Phase::Battle);
    for (int i = 0; i < 20; i++) { th.shell(20.0f * i, 11.0f * i, 1); run(all, 0.1); }
    run(all, 1);
    printf("  host: %zu trenches, joining game: %zu (the same: %s; %llu of the operation's stamped on the host's word, %llu of "
           "its own calls left out)\n", th.ground.size(), t1.ground.size(), th.ground_keys() == t1.ground_keys() ? "yes" : "NO",
           s1->stats().stamped, t1.twice);
    CHECK(th.ground_keys() == t1.ground_keys() && s1->stats().stamped == 12 && t1.twice == 12 && t1.dropped >= 4);
    CHECK(th.crater_list() == t1.crater_list() && th.squads == t1.squads);

    // a player who joins late: every placement, the operation's trenches and every crater
    Game c2 = make_game(net, 3, Role::Client, lc, 160, 982);
    MockTrenches t2(33);
    c2.session->system<TrenchSystem>()->set_access(&t2);
    c2.world->battle = false;
    all.push_back(&c2);
    run(all, 1);
    t2.dig_all();                                  // (its battle built: the first digs, as everywhere)
    c2.world->battle = true;
    run(all, 2);
    printf("  late joiner: %zu trenches (the same: %s), %zu craters (the same: %s)\n", t2.ground.size(),
           th.ground_keys() == t2.ground_keys() ? "yes" : "NO", t2.craters.size(), th.crater_list() == t2.crater_list() ? "yes" : "NO");
    CHECK(th.ground_keys() == t2.ground_keys() && th.crater_list() == t2.crater_list() && th.squads == t2.squads);
}

// ---------------------------------------------------------------- battle statistics
static void test_stats_messages()
{
    printf("stats: encoding\n");
    StatsMsg m, b;
    m.first = 41;
    StatEvent hit, flags, count, kill;
    hit.kind = StatKind::Hit;
    hit.bytes.assign(0xd0, 0);
    hit.bytes[4] = 7;
    hit.bytes[0x9c] = 12;
    hit.arg = 3;
    hit.ammo = 10;
    hit.part = PartRef::Index;
    hit.part_index = 5;
    hit.part_value = 0x123;
    flags.kind = StatKind::Flags;
    flags.key = 96;
    flags.arg = 97;
    flags.bytes.assign(kStatFlagsSize, 0);
    flags.bytes[8] = 0x40;
    count.kind = StatKind::Count2;
    count.key = 96;
    count.arg = 2;
    kill.kind = StatKind::Kill;
    kill.killer = make_key(ENTITY_VEHICLE, 4);
    kill.victim = make_key(ENTITY_SOLDIER, 70);
    kill.arg = 1;
    m.events = { hit, flags, count, kill };
    std::vector<u8> bytes = encode(m);
    printf("  a hit, its flags, a counter and a kill: %zu bytes (MiusPlayer: five 220-byte records)\n", bytes.size());
    CHECK(decode(bytes, b) && b.first == 41 && b.events.size() == 4 && b.events[0].bytes == hit.bytes && b.events[0].part_index == 5 &&
          b.events[1].bytes == flags.bytes && b.events[2].kind == StatKind::Count2 && b.events[3].victim == kill.victim);
    StatsMsg bad = m;
    bad.events[1].bytes.resize(10);                // flags of another size
    CHECK(encode(bad).empty() || !decode(encode(bad), b));
}

// A game's statistics: what it has been told, tallied.
struct MockStats : IStatistics {
    std::vector<StatEvent> out;
    bool following = false;
    u64 dropped = 0;
    std::map<std::pair<u32, u32>, u32> counts;     // (kind and which, key) -> how many
    std::map<std::pair<u32, u32>, std::vector<u8>> flags;  // (key, unit) -> OR of what the hits did
    std::vector<std::pair<EntityKey, EntityKey>> kills;
    std::vector<std::pair<u32, u32>> hits;         // number, ammunition
    MockWorld *world;
    explicit MockStats(MockWorld *w) : world(w) {}
    void record(const StatEvent &e)
    {
        switch (e.kind) {
        case StatKind::Hit: hits.push_back({ e.arg, e.ammo }); break;
        case StatKind::Flags: {
            auto &f = flags[{ e.key, e.arg }];
            f.resize(kStatFlagsSize);
            for (size_t i = 0; i < kStatFlagsSize; i++) f[i] |= e.bytes[i];
            break;
        }
        case StatKind::Kill: kills.push_back({ e.killer, e.victim }); break;
        default: counts[{ (u32)e.kind << 8 | e.arg, e.key }]++; break;
        }
    }
    void told(const StatEvent &e)                  // this game's own routines tell its statistics
    {
        if (following) { dropped++; return; }
        record(e);
        out.push_back(e);
    }
    void taken(std::vector<StatEvent> &o) override { o.swap(out); out.clear(); }
    void follow(bool on) override { following = on; }
    StatDone apply(const StatEvent &e) override
    {
        if (e.kind == StatKind::Kill && (!world->units.count(e.killer) || !world->units.count(e.victim))) return StatDone::Missing;
        record(e);
        return StatDone::Done;
    }
    bool same(const MockStats &o, u32 ammo_offset) const
    {
        if (counts != o.counts || flags != o.flags || hits.size() != o.hits.size()) return false;
        for (size_t i = 0; i < hits.size(); i++)
            if (hits[i].first != o.hits[i].first || hits[i].second + ammo_offset != o.hits[i].second) return false;
        std::vector<std::pair<EntityKey, EntityKey>> k;
        for (auto &x : kills) if (o.world->units.count(x.first) && o.world->units.count(x.second)) k.push_back(x);
        return k == o.kills;
    }
};

static StatEvent random_stat(u32 &rng, MockWorld &w, bool unknown_victim = false)
{
    auto next = [&] { rng = rng * 1664525u + 1013904223u; return rng >> 8; };
    StatEvent e;
    switch (unknown_victim ? 2 : next() % 5) {
    case 0:
        e.kind = StatKind::Hit;
        e.bytes.assign(0xc8, 0);
        e.bytes[next() % 0xc8 & ~3u] = (u8)next();
        e.arg = next() % 100;
        e.ammo = 10 + next() % 2;                  // (the host's numbers: 10 and 11)
        break;
    case 1:
        e.kind = StatKind::Flags;
        e.key = 32 * (1 + next() % 4);
        e.arg = e.key + next() % 8;
        e.bytes.assign(kStatFlagsSize, 0);
        e.bytes[next() % kStatFlagsSize] = (u8)(1u << (next() % 8));
        break;
    case 2:
        e.kind = StatKind::Kill;
        e.killer = std::next(w.units.begin(), next() % w.units.size())->first;
        e.victim = unknown_victim ? make_key(ENTITY_SOLDIER, 9999) : std::next(w.units.begin(), next() % w.units.size())->first;
        e.arg = next() % 4;
        break;
    default:
        e.kind = next() % 2 ? StatKind::Count : StatKind::Count2;
        e.key = 32 * (1 + next() % 4);
        e.arg = next() % 6;
        break;
    }
    return e;
}

static void test_stats_session()
{
    printf("stats: host + 2 joining games, 50 ms one way, 5%% loss; every game's own routines tell its statistics\n");
    g_now = 0;
    Net net;
    LinkConditions lc;
    lc.latency = 0.05;
    lc.loss = 0.05;
    Game host = make_game(net, 1, Role::Host, lc, 160, 0);
    Game c1 = make_game(net, 2, Role::Client, lc, 160, 991);
    Game c2 = make_game(net, 3, Role::Client, lc, 160, 992);
    // the same two descriptions, numbered otherwise in the joining games (an operation's battle)
    host.world->descs = { { 10, 0xaaaa }, { 11, 0xbbbb } };
    for (Game *c : { &c1, &c2 }) c->world->descs = { { 20, 0xaaaa }, { 21, 0xbbbb } };
    MockStats mh(host.world.get()), m1(c1.world.get()), m2(c2.world.get());
    StatsSystem *sh = host.session->system<StatsSystem>(), *s1 = c1.session->system<StatsSystem>();
    sh->set_access(&mh);
    s1->set_access(&m1);
    c2.session->system<StatsSystem>()->set_access(&m2);
    host.session->set_phase(Phase::Battle);
    std::vector<Game *> all = { &host, &c1, &c2 };
    run(all, 2);
    u32 rh = 5, r1 = 6, r2 = 7;
    for (int f = 0; f < 1200; f++) {               // 20 s
        if (f % 2 == 0) mh.told(random_stat(rh, *host.world, f == 600));
        if (f % 3 == 0) { m1.told(random_stat(r1, *c1.world, false)); m2.told(random_stat(r2, *c2.world, false)); }
        run(all, 1.0 / 60);
    }
    run(all, 1);
    const StatsSystem::Stats &a = sh->stats(), &b = s1->stats();
    printf("  host: %zu hits, %zu kills, %zu counters, %zu flag records; game 1 the same (its descriptions numbered +10): %s, game 2: %s\n",
           mh.hits.size(), mh.kills.size(), mh.counts.size(), mh.flags.size(), mh.same(m1, 10) ? "yes" : "NO", mh.same(m2, 10) ? "yes" : "NO");
    printf("  game 1: %llu made, %llu for units not here, its own %llu left to the host; host sent %llu events, %.1f KB (MiusPlayer: ~%.1f KB)\n",
           b.applied, b.missing, m1.dropped, a.sent, a.bytes / 1024.0, a.sent * 220 * 1.2 / 1024.0);
    CHECK(mh.same(m1, 10) && mh.same(m2, 10) && m1.dropped > 300 && b.missing == 1 && s1->last() == 600);

    // forged: a joining game sends statistics to the host
    StatsMsg forged;
    forged.events = { random_stat(r1, *c1.world, false) };
    c1.session->send_msg(kHostSlot, CH_EVENTS, MSG_STATS, forged);
    size_t before = mh.hits.size() + mh.kills.size() + mh.counts.size();
    run(all, 0.5);
    CHECK(sh->stats().not_host == 1 && mh.hits.size() + mh.kills.size() + mh.counts.size() == before);

    // a player who joins late: the battle's statistics so far
    Game c3 = make_game(net, 4, Role::Client, lc, 160, 993);
    c3.world->descs = { { 20, 0xaaaa }, { 21, 0xbbbb } };
    MockStats m3(c3.world.get());
    c3.session->system<StatsSystem>()->set_access(&m3);
    all.push_back(&c3);
    run(all, 3);
    printf("  late joiner: %zu hits, %zu kills - the same as the host's: %s\n", m3.hits.size(), m3.kills.size(), mh.same(m3, 10) ? "yes" : "NO");
    CHECK(mh.same(m3, 10) && c3.session->system<StatsSystem>()->last() == 600);

    // and one who joins after a long battle: what happens now does not wait behind all of it
    for (int i = 0; i < 12000; i++) mh.told(random_stat(rh, *host.world, false));
    run(all, 10);
    Game c4 = make_game(net, 5, Role::Client, lc, 160, 994);
    c4.world->descs = { { 20, 0xaaaa }, { 21, 0xbbbb } };
    MockStats m4(c4.world.get());
    c4.session->system<StatsSystem>()->set_access(&m4);
    all.push_back(&c4);
    Connection *line = nullptr;
    for (int i = 0; i < 120 && !line; i++) {
        run(all, 1.0 / 60);
        line = host.session->connection(4);
    }
    run(all, 0.2);
    line = host.session->connection(4);
    CHECK(line != nullptr && line->queued(CH_EVENTS) < 64 && line->queued(CH_BULK) < 256);
    for (int f = 0; f < 60; f++) {
        mh.told(random_stat(rh, *host.world, false));
        run(all, 1.0 / 60);
    }
    run(all, 20);
    printf("  joined after %zu events: the same as the host's: %s\n", (size_t)12660, mh.same(m4, 10) ? "yes" : "NO");
    CHECK(mh.same(m1, 10) && mh.same(m4, 10) && c4.session->system<StatsSystem>()->last() == 12660);

    // the host goes: a joining game counts its own again
    host.session->stop();
    std::vector<Game *> left = { &c1, &c2, &c3, &c4 };
    run(left, 20);
    m1.told(random_stat(r1, *c1.world, false));
    CHECK(!m1.following && !m1.out.empty());
}

#include "tests_steam.inc"
#include "tests_lobby.inc"
#include "tests_ready.inc"
#include "tests_clock.inc"
#include "tests_packed.inc"
#include "tests_join.inc"
#include "tests_report.inc"
#include "tests_setup.inc"
#include "tests_force.inc"
#include "tests_ops.inc"
#include "tests_fixes.inc"
#include "tests_patterns.inc"
#include "tests_netcode.inc"
#include "tests_parity.inc"
#include "tests_crews.inc"
#include "tests_unitlog.inc"
#include "tests_fuzz.inc"
#include "tests_soak.inc"

int main()
{
    log_set_console(false);
    test_bitstream();
    test_quant();
    test_messages();
    test_connection_reliability();
    test_handshake();
    test_rules();
    test_gamedb();
    test_order_messages();
    test_battle_file();
    test_orders_session();
    test_shot_messages();
    test_number_match();
    test_shots_session();
    test_hit_messages();
    test_hits_session();
    test_damage_messages();
    test_damage_session();
    test_state_codec();
    test_state_session();
    test_coop_deployment();
    test_state_versus();
    test_seat_messages();
    test_seats_session();
    test_seats_versus();
    test_pose_messages();
    test_poses_session();
    test_poses_versus();
    test_sight_messages();
    test_sight_session();
    test_sight_versus();
    test_endgame_messages();
    test_endgame_coop();
    test_endgame_versus();
    test_ground_messages();
    test_ground_session();
    test_objects_messages();
    test_objects_session();
    test_fires_messages();
    test_fires_session();
    test_trench_messages();
    test_trench_versus();
    test_trench_coop();
    test_stats_messages();
    test_stats_session();
    test_steam();
    test_program_restart();
    test_lobby();
    test_lobby_sides();
    test_phases_wait();
    test_battle_start_waits();
    test_shared_clock();
    test_slow_game();
    test_host_lost_clock();
    test_kick();
    test_layouts_complete();
    test_packed_files();
    test_steam_join_page();
    test_overlay_ui();
    test_opsave();
    test_operation_turn();
    test_operation_rejoin();
    test_operation_battle_before_tags();
    test_review_fixes();
    test_keep_deployment();
    test_patterns();
    test_crash_dumps();
    test_drift();
    test_hold_back_unseen();
    test_update_notice();
    test_join_features();
    test_reports();
    test_crash_data();
    test_battle_setup();
    test_skirmish_choice();
    test_force_table();
    test_force_network();
    test_force_lobby();
    test_layout_check();
    test_config_empty_values();
    test_burst_loss();
    test_delivery_notices();
    test_rest_after_loss();
    test_playout_follows_line();
    test_wait_for_lost();
    test_play_clock();
    test_places_between();
    test_speed_worked_up();
    test_state_settles();
    test_poses_slow_line();
    test_hits_order();
    test_seats_and_orders_odds();
    test_numbers_late();
    test_number_words();
    test_commander_mode();
    test_crew_places();
    test_crew_deployment();
    test_unit_log();
    test_rate_recovers();
    test_ceasefire();
    test_soak();
    test_fuzz_decoders();
    test_session();
    test_reconnect();
    printf("\n%d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
