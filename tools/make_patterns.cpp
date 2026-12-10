// make_patterns: writes a byte pattern for every code site of gtmf.ini, from a game build whose addresses are known.
//
//   make_patterns <game folder> <build label> [--ini offsets\gtmf.ini] [--write]
//
// The game folder is the one with bin\rel\x64\*.codelib, on the build named (its modules' link stamps are checked
// against the [build.<label>] section). For each [code.*] section with an rva.<label>, the shortest pattern that
// matches only there (patterns.h) goes in as pattern.<layout> (and pattern_offset.<layout> when it starts before the
// site). An unknown later build then finds every site whose code did not change by itself. Without --write the lines
// are printed and the file is left alone. Nothing in the game folder is written.
//
//   make_patterns <game folder> --check [<new build label>] [--layout <name>] [--ini offsets\gtmf.ini]
//
// The other way: on a build gtmf.ini may not know, finds every code site by its pattern (as FrontLink would in the
// game; the layout: --layout, else [database] fallback_layout) and says which are found once, with the expected bytes
// there. With a label, it prints a [build.<label>] section (the modules' stamps) and the rva.<label> lines of the sites
// found, ready to check and paste.
#include "../src/core/config.h"
#include "../src/engine/patterns.h"
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>
#include <sstream>
#include <vector>

using namespace fl;

static std::string hex8(u32 v)
{
    char b[16];
    sprintf_s(b, "%08x", v);
    return b;
}

// the most specific value of key for this build: key.<build>, key.<layout>, key.<its base layouts>, key
static std::string per_build(const Config &cfg, const std::string &sec, const std::string &key, const std::string &build, const std::string &layout)
{
    if (const std::string *v = cfg.find(sec, key + "." + build)) return *v;
    std::string l = layout;
    for (int d = 0; d < 8 && !l.empty(); d++) {
        if (const std::string *v = cfg.find(sec, key + "." + l)) return *v;
        l = cfg.get_str("layout." + l, "base");
    }
    const std::string *v = cfg.find(sec, key);
    return v ? *v : std::string();
}

