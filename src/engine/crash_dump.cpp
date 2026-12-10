#include "crash_dump.h"
#include "../core/log.h"
#include "../core/types.h"
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dbghelp.h>
#include <algorithm>
#include <vector>

namespace fl {

typedef BOOL(WINAPI *MiniDumpWriteDumpFn)(HANDLE, DWORD, HANDLE, MINIDUMP_TYPE, PMINIDUMP_EXCEPTION_INFORMATION,
                                          PMINIDUMP_USER_STREAM_INFORMATION, PMINIDUMP_CALLBACK_INFORMATION);

static std::string g_dir, g_program;
static LPTOP_LEVEL_EXCEPTION_FILTER g_previous = nullptr;
static volatile LONG g_in_crash = 0;

static void where(DWORD64 pc, char *out, size_t cap)
{
    HMODULE m = nullptr;
    char name[MAX_PATH] = "?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)pc, &m) && m) {
        GetModuleFileNameA(m, name, MAX_PATH);
        const char *slash = strrchr(name, '\\');
        if (slash) memmove(name, slash + 1, strlen(slash));
        sprintf_s(out, cap, "%s+0x%llx", name, (unsigned long long)(pc - (DWORD64)m));
    } else {
        sprintf_s(out, cap, "?+0x%llx", (unsigned long long)pc);           // (not in any module: the address itself)
    }
}

std::string crash_signature(_EXCEPTION_POINTERS *ep, int frames)
{
    if (!ep || !ep->ExceptionRecord || !ep->ContextRecord) return "00000000 no exception";
    // the stack walked from the crash's own registers (x64 unwind tables), on a copy: nothing here may allocate much
    CONTEXT c = *ep->ContextRecord;
    char text[1024];
    int len = sprintf_s(text, "%08lx ", ep->ExceptionRecord->ExceptionCode);
    for (int i = 0; i <= frames && c.Rip; i++) {
        char at[MAX_PATH + 32];
        where(c.Rip, at, sizeof at);
        if (len + (int)strlen(at) + 4 >= (int)sizeof text) break;
        len += sprintf_s(text + len, sizeof text - len, "%s%s", i ? " < " : "", at);
        DWORD64 base = 0;
        PRUNTIME_FUNCTION f = RtlLookupFunctionEntry(c.Rip, &base, nullptr);
        if (f) {
            void *handler_data = nullptr;
            DWORD64 frame = 0;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, c.Rip, f, &c, &handler_data, &frame, nullptr);
        } else {                                       // a leaf function: the return address is on top of the stack
            if (!c.Rsp || IsBadReadPtr((void *)c.Rsp, 8)) break;
            c.Rip = *(DWORD64 *)c.Rsp;
            c.Rsp += 8;
        }
    }
    u32 h = 2166136261u;                               // FNV-1a of the rest: the name of the crash
    for (const char *p = text; *p; p++) h = (h ^ (u8)*p) * 16777619u;
    char out[1100];
    sprintf_s(out, "%08x %s", h, text);
    return out;
}

static std::string streak_path(const std::string &dir) { return dir + "\\frontlink_crash_streak.txt"; }

