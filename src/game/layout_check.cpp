#include "layout_check.h"
#include <cmath>
#include <cstdio>

namespace fl {

static bool finite3(const float v[3]) { return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]); }
static float len3(const float v[3]) { return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); }

static bool is_rotation(const float r[3][4])
{
    for (int i = 0; i < 3; i++) {
        if (!finite3(r[i]) || std::fabs(len3(r[i]) - 1) > 0.02f) return false;     // unit rows
        for (int j = i + 1; j < 3; j++) {
            float d = r[i][0] * r[j][0] + r[i][1] * r[j][1] + r[i][2] * r[j][2];
            if (std::fabs(d) > 0.02f) return false;                                // at right angles
        }
    }
    // a rotation, not a reflection: the third row is the cross product of the first two
    float cx = r[0][1] * r[1][2] - r[0][2] * r[1][1], cy = r[0][2] * r[1][0] - r[0][0] * r[1][2], cz = r[0][0] * r[1][1] - r[0][1] * r[1][0];
    return cx * r[2][0] + cy * r[2][1] + cz * r[2][2] > 0.9f;
}

LayoutVerdict check_layout(const std::vector<LayoutSample> &units)
{
    LayoutVerdict v;
    v.sampled = (u32)units.size();
    u32 soldiers = 0;
    for (const LayoutSample &u : units) {
        if (!is_rotation(u.rot)) v.bad_rot++;
        bool transposed = true;
        for (int i = 0; i < 3; i++)
            for (int j = 0; j < 3; j++) transposed = transposed && std::fabs(u.inv[i][j] - u.rot[j][i]) < 0.02f;
        if (!transposed) v.bad_inv++;
        if (!finite3(u.pos) || len3(u.pos) > 1e5f) v.bad_pos++;                        // (a map is some km)
        if (!finite3(u.lin) || !finite3(u.ang) || len3(u.lin) > 150 || len3(u.ang) > 60) v.bad_speed++;
        if (u.soldier && u.has_life) {
            soldiers++;
            if (!std::isfinite(u.life) || u.life < -0.01f || u.life > 1.01f) v.bad_life++;
        }
    }
    v.checked = v.sampled >= kLayoutMinUnits;
    auto too_many = [](u32 bad, u32 of) { return of && bad * 5 > of; };
    if (v.checked)
        v.ok = !too_many(v.bad_rot, v.sampled) && !too_many(v.bad_inv, v.sampled) && !too_many(v.bad_pos, v.sampled) &&
               !too_many(v.bad_speed, v.sampled) && !(soldiers >= kLayoutMinUnits / 2 && too_many(v.bad_life, soldiers));
    char t[200];
    sprintf_s(t, "%u units: rotation %u bad, inverse %u, place %u, speeds %u; condition %u of %u soldiers", v.sampled, v.bad_rot,
              v.bad_inv, v.bad_pos, v.bad_speed, v.bad_life, soldiers);
    v.text = t;
    return v;
}

}  // namespace fl