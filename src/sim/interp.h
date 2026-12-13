// One remote unit's last places, and the one it is shown at (ported from MiusPlayer 2.8, session.cpp session_sim_step).
//   In the battle a place counts by its owner's battle time (PlayClock / ShownTime); outside it the battle clock stands
//   still and the time of arrival is used, a tenth of a second behind.
//   Between two places: blended. Past the newest: on with its last speed for a while, then it stands. Its rotation is
//   never guessed ahead (MiusPlayer; the engine keeps a unit's turning speed about the unit's own axes).
#pragma once
#include "../net/quant.h"

namespace fl {

struct InterpTimes {
    bool battle = false;            // by the owner's battle time; false: by arrival
    double play = 0;                // the battle time shown
    double now = 0;                 // this PC's time
    double gap = 0.6;               // two places further apart are not blended: the unit stood still in between
    double run_on = 0.4;            // how long it goes on past its newest place
    double interval = 0.033;        // battle seconds between two messages
};

struct InterpShown {
    Transform t;
    bool moving = true;             // false: it stands (nothing new for longer than run_on)
    bool still = false;             // its owner has it standing: neither moved nor turned between its two newest places
    bool ahead = false;             // past its newest place (guessed on)
};

class InterpBuffer {
public:
    static const int kSize = 8;

    void clear() { count_ = 0; }
    bool empty() const { return count_ == 0; }

    // sim: the owner's battle time of this place, < 0 outside the running battle; now: this PC's time of arrival
    void push(double sim, double now, const Transform &tr)
    {
        if (count_) {
            Snapshot &last = ring_[(head_ + count_ - 1) % kSize];
            if (sim >= 0 && last.sim >= 0) {
                if (sim < last.sim) return;                              // overtaken on the way
                if (sim == last.sim) { last = { sim, now, tr }; return; }
            } else if (now - last.now <= 0.004) { last = { sim, now, tr }; return; }   // the same step: the newer word on it
        }
        if (count_ == kSize) { head_ = (head_ + 1) % kSize; count_--; }
        ring_[(head_ + count_) % kSize] = { sim, now, tr };
        count_++;
    }

    bool sample(const InterpTimes &q, InterpShown &out) const
    {
        if (!count_) return false;
        const Snapshot &newest = at(count_ - 1);
        out = InterpShown();
        if (q.battle && newest.sim < 0) {                                // its newest place is from before the battle: there
            out.t = newest.tr;
            stand(out);
            return true;
        }
        const bool sim = q.battle;
        const double t = sim ? q.play : q.now - 0.10;
        auto when = [sim](const Snapshot &s) { return sim ? s.sim : s.now; };
        int j = 0;                                                       // the later place of the pair around t (0: none)
        double ta = 0, tb = when(newest);
        for (int i = count_ - 1; i >= 1; i--) {
            if (sim && at(i - 1).sim < 0) break;
            double wa = when(at(i - 1));
            const double wb = when(at(i));
            // a unit that stood still was last sent seconds ago: it set off just before the next place
            if (wb - wa >= q.gap) wa = wb - (std::min)((std::max)(q.interval, 0.03), q.gap / 2);
            if (t >= wa || i == 1) { j = i; ta = wa; tb = wb; break; }
        }
        const Transform &b = j ? at(j).tr : newest.tr, &a = j ? at(j - 1).tr : b;
        out.t = b;
        if (j && t < tb && tb - ta > 0.001 && tb - ta < q.gap) {
            const float k = t <= ta ? 0.0f : (float)((t - ta) / (tb - ta));
            out.t.pos = a.pos + (b.pos - a.pos) * k;
            out.t.rot = nlerp(a.rot, b.rot, k);
            out.t.steer = a.steer + (b.steer - a.steer) * k;
        } else {
            double run = t - tb;
            out.ahead = run > 0;
            out.moving = run < q.run_on;
            run = run < 0 ? 0 : run > q.run_on ? q.run_on : run;
            out.t.pos = b.pos + b.lin * (float)run;
        }
        // turning on the spot is not standing (a gun its crew swings round); rocking on its springs is
        const bool turning = std::fabs(b.ang.y) > 0.02f || heading_changed(a.rot, b.rot);
        out.still = !out.moving || (b.lin.dot(b.lin) < 0.0025f && (b.pos - a.pos).dot(b.pos - a.pos) < 0.0004f && !turning);
        if (!out.moving) out.t.lin = out.t.ang = Vec3();
        return true;
    }

private:
    struct Snapshot { double sim, now; Transform tr; };
    static void stand(InterpShown &o)
    {
        o.moving = false;
        o.still = true;
        o.t.lin = o.t.ang = Vec3();
    }
    // the unit's first axis seen from above, more than about a quarter of a degree round
    static bool heading_changed(const Quat &a, const Quat &b)
    {
        float ra[3][4], rb[3][4];
        rows_from_quat(a, ra);
        rows_from_quat(b, rb);
        const float la = ra[0][0] * ra[0][0] + ra[0][2] * ra[0][2], lb = rb[0][0] * rb[0][0] + rb[0][2] * rb[0][2];
        return la > 0.25f && lb > 0.25f && (ra[0][0] * rb[0][0] + ra[0][2] * rb[0][2]) / std::sqrt(la * lb) < 0.99999f;
    }
    const Snapshot &at(int i) const { return ring_[(head_ + i) % kSize]; }
    Snapshot ring_[kSize];
    int head_ = 0, count_ = 0;
};

// How far a vehicle its owner has standing may be off before it is put back (MiusPlayer): put back every step, this game's
// suspension lifted it again each time - a parked tank was seen bouncing. Within 25 cm and two degrees it is left; one this
// game keeps further off (a slope, a crater) is left within 40 cm and ten degrees after half a second of putting it back.
class RestRule {
public:
    bool leave(const Transform &here, const Transform &want)
    {
        const float err = (here.pos - want.pos).length();
        float h[3][4], w[3][4];
        rows_from_quat(here.rot, h);
        rows_from_quat(want.rot, w);
        float fwd = 0, up = 0;
        for (int i = 0; i < 3; i++) { fwd += h[0][i] * w[0][i]; up += h[1][i] * w[1][i]; }
        const bool strict = err < 0.25f && fwd > 0.9994f && up > 0.9994f, loose = err < 0.4f && fwd > 0.985f && up > 0.985f;
        if (strict || (loose && fights_ >= 25)) {
            if (strict && fights_ < 25) fights_ = 0;
            return true;
        }
        fights_ = loose ? fights_ + 1 : 0;
        return false;
    }
    void moved() { fights_ = 0; }

private:
    int fights_ = 0;
};

}  // namespace fl