int crash_streak(const std::string &dir, std::string *signature)
{
    HANDLE h = CreateFileA(streak_path(dir).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return 0;
    char buf[1200] = {};
    DWORD got = 0;
    ReadFile(h, buf, sizeof buf - 1, &got, nullptr);
    CloseHandle(h);
    int n = atoi(buf);
    const char *sp = strchr(buf, ' ');
    if (signature) {
        *signature = sp ? sp + 1 : "";
        while (!signature->empty() && (signature->back() == '\n' || signature->back() == '\r')) signature->pop_back();
    }
    return n > 0 ? n : 0;
}

int note_crash_streak(const std::string &dir, const std::string &signature, bool ours)
{
    if (!ours) { DeleteFileA(streak_path(dir).c_str()); return 0; }
    std::string was;
    int n = crash_streak(dir, &was);
    // the same crash: the same name (its first word, the hash)
    n = was.substr(0, 8) == signature.substr(0, 8) ? n + 1 : 1;
    char text[1200];
    int len = sprintf_s(text, "%d %s\r\n", n, signature.c_str());
    HANDLE h = CreateFileA(streak_path(dir).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        DWORD w;
        WriteFile(h, text, len > 0 ? (DWORD)len : 0, &w, nullptr);
        CloseHandle(h);
    }
    return n;
}

void end_crash_streak(const std::string &dir)
{
    MoveFileExA(streak_path(dir).c_str(), (dir + "\\frontlink_crash_streak_used.txt").c_str(), MOVEFILE_REPLACE_EXISTING);
}

int prune_crash_dumps(const std::string &dir, int keep)
{
    struct Found { FILETIME t; std::string name; };
    std::vector<Found> found;
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA((dir + "\\frontlink_crash_*.dmp").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do found.push_back({ fd.ftLastWriteTime, fd.cFileName });
    while (FindNextFileA(h, &fd));
    FindClose(h);
    std::sort(found.begin(), found.end(), [](const Found &a, const Found &b) { return CompareFileTime(&a.t, &b.t) > 0; });
    for (size_t i = (size_t)(std::max)(keep, 0); i < found.size(); i++) DeleteFileA((dir + "\\" + found[i].name).c_str());
    return (int)(std::min)(found.size(), (size_t)(std::max)(keep, 0));
}

bool write_crash_dump(const std::string &dir, const char *program, _EXCEPTION_POINTERS *ep, std::string *file)
{
    HMODULE dbghelp = LoadLibraryA("dbghelp.dll");
    auto write = dbghelp ? (MiniDumpWriteDumpFn)(void *)GetProcAddress(dbghelp, "MiniDumpWriteDump") : nullptr;
    if (!write) return false;
    CreateDirectoryA(dir.c_str(), nullptr);
    SYSTEMTIME st;
    GetLocalTime(&st);
    char path[MAX_PATH];
    sprintf_s(path, "%s\\frontlink_crash_%s_%04u%02u%02u_%02u%02u%02u_%lu.dmp", dir.c_str(), program && *program ? program : "game",
              st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, GetCurrentProcessId());
    HANDLE f = CreateFileA(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    MINIDUMP_EXCEPTION_INFORMATION mei;
    mei.ThreadId = GetCurrentThreadId();
    mei.ExceptionPointers = (PEXCEPTION_POINTERS)ep;
    mei.ClientPointers = FALSE;
    // stacks, the modules and the threads' state: what a bug needs, at a few hundred KB
    MINIDUMP_TYPE type = (MINIDUMP_TYPE)(MiniDumpNormal | MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules);
    BOOL ok = write(GetCurrentProcess(), GetCurrentProcessId(), f, type, ep ? &mei : nullptr, nullptr, nullptr);
    CloseHandle(f);
    if (!ok) { DeleteFileA(path); return false; }
    if (file) *file = path;
    return true;
}

static LONG WINAPI on_crash(EXCEPTION_POINTERS *ep)
{
    // a handler we hand on to may hand back to us (it took us for its "previous"): once round, then let it go
    static thread_local int depth = 0;
    if (depth > 0) return EXCEPTION_CONTINUE_SEARCH;
    struct Depth { Depth() { depth++; } ~Depth() { depth--; } } d;
    if (InterlockedExchange(&g_in_crash, 1) == 0 && ep && ep->ExceptionRecord) {
        std::string sig = crash_signature(ep);
        FL_ERROR("crash: signature %s", sig.c_str());
        // FrontLink's own code on the stack: a crash safe mode counts
        char self[MAX_PATH] = "";
        HMODULE me = nullptr;
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)&crash_signature, &me))
            GetModuleFileNameA(me, self, MAX_PATH);
        const char *slash = strrchr(self, '\\');
        std::string mine = std::string(slash ? slash + 1 : self) + "+0x";
        int streak = note_crash_streak(g_dir, sig, *self && sig.find(mine) != std::string::npos);
        if (streak) FL_ERROR("crash: in FrontLink's code (%d in a row like this)", streak);
        SYSTEMTIME st;
        GetLocalTime(&st);
        char line[1200];
        int n = sprintf_s(line, "%04u-%02u-%02u %02u:%02u:%02u %s %s\r\n", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
                          g_program.c_str(), sig.c_str());
        HANDLE h = CreateFileA((g_dir + "\\frontlink_last_crash.txt").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            DWORD w;
            WriteFile(h, line, n > 0 ? (DWORD)n : 0, &w, nullptr);
            CloseHandle(h);
        }
        std::string file;
        if (write_crash_dump(g_dir, g_program.c_str(), ep, &file)) {
            FL_ERROR("crash: dump written to %s - attach it (and this log) to a bug report", file.c_str());
            prune_crash_dumps(g_dir);
        } else {
            FL_ERROR("crash: no dump could be written");
        }
    }
    return g_previous ? g_previous(ep) : EXCEPTION_CONTINUE_SEARCH;
}

void crash_dump_install(const std::string &dir, const char *program)
{
    g_dir = dir;
    g_program = program ? program : "";
    LPTOP_LEVEL_EXCEPTION_FILTER prev = SetUnhandledExceptionFilter(on_crash);
    if (prev != on_crash) g_previous = prev;
}

void crash_dump_keep()
{
    if (g_dir.empty()) return;
    LPTOP_LEVEL_EXCEPTION_FILTER prev = SetUnhandledExceptionFilter(on_crash);
    if (prev != on_crash && prev) {
        g_previous = prev;                  // someone put his own in: ours goes first, his still gets the crash
        FL_INFO("crash: another crash handler was put in - FrontLink's goes first and hands on to it");
    }
}

void crash_dump_remove()
{
    if (g_dir.empty()) return;
    LPTOP_LEVEL_EXCEPTION_FILTER cur = SetUnhandledExceptionFilter(g_previous);
    if (cur != on_crash) SetUnhandledExceptionFilter(cur);       // not ours any more: leave the newer one in place
    g_dir.clear();
}

}  // namespace fl
