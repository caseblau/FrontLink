#include "report.h"
#include "../core/hash.h"
#include "../core/recorder.h"
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace fl {

namespace {

bool digit(char c) { return c >= '0' && c <= '9'; }

// a keyword naming a secret, then "=" or ":" (spaces between): the rest of the line goes
void clean_secrets(std::string &line)
{
    static const char *const kWords[] = { "password", "passwd", "secret", "token", "apikey", "api_key" };
    std::string low = line;
    for (char &c : low) c = (char)tolower((unsigned char)c);
    for (const char *w : kWords) {
        size_t at = low.find(w);
        while (at != std::string::npos) {
            size_t i = at + strlen(w);
            while (i < low.size() && (low[i] == ' ' || low[i] == '\t' || low[i] == '"')) i++;
            if (i < low.size() && (low[i] == '=' || low[i] == ':')) {
                line = line.substr(0, i + 1) + " (removed)";
                return;
            }
            at = low.find(w, at + 1);
        }
    }
}

bool local_address(int a, int b)
{
    return a == 127 || a == 10 || (a == 192 && b == 168) || (a == 172 && b >= 16 && b <= 31) || (a == 169 && b == 254) || a == 0;
}

}  // namespace

std::string clean_log(const std::string &text)
{
    std::string out;
    out.reserve(text.size());
    size_t start = 0;
    while (start < text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(start, end - start);
        clean_secrets(line);
        std::string c;
        c.reserve(line.size());
        for (size_t i = 0; i < line.size();) {
            bool boundary = i == 0 || (!digit(line[i - 1]) && line[i - 1] != '.');
            if (boundary && digit(line[i])) {
                // a Steam id: 17 digits, 7656119...
                size_t j = i;
                while (j < line.size() && digit(line[j])) j++;
                if (j - i == 17 && !line.compare(i, 7, "7656119")) {
                    char t[24];
                    sprintf_s(t, "steam-%06x", fnv32(line.data() + i, 17) & 0xffffff);
                    c += t;
                    i = j;
                    continue;
                }
                // an IPv4 address: four numbers of up to 3 digits, nothing numeric right after
                int n[4], parts = 0;
                size_t k = i;
                while (parts < 4) {
                    size_t d = k;
                    while (d < line.size() && digit(line[d]) && d - k < 4) d++;
                    if (d == k || d - k > 3) break;
                    n[parts++] = atoi(line.substr(k, d - k).c_str());
                    k = d;
                    if (parts < 4) {
                        if (k < line.size() && line[k] == '.') k++;
                        else break;
                    }
                }
                bool ip = parts == 4 && (k >= line.size() || (!digit(line[k]) && !(line[k] == '.' && k + 1 < line.size() && digit(line[k + 1]))));
                if (ip && n[0] <= 255 && n[1] <= 255 && n[2] <= 255 && n[3] <= 255) {
                    if (local_address(n[0], n[1])) c += line.substr(i, k - i);
                    else c += "x.x.x." + std::to_string(n[3]);
                    i = k;
                    continue;
                }
                c += line.substr(i, j - i);
                i = j;
                continue;
            }
            c += line[i++];
        }
        out += c;
        if (end < text.size()) out += '\n';
        start = end + 1;
    }
    return out;
}

std::string take_whole_recording(double now, double seconds, size_t log_bytes, size_t unit_bytes)
{
    return recorder_take(now, seconds, log_bytes) + recorder_take(now, seconds, unit_bytes, Lane::Units);
}

std::string crash_file_name(const std::string &name, const std::string &player)
{
    static const char kHead[] = "frontlink_crash_";
    const size_t head = sizeof kHead - 1;
    if (name.size() < head + 5 || name.size() > 100 || name.compare(0, head, kHead)) return "";
    const std::string ext = name.substr(name.size() - 4);
    if (ext != ".dmp" && ext != ".log") return "";
    for (size_t i = head; i + 4 < name.size(); i++)
        if (!isalnum((unsigned char)name[i]) && name[i] != '_') return "";
    std::string who;
    for (size_t i = 0; i < player.size() && i < 24; i++) who += isalnum((unsigned char)player[i]) ? player[i] : '_';
    if (who.empty()) who = "player";
    return std::string(kHead) + "from_" + who + "_" + name.substr(head);
}

static const char kKeptHead[] = "# FrontLink battle recording, clock ";

std::string recording_to_keep(const std::string &text, double zero)
{
    char t[40];
    snprintf(t, sizeof t, "%.3f\n", zero);
    return kKeptHead + std::string(t) + text;
}

std::string recording_kept(const std::string &file, double zero, double now, double max_age)
{
    const size_t head = sizeof kKeptHead - 1;
    size_t at = file.find('\n');
    if (file.compare(0, head, kKeptHead) || at == std::string::npos) return "";
    const double shift = strtod(file.c_str() + head, nullptr) - zero;
    std::string out;
    out.reserve(file.size());
    double newest = -1e18;
    for (at++; at < file.size();) {
        size_t end = file.find('\n', at);
        if (end == std::string::npos) end = file.size();
        const char *line = file.c_str() + at;
        char *rest = nullptr;
        const double t = strtod(line, &rest);
        // (a line without a time belongs to the one before)
        if (rest > line && *rest == ' ' && rest < file.c_str() + end) {
            char b[40];
            snprintf(b, sizeof b, "%10.3f", t + shift);
            out += b;
            out.append(rest, (size_t)(file.c_str() + end - rest));
            if (t + shift > newest) newest = t + shift;
        } else out.append(line, end - at);
        out += '\n';
        at = end + 1;
    }
    return now - newest <= max_age && newest <= now + 60 ? out : std::string();
}

std::string json_text(const std::string &s)
{
    std::string o = "\"";
    for (unsigned char ch : s) {
        if (ch == '"' || ch == '\\') { o += '\\'; o += (char)ch; }
        else if (ch == '\n') o += "\\n";
        else if (ch == '\r') o += "\\r";
        else if (ch == '\t') o += "\\t";
        else if (ch < 0x20) { char t[8]; sprintf_s(t, "\\u%04x", ch); o += t; }
        else o += (char)ch;
    }
    return o + "\"";
}

static std::string file_name(const ReportPart &p, size_t i)
{
    std::string n;
    for (char c : p.who) if (isalnum((unsigned char)c) || c == '-' || c == '_') n += c;
    if (n.empty()) n = "player";
    char t[96];
    sprintf_s(t, "%02u_%s_%s.log", (unsigned)i, p.slot == 0 ? "host" : "player", n.c_str());
    return t;
}

std::string report_summary(const Report &r)
{
    std::string s = "FrontLink problem report " + std::to_string(r.id) + "\n";
    s += "Reported by: " + r.by + "\nWhen (UTC): " + r.created + "\nWhat was wrong: " + (r.note.empty() ? "(no note)" : r.note) + "\n";
    s += "Host's FrontLink: " + r.frontlink + "\nGame build: " + r.game_build + "\nGame type: " + r.mode + "\n";
    char t[64];
    sprintf_s(t, "%.3f", r.host_time);
    s += std::string("Reported at host time: ") + t + " (the times in the host's log)\n\nGames:\n";
    for (size_t i = 0; i < r.parts.size(); i++) {
        const ReportPart &p = r.parts[i];
        sprintf_s(t, "%+.3f", p.offset);
        s += "  " + p.who + (p.slot == 0 ? " (host)" : " (slot " + std::to_string(p.slot) + ")") + ": " + p.status;
        if (!p.version.empty()) s += ", FrontLink " + p.version;
        if (p.status == "sent") s += ", clock " + std::string(t) + " s to the host's, " + std::to_string(p.text.size() / 1024) + " KB -> " + file_name(p, i);
        s += "\n";
    }
    return s;
}

std::vector<u8> report_zip(const Report &r)
{
    std::vector<ZipEntry> files;
    std::string j = "{\n  \"frontlink_report\": 1,\n  \"id\": " + std::to_string(r.id) + ",\n  \"note\": " + json_text(r.note) +
                    ",\n  \"by\": " + json_text(r.by) + ",\n  \"created\": " + json_text(r.created) + ",\n";
    char t[64];
    sprintf_s(t, "%.3f", r.host_time);
    j += std::string("  \"host_time\": ") + t + ",\n  \"game_build\": " + json_text(r.game_build) + ",\n  \"mode\": " + json_text(r.mode) +
         ",\n  \"frontlink\": " + json_text(r.frontlink) + ",\n  \"parts\": [\n";
    for (size_t i = 0; i < r.parts.size(); i++) {
        const ReportPart &p = r.parts[i];
        sprintf_s(t, "%.3f", p.offset);
        j += "    { \"slot\": " + std::to_string(p.slot) + ", \"who\": " + json_text(p.who) + ", \"version\": " + json_text(p.version) +
             ", \"status\": " + json_text(p.status) + ", \"offset\": " + t + ", \"file\": " +
             (p.status == "sent" ? json_text(file_name(p, i)) : std::string("null")) + " }" + (i + 1 < r.parts.size() ? ",\n" : "\n");
    }
    j += "  ]\n}\n";
    files.push_back({ "report.json", j });
    files.push_back({ "summary.txt", report_summary(r) });
    for (size_t i = 0; i < r.parts.size(); i++)
        if (r.parts[i].status == "sent") files.push_back({ file_name(r.parts[i], i), r.parts[i].text });
    return zip_store(files);
}

}  // namespace fl