static int check(const std::string &root, const std::string &label, std::string layout, const std::string &ini)
{
    Config cfg;
    if (!cfg.load_file(ini.c_str())) { fprintf(stderr, "cannot read %s\n", ini.c_str()); return 1; }
    if (layout.empty()) layout = cfg.get_str("database", "fallback_layout");
    std::map<std::string, std::unique_ptr<ModuleImage>> modules;
    auto image = [&](const std::string &file) -> ModuleImage * {
        auto it = modules.find(file);
        if (it != modules.end()) return it->second.get();
        std::unique_ptr<ModuleImage> img(new ModuleImage());
        std::string why;
        if (!load_image_file(root + "\\bin\\rel\\x64\\" + file, *img, &why) && !load_image_file(root + "\\" + file, *img, &why)) {
            fprintf(stderr, "  %s: %s\n", file.c_str(), why.c_str());
            img.reset();
        }
        ModuleImage *p = img.get();
        modules[file] = std::move(img);
        return p;
    };
    int found = 0, missing = 0, none = 0;
    std::map<std::pair<i64, i64>, std::vector<std::string>> moved;      // field witnesses: was -> now, at which sites
    std::vector<std::string> rvas;
    for (const std::string &sec : cfg.sections("code.")) {
        std::string mod = cfg.get_str(sec, "module");
        auto val = [&](const char *key) { return per_build(cfg, sec, key, "", layout); };
        std::vector<int> pattern = parse_pattern(val("pattern")), ref = parse_pattern(val("ref_pattern"));
        if (pattern.empty() && ref.empty()) { printf("  %-34s no pattern for layout %s\n", sec.c_str(), layout.c_str()); none++; continue; }
        ModuleImage *img = image(mod);
        if (!img) { printf("  %-34s %s not found\n", sec.c_str(), mod.c_str()); missing++; continue; }
        std::vector<int> expect = parse_pattern(val("expect"));
        u32 rva = 0;
        const char *how = "";
        if (!pattern.empty()) {
            std::vector<u32> hits = scan_image(*img, pattern, 2);
            if (hits.size() == 1) rva = (u32)((i64)hits[0] + _strtoi64(val("pattern_offset").c_str(), nullptr, 0));
            else how = hits.empty() ? "NOT FOUND" : "MATCHES MORE THAN ONCE";
        } else {
            std::vector<u32> hits = scan_image(*img, ref, 2);
            if (hits.size() != 1 || !ref_target(img->bytes.data(), img->bytes.size(), hits[0], _strtoi64(val("ref_at").c_str(), nullptr, 0),
                                                _strtoi64(val("ref_end").c_str(), nullptr, 0), _strtoi64(val("ref_add").c_str(), nullptr, 0), rva))
                how = hits.empty() ? "NOT FOUND (by the code pointing at it)" : hits.size() > 1 ? "MATCHES MORE THAN ONCE (code pointing at it)" : "points outside the module";
        }
        if (*how) {
            printf("  %-34s %s\n", sec.c_str(), how);
            missing++;
            // why: with the field offsets and constants left out, is it there? Then only those changed (a layout change).
            const std::vector<int> &orig = pattern.empty() ? ref : pattern;
            std::vector<LooseSpan> spans;
            std::vector<int> loose = loosen_pattern(orig, &spans);
            std::vector<u32> lh = scan_image(*img, loose, 2);
            if (lh.size() != 1) {
                printf("  %-34s   and with field offsets left out: %s - its code changed\n", "",
                       lh.empty() ? "not found either" : "more than one match");
                continue;
            }
            std::string diff;
            for (size_t i = 0; i < orig.size(); i++)
                if (orig[i] >= 0 && img->bytes[lh[0] + i] != (u8)orig[i]) {
                    char b[32];
                    sprintf_s(b, " [%zu] %02X->%02X", i, orig[i], img->bytes[lh[0] + i]);
                    diff += b;
                }
            printf("  %-34s   with field offsets left out: found once at 0x%x; changed:%s\n", "", lh[0], diff.c_str());
            // the witnesses: which offsets and constants moved, as numbers
            for (const FieldMove &f : field_moves(orig, spans, img->bytes.data() + lh[0], img->bytes.size() - lh[0])) {
                printf("  %-34s   %s %s0x%llx -> %s0x%llx\n", "", f.field ? "field" : "constant", f.was < 0 ? "-" : "+",
                       (unsigned long long)(f.was < 0 ? -f.was : f.was), f.now < 0 ? "-" : "+", (unsigned long long)(f.now < 0 ? -f.now : f.now));
                if (f.field) moved[{ f.was, f.now }].push_back(sec);
            }
            continue;
        }
        bool same = (size_t)rva + expect.size() <= img->bytes.size();
        for (size_t i = 0; i < expect.size() && same; i++) same = expect[i] < 0 || img->bytes[rva + i] == (u8)expect[i];
        if (!same) { printf("  %-34s found at 0x%x, but not the expected code there\n", sec.c_str(), rva); missing++; continue; }
        i64 known = label.empty() ? 0 : cfg.get_int(sec, "rva." + label, 0);
        if (known && known != rva) { printf("  %-34s found at 0x%x, but the database has 0x%llx\n", sec.c_str(), rva, (long long)known); missing++; continue; }
        printf("  %-34s %s+0x%x%s%s\n", sec.c_str(), mod.c_str(), rva, ref.empty() || !pattern.empty() ? "" : " (by the code pointing at it)",
               known ? " = the database's" : "");
        char line[160];
        sprintf_s(line, "[%s]  rva.%s = 0x%x", sec.c_str(), label.c_str(), rva);
        rvas.push_back(line);
        found++;
    }
    printf("; layout %s: %d sites found once, %d not, %d without a pattern\n", layout.c_str(), found, missing, none);
    // the same move seen at several sites is the strongest witness for a layout section's new offset
    for (auto &kv : moved) {
        i64 a = kv.first.first, b = kv.first.second;
        printf("; field %s0x%llx is %s0x%llx in this build (seen at %zu site%s:", a < 0 ? "-" : "+", (unsigned long long)(a < 0 ? -a : a),
               b < 0 ? "-" : "+", (unsigned long long)(b < 0 ? -b : b), kv.second.size(), kv.second.size() == 1 ? "" : "s");
        for (auto &s : kv.second) printf(" %s", s.c_str());
        printf(")\n");
    }
    if (!label.empty()) {
        printf("\n[build.%s]\nlayout = %s\n", label.c_str(), layout.c_str());
        for (auto &kv : modules)
            if (kv.second) printf("%-20s = %s\n", kv.first.c_str(), hex8(kv.second->stamp).c_str());
        printf("\n; rva lines (each into its section):\n");
        for (const std::string &l : rvas) printf("%s\n", l.c_str());
    }
    return missing || none ? 1 : 0;
}

