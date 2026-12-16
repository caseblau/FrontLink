// What every unit did, for a report (included by tests.cpp): the field lists of offsets\gtmf.ini, one man's lines, a crew
// away from its gun, the recorder's two lanes, and a battle's recording kept for the menus' program.

static void test_unit_log()
{
    printf("unit log: a line whenever something about a unit changed, a crew away from its gun\n");
    LogField f;
    CHECK(parse_log_field("supp", "0x297c float 0.2", f) && f.offset == 0x297c && f.type == LogField::Float && f.step == 0.2 && !f.quiet);
    CHECK(parse_log_field("t", "0x2aac  float quiet", f) && f.quiet && parse_log_field("p", "0x1378 ptr", f) && f.type == LogField::Pointer);
    CHECK(!parse_log_field("a", "", f) && !parse_log_field("a", "0x10", f) && !parse_log_field("a", "zz int", f) && !parse_log_field("a", "0x10 word", f) &&
          !parse_log_field("a", "0x10 float 1 crew quiet", f) && !parse_log_field("a", "0x10 float much", f) && !parse_log_field("a", "0 int", f) && !parse_log_field("", "0x10 int", f));
    CHECK(parse_log_field("to_x", "0xc00 float 2 crew", f) && f.crew && f.step == 2 && !f.quiet);
    const u8 one_byte = 200;
    const i32 whole = -1;
    const float part = 0.5f;
    CHECK(log_field_value(LogField::Byte, &one_byte) == 200 && log_field_value(LogField::Int, &whole) == -1 && log_field_value(LogField::Float, &part) == 0.5);

    // every field in the database is one, and no name is there for nothing
    Config db;
    bool loaded = db.load_file("offsets\\gtmf.ini") || db.load_file("..\\offsets\\gtmf.ini");
    CHECK(loaded);
    size_t fields = 0;
    for (const std::string &sec : db.sections("record."))
        for (const auto &kv : *db.entries(sec)) {
            fields++;
            if (!parse_log_field(kv.first, kv.second, f)) printf("  [%s] %s = %s\n", sec.c_str(), kv.first.c_str(), kv.second.c_str());
            CHECK(parse_log_field(kv.first, kv.second, f));
        }
    CHECK(fields > 40);
    const auto *man_fields = db.entries("record.man.public_beta-26834468");
    CHECK(man_fields && man_fields->count("mode") && parse_log_field("mode", man_fields->at("mode"), f) && f.type == LogField::Int);

    const EntityKey man = make_key(ENTITY_SOLDIER, 0x1a21), gun = make_key(ENTITY_VEHICLE, 0x1a25);
    CHECK(unit_name(man) == "hum_1a21" && unit_name(gun) == "tec_1a25" && unit_name(make_key(kSquadKind, 0x1a20)) == "squad_1a20");
    CHECK(units_text({ man, gun, make_key(ENTITY_SOLDIER, 0x1a40) }) == "squad_1a20(h1,t5) squad_1a40(h0)");
    CHECK(units_text({ man, make_key(ENTITY_SOLDIER, 0x1a40) }, 1) == "squad_1a20(h1) and 1 squads more" && units_text({}).empty());

    std::vector<std::string> lines;
    UnitLog units;
    units.out = [&](double, const std::string &l) { lines.push_back(l); };
    auto field = [](const char *name, const char *text) {
        LogField x;
        CHECK(parse_log_field(name, text, x));
        return x;
    };
    units.set_fields(ENTITY_SOLDIER, { field("mode", "0x10 int"), field("supp", "0x14 float 0.2"), field("timer", "0x18 float quiet"), field("at", "0x20 ptr") });
    UnitSample s;
    s.key = man;
    s.side = kSideGermans;
    s.crew = s.placed = true;
    s.x = 100;
    s.z = -50;
    s.life = 1;
    s.vehicle = gun;
    s.station = 2;
    s.values = { 1, 0, 5, 0 };
    s.model = "rifleman";
    units.add(0, s);
    CHECK(lines.size() == 1 && lines[0] == "unit hum_1a21 Germans rifleman crew in tec_1a25/2 pos 100.0,-50.0 v 0.0 life 1.00 mode 1 timer 5.00");       // (a value not listed is 0)
    // nothing new: no line - a timer running, less than the step, a step aside
    s.values = { 1, 0.1, 6, 0 };
    s.x = 100.5;
    for (int i = 1; i < 20; i++) units.add(i * 0.5, s);
    CHECK(lines.size() == 1);
    // small changes add up
    s.values[1] = 0.25;
    units.add(10, s);
    CHECK(lines.size() == 2 && lines[1].find("unit hum_1a21 supp 0.00>0.25") == 0);
    // he runs: the mode at once, the place from a metre on, though his seat is kept
    s.values = { 5, 0.25, 7, (double)gun };
    s.x = 104;
    s.speed = 3;
    units.add(10.5, s);
    CHECK(lines.size() == 3 && lines[2] == "unit hum_1a21 mode 1>5 at ->tec_1a25 pos 104.0,-50.0 v 3.0");
    s.vehicle = 0;
    s.station = -1;
    s.crew = false;
    s.life = 0.4;
    units.add(11, s);
    CHECK(lines.size() == 4 && lines[3].find("unit hum_1a21 seat tec_1a25/2>- not crew life 1.00>0.40") == 0);
    // a value that is not a number is told once
    const double no_number = std::nan("");
    s.values[1] = no_number;
    units.add(11.5, s);
    units.add(12, s);
    CHECK(lines.size() == 5);
    // the whole again after two minutes; one who is not there any more
    units.add(130, s);
    CHECK(lines.size() == 6 && lines[5].find("unit hum_1a21 Germans rifleman in - pos") == 0);
    units.end_round(130);
    CHECK(lines.size() == 6 && units.size() == 1);
    units.end_round(130.5);
    CHECK(lines.size() == 7 && lines[6] == "unit hum_1a21 is gone" && units.size() == 0);
    units.note(131, s, "the game changes his mode 1>2");
    CHECK(lines[7].find("unit hum_1a21 the game changes his mode 1>2: mode 5 supp ") == 0 && lines[7].find(" pos 104.0,-50.0 v 3.0") != std::string::npos);

    // where he goes is noted of a man at a gun, not of every man on the march
    lines.clear();
    units.clear();
    units.set_fields(ENTITY_SOLDIER, { field("to_x", "0x10 float 2 crew") });
    UnitSample m;
    m.key = man;
    m.values = { 10 };
    units.add(0, m);
    m.values = { 50 };
    units.add(1, m);
    CHECK(lines.size() == 1);
    m.crew = true;
    units.add(2, m);
    CHECK(lines.size() == 2 && lines[1] == "unit hum_1a21 crew to_x 10.00>50.00");

    // the case the player told of: the man keeps his seat and runs, the gun stays. He is the gun's man all the way, also
    // where the game stops deciding for him step by step
    CrewSeats seats;
    const EntityKey tank = make_key(ENTITY_VEHICLE, 0x1c01);
    CHECK(seats.serves(man, gun, true, true, 1) && seats.serves(man, gun, true, true, 40) && seats.serves(man, gun, false, true, 40));
    CHECK(!seats.serves(man, gun, false, true, 2) && seats.serves(man, gun, false, true, 12));      // back beside it, and off again
    CHECK(!seats.serves(man, gun, false, false, 0) && !seats.serves(man, gun, false, true, 9000));   // no place, or parked off the map
    CHECK(!seats.serves(man, tank, false, true, 9000) && !seats.serves(man, tank, false, true, 1));  // inside a tank
    CHECK(!seats.serves(man, 0, true, true, 1) && !seats.serves(man, gun, false, true, 40));         // he got off: no more the gun's

    CrewWatch w;
    CHECK(w.look(man, gun, 2) == CrewWatch::Says::Nothing && w.look(man, gun, 7.9) == CrewWatch::Says::Nothing);
    CHECK(w.look(man, gun, 9) == CrewWatch::Says::Left && w.look(man, gun, 30) == CrewWatch::Says::Nothing && w.away() == 1);
    CHECK(w.look(man, gun, 6) == CrewWatch::Says::Nothing && w.look(man, gun, 3) == CrewWatch::Says::Back && w.away() == 0);
    const EntityKey other = make_key(ENTITY_VEHICLE, 0x1b01);
    CHECK(w.look(man, gun, 20) == CrewWatch::Says::Left && w.look(man, other, 20) == CrewWatch::Says::Left);      // another gun: told anew
    CHECK(w.look(man, 0, 20) == CrewWatch::Says::Nothing && w.away() == 0 && w.look(man, gun, std::nan("")) == CrewWatch::Says::Nothing);

    // a busy battle in the room a report has: 400 men, a third of them on the move, 10 minutes
    size_t bytes = 0, count = 0;
    UnitLog busy;
    busy.out = [&](double, const std::string &l) { bytes += l.size() + 18; count++; };
    std::vector<LogField> all_fields;
    if (man_fields)
        for (const auto &kv : *man_fields)
            if (parse_log_field(kv.first, kv.second, f)) all_fields.push_back(f);
    std::vector<double> some(all_fields.size(), 0.0);
    for (size_t i = 0; i < some.size(); i += 3) some[i] = -1;
    busy.set_fields(ENTITY_SOLDIER, all_fields);
    for (int round = 0; round < 1200; round++) {
        for (int i = 0; i < 400; i++) {
            UnitSample walker;
            walker.key = make_key(ENTITY_SOLDIER, 0x2000 + i);
            walker.side = kSideSoviets;
            walker.placed = true;
            walker.life = 1;
            walker.values = some;
            walker.speed = i % 3 ? 0 : 2;
            walker.x = i % 3 ? i : round * 1.0;
            busy.add(round * 0.5, walker);
        }
        busy.end_round(round * 0.5);
    }
    printf("  400 men, 133 of them walking, 10 minutes: %zu lines, %zu KB\n", count, bytes / 1024);
    CHECK(bytes < (3u << 20));

    // the lanes do not push each other out
    recorder_clear();
    recorder_limits(630, 1000);
    recorder_limits(630, 4000, Lane::Units);
    recorder_add(1, "log line");
    for (int i = 0; i < 500; i++) recorder_add(2 + i * 0.01, "unit line", Lane::Units);
    CHECK(recorder_take(10, 100, 1 << 20) == "log line\n" && recorder_bytes(Lane::Units) <= 4000 && recorder_bytes(Lane::Units) > 3900);
    const std::string both = take_whole_recording(10, 100, 1 << 20, 25);
    CHECK(both == "log line\nunit line\nunit line\n");
    recorder_clear();
    CHECK(recorder_bytes() == 0 && recorder_bytes(Lane::Units) == 0);
    recorder_limits(630, 6u << 20);
    recorder_limits(630, 8u << 20, Lane::Units);

    // a battle's recording in the next program: its times on that one's clock
    const std::string kept = recording_to_keep("   100.000 info  shot\nmore of it\n   200.500 debug unit hum_1 mode 1>5\n", 5000);
    const std::string again = recording_kept(kept, 5210, 20, 1800);              // that program started 9.5 s after the last line
    CHECK(again == "  -110.000 info  shot\nmore of it\n    -9.500 debug unit hum_1 mode 1>5\n");
    CHECK(recording_kept(kept, 5210, 1800, 1800).empty());                        // long ago
    CHECK(recording_kept(kept, 100, 20, 1800).empty());                           // the PC's clock was set back
    CHECK(recording_kept("  1.0 info  a log\n", 0, 2, 1800).empty() && recording_kept("", 0, 2, 1800).empty());
    CHECK(recording_kept(recording_to_keep("", 5000), 5000, 2, 1800).empty());
}
