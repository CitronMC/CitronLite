#include "../../backend/backend_impl.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace citron {

void Backend::Impl::FinishTap() {
    if (!tapActive) {
        SetForwardHeldBack(false);
        return;
    }
    gamebind::Send(binds.back, false);
    SetForwardHeldBack(false);
    if (ForwardPhysical()) gamebind::Send(binds.forward, true);
    tapActive = false;
}

// After a hit lands: forward up and back down for a moment, then forward again if you still hold it.
void Backend::Impl::STapTick(const Modules& m) {
    const auto now = clock_t_::now();
    if (tapActive && now >= tapEnd) FinishTap();
    const ModuleSnapshot* s = Mod(m, "stap");
    if (!s || !s->on) {
        if (tapActive) FinishTap();
        tapSeenHit = landed.count;
        return;
    }
    if (landed.count == tapSeenHit) return;
    tapSeenHit = landed.count;
    if (tapActive || !landed.fresh || !InGame() || !ForwardPhysical() || PhysicalBindingDown(binds.back)) return;
    float lo = Num(*s, "range_min", 0.f), hi = Num(*s, "range_max", 3.f);
    if (hi < lo) std::swap(lo, hi);
    if (landed.distance < lo || landed.distance > hi) return;
    if (!ChanceAllows(*s)) return;
    if (Check(*s, "sprintOnly", false)) {
        bool sprinting = false;
        if (!local.valid || !rd.Sprinting(local.actor, sprinting) || !sprinting) return;
    }
    float holdLo = Num(*s, "hold_min", 60.f), holdHi = Num(*s, "hold_max", 110.f);
    if (holdHi < holdLo) std::swap(holdLo, holdHi);
    const int hold = (int)(holdLo + (holdHi - holdLo) * (float)tapRng.unit());
    SetForwardHeldBack(true);
    if (!gamebind::Send(binds.forward, false) || !gamebind::Send(binds.back, true)) {
        SetForwardHeldBack(false);
        gamebind::Send(binds.back, false);
        if (ForwardPhysical()) gamebind::Send(binds.forward, true);
        return;
    }
    tapActive = true;
    tapEnd = now + std::chrono::milliseconds(std::max(hold, 1));
}

void Backend::Impl::SnapTapTick(const Modules& m) {
    const ModuleSnapshot* s = Mod(m, "snaptap");
    int mode = 0;
    if (s && s->on && InGame()) {
        switch (Pick(*s, "keys", 0)) {
        case 1: mode = 2; break;
        case 2: mode = 3; break;
        default: mode = 1; break;
        }
    }
    SetSnapTap(mode);
}

void Backend::Impl::CancelJumpReset() {
    if (jumpDown && !PhysicalBindingDown(binds.jump)) gamebind::Send(binds.jump, false);
    jumpDown = jumpPending = jumpAwait = false;
    jumpContext = false;
    jumpHitN = 0;
    jumpOpponent = 0;
}

// The hit and its push for Jump Reset and Velocity (citron/knockback.h): the hurt counter says a hit came,
// your velocity says when its push arrived. Servers send the two in either order.
void Backend::Impl::KnockbackTick(const Modules& m) {
    kbEvent = knockback::Event{};
    const bool wanted = On(m, "jumpreset") || On(m, "velocity");
    const uintptr_t at = SiteAt(game::Site::HurtTime);
    if (wanted && !hurtHook.installed && at) engine::InstallCaptureRaxHook(proc, hurtHook, at, 5);
    if (!wanted && hurtHook.installed) {
        engine::RemoveHook(proc, hurtHook);
        hurtHook = engine::CaveHook{};
    }
    uintptr_t hp = 0;
    int hurt = 0;
    if (!wanted || !local.valid || !hurtHook.installed || !engine::Read(proc, hurtHook.slot, hp) || !rd.Plausible(hp) ||
        !engine::Read(proc, hp, hurt) || hurt < 0 || hurt > 200) {
        kbWatch.Reset();
        return;
    }
    const double t = std::chrono::duration<double>(clock_t_::now().time_since_epoch()).count();
    const float fx = look.valid ? -std::sin(look.yaw) : 0.f, fz = look.valid ? -std::cos(look.yaw) : 0.f;
    kbEvent = kbWatch.Step(t, hurt, local.motion.vel, fx, fz);
}

