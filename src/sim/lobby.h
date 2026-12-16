// The lobby: who is in the game, what the host is setting up, and starting the same battle in every game.
//
// MiusPlayer had two clients for this: the session (in the battle) and a "Joiner" of its own in the menu program, with
// its own Hello/Welcome packets, its own file download (1000-byte pieces asked for one by one) and two players at most;
// a third player could only come in once the battle had begun. When the host started a battle, the joining player's
// menu noticed it from the host's keep-alives, downloaded the description, and only then started its battle.
//
// Here the menu program runs the same session as the battle program (one connection, its reliability, Steam or UDP):
//   * the host's lobby state (mode, versus, who is ready, whether a battle runs) goes to everyone when it changes;
//   * when the host starts a battle, every player whose game is in the menu gets the battle's description - and, for a
//     battle of an operation, the damage the operation's earlier battles left on its ground - and starts the same
//     battle; the host's own battle program starts once they all have it (or after a time limit);
//   * a player who joins while the battle runs gets it from the host's battle program the same way;
//   * a versus player's game turns the description round itself (BattleFile::mirror), as its own copy.
#pragma once
#include "messages.h"
#include <string>
#include <vector>

namespace fl {

enum class LobbyMode : u8 { Skirmish = 0, Mission = 1, Operation = 2 };
const char *mode_word(LobbyMode m);            // "skirmish", "mission", "operation"
bool parse_mode(const std::string &word, LobbyMode &out);

struct LobbyMsg {                    // host -> all, CH_EVENTS: when it changes, and to every player who joins
    LobbyMode mode = LobbyMode::Skirmish;
    bool versus = false;
    bool in_battle = false;          // the host's battle program runs
    u32 epoch = 0;                   // battles started so far
    u64 ready = 0;                   // bit per slot: the player said he is ready
    std::string place;               // what the host set up, for the lobby to show
    template <class S> bool serialize(S &s)
    {
        u32 m = (u32)mode;
        FL_SER(s.uint(m, 0, 2));
        mode = (LobbyMode)m;
        FL_SER(s.boolean(versus));
        FL_SER(s.boolean(in_battle));
        FL_SER(s.u32_(epoch));
        FL_SER(s.u64_(ready));
        FL_SER(s.string(place, 80));
        return true;
    }
};

struct LobbyWishMsg {                // client -> host, CH_EVENTS: on connecting and when it changes
    bool ready = false;
    bool in_battle = false;          // the player's game is a battle program already (it was started into this battle)
    template <class S> bool serialize(S &s)
    {
        FL_SER(s.boolean(ready));
        FL_SER(s.boolean(in_battle));
        return true;
    }
};

struct LobbySideMsg {                // client -> host, CH_EVENTS: on connecting and when it changes
    u32 side = 0;                    // the side's code (kSideGermans, kSideSoviets); 0: as the host sets the battle up
    template <class S> bool serialize(S &s) { FL_SER(s.u32_(side)); return true; }
};

// A player picking his side in a mission (a skirmish's sides are the host's to pick: there the wish is only shown to him -
// turned round, he got the other side and squads he had not picked). The host's battle is set up for the host's side; a joining game plays it as it is
// (together) or turned round (versus, BattleFile::mirror). When the player asks for the side that does not give him,
// the host's game turns its own battle round as it starts - before its battle program reads it - and sends the players
// that one: versus, the player gets the side he asked for and the host the other; together, everyone plays it.
// user / enemy: the battle's sides as set up; wish: the side asked for (0: none). True: turn it round.
bool turn_for_side(bool versus, u32 user, u32 enemy, u32 wish);
u32 parse_side(const std::string &word);           // "germans" / "soviets" (any case) -> the side's code; else 0
const char *side_word(u32 side);                   // "germans", "soviets"; "" for anything else
const char *side_title(u32 side);                  // "Germans", "Soviets"; "As set up" for anything else

struct LaunchMsg {                   // host -> a client in the menu, CH_EVENTS; the files it names come on CH_BULK
    u32 epoch = 0;
    bool versus = false;
    u32 desc_id = 0, extras_id = 0;  // file transfers; extras 0: none
    std::string battle_of;           // the battle's last command-line items: "*:*, 0, 1" or "<campaign>:<operation>, <n>, <turn>"
    template <class S> bool serialize(S &s)
    {
        FL_SER(s.u32_(epoch));
        FL_SER(s.boolean(versus));
        FL_SER(s.u32_(desc_id));
        FL_SER(s.u32_(extras_id));
        FL_SER(s.string(battle_of, 160));
        return true;
    }
};

struct LaunchAckMsg {                // client -> host, CH_EVENTS: the battle's files are here, this game starts it
    u32 epoch = 0;
    bool ok = true;                  // false: it cannot (the description would not turn round, ...)
    template <class S> bool serialize(S &s)
    {
        FL_SER(s.u32_(epoch));
        FL_SER(s.boolean(ok));
        return true;
    }
};

// Every player's FrontLink version, for the lobby to show (a player with an older one sent none: "")
struct HelloMsg {                    // client -> host, CH_EVENTS: on connecting
    std::string version;
    template <class S> bool serialize(S &s) { FL_SER(s.string(version, 15)); return true; }
};
struct VersionsMsg {                 // host -> all, CH_EVENTS: when one changes, and to every player who joins
    struct Entry {
        u32 slot = 0;
        std::string version;
    };
    std::vector<Entry> players;
    template <class S> bool serialize(S &s)
    {
        u32 n = (u32)players.size();
        FL_SER(s.uint(n, 0, 64));
        if (S::reading) players.resize(n);
        for (auto &p : players) {
            FL_SER(s.uint(p.slot, 0, 63));
            FL_SER(s.string(p.version, 15));
        }
        return true;
    }
};

// An operation battle's ground damage files, packed into one transfer.
struct ExtrasPack {
    struct File { std::string name; std::vector<u8> bytes; };
    std::vector<File> files;
    std::vector<u8> pack() const;
    bool unpack(const std::vector<u8> &bytes);    // false on anything malformed or a name that is not a damage file's
    size_t total() const;
};

bool safe_battle_of(const std::string &s);         // what may follow the profile on a battle program's command line
bool safe_extra_name(const std::string &s);        // <campaign>_<operation>_<ground>.damsav2[.prev], no folders
// The battle's identity from a battle program's command line: its last three items ("*:*, 0, 1" when there are none)
std::string battle_of_command_line(const std::string &cl);
// "<campaign>:<operation>" -> the prefix of its damage files, "<campaign>_<operation>_"; "" for "*:*"
std::string extras_prefix(const std::string &battle_of);

}  // namespace fl
