#include "common/freecam_readiness.h"
#include "common/freecam_input.h"
#include "common/action_context.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <initializer_list>
using namespace fc2vr::freecam_entry;
int main() {
    // Flight clears the gameplay hand frame. Its parked pawn stays valid until
    // the native game thread reports a new owner, an interruption, or goes stale.
    Snapshot flight{1000,2,42,Frame|Trigger};
    assert(CurrentPawn(flight,1250,2)==42);
    assert(!CurrentPawn(flight,1251,2) && !CurrentPawn(flight,999,2) && !CurrentPawn(flight,1000,3));
    for(uint32_t interruption:{uint32_t(Loading),uint32_t(Vehicle),uint32_t(Swimming),uint32_t(Controls),uint32_t(Gadget)}) {
        flight.blockers=interruption;
        assert(!CurrentPawn(flight,1001,2));
    }
    assert(!CurrentPawn({},0,0));
    // Feature enabled is not a repair in progress. Only real ownership counts.
    assert(!RepairBusy(false,0,false));
    assert(RepairBusy(true,0,false) && RepairBusy(false,123,false) && RepairBusy(false,0,true));
    Publication published;
    Pending pending;
    fc2vr::freecam_input::Gate input;
    input.Step(1000,0,false,true,true,true);
    published.Publish({1000,8,42,0},false);
    auto command=input.Step(1010,3,false,true,true,false);
    assert(command.toggle && command.captured);
    pending.Begin(1010,42,3);
    auto state=Evaluate(published.sample,1010,42,8,1);
    assert(pending.Step(1010,true,state,42,3)==Decision::Wait && pending.Active());
    // Captured HandInteract publishes before returning. Waiting for the native
    // tick to complete never requires releasing gameplay input.
    published.Publish({1020,8,42,0},true);
    state=Evaluate(published.sample,1021,42,8,0);
    assert(state.ready() && pending.Step(1021,true,state,42,3)==Decision::Enter);
    assert(!pending.Active());
    assert(input.Step(1021,3,true,true,true,false).captured);

    for(const uint32_t busy:{uint32_t(Climbing),uint32_t(HeldObject),uint32_t(Reload),uint32_t(Ammo),
        uint32_t(Unjam),uint32_t(Repair),uint32_t(Throw),uint32_t(Use),uint32_t(Trigger)}) {
        published.Publish({2000,8,42,busy},false);
        published.Publish({2010,8,42,busy},true);
        // A gesture cleanup or expired short ownership lease while captured
        // cannot conceal the busy state from the pending entry decision.
        published.Publish({2020,8,42,0},true);
        state=Evaluate(published.sample,2021,42,8,0);
        assert(state.blockers&busy);
        pending.Begin(2010,42,3);
        assert(pending.Step(2021,true,state,42,3)==Decision::Reject);
        published.Publish({2030,8,42,0},false);
        assert(Evaluate(published.sample,2031,42,8,0).ready());
    }
    // Capture beginning just after controller-side cleanup retains the last
    // completed, fresh busy observation too.
    published.Publish({3000,8,42,Use},false);
    published.Publish({3010,8,42,0},true);
    assert(published.sample.blockers&Use);
    published.Publish({4000,8,42,0},false);
    pending.Begin(4300,42,3);
    state=Evaluate(published.sample,4300,42,8,0);assert(state.blockers&Stale);
    assert(pending.Step(4300,true,state,42,3)==Decision::Wait);
    published.Publish({4310,8,42,0},true);
    assert(pending.Step(4311,true,Evaluate(published.sample,4311,42,8,0),42,3)==Decision::Enter);

    pending.Begin(5000,42,3);
    state={Updating,1,1};
    assert(pending.Step(5249,true,state,42,3)==Decision::Wait);
    assert(pending.Step(5251,true,state,42,3)==Decision::Reject); // deadline never extended
    pending.Begin(6000,42,3);assert(pending.Step(6001,false,{},42,3)==Decision::Reject);
    pending.Begin(6000,42,3);assert(pending.Step(6001,true,{},43,3)==Decision::Reject);
    pending.Begin(6000,42,3);assert(pending.Step(6001,true,{},42,4)==Decision::Reject);
    pending.Begin(6000,42,3);pending.Cancel();assert(pending.Step(6001,true,{},42,3)==Decision::Idle);
    published.Retire(9);state=Evaluate(published.sample,6002,43,9,0);
    assert(state.blockers&Loading);
    pending.Begin(6002,43,3);assert(pending.Step(6002,true,state,43,3)==Decision::Reject);
    published.Publish({7000,9,43,0},false);
    assert(Evaluate(published.sample,7001,42,9,0).blockers&OwnerChanged);
    assert(Evaluate(published.sample,7001,43,10,0).blockers&OwnerChanged);
    assert(Evaluate(published.sample,6999,43,9,0).blockers&Stale);
    assert(std::strcmp(Reason(Repair),"repair in progress")==0);
    // The same parked player and idle hand snapshot are valid in peaceful
    // walking interiors. Freecam permission does not require weapon gameplay.
    Publication interior;
    for(const char* map:{"default","gameplay","briefing","briefing_no_map"}) {
        const bool world=fc2vr::input::FreecamWorld(map);
        interior.Publish({8000,10,43,world?0u:uint32_t(Controls)},false);
        pending.Begin(8000,43,4);
        const auto idle=Evaluate(interior.sample,8001,43,10,0);
        assert(pending.Step(8001,world,idle,43,4)==Decision::Enter);
        // Expanding the map policy does not permit entry while an existing
        // repair, reload, climb, thrown item or physical hold owns the hands.
        for(uint32_t busy:{uint32_t(Repair),uint32_t(Reload),uint32_t(Climbing),uint32_t(Throw),uint32_t(HeldObject)}) {
            interior.Publish({8010,10,43,busy},false);
            pending.Begin(8010,43,4);
            assert(pending.Step(8011,world,Evaluate(interior.sample,8011,43,10,0),43,4)==Decision::Reject);
        }
    }
    // Entering a forced dialogue/cinematic, loading screen or vehicle while a
    // completed game update is pending cancels that request, without replay.
    for(const char* map:{"briefinginteraction","cinematic","loading","pausemenu","driving","map_briefing"}) {
        pending.Begin(9000,43,4);
        assert(pending.Step(9000,true,{Updating,0,1},43,4)==Decision::Wait);
        const bool world=fc2vr::input::FreecamWorld(map);
        interior.Publish({9010,10,43,world?0u:uint32_t(Controls)},true);
        assert(pending.Step(9011,world,Evaluate(interior.sample,9011,43,10,0),43,4)==Decision::Reject);
        assert(pending.Step(9020,true,{0,0,0},43,4)==Decision::Idle);
    }
    std::puts("Freecam indoor policy, busy ownership and pending-entry regressions passed");
}
