// The battle time units of another game are shown at (ported from MiusPlayer 2.8, session.cpp "Playout").
//
// Each clock message carries the host's battle time. When it arrives is off by the line's jitter and by a frame of each
// game, so the host's clock is followed here: where it is and how fast it runs, both drawn gently towards what arrives.
// Units are then shown a little behind it - far enough that the next place has nearly always arrived, however much the
// messages wander.
#pragma once
#include <algorithm>
#include <cmath>

namespace fl {

class PlayClock {
public:
    bool have() const { return have_; }
    void clear() { *this = PlayClock(); }
    double at(double now) const { return base_ + rate_ * (now - at_); }
    double rate() const { return rate_; }
    double interval() const { return interval_; }       // battle seconds from one message to the next
    double dev() const { return dev_; }                 // how far arrivals wander about the clock, battle seconds
    // battle seconds to stay behind: one interval and twice the wander, at most half a second of real time
    double delay() const { return (std::min)((std::max)(interval_ + 2 * dev_ + 0.02, 0.06), 0.5 * (std::max)(rate_, 1.0)); }

    // the host was at battle time `sim`, running at `speed` by its own word (a running battle only)
    void hear(double sim, double speed, double now)
    {
        if (!(speed > 0.05 && speed <= 16)) speed = 1;
        const double dt = now - at_, off = sim - at(now);
        const bool restart = !have_ || dt > 2.0;
        // a new speed (not the small corrections of a clock catching up) is measured afresh
        if (restart || std::fabs(speed - told_) > 0.1 * (std::max)(told_, 0.1)) {
            measured_ = 0;
            from_now_ = now;
            from_sim_ = sim;
            told_ = speed;
        }
        bool rebase = false;
        if (!restart && sim > from_sim_ && now - from_now_ >= (measured_ > 0 ? 1.0 : 0.25)) {
            const double m = (sim - from_sim_) / (now - from_now_);
            if (m > 0.05 && m < 40) measured_ = measured_ > 0 ? measured_ + 0.3 * (m - measured_) : m;
            from_now_ = now;
            from_sim_ = sim;
            rebase = measured_ > 0 && std::fabs(rate_ - measured_) > 0.2 * measured_;
        }
        const double toward = measured_ > 0 ? measured_ : speed;
        if (restart || rebase || std::fabs(off) > 0.5 * (std::max)(toward, 1.0)) {
            if (!have_) interval_ = 0.066;
            have_ = true;
            base_ = last_ = sim;
            at_ = now;
            rate_ = toward;
            dev_ = 0.02;
        } else if (sim > last_) {
            base_ = at(now) + 0.1 * off;
            rate_ += 0.005 * off / (std::max)(dt, 0.02);
            rate_ = (std::min)((std::max)(rate_, 0.5 * (std::min)(toward, speed)), 1.5 * (std::max)(toward, speed));
            at_ = now;
            dev_ += 0.05 * (std::fabs(off) - dev_);
            if (sim - last_ < 1.0) interval_ += 0.05 * ((sim - last_) - interval_);
            last_ = sim;
        }
    }

private:
    bool have_ = false;
    double base_ = 0, at_ = 0, rate_ = 1, dev_ = 0.02, interval_ = 0.066, last_ = 0;
    double measured_ = 0, from_now_ = 0, from_sim_ = 0, told_ = 1;
};

// The time units are shown at, step by step. Taken from the clock alone it would stand still between the two or three
// simulation steps of one frame and leap at the next: each step moves it on by the battle time the step covers, and a
// tenth of the way to the clock's own value.
class ShownTime {
public:
    double delay() const { return delay_ < 0 ? 0.1 : delay_; }
    double time() const { return last_; }
    double step(const PlayClock &c, double now, double sim_time)
    {
        const double want = c.delay(), since = now - delay_at_;
        delay_at_ = now;
        // put to a new delay at once, a burst of late messages would set every unit back on its way and then forward again:
        // up by at most a sixth of the time passing, down far slower (a quiet second is not a quiet line)
        if (delay_ < 0 || !have_last_ || since > 1.0 || since < 0) delay_ = want;
        else {
            const double pass = since * (std::max)(c.rate(), 1.0);
            delay_ += (std::min)((std::max)(want - delay_, -pass / 60), pass / 6);
        }
        double t = c.at(now) - delay_;
        if (have_last_ && sim_time >= last_sim_ && sim_time - last_sim_ <= 0.5) {
            const double on = last_ + (sim_time - last_sim_);
            t = on + (t - on) * 0.1;
        }
        last_ = t;
        last_sim_ = sim_time;
        have_last_ = true;
        return t;
    }
    void stop() { have_last_ = false; }              // (no battle time to show by just now)

private:
    double delay_ = -1, delay_at_ = 0, last_ = 0, last_sim_ = 0;
    bool have_last_ = false;
};

}  // namespace fl
