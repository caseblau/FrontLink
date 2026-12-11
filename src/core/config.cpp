#include "config.h"
#include <cctype>
#include <cstdio>
#include <cstdlib>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

namespace fl {

std::string lower(std::string s)
{
    for (char &c : s) c = (char)tolower((unsigned char)c);
    return s;
}

std::string trim(const std::string &s)
{
    size_t a = 0, b = s.size();
    while (a < b && isspace((unsigned char)s[a])) a++;
    while (b > a && isspace((unsigned char)s[b - 1])) b--;
    return s.substr(a, b - a);
}

std::vector<std::string> split(const std::string &s, char sep)
{
    std::vector<std::string> out;
    size_t start = 0;
    for (size_t i = 0; i <= s.size(); i++)
        if (i == s.size() || s[i] == sep) {
            std::string part = trim(s.substr(start, i - start));
            if (!part.empty()) out.push_back(part);
            start = i + 1;
        }
    return out;
}

bool Config::load_file(const char *path)
{
    FILE *f = nullptr;
    if (fopen_s(&f, path, "rb") || !f) return false;
    std::string text;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) text.append(buf, n);
    fclose(f);
    load_string(text.c_str());
    return true;
}

void Config::load_string(const char *text)
{
    std::string section;
    std::string all(text);
    size_t pos = 0;
    while (pos <= all.size()) {
        size_t end = all.find('\n', pos);
        if (end == std::string::npos) end = all.size();
        std::string line = trim(all.substr(pos, end - pos));
        pos = end + 1;
        if (line.empty() || line[0] == ';' || line[0] == '#') continue;
        if (line[0] == '[') {
            size_t close = line.find(']');
            section = lower(trim(line.substr(1, close == std::string::npos ? std::string::npos : close - 1)));
            continue;
        }
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string raw = line.substr(eq + 1), value = trim(raw);
        // a trailing comment needs whitespace before it, so "0x1;" style values stay intact; "key =   ; note" is empty
        if (!value.empty() && (value[0] == ';' || value[0] == '#') && !raw.empty() && isspace((unsigned char)raw[0])) value.clear();
        for (size_t i = 1; i < value.size(); i++)
            if ((value[i] == ';' || value[i] == '#') && isspace((unsigned char)value[i - 1])) { value = trim(value.substr(0, i)); break; }
        set(section, trim(line.substr(0, eq)), value);
    }
}

void Config::set(const std::string &section, const std::string &key, const std::string &value)
{
    data_[lower(section)][lower(key)] = value;
}

const std::string *Config::find(const std::string &section, const std::string &key) const
{
    std::string env = "FL_" + section + "_" + key;
    for (char &c : env) c = isalnum((unsigned char)c) ? (char)toupper((unsigned char)c) : '_';
    char buf[1024];
    DWORD n = GetEnvironmentVariableA(env.c_str(), buf, sizeof buf);
    if (n && n < sizeof buf) {
        env_value_.assign(buf, n);
        return &env_value_;
    }
    auto s = data_.find(lower(section));
    if (s == data_.end()) return nullptr;
    auto k = s->second.find(lower(key));
    return k == s->second.end() ? nullptr : &k->second;
}

std::string Config::get_str(const std::string &section, const std::string &key, const std::string &def) const
{
    const std::string *v = find(section, key);
    return v ? *v : def;
}

i64 Config::get_int(const std::string &section, const std::string &key, i64 def) const
{
    const std::string *v = find(section, key);
    if (!v || v->empty()) return def;
    char *end = nullptr;
    i64 r = _strtoi64(v->c_str(), &end, 0);
    return end && end != v->c_str() ? r : def;
}

double Config::get_float(const std::string &section, const std::string &key, double def) const
{
    const std::string *v = find(section, key);
    if (!v || v->empty()) return def;
    char *end = nullptr;
    double r = strtod(v->c_str(), &end);
    return end && end != v->c_str() ? r : def;
}

bool Config::get_bool(const std::string &section, const std::string &key, bool def) const
{
    const std::string *v = find(section, key);
    if (!v || v->empty()) return def;
    std::string s = lower(*v);
    return s == "1" || s == "true" || s == "yes" || s == "on";
}

std::vector<std::string> Config::sections(const std::string &prefix) const
{
    std::vector<std::string> out;
    std::string p = lower(prefix);
    for (auto &s : data_)
        if (s.first.compare(0, p.size(), p) == 0) out.push_back(s.first);
    return out;
}

const std::map<std::string, std::string> *Config::entries(const std::string &section) const
{
    auto s = data_.find(lower(section));
    return s == data_.end() ? nullptr : &s->second;
}

}  // namespace fl
