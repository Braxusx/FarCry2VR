#include "common/desert_eagle_sight.h"
#include "common/support_pose.h"
#include <cassert>
#include <cstdio>
#include <limits>
using namespace fc2vr::presentation;
struct Bone {std::uint32_t hash;int parent;float model[16];};
static Vec3 Unit(Vec3 v){const float n=std::sqrt(v.x*v.x+v.y*v.y+v.z*v.z);return {v.x/n,v.y/n,v.z/n};}
static Matrix Rot(float a,int axis){auto m=Identity();int x=(axis+1)%3,y=(axis+2)%3;m[x*4+x]=m[y*4+y]=std::cos(a);m[x*4+y]=std::sin(a);m[y*4+x]=-std::sin(a);return m;}
static void Close(Vec3 a,Vec3 b,float tolerance=1e-5f){assert(std::fabs(a.x-b.x)<tolerance&&std::fabs(a.y-b.y)<tolerance&&std::fabs(a.z-b.z)<tolerance);}
int main(){
    // Complete stock rig; root hash is CRC32("DesertEagle").
    const std::uint32_t hashes[]={0x2a38e029,0xe5733bf3,0x9bb5f9d3,0x42acfe7d,0xd431b68e,0xaf2676da,0xde8c7427,0x85bb2cd2,0xf8365443};
    Bone bones[9]{};
    for(int i=0;i<9;++i){bones[i].hash=hashes[i];bones[i].parent=i?0:-1;memcpy(bones[i].model,Identity().data(),64);}
    // Independent samples from stock mesh vertices: centre of rear notch's
    // upper inner edges, and centre of front blade's highest edge.
    const Vec3 rear{(.0008328906f+.005898972f)*.5f,-.007352262f,.11622161f};
    const Vec3 front{(.0022062561f+.0041289255f)*.5f,.22476566f,.1183436f};
    const Vec3 frameOrigin{.00318285f,-.10455895f,-.01187887f};
    unsigned cases=0;
    for(float scale:{.7f,1.f,1.2f})for(int i=0;i<160;++i){
        auto model=Multiply(Rot(i*.037f,0),Rot(i*.051f,2));
        model[12]=.13f;model[13]=-.23f;model[14]=.19f;
        auto frame=Identity();frame[12]=frameOrigin.x;frame[13]=frameOrigin.y;frame[14]=frameOrigin.z;
        frame=Multiply(frame,model);memcpy(bones[3].model,frame.data(),64);
        auto world=Multiply(Rot(i*.019f,1),Rot(i*.023f,2));
        for(int r=0;r<3;++r)for(int c=0;c<3;++c)world[r*4+c]*=scale;
        world[12]=3.f;world[13]=-2.f;world[14]=1.5f;
        const auto visible=Multiply(model,world);
        const auto actualRear=PosePoint(visible,rear),actualFront=PosePoint(visible,front);
        const auto intended=Unit(fc2vr::tracking::Subtract(actualFront,actualRear));
        float o[3]{},d[3]{},u[3]{};
        assert(fc2vr::weapons::DesertEagleSight(bones,9,world.data(),o,d,u));
        Close({o[0],o[1],o[2]},actualRear);Close({d[0],d[1],d[2]},intended);
        assert(std::fabs(d[0]*u[0]+d[1]*u[1]+d[2]*u[2])<1e-5f);
        assert(std::fabs(u[0]*u[0]+u[1]*u[1]+u[2]*u[2]-1)<1e-5f);
        // A shot's line passes through the visible front post and the same
        // point at 25 metres, regardless of hand pose or world transform.
        const auto target=fc2vr::tracking::Add(actualRear,fc2vr::tracking::Scale(intended,25));
        Close({o[0]+25*d[0],o[1]+25*d[1],o[2]+25*d[2]},target,6e-5f);
        // Slide motion must not pull the shot away from the fixed barrel.
        bones[7].model[13]=-float(i)*.001f;
        float o2[3],d2[3],u2[3];assert(fc2vr::weapons::DesertEagleSight(bones,9,world.data(),o2,d2,u2));
        assert(!memcmp(o,o2,12)&&!memcmp(d,d2,12));++cases;
    }
    auto world=Identity();float o[3]{7,8,9},d[3]{7,8,9},u[3]{7,8,9};
    const auto rejected=[&]{assert(!fc2vr::weapons::DesertEagleSight(bones,9,world.data(),o,d,u));assert(o[0]==7&&d[0]==7&&u[0]==7);};
    bones[0].hash^=1;rejected();bones[0].hash^=1;
    bones[3].parent=1;rejected();bones[3].parent=0;
    world[0]=std::numeric_limits<float>::quiet_NaN();rejected();world=Identity();
    for(int k=0;k<12;++k)world[k]=0;rejected();world=Identity();
    bones[3].model[0]=std::numeric_limits<float>::infinity();rejected();
    assert(!fc2vr::weapons::DesertEagleSight(bones,8,world.data(),o,d,u));
    assert(!fc2vr::weapons::DesertEagleSight<Bone>(nullptr,9,world.data(),o,d,u));
    std::printf("PASS: %u Desert Eagle sight/shot cases, stock mesh centering, rotation/scale, slide independence and foreign/invalid rig rejection\n",cases);
}
