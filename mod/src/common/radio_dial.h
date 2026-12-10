#pragma once
#include <cmath>
#include <cstdint>
// Vehicle radio input, kept free of game and Windows code so it can be tested on its own.
namespace fc2vr::radio {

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

// Dial positions: 0 is off, 1..stations are the stations. Up from off returns to the station
// last listened to; up from the last station wraps to the first. Down steps back, and down
// from the first station turns the radio off.
struct Dial {
    int position = 0, last = 1;
    int Step(int dir, int stations) {
        if (stations <= 0) { position = 0; return position; }
        if (last > stations) last = 1;
        if (position > stations) position = stations;
        if (dir > 0) position = position == 0 ? last : position % stations + 1;
        else if (dir < 0 && position > 0) position = position - 1;
        if (position > 0) last = position;
        return position;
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
