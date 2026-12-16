// Orders on the real engine (ported from MiusPlayer orders.cpp, 0BSD, VampyrCat).
//
// Joining game: three hooks catch the orders its player's interface gives - judged by the return address being inside
// adv_interf, so the computer's own orders (made by this game's AI, which the host's AI also makes) are not sent:
//   formation_issue       detour of i_formation slot 16           every button, path, placement order, "reverse"
//   formation aim slots   i_formation vtable slots 21-24          sector / turn, clear sectors, ground target, clear
//   fire mission          i_divisions vtable slot (layout field)  off-map artillery and aircraft
// The call runs here as always, and the order goes to OrderSystem::submit.
//
// Host: execute() makes the same call for the units the OrderSystem has checked, unit keys turned back into this game's
// objects. OrderSystem wraps it in Authority::Injecting, which the hooks check, so a replayed order is not sent again.
//
// The interface's selection goes through own_only(): against another player only one's own units can be selected.
//
// Each hook family is its own Feature: a build where the aim slots moved keeps the main orders.
#pragma once
#include "abi.h"
#include "gamedb.h"
#include "../game/engine_world.h"
#include "../hook/hooks.h"
#include "../sim/orders.h"
#include <map>
#include <mutex>

namespace fl {

class Session;
class OrderSystem;

class EngineOrders : public IOrderExecutor {
public:
    EngineOrders(const GameDb &db, EngineWorld &world, HookManager &hooks);
    ~EngineOrders();
    void bind(Session *session, OrderSystem *orders);
    // every frame: installs each feature once what it needs exists (the formation and divisions managers are made
    // with the battle scene)
    void update();
    Outcome execute(const Order &order, const std::vector<EntityKey> &units) override;

    // hook bodies (called by the static trampolines in the .cpp)
    void issue_given(void *ret, const char *record, engine::EngList *units, const char *settings, char queue, int arg, u32 id);
    void aim_given(OrderKind kind, void *ret, const float *point, const float *vec, float angle, engine::EngList *units, int tag);
    void support_given(void *ret, char *divisions, u32 squad, u64 flags, u32 kind, u32 rounds, float arg);
    void note_formation(char *f) { formation_ = f; }
    void own_only(engine::EngList *units);     // a new selection, in versus: without the other player's units
    // versus, host: an order for another player's units that no player gave (counted, for the log)
    void count_engine_order(void *ret, engine::EngList *units);
    // every order the game takes, for a report: who gave it, which, where to, which units (the recorder's detail lines)
    void log_order(void *ret, const char *what, const float *to, engine::EngList *units, bool queue);
    // an order that may take a gun's crew away from it (EngineCommander)
    void tell_crews(void *ret, u32 kind, const float *to, engine::EngList *units);

private:
    enum class State { NotTried, On, Off };
    bool from_interface(void *ret, bool *reverse = nullptr) const;
    bool keys_of(engine::EngList *units, std::vector<EntityKey> &out);
    char *formation();
    char *squad_record(u32 squad);
    void install_issue();
    void install_aim();
    void install_support();

    const GameDb &db_;
    EngineWorld &world_;
    HookManager &hooks_;
    Session *session_ = nullptr;
    OrderSystem *orders_ = nullptr;
    State issue_ = State::NotTried, aim_ = State::NotTried, support_ = State::NotTried;
    const u8 *interf_ = nullptr;
    size_t interf_size_ = 0;
    const u8 *reverse_return_ = nullptr;
    char *formation_ = nullptr, *divisions_ = nullptr;
    std::mutex engine_orders_mutex_;
    std::map<const void *, u32> engine_orders_;      // by the code that gave them, since the last line in the log
    double next_engine_report_ = 0;
    double orders_second_ = 0;                        // (under engine_orders_mutex_)
    u32 orders_logged_ = 0, orders_not_logged_ = 0;
};

}  // namespace fl
