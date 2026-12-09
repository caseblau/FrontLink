// Hooks into the engine, installed as features: all of a feature's hooks go in, or none do.
//
// MiusPlayer installed ~33 detours, vtable swaps and import patches one by one; a feature whose third hook failed kept its
// first two, half-working. Here:
//   * Feature tx("orders", hooks);  tx.detour(...); tx.vtable(...);  tx.commit();
//     commit() verifies every target first (address resolved, bytes as expected, vtable slot holding the expected function)
//     and installs only if all pass; a failure during installation rolls back what went in.
//   * Every hook is recorded with its outcome; report() is written to the log and shown in the overlay, so a user's
//     log says exactly which features a new game build switched off.
//   * remove_all() restores every patched byte (on unload, and before a hot reload during development).
#pragma once
#include "../core/types.h"
#include <string>
#include <vector>

namespace fl {

struct CodeSite;

class HookManager {
public:
    struct Record {
        std::string feature, name;
        bool ok = false;
        std::string detail;
    };
    ~HookManager() { remove_all(); }
    void remove_all();
    const std::vector<Record> &report() const { return records_; }
    void log_report() const;

private:
    friend class Feature;
    struct Applied {
        enum Kind { Detour, Pointer } kind;
        u8 *where;
        std::vector<u8> original;
        void *trampoline;
    };
    std::vector<Applied> applied_;
    std::vector<Record> records_;
};

class Feature {
public:
    Feature(const char *name, HookManager &hm) : name_(name), hm_(hm) {}

    // Replace the first `len` bytes at site (whole instructions, none position-dependent, at least 14) with a jump to
    // hook; *original receives a trampoline that runs them and continues. The site's bytes were verified by the database.
    Feature &detour(const char *name, const CodeSite &site, void *hook, void **original);
    // Point slot `slot` of a vtable at hook, if it holds `expected`. Without an expected function (not mapped for this
    // build) the slot must at least hold a function inside `module` - a weaker check, said so in the report.
    Feature &vtable(const char *name, void **vtbl, int slot, void *expected, void *hook, void **original, const void *module = nullptr);
    // Patch an import of `module` (e.g. GetRawInputData imported by base_shell) to hook.
    Feature &import(const char *name, void *module, const char *dll, const char *function, void *hook, void **original);

    bool commit();
    bool ok() const { return committed_; }

private:
    struct Op {
        int kind;                  // 0 detour, 1 pointer swap (vtable, import)
        std::string name;
        u8 *where = nullptr;
        size_t len = 0;
        void *hook = nullptr, *expected = nullptr;
        void **original = nullptr;
        std::string problem;
    };
    std::string name_;
    HookManager &hm_;
    std::vector<Op> ops_;
    bool committed_ = false;
};

}  // namespace fl
