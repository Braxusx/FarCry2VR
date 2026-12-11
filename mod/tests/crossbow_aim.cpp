#include "../src/common/crossbow_aim.h"
#include <cassert>
#include <cstdio>
#include <limits>
using namespace fc2vr::crossbow_aim;
int main(){
    const Vec3 sight{0,1,0};
    for(float distance:{2.f,10.f,50.f,300.f})for(float offset:{-.12f,.12f}) {
        Vec3 muzzle{offset,.2f,-.08f},target{0,distance,0};
        const auto d=TowardReticle(muzzle,sight,target);
        const auto hit=Add(muzzle,Scale(d,(target.y-muzzle.y)/d.y));
        assert(std::fabs(hit.x)<1e-5f&&std::fabs(hit.z)<1e-5f);
        assert(d.x*offset<0); // correction changes with actual muzzle position
    }
    for(Vec3 target: {Vec3{0,0,0},Vec3{1,-1,0},Vec3{8,.1f,0},Vec3{std::numeric_limits<float>::quiet_NaN(),1,0}}){
        auto d=TowardReticle({0,0,0},sight,target);assert(d.x==0&&d.y==1&&d.z==0);
    }
    puts("PASS: scope-to-muzzle convergence at 2/10/50/300m on either side; close/behind/invalid guards");
}
