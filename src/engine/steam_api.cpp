#include "steam_api.h"
#include "../core/clock.h"
#include "../core/log.h"
#include "../net/endpoint.h"
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstring>

namespace fl {

namespace {

// Steam's CCallbackBase, laid out as steam_api.h declares it (vptr, u8 flags at +8, int callback id at +12).
// Both Run overloads do the same, so the order MSVC gives overloaded virtuals does not matter.
class CallbackBase {
public:
    virtual void Run(void *param) = 0;
    virtual void Run(void *param, bool io_failure, u64 call) = 0;
    virtual int GetCallbackSizeBytes() = 0;
protected:
    u8 flags_ = 0;
    int id_ = 0;
};

SteamApi *g_api = nullptr;

class Callback : public CallbackBase {
public:
    Callback(void (SteamApi::*fn)(const void *), int size) : fn_(fn), size_(size) {}
    void Run(void *param) override { if (g_api && param) (g_api->*fn_)(param); }
    void Run(void *param, bool, u64) override { Run(param); }
    int GetCallbackSizeBytes() override { return size_; }
private:
    void (SteamApi::*fn_)(const void *);
    int size_;
};

// callback ids: k_iSteamNetworkingMessagesCallbacks (1250) + 1 / + 2; k_iSteamFriendsCallbacks (300) + 37
const int kSessionRequest = 1251, kSessionFailed = 1252, kJoinRequested = 337;
Callback g_cb_request(&SteamApi::on_session_request, 136);
Callback g_cb_failed(&SteamApi::on_session_failed, 696);
Callback g_cb_join(&SteamApi::on_join_requested, 8 + 256);

const int kSendUnreliable = 0, kSendNoNagle = 1, kSendAutoRestart = 32;
const int kFriendsImmediate = 0x04;
const int kIdentitySteamId = 16;

}  // namespace

struct SteamApi::Fn {
    void (*register_cb)(void *, int);
    void (*unregister_cb)(void *);
    int (*send)(void *, const void *, const void *, u32, int, int);
    int (*receive)(void *, int, void **, int);
    bool (*accept)(void *, const void *);
    bool (*close)(void *, const void *);
    void (*release)(void *);
    void (*set_id)(void *, u64);
    void (*relay)(void *);
    const char *(*persona)(void *);
    bool (*set_presence)(void *, const char *, const char *);
    const char *(*friend_presence)(void *, u64, const char *);
    void (*request_presence)(void *, u64);
    int (*friend_count)(void *, int);
    u64 (*friend_at)(void *, int, int);
    const char *(*friend_name)(void *, u64);
    bool (*friend_game)(void *, u64, void *);
    u64 (*steam_id)(void *);
    u32 (*app_id)(void *);
    void (*invite_dialog)(void *, const char *);          // optional: an older steam_api64.dll lacks it
};

bool SteamApi::load(const std::string &program)
{
    if (ready_) return true;
    HMODULE dll = GetModuleHandleA("steam_api64.dll");
    if (!dll) { FL_INFO("steam: steam_api64.dll is not loaded - no Steam players (UDP only)"); return false; }
    fn_ = new Fn();
    bool ok = true;
    auto get = [&](const char *name) {
        FARPROC p = GetProcAddress(dll, name);
        if (!p) { FL_WARN("steam: no export %s - Steam off", name); ok = false; }
        return (void *)p;
    };
#define FL_GET(field, name) *(void **)&fn_->field = get(name)
    void *(*acc_friends)() = nullptr, *(*acc_user)() = nullptr, *(*acc_utils)() = nullptr, *(*acc_msgs)() = nullptr,
         *(*acc_net_utils)() = nullptr;
    *(void **)&acc_friends = get("SteamAPI_SteamFriends_v017");
    *(void **)&acc_user = get("SteamAPI_SteamUser_v021");
    *(void **)&acc_utils = get("SteamAPI_SteamUtils_v010");
    *(void **)&acc_msgs = get("SteamAPI_SteamNetworkingMessages_SteamAPI_v002");
    *(void **)&acc_net_utils = get("SteamAPI_SteamNetworkingUtils_SteamAPI_v004");
    FL_GET(register_cb, "SteamAPI_RegisterCallback");
    FL_GET(unregister_cb, "SteamAPI_UnregisterCallback");
    FL_GET(send, "SteamAPI_ISteamNetworkingMessages_SendMessageToUser");
    FL_GET(receive, "SteamAPI_ISteamNetworkingMessages_ReceiveMessagesOnChannel");
    FL_GET(accept, "SteamAPI_ISteamNetworkingMessages_AcceptSessionWithUser");
    FL_GET(close, "SteamAPI_ISteamNetworkingMessages_CloseSessionWithUser");
    FL_GET(release, "SteamAPI_SteamNetworkingMessage_t_Release");
    FL_GET(set_id, "SteamAPI_SteamNetworkingIdentity_SetSteamID64");
    FL_GET(relay, "SteamAPI_ISteamNetworkingUtils_InitRelayNetworkAccess");
    FL_GET(persona, "SteamAPI_ISteamFriends_GetPersonaName");
    FL_GET(set_presence, "SteamAPI_ISteamFriends_SetRichPresence");
    FL_GET(friend_presence, "SteamAPI_ISteamFriends_GetFriendRichPresence");
    FL_GET(request_presence, "SteamAPI_ISteamFriends_RequestFriendRichPresence");
    FL_GET(friend_count, "SteamAPI_ISteamFriends_GetFriendCount");
    FL_GET(friend_at, "SteamAPI_ISteamFriends_GetFriendByIndex");
    FL_GET(friend_name, "SteamAPI_ISteamFriends_GetFriendPersonaName");
    FL_GET(friend_game, "SteamAPI_ISteamFriends_GetFriendGamePlayed");
    FL_GET(steam_id, "SteamAPI_ISteamUser_GetSteamID");
    FL_GET(app_id, "SteamAPI_ISteamUtils_GetAppID");
#undef FL_GET
    *(void **)&fn_->invite_dialog = (void *)GetProcAddress(dll, "SteamAPI_ISteamFriends_ActivateGameOverlayInviteDialogConnectString");
    if (!ok) { delete fn_; fn_ = nullptr; return false; }
    friends_ = acc_friends();
    user_ = acc_user();
    utils_ = acc_utils();
    messages_ = acc_msgs();
    net_utils_ = acc_net_utils();
    if (!friends_ || !user_ || !utils_ || !messages_ || !net_utils_) {
        FL_INFO("steam: Steam is not running - no Steam players (UDP only)");
        delete fn_; fn_ = nullptr;
        return false;
    }
    me_ = fn_->steam_id(user_);
    app_ = fn_->app_id(utils_);
    if (!me_) { delete fn_; fn_ = nullptr; return false; }
    program_ = program;
    g_api = this;
    fn_->register_cb(&g_cb_request, kSessionRequest);
    fn_->register_cb(&g_cb_failed, kSessionFailed);
    fn_->register_cb(&g_cb_join, kJoinRequested);
    fn_->relay(net_utils_);               // start finding relays now, not on the first player's datagram
    ready_ = true;
    FL_INFO("steam: ready, user %llu, app %u", (unsigned long long)me_, app_);
    return true;
}

void SteamApi::unload()
{
    if (!ready_) return;
    announce("");
    fn_->unregister_cb(&g_cb_request);
    fn_->unregister_cb(&g_cb_failed);
    fn_->unregister_cb(&g_cb_join);
    inbox_.clear();
    g_api = nullptr;
    ready_ = false;
    delete fn_;
    fn_ = nullptr;
}

void SteamApi::identity(u64 id, u8 out[136]) const
{
    memset(out, 0, 136);
    fn_->set_id(out, id);
}

bool SteamApi::send(u64 to, const u8 *data, size_t size)
{
    if (!ready_) return false;
    alignas(8) u8 who[136];
    identity(to, who);
    return fn_->send(messages_, who, data, (u32)size, kSendUnreliable | kSendNoNagle | kSendAutoRestart, 0) == 1;
}

int SteamApi::receive(u64 &from, u8 *buf, size_t cap)
{
    if (!ready_) return -1;
    if (inbox_.empty()) {
        void *msgs[32];
        int n = fn_->receive(messages_, 0, msgs, 32);
        for (int i = 0; i < n; i++) {
            const u8 *m = (const u8 *)msgs[i];
            const u8 *data = *(const u8 *const *)m;
            int size = *(const int *)(m + 8);
            int type = *(const int *)(m + 16);            // SteamNetworkingMessage_t::m_identityPeer at +16
            u64 id = *(const u64 *)(m + 24);
            if (type == kIdentitySteamId && data && size > 0) inbox_.push_back({ id, std::vector<u8>(data, data + size) });
            fn_->release(msgs[i]);
        }
    }
    while (!inbox_.empty()) {
        Received r = std::move(inbox_.front());
        inbox_.pop_front();
        if (r.bytes.size() > cap) continue;
        from = r.from;
        memcpy(buf, r.bytes.data(), r.bytes.size());
        return (int)r.bytes.size();
    }
    return -1;
}

bool SteamApi::next_request(u64 &who)
{
    std::lock_guard<std::mutex> g(lock_);
    if (requests_.empty()) return false;
    who = requests_.front();
    requests_.pop_front();
    return true;
}

bool SteamApi::accept(u64 who)
{
    if (!ready_) return false;
    alignas(8) u8 id[136];
    identity(who, id);
    return fn_->accept(messages_, id);
}

void SteamApi::close(u64 who)
{
    if (!ready_) return;
    alignas(8) u8 id[136];
    identity(who, id);
    fn_->close(messages_, id);
}

void SteamApi::on_session_request(const void *param)
{
    const u8 *p = (const u8 *)param;          // SteamNetworkingIdentity: type at +0, Steam id at +8
    if (*(const int *)p != kIdentitySteamId) return;
    std::lock_guard<std::mutex> g(lock_);
    if (requests_.size() < 64) requests_.push_back(*(const u64 *)(p + 8));
}

void SteamApi::on_session_failed(const void *param)
{
    const u8 *p = (const u8 *)param;          // SteamNetConnectionInfo_t: the peer's identity first
    FL_WARN("steam: session with %llu failed", (unsigned long long)*(const u64 *)(p + 8));
}

void SteamApi::on_join_requested(const void *param)
{
    char connect[257] = {};
    memcpy(connect, (const u8 *)param + 8, 256);
    u64 host = 0;
    if (parse_join(connect, host)) {
        std::lock_guard<std::mutex> g(lock_);
        join_request_ = host;
        FL_INFO("steam: join %llu, chosen in Steam", (unsigned long long)host);
    }
}

bool SteamApi::can_invite() { return ready_ && fn_->invite_dialog && !announced_.empty() && announced_ != "-"; }

bool SteamApi::invite()
{
    if (!can_invite()) return false;
    fn_->invite_dialog(friends_, connect_text(program_, me_).c_str());
    FL_INFO("steam: invite dialog opened");
    return true;
}

std::string SteamApi::my_name()
{
    const char *n = ready_ ? fn_->persona(friends_) : nullptr;
    return n ? n : "";
}

void SteamApi::announce(const std::string &what)
{
    if (!ready_ || what == announced_) return;
    announced_ = what;
    fn_->set_presence(friends_, kPresenceKey, presence_text(kProtocolVersion, what).c_str());
    fn_->set_presence(friends_, "connect", what.empty() ? "" : connect_text(program_, me_).c_str());
    FL_INFO("steam: %s", what.empty() ? "not hosting" : ("friends see a " + what + " to join").c_str());
}

std::vector<SteamHost> SteamApi::hosts()
{
    if (!ready_) return {};
    double now = now_seconds();
    if (now - hosts_at_ < 1.0) return hosts_;
    hosts_at_ = now;
    bool ask = now - asked_at_ >= 5.0;
    if (ask) asked_at_ = now;
    hosts_.clear();
    int n = fn_->friend_count(friends_, kFriendsImmediate);
    for (int i = 0; i < n && i < 2000; i++) {
        u64 id = fn_->friend_at(friends_, i, kFriendsImmediate);
        alignas(8) u8 game[24] = {};          // FriendGameInfo_t: CGameID (u64; app id in its low 24 bits) first
        if (!id || !fn_->friend_game(friends_, id, game) || (*(u64 *)game & 0xffffff) != app_) continue;
        const char *text = fn_->friend_presence(friends_, id, kPresenceKey);
        SteamHost h;
        if (!parse_presence(text, kProtocolVersion, h.what)) {
            if (ask && (!text || !*text)) fn_->request_presence(friends_, id);
            continue;
        }
        h.id = id;
        const char *name = fn_->friend_name(friends_, id);
        h.name = name ? name : "";
        hosts_.push_back(h);
    }
    return hosts_;
}

bool SteamApi::take_join_request(u64 &host)
{
    std::lock_guard<std::mutex> g(lock_);
    if (!join_request_) return false;
    host = join_request_;
    join_request_ = 0;
    return true;
}

}  // namespace fl
