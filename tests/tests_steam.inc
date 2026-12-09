// Steam transport tests (included by tests.cpp). Steam itself is a stand-in with Steam's rules: a session must be
// accepted before the peer's messages are delivered (until then they wait), and sending to a peer opens or accepts it.

struct FakeSteamNet;
struct FakeSteam : ISteamMessages {
    FakeSteamNet *net = nullptr;
    u64 id = 0;
    std::set<u64> open;
    std::deque<std::pair<u64, std::vector<u8>>> inbox;
    std::map<u64, std::deque<std::vector<u8>>> held;
    std::deque<u64> requests;
    u64 closed = 0;

    u64 self_id() const override { return id; }
    bool send(u64 to, const u8 *data, size_t size) override;
    int receive(u64 &from, u8 *buf, size_t cap) override
    {
        while (!inbox.empty()) {
            auto m = std::move(inbox.front());
            inbox.pop_front();
            if (m.second.size() > cap) continue;
            from = m.first;
            memcpy(buf, m.second.data(), m.second.size());
            return (int)m.second.size();
        }
        return -1;
    }
    bool next_request(u64 &who) override
    {
        if (requests.empty()) return false;
        who = requests.front();
        requests.pop_front();
        return true;
    }
    bool accept(u64 who) override
    {
        open.insert(who);
        for (auto &b : held[who]) inbox.push_back({ who, std::move(b) });
        held.erase(who);
        return true;
    }
    void close(u64 who) override { open.erase(who); closed++; }
    void deliver(u64 from, const u8 *data, size_t size)
    {
        std::vector<u8> b(data, data + size);
        if (open.count(from)) { inbox.push_back({ from, std::move(b) }); return; }
        if (held[from].empty()) requests.push_back(from);
        if (held[from].size() < 256) held[from].push_back(std::move(b));
    }
};

struct FakeSteamNet {
    std::vector<std::unique_ptr<FakeSteam>> users;
    FakeSteam *make(u64 id)
    {
        users.emplace_back(new FakeSteam());
        users.back()->net = this;
        users.back()->id = id;
        return users.back().get();
    }
};

bool FakeSteam::send(u64 to, const u8 *data, size_t size)
{
    open.insert(to);
    for (auto &u : net->users) if (u->id == to) { u->deliver(id, data, size); return true; }
    return true;          // Steam does not say at once that nobody is there
}

static Session *steam_session(ITransport *t, IWorld *w, Role role, const Address &host, u64 player)
{
    SessionConfig cfg;
    cfg.role = role;
    cfg.host_address = host;
    cfg.client.player_id = player;
    cfg.client.name = "p" + std::to_string(player);
    cfg.server.name = "host";
    Session *s = new Session(t, w, cfg);
    s->add_system<ChatSystem>();
    s->add_system<FileTransferSystem>();
    s->start(g_now);
    return s;
}

