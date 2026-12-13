// The game's programs and files, as the lobby and operations use them:
//   * the player's profile (users\profiles\cur_profile.engcfg, cur_id), files read and written whole;
//   * the battle description every battle program starts from (data\common\shared\config\tacgame_image.cfgpack);
//   * an operation battle's ground damage files (<campaign>_<operation>_<ground>.damsav2[.prev] in the profile);
//   * starting a program the way the game does: starter_x64.exe "root\programs\<program>.progpack, <arguments>";
//   * catching the game's own start of a battle program (base_shell's CreateProcessA), so the host's battle is sent to
//     every player first.
#pragma once
#include "../sim/systems/lobby_system.h"
#include <functional>
#include <string>
#include <vector>

namespace fl {

class HookManager;

const char *const kImagePath = "data\\common\\shared\\config\\tacgame_image.cfgpack";
const char *const kGuestProfile = "mp_guest";

std::string profile_id(const std::string &root);                       // "cloud" when the file does not say
bool read_file(const std::string &path, std::vector<u8> &out, size_t max = 128u << 20);
bool write_file(const std::string &path, const std::vector<u8> &data);   // through a temporary file, then renamed
ExtrasPack collect_extras(const std::string &root, const std::string &profile, const std::string &battle_of);
bool start_program(const std::string &root, const std::string &arguments);   // "root\programs\x.progpack, ..."; "": the menus
std::string local_ip();                                                   // this PC's address on its network

// What a joining game does with the battle it was sent.
class GameLauncher : public ILauncher {
public:
    explicit GameLauncher(const std::string &root) : root_(root) {}
    bool start_battle(const BattleStart &b, std::string &error) override;
    bool started() const { return started_; }
private:
    std::string root_;
    bool started_ = false;
};

// base_shell's CreateProcessA: `before` sees the command line of every program the game starts (on the game's thread);
// what it returns, when not empty, is started instead
bool hook_program_start(HookManager &hooks, std::function<std::string(const char *command_line)> before);
void unhook_program_start();

}  // namespace fl
