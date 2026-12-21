// Standalone C++17 regression for the tracked ratchet and bumper approach.
#include "../src/common/vehicle_repair_socket.h"
#include <cstdio>
#include <cstdlib>

using namespace fc2vr::vehicle_repair;

static void check(bool passed, const char* scenario) {
    if (!passed) {
        std::fprintf(stderr, "Vehicle repair: %s\n", scenario);
        std::exit(1);
    }
}

static void exerciseProfile(const Profile& profile, float expectedApproachHeight) {
    const Rig rig{profile.socket, {0,0,1}, {1,0,0}, {0,1,0}, {0,0,1}, true, &profile};
    const Point facing=rig.forward*(-1.f);
    const Point atBumper=rig.hinge+rig.forward*(profile.bumperFromHinge+.35f);
    Repair repair;
    Hand hands[2]{};
    auto sample=[&] { return repair.Sample(rig,hands,.02f); };
    if (profile.ExposedEngine()) {
        const auto deck=Approach::At(rig,rig.socket-rig.up+rig.forward*.5f,facing);
        check(deck.valid && deck.reach==0 && deck.LimitStep(rig.socket,facing,.3f)==.3f,
            "working on the deck never moves or blocks the player");
        check(!Approach::At(rig,rig.socket+rig.forward*3.f,facing).valid,"distant boat offers no station");
        check(!Repair::AtHood(rig,rig.socket,0),"grabbing the exposed socket cannot start repair");
        check(!sample().opened && !repair.ToolOut(),"approaching cannot start repair");
        repair.TakeExposedTool();
        check(repair.ToolOut() && !sample().stroke,"Use supplies the ratchet with the grip released");
    } else {
        check(Approach::At(rig,atBumper-rig.up*(expectedApproachHeight-.01f),facing).valid,
            "player just inside the original bumper height can reach");
        check(!Approach::At(rig,atBumper-rig.up*(expectedApproachHeight+.01f),facing).valid,
            "player below the original bumper height cannot reach");

        hands[0].position=rig.hinge+rig.forward*profile.hoodLength-rig.up*.08f;
        hands[0].valid=hands[0].downGrip=hands[0].grabIntent=true;
        check(sample().grabbed==0,"hood grab");
        hands[0].grabIntent=false;
        hands[0].lift=.4f;
        for (int i=0; i<40; ++i) sample();
        check(repair.ToolOut(),"hood open");
        hands[0]={};
    }

    Hand& hand=hands[1];
    hand.valid=hand.downGrip=true;
    const Point normal=rig.SocketNormal(), drive=rig.DriveDirection();
    hand.down=normal*(-1.f);
    hand.forward=drive*(-1.f);
    auto at=[&](float degrees) {
        const float radians=degrees*.01745329252f;
        hand.position=rig.socket+normal*.155f+drive*(.30f*std::cos(radians))
            -rig.right*(.30f*std::sin(radians));
        return sample();
    };
    if (profile.ExposedEngine()) {
        check(!at(0).seated,"taking the tool cannot seat it automatically");
        hand.position=rig.socket+normal*.6f;
        check(!sample().seated,"position the loose tool before seating");
    }
    check(at(0).seated && Near(repair.Pose().tip,rig.socket,.001f),"tool seats at the model socket");
    check(!at(60).ratchetReturn && !at(10).stroke,"a held grip during seating cannot start work");
    hand.downGrip=false;at(0);
    hand.downGrip=true;at(0);
    check(repair.HoldingSocket(),"release and regrip the seated handle");
    check(!at(34).ratchetReturn && !at(16).stroke,"short movement cannot arm a stroke");
    check(at(36).ratchetReturn && !at(36).ratchetReturn,"one click per outward swing");
    check(!at(18).stroke && at(16).stroke,"return across seventeen degrees counts once");
    for (int i=0; i<30; ++i) check(!at(16).stroke,"holding still cannot repair");
    at(36);
    hand.downGrip=false;
    check(!at(16).stroke,"releasing cancels the stroke");
    hand.downGrip=true;
    hand.position=repair.Pose().handle;
    sample();
    check(!at(16).stroke && at(36).ratchetReturn,"regrip needs a fresh swing");
    hand.position=hand.position+normal*.30f;
    check(!sample().stroke && !at(16).stroke,"out-of-plane sweep cancels the stroke");
    at(36);
    hand.valid=false;
    sample();
    hand.valid=true;
    hand.position=repair.Pose().handle;
    sample();
    check(!at(16).stroke,"tracking loss cancels the stroke");
    check(at(85).ratchetReturn && at(5).stroke,"a full sweep still works");
    repair.Finish();
    check(!at(36).ratchetReturn && !at(16).stroke,"completed repair stays completed");
    if (profile.ExposedEngine()) {
        hand.position=hand.position+normal*.25f;
        for(int i=0;i<6;++i) check(!sample().removed,"deck movement cannot withdraw the tool");
        hand.trackedOffset=normal*.25f;
        bool removed=false;
        for(int i=0;i<6;++i) removed|=sample().removed;
        check(removed && !repair.Seated(),"withdrawing by hand finishes the fan boat");
    }
}

