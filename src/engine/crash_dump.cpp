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
        void *at = ep->ExceptionRecord->ExceptionAddress;
        HMODULE m = nullptr;
        char name[MAX_PATH] = "?";
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)at, &m) && m) {
            GetModuleFileNameA(m, name, MAX_PATH);
            const char *slash = strrchr(name, '\\');
            if (slash) memmove(name, slash + 1, strlen(slash));
        }
        FL_ERROR("crash: exception %08lx at %s+0x%llx", ep->ExceptionRecord->ExceptionCode, name,
                 (unsigned long long)((u8 *)at - (u8 *)m));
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
