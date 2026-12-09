// make_patterns: writes a byte pattern for every code site of gtmf.ini, from a game build whose addresses are known.
//
//   make_patterns <game folder> <build label> [--ini offsets\gtmf.ini] [--write]
//
// The game folder is the one with bin\rel\x64\*.codelib, on the build named (its modules' link stamps are checked
// against the [build.<label>] section). For each [code.*] section with an rva.<label>, the shortest pattern that
// matches only there (patterns.h) goes in as pattern.<layout> (and pattern_offset.<layout> when it starts before the
// site). An unknown later build then finds every site whose code did not change by itself. Without --write the lines
// are printed and the file is left alone. Nothing in the game folder is written.
#include "../src/core/config.h"
#include "../src/engine/patterns.h"
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>
#include <sstream>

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

int main(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: make_patterns <game folder> <build label> [--ini offsets\\gtmf.ini] [--write]\n");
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

    struct Result { std::string pattern; i64 offset; };
    std::map<std::string, Result> results;
    int made = 0, failed = 0, skipped = 0;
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
        MadePattern m = make_pattern(*img, (u32)rva);
        if (!m.ok) { printf("; %s: %s\n", sec.c_str(), m.why.c_str()); failed++; continue; }
        results[sec] = { m.text, m.offset };
        printf("[%s]\npattern.%s = %s\n", sec.c_str(), layout.c_str(), m.text.c_str());
        if (m.offset) printf("pattern_offset.%s = %lld\n", layout.c_str(), (long long)m.offset);
        made++;
    }
    printf("; %d patterns made, %d sites without one, %d without an address for %s\n", made, failed, skipped, build.c_str());
    if (!write || results.empty()) return failed ? 1 : 0;

    // into the file: each section's old pattern lines for this layout go, the new ones follow its last rva line
    std::ifstream in(ini);
    std::vector<std::string> lines;
    for (std::string l; std::getline(in, l);) lines.push_back(l);
    in.close();
    std::vector<std::string> out;
    std::string cur;
    const std::string pkey = "pattern." + layout, okey = "pattern_offset." + layout;
    auto starts = [](const std::string &l, const std::string &k) {
        std::string t = trim(l);
        return t.compare(0, k.size(), k) == 0 && t.size() > k.size() && (t[k.size()] == ' ' || t[k.size()] == '=');
    };
    for (size_t i = 0; i < lines.size(); i++) {
        const std::string &l = lines[i];
        std::string t = trim(l);
        if (!t.empty() && t[0] == '[') cur = t.substr(1, t.find(']') - 1);
        auto r = results.find(cur);
        if (r != results.end() && (starts(l, pkey) || starts(l, okey))) continue;
        out.push_back(l);
        if (r != results.end() && starts(l, "rva.")) {
            // the last rva line of the section: the next line is not another rva line
            size_t k = i + 1;
            while (k < lines.size() && (starts(lines[k], pkey) || starts(lines[k], okey))) k++;
            if (k >= lines.size() || !starts(lines[k], "rva.")) {
                out.push_back(pkey + " = " + r->second.pattern);
                if (r->second.offset) out.push_back(okey + " = " + std::to_string(r->second.offset));
            }
        }
    }
    std::ofstream o(ini, std::ios::binary);
    for (const std::string &l : out) o << l << "\n";
    printf("; written to %s\n", ini.c_str());
    return failed ? 1 : 0;
}
