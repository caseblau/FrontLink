// The game's steam_api64.dll, as FrontLink uses it: networking messages (the transport) and friends' rich presence
// (finding a host). The game loads and starts Steam itself and runs its callbacks every frame; nothing is linked here,
// every function is looked up by name, and one missing export leaves Steam off (UDP still works).
#pragma once
#include "../net/steam.h"
#include <deque>
#include <mutex>
#include <string>
#include <vector>

namespace fl {

class SteamApi : public ISteamMessages, public ISteamPresence {
public:
    ~SteamApi() override { unload(); }
    // program: what Steam starts for a friend who chooses "Join game", e.g. root\programs\opgame.progpack
    bool load(const std::string &program);
    void unload();               // callbacks out, presence cleared (before the module goes)
    bool ready() const { return ready_; }
    u32 app_id() const { return app_; }

    // ISteamMessages
    u64 self_id() const override { return me_; }
    bool send(u64 to, const u8 *data, size_t size) override;
    int receive(u64 &from, u8 *buf, size_t cap) override;
    bool next_request(u64 &who) override;
    bool accept(u64 who) override;
    void close(u64 who) override;

    // ISteamPresence
    std::string my_name() override;
    void announce(const std::string &what) override;
    std::vector<SteamHost> hosts() override;
    bool take_join_request(u64 &host) override;
    bool can_invite() override;
    bool invite() override;

    // from the callbacks (Steam's callback thread is the game's frame thread; locked anyway)
    void on_session_request(const void *param);
    void on_session_failed(const void *param);
    void on_join_requested(const void *param);

private:
    void identity(u64 id, u8 out[136]) const;
    bool ready_ = false;
    u64 me_ = 0;
    u32 app_ = 0;
    std::string program_, announced_ = "-";
    void *friends_ = nullptr, *user_ = nullptr, *utils_ = nullptr, *messages_ = nullptr, *net_utils_ = nullptr;
    struct Fn;
    Fn *fn_ = nullptr;
    struct Received { u64 from; std::vector<u8> bytes; };
    std::deque<Received> inbox_;
    std::mutex lock_;
    std::deque<u64> requests_;
    u64 join_request_ = 0;
    std::vector<SteamHost> hosts_;
    double hosts_at_ = -10, asked_at_ = -10;
};

}  // namespace fl
