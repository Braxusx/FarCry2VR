#include "../src/common/motion_steering.h"
#include "../src/common/pose_authority.h"
#include <cassert>
#include <limits>

using namespace fc2vr::wheel;

// Controller positions are in XR LOCAL. The seat can face away from -Z.
static Rim Bars(bool leftHanded,float yaw=0) {
    const Vec3 across{std::cos(yaw),0,std::sin(yaw)};
    const Vec3 forward{across.z,0,-across.x};
    const Vec3 center{.066f,1.376f,-.421f};
    Rim bar;
    assert(DriverHandlebars(Add(center,Scale(across,-.39f)),Add(center,Scale(across,.39f)),
        across,forward,leftHanded,bar));
    return bar;
}

static void CheckTurn(bool leftHanded,float yaw,unsigned grips) {
    Steering wheel;
    Input input;
    input.allowed=input.headTracked=input.useRim=input.tracked[0]=input.tracked[1]=true;
    input.fullLockDegrees=45;
    const Rim rest=Bars(leftHanded,yaw);
    input.rim=rest;
    auto tick=[&]() {
        ++input.sequence;input.seconds+=1./90;
        return wheel.Update(input);
    };
    auto turn=[&](float degrees,unsigned mask) {
        const float a=degrees*.01745329252f;
        const auto lever=Add(Scale(rest.right,.39f*std::cos(a)),Scale(rest.up,-.39f*std::sin(a)));
        for(int role=0;role<2;++role) {
            const int side=role^int(leftHanded);
            input.hand[role]=Add(rest.center,Scale(lever,side?1.f:-1.f));
            input.squeeze[role]=(mask&(1u<<role))?1.f:0.f;
        }
        return tick();
    };
    assert(!turn(0,grips).engaged); // entering with a grip down
    assert(!turn(0,0).engaged);
    auto o=turn(0,grips);
    assert(o.engaged && o.rimGrip && o.axis==0);
    for(int i=0;i<2;++i) if(grips&(1u<<i)) {
        assert(o.held[i]);
        assert(std::fabs(std::remainder(rest.nativePhase[i]+o.contactOffset[i]-
            rest.nativePhase[i^int(leftHanded)],6.28318531f))<.00001f);
    }
    for(int d=3;d<=48;d+=3) o=turn(float(d),grips);
    assert(o.axis==1 && std::fabs(o.degrees-48)<.001f);
    // A hill, animated steering pivot or head turn cannot steer a stationary hand.
    input.rim=Bars(leftHanded,yaw+.11f);
    input.rim.center=Add(rest.center,{-.044f,.085f,.052f});
    input.forward={1,0,0};
    assert(std::fabs(tick().degrees-48)<.001f);
    for(int d=45;d>=-45;d-=3) {
        o=turn(float(d),grips);
        assert(std::fabs(o.degrees-d)<.001f);
    }
    assert(o.axis<-.999f);
    input.rim=rest;
    for(int d=-42;d<=0;d+=3) o=turn(float(d),grips);
    assert(o.axis==0);
    // Join at the animated handle, drop one hand and steer with the other.
    assert(turn(0,3).engaged);
    assert(turn(4,3).axis>0);
    assert(std::fabs(turn(8,1).degrees-8)<.001f);
    assert(std::fabs(turn(12,3).degrees-12)<.001f);
    assert(std::fabs(turn(16,2).degrees-16)<.001f);
    input.tracked[1]=false;
    assert(!tick().engaged);
    input.tracked[1]=true;
    assert(!turn(0,2).engaged);
    turn(0,0);
    assert(turn(0,grips).engaged);
    assert(turn(-4,grips).axis<0);
    assert(!turn(-4,0).engaged);
    assert(turn(0,grips).axis==0);
    input.allowed=false;
    assert(!tick().engaged);
}

int main() {
    fc2vr::authority::Stamp recent{};
    recent.focused=recent.synced=true;recent.sequence=8;recent.receivedMs=1000;
    assert(!BriefPublicationGap(recent,1304));
    assert(BriefPublicationGap(recent,1304,990));
    assert(!Fresh(recent,recent,1304));
    assert(!BriefPublicationGap(recent,1351,990));
    assert(!BriefPublicationGap(recent,1304,800));
    recent.focused=false;
    assert(!BriefPublicationGap(recent,1304,990));
    assert(HandlebarDegrees(27.f)==27.f && HandlebarDegrees(-27.f)==-27.f);
    assert(HandlebarDegrees(80.f)==45.f && HandlebarDegrees(-80.f)==-45.f);
    for(bool leftHanded:{false,true}) for(float yaw:{0.f,1.3f,-2.2f})
        for(unsigned grips:{1u,2u,3u}) CheckTurn(leftHanded,yaw,grips);
    Input input;
    input.allowed=input.headTracked=input.useRim=input.tracked[0]=true;
    input.rim=Bars(false);
    Steering wheel;
    auto tick=[&](){++input.sequence;input.seconds+=1./90;return wheel.Update(input);};
    tick();
    input.squeeze[0]=1;
    for(Vec3 p:{input.rim.center,HandlePosition(input.rim,1),Add(input.rim.center,{0,0,-.39f})}) {
        input.hand[0]=p;
        assert(!tick().engaged); // stem, wrong grip, empty part of a wheel
    }
    input.hand[0]=HandlePosition(input.rim,0);
    assert(tick().engaged);
    input.expectBars=true;
    const auto bars=input.rim;
    input.seconds+=.219;
    input.rim={};
    input.tracked[1]=true;input.hand[1]=HandlePosition(bars,1);input.squeeze[1]=1;
    auto delayed=tick();
    assert(delayed.held[0] && !delayed.held[1] && delayed.degrees==0);
    // A second hand cannot acquire from an old model. The first can
    // still release, lose tracking or expire in the same gap.
    auto saved=wheel;
    input.squeeze[0]=0;
    assert(!tick().engaged);
    input.squeeze[0]=1;input.tracked[0]=false;wheel=saved;
    assert(!tick().engaged);
    input.tracked[0]=true;wheel=saved;
    input.seconds+=.13;
    assert(!tick().engaged);
    input.rim=bars;input.squeeze[0]=input.squeeze[1]=0;tick();
    input.squeeze[0]=1;assert(tick().held[0]);
    input.receivedMs=1000;
    assert(tick().held[0]);
    input.rim={};input.receivedMs+=297;input.seconds+=.40;
    auto resumed=tick();
    assert(resumed.held[0] && resumed.degrees==0);
    input.receivedMs+=60;
    assert(!tick().engaged); // last live geometry has aged out
    input.rim=bars;input.receivedMs=0;
    input.squeeze[0]=0;tick();
    input.squeeze[0]=1;assert(tick().held[0]);
    input.seconds+=.5;
    assert(!tick().engaged);
    Rim bar;
    const Vec3 x{1,0,0},forward{0,0,-1};
    assert(!DriverHandlebars({},x,x,x,false,bar));
    assert(!DriverHandlebars({}, {.15f,0,0},x,forward,false,bar));
    assert(!DriverHandlebars({}, {-.78f,0,0},x,forward,false,bar));
    assert(!DriverHandlebars({}, {.78f,.35f,0},x,forward,false,bar));
    assert(!DriverHandlebars({}, {std::numeric_limits<float>::quiet_NaN(),0,0},x,forward,false,bar));
}
