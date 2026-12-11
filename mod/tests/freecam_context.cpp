#include "common/action_context.h"
#include "common/freecam_input.h"
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
static void require(bool value,const char* message) {
    if(!value){std::fprintf(stderr,"Freecam context: %s\n",message);std::exit(1);}
}
int main() {
    using namespace fc2vr::input;
    for(const char* name:{"default","gameplay","briefing","briefing_no_map"}) {
        require(FreecamWorld(name),"playable outdoor and peaceful indoor walking maps permit freecam");
        require(OnFootContext(name).locomotion,"every allowed freecam map permits native walking");
        fc2vr::freecam_input::Gate gate;
        gate.Step(0,0,false,FreecamWorld(name),true,true);
        const auto enter=gate.Step(10,3,false,FreecamWorld(name),true,false);
        require(enter.toggle && enter.captured && !enter.flight,"indoor and outdoor entry chord captures gameplay immediately");
        auto pending=gate.Step(20,0,false,FreecamWorld(name),true,true,false,true);
        require(pending.captured && !pending.flight,"pending entry remains captured in every playable map");
        auto active=gate.Step(30,0,true,FreecamWorld(name),true,true);
        require(active.captured && !active.flight,"new active mode consumes its neutral entry sample");
        active=gate.Step(40,0,true,FreecamWorld(name),true,false);
        require(active.captured && active.flight,"flight controls work indoors while player controls stay blocked");
        const auto exit=gate.Step(50,3,true,FreecamWorld(name),true,false);
        require(exit.toggle && exit.captured && !exit.flight,"indoor exit chord remains available");
        auto held=gate.Step(60,0,false,FreecamWorld(name),true,false);
        require(held.captured,"held trigger cannot reach native gameplay after indoor exit");
        held=gate.Step(70,0,false,FreecamWorld(name),true,true);
        require(held.captured,"indoor exit neutral release is consumed");
        require(!gate.Step(80,0,false,FreecamWorld(name),true,false).captured,"gameplay resumes after indoor exit and release");
    }
    for(const char* name:{"briefinginteraction","map_briefing","mapcompass","watch","healPlayer",
             "menus","pausemenu","cinematic","lyingdown","machete_finish","ladder",
             "buddydown","buddydown_cradle","buddydown_execute","driving","map_driving",
             "passenger","in_vehicle","ied_in_vehicle","vehicle_transitions","using_mounted_weapon",
             "paragliderdriving","mortar","ied","loading","405707ae","7e20a764","unknown"}) {
        require(!FreecamWorld(name),"menus, loading, scripted/vehicle/gadget and unknown maps cannot enter freecam");
        fc2vr::freecam_input::Gate gate;
        gate.Step(0,0,false,FreecamWorld(name),true,true);
        auto denied=gate.Step(10,3,false,FreecamWorld(name),true,false);
        require(!denied.toggle && !denied.captured,"ineligible context cannot capture or request freecam");
        auto carried=gate.Step(20,3,false,FreecamWorld("briefing"),true,false);
        require(!carried.toggle,"held sticks from excluded context cannot enter on arrival indoors");
        gate.Step(30,0,false,true,true,true);
        require(gate.Step(40,3,false,true,true,false).toggle,"fresh indoor chord works after excluded context release");
    }
    require(!FreecamWorld(nullptr) && !FreecamWorld(""),"absent map is not a playable-world default");
    require(OnFootContext("briefinginteraction").interaction && !OnFootContext("briefinginteraction").locomotion,
        "dialogue remains interaction-only and does not gain movement authority");
    require(OnFootContext("mapcompass").locomotion && !FreecamWorld("mapcompass"),
        "native walking with map open does not grant detached-camera authority");
    std::puts("Freecam indoor/outdoor eligibility and capture/exit regressions passed");
}
