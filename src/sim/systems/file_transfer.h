// Files between games: the battle description, an operation save, the damage files of earlier battles (MiusPlayer's
// "extras", up to 48 MB). MiusPlayer fetched them with its own request/response loop of 1000-byte pieces, outside its
// other reliability code; here a file is a sequence of reliable messages on the bulk channel, paced by the connection's
// window and rate like everything else, and a big file never delays orders or shots (they use another channel).
#pragma once
#include "../system.h"
#include "../messages.h"
#include <functional>
#include <map>
#include <string>

namespace fl {

struct FileBeginMsg {
    u32 id = 0;
    std::string name;
    u32 size = 0;
    u64 hash = 0;              // fnv64 of the whole file
    template <class S> bool serialize(S &s)
    {
        FL_SER(s.u32_(id));
        FL_SER(s.string(name, 120));
        FL_SER(s.uint(size, 0, 128u << 20));
        FL_SER(s.u64_(hash));
        return true;
    }
};

struct FileChunkMsg {
    u32 id = 0, offset = 0;
    std::vector<u8> data;
    template <class S> bool serialize(S &s)
    {
        FL_SER(s.u32_(id));
        FL_SER(s.uint(offset, 0, 128u << 20));
        FL_SER(s.blob(data, 16384));
        return true;
    }
};

class FileTransferSystem : public ISystem {
public:
    struct Progress { u32 done = 0, size = 0; };
    using Completed = std::function<void(int from, u32 id, const std::string &name, std::vector<u8> &data)>;

    const char *name() const override { return "files"; }
    void on_player_left(Session &, int slot) override;
    bool on_message(Session &s, int from, const ReceivedMessage &m) override;
    void net_tick(Session &s, double now) override;

    void send_file(Session &s, int slot, u32 id, const std::string &name, std::vector<u8> data);
    bool sending(int slot, u32 id, Progress *p = nullptr) const;
    bool receiving(int from, u32 id, Progress *p = nullptr) const;
    Completed on_completed;
    void listen(Completed fn) { listeners_.push_back(std::move(fn)); }      // more takers: each sees every file

    static const size_t kChunk = 8192;      // 8 fragments of the bulk channel

private:
    struct Outgoing { u32 id; std::string name; std::vector<u8> data; u32 offset = 0; bool begun = false; };
    struct Incoming { std::string name; std::vector<u8> data; u32 size = 0, received = 0; u64 hash = 0; };
    // what one player may have on the way to this game at once (a joined player could otherwise make it allocate any amount)
    static const size_t kMaxIncoming = 6;
    static const u64 kMaxIncomingBytes = 200ull << 20;
    std::map<int, std::vector<Outgoing>> out_;
    std::map<std::pair<int, u32>, Incoming> in_;
    std::vector<Completed> listeners_;
    void notify(int from, u32 id, const std::string &name, std::vector<u8> &data);
};

}  // namespace fl
