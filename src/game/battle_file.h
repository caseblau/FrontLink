// The battle description (tacgame_image.cfgpack): the engine's binary config format AZCF. Ported from MiusPlayer's
// image.h (0BSD, VampyrCat) with every read bounds-checked - the file may come from another PC.
//
//   header:  'AZCF', node count, node table offset
//   node:    name[0x20], u32 type (1 struct, 2 table), columns, rows, type string offset, data offset   (0x80 bytes)
//   struct:  rows of cell[0x20] + field name[0x20];   table: rows of `columns` cells
//   cell:    u32 value (or length), u32 string offset, u32, u32, u32 kind (2 string, 4 number, 6 number list)
//
// What multiplayer needs:
//   i_gamespec:gamespec  user_side / enemy_side   four-character side codes ('USSR', 'GER')
//   squads               a row per squad: id in column 1, its side code and its command tag ('USER': the player's)
//   units                a row per soldier or vehicle, "i_techn:tec_<id>" / "i_human:hum_<id>", in squad (id & ~0x1f);
//                        its model in column 2
#pragma once
#include "../core/types.h"
#include <string>
#include <unordered_map>
#include <vector>

namespace fl {

static const u32 kTagUser = 0x52455355, kTagEnemy = 0x4d454e45;        // 'USER', 'ENEM'
static const u32 kSideGermans = 0x00524547, kSideSoviets = 0x52535355;  // 'GER', 'USSR'

struct BattleUnit {
    u32 side = 0;      // side code of its squad
    u32 tag = 0;       // command tag of its squad ('USER' = this file's player)
    std::string model; // "opel_blitz_36"
};

// Supply trucks do not survive another game's saved state: the game crashes in its renderer soon after (MiusPlayer, seen in
// operation battles). They are followed by their position only.
bool position_only_model(const std::string &model);

class BattleFile {
public:
    bool parse(const std::vector<u8> &bytes);
    bool load(const char *path);

    u32 user_side = 0, enemy_side = 0;
    std::unordered_map<EntityKey, BattleUnit> units;

    u32 side_of(EntityKey k) const
    {
        auto it = units.find(k);
        return it == units.end() ? 0 : it->second.side;
    }

    // The description for a player commanding the host's opponent: the opponent's squads get 'USER', the host's 'ENEM',
    // the two side fields change places. Unit and squad ids stay, so both games name every object alike.
    static bool mirror(std::vector<u8> &bytes);

    // An operation's turn is carried out with both sides player-led (opsave::all_player_led). A battle made before the
    // tags went back has the opponent's squads under 'USER' too: this file's player would command both sides. They become
    // 'ENEM'. Returns how many squads that were (0: nothing changed).
    static u32 opponent_not_user(std::vector<u8> &bytes);

    // A number field of a struct node in any AZCF file (the profile's ccombat.cfgpack: "i_opgame:opgame", "hour"):
    // false when the node, the field or a number there is missing.
    static bool get_number(const std::vector<u8> &bytes, const char *node, const char *field, u32 &out);
    static bool set_number(std::vector<u8> &bytes, const char *node, const char *field, u32 value);
};

const char *side_name(u32 code);

}  // namespace fl
