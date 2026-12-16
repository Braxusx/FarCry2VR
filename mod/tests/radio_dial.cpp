// From mod: "$TC/i686-w64-mingw32-clang++" -std=c++17 -static -I src tests/radio_dial.cpp -o build/test-radio-dial.exe
#include "common/radio_dial.h"
#include <cstdio>
#include <cstdlib>
using namespace fc2vr::radio;
static int g_failed = 0;
#define EXPECT(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)

int main() {
    {
        const float touch=DashboardContact*DashboardContact;
        const float release=DashboardRelease*DashboardRelease;
        const float distances[]{touch,release};
        const float equal[]{touch,touch};
        const float indexCloser[]{release,touch};
        const float missing[]{NAN,touch};
        EXPECT(NearestDashboardTip(1,distances)==0);
        EXPECT(NearestDashboardTip(2,equal)==1);
        EXPECT(NearestDashboardTip(3,equal)==0);
        EXPECT(NearestDashboardTip(3,indexCloser)==1);
        EXPECT(NearestDashboardTip(3,missing)==1);
        EXPECT(NearestDashboardTip(0,equal)==-1);
    }
    {   // straight up for a full second steps once, then again each further second
        StickHold h;
        EXPECT(h.Update(true, 0, 1, 1000, 1000) == 0);
        EXPECT(h.Update(true, 0, 1, 1999, 1000) == 0);
        EXPECT(h.Update(true, 0, 1, 2000, 1000) == 1);
        EXPECT(h.Update(true, 0, 1, 2999, 1000) == 0);
        EXPECT(h.Update(true, 0, 1, 3000, 1000) == 1);
    }
    {   // diagonal pushes never count
        StickHold h;
        for (uint64_t t = 0; t <= 3000; t += 10) EXPECT(h.Update(true, .5f, .85f, t, 1000) == 0);
        for (uint64_t t = 0; t <= 3000; t += 10) EXPECT(h.Update(true, -.3f, -.9f, 4000 + t, 1000) == 0);
    }
    {   // half-way pushes never count
        StickHold h;
        for (uint64_t t = 0; t <= 3000; t += 10) EXPECT(h.Update(true, 0, .6f, t, 1000) == 0);
    }
    {   // letting go or drifting sideways restarts the timer
        StickHold h;
        h.Update(true, 0, -1, 0, 1000);
        EXPECT(h.Update(true, 0, -1, 900, 1000) == 0);
        EXPECT(h.Update(true, .4f, -1, 950, 1000) == 0);
        EXPECT(h.Update(true, 0, -1, 960, 1000) == 0);
        EXPECT(h.Update(true, 0, -1, 1959, 1000) == 0);
        EXPECT(h.Update(true, 0, -1, 1960, 1000) == -1);
    }
    {   // a held direction tolerates a little wobble (|y| >= 0.7, |x| <= 0.25)
        StickHold h;
        h.Update(true, 0, 1, 0, 1000);
        EXPECT(h.Update(true, .22f, .75f, 500, 1000) == 0);
        EXPECT(h.Update(true, 0, 1, 1000, 1000) == 1);
    }
    {   // outside the allowed context nothing fires
        StickHold h;
        h.Update(true, 0, 1, 0, 1000);
        EXPECT(h.Update(false, 0, 1, 500, 1000) == 0);
        EXPECT(h.Update(true, 0, 1, 1000, 1000) == 0);   // restarted at 1000
        EXPECT(h.Update(true, 0, 1, 2000, 1000) == 1);
    }
    {   // gestures: holds give next / previous; two quick downs give power; a hold is never a flick
        Gestures g;
        auto run = [&](float y, uint64_t from, uint64_t to) {   // hold y over [from, to), return the last non-None
            Gesture last = None;
            for (uint64_t t = from; t < to; t += 10) { auto e = g.Update(true, 0, y, t, 1000); if (e != None) last = e; }
            return last;
        };
        EXPECT(run(1, 0, 1010) == Next);
        EXPECT(run(0, 1010, 1500) == None);
        EXPECT(run(-1, 1500, 2510) == Previous);
        EXPECT(run(0, 2510, 3000) == None);
        // two quick downs
        EXPECT(run(-1, 3000, 3200) == None);
        EXPECT(run(0, 3200, 3500) == None);
        EXPECT(run(-1, 3500, 3700) == None);
        EXPECT(g.Update(true, 0, 0, 3700, 1000) == Power);
        // a third quick down starts a new pair, it is not a second toggle
        EXPECT(run(-1, 3800, 3950) == None);
        EXPECT(run(0, 3950, 6000) == None);   // pair window runs out
        EXPECT(run(-1, 6000, 6200) == None);
        EXPECT(run(0, 6200, 6300) == None);
        EXPECT(run(-1, 6300, 6500) == None);
        EXPECT(g.Update(true, 0, 0, 6500, 1000) == Power);
        // downs too far apart do nothing
        EXPECT(run(-1, 8000, 8200) == None);
        EXPECT(run(0, 8200, 9400) == None);
        EXPECT(run(-1, 9400, 9600) == None);
        EXPECT(g.Update(true, 0, 0, 9600, 1000) == None);
        // a slow down (held past the flick limit, released before the hold) is neither
        Gestures h;
        for (uint64_t t = 20000; t < 20700; t += 10) EXPECT(h.Update(true, 0, -1, t, 1000) == None);
        EXPECT(h.Update(true, 0, 0, 20700, 1000) == None);
        for (uint64_t t = 20800; t < 21000; t += 10) EXPECT(h.Update(true, 0, -1, t, 1000) == None);
        EXPECT(h.Update(true, 0, 0, 21000, 1000) == None);
        // a hold-down followed by a quick down is not a toggle
        Gestures k;
        Gesture e = None;
        for (uint64_t t = 30000; t < 31010; t += 10) { auto x = k.Update(true, 0, -1, t, 1000); if (x != None) e = x; }
        EXPECT(e == Previous);
        EXPECT(k.Update(true, 0, 0, 31010, 1000) == None);
        for (uint64_t t = 31100; t < 31300; t += 10) EXPECT(k.Update(true, 0, -1, t, 1000) == None);
        EXPECT(k.Update(true, 0, 0, 31300, 1000) == None);
        // diagonal flicks are not flicks
        Gestures d;
        for (uint64_t t = 40000; t < 40200; t += 10) d.Update(true, .5f, -.9f, t, 1000);
        d.Update(true, 0, 0, 40200, 1000);
        for (uint64_t t = 40300; t < 40500; t += 10) d.Update(true, .5f, -.9f, t, 1000);
        EXPECT(d.Update(true, 0, 0, 40500, 1000) == None);
    }
    {   // presence: seats start it, a mounted gun only keeps it, a short on-foot map is bridged
        Presence p;
        EXPECT(!p.Update(2, false, 0));          // stationary gun on foot
        EXPECT(p.Update(1, true, 100));          // driver
        EXPECT(p.Update(2, false, 5000));        // straight to the vehicle's gun
        EXPECT(p.Update(0, false, 6000));        // map / heal for a moment
        EXPECT(p.Update(1, true, 6400));
        EXPECT(p.Update(0, false, 7800));
        EXPECT(!p.Update(0, false, 8000));       // out of the vehicle
    }
    std::printf(g_failed ? "%d check(s) failed\n" : "radio dial: all checks passed\n", g_failed);
    return g_failed ? EXIT_FAILURE : EXIT_SUCCESS;
}
