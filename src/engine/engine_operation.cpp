#include "engine_operation.h"
#include "abi.h"
#include "game_shell.h"
#include "../core/clock.h"
#include "../core/log.h"
#include "../sim/opsave.h"

namespace fl {

using namespace engine;

namespace {

OperationSystem *g_ops;
bool g_host;
void (*g_next_turn)(void *, u64, const char *);
void (*g_turn_worker)(void *, char, void *, void *);

// the map's "next turn" control: acted on when the button is let go (the event's value below 0)
void next_turn_hook(void *ctrl, u64 b, const char *event)
{
    bool release = readable(event, 0x10) && *(const float *)(event + 8) < 0;
    if (g_ops && g_ops->takes_next_turn()) {
        if (release) g_ops->next_turn_pressed();
        return;
    }
    g_next_turn(ctrl, b, event);
}

// what "next turn" does once confirmed: (controller, 0, 0, 0)
void turn_worker_hook(void *ctrl, char a, void *b, void *c)
{
    if (g_ops && g_host && !a && !b && !c) g_ops->turn_ran();
    g_turn_worker(ctrl, a, b, c);
}

}  // namespace

EngineOperation::EngineOperation(const GameDb &db, EngineWorld &world, HookManager &hooks, const std::string &root)
    : db_(db), world_(world), hooks_(hooks), root_(root)
{
    auto opt = [&](const char *n) { return db.has_field(n) ? db.field(n) : 0; };
    ctl_ = opt("opmenu.controller");
    screen_ = opt("opmenu.screen");
    view_ = opt("opmenu.map_view");
    stage_ = opt("opmenu.stage");
    op_ = opt("opmenu.operation");
    save_fn_ = db.code("op_save").address;
    worker_fn_ = db.code("op_turn_worker").address;
    profile_ = profile_id(root);
    CreateDirectoryA((root_ + "\\users\\frontlink_ops").c_str(), nullptr);
}

EngineOperation::~EngineOperation()
{
    g_ops = nullptr;
}

void EngineOperation::bind(OperationSystem *sys)
{
    g_ops = sys;
    g_host = sys && sys->is_host();
}

void EngineOperation::update()
{
    ObjMan *om = world_.objman();
    if (!om || tried_) return;
    double now = now_seconds();
    if (now < next_try_) return;
    next_try_ = now + 0.5;
    opgame_ = find_object(om, "i_opgame", "opgame");
    if (!opgame_ && ++tries_ < 120) return;
    tried_ = true;
    if (!opgame_ || !ctl_ || !op_) {
        FL_WARN("operation: the operational map is not known in this build - operations are single player");
        return;
    }
    Feature f("operation turns", hooks_);
    f.detour("op_next_turn", db_.code("op_next_turn"), (void *)next_turn_hook, (void **)&g_next_turn);
    f.detour("op_turn_worker", db_.code("op_turn_worker"), (void *)turn_worker_hook, (void **)&g_turn_worker);
    if (f.commit()) FL_INFO("operation: the turn ends when both players have pressed next turn");
    else FL_WARN("operation: next turn is not coordinated between the players in this build");
}

OpCarry EngineOperation::carried()
{
    OpCarry c;
    char v[32];
    if (GetEnvironmentVariableA("FL_OP_STAGE", v, sizeof v)) {
        int s = atoi(v);
        if (s >= OpCarry::None && s <= OpCarry::FixTags) c.stage = (OpCarry::Stage)s;
    }
    if (GetEnvironmentVariableA("FL_OP_EPOCH", v, sizeof v)) c.epoch = (u32)strtoul(v, nullptr, 10) & 0xffffff;
    SetEnvironmentVariableA("FL_OP_STAGE", nullptr);
    return c;
}

void *EngineOperation::controller() const
{
    if (!opgame_ || !readable((u8 *)opgame_ + ctl_, 8)) return nullptr;
    void *c = *(void **)((u8 *)opgame_ + ctl_);
    return readable(c, 0x1400) ? c : nullptr;
}

void *EngineOperation::operation() const
{
    u8 *c = (u8 *)controller();
    if (!c || !screen_ || !view_) return nullptr;
    int screen = *(int *)(c + screen_), view = *(int *)(c + view_);
    if ((screen != 0 && screen != 2) || (unsigned)view > 3) return nullptr;
    void *op = *(void **)(c + op_);
    return readable(op, 0x100) ? op : nullptr;
}

bool EngineOperation::on_map() { return operation() != nullptr; }

bool EngineOperation::battles_pending()
{
    u8 *c = (u8 *)controller();
    return c && stage_ && *(int *)(c + stage_) == 2;
}

bool EngineOperation::save(std::string &file, std::vector<u8> &bytes)
{
    void *op = operation();
    if (!op || !save_fn_) return false;
    FILETIME before;
    GetSystemTimeAsFileTime(&before);
    ((void (*)(void *))save_fn_)(op);
    // the save it has just written: the newest operation save of the profile
    std::string dir = root_ + "\\users\\profiles\\" + profile_ + "\\";
    WIN32_FIND_DATAA fd, best = {};
    HANDLE h = FindFirstFileA((dir + "*.opsave").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return false;
    do {
        if (CompareFileTime(&fd.ftLastWriteTime, &best.ftLastWriteTime) > 0) best = fd;
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    ULARGE_INTEGER a, b;
    a.LowPart = best.ftLastWriteTime.dwLowDateTime;
    a.HighPart = best.ftLastWriteTime.dwHighDateTime;
    b.LowPart = before.dwLowDateTime;
    b.HighPart = before.dwHighDateTime;
    if (!best.cFileName[0] || a.QuadPart + 20000000ull < b.QuadPart) {
        FL_WARN("operation: the game did not write the operation");
        return false;
    }
    if (!opsave::safe_file_name(best.cFileName) || !read_file(dir + best.cFileName, bytes, 64u << 20)) return false;
    file = best.cFileName;
    return true;
}

bool EngineOperation::operation_exists(const std::string &campaign, const std::string &name) const
{
    // <data>\...\shared\camps\<campaign>\<name>.campack2, at most two folders down
    struct Walk {
        static bool in(const std::string &dir, const std::string &tail, int depth)
        {
            if (GetFileAttributesA((dir + tail).c_str()) != INVALID_FILE_ATTRIBUTES) return true;
            if (depth <= 0) return false;
            WIN32_FIND_DATAA fd;
            HANDLE h = FindFirstFileA((dir + "\\*").c_str(), &fd);
            if (h == INVALID_HANDLE_VALUE) return false;
            bool found = false;
            do {
                if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && fd.cFileName[0] != '.')
                    found = in(dir + "\\" + fd.cFileName, tail, depth - 1);
            } while (!found && FindNextFileA(h, &fd));
            FindClose(h);
            return found;
        }
    };
    return Walk::in(root_ + "\\data", "\\shared\\camps\\" + campaign + "\\" + name + ".campack2", 2);
}

bool EngineOperation::reload(const std::string &file_in, const std::vector<u8> &bytes_in, const OpCarry &carry, bool other_side)
{
    std::vector<u8> bytes = bytes_in;
    std::string file = file_in, name = opsave::operation_name(bytes), id = opsave::operation_id(file, name);
    if (id.empty() || !opsave::safe_file_name(file)) {
        FL_WARN("operation: '%s' is not an operation save this game can start", file.c_str());
        return false;
    }
    std::string dir = root_ + "\\users\\profiles\\" + profile_ + "\\";
    if (other_side) {
        // the same operation from this player's side, if this game has it: own territory, fog over the host's forces
        std::string other = opsave::counterpart(name), campaign = id.substr(0, id.find(':'));
        if (!other.empty() && operation_exists(campaign, other)) {
            opsave::set_operation_name(bytes, other);
            file = campaign + "_" + other + ".opsave";
            id = campaign + ":" + other;
        }
        // the player's own save of the operation is kept, once
        std::string keep = root_ + "\\users\\frontlink_ops\\replaced";
        CreateDirectoryA(keep.c_str(), nullptr);
        CopyFileA((dir + file).c_str(), (keep + "\\" + file).c_str(), TRUE);
        CopyFileA((dir + file + "_").c_str(), (keep + "\\" + file + "_").c_str(), TRUE);
    } else {
        CopyFileA((dir + file).c_str(), (dir + file + ".before_frontlink").c_str(), FALSE);
    }
    if (!write_file(dir + file, bytes)) {
        FL_WARN("operation: could not write %s", file.c_str());
        return false;
    }
    // "Undo changes" on the map takes the turn back to <file>_ , which the game writes at its own start of a turn. Left as it
    // was it is another turn's, or the player's own older operation, his side then led by the computer: the same state there.
    if (!write_file(dir + file + "_", bytes)) {
        DeleteFileA((dir + file + "_").c_str());                // (without it the game offers no undo)
        FL_WARN("operation: could not write %s_ - \"undo changes\" is not to be used this turn", file.c_str());
    }
    SetEnvironmentVariableA("FL_OP_STAGE", std::to_string((int)carry.stage).c_str());
    SetEnvironmentVariableA("FL_OP_EPOCH", std::to_string(carry.epoch).c_str());
    u32 turns = opsave::turns(bytes);
    if (!start_program(root_, "root\\programs\\opgame.progpack, " + profile_ + ", " + id + ", 0, " + std::to_string(turns ? turns : 1))) return false;
    FL_INFO("operation: the operation program starts again on %s; this one ends", file.c_str());
    // the other players' games: told that the next program goes on (or each side waits some 10 s for a dead Steam session)
    if (before_exit) before_exit();
    // At once and without any teardown: no older state written over the new save, no D3D or Steam calls under the loader lock.
    TerminateProcess(GetCurrentProcess(), 0);
    return true;
}

bool EngineOperation::end_turn()
{
    void *c = controller();
    if (!c || !operation()) return false;
    if (g_turn_worker) turn_worker_hook(c, 0, 0, 0);
    else if (worker_fn_) {
        if (g_ops && g_host) g_ops->turn_ran();
        ((void (*)(void *, char, void *, void *))worker_fn_)(c, 0, 0, 0);
    } else return false;
    return true;
}

static bool safe_key(const std::string &k)
{
    if (k.empty() || k.size() > 80) return false;
    for (char c : k) if (!isalnum((unsigned char)c) && c != '_' && c != '-') return false;
    return true;
}

std::string EngineOperation::note(const std::string &key)
{
    std::vector<u8> text;
    if (!safe_key(key) || !read_file(root_ + "\\users\\frontlink_ops\\" + key + ".txt", text, 1 << 20)) return "";
    return std::string(text.begin(), text.end());
}

void EngineOperation::set_note(const std::string &key, const std::string &text)
{
    if (!safe_key(key)) return;
    std::string path = root_ + "\\users\\frontlink_ops\\" + key + ".txt";
    if (text.empty()) DeleteFileA(path.c_str());
    else write_file(path, std::vector<u8>(text.begin(), text.end()));
}

}  // namespace fl
