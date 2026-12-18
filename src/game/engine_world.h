// IWorld on the real engine. The only code that reads or writes unit memory; every offset comes from the game database
// (layout fields), so a build whose layout moved is fixed in offsets\gtmf.ini, not here.
#pragma once
#include "world.h"
#include "battle_file.h"
#include "layout_check.h"
#include "../engine/abi.h"
#include "../engine/gamedb.h"
#include <array>
#include <map>
#include <unordered_map>
#include <unordered_set>

namespace fl {

class EngineWorld : public IWorld {
public:
    explicit EngineWorld(const GameDb &db) : db_(db) {}
    bool attach(engine::ObjMan *om);          // reads the layout; false when a required field is missing
    bool load_battle(const char *path);       // the battle description: unit sides
    void set_in_battle(bool b) { in_battle_ = b; }
    void add_sim_ms(u32 ms) { sim_ms_ += ms; }
    void refresh();                           // re-index the units when the object list changed

    bool in_battle() const override { return in_battle_ && ready_; }
    void list_units(std::vector<UnitInfo> &out) override;
    bool read_transform(EntityKey key, Transform &out) override;
    bool write_transform(EntityKey key, const Transform &t) override;
    void set_crews_by_place(bool on) override { crews_by_place_ = on; }
    bool place_unit(EntityKey key, const Transform &t) override;
    bool rides(EntityKey key) override;
    void turn_running_gear(EntityKey key, float dt) override;
    double sim_time() const override { return sim_ms_ / 1000.0; }
    void set_time_scale(float, bool) override {}          // (engine_clock.h does it, at the game's own timer)
    bool set_sim_time(double t) override { sim_ms_ = (u64)(t * 1000.0 + 0.5); return true; }
    u32 user_side() const override { return battle_.user_side; }
    u32 enemy_side() const override { return battle_.enemy_side; }
    u32 unit_side(EntityKey key) const override { return battle_.side_of(key); }
    std::string model_of(EntityKey key) const                // "opel_blitz_36"; empty: not in the battle description
    {
        auto it = battle_.units.find(key);
        return it == battle_.units.end() ? std::string() : it->second.model;
    }
    bool position_only(EntityKey key) const override { return by_position_.count(key) != 0; }
    bool descriptions(std::vector<DescEntry> &out) override;
    u32 description_count() override;
    bool description_words(std::vector<DescWords> &out) override;
    bool object_places(std::vector<DescEntry> &out) override;
    u32 object_place_count() override;
    static const u32 kMaxDescriptionsHere = 60000;

    // descriptions by number (the object manager's own look-ups, as the savegame code uses them); kNoDesc / null: none
    u32 desc_id(const void *description);
    void *desc_ptr(u32 id);
    // an ammunition description's first two numbers and type code (shots.h AmmoCheck); false when not readable
    bool ammo_check(const void *ammo, float two[2], u32 &code);
    // The host's ammunition here: the one of this number if it is the same, else whichever of this game's is (the number was
    // matched wrongly); null: this game has none like it. by_look false: only the one of this number - where ammunition's is
    // wrong the weapon's that came with it may be too, and a shot with something that is no weapon could end the game.
    void *ammo_ptr(u32 id, const float two[2], u32 code, bool by_look);

    bool read_condition(EntityKey key, float &out) override;
    bool write_condition(EntityKey key, float c) override;

    // For hooks on any thread: a unit's key from its name, no index involved. False for anything not a live unit
    // of this object manager (the pointer is checked before it is read through).
    bool object_key(const void *p, EntityKey &key) const;
    // a vector of a unit between the world and the unit's own frame (rows of its rotation, its place)
    bool to_local(const engine::Object *o, float v[3], bool point) const;
    bool to_world(const engine::Object *o, float v[3], bool point) const;
    // the unit's model parts: render handle (node) of part i; the list's length
    bool part_handles(const engine::Object *o, const u32 *&first, u32 &count, size_t &stride) const;

    // For engine hooks. key_of only compares the pointer against the live unit list - it never reads through it, so
    // any eight bytes (an order record's words are mostly floats) can be asked about safely.
    engine::Object *object_of(EntityKey key);
    bool key_of(const void *p, EntityKey &key);
    engine::ObjMan *objman() const { return om_; }

    // The layout checked on live units (layout_check.h): once, when a battle is under way. guard: a failed check stops
    // the writes (an unknown build); otherwise it is only logged. True once it has run.
    bool check_layout_now(bool guard);
    const LayoutVerdict &layout() const { return layout_; }
    bool writes_stopped() const { return writes_stopped_; }

private:
    engine::Object **objects(u32 &count) const;
    bool has_seat(const char *soldier) const;
    bool seated(const char *soldier) const;
    void check_own_step();
    float wheel_ground_speed(const char *wheel) const;
    void turn_wheel(char *wheel, float speed, float dt) const;

    const GameDb &db_;
    engine::ObjMan *om_ = nullptr;
    bool ready_ = false, in_battle_ = false;
    u64 sim_ms_ = 0;
    size_t off_rot_ = 0, off_inv_ = 0, off_pos_ = 0, off_lin_ = 0, off_ang_ = 0, off_objects_ = 0, off_count_ = 0;
    int slot_desc_id_ = -1, slot_desc_ptr_ = -1;
    size_t off_desc_rows_ = 0, off_desc_count_ = 0, off_ammo_code_ = 0;
    size_t off_life_ = 0, off_parts_ = 0, off_parts_count_ = 0, off_places_ = 0, off_places_count_ = 0;
    size_t off_vehicle_ = 0, off_station_ = 0, off_steer_ = 0, off_own_step_ = 0;
    bool own_step_ok_ = false, crews_by_place_ = false;    // (seat_places: the byte fits this battle; the battle is on)
    // wheels and tracks (all or none: gear_)
    size_t off_wheels_ = 0, wheel_size_ = 0, wheel_links_ = 0, wheel_ground_ = 0, wheel_gone_ = 0;
    size_t off_tracks_ = 0, track_size_ = 0, track_wheels_ = 0, track_thrown_ = 0, track_run_ = 0, track_total_ = 0;
    bool gear_ = false;
    const char *desc_rows(u32 &count);
    std::map<std::array<u32, 3>, void *> ammo_by_check_;   // this game's descriptions by what an ammunition's check reads there
    u32 ammo_by_check_count_ = 0;
    u64 ammo_found_ = 0;
    std::unordered_map<EntityKey, engine::Object *> units_;
    std::unordered_map<const void *, EntityKey> keys_;
    std::unordered_map<EntityKey, u32> at_;                // where the game's list had each unit when it was read
    u32 indexed_count_ = 0;
    u32 relisted_ = 0, relisted_tick_ = 0;
    bool listed(EntityKey key, const engine::Object *o) const;
    bool relist();
    BattleFile battle_;
    std::unordered_set<EntityKey> by_position_;
    LayoutVerdict layout_;
    bool layout_checked_ = false, writes_stopped_ = false;
};

}  // namespace fl
