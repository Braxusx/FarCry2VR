#pragma once
#include <cmath>
#include <cstdint>
// Vehicle radio input, kept free of game and Windows code so it can be tested on its own.
namespace fc2vr::radio {
constexpr float DashboardContact = .021f;
constexpr float DashboardRelease = .025f;

// Ignore unavailable fingertips. A tie prefers the thumb, the original input.
inline int NearestDashboardTip(unsigned valid, const float (&distanceSquared)[2]) {
    int nearest=-1;
    for(int tip=0;tip<2;++tip)
        if((valid&(1u<<tip)) && std::isfinite(distanceSquared[tip])
           && (nearest<0 || distanceSquared[tip]<distanceSquared[nearest])) nearest=tip;
    return nearest;
}


// A station step is a deliberate hold of the right stick straight up or straight down.
// Entering needs |y| >= 0.8 with |x| <= 0.2 (about 14 degrees either side of vertical, and
// below the game's 0.25 steering dead zone); once held, |y| >= 0.7 with |x| <= 0.25 keeps it.
// Any other position, or leaving the allowed context, restarts the timer. Each full hold
// period fires one step; holding on fires another step every period.
struct StickHold {
    int dir = 0;
    uint64_t since = 0;
    static int Direction(float x, float y, int current) {
        const float ax = std::fabs(x);
        if (current != 0 && current * y >= .7f && ax <= .25f) return current;
        if (y >= .8f && ax <= .2f) return 1;
        if (y <= -.8f && ax <= .2f) return -1;
        return 0;
    }
    int Update(bool allowed, float x, float y, uint64_t now, uint64_t holdMs) {
        const int d = allowed && std::isfinite(x) && std::isfinite(y) ? Direction(x, y, dir) : 0;
        if (d != dir) { dir = d; since = now; return 0; }
        if (!d || now - since < holdMs) return 0;
        since = now;
        return d;
    }
    float Progress(uint64_t now, uint64_t holdMs) const {
        if (!dir || !holdMs) return 0.f;
        const float p = float(now - since) / float(holdMs);
        return p > 1.f ? 1.f : p;
    }
};

// The radio's stick gestures, on top of StickHold:
//   held straight up for a hold period    -> next track (also turns a silent radio on)
//   held straight down for a hold period  -> previous track
//   two quick straight-down flicks        -> radio on / off
// A flick is a straight-down push released within flickMs; the second must start within
// pairMs of the first one's start. A push that fired a hold never counts as a flick.
enum Gesture { None = 0, Next = 1, Previous = -1, Power = 2 };
struct Gestures {
    StickHold hold;
    int last = 0;              // direction on the previous update
    uint64_t pressStart = 0;   // when the current straight-down push began
    bool pressFired = false;   // the current push already fired a hold
    bool pending = false;      // a first flick is waiting for its pair
    uint64_t firstFlick = 0;   // start of that first flick
    Gesture Update(bool allowed, float x, float y, uint64_t now, uint64_t holdMs,
                   uint64_t flickMs = 500, uint64_t pairMs = 1200) {
        const int step = hold.Update(allowed, x, y, now, holdMs);
        const int dir = hold.dir;
        Gesture out = None;
        if (dir == -1 && last != -1) { pressStart = now; pressFired = false; }
        if (step) pressFired = true;
        if (last == -1 && dir != -1 && !pressFired && now - pressStart <= flickMs) {
            if (pending && pressStart - firstFlick <= pairMs) { pending = false; out = Power; }
            else { pending = true; firstFlick = pressStart; }
        }
        if (pending && now - firstFlick > pairMs + flickMs) pending = false;
        if (!allowed) pending = false;
        last = dir;
        if (out == None && step) out = step > 0 ? Next : Previous;
        return out;
    }
};

// Whether the player is in a vehicle. Driver and passenger seats count; a mounted gun or
// glider only keeps an existing vehicle stay going (so a stationary gun on foot does not
// start the radio). Brief on-foot action maps (map, heal, transitions) are bridged by a grace.
struct Presence {
    bool in = false;
    uint64_t seen = 0;
    bool Update(int seatMode, bool vehicleSeat, uint64_t now, uint64_t graceMs = 1500) {
        if (vehicleSeat) { in = true; seen = now; }
        else if (seatMode != 0 && in) seen = now;
        else if (in && now - seen > graceMs) in = false;
        return in;
    }
};

}