static void test_steam()
{
    printf("steam: addresses, presence, a host on UDP and Steam at once, a stranger refused\n");
    Address a;
    CHECK(Address::parse("steam:76561198000000001", kDefaultPort, a) && a.kind == Address::Steam && a.id == 76561198000000001ull);
    CHECK(a.str() == "steam:76561198000000001");
    CHECK(!Address::parse("steam:", kDefaultPort, a) && !Address::parse("steam:12x", kDefaultPort, a) && !Address::parse("steam:0", kDefaultPort, a));
    CHECK(Address::parse("127.0.0.1:2000", kDefaultPort, a) && a.kind == Address::IPv4 && a.port == 2000);

    std::string what;
    CHECK(presence_text(kProtocolVersion, "skirmish") == std::to_string(kProtocolVersion) + " skirmish");
    CHECK(parse_presence(presence_text(kProtocolVersion, "operation").c_str(), kProtocolVersion, what) && what == "operation");
    CHECK(!parse_presence(presence_text(kProtocolVersion + 1, "skirmish").c_str(), kProtocolVersion, what));     // another version
    CHECK(!parse_presence("", kProtocolVersion, what) && !parse_presence("1 Bad!", 1, what) && presence_text(1, "").empty());
    u64 host_id = 0;
    std::string cl = connect_text("root\\programs\\opgame.progpack", 76561198000000007ull);
    CHECK(cl == "root\\programs\\opgame.progpack, +fl_join=steam:76561198000000007");
    CHECK(parse_join(("\"starter_x64.exe\" " + cl).c_str(), host_id) && host_id == 76561198000000007ull);
    CHECK(!parse_join("root\\programs\\opgame.progpack", host_id) && !parse_join("+fl_join=steam:x", host_id));

    // The host serves a UDP player (here loopback) and a Steam player through one session.
    g_now = 0;
    LoopbackHub hub;
    FakeSteamNet steam;
    const u64 kHost = 76561198000000001ull, kFriend = 76561198000000002ull, kStranger = 76561198000000003ull;
    FakeSteam *hs = steam.make(kHost), *fs = steam.make(kFriend), *ss = steam.make(kStranger);
    SteamTransport host_steam(hs), friend_steam(fs);
    host_steam.accept_anyone();
    friend_steam.accept_only(kHost);
    MultiTransport host_t;
    host_t.add(hub.create(1), Address::Loopback);
    host_t.add(&host_steam, Address::Steam);
    MockWorld hw(true), uw(false), fw(false);
    std::unique_ptr<Session> host(steam_session(&host_t, &hw, Role::Host, Address(), 0));
    std::unique_ptr<Session> udp(steam_session(hub.create(2), &uw, Role::Client, Address::loopback(1), 501));
    std::unique_ptr<Session> fr(steam_session(&friend_steam, &fw, Role::Client, Address::steam(kHost), 502));
    auto run_all = [&](double seconds) {
        for (double t = 0; t < seconds; t += 1.0 / 60) {
            g_now += 1.0 / 60;
            host->update(g_now);
            udp->update(g_now);
            fr->update(g_now);
        }
    };
    run_all(2);
    CHECK(udp->connected() && fr->connected());
    CHECK(host->remote_slots().size() == 2);
    CHECK(host_steam.stats().accepted == 1);

    // a stranger's datagrams: the friend's game never sees them, the session goes on
    u8 junk[64] = { 1, 2, 3 };
    for (int i = 0; i < 20; i++) ss->send(kFriend, junk, sizeof junk);
    fr->system<ChatSystem>()->say(*fr, "over steam");
    run_all(1);
    auto &lines = udp->system<ChatSystem>()->lines();
    CHECK(!lines.empty() && lines.back().text == "over steam");
    CHECK(friend_steam.stats().refused >= 1 && fs->held[kStranger].size() == 20);
    CHECK(fr->connected());

    // a datagram too big for one Steam message is refused at the transport, not split
    std::vector<u8> big(SteamTransport::kMaxDatagram + 1);
    CHECK(!friend_steam.send(Address::steam(kHost), big.data(), big.size()) && friend_steam.stats().too_big == 1);
    CHECK(!friend_steam.send(Address::loopback(1), junk, sizeof junk));        // not a Steam address

    // a file both ways over Steam (8 KB pieces in 1200-byte datagrams)
    std::vector<u8> file(200000);
    for (size_t i = 0; i < file.size(); i++) file[i] = (u8)(i * 31 + 7);
    bool got = false;
    fr->system<FileTransferSystem>()->on_completed = [&](int, u32 id, const std::string &, std::vector<u8> &d) { got = id == 9 && d == file; };
    int steam_slot = 0;
    for (int s : host->remote_slots()) if (host->server()->peer(s)->addr.kind == Address::Steam) steam_slot = s;
    CHECK(steam_slot > 0);
    host->system<FileTransferSystem>()->send_file(*host, steam_slot, 9, "battle.cfgpack", file);
    for (int i = 0; i < 100 && !got; i++) run_all(0.1);
    CHECK(got);
    printf("  UDP and Steam players in one session: yes; stranger's 20 datagrams kept from the game: yes; %llu Steam datagrams sent by the host\n",
           (unsigned long long)host_steam.stats().sent);

    fr.reset();
    u64 closed_before = fs->closed;
    { SteamTransport gone(fs); gone.send(Address::steam(kHost), junk, 8); }
    CHECK(fs->closed == closed_before + 1);        // a transport closes the sessions it had when it goes
}