// A jump when a player's hit pushes you. It waits for the push: on a server that sends the push after the
// hurt event, a jump on the hurt counter alone went before it, a plain sprint jump forward.
void Backend::Impl::JumpResetTick(const Modules& m) {
    const auto now = clock_t_::now();
    const ModuleSnapshot* s = Mod(m, "jumpreset");
    const bool wanted = s && s->on && InGame() && local.valid;
    if (!wanted) {
        if (jumpContext || jumpDown || jumpAwait) CancelJumpReset();
        return;
    }
    if (!jumpContext) {
        jumpContext = true;
        // a jump of ours that outlived the last context (death, a menu) goes up first
        if (jumpSent && !PhysicalBindingDown(binds.jump)) gamebind::Send(binds.jump, false);
        jumpSent = false;
    }
    if (jumpDown && now >= jumpUp) {
        if (!PhysicalBindingDown(binds.jump)) gamebind::Send(binds.jump, false);
        jumpDown = false;
    }

    // Fire, lava, falls and mobs raise the counter too: only a player in reach counts.
    if (kbEvent.hit && !jumpDown && !jumpPending && !jumpAwait && AttackerInCone(Num(*s, "fov", 360.f), 6.5f, true, m) &&
        ChanceAllows(*s)) {
        bool take = true;
        if (Check(*s, "hitTrade", false)) {
            if (now - jumpLastHit > std::chrono::seconds(2)) jumpHitN = 0;
            const uintptr_t opponent = landed.target && now - landed.at < std::chrono::milliseconds(2500) ? landed.target : 0;
            if (opponent && opponent != jumpOpponent) {
                jumpHitN = 0;
                jumpOpponent = opponent;
            }
            jumpLastHit = now;
            const int phase = ++jumpHitN & 3;
            take = phase == 2 || phase == 3;
        }
        if (take) {
            int delay = 0;
            if (!Check(*s, "simple", false)) {
                int lo = (int)Num(*s, "delay_min", 30.f), hi = (int)Num(*s, "delay_max", 80.f);
                if (hi < lo) std::swap(lo, hi);
                delay = jumpRng.range(lo, hi + 1);
            }
            jumpWait = std::chrono::milliseconds(delay);
            jumpAwait = true;
            // no push by the time the old timing jumped, and a little more: it goes only if your velocity moved anyway
            // (a push the way you look, from a hit behind you); fire or poison next to a player moves nothing, no jump
            jumpGiveUpAt = now + jumpWait + std::chrono::milliseconds(100);
        }
    }
    if (jumpAwait && (kbEvent.push || now >= jumpGiveUpAt)) {
        jumpAwait = false;
        jumpPending = kbEvent.push || kbWatch.MovedSinceHit();
        jumpFireAt = kbEvent.push ? now + jumpWait : now;
    }
    if (jumpPending && now >= jumpFireAt && !jumpDown) {
        jumpPending = false;
        if (!PhysicalBindingDown(binds.jump) && gamebind::Send(binds.jump, true)) {
            jumpDown = jumpSent = true;
            jumpUp = now + std::chrono::milliseconds(40);
        }
    }
}

void Backend::Impl::NoJumpDelayTick(const Modules& m) {
    const uintptr_t at = SiteAt(game::Site::JumpDelay);
    if (!at) return;
    static const uint8_t kJne[2] = {0x0F, 0x85}, kSkip[2] = {0xEB, 0x04};
    const bool want = On(m, "nojumpdelay") && InGame();
    if (want && !jumpDelay.on) WritePatch(jumpDelay, at + 5, kSkip, 2, kJne);
    else if (!want && jumpDelay.on) ClearPatch(jumpDelay);
}

