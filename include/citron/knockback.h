// A hit and its knockback, for Jump Reset and Velocity. The hurt counter says a hit came; the velocity
// says when its push arrived. Servers send the two in either order, so the push is not assumed to be
// there when the counter rises: it is looked for in the velocity, against what it was before the hit.
#pragma once
#include <cmath>

namespace citron::knockback {

inline constexpr float kMinPush = 0.15f;   // blocks a tick: a hit's push is 0.3 and more, your own keys add 0.13 at most
inline constexpr double kBaseline = 0.03;  // seconds: the velocity from before the hit is a sample at least this old
inline constexpr double kWait = 0.3;       // seconds after the hit its push is looked for

// Whether `now` carries a push on top of `before`: a horizontal change big enough, and not mostly the
// way you look (fx, fz), which is what your own sprint jump adds. No look: any direction counts.
inline bool IsPush(const float (&before)[3], const float (&now)[3], float fx, float fz) {
    const float dx = now[0] - before[0], dz = now[2] - before[2];
    const float h = std::sqrt(dx * dx + dz * dz);
    if (h < kMinPush) return false;
    return (dx * fx + dz * fz) / h < 0.5f;
}

struct Event {
    bool hit = false;    // the hurt counter rose this step
    bool push = false;   // the push of the last hit arrived this step
};

class Watch {
public:
    void Reset() { *this = Watch{}; }

    // One step: the time in seconds, the hurt counter, your velocity and where you look.
    Event Step(double t, int hurt, const float (&v)[3], float fx, float fz) {
        Event e;
        Keep(t, v);
        if (!primed_) {
            primed_ = true;
            prev_ = hurt;
            return e;
        }
        e.hit = hurt > 0 && hurt > prev_;
        prev_ = hurt;
        if (e.hit) {
            waiting_ = true;
            moved_ = false;
            hitAt_ = t;
            Before(t, before_);
        }
        if (waiting_) {
            const float dx = v[0] - before_[0], dz = v[2] - before_[2];
            if (dx * dx + dz * dz >= kMinPush * kMinPush) moved_ = true;
            if (IsPush(before_, v, fx, fz)) {
                e.push = true;
                waiting_ = false;
            } else if (t - hitAt_ > kWait) {
                waiting_ = false;
            }
        }
        return e;
    }

    bool Waiting() const { return waiting_; }
    // Whether your velocity changed by a push's size in any direction since the last hit (a hit from behind pushes
    // you the way you look, which IsPush leaves out). Fire, poison, drowning and a fall change nothing sideways.
    bool MovedSinceHit() const { return moved_; }

private:
    struct Sample {
        double t = 0;
        float v[3] = {};
    };
    static constexpr int kKeep = 64;   // a third of a second at the worker's pace

    void Keep(double t, const float (&v)[3]) {
        ring_[at_] = Sample{t, {v[0], v[1], v[2]}};
        at_ = (at_ + 1) % kKeep;
        if (n_ < kKeep) ++n_;
    }

    // The newest sample at least kBaseline old, or the oldest kept when none is.
    void Before(double t, float (&out)[3]) const {
        int best = -1, oldest = -1;
        for (int i = 0; i < n_; ++i) {
            const Sample& s = ring_[i];
            if (oldest < 0 || s.t < ring_[oldest].t) oldest = i;
            if (s.t <= t - kBaseline && (best < 0 || s.t > ring_[best].t)) best = i;
        }
        const int pick = best >= 0 ? best : oldest;
        for (int k = 0; k < 3; ++k) out[k] = pick >= 0 ? ring_[pick].v[k] : 0.f;
    }

    Sample ring_[kKeep];
    int n_ = 0, at_ = 0;
    bool primed_ = false, waiting_ = false, moved_ = false;
    int prev_ = 0;
    double hitAt_ = 0;
    float before_[3] = {};
};

}  // namespace citron::knockback
