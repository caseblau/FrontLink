#include "game_shell.h"
#include "../core/log.h"
#include "../hook/hooks.h"
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <cstdio>
#include <cstring>

namespace fl {

std::string profile_id(const std::string &root)
{
    std::vector<u8> text;
    if (!read_file(root + "\\users\\profiles\\cur_profile.engcfg", text, 64 << 10)) return "cloud";
    std::string s(text.begin(), text.end());
    size_t p = s.find("cur_id");
    if (p == std::string::npos || (p = s.find('=', p)) == std::string::npos) return "cloud";
    p++;
    while (p < s.size() && (s[p] == ' ' || s[p] == '\t')) p++;
    size_t e = s.find_first_of(";\r\n", p);
    std::string id = s.substr(p, e == std::string::npos ? std::string::npos : e - p);
    while (!id.empty() && (id.back() == ' ' || id.back() == '\t')) id.pop_back();
    for (char c : id) if (!isalnum((unsigned char)c) && c != '_' && c != '-') return "cloud";
    return id.empty() || id.size() > 60 ? "cloud" : id;
}

bool read_file(const std::string &path, std::vector<u8> &out, size_t max)
{
    FILE *f = nullptr;
    if (fopen_s(&f, path.c_str(), "rb") || !f) return false;
    _fseeki64(f, 0, SEEK_END);
    long long n = _ftelli64(f);
    _fseeki64(f, 0, SEEK_SET);
    bool ok = n >= 0 && (size_t)n <= max;
    if (ok) {
        out.resize((size_t)n);
        ok = n == 0 || fread(out.data(), 1, (size_t)n, f) == (size_t)n;
    }
    fclose(f);
    return ok;
}

bool write_file(const std::string &path, const std::vector<u8> &data)
{
    std::string tmp = path + ".fltmp";
    FILE *f = nullptr;
    if (fopen_s(&f, tmp.c_str(), "wb") || !f) return false;
    bool ok = data.empty() || fwrite(data.data(), 1, data.size(), f) == data.size();
    ok = fclose(f) == 0 && ok;
    if (!ok) { DeleteFileA(tmp.c_str()); return false; }
    return MoveFileExA(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
}

ExtrasPack collect_extras(const std::string &root, const std::string &profile, const std::string &battle_of)
{
    ExtrasPack p;
    std::string prefix = extras_prefix(battle_of);
    if (prefix.empty()) return p;
    std::string dir = root + "\\users\\profiles\\" + profile + "\\";
    for (const char *tail : { ".damsav2", ".damsav2.prev" }) {
        WIN32_FIND_DATAA fd;
        HANDLE h = FindFirstFileA((dir + prefix + "*" + tail).c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) continue;
        do {
            std::string name = fd.cFileName;
            ExtrasPack::File file;
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || !safe_extra_name(name)) continue;
            if (name.size() < strlen(tail) || _stricmp(name.c_str() + name.size() - strlen(tail), tail)) continue;   // (*.damsav2 also finds .prev)
            if (!read_file(dir + name, file.bytes, 48u << 20)) continue;
            if (p.total() + file.bytes.size() > (40u << 20)) {      // what a joining game takes (48 MB in all, with names)
                FL_WARN("lobby: the operation's ground files are over 40 MB - %s and the rest are not sent", name.c_str());
                FindClose(h);
                return p;
            }
            file.name = name;
            p.files.push_back(std::move(file));
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    return p;
}

bool start_program(const std::string &root, const std::string &arguments)
{
    std::string cmd = "\"" + root + "\\starter_x64.exe\"" + (arguments.empty() ? "" : " " + arguments);
    std::vector<char> line(cmd.begin(), cmd.end());
    line.push_back(0);
    STARTUPINFOA si = { sizeof si };
    PROCESS_INFORMATION pi;
    if (!CreateProcessA(nullptr, line.data(), nullptr, nullptr, FALSE, 0, nullptr, root.c_str(), &si, &pi)) {
        FL_ERROR("shell: could not start '%s' (%lu)", cmd.c_str(), GetLastError());
        return false;
    }
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    FL_INFO("shell: started %s", arguments.empty() ? "the menu program" : arguments.c_str());
    return true;
}

std::string local_ip()
{
    // a UDP socket "connected" to a public address sends nothing; its local address is the one this PC uses
    WSADATA w;
    if (WSAStartup(MAKEWORD(2, 2), &w)) return "";
    std::string out;
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s != INVALID_SOCKET) {
        sockaddr_in to = {};
        to.sin_family = AF_INET;
        to.sin_port = htons(53);
        inet_pton(AF_INET, "192.0.2.1", &to.sin_addr);      // TEST-NET-1: never routed anywhere, nothing goes out
        sockaddr_in me = {};
        int len = sizeof me;
        if (!connect(s, (sockaddr *)&to, sizeof to) && !getsockname(s, (sockaddr *)&me, &len)) {
            char buf[32];
            inet_ntop(AF_INET, &me.sin_addr, buf, sizeof buf);
            out = buf;
        }
        closesocket(s);
    }
    WSACleanup();
    return out == "0.0.0.0" ? "" : out;
}

// ---------------------------------------------------------------- a joining game starts the battle it was sent
bool GameLauncher::start_battle(const BattleStart &b, std::string &error)
{
    if (!write_file(root_ + "\\" + kImagePath, b.desc)) { error = "Could not save the battle."; return false; }
    std::string own = profile_id(root_), profile = own, of = "*:*, 0, 1";
    // An operation's battle: the ground as earlier battles left it, in a profile of its own (the player's settings
    // copied in), so both games build the same scene. MiusPlayer's guest profile, the same way.
    // (also when there are no such files yet: the battle still belongs to the operation)
    if (!extras_prefix(b.battle_of).empty() && safe_battle_of(b.battle_of) && _stricmp(own.c_str(), kGuestProfile)) {
        std::string dir = root_ + "\\users\\profiles\\" + kGuestProfile;
        CreateDirectoryA(dir.c_str(), nullptr);
        WIN32_FIND_DATAA fd;
        for (const char *pattern : { "*.cfgpack", "*.tcsprofile" }) {
            HANDLE h = FindFirstFileA((root_ + "\\users\\profiles\\" + own + "\\" + pattern).c_str(), &fd);
            if (h == INVALID_HANDLE_VALUE) continue;
            do {
                if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
                    CopyFileA((root_ + "\\users\\profiles\\" + own + "\\" + fd.cFileName).c_str(), (dir + "\\" + fd.cFileName).c_str(), FALSE);
            } while (FindNextFileA(h, &fd));
            FindClose(h);
        }
        for (const char *pattern : { "*.damsav2", "*.damsav2.prev", "*.damsav2.tmp" }) {
            HANDLE h = FindFirstFileA((dir + "\\" + pattern).c_str(), &fd);
            if (h == INVALID_HANDLE_VALUE) continue;
            do DeleteFileA((dir + "\\" + fd.cFileName).c_str()); while (FindNextFileA(h, &fd));
            FindClose(h);
        }
        bool ok = true;
        for (auto &f : b.extras.files) ok = ok && write_file(dir + "\\" + f.name, f.bytes);
        if (ok) { profile = kGuestProfile; of = b.battle_of; }
        else FL_WARN("lobby: the operation's ground could not be written - the battle starts on a fresh ground");
    }
    SetEnvironmentVariableA("FL_SESSION_VERSUS", b.versus ? "1" : "0");
    started_ = start_program(root_, std::string("root\\programs\\tacgame.progpack, ") + kImagePath + ", users\\profiles, " + profile + ", " + of);
    if (!started_) error = "Could not start the battle.";
    return started_;
}

// ---------------------------------------------------------------- the game starting a program
namespace {
BOOL(WINAPI *g_create)(LPCSTR, LPSTR, LPSECURITY_ATTRIBUTES, LPSECURITY_ATTRIBUTES, BOOL, DWORD, LPVOID, LPCSTR,
                       LPSTARTUPINFOA, LPPROCESS_INFORMATION);
std::function<std::string(const char *)> g_before;

BOOL WINAPI create_hook(LPCSTR app, LPSTR cmd, LPSECURITY_ATTRIBUTES pa, LPSECURITY_ATTRIBUTES ta, BOOL inherit, DWORD flags,
                        LPVOID env, LPCSTR dir, LPSTARTUPINFOA si, LPPROCESS_INFORMATION pi)
{
    std::string instead = g_before && cmd ? g_before(cmd) : std::string();
    if (!instead.empty()) {
        std::vector<char> own(instead.begin(), instead.end());       // (CreateProcessA may write into it)
        own.push_back(0);
        return g_create(nullptr, own.data(), pa, ta, inherit, flags, env, dir, si, pi);
    }
    return g_create(app, cmd, pa, ta, inherit, flags, env, dir, si, pi);
}
}  // namespace

bool hook_program_start(HookManager &hooks, std::function<std::string(const char *)> before)
{
    HMODULE shell = GetModuleHandleA("base_shell.codelib");
    if (!shell) return false;
    *(void **)&g_create = (void *)GetProcAddress(GetModuleHandleA("kernel32.dll"), "CreateProcessA");
    g_before = std::move(before);
    void *replaced = nullptr;
    Feature f("program start", hooks);
    f.import("CreateProcessA", shell, "kernel32.dll", "CreateProcessA", (void *)create_hook, &replaced);
    if (!f.commit()) { g_before = nullptr; return false; }
    return true;
}

void unhook_program_start() { g_before = nullptr; }

}  // namespace fl
