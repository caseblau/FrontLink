#include "hooks.h"
#include "../engine/gamedb.h"
#include "../core/log.h"
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstring>

namespace fl {

static bool readable(const void *p, size_t n)
{
    MEMORY_BASIC_INFORMATION mbi;
    if (!p || !VirtualQuery(p, &mbi, sizeof mbi) || mbi.State != MEM_COMMIT) return false;
    if (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return false;
    return (const u8 *)p + n <= (const u8 *)mbi.BaseAddress + mbi.RegionSize;
}

static bool write_protected(u8 *where, const void *bytes, size_t n)
{
    DWORD old;
    if (!VirtualProtect(where, n, PAGE_EXECUTE_READWRITE, &old)) return false;
    memcpy(where, bytes, n);
    VirtualProtect(where, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), where, n);
    return true;
}

// A trampoline as close as possible is not needed: it is reached with an absolute jmp [rip+0].
static void *make_trampoline(u8 *fn, size_t len)
{
    u8 *t = (u8 *)VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!t) return nullptr;
    static const u8 jmp[6] = { 0xff, 0x25, 0, 0, 0, 0 };
    void *back = fn + len;
    memcpy(t, fn, len);
    memcpy(t + len, jmp, 6);
    memcpy(t + len + 6, &back, 8);
    FlushInstructionCache(GetCurrentProcess(), t, 64);
    return t;
}

Feature &Feature::detour(const char *name, const CodeSite &site, void *hook, void **original)
{
    Op op;
    op.kind = 0;
    op.name = name;
    op.where = site.address;
    op.len = site.length;
    op.hook = hook;
    op.original = original;
    if (!site.address) op.problem = site.problem.empty() ? "not found in this build" : site.problem;
    else if (site.length < 14 || site.length > 32) op.problem = "patch length must be 14..32 bytes";
    ops_.push_back(op);
    return *this;
}

Feature &Feature::vtable(const char *name, void **vtbl, int slot, void *expected, void *hook, void **original, const void *module)
{
    if (!expected && module && vtbl && readable(&vtbl[slot], sizeof(void *))) {
        auto *base = (const u8 *)module;
        auto *nt = (const IMAGE_NT_HEADERS *)(base + ((const IMAGE_DOS_HEADER *)base)->e_lfanew);
        const u8 *fn = (const u8 *)vtbl[slot];
        if (fn >= base && fn < base + nt->OptionalHeader.SizeOfImage) {
            expected = vtbl[slot];
            FL_INFO("hooks: %s checked by module range only (no function address for this build)", name);
        }
    }
    if (!expected && !module) {
        Op op;
        op.kind = 1;
        op.name = name;
        op.problem = "no expected function";
        ops_.push_back(op);
        return *this;
    }
    Op op;
    op.kind = 1;
    op.name = name;
    op.where = vtbl ? (u8 *)&vtbl[slot] : nullptr;
    op.len = sizeof(void *);
    op.hook = hook;
    op.expected = expected;
    op.original = original;
    if (!vtbl || !readable(&vtbl[slot], sizeof(void *))) op.problem = "vtable not readable";
    else if (!expected) op.problem = "slot holds a function outside its module";
    else if (vtbl[slot] == hook) op.problem = "already hooked";
    else if (vtbl[slot] != expected) op.problem = "slot holds another function";
    ops_.push_back(op);
    return *this;
}

