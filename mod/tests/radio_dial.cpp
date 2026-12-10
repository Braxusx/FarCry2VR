// From mod: "$TC/i686-w64-mingw32-clang++" -std=c++17 -static -I src tests/radio_dial.cpp -o build/test-radio-dial.exe
#include "common/radio_dial.h"
#include <cstdio>
#include <cstdlib>
using namespace fc2vr::radio;
static int g_failed = 0;
#define EXPECT(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)

int main() {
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
    {   // dial: off -> 1 -> 2 -> 3 -> wrap to 1; down to off; up resumes the last station
        Dial d;
        EXPECT(d.Step(1, 3) == 1); EXPECT(d.Step(1, 3) == 2); EXPECT(d.Step(1, 3) == 3); EXPECT(d.Step(1, 3) == 1);
        EXPECT(d.Step(1, 3) == 2);
        EXPECT(d.Step(-1, 3) == 1); EXPECT(d.Step(-1, 3) == 0); EXPECT(d.Step(-1, 3) == 0);
        EXPECT(d.Step(1, 3) == 1);
        d.Step(1, 3); d.Step(1, 3);            // station 3
        d.position = 0;                         // turned off some other way
        EXPECT(d.Step(1, 3) == 3);
        EXPECT(d.Step(1, 0) == 0);             // no music: stays off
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