int main(int argc, char **argv)
{
    if (argc >= 3 && !strcmp(argv[2], "--check")) {
        std::string label, layout, ini = "offsets\\gtmf.ini";
        for (int i = 3; i < argc; i++) {
            if (!strcmp(argv[i], "--layout") && i + 1 < argc) layout = argv[++i];
            else if (!strcmp(argv[i], "--ini") && i + 1 < argc) ini = argv[++i];
            else label = argv[i];
        }
        return check(argv[1], label, layout, ini);
    }
    if (argc < 3) {
        fprintf(stderr, "usage: make_patterns <game folder> <build label> [--ini offsets\\gtmf.ini] [--write]\n"
                        "       make_patterns <game folder> --check [<new build label>] [--layout <name>] [--ini offsets\\gtmf.ini]\n");
        return 2;
    }
    std::string root = argv[1], build = argv[2], ini = "offsets\\gtmf.ini";
    bool write = false;
    for (int i = 3; i < argc; i++) {
        if (!strcmp(argv[i], "--write")) write = true;
        else if (!strcmp(argv[i], "--ini") && i + 1 < argc) ini = argv[++i];
    }
    Config cfg;
    if (!cfg.load_file(ini.c_str())) { fprintf(stderr, "cannot read %s\n", ini.c_str()); return 1; }
    std::string bsec = "build." + build;
    if (!cfg.entries(bsec)) { fprintf(stderr, "%s has no [%s]\n", ini.c_str(), bsec.c_str()); return 1; }
    std::string layout = cfg.get_str(bsec, "layout");
    if (layout.empty()) { fprintf(stderr, "[%s] names no layout\n", bsec.c_str()); return 1; }

    std::map<std::string, std::unique_ptr<ModuleImage>> modules;
    auto image = [&](const std::string &file) -> ModuleImage * {
        auto it = modules.find(file);
        if (it != modules.end()) return it->second.get();
        std::unique_ptr<ModuleImage> img(new ModuleImage());
        std::string why;
        if (!load_image_file(root + "\\bin\\rel\\x64\\" + file, *img, &why) && !load_image_file(root + "\\" + file, *img, &why)) {
            fprintf(stderr, "  %s: %s\n", file.c_str(), why.c_str());
            img.reset();
        } else if (const std::string *stamp = cfg.find(bsec, file)) {
            if ((u32)strtoul(stamp->c_str(), nullptr, 16) != img->stamp) {
                fprintf(stderr, "  %s has stamp %s, not %s: this is not build %s\n", file.c_str(), hex8(img->stamp).c_str(),
                        stamp->c_str(), build.c_str());
                img.reset();
            }
        }
        ModuleImage *p = img.get();
        modules[file] = std::move(img);
        return p;
    };

    std::map<std::string, std::vector<std::pair<std::string, std::string>>> results;     // section -> key, value
    int made = 0, failed = 0, skipped = 0, refs = 0;
    for (const std::string &sec : cfg.sections("code.")) {
        i64 rva = cfg.get_int(sec, "rva." + build, 0);
        std::string mod = cfg.get_str(sec, "module");
        if (!rva || mod.empty()) { skipped++; continue; }
        ModuleImage *img = image(mod);
        if (!img) { failed++; continue; }
        if ((size_t)rva + 16 > img->bytes.size()) { printf("; %s: address outside %s\n", sec.c_str(), mod.c_str()); failed++; continue; }
        std::vector<int> expect = parse_pattern(per_build(cfg, sec, "expect", build, layout));
        bool same = true;
        for (size_t i = 0; i < expect.size() && same; i++) same = expect[i] < 0 || img->bytes[(size_t)rva + i] == (u8)expect[i];
        if (!same) { printf("; %s: the bytes at its address are not the expected ones - left out\n", sec.c_str()); failed++; continue; }
        std::vector<std::pair<std::string, std::string>> kv;
        MadePattern m = make_pattern(*img, (u32)rva);
        if (m.ok) {
            kv.push_back({ "pattern", m.text });
            if (m.offset) kv.push_back({ "pattern_offset", std::to_string(m.offset) });
        } else {
            MadeRef r = make_ref_pattern(*img, (u32)rva);
            if (!r.ok) { printf("; %s: %s; %s\n", sec.c_str(), m.why.c_str(), r.why.c_str()); failed++; continue; }
            kv.push_back({ "ref_pattern", r.text });
            kv.push_back({ "ref_at", std::to_string(r.at) });
            kv.push_back({ "ref_end", std::to_string(r.end) });
            if (r.add) kv.push_back({ "ref_add", std::to_string(r.add) });
            refs++;
        }
        printf("[%s]\n", sec.c_str());
        for (auto &p : kv) printf("%s.%s = %s\n", p.first.c_str(), layout.c_str(), p.second.c_str());
        results[sec] = kv;
        made++;
    }
    printf("; %d patterns made (%d of them by the code pointing at the site), %d sites without one, %d without an address for %s\n", made, refs,
           failed, skipped, build.c_str());
    if (!write || results.empty()) return failed ? 1 : 0;

    // into the file: each section's old pattern lines for this layout go, the new ones follow its last rva line
    std::ifstream in(ini);
    std::vector<std::string> lines;
    for (std::string l; std::getline(in, l);) {
        if (!l.empty() && l.back() == '\r') l.pop_back();
        lines.push_back(l);
    }
    in.close();
    std::vector<std::string> out;
    std::string cur;
    size_t removed = 0;
    auto starts = [](const std::string &l, const std::string &k) {
        std::string t = trim(l);
        return t.compare(0, k.size(), k) == 0 && t.size() > k.size() && (t[k.size()] == ' ' || t[k.size()] == '=');
    };
    auto is_rva = [](const std::string &l) { return trim(l).compare(0, 4, "rva.") == 0; };
    auto ours = [&](const std::string &l) {           // a line this tool writes, for this layout
        for (const char *k : { "pattern", "pattern_offset", "ref_pattern", "ref_at", "ref_end", "ref_add" })
            if (starts(l, std::string(k) + "." + layout)) return true;
        return false;
    };
    for (size_t i = 0; i < lines.size(); i++) {
        const std::string &l = lines[i];
        std::string t = trim(l);
        if (!t.empty() && t[0] == '[') cur = t.substr(1, t.find(']') - 1);
        auto r = results.find(cur);
        if (r != results.end() && ours(l)) { removed++; continue; }
        out.push_back(l);
        if (r != results.end() && is_rva(l)) {
            // the last rva line of the section: the next line is not another rva line
            size_t k = i + 1;
            while (k < lines.size() && ours(lines[k])) k++;
            if (k >= lines.size() || !is_rva(lines[k]))
                for (auto &p : r->second) out.push_back(p.first + "." + layout + " = " + p.second);
        }
    }
    size_t written = 0;
    for (auto &r : results) written += r.second.size();
    if (out.size() != lines.size() + written - removed) {
        fprintf(stderr, "; not written: %zu lines would change where %zu were made - check %s\n", out.size() - lines.size() + removed, written, ini.c_str());
        return 1;
    }
    std::ofstream o(ini, std::ios::binary);
    for (const std::string &l : out) o << l << "\n";
    printf("; written to %s (%zu lines)\n", ini.c_str(), written);
    return failed ? 1 : 0;
}
