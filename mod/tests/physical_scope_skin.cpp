#include "../src/common/physical_scope_skin.h"
#include "../src/common/physical_scope.h"
#include "../src/common/scope_stabilization.h"
#include <cassert>
#include <cstdio>
using namespace fc2vr::presentation;
using namespace fc2vr::physical_scope;
static Matrix Turn(float a){auto m=Identity();m[0]=m[5]=std::cos(a);m[1]=std::sin(a);m[4]=-m[1];return m;}
static fc2vr::authority::Stamp Stamp(){fc2vr::authority::Stamp s{};s.sequence=10;s.receivedMs=100;s.generation=2;s.handGeneration[1]=3;s.focused=s.synced=true;return s;}
static Vec3 Point(const Matrix& m,Vec3 p){return {p.x*m[0]+p.y*m[4]+p.z*m[8]+m[12],p.x*m[1]+p.y*m[5]+p.z*m[9]+m[13],p.x*m[2]+p.y*m[6]+p.z*m[10]+m[14]};}
static void Near(Vec3 a,Vec3 b){assert(std::fabs(a.x-b.x)<2e-5f&&std::fabs(a.y-b.y)<2e-5f&&std::fabs(a.z-b.z)<2e-5f);}
int main(){
    const auto* profile=Find(0x70ad3c10);assert(profile&&profile->skinned&&profile->frameBone==1&&profile->frameName==0x743913c9);
    Matrix models[18],bind[14],data[14];std::int32_t remap[14];
    for(unsigned i=0;i<18;++i){models[i]=Turn(.01f*i);models[i][12]=.001f*i;}
    for(unsigned i=0;i<14;++i){bind[i]=Turn(-.02f*i);bind[i][14]=-.003f*i;remap[i]=i+1;data[i]=Multiply(bind[i],models[remap[i]]);}
    std::memcpy(bind[0].data(),profile->frameInverseBind,64);data[0]=Multiply(bind[0],models[1]);
    const SkinOwner owner{1,2,3,profile->key};const auto stamp=Stamp();SkinFrame skin;
    assert(skin.Capture(owner,stamp,models,18,bind,remap,data,14,false,1,bind[0]));
    assert(!skin.Capture(owner,stamp,models,18,bind,remap,data,14,true,1,bind[0]));
    auto wrongBind=bind[0];wrongBind[12]+=.01f;
    assert(!skin.Capture(owner,stamp,models,18,bind,remap,data,14,false,1,wrongBind));
    assert(skin.Matches(owner,stamp,100,data,14,models[1]));
    for(unsigned i=0;i<4;++i){auto bad=owner;if(i==0)bad.weapon++;if(i==1)bad.graphics++;if(i==2)bad.bones++;if(i==3)bad.key++;
        assert(!skin.Matches(bad,stamp,100,data,14,models[1]));}
    auto lost=stamp;lost.focused=false;assert(!skin.Matches(owner,lost,100,data,14,models[1]));
    lost=stamp;lost.generation++;assert(!skin.Matches(owner,lost,100,data,14,models[1]));
    lost=stamp;lost.handGeneration[1]++;assert(!skin.Matches(owner,lost,100,data,14,models[1]));
    assert(!skin.Matches(owner,stamp,201,data,14,models[1]));assert(!skin.Matches(owner,stamp,99,data,14,models[1]));
    Matrix reused[14];std::memcpy(reused,data,sizeof data);assert(!skin.Matches(owner,stamp,100,reused,14,models[1]));
    data[0][12]+=.01f;assert(!skin.Matches(owner,stamp,100,data,14,models[1]));data[0][12]-=.01f;
    const auto prior=skin;const auto old=remap[0];remap[0]=2;
    assert(!skin.Capture(owner,stamp,models,18,bind,remap,data,14,false,1,bind[0]));assert(skin.owner==prior.owner&&skin.output==prior.output);
    remap[0]=-1;assert(!skin.Capture(owner,stamp,models,18,bind,remap,data,14,false,1,bind[0]));
    remap[0]=18;assert(!skin.Capture(owner,stamp,models,18,bind,remap,data,14,false,1,bind[0]));remap[0]=old;
    // Geometry is inverse-bound once. Native rendering applies bind*animated
    // model*world, followed by the same controller delta as the lens camera.
    for(unsigned n=0;n<180;++n){
        auto animated=Turn(.01f*n);animated[12]=.02f*std::sin(float(n));animated[14]=.005f*n;
        auto world=Turn(-.005f*n);world[12]=12;world[13]=-4;world[14]=1;
        auto controller=Turn(.003f*n);controller[12]=12.2f;controller[13]=-3.9f;controller[14]=1.6f;
        Matrix targets[3]={controller,controller,Identity()};assert(StabilizeControllers(targets,Turn(.002f),true));
        Matrix inverse;assert(Inverse(controller,inverse));const auto late=Multiply(inverse,targets[1]);
        const auto nativeVertex=Vec3{.03f,.22f,.14f};const auto boundVertex=Point(bind[0],nativeVertex);
        const auto skinWorld=Multiply(Multiply(bind[0],animated),world);
        const auto frameWorld=Multiply(animated,world);
        Near(Point(Multiply(skinWorld,late),nativeVertex),Point(Multiply(frameWorld,late),boundVertex));
        Lens lens;assert(BuildLens(*profile,Multiply(frameWorld,late).data(),lens));
        Near(lens.center,Point(Multiply(frameWorld,late),profile->center));
    }
    std::puts("physical_scope_skin: native skin proof, ownership/resource reuse, remap validation and 180 animated late-pose cases PASS");
}
