// Every network decoder under random and mutated input (reports/Multiplayer mod practices review.md, item 10).
// A small mutation fuzzer without coverage feedback: inputs a decoder accepts join the corpus and are mutated further, so
// it walks into each message's deeper fields. Each accepted input must also survive a round trip: what it decoded to,
// encoded again and decoded again, encodes to the same bytes. Built with "build.bat asan" the same runs check memory.

static u32 g_fuzz_rng = 1;
static u32 fuzz_next()
{
    g_fuzz_rng ^= g_fuzz_rng << 13;
    g_fuzz_rng ^= g_fuzz_rng >> 17;
    g_fuzz_rng ^= g_fuzz_rng << 5;
    return g_fuzz_rng;
}

static std::vector<u8> fuzz_mutate(std::vector<u8> v)
{
    int edits = 1 + fuzz_next() % 4;
    for (int e = 0; e < edits; e++) {
        u32 r = fuzz_next();
        switch (r % 7) {
        case 0: if (!v.empty()) v[fuzz_next() % v.size()] ^= (u8)(1u << (fuzz_next() % 8)); break;          // a bit
        case 1: if (!v.empty()) v[fuzz_next() % v.size()] = (u8)fuzz_next(); break;                           // a byte
        case 2: v.insert(v.begin() + (v.empty() ? 0 : fuzz_next() % (v.size() + 1)), (u8)fuzz_next()); break; // one more
        case 3: if (!v.empty()) v.erase(v.begin() + fuzz_next() % v.size()); break;                           // one less
        case 4: v.resize(v.empty() ? 0 : fuzz_next() % (v.size() + 1)); break;                                // cut short
        case 5: for (u32 n = fuzz_next() % 64; n; n--) v.push_back((u8)fuzz_next()); break;                    // more after
        case 6: if (!v.empty()) v[fuzz_next() % v.size()] = (r >> 8) & 1 ? 0xff : 0; break;                   // extremes
        }
    }
    return v;
}

// What the mutations start from: an empty message, or a filled one where an empty one is not valid.
template <class M> struct FuzzSeed { static M make() { return M(); } };
template <> struct FuzzSeed<DescWordsMsg> {
    static DescWordsMsg make()
    {
        DescWordsMsg m;
        m.generation = m.total = 2;
        m.entries.resize(2);
        for (u32 i = 0; i < 2; i++) {
            m.entries[i].id = i * 300;
            m.entries[i].w[i] = (u16)(1000 + i);
        }
        return m;
    }
};
template <> struct FuzzSeed<ConditionsMsg> {
    static ConditionsMsg make()
    {
        ConditionsMsg m;
        m.entries.push_back({ make_key(ENTITY_SOLDIER, 2), 0.5f });
        return m;
    }
};
template <> struct FuzzSeed<DamageMsg> {
    static DamageMsg make()
    {
        DamageUpdate u;
        u.key = make_key(ENTITY_VEHICLE, 4);
        u.n_modules = u.n_second = 10;
        u.tracks.resize(2);
        u.modules.push_back({ 7u, 0.25f });
        u.second.push_back({ 3, 0.5f, 1 });
        DamageMsg m;
        m.vehicles.push_back(u);
        return m;
    }
};
template <> struct FuzzSeed<PosesMsg> {
    static PosesMsg make()
    {
        SoldierPose p;
        p.want = 7;
        p.group = "crew";
        p.facing_valid = 31;
        GunAngles g;
        g.n = 2;
        PosesMsg m;
        m.soldiers.push_back({ make_key(ENTITY_SOLDIER, 5), p });
        m.guns.push_back({ make_key(ENTITY_VEHICLE, 3), g });
        return m;
    }
};
template <> struct FuzzSeed<SightMsg> {
    static SightMsg make()
    {
        SightMsg m;
        m.entries.push_back({ make_key(ENTITY_SOLDIER, 40), 1000, 0 });
        return m;
    }
};
template <> struct FuzzSeed<ForceMsg> {
    static ForceMsg make()
    {
        ForceMsg m;
        m.force.battle.side = kSideGermans;
        m.force.picks.push_back({ 0u, "ger_pzgren", "pak40", 1u });
        return m;
    }
};
template <> struct FuzzSeed<GroundMsg> {
    static GroundMsg make()
    {
        GroundMsg m;
        m.cells = 12;
        m.holders.push_back(1);
        m.changes.push_back({ 3u, (u8)0 });
        return m;
    }
};

template <class M> static void fuzz_msg(const char *name, int rounds, int &accepted_types, u64 &round_trip_bad)
{
    std::vector<std::vector<u8>> corpus;
    M start = FuzzSeed<M>::make();
    std::vector<u8> seed = encode(start);
    if (!seed.empty()) corpus.push_back(seed);
    int accepted = 0;
    const u64 bad_before = round_trip_bad;
    for (int i = 0; i < rounds; i++) {
        std::vector<u8> in;
        if (corpus.empty() || fuzz_next() % 8 == 0) {
            in.resize(fuzz_next() % 300);
            for (auto &b : in) b = (u8)fuzz_next();
        } else {
            in = fuzz_mutate(corpus[fuzz_next() % corpus.size()]);
        }
        M m;
        if (!decode(in, m)) continue;
        accepted++;
        std::vector<u8> a = encode(m);
        M m2;
        bool ok = !a.empty() && decode(a, m2);
        std::vector<u8> b = ok ? encode(m2) : std::vector<u8>();
        if (!ok || a != b) {
            if (round_trip_bad == bad_before) printf("  %s: accepted input that does not encode back the same way\n", name);
            round_trip_bad++;
        }
        if (corpus.size() < 256) corpus.push_back(in);
        else corpus[fuzz_next() % corpus.size()] = in;
    }
    if (accepted) accepted_types++;
    else printf("  %s: no input was accepted\n", name);
}

