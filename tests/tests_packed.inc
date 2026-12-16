// Files sent packed (core/pack.h, file_transfer.h), and the page the overlay shows after a Steam join (included by tests.cpp).

static void test_packed_files()
{
    printf("files: packed for a game that takes it, as they are for an older one, junk refused\n");
    // like a save: long runs of nearly the same records
    std::vector<u8> save(600000), back, packed;
    for (size_t i = 0; i < save.size(); i++) save[i] = i % 64 < 8 ? (u8)((i / 64) >> (i % 64)) : (u8)(i % 64);
    CHECK(pack_available());                                // (Windows 8 and later)
    CHECK(pack_bytes(save, packed) && packed.size() < save.size() / 2);
    printf("  a save-like file: %zu -> %zu bytes\n", save.size(), packed.size());
    CHECK(unpack_bytes(packed, save.size(), back) && back == save);
    CHECK(!unpack_bytes(packed, save.size() - 1, back) && !unpack_bytes(packed, save.size() + 1, back) && back.empty());
    std::mt19937 rng(5);
    std::vector<u8> noise(50000);
    for (u8 &b : noise) b = (u8)rng();
    CHECK(!pack_bytes(noise, back) && back.empty());        // not worth it
    CHECK(!pack_bytes(std::vector<u8>(), back) && !unpack_bytes(noise, 70000, back));
    for (int i = 0; i < 200; i++) {                         // a damaged one: refused or other bytes, never a crash
        std::vector<u8> bad = packed;
        bad.resize(1 + rng() % bad.size());
        for (int k = 0; k < 6; k++) bad[rng() % bad.size()] = (u8)rng();
        unpack_bytes(bad, save.size(), back);
    }

    g_now = 0;
    Net net;
    LinkConditions lc;
    lc.latency = 0.03;
    lc.loss = 0.03;
    MockWorld hw(true), cw(false);
    RecordLauncher l;
    std::unique_ptr<Session> host(lobby_session(net.make(1, lc), &hw, Role::Host, 0, nullptr, false));
    std::unique_ptr<Session> cl(lobby_session(net.make(2, lc), &cw, Role::Client, 811, &l, false));
    auto run = [&](double seconds) {
        for (double t = 0; t < seconds; t += 1.0 / 60) {
            g_now += 1.0 / 60;
            host->update(g_now);
            cl->update(g_now);
        }
    };
    run(2);
    const int slot = cl->local_slot();
    auto *hf = host->system<FileTransferSystem>(), *cf = cl->system<FileTransferSystem>();
    CHECK(cl->connected() && hf->takes_packed(slot) && cf->takes_packed(kHostSlot));
    std::vector<u8> got, got_host;
    int files = 0;
    cf->on_completed = [&](int, u32, const std::string &, std::vector<u8> &d) { got = d; files++; };
    hf->on_completed = [&](int, u32, const std::string &, std::vector<u8> &d) { got_host = d; };
    hf->send_file(*host, slot, 0x51, "a.opsave", save);
    for (int i = 0; i < 200 && !files; i++) run(0.1);
    CHECK(files == 1 && got == save && hf->packed_sent() == 1);
    cf->send_file(*cl, kHostSlot, 0x52, "b.opsave", save);                   // and the other way
    for (int i = 0; i < 200 && got_host.empty(); i++) run(0.1);
    CHECK(got_host == save && cf->packed_sent() == 1);

    // an older FrontLink never said it takes packed files: as they are
    FileTakesMsg none;
    cl->send_msg(kHostSlot, CH_EVENTS, MSG_FILE_TAKES, none);
    run(0.5);
    CHECK(!hf->takes_packed(slot));
    hf->send_file(*host, slot, 0x53, "c.opsave", save);
    for (int i = 0; i < 300 && files < 2; i++) run(0.1);
    CHECK(files == 2 && got == save && hf->packed_sent() == 1);

    // complete and with the right hash, but not a packed file: nobody gets it
    got_host.clear();
    FileBeginPackedMsg b;
    b.file.id = 0x54;
    b.file.name = "junk";
    b.file.size = 1000;
    b.file.hash = fnv64(noise.data(), 1000);
    b.full = 5000;
    cl->send_msg(kHostSlot, CH_BULK, MSG_FILE_BEGIN_PACKED, b);
    FileChunkMsg ch;
    ch.id = 0x54;
    ch.data.assign(noise.begin(), noise.begin() + 1000);
    cl->send_msg(kHostSlot, CH_BULK, MSG_FILE_CHUNK, ch);
    run(1);
    CHECK(got_host.empty() && !hf->receiving(slot, 0x54) && cl->connected());

    // a file not wanted any more: the rest of it does not go out, and the next one is there soon
    std::vector<u8> big(3000000);
    for (u8 &b8 : big) b8 = (u8)rng();
    files = 0;
    got.clear();
    hf->send_file(*host, slot, 0x60, "old.opsave", big);
    hf->send_file(*host, slot, 0x61, "waits.opsave", big);
    hf->send_file(*host, slot, 0x62, "new.opsave", save);
    run(1);
    CHECK(cf->receiving(kHostSlot, 0x60) && files == 0);
    hf->stop_sending(*host, slot, 0x60);
    hf->stop_sending(*host, slot, 0x61);
    CHECK(!hf->sending(slot, 0x60) && !hf->sending(slot, 0x61) && hf->sending(slot, 0x62));
    for (int i = 0; i < 200 && !files; i++) run(0.1);
    CHECK(files == 1 && got == save && !cf->receiving(kHostSlot, 0x60));
}

// A friend's game joined in Steam: the overlay opens a frame before its view has the session. Up to 0.5.3 it stayed on
// HOST GAME: no chat, and Enter hosted a game of the player's own.
static void test_steam_join_page()
{
    printf("overlay: after a Steam join the lobby is up, with its chat\n");
    UiDriver d;
    d.ui.open(d.v);                                         // (the view still says: no session)
    CHECK(d.ui.screen() == Ui::Main);
    d.v.role = UiView::Client;
    d.v.players = { { "host", "host", false, true, false, 40 }, { "me", "you", true, true, false, -1 } };
    d.idle();
    CHECK(d.ui.screen() == Ui::Lobby);
    d.v.connected = true;
    d.idle();
    d.key(0x0d);
    CHECK(d.ui.chat_open() && d.act.calls.empty());         // Enter: the chat line, not a game of his own
    d.type("hello");
    d.key(0x0d);
    CHECK(d.act.last() == "say hello");
    d.v.chat = { { "host", "hi", d.now }, { "gone", "bye", d.now } };
    d.idle();
    const RecordDraw::T *line = d.last.find("host: hi"), *name = d.last.find("host:");
    CHECK(line && name && std::fabs(line->x - name->x) < 0.5f && std::fabs(line->y - name->y) < 0.5f);          // the name over itself, in its colour
    d.v.role = UiView::None;                                // the session is gone: the page to host or join again
    d.v.connected = false;
    for (int i = 0; i < 60; i++) d.idle();
    CHECK(d.ui.screen() == Ui::Main);
}
