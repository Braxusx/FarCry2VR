#include "common/outpost_cooldown.h"
#include <cassert>
#include <cstdio>
using namespace fc2vr::outposts;
int main() {
    const uint64_t north[]{11,12,13},south[]{11,21},other[]{31};
    const Roster roster[]{{1,"north",north,3},{2,"south",south,2},{1,"other",other,1}};
    Policy policy;assert(policy.Configure(roster,3));
    assert(!policy.Known(0,11)&&policy.Known(1,11)&&policy.Known(2,11));
    assert(!policy.Died(1,999)&&!policy.Died(1,11)&&!policy.Died(1,12));
    assert(!policy.Suppress(1,13)&&!policy.Died(1,11));
    assert(policy.Died(1,13));
    assert(policy.Suppress(1,11)&&policy.Suppress(1,12)&&policy.Suppress(1,13));
    assert(!policy.Suppress(2,11)&&!policy.Suppress(1,31));
    policy.Advance(1000);const auto elapsed=policy.Save();
    assert(!policy.Died(1,13)&&policy.Save()[0].remainingMs==elapsed[0].remainingMs);
    assert(!policy.Spawning(1,11) && policy.Save()[0].remainingMs==elapsed[0].remainingMs);
    Policy resumed;assert(resumed.Configure(roster,3)&&resumed.Restore(elapsed));
    resumed.Advance(FourHoursMs-1001);assert(resumed.Suppress(1,11));
    resumed.Advance(1);assert(!resumed.Suppress(1,11)&&resumed.Save()[0].dead==0);
    // Partial kills separated by a real respawn do not manufacture a clear.
    policy.Reset();assert(!policy.Died(1,11)&&!policy.Died(1,12));
    policy.Spawning(1,11);policy.Spawning(1,12);
    assert(!policy.Died(1,13)&&!policy.Suppress(1,13));
    assert(!policy.Died(1,11)&&policy.Died(1,12));
    assert(policy.Died(1,31));policy.Advance(UINT64_MAX);
    assert(!policy.Suppress(1,31)&&!policy.Suppress(1,11));
    // Same entity ID in the other world is a separate guard and timer.
    assert(!policy.Died(2,11)&&policy.Died(2,21));
    assert(policy.Suppress(2,11)&&!policy.Suppress(1,11));
    auto bad=policy.Save();bad[1].remainingMs=FourHoursMs+1;
    assert(!policy.Restore(bad)&&policy.Suppress(2,11));
    bad=policy.Save();bad[1].dead=0;assert(!policy.Restore(bad));
    bad=policy.Save();bad[63].remainingMs=1;assert(!policy.Restore(bad));
    PlayClock clock;
    assert(clock.Sample(100,true)==0&&clock.Sample(116,true)==16);
    assert(clock.Sample(120,false)==0&&clock.Sample(50000,false)==0);
    assert(clock.Sample(50010,true)==0&&clock.Sample(50030,true)==20);
    assert(clock.Sample(600000,true)==0); // Suspended/hung interval.
    assert(clock.Sample(10,true)==0); // Clock reset cannot underflow.
    clock.Reset();assert(clock.Sample(10000000,true)==0);
    // Two FPS schedules and a separate artificial game-speed factor consume
    // the same real four hours; game-time/sleep values never enter the policy.
    for(unsigned tick:{10u,100u}) {
        Policy run;assert(run.Configure(roster,3)&&run.Died(1,31));
        PlayClock wall;uint64_t now=0;wall.Sample(now,true);
        for(uint64_t total=0;total<FourHoursMs;total+=tick){now+=tick;run.Advance(wall.Sample(now,true));}
        assert(!run.Suppress(1,31));
    }
    const uint64_t duplicate[]{1,1};const Roster invalid[]{ {1,"bad",duplicate,2} };
    assert(!policy.Configure(invalid,1)&&!policy.Known(1,1));
    std::puts("Outpost final-clear, partial respawn, four active hours, world separation and snapshot validation passed");
}