// Scales the knockback once, when its push shows in your velocity (KnockbackTick). 100% keeps the hit as it is.
void Backend::Impl::VelocityTick(const Modules& m) {
    const ModuleSnapshot* s = Mod(m, "velocity");
    if (!s || !s->on || !local.valid || !kbEvent.push) return;
    const auto now = clock_t_::now();
    if (now - velLastApplied < std::chrono::milliseconds(150) || !ChanceAllows(*s)) return;
    auto roll = [&](const char* key, float def) {
        float lo = Num(*s, (std::string(key) + "_min").c_str(), def), hi = Num(*s, (std::string(key) + "_max").c_str(), def);
        if (hi < lo) std::swap(lo, hi);
        return (lo + (hi - lo) * (float)velRng.unit()) / 100.f;
    };
    const float kh = roll("horizontal", 100.f), kv = roll("vertical", 100.f);
    // Read, scaled and written back from outside the game: read again right before the write, and when the
    // game moved it in between, scaled again from what it holds now. An older velocity never lands over a
    // newer one, which put your run back in place of the push.
    for (int attempt = 0; attempt < 3; ++attempt) {
        bedrock::Motion mo;
        if (!rd.ReadMotion(local.actor.ptr, mo)) return;
        const float out[3] = {mo.vel[0] * kh, mo.vel[1] > 0.f ? mo.vel[1] * kv : mo.vel[1], mo.vel[2] * kh};
        const uintptr_t vel = mo.state + game::kStateVelocity;
        float held[3] = {};
        if (!engine::Read(proc, vel, held, sizeof held)) return;
        if (std::memcmp(held, mo.vel, sizeof held) != 0) continue;
        if (engine::Write(proc, vel, out, sizeof out)) velLastApplied = now;
        return;
    }
}

// A factor on the air acceleration the game computes, so sprinting and walking both keep their own.
void Backend::Impl::AirAccelTick(const Modules& m) {
    const ModuleSnapshot* s = Mod(m, "airaccel");
    const uintptr_t at = SiteAt(game::Site::AirAccel);
    if (!s || !s->on || !at) {
        if (airHook.installed) {
            engine::RemoveHook(proc, airHook);
            airHook = engine::CaveHook{};
        }
        airWrote = -1.f;
        return;
    }
    const float factor = std::clamp(Num(*s, "multiplier", 100.f), 10.f, 400.f) / 100.f;
    if (!airHook.installed) {
        if (engine::InstallXmm0ScaleHook(proc, airHook, at + 1, 6, factor)) airWrote = factor;
        return;
    }
    if (std::fabs(factor - airWrote) > 1e-6f && engine::Write(proc, airHook.slot, factor)) airWrote = factor;
}

void Backend::Impl::ReleaseSprint() {
    if (sprintHeld && !PhysicalBindingDown(sprintCode)) gamebind::Send(sprintCode, false);
    sprintHeld = false;
    sprintCode = 0;
    sprintRepress = sprintReleased = sprintStalled = false;
}

// Holds the game's sprint binding while you walk forward, and presses it again after a hit or a stop
// so the sprint comes back.
void Backend::Impl::AutoSprintTick(const Modules& m) {
    const ModuleSnapshot* s = Mod(m, "autosprint");
    const bool on = s && s->on && InGame();
    const bool strafe = s && Check(*s, "strafe", true);
    const bool moving = PhysicalBindingDown(binds.forward) ||
                        (strafe && (PhysicalBindingDown(binds.left) || PhysicalBindingDown(binds.right)));
    const bool want = on && moving;
    if (sprintHeld && sprintCode != binds.sprint) ReleaseSprint();
    if (!want) {
        if (sprintHeld) ReleaseSprint();
        return;
    }
    if (!sprintHeld) {
        if (gamebind::Send(binds.sprint, true)) {
            sprintHeld = true;
            sprintCode = binds.sprint;
        }
        return;
    }
    const auto now = clock_t_::now();
    auto again = [&](int ms) {
        if (sprintRepress) return;
        sprintRepress = true;
        sprintReleased = false;
        sprintRepressAt = now + std::chrono::milliseconds(ms);
    };
    if (landed.fresh) again(45);
    if (local.valid) {
        const float* v = local.motion.vel;
        const float speed = std::sqrt(v[0] * v[0] + v[2] * v[2]);
        if (speed < 0.04f) sprintStalled = true;
        else if (sprintStalled && speed > 0.09f) {
            sprintStalled = false;
            again(25);
        }
    }
    if (!sprintRepress || now < sprintRepressAt) return;
    if (PhysicalBindingDown(sprintCode)) {
        sprintRepress = sprintReleased = false;
        return;
    }
    if (!sprintReleased) {
        gamebind::Send(sprintCode, false);
        sprintReleased = true;
        sprintRepressAt = now + std::chrono::milliseconds(20);
        return;
    }
    gamebind::Send(sprintCode, true);
    sprintRepress = sprintReleased = false;
}

}  // namespace citron
