// Looking for one of the game's managers (i_trigman, i_fireman ...) by name until it is there: twice a second for the first
// half minute, then every other second - never given up, a big battle takes as long as it takes to load. (Up to 0.5.3 the
// search ended after ten seconds.) end(): found, or it can never be.
#pragma once
#include "abi.h"
#include "gamedb.h"
#include "../core/clock.h"
#include "../core/log.h"
#include <string>

namespace fl {

class ManagerSearch {
public:
    bool due()
    {
        double now = now_seconds();
        if (ended_ || now < next_) return false;
        next_ = now + (tries_ < 60 ? 0.5 : 2.0);
        tries_++;
        return true;
    }
    void not_yet(const char *what)
    {
        if (tries_ == 60) FL_WARN("%s is not there yet after half a minute - still looking", what);
    }
    void end() { ended_ = true; }

private:
    bool ended_ = false;
    int tries_ = 0;
    double next_ = 0;
};

// Why a part of the game counts as unknown, for the log. object null: not searched for.
inline std::string unknown_reason(bool fields, const engine::Object *object, const CodeSite &table)
{
    if (!fields) return "fields missing in the database";
    if (!table.address) return "its function table: " + (table.problem.empty() ? std::string("not found") : table.problem);
    if (object && (const u8 *)object->vtbl != table.address) return "its function table is another one";
    return "some of its code or data is not as expected";
}

}  // namespace fl
