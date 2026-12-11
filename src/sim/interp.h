// Snapshot interpolation for one remote unit: up to 8 timestamped transforms; a unit is shown slightly in the past (the
// playout delay) so there is nearly always a snapshot on each side of the time shown. Past the newest snapshot it runs
// on with its last velocities for a short while, then stops.
#pragma once
#include "../net/quant.h"

namespace fl {

class InterpBuffer {
public:
    struct Snapshot { double t; Transform tr; };
    static const int kSize = 8;

    void clear() { count_ = 0; }
    bool empty() const { return count_ == 0; }
    double newest_time() const { return count_ ? at(count_ - 1).t : 0; }

    void push(double t, const Transform &tr)
    {
        if (count_ && t < at(count_ - 1).t) return;       // older: snapshots only move forward
        // the same moment again: the newer word on it. (A paused battle - all of deployment - keeps the clock still: every
        // place sent then has the same time, and up to 0.5.1 all but the first were dropped.)
        if (count_ && t == at(count_ - 1).t) {
            ring_[(head_ + count_ - 1) % kSize].tr = tr;
            return;
        }
        if (count_ == kSize) { head_ = (head_ + 1) % kSize; count_--; }
        ring_[(head_ + count_) % kSize] = { t, tr };
        count_++;
    }

    // extrapolated: set when t is past the newest snapshot (the playout delay was too short for this unit just now)
    bool sample(double t, Transform &out, double max_extrapolate = 0.25, bool *extrapolated = nullptr) const
    {
        if (!count_) return false;
        const Snapshot &first = at(0), &last = at(count_ - 1);
        if (extrapolated) *extrapolated = t > last.t;
        if (t <= first.t) { out = first.tr; return true; }
        if (t >= last.t) {
            float dt = (float)(t - last.t < max_extrapolate ? t - last.t : max_extrapolate);
            out = last.tr;
            out.pos = last.tr.pos + last.tr.lin * dt;
            out.rot = integrate(last.tr.rot, last.tr.ang, dt);
            return true;
        }
        for (int i = 0; i + 1 < count_; i++) {
            const Snapshot &a = at(i), &b = at(i + 1);
            if (t < a.t || t > b.t) continue;
            float f = (float)((t - a.t) / (b.t - a.t));
            out.pos = a.tr.pos + (b.tr.pos - a.tr.pos) * f;
            out.rot = nlerp(a.tr.rot, b.tr.rot, f);
            out.lin = a.tr.lin + (b.tr.lin - a.tr.lin) * f;
            out.ang = a.tr.ang + (b.tr.ang - a.tr.ang) * f;
            out.steer = a.tr.steer + (b.tr.steer - a.tr.steer) * f;
            return true;
        }
        out = last.tr;
        return true;
    }

private:
    const Snapshot &at(int i) const { return ring_[(head_ + i) % kSize]; }
    Snapshot ring_[kSize];
    int head_ = 0, count_ = 0;
};

}  // namespace fl