int main() {
    for(float height:{1.12f,1.6f,1.79f}) {
        auto rig=HatchRig({0,0,0},{1,0,0},{0,1,0},{-.85f,1.3f,height});
        check(rig.valid && rig.profile->ExposedEngine() && rig.SocketNormal().z==1,
            "barge uses a deck socket without a hood or vehicle damage component");
        check(std::fabs(height-rig.socket.z-.82f)<.001f,"seated and standing reach");
    }
    check(!HatchRig({},{},{},{0,0,1}).valid,"reject unreadable deck transform");
    constexpr float approachHeights[]{1.45f,1.475f,1.62f,1.72f,2.41f};
    static_assert(sizeof(approachHeights)/sizeof(float)==sizeof(Profiles)/sizeof(Profile));
    for (unsigned i=0; i<sizeof(Profiles)/sizeof(Profile); ++i)
        exerciseProfile(Profiles[i],approachHeights[i]);
    struct Bone { unsigned hash; int parent; };
    Bone bones[]{{FanBoat.root,-1},{0x677c1b18,0},{0x2defd4a0,0}};
    check(MatchProfile(bones,3)==&FanBoat,"stock fan boat repair skeleton");
    bones[2].hash=0;
    check(!MatchProfile(bones,3),"unknown boat skeleton rejected");
    int probes=0;
    auto healthy=[&]{ ++probes; return NeedsRepair(100,100,0); };
    auto damaged=[&]{ ++probes; return NeedsRepair(40,100,2); };
    check(ClassifyOffer(MatchProfile(bones,3),healthy)==Offer::Native &&
          ClassifyOffer(nullptr,damaged)==Offer::Native && probes==0,
          "native mission prompts survive without querying vehicle health");
    for(const Profile* profile:{&Profiles[0],&FanBoat}) {
        check(ClassifyOffer(profile,healthy)==Offer::Hidden,"healthy manual repair target suppressed");
        check(ClassifyOffer(profile,damaged)==Offer::Manual,"damaged manual repair target offered");
    }
    check(probes==4,"check health only on supported rigs");
    check(Near(FanBoat.socket,{.06f,-2.15912f,1.25f},.014f) && FanBoat.socket.y> -2.15912f,
        "fan boat socket sits on the deck-facing LOD0 engine surface");
    exerciseProfile(FanBoat,0);
    const Profile& rover=Profiles[3];
    // Downward ray against the open-hood Rover's stock LOD0 engine mesh.
    const Point engineSurface{.13f,1.97f,1.0581f};
    check(rover.root==0x114917f3 && Near(rover.socket,engineSurface,.015f)
        && rover.socket.z>=engineSurface.z,"Rover bit seats just above the front end of the engine");
    std::puts("Passed ratchet cycles and bumper approach on all five car profiles and the fan boat.");
}