static void test_fuzz_decoders()
{
    printf("fuzz: every message decoder, random and mutated input; what decodes must encode back the same\n");
    // an empty text in the middle of a message: what follows it is read from where it was written
    {
        VersionsMsg v, v2;
        v.players.push_back({ 3u, "" });
        v.players.push_back({ 5u, "0.5.7" });
        CHECK(decode(encode(v), v2) && v2.players.size() == 2 && v2.players[0].slot == 3 && v2.players[0].version.empty() &&
              v2.players[1].slot == 5 && v2.players[1].version == "0.5.7");
    }
    g_fuzz_rng = 2026;
    const int R = 4000;
    int types = 0, accepted_types = 0;
    u64 bad = 0;
#define FUZZ(M) do { types++; fuzz_msg<M>(#M, R, accepted_types, bad); } while (0)
    FUZZ(RosterMsg); FUZZ(ChatMsg); FUZZ(ClockMsg); FUZZ(PlayerWishMsg); FUZZ(PlayerTimeMsg); FUZZ(ClockWishesMsg); FUZZ(PhaseReadyMsg); FUZZ(PhaseWaitMsg); FUZZ(EntityManifestMsg); FUZZ(TransformsMsg);
    FUZZ(DescTableMsg); FUZZ(DescWordsMsg); FUZZ(UnitStateMsg); FUZZ(StateResyncMsg); FUZZ(StateSameMsg); FUZZ(LobbyMsg); FUZZ(LobbyWishMsg); FUZZ(ForceMsg); FUZZ(ForceBattleMsg);
    FUZZ(LaunchMsg); FUZZ(LaunchAckMsg); FUZZ(OpOfferMsg); FUZZ(OpStatusMsg); FUZZ(OpEpochMsg); FUZZ(FileBeginMsg); FUZZ(FileBeginPackedMsg); FUZZ(FileTakesMsg); FUZZ(FileStopMsg);
    FUZZ(FileChunkMsg); FUZZ(OrderResultMsg); FUZZ(ShotsMsg); FUZZ(HitsMsg); FUZZ(ConditionsMsg); FUZZ(DamageMsg);
    FUZZ(TrackBreaksMsg); FUZZ(SeatsMsg); FUZZ(PosesMsg); FUZZ(SightMsg); FUZZ(EndEventMsg); FUZZ(SideNumbersMsg);
    FUZZ(GroundMsg); FUZZ(ObjectsMsg); FUZZ(FiresMsg); FUZZ(DigsMsg); FUZZ(StampsMsg); FUZZ(CratersMsg); FUZZ(StatsMsg);
    FUZZ(DriftProbeMsg); FUZZ(DriftAskMsg); FUZZ(DriftDetailMsg); FUZZ(SyncMsg); FUZZ(Order);
    FUZZ(HelloMsg); FUZZ(VersionsMsg); FUZZ(ReportRequestMsg); FUZZ(ReportAskMsg); FUZZ(ReportAnswerMsg);
#undef FUZZ
    printf("  %d message types, %d inputs each: %d accepted some input; %llu accepted inputs that do not encode back alike\n",
           types, R, accepted_types, (unsigned long long)bad);
    CHECK(bad == 0);
    CHECK(accepted_types >= types - 4);          // (a type no random input can form is fine; most must be reached)

    // a state difference against a base: never past either buffer
    u32 deltas_ok = 0;
    for (int i = 0; i < 3000; i++) {
        Blob base(fuzz_next() % 400);
        for (auto &b : base) b = (u8)fuzz_next();
        std::vector<u8> d(fuzz_next() % 200);
        for (auto &b : d) b = (u8)fuzz_next();
        Blob out;
        deltas_ok += decode_delta(base, d.data(), d.size(), fuzz_next() % 600, out);
    }
    printf("  3000 random state differences: %u decoded (each within its sizes)\n", deltas_ok);

    // the connection's packet reader: mutated real packets read nothing past their ends (under "build.bat asan") and never
    // hang it. What they do to its numbers is not checked: real datagrams pass the endpoint's checksum and session check
    // first, so only the connected peer itself could send such junk - and a peer can send worse.
    ConnectionConfig cfg;
    Connection a(cfg), b(cfg);
    a.reset(0);
    b.reset(0);
    std::vector<std::vector<u8>> real;
    double now = 0;
    for (int i = 0; i < 20; i++) {
        now += 0.02;
        u8 x[40] = { (u8)i };
        a.send(CH_EVENTS, 5, x, sizeof x);
        a.send(CH_STATE, 6, x, 10);
        a.write_packets(now, 0, [&](const u8 *p, size_t n) { real.push_back(std::vector<u8>(p, p + n)); b.receive_packet(p, n, now); });
        b.write_packets(now, 0, [&](const u8 *p, size_t n) { a.receive_packet(p, n, now); });
    }
    ReceivedMessage m;
    size_t got = 0;
    for (int i = 0; i < 20000; i++) {
        std::vector<u8> p = fuzz_mutate(real[fuzz_next() % real.size()]);
        b.receive_packet(p.data(), p.size(), now);
        if (i % 50 == 0) b.write_packets(now += 0.001, 0, [&](const u8 *q, size_t n) { a.receive_packet(q, n, now); });
        while (b.receive(m)) got++;
    }
    printf("  20000 mutated packets into a connection: read through, %zu messages taken from them\n", got);
    CHECK(got > 0);
}