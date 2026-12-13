#include "lobby_system.h"
#include "file_transfer.h"
#include "../session.h"
#include "../../core/log.h"
#include "../../game/battle_file.h"
#include <cctype>
#include <cstring>

namespace fl {

// ---------------------------------------------------------------- lobby.h helpers
bool turn_for_side(bool versus, u32 user, u32 enemy, u32 wish)
{
    if (!wish || !user || !enemy || user == enemy || (wish != user && wish != enemy)) return false;
    return versus ? wish == user : wish == enemy;
}

u32 parse_side(const std::string &word)
{
    std::string w;
    for (char c : word) if (!isspace((unsigned char)c)) w += (char)tolower((unsigned char)c);
    if (w == "germans" || w == "german" || w == "ger") return kSideGermans;
    if (w == "soviets" || w == "soviet" || w == "ussr") return kSideSoviets;
    return 0;
}

const char *side_word(u32 side) { return side == kSideGermans ? "germans" : side == kSideSoviets ? "soviets" : ""; }
const char *side_title(u32 side) { return side == kSideGermans ? "Germans" : side == kSideSoviets ? "Soviets" : "As set up"; }

const char *mode_word(LobbyMode m)
{
    switch (m) {
    case LobbyMode::Mission: return "mission";
    case LobbyMode::Operation: return "operation";
    default: return "skirmish";
    }
}

bool parse_mode(const std::string &w, LobbyMode &out)
{
    for (int i = 0; i < 3; i++)
        if (w == mode_word((LobbyMode)i)) { out = (LobbyMode)i; return true; }
    return false;
}

static void put32(std::vector<u8> &b, u32 v) { for (int i = 0; i < 4; i++) b.push_back((u8)(v >> (8 * i))); }
static bool get32(const std::vector<u8> &b, size_t &at, u32 &v)
{
    if (b.size() - at < 4 || at > b.size()) return false;
    v = b[at] | b[at + 1] << 8 | b[at + 2] << 16 | (u32)b[at + 3] << 24;
    at += 4;
    return true;
}

std::vector<u8> ExtrasPack::pack() const
{
    std::vector<u8> b;
    put32(b, (u32)files.size());
    for (auto &f : files) {
        b.push_back((u8)f.name.size());
        b.insert(b.end(), f.name.begin(), f.name.end());
        put32(b, (u32)f.bytes.size());
        b.insert(b.end(), f.bytes.begin(), f.bytes.end());
    }
    return b;
}

bool ExtrasPack::unpack(const std::vector<u8> &b)
{
    files.clear();
    size_t at = 0;
    u32 n = 0;
    if (!get32(b, at, n) || n > 256) return false;
    size_t total = 0;
    for (u32 i = 0; i < n; i++) {
        if (at >= b.size()) return false;
        size_t len = b[at++];
        if (b.size() - at < len) return false;
        File f;
        f.name.assign((const char *)&b[at], len);
        at += len;
        u32 size = 0;
        if (!safe_extra_name(f.name) || !get32(b, at, size) || b.size() - at < size) return false;
        total += size;
        if (total > (48u << 20)) return false;
        f.bytes.assign(b.begin() + at, b.begin() + at + size);
        at += size;
        files.push_back(std::move(f));
    }
    return at == b.size();
}

size_t ExtrasPack::total() const
{
    size_t t = 0;
    for (auto &f : files) t += f.bytes.size();
    return t;
}

static bool ends_with(const std::string &s, const char *tail)
{
    size_t n = strlen(tail);
    return s.size() >= n && !_stricmp(s.c_str() + s.size() - n, tail);
}

bool safe_extra_name(const std::string &s)
{
    if (s.size() < 9 || s.size() > 120 || s.find("..") != std::string::npos) return false;
    int parts = 0;                    // <campaign>_<operation>_<ground>: two underscores at least
    for (char c : s) {
        if (!isalnum((unsigned char)c) && c != '_' && c != '-' && c != '.') return false;
        if (c == '_') parts++;
    }
    if (parts < 2) return false;
    return ends_with(s, ".damsav2") || ends_with(s, ".damsav2.prev");
}

// "*:*, 0, 1", or "<campaign>:<operation>, <n>, <n>" - names of letters, digits, _ - . and nothing that leaves a folder
bool safe_battle_of(const std::string &s)
{
    if (s == "*:*, 0, 1") return true;
    if (s.empty() || s.size() > 160 || s.find("..") != std::string::npos) return false;
    size_t colon = s.find(':'), c1 = s.find(", "), c2 = c1 == std::string::npos ? c1 : s.find(", ", c1 + 2);
    if (colon == std::string::npos || c1 == std::string::npos || c2 == std::string::npos || colon == 0 || colon + 1 >= c1) return false;
    auto name = [&](size_t a, size_t b) {
        for (size_t i = a; i < b; i++)
            if (!isalnum((unsigned char)s[i]) && s[i] != '_' && s[i] != '-' && s[i] != '.') return false;
        return b > a && s[a] != '.';
    };
    auto number = [&](size_t a, size_t b) {
        if (b <= a || b - a > 6) return false;
        for (size_t i = a; i < b; i++) if (!isdigit((unsigned char)s[i])) return false;
        return true;
    };
    return name(0, colon) && name(colon + 1, c1) && number(c1 + 2, c2) && number(c2 + 2, s.size());
}
static std::string trim(const std::string &s)
{
    size_t a = s.find_first_not_of(" \t\""), b = s.find_last_not_of(" \t\"");
    return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}

std::string battle_of_command_line(const std::string &cl)
{
    std::vector<std::string> items;
    size_t start = 0;
    for (;;) {
        size_t c = cl.find(',', start);
        items.push_back(trim(cl.substr(start, c == std::string::npos ? std::string::npos : c - start)));
        if (c == std::string::npos) break;
        start = c + 1;
    }
    // program, description, profiles folder, profile, then the battle's three
    if (items.size() < 7) return "*:*, 0, 1";
    std::string r = items[items.size() - 3] + ", " + items[items.size() - 2] + ", " + items[items.size() - 1];
    return safe_battle_of(r) ? r : "*:*, 0, 1";
}

std::string extras_prefix(const std::string &battle_of)
{
    std::string op = trim(battle_of.substr(0, battle_of.find(',')));
    if (op.empty() || op.find('*') != std::string::npos || op.find(':') == std::string::npos) return "";
    for (char &c : op) if (c == ':') c = '_';
    return op + "_";
}

// ---------------------------------------------------------------- LobbySystem
static u32 desc_file_id(u32 epoch) { return 0x01000000u | (epoch & 0xffffff); }
static u32 extras_file_id(u32 epoch) { return 0x02000000u | (epoch & 0xffffff); }

void LobbySystem::on_start(Session &s)
{
    if (auto *ft = s.system<FileTransferSystem>())
        ft->listen([this, &s](int from, u32 id, const std::string &, std::vector<u8> &data) {
            if (!s.is_client() || from != kHostSlot || ((id >> 24) != 1 && (id >> 24) != 2)) return;
            if (have_launch_ && !acked_ && (id == launch_.desc_id || id == launch_.extras_id)) {
                files_[id] = data;
                try_launch(s);
                return;
            }
            // a file may be complete before its launch message is (they travel on different channels): kept for it
            early_[id] = data;
            while (early_.size() > 4) early_.erase(early_.begin());
        });
    wish_dirty_ = hello_dirty_ = side_dirty_ = s.is_client();
}

void LobbySystem::on_player_joined(Session &s, int slot, bool)
{
    if (s.is_client()) {
        wish_dirty_ = hello_dirty_ = side_dirty_ = true;
        // a battle this game refused, or had only half of, is over with: the host sends it anew, and its next program
        // counts its battles from 1 again
        if (have_launch_ && !launched_ && launch_at_ < 0) {
            have_launch_ = acked_ = false;
            files_.clear();
            early_.clear();
            error_.clear();
        }
        return;
    }
    s.send_msg(slot, CH_EVENTS, MSG_LOBBY, state_);
    send_versions(s, slot);
}

std::string LobbySystem::version_of(int slot) const
{
    auto it = versions_.find(slot);
    return it == versions_.end() ? std::string() : it->second;
}

void LobbySystem::send_versions(Session &s, int slot)
{
    VersionsMsg m;
    for (auto &v : versions_) m.players.push_back({ (u32)v.first, v.second });
    if (slot == kNoSlot) s.broadcast_msg(CH_EVENTS, MSG_VERSIONS, m);
    else s.send_msg(slot, CH_EVENTS, MSG_VERSIONS, m);
}

void LobbySystem::on_player_left(Session &s, int slot)
{
    if (!s.is_host()) return;
    in_menu_.erase(slot);
    waiting_.erase(slot);
    cannot_.erase(slot);
    wish_seen_.erase(slot);
    side_wish_.erase(slot);
    if (versions_.erase(slot)) versions_dirty_ = true;
    if (slot < 64 && (state_.ready >> slot & 1)) {
        state_.ready &= ~(1ull << slot);
        dirty_ = true;
    }
}

bool LobbySystem::on_message(Session &s, int from, const ReceivedMessage &m)
{
    switch (m.type) {
    case MSG_LOBBY: {
        LobbyMsg msg;
        if (!s.is_client() || from != kHostSlot || !decode(m.data, msg)) return true;
        state_ = msg;
        heard_ = true;
        s.set_versus(msg.versus);
        return true;
    }
    case MSG_LOBBY_WISH: {
        LobbyWishMsg w;
        if (!s.is_host() || from <= 0 || from >= 64 || !decode(m.data, w)) return true;
        u64 bit = 1ull << from;
        u64 ready = w.ready ? state_.ready | bit : state_.ready & ~bit;
        if (ready != state_.ready) { state_.ready = ready; dirty_ = true; }
        bool was_menu = in_menu_.count(from) > 0;
        if (w.in_battle) in_menu_.erase(from);
        else in_menu_.insert(from);
        // a player in the menu who arrives while a battle is on: he gets it (only once per battle)
        if (!w.in_battle && !was_menu && have_battle_) send_battle(s, from);
        return true;
    }
    case MSG_LAUNCH: {
        LaunchMsg l;
        if (!s.is_client() || from != kHostSlot || !decode(m.data, l)) return true;
        if (battle_program_ || launched_ || (have_launch_ && l.epoch <= launch_.epoch)) return true;
        if (!safe_battle_of(l.battle_of)) { error_ = "The host's battle has an unexpected name."; return true; }
        launch_ = l;
        have_launch_ = true;
        acked_ = false;
        my_ready_ = false;           // (it was for this battle; the host has cleared it too)
        files_.clear();
        for (u32 id : { l.desc_id, l.extras_id }) {
            auto e = early_.find(id);
            if (id && e != early_.end()) { files_[id] = std::move(e->second); early_.erase(e); }
        }
        try_launch(s);
        return true;
    }
    case MSG_LOBBY_SIDE: {
        LobbySideMsg w;
        if (!s.is_host() || from <= 0 || from >= 64 || !decode(m.data, w)) return true;
        u32 side = w.side == kSideGermans || w.side == kSideSoviets ? w.side : 0;
        u32 was = side_wish(from);
        if (side) side_wish_[from] = side;
        else side_wish_.erase(from);
        s.set_player_wanted_side(from, side);
        if (side != was) FL_INFO("lobby: %s asks to play %s", s.player_name(from).c_str(), side ? side_title(side) : "the side as set up");
        return true;
    }
    case MSG_HELLO: {
        HelloMsg h;
        if (!s.is_host() || from <= 0 || from >= 64 || !decode(m.data, h)) return true;
        std::string v;
        for (char c : h.version) if (isalnum((unsigned char)c) || c == '.' || c == '-') v += c;     // a version, nothing else
        if (versions_[from] != v) { versions_[from] = v; versions_dirty_ = true; }
        return true;
    }
    case MSG_VERSIONS: {
        VersionsMsg vm;
        if (!s.is_client() || from != kHostSlot || !decode(m.data, vm)) return true;
        versions_.clear();
        for (auto &e : vm.players) versions_[(int)e.slot] = e.version;
        return true;
    }
    case MSG_LAUNCH_ACK: {
        LaunchAckMsg a;
        if (!s.is_host() || !decode(m.data, a) || a.epoch != state_.epoch) return true;
        waiting_.erase(from);
        if (!a.ok) {
            refused_++;
            cannot_.insert(from);
            FL_WARN("lobby: %s cannot start the battle", s.player_name(from).c_str());
        }
        return true;
    }
    }
    return false;
}

void LobbySystem::set_mode(Session &s, LobbyMode m)
{
    if (!s.is_host() || state_.mode == m) return;
    state_.mode = m;
    dirty_ = true;
}

void LobbySystem::set_versus(Session &s, bool v)
{
    if (!s.is_host() || state_.versus == v) return;
    state_.versus = v;
    s.set_versus(v);
    dirty_ = true;
}

void LobbySystem::set_place(Session &s, const std::string &place)
{
    if (!s.is_host() || state_.place == place.substr(0, 80)) return;
    state_.place = place.substr(0, 80);
    dirty_ = true;
}

void LobbySystem::start_battle(Session &s, std::vector<u8> desc, const ExtrasPack &extras, const std::string &battle_of)
{
    if (!s.is_host()) return;
    state_.epoch++;
    state_.in_battle = true;
    state_.ready = 0;
    dirty_ = true;
    desc_ = std::move(desc);
    extras_ = extras;
    battle_of_ = safe_battle_of(battle_of) ? battle_of : "*:*, 0, 1";
    have_battle_ = true;
    waiting_.clear();
    cannot_.clear();
    for (int slot : in_menu_) send_battle(s, slot);
    FL_INFO("lobby: battle %u (%s), %zu KB, sent to %zu players", state_.epoch, battle_of_.c_str(),
            (desc_.size() + extras_.total()) / 1024, in_menu_.size());
}

void LobbySystem::send_battle(Session &s, int slot)
{
    auto *ft = s.system<FileTransferSystem>();
    if (!ft) return;
    LaunchMsg l;
    l.epoch = state_.epoch;
    l.versus = state_.versus;
    l.desc_id = desc_file_id(state_.epoch);
    l.battle_of = battle_of_;
    ft->send_file(s, slot, l.desc_id, "tacgame_image.cfgpack", desc_);
    if (!extras_.files.empty()) {
        l.extras_id = extras_file_id(state_.epoch);
        ft->send_file(s, slot, l.extras_id, "extras", extras_.pack());
    }
    s.send_msg(slot, CH_EVENTS, MSG_LAUNCH, l);
    if (!battle_program_) waiting_.insert(slot);
}

std::vector<int> LobbySystem::waiting_for() const { return std::vector<int>(waiting_.begin(), waiting_.end()); }

void LobbySystem::set_side(Session &s, u32 side)
{
    if (side != kSideGermans && side != kSideSoviets) side = 0;
    if (my_side_ == side) return;
    my_side_ = side;
    side_dirty_ = s.is_client();
}

u32 LobbySystem::side_wish(int slot) const
{
    if (slot != kNoSlot) {
        auto it = side_wish_.find(slot);
        return it == side_wish_.end() ? 0 : it->second;
    }
    return side_wish_.empty() ? 0 : side_wish_.begin()->second;     // the first player's (by slot) decides
}

int LobbySystem::side_asker() const { return side_wish_.empty() ? kNoSlot : side_wish_.begin()->first; }

void LobbySystem::set_ready(Session &s, bool ready)
{
    if (!s.is_client() || my_ready_ == ready) return;
    my_ready_ = ready;
    wish_dirty_ = true;
}

int LobbySystem::receiving(Session &s) const
{
    if (!have_launch_) return -1;
    auto *ft = s.system<FileTransferSystem>();
    u64 done = 0, size = 0;
    for (u32 id : { launch_.desc_id, launch_.extras_id }) {
        if (!id) continue;
        auto it = files_.find(id);
        if (it != files_.end()) { done += it->second.size(); size += it->second.size(); continue; }
        FileTransferSystem::Progress p;
        if (ft && ft->receiving(kHostSlot, id, &p)) { done += p.done; size += p.size; }
        else size += 1;           // not begun yet
    }
    return size ? (int)(done * 100 / size) : 0;
}

void LobbySystem::try_launch(Session &s)
{
    if (!have_launch_ || acked_ || !files_.count(launch_.desc_id) || (launch_.extras_id && !files_.count(launch_.extras_id))) return;
    acked_ = true;
    start_ = BattleStart();
    start_.epoch = launch_.epoch;
    start_.versus = launch_.versus;
    start_.desc = std::move(files_[launch_.desc_id]);
    start_.battle_of = launch_.battle_of;
    bool ok = true;
    if (launch_.versus && !BattleFile::mirror(start_.desc)) { ok = false; error_ = "The battle could not be prepared for your side."; }
    if (ok && launch_.extras_id && !start_.extras.unpack(files_[launch_.extras_id])) { ok = false; error_ = "The battle's ground arrived damaged."; }
    files_.clear();
    LaunchAckMsg a;
    a.epoch = launch_.epoch;
    a.ok = ok;
    s.send_msg(kHostSlot, CH_EVENTS, MSG_LAUNCH_ACK, a);
    if (ok) launch_at_ = s.now() + 0.5;          // the answer leaves before this game's program changes
    FL_INFO("lobby: battle %u is here (%s)%s", launch_.epoch, launch_.battle_of.c_str(), ok ? "" : " - cannot be started");
}

void LobbySystem::net_tick(Session &s, double now)
{
    if (s.is_host() && dirty_) {
        dirty_ = false;
        s.broadcast_msg(CH_EVENTS, MSG_LOBBY, state_);
    }
    if (s.is_host() && version_of(kHostSlot) != version_) {
        versions_[kHostSlot] = version_;
        versions_dirty_ = true;
    }
    if (s.is_host() && versions_dirty_) {
        versions_dirty_ = false;
        send_versions(s, kNoSlot);
    }
    if (s.is_host() && s.server()) s.server()->set_game_info((u8)state_.mode, state_.versus, state_.in_battle, state_.place);
    if (!s.is_client()) return;
    if (hello_dirty_ && s.connected()) {
        hello_dirty_ = false;
        HelloMsg h;
        h.version = version_;
        s.send_msg(kHostSlot, CH_EVENTS, MSG_HELLO, h);
    }
    if (wish_dirty_ && s.connected()) {
        wish_dirty_ = false;
        LobbyWishMsg w;
        w.ready = my_ready_;
        w.in_battle = battle_program_;
        s.send_msg(kHostSlot, CH_EVENTS, MSG_LOBBY_WISH, w);
    }
    if (side_dirty_ && s.connected()) {
        side_dirty_ = false;
        LobbySideMsg m;
        m.side = my_side_;
        s.send_msg(kHostSlot, CH_EVENTS, MSG_LOBBY_SIDE, m);
    }
    if (launch_at_ >= 0 && now >= launch_at_) {
        launch_at_ = -1;
        std::string why;
        launched_ = !launcher_ || launcher_->start_battle(start_, why);
        if (!launched_) error_ = why.empty() ? "Could not start the battle." : why;
    }
}

}  // namespace fl
