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
    // loosely: field offsets and constants out, the rest kept
    CHECK(pattern_text(loosen_pattern(parse_pattern("48 8B 88 40 01 00 00 85 C9"))) == "48 8B 88 ?? ?? ?? ?? 85 C9");
    CHECK(pattern_text(loosen_pattern(parse_pattern("C7 41 10 07 00 00 00 C3"))) == "C7 41 ?? ?? ?? ?? ?? C3");
    CHECK(pattern_text(loosen_pattern(parse_pattern("48 8B 44 24 30 48 89 01"))) == "48 8B 44 24 ?? 48 89 01");   // (SIB kept)
    {   // field witnesses: the pattern's build read +0x140 and stored 7; this build reads +0x158 and stores 9
        std::vector<int> pat = parse_pattern("48 8B 88 40 01 00 00 85 C9 C7 41 10 07 00 00 00");
        std::vector<LooseSpan> spans;
        loosen_pattern(pat, &spans);
        const u8 here[] = { 0x48, 0x8B, 0x88, 0x58, 0x01, 0x00, 0x00, 0x85, 0xC9, 0xC7, 0x41, 0x10, 0x09, 0x00, 0x00, 0x00 };
        std::vector<FieldMove> mv = field_moves(pat, spans, here, sizeof here);
        CHECK(spans.size() == 3 && mv.size() == 2);
        CHECK(mv.size() == 2 && mv[0].field && mv[0].was == 0x140 && mv[0].now == 0x158 && !mv[1].field && mv[1].was == 7 && mv[1].now == 9);
    }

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

    // data: a vtable at 0xF800 (outside the code), found by the constructor's lea rax, [rip + vtable]
    {
        ModuleImage v;
        v.bytes.assign(0x10000, 0);
        fill_random(v.bytes, 21);
        v.code.push_back({ 0x1000, 0xE000 });
        auto ctor = [](u32 at, u32 vtable, u8 tag) {
            std::vector<u8> c = { 0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x8D, 0x05 };       // mov [rsp+8], rbx; lea rax, [rip+..]
            i32 d = (i32)vtable - (i32)(at + 12);
            for (int i = 0; i < 4; i++) c.push_back((u8)(d >> (8 * i)));
            c.insert(c.end(), { 0x48, 0x89, 0x01, 0xC7, 0x41, 0x10, tag, 0x00, 0x00, 0x00, 0xC3, 0xCC, 0xCC });   // mov [rcx], rax; mov [rcx+10h], tag; ret
            return c;
        };
        put_bytes(v, 0x3000 - 2, { 0xCC, 0xCC });
        put_bytes(v, 0x3000, ctor(0x3000, 0xF800, 7));
        put_bytes(v, 0x9000 - 2, { 0xCC, 0xCC });
        put_bytes(v, 0x9000, ctor(0x9000, 0xF900, 7));                // the same code for another class
        put_bytes(v, 0xA000 - 2, { 0xCC, 0xCC });
        put_bytes(v, 0xA000, ctor(0xA000, 0xF800, 9));                // another constructor of the same class
        CHECK(!make_pattern(v, 0xF800).ok);
        std::vector<CodeRef> refs = find_refs(v, 0xF800, 0xF800);
        CHECK(refs.size() >= 2);
        MadeRef r = make_ref_pattern(v, 0xF800);
        printf("  data by the code pointing at it: %s (at %lld, end %lld)\n", r.ok ? r.text.c_str() : r.why.c_str(), r.at, r.end);
        CHECK(r.ok && r.add == 0 && r.text.find("CC") == std::string::npos);
        // the next build: the vtable and the code moved
        ModuleImage w = v;
        fill_random(w.bytes, 77);
        put_bytes(w, 0x4400 - 2, { 0xCC, 0xCC });
        put_bytes(w, 0x4400, ctor(0x4400, 0xF100, 7));
        put_bytes(w, 0x9300 - 2, { 0xCC, 0xCC });
        put_bytes(w, 0x9300, ctor(0x9300, 0xF200, 7));
        put_bytes(w, 0xB000 - 2, { 0xCC, 0xCC });
        put_bytes(w, 0xB000, ctor(0xB000, 0xF100, 9));
        std::vector<u32> h = scan_image(w, parse_pattern(r.text));
        u32 found = 0;
        CHECK(h.size() == 1 && ref_target(w.bytes.data(), w.bytes.size(), h[0], r.at, r.end, r.add, found) && found == 0xF100);
        // pointing into it: the second element of an array at 0xF400
        put_bytes(v, 0x5000, { 0x8B, 0x05, 0, 0, 0, 0, 0x83, 0xF8, 0x05, 0x0F, 0x8F, 0x10, 0x20, 0x30, 0x40, 0xC3 });
        i32 d4 = 0xF404 - (0x5000 + 6);
        memcpy(v.bytes.data() + 0x5002, &d4, 4);
        MadeRef ra = make_ref_pattern(v, 0xF400);
        CHECK(ra.ok && ra.add == -4);
        // an immediate after the operand counts toward the instruction's end: cmp dword [rip+..], 5
        put_bytes(v, 0x6000, { 0x83, 0x3D, 0, 0, 0, 0, 0x05, 0x74, 0x03, 0x90, 0x90, 0xC3 });
        i32 d6 = 0xF600 - (0x6000 + 7);
        memcpy(v.bytes.data() + 0x6002, &d6, 4);
        std::vector<CodeRef> imm = find_refs(v, 0xF600, 0xF600);
        CHECK(imm.size() == 1 && imm[0].end == 0x6007);
    }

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
    // a site found by the code pointing at it: this program's call of scan_image just above
    {
        std::vector<CodeRef> calls = find_refs(me_img, rva, rva);
        MadeRef rc = make_ref_pattern(me_img, rva);
        printf("  scan_image by a call of it: %s (%zu calls)\n", rc.ok ? "pattern made" : rc.why.c_str(), calls.size());
        CHECK(rc.ok);
        std::string by_ref = std::string("[database]\nfallback_layout = t\n[layout.t]\nx = 1\n[code.probe]\nmodule = ") + exe +
                             "\nref_pattern.t = " + rc.text + "\nref_at.t = " + std::to_string(rc.at) + "\nref_end.t = " + std::to_string(rc.end) +
                             "\nref_add.t = " + std::to_string(rc.add) + "\n";
        GameDb dr;
        dr.load_text(by_ref.c_str());
        CHECK(dr.detect(false) && dr.code("probe").address == (u8 *)(void *)&scan_image && dr.code("probe").from_pattern);
        GameDb dw;                                                     // checked against the expected bytes too
        dw.load_text((by_ref + "expect = 0F 0B\n").c_str());
        CHECK(!dw.detect(false));
    }
}

