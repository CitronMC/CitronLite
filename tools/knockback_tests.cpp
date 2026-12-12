// The knockback watch Jump Reset and Velocity share: a hit's push found in the velocity whichever of the
// two the server sends first, and nothing else taken for one.
#include "citron/knockback.h"

#include <cstdio>
#include <string>
#include <vector>

namespace {

using citron::knockback::Event;
using citron::knockback::Watch;

int g_failed = 0;

void Check(bool ok, const std::string& what) {
    std::printf("%-64s %s\n", what.c_str(), ok ? "ok" : "FAILED");
    g_failed += !ok;
}

// You run forward (+z, where you look) at sprint speed on the ground.
constexpr float kRun[3] = {0.f, -0.0784f, 0.28f};
// A hit from the front: pushed back and up.
constexpr float kPushed[3] = {0.f, 0.36f, -0.26f};
constexpr float kFx = 0.f, kFz = 1.f;

struct Run {
    Watch w;
    double t = 0;
    std::vector<Event> events;
    // `steps` worker steps 4 ms apart with this hurt counter and velocity
    Event Steps(int steps, int hurt, const float (&v)[3], float fx = kFx, float fz = kFz) {
        Event any;
        for (int i = 0; i < steps; ++i) {
            const Event e = w.Step(t, hurt, v, fx, fz);
            any.hit |= e.hit;
            any.push |= e.push;
            t += 0.004;
        }
        return any;
    }
};

}  // namespace

int main() {
    {   // the push before the hurt event, or with it: there when the counter rises
        Run r;
        r.Steps(25, 0, kRun);
        const Event e = r.Steps(1, 10, kPushed);
        Check(e.hit && e.push, "push with the hurt event: hit and push on the same step");
    }
    {   // the hurt event first, the push a game tick later
        Run r;
        r.Steps(25, 0, kRun);
        Event e = r.Steps(1, 10, kRun);
        Check(e.hit && !e.push, "hurt event first: the hit, and no push yet");
        e = r.Steps(12, 9, kRun);
        Check(!e.push, "still the run: no push");
        e = r.Steps(1, 9, kPushed);
        Check(e.push, "the push when it arrives a tick later");
    }
    {   // the push lands a few milliseconds before the counter is seen to rise
        Run r;
        r.Steps(25, 0, kRun);
        r.Steps(2, 0, kPushed);
        const Event e = r.Steps(1, 10, kPushed);
        Check(e.hit && e.push, "push landed just before the counter: still found");
    }
    {   // your own sprint jump inside the window is not the push
        Run r;
        r.Steps(25, 0, kRun);
        r.Steps(1, 10, kRun);
        const float jumped[3] = {0.f, 0.42f, 0.48f};
        Event e = r.Steps(5, 9, jumped);
        Check(!e.push, "your own sprint jump (forward 0.2, up 0.42) is not a push");
        const float pushedInAir[3] = {0.f, 0.36f, -0.1f};
        e = r.Steps(1, 9, pushedInAir);
        Check(e.push, "the push after it still is");
    }
    {   // fire, a fall: the counter rises and nothing pushes
        Run r;
        r.Steps(25, 0, kRun);
        r.Steps(1, 10, kRun);
        Event e = r.Steps(80, 9, kRun);
        Check(!e.push && !r.w.Waiting(), "no push within the wait: given up");
        Check(!r.w.MovedSinceHit(), "fire or a fall: nothing moved sideways (Jump Reset stays put)");
        e = r.Steps(1, 9, kPushed);
        Check(!e.push, "a change long after the hit is not its push");
    }
    {   // starting to strafe right after a hit
        Run r;
        const float still[3] = {0.f, -0.0784f, 0.f};
        r.Steps(25, 0, still);
        r.Steps(1, 10, still);
        const float strafe[3] = {0.1f, -0.0784f, 0.f};
        const Event e = r.Steps(10, 9, strafe);
        Check(!e.push, "your own strafe (0.1 sideways) is not a push");
    }
    {   // a second hit while the first push still carries you
        Run r;
        r.Steps(25, 0, kRun);
        r.Steps(1, 10, kPushed);
        const float decaying[3] = {0.f, 0.1f, -0.22f};
        r.Steps(60, 4, decaying);
        Event e = r.Steps(1, 10, decaying);
        Check(e.hit && !e.push, "a hit in a combo: the hit, no push yet");
        const float again[3] = {0.f, 0.36f, -0.5f};
        e = r.Steps(1, 10, again);
        Check(e.push, "its push on top of the last one");
    }
    {   // hit from behind: pushed the way you look, so it is not taken for a push
        Run r;
        r.Steps(25, 0, kRun);
        const float shoved[3] = {0.f, 0.36f, 0.7f};
        const Event e = r.Steps(1, 10, shoved);
        Check(e.hit && !e.push, "pushed the way you look: left alone (a jump looks the same)");
        Check(r.w.MovedSinceHit(), "pushed the way you look: still seen as moved (Jump Reset's give-up jumps)");
    }
    {   // no look known: any big change counts
        Run r;
        r.Steps(25, 0, kRun, 0.f, 0.f);
        const float shoved[3] = {0.f, 0.36f, 0.7f};
        const Event e = r.Steps(1, 10, shoved, 0.f, 0.f);
        Check(e.push, "no look: any push counts");
    }
    {   // the first step only learns the counter
        Run r;
        const Event e = r.Steps(1, 10, kPushed);
        Check(!e.hit && !e.push, "the first step is not a hit");
    }
    if (g_failed) {
        std::printf("%d checks failed\n", g_failed);
        return 1;
    }
    std::printf("knockback tests passed\n");
    return 0;
}
