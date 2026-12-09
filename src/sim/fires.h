// Fires on the ground (MiusPlayer fires.cpp; 0BSD, VampyrCat).
//
// The fire manager starts every fire through one routine: start(manager, description, flame effect, smoke effect, a
// number) -> the fire's number. Shells' fires and the spread alike come through it: every 10 s of battle (with the "fire
// wave" option) the manager picks spots around each burning fire with a random generator of its own - seeded differently
// in each game - weighs the ground's flammability there and starts a fire on each. So one game's field burnt end to end
// while another's had a few flames. The host's game now decides where fire burns: a fire on open ground (the
// description ties it to nothing - a shell's, the spread's) that the host's game starts goes to every player, and a
// joining game, which starts none of its own, starts the host's. A fire tied to something (a burning vehicle's) stays
// each game's own.
#pragma once
#include "event_codec.h"
#include <string>
#include <vector>

namespace fl {

static const u32 kFireDescWords = 9;               // the description up to what ties it (+0x24): place, flags, numbers
static const size_t kMaxEffectName = 23;

struct FireStart {
    u32 desc[kFireDescWords] = {};                  // as the game has it, bit for bit (+0x00 place x y z w, +0x10 flags, ...)
    u32 value = 0;                                  // the last argument (a float), bit for bit
    std::string flame, smoke;                       // the effects' names
    bool has_flame = false, has_smoke = false;
    bool operator==(const FireStart &o) const
    {
        return !memcmp(desc, o.desc, sizeof desc) && value == o.value && has_flame == o.has_flame && has_smoke == o.has_smoke &&
               flame == o.flame && smoke == o.smoke;
    }
};

static const u32 kMaxFiresPerMessage = 256;

// Fires the host's game started; the effects' names once per message.
struct FiresMsg {
    std::vector<FireStart> fires;
    template <class S> bool serialize(S &s)
    {
        std::vector<std::string> names;
        auto name_of = [&](const std::string &n) {
            for (size_t i = 0; i < names.size(); i++)
                if (names[i] == n) return (u32)i;
            names.push_back(n);
            return (u32)names.size() - 1;
        };
        std::vector<u32> flame(fires.size()), smoke(fires.size());
        if (!S::reading)
            for (size_t i = 0; i < fires.size(); i++) {
                flame[i] = fires[i].has_flame ? name_of(fires[i].flame) + 1 : 0;
                smoke[i] = fires[i].has_smoke ? name_of(fires[i].smoke) + 1 : 0;
            }
        u32 k = (u32)names.size();
        FL_SER(s.uint(k, 0, 8));
        if (S::reading) names.resize(k);
        for (std::string &n : names) {
            if (n.size() > kMaxEffectName) return false;
            u32 len = (u32)n.size();
            FL_SER(s.uint(len, 0, (u32)kMaxEffectName));
            if (S::reading) n.assign(len, '\0');
            if (len) FL_SER(s.bytes(&n[0], len));
            if (n.find('\0') != std::string::npos) return false;
        }
        u32 count = (u32)fires.size();
        FL_SER(s.uint(count, 1, kMaxFiresPerMessage));
        if (S::reading) { fires.resize(count); flame.resize(count); smoke.resize(count); }
        for (size_t i = 0; i < count; i++) {
            FireStart &f = fires[i];
            for (int w = 0; w < 4; w++) FL_SER(s.u32_(f.desc[w]));                  // place
            FL_SER(s.varuint(f.desc[4]));                                          // flags
            for (u32 w = 5; w < kFireDescWords; w++) FL_SER(s.u32_(f.desc[w]));
            FL_SER(s.u32_(f.value));
            FL_SER(s.uint(flame[i], 0, k));
            FL_SER(s.uint(smoke[i], 0, k));
            if (S::reading) {
                f.has_flame = flame[i] != 0;
                f.has_smoke = smoke[i] != 0;
                if (f.has_flame) f.flame = names[flame[i] - 1];
                if (f.has_smoke) f.smoke = names[smoke[i] - 1];
            }
        }
        return true;
    }
};

// A game's fire manager: the engine's (EngineFires) or a test's.
class IFires {
public:
    virtual ~IFires() {}
    // the fires on open ground this game started since the last call (in order)
    virtual void started(std::vector<FireStart> &out) = 0;
    // on: this game starts no fire of its own on open ground (another game's come through start)
    virtual void follow(bool on) = 0;
    virtual bool start(const FireStart &f) = 0;
};

}  // namespace fl