Feature &Feature::import(const char *name, void *module, const char *dll, const char *function, void *hook, void **original)
{
    Op op;
    op.kind = 1;
    op.name = name;
    op.hook = hook;
    op.original = original;
    op.len = sizeof(void *);
    u8 *base = (u8 *)module;
    if (base) {
        auto *dos = (IMAGE_DOS_HEADER *)base;
        auto *nt = (IMAGE_NT_HEADERS *)(base + dos->e_lfanew);
        auto &dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
        for (auto *imp = (IMAGE_IMPORT_DESCRIPTOR *)(base + dir.VirtualAddress); dir.VirtualAddress && imp->Name; imp++) {
            if (_stricmp((const char *)(base + imp->Name), dll)) continue;
            auto *names = (IMAGE_THUNK_DATA *)(base + (imp->OriginalFirstThunk ? imp->OriginalFirstThunk : imp->FirstThunk));
            auto *addrs = (IMAGE_THUNK_DATA *)(base + imp->FirstThunk);
            for (; names->u1.AddressOfData; names++, addrs++) {
                if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
                auto *ibn = (IMAGE_IMPORT_BY_NAME *)(base + names->u1.AddressOfData);
                if (!strcmp((const char *)ibn->Name, function)) { op.where = (u8 *)&addrs->u1.Function; break; }
            }
        }
    }
    if (!op.where) op.problem = std::string("import ") + dll + "!" + function + " not found";
    ops_.push_back(op);
    return *this;
}

bool Feature::commit()
{
    // 1. verify everything before touching anything
    bool all = true;
    for (Op &op : ops_) if (!op.problem.empty()) all = false;
    if (!all) {
        for (Op &op : ops_)
            hm_.records_.push_back({ name_, op.name, false, op.problem.empty() ? "not installed (another hook of the feature failed)" : op.problem });
        FL_WARN("hooks: feature '%s' stays off", name_.c_str());
        return false;
    }
    // 2. install; on a failure take back what went in
    size_t first_applied = hm_.applied_.size();
    for (Op &op : ops_) {
        HookManager::Applied a;
        a.where = op.where;
        a.original.assign(op.where, op.where + op.len);
        a.trampoline = nullptr;
        bool ok;
        if (op.kind == 0) {
            a.kind = HookManager::Applied::Detour;
            a.trampoline = make_trampoline(op.where, op.len);
            u8 patch[32];
            memset(patch, 0x90, sizeof patch);
            patch[0] = 0xff; patch[1] = 0x25; memset(patch + 2, 0, 4);
            memcpy(patch + 6, &op.hook, 8);
            // the original is reachable before the patch goes live: a call arriving in between finds it
            if (a.trampoline && op.original) *op.original = a.trampoline;
            ok = a.trampoline && write_protected(op.where, patch, op.len);
        } else {
            a.kind = HookManager::Applied::Pointer;
            void *prev;
            memcpy(&prev, op.where, sizeof prev);
            if (op.original) *op.original = prev;
            ok = write_protected(op.where, &op.hook, sizeof op.hook);
        }
        if (!ok) {
            if (a.trampoline) VirtualFree(a.trampoline, 0, MEM_RELEASE);
            while (hm_.applied_.size() > first_applied) {
                HookManager::Applied &b = hm_.applied_.back();
                write_protected(b.where, b.original.data(), b.original.size());
                hm_.applied_.pop_back();
            }
            hm_.records_.push_back({ name_, op.name, false, "could not write the patch" });
            FL_ERROR("hooks: feature '%s': writing '%s' failed - rolled back", name_.c_str(), op.name.c_str());
            return false;
        }
        hm_.applied_.push_back(std::move(a));
    }
    for (Op &op : ops_) hm_.records_.push_back({ name_, op.name, true, "" });
    committed_ = true;
    FL_INFO("hooks: feature '%s' on (%zu hooks)", name_.c_str(), ops_.size());
    return true;
}

void HookManager::remove_all()
{
    while (!applied_.empty()) {
        Applied &a = applied_.back();
        write_protected(a.where, a.original.data(), a.original.size());
        // the trampoline is left allocated: a thread may still be inside it
        applied_.pop_back();
    }
}

void HookManager::log_report() const
{
    for (const Record &r : records_)
        logf(r.ok ? LogLevel::Info : LogLevel::Warn, "hook %-12s %-28s %s %s", r.feature.c_str(), r.name.c_str(), r.ok ? "ok" : "OFF",
             r.detail.c_str());
}

}  // namespace fl
