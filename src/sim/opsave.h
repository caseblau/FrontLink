// Operation saves (<campaign>_<operation>.opsave in the profile folder): the engine's binary config format AZCF, like
// the battle description (game/battle_file.h). Ported from MiusPlayer's opsave.h (0BSD, VampyrCat), every read
// bounds-checked (a save may come from another PC). What multiplayer needs:
//
//   header name (offset 0x20)   the operation's name, e.g. "07_02_odintsov_rus"
//   frames                      a row per turn
//   p_<formation>, battle group a struct each, with `side` ('GER', 'USSR') and `ai`: 'USER' for what the player
//                               commands, a computer group code ('EN1', 'U286', ...) for the rest, 0 for nobody
//   user_orders                 a row per battle group given an order this turn
//   op_stream.turn_phase        0 while orders are given, 2 with battles pending
//
// The tags decide whose moves the operational map accepts. Each player gets his own copy of the operation:
//   mirror          the host's save for the other player: the other side becomes 'USER', the host's side the
//                   computer's (what changed kept in a Sidecar); his knowledge of the host's groups from `Known`
//   merge_moves     three-way: the other player's moves (base = the copy he was given, theirs = what he sent back)
//                   into the host's own save - changed number cells, and his new user_orders rows
//   all_player_led  while the host's game carries the turn out, both sides are 'USER': nothing of the other
//                   player's is planned by the computer
//   restore_tags    after the turn, who commands what goes back from the sidecar
#pragma once
#include "../core/types.h"
#include <map>
#include <set>
#include <string>
#include <vector>

namespace fl {
namespace opsave {

const u32 kUser = 0x52455355;           // 'USER'
const u32 kFought = 0x10, kIntel = 0x2000;   // battle groups' turn flags: fought this turn / found out by intelligence

u32 u32_at(const std::vector<u8> &b, size_t o);
bool is_save(const std::vector<u8> &b);

// a struct with an `ai` field: where its cells are (0: no such field)
struct Tagged {
    std::string name;
    size_t ai = 0, vis = 0, px = 0, pz = 0, side = 0, flags = 0, uid = 0;
    bool pool = false;                  // a formation (p_...), not a battle group
};
std::vector<Tagged> tagged(const std::vector<u8> &b);

struct Node { std::string name; u32 type = 0, cols = 0, rows = 0; size_t data = 0, header = 0; };
std::vector<Node> nodes(const std::vector<u8> &b);

// what mirror() changed that unmirror() / restore_tags() cannot work out alone, by struct name
struct Sidecar {
    u32 code = 0;                       // the computer code the host's own structs were given
    std::map<std::string, u32> ai, vis;
    std::string text() const;
    bool parse(const std::string &text);
};
// the host's battle groups the other player has identified (bit 1), by struct name, for one operation
struct Known {
    std::string operation;
    std::map<std::string, u32> bits;
    std::string text() const;
    bool parse(const std::string &text, const std::string &operation);
};

u32 user_side(const std::vector<u8> &b, const std::vector<Tagged> &all);
bool mirror(std::vector<u8> &b, Sidecar &side, u32 *changed = nullptr, Known *known = nullptr, u32 *identified = nullptr);
bool unmirror(std::vector<u8> &b, const Sidecar &side, u32 *changed = nullptr);
u32 merge_moves(std::vector<u8> &mine, const std::vector<u8> &base, const std::vector<u8> &theirs, u32 *orders = nullptr);
u32 all_player_led(std::vector<u8> &b);
u32 restore_tags(std::vector<u8> &b, const Sidecar &side);
u32 learn_fought(const std::vector<u8> &b, Known &known);
u32 learn_uids(const std::vector<u8> &b, const std::set<u32> &uids, Known &known);
void knowledge(const std::vector<u8> &b, u32 &total, u32 &seen, u32 &identified);

std::string operation_name(const std::vector<u8> &b);
void set_operation_name(std::vector<u8> &b, const std::string &name);
std::string counterpart(const std::string &operation);          // "..._rus" <-> "..._ger", "_iran" <-> "_iraq"
std::string operation_id(const std::string &file, const std::string &operation);   // "<campaign>:<operation>"
bool safe_file_name(const std::string &name);                    // a bare "<...>.opsave", nothing that leaves the folder
int turn_phase(const std::vector<u8> &b);                         // -1: not found
u32 turns(const std::vector<u8> &b);                              // rows of `frames`
u32 rows_of(const std::vector<u8> &b, const char *table);
bool has_node(const std::vector<u8> &b, const char *name);

// The host's merge, whichever way it has to go: when the other player gave orders and the host none, the host's save
// has no orders table to add to - his save (tags turned back) takes the host's changes instead.
struct MergeResult { u32 cells = 0, orders = 0; bool reversed = false; };
bool merge_turn(std::vector<u8> &mine, const std::vector<u8> &base, const std::vector<u8> &theirs, const Sidecar &side, MergeResult &r);

}  // namespace opsave
}  // namespace fl
