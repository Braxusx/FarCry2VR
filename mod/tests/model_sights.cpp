#include "../src/common/model_sights.h"
#include "../src/common/support_pose.h"
#include <cassert>
#include <cstdio>
#include <limits>

using namespace fc2vr::presentation;
using namespace fc2vr::weapons;
using namespace fc2vr::tracking;
struct Bone { uint32_t hash; int parent; float model[16]; };

static float distance(Vec3 a,Vec3 b) {
    const auto d=Subtract(a,b);
    return std::sqrt(DotProduct(d,d));
}

int main() {
    // Rounded stock animation sample. Its horizontal offset exceeds the
    // 12 degree camera heuristic even when the input has zero tracking error.
    constexpr uint32_t key=0x4d786da0;
    Bone bones[]={{0x7a76ccdb,-1},{0xe5733bf3},{0x9bb5f9d3},{0x42acfe7d},
        {0xd431b68e},{0xaf2676da},{0x85bb2cd2},{0xd8d2cba5},{0xf8365443}};
    const Matrix frame={.9567f,-.2526f,.1449f,0,.2414f,.9662f,.0907f,0,
        -.1629f,-.0518f,.9853f,0,-.0878f,.0779f,-.0328f,1};
    std::memcpy(bones[3].model,frame.data(),sizeof bones[3].model);
    ModelSight s;
    assert(StockSight(key,bones,9,s));
    const Vec3 rear=PosePoint(frame,{.1689f,.0002f,.170f});
    const Vec3 front=PosePoint(frame,{.7239f,.0002f,.1736f});
    assert(distance(rear,s.origin)<.00001f);
    float clamped[]={s.forward.x,s.forward.y,s.forward.z};
    LimitHipSightYaw(clamped);
    const float error=10*distance(s.forward,{clamped[0],clamped[1],clamped[2]});
    assert(error>.4f);
    float maxError=0;
    for(float sign:{1.f,-1.f})for(float yaw:{0.f,.76f,-1.f})for(float pitch:{-.42f,.2f})for(float roll:{-.8f,.3f}) {
        const float c=std::cos(yaw),b=std::sin(yaw),cp=std::cos(pitch),sp=std::sin(pitch);
        const float cr=std::cos(roll),sr=std::sin(roll);
        const float fw[]={c*cp,b*cp,sp},up[]={-sp*c*cr-b*sr,-sp*b*cr+c*sr,cp*cr};
        const float de[]={s.forward.x,s.forward.y,s.forward.z},uw[]={s.up.x,s.up.y,s.up.z};
        float r[3][3];PlaceSight(r,de,uw,fw,up,sign);
        auto model=Identity();
        for(int i=0;i<3;++i)for(int j=0;j<3;++j)model[i*4+j]=r[i][j];
        assert(distance(SightDirection(model.data(),s.up),{up[0],up[1],up[2]})<.00001f);
        assert(std::abs(model_detail::Determinant(model.data())-sign)<.0001);
        auto right=Identity(),left=Identity();
        left[12]=.34f;left[13]=.12f;left[14]=-.08f;
        for(auto mode:{SupportMode::None,SupportMode::Rifle}) {
            Matrix held,other;
            assert(SupportedControllers(right,left,{mode,{},{.35f,0,0}},held,other));
            const auto world=Multiply(model,held);
            const auto origin=PosePoint(world,s.origin);
            const Vec3 dot=Add(origin,Scale(SightDirection(held.data(),{fw[0],fw[1],fw[2]}),10));
            auto visible=Subtract(PosePoint(world,front),PosePoint(world,rear));
            assert(SightUnit(visible));
            maxError=std::max(maxError,distance(dot,Add(PosePoint(world,rear),Scale(visible,10))));
        }
    }
    assert(maxError<.001f);
    assert(!StockSight(0,bones,9,s) && !StockSight(Mp5Key,bones,9,s) && !StockSight(key,bones,8,s));
    bones[1].parent=2;assert(!StockSight(key,bones,9,s));bones[1].parent=0;
    bones[3].model[0]=std::numeric_limits<float>::quiet_NaN();assert(!StockSight(key,bones,9,s));
    bones[3].model[0]=.45f;assert(!StockSight(key,bones,9,s));
    for(const auto& line:ironLines) {
        auto basis=Identity();
        const auto diff=Subtract(line.front,line.rear);
        if(diff.y>0) { basis[0]=basis[5]=0;basis[1]=-1;basis[4]=1; }
        if(diff.x<0)basis[0]=basis[5]=-1;
        assert(LocalSight(basis.data(),Scale(line.rear,.001f),diff,{0,0,1},s));
        assert(std::abs(DotProduct(s.up,s.forward))<.00001f);
    }
    std::printf("PASS virtual sight projection at 10 m: clamp deviation %.4f m, solved max %.7f m\n",error,maxError);
}
