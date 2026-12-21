#include "../src/common/quad_view.h"
#include "../src/common/render_visibility_config.h"
#include "../src/common/ride_detector.h"
#include <cassert>
#include <cmath>
using namespace fc2vr::tracking;

int main() {
    using fc2vr::render_visibility::PrimaryWorldPasses;
    // In the clip, controls are cinematic but the renderer is still looking
    // through the tracked eyes. Only the identified ATV gets this exception.
    for(bool ride:{false,true}) {
        auto clip=PrimaryWorldPasses(true,0,ride,false,false,false,true);
        assert(clip.binocular && !clip.normalOnFoot && !clip.localMap);
        assert(!PrimaryWorldPasses(false,0,ride,false,false,false,true).binocular);
        assert(!PrimaryWorldPasses(true,0,ride,false,false,true,true).binocular);
        assert(!PrimaryWorldPasses(true,0,ride,false,false,false,false).binocular);
        assert(!PrimaryWorldPasses(true,2,ride,false,false,false,true).binocular);
        assert(PrimaryWorldPasses(true,1,ride,false,false,false).binocular);
    }
    auto foot=PrimaryWorldPasses(true,0,false,true,false,false);
    assert(foot.binocular && foot.normalOnFoot && !foot.localMap);
    for(int hz:{45,72,90,120}) {
        QuadView view;
        RideDetector detector;
        const double dt=1000./hz;
        auto tick=[&](double t,bool seated,bool clip,GameBasis eye=GameBasis{}) {
            bool leaving=view.Update(t,seated?1:0,seated?1:0,clip,false);
            view.Apply(eye);
            // Reproduce the sliding capsule after the 1.3 s exit.
            const Vec3 pos{float(.00015*std::clamp(t-1600,0.,1500.)),0,0};
            bool ride=detector.Update(t,pos,10,11,true,false,seated,clip || leaving,1.67f);
            assert(ride==seated && (leaving || seated || t>=3600));
            assert(view.Cover()==0);
            return eye;
        };
        for(double t=0;t<300;t+=dt) {
            const auto eye=tick(t,true,false);
            assert(eye.P.z>=0 && eye.P.z<=.09f);
            if(t>180)assert(eye.P.z==.09f);
        }
        for(double t=300;t<1600;t+=dt) {
            auto eye=tick(t,false,true);
            if(t>600)assert(eye.P.z==0);
        }
        GameBasis eye;
        eye.P.x=.097f;
        eye.F={std::sin(.186f),std::cos(.186f),0};eye.R={eye.F.y,-eye.F.x,0};
        auto first=tick(1600,false,false,eye);
        assert(std::fabs(first.P.x)<1e-5f && std::fabs(first.F.x)<1e-5f);
        for(double t=1600+dt;t<=3700;t+=dt) {
            eye.P.y+=.002f;
            auto v=tick(t,false,false,eye);
            assert(v.P.y==eye.P.y);
            if(t>=1740) assert(v.P.x==eye.P.x && v.F.x==eye.F.x);
        }
    }
    // A relocation onto the vehicle can skip the cinematic entirely.
    QuadView cut;
    GameBasis eye;
    for(int t:{0,200}) {
        assert(!cut.Update(t,1,1,false,false));
        eye={};cut.Apply(eye);
    }
    assert(cut.Update(210,0,0,false,false));
    eye={};eye.P.z=.78f;cut.Apply(eye);
    assert(cut.Cover()==1);
    assert(cut.Update(455,0,0,false,false) && cut.Cover()>0 && cut.Cover()<1);
    assert(cut.Update(550,0,0,false,false) && cut.Cover()==0);
    assert(!cut.Update(560,0,1,false,false)); // car
    eye={};cut.Apply(eye);assert(eye.P.z==0);
    assert(!cut.Update(570,1,1,false,false));
    assert(!cut.Update(800,1,1,false,false));
    assert(!cut.Update(810,0,0,true,true)); // loading
    eye={};cut.Apply(eye);assert(eye.P.z==0 && cut.Cover()==0);

    // The taxi can still acquire passenger controls without an explicit seat.
    RideDetector taxi;
    for(int t=0;t<1300;t+=10) {
        assert(!cut.Update(t,0,0,false,false));
        taxi.Update(t,{.001f*t,0,0},1,2,true,false,false,false,1.38f);
    }
    assert(taxi.PassengerControls());
}