// a real access violation, caught: what the crash handler would name it
__declspec(noinline) static int crash_fault(volatile int *p) { return *p; }
static std::string g_sig;
static int crash_filter(EXCEPTION_POINTERS *ep) { g_sig = crash_signature(ep); return EXCEPTION_EXECUTE_HANDLER; }
static void crash_caught()
{
    __try { crash_fault(nullptr); }
    __except (crash_filter(GetExceptionInformation())) {}
}
static std::string crash_in_test()
{
    g_sig.clear();
    crash_caught();
    return g_sig;
}
static std::string file_bytes(const std::string &path)
{
    std::string bytes;
    FILE *f = fopen(path.c_str(), "rb");
    if (!f) return bytes;
    char buf[65536];
    for (;;) {
        const size_t n = fread(buf, 1, sizeof buf, f);
        if (!n) break;
        bytes.append(buf, n);
    }
    fclose(f);
    return bytes;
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
    // a crash's own registers: the memory they point at is in the dump (the list the crashing code was reading). The
    // mark is made by a loop: nowhere else in this program, nor on the stack the dump holds anyway.
    {
        std::vector<char> heap(64 << 10, 0);
        char *mid = heap.data() + (32 << 10);
        for (int i = 0; i < 64; i++) mid[i] = (char)(0xa5 ^ (i * 7));
        CONTEXT c;
        RtlCaptureContext(&c);
        c.Rbx = (DWORD64)mid;
        EXCEPTION_RECORD er = {};
        er.ExceptionCode = EXCEPTION_ACCESS_VIOLATION;
        er.ExceptionAddress = (PVOID)c.Rip;
        er.NumberParameters = 2;
        er.ExceptionInformation[1] = 0x3f800000;              // (a number where a pointer belongs: nothing to read there)
        EXCEPTION_POINTERS ep = { &er, &c };
        std::string with;
        CHECK(write_crash_dump(dir, "regs", &ep, &with));
        const std::string bytes = file_bytes(with);
        std::string mark;
        for (int i = 0; i < 64; i++) mark += (char)(0xa5 ^ (i * 7));
        printf("  a crash's dump: %u KB\n", (unsigned)(bytes.size() / 1024));
        CHECK(bytes.size() > 1000 && bytes.size() < (16u << 20) && bytes.find(mark) != std::string::npos);
    }
    // the game's recording goes beside the dump, cleaned as a report's is
    recorder_add(now_seconds(), "     1.000 info  the crashed game's last line, peer 81.2.69.160");
    const std::string beside = crash_log_path(file);
    CHECK(beside == file.substr(0, file.size() - 4) + ".log" && crash_log_path("a.b\\c") == "a.b\\c.log");
    CHECK(write_crash_recording(file, 600) && !write_crash_recording(file, 0));
    {
        const std::string text = file_bytes(beside);
        CHECK(text.find("the crashed game's last line, peer x.x.x.160") != std::string::npos && text.find("81.2.69.160") == std::string::npos);
    }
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
    CHECK(GetFileAttributesA(beside.c_str()) != INVALID_FILE_ATTRIBUTES);  // with its recording
    prune_crash_dumps(dir, 0);
    CHECK(GetFileAttributesA(beside.c_str()) == INVALID_FILE_ATTRIBUTES);  // which goes with it
    CHECK(RemoveDirectoryA(dir.c_str()));                                  // (nothing left behind)

    // the crash's one-line name: the same crash, the same line (module offsets, not addresses), its callers after it
    std::string sig[2];
    for (auto &s : sig) s = crash_in_test();
    const std::string &s1 = sig[0], &s2 = sig[1];
    printf("  signature: %s\n", s1.c_str());
    CHECK(s1 == s2 && s1.size() > 20 && s1.find(" c0000005 frontlink_tests.exe+0x") == 8 && s1.find(" < ") != std::string::npos);
    CHECK(crash_signature(nullptr) == "00000000 no exception");

    // safe mode's streak: the same crash in FrontLink's code twice in a row; another crash, or one not in its code, resets it
    std::string sdir = std::string(tmp) + "frontlink_streak_test_" + std::to_string(GetCurrentProcessId());
    CreateDirectoryA(sdir.c_str(), nullptr);
    std::string got;
    CHECK(crash_streak(sdir) == 0);
    CHECK(note_crash_streak(sdir, "aaaaaaaa c0000005 basic_network.codelib+0x10", true) == 1);
    CHECK(note_crash_streak(sdir, "aaaaaaaa c0000005 basic_network.codelib+0x10", true) == 2);
    CHECK(crash_streak(sdir, &got) == 2 && got == "aaaaaaaa c0000005 basic_network.codelib+0x10");
    CHECK(note_crash_streak(sdir, "bbbbbbbb c0000005 basic_network.codelib+0x20", true) == 1);     // another crash
    CHECK(note_crash_streak(sdir, "bbbbbbbb c0000005 game.dll+0x20", false) == 0 && crash_streak(sdir) == 0);
    note_crash_streak(sdir, "cccccccc x", true);
    note_crash_streak(sdir, "cccccccc x", true);
    end_crash_streak(sdir);                                     // safe mode used it: the next start tries again
    CHECK(crash_streak(sdir) == 0);
    DeleteFileA((sdir + "\\frontlink_crash_streak_used.txt").c_str());
    RemoveDirectoryA(sdir.c_str());
    CHECK(unsupported_title("Mius", "", false, "it crashed") == "Mius - FrontLink is off: it crashed");

    // the game's typewriter font: a made-up pack with one ATF1 DXT5 texture of two levels, as the game's
    {
        const int W = 1024, H = 512, w0 = 512, h0 = 256;
        std::vector<u8> tex(0x2000 + w0 * h0 + W * H, 0);
        memcpy(tex.data(), "ATF1DXT5", 8);
        u32 total = (u32)tex.size(), two = 2, at1 = (u32)(w0 * h0);
        memcpy(tex.data() + 8, &total, 4);
        memcpy(tex.data() + 0x80, &two, 4);
        u16 dims[4] = { (u16)w0, (u16)h0, (u16)W, (u16)H };
        memcpy(tex.data() + 0x88, dims, 4);
        memcpy(tex.data() + 0x90, dims + 2, 4);
        memcpy(tex.data() + 0x94, &at1, 4);
        // the large level: a 4x4 inked block for each letter, 32 px apart - '!'..'?' in row 0, '@'..'_' in row 1
        u8 *big = tex.data() + 0x2000 + at1;
        for (int row = 0; row < 2; row++)
            for (int i = 0; i < (row ? 32 : 31); i++) {
                u8 *blk = big + ((size_t)(row * 16 + 4) * (W / 4) + 1 + i * 8) * 16;
                blk[0] = 255; blk[1] = 0;                           // alpha 0..255, every index 0: 255
            }
        std::vector<u8> pack(0xc0 + 0x80 + tex.size(), 0);
        memcpy(pack.data(), "AZP3", 4);
        u32 one = 1;
        memcpy(pack.data() + 4, &one, 4);
        u64 off = 0x140, len = tex.size();
        memcpy(pack.data() + 0xc0 + 8, &off, 8);
        memcpy(pack.data() + 0xc0 + 16, &len, 8);
        memcpy(pack.data() + 0xc0 + 0x20, "font_typer_big_fnt", 18);
        memcpy(pack.data() + off, tex.data(), tex.size());
        GameFont f;
        std::string why;
        CHECK(font_from_pack(pack.data(), pack.size(), "font_typer_big_fnt", f, &why) && f.w == W && f.h == H);
        int sx = 0, sy = 0, sw = 0;
        CHECK(f.ok() && f.glyph('A', sx, sy, sw) && sx == 35 && sy == 64 && sw == 6);       // the block's 4 columns and one either side
        CHECK(f.glyph('!', sx, sy, sw) && sx == 3 && sy == 0 && f.glyph('_', sx, sy, sw) && sx == 4 + 31 * 32 - 1);
        CHECK(f.covers("MULTIPLAYER 2") && !f.covers("Multiplayer") && !f.glyph(' ', sx, sy, sw));
        {   // one letter fewer in row 1: not the game's layout, not used
            GameFont g = f;
            for (int y = 64; y < 128; y++) for (int x = 4 + 31 * 32; x < 8 + 31 * 32; x++) g.pixels[(size_t)y * W + x] = 0xffffff;
            CHECK(!g.measure(&why) && !g.ok() && why.find("row 1 has 31") != std::string::npos);
        }
        CHECK(!font_from_pack(pack.data(), pack.size(), "font_head_big_fnt", f, &why) && why.find("no font_head") == 0);
        pack[off + 3] = '2';                                         // not ATF1
        CHECK(!font_from_pack(pack.data(), pack.size(), "font_typer_big_fnt", f, &why));
        bool lossy = true;
        CHECK(to_font_codepage("MULTIPLAYER", &lossy) == "MULTIPLAYER" && !lossy);
        CHECK(to_font_codepage("\xd0\x90\xd0\xb1", &lossy) == "\xc0\xe1" && !lossy);        // Cyrillic: cp1251
        to_font_codepage("\xe6\x97\xa5", &lossy);                                           // not in it: the UI font instead
        CHECK(lossy);
        CHECK(game_language("C:\\nowhere") == "loc_eng");
        GameFont none;
        CHECK(!load_game_font("C:\\nowhere", none, &why) && !why.empty());
        // the real game's, when it is on this machine (read only)
        const char *game = "D:\\SteamLibrary\\steamapps\\common\\Graviteam Tactics Mius-Front";
        if (GetFileAttributesA(game) != INVALID_FILE_ATTRIBUTES) {
            GameFont real;
            CHECK(load_game_font(game, real, &why) && real.w == 1024 && real.h == 512);
            int ax = 0, ay = 0, aw = 0, mx = 0, my = 0, mw = 0;
            CHECK(real.glyph('A', ax, ay, aw) && real.glyph('M', mx, my, mw));
            size_t inked = 0;
            for (int y = 64; y < 128; y++) for (int x = ax; x < ax + aw; x++) inked += real.pixels[(size_t)y * real.w + x] >> 24 > 128;
            printf("  the game's typewriter font: %dx%d (%s), 'A' at x %d (%d wide, %zu inked pixels), 'M' at %d (%d wide)\n",
                   real.w, real.h, game_language(game).c_str(), ax, aw, inked, mx, mw);
            CHECK(inked > 100 && aw > 15 && aw < 40);
        }
    }
}static void test_drift()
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
    auto *dc = c1.session->system<DriftSystem>(), *dh = host.session->system<DriftSystem>();
    const u64 placed = c1.world->placed;
    run(all, 12);                                                     // probes come, nothing differs
    printf("  in step: %llu probes, %llu groups checked, %llu differed (by rounding), %llu units off\n",
           (unsigned long long)dc->stats().probes, (unsigned long long)dc->stats().groups_checked,
           (unsigned long long)dc->stats().groups_differ, (unsigned long long)dc->stats().units_off);
    CHECK(dc->stats().probes >= 1 && dc->stats().groups_checked >= 1 && dc->stats().units_off == 0);
    CHECK(c1.world->placed == placed);                                // (nothing is put a long way off while all goes well)
    // both games know it, and the player panel says so
    const int slot = c1.session->local_slot();
    const SyncMsg *word = dh->sync(slot);
    CHECK(word && word->checked > 0 && word->off == 0 && word->missing == 0 && word->states);
    CHECK(dc->sync(kHostSlot) && dc->sync(kHostSlot)->checked > 0 && dc->trouble(*c1.session).empty() && dh->trouble(*host.session).empty());
    std::vector<std::string> lines = net_detail_lines(*host.session);
    CHECK(!lines.empty() && lines.back().find("are in place") != std::string::npos);
    printf("  the host reads: %s\n", lines.empty() ? "-" : lines.back().c_str());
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
    word = dh->sync(slot);
    CHECK(word && word->off == 1);
    printf("  the host reads: %s\n", dh->trouble(*host.session).c_str());
    CHECK(!dh->trouble(*host.session).empty() && !dc->trouble(*c1.session).empty());
    // it can be moved again: put back with its wheels, and both games say all is well
    c1.world->stuck.erase(tank);
    const u64 carried = c1.session->system<TransformSystem>()->carried();
    run(all, 21);
    Transform there;
    CHECK(host.world->read_transform(tank, there) && (c1.world->units[tank].pos - there.pos).length() < 0.3f);
    CHECK(c1.session->system<TransformSystem>()->carried() == carried + 1);
    word = dh->sync(slot);
    CHECK(word && word->off == 0 && dh->trouble(*host.session).empty() && dc->trouble(*c1.session).empty());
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