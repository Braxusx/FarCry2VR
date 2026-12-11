#include "common/support_pose.h"
#include <cassert>
#include <cstdio>
#include <limits>
using namespace fc2vr::presentation;
using fc2vr::launchers::Rig;
static void Equal(const Matrix& a,const Matrix& b){for(unsigned i=0;i<16;++i)assert(std::fabs(a[i]-b[i])<3e-5f);}
static Matrix Pose(float angle,Vec3 translation){auto m=Identity();m[0]=m[5]=std::cos(angle);m[1]=std::sin(angle);m[4]=-m[1];m[12]=translation.x;m[13]=translation.y;m[14]=translation.z;return m;}
int main(){
    struct Sample {std::uint32_t key;Rig rig;Vec3 adsWrist;float minimumDrift;};
    // Actual shipped ADS frame-zero wrist translations, sampled independently
    // from the standing clips used by the production grip table.
    const Sample samples[]={
        {M16Key,Rig::None,{.08759149284f,.06147502252f,-.05928244068f},.21f},
        {DragunovKey,Rig::None,{.09031260838f,.05847284362f,-.05296493783f},.26f},
        {AS50Key,Rig::None,{.4567544108f,.03483802156f,-.07906209308f},.18f},
        {M1903Key,Rig::None,{.3654426345f,.01132178261f,.09367889984f},.02f},
        {fc2vr::launchers::GustafHoldKey,Rig::Gustaf,{.1581570292f,.1329504476f,-.1679981511f},.12f}};
    unsigned cases=0;
    for(const auto& sample:samples){
        const auto* native=ScopedWeaponWrist(sample.key,sample.rig);assert(native&&detail::Rigid(*native));
        const auto grip=ScopedWeaponForegrip(sample.key,sample.rig);
        const auto difference=fc2vr::tracking::Subtract(grip,sample.adsWrist);
        assert(std::sqrt(fc2vr::tracking::DotProduct(difference,difference))>sample.minimumDrift);
        auto oldAds=*native;oldAds[12]=sample.adsWrist.x;oldAds[13]=sample.adsWrist.y;oldAds[14]=sample.adsWrist.z;
        for(unsigned i=0;i<120;++i){
            auto right=Pose(i*.052f,{.3f,-.4f,1.2f});
            auto tilt=Identity();tilt[5]=tilt[10]=std::cos(i*.03f);tilt[6]=std::sin(i*.03f);tilt[9]=-tilt[6];right=Multiply(tilt,right);
            const auto unchanged=right;Matrix fixed{};
            assert(PoseScopedSupport(sample.key,sample.rig,right,fixed));Equal(right,unchanged);
            const auto point=PosePoint(right,grip);
            assert(std::fabs(fixed[12]-point.x)<2e-6f&&std::fabs(fixed[13]-point.y)<2e-6f&&std::fabs(fixed[14]-point.z)<2e-6f);
            auto exact=*native;exact[12]=grip.x;exact[13]=grip.y;exact[14]=grip.z;Equal(fixed,Multiply(exact,right));
            // Production applies this delta to the wrist/finger subtree.
            const auto animated=Multiply(oldAds,right);Matrix inverse;assert(Inverse(animated,inverse));
            const auto delta=Multiply(inverse,fixed);Equal(Multiply(animated,delta),fixed);
            const auto finger=Pose(.4f,{.03f,.04f,.01f});
            Equal(Multiply(Multiply(finger,animated),delta),Multiply(finger,fixed));
            // Both late tracking and virtual-stock corrections carry the gun
            // and this grip together, preserving their complete relationship.
            const auto late=Pose(.027f,{.004f,.002f,-.003f});Matrix after{};
            assert(PoseScopedSupport(sample.key,sample.rig,Multiply(right,late),after));
            Equal(after,Multiply(fixed,late));++cases;
        }
    }
    Matrix output=Pose(.2f,{5,6,7});const auto sentinel=output;
    for(auto key:{0u,0x70ad3c10u,0x003d369cu,0x08c66af9u}){
        assert(!PoseScopedSupport(key,Rig::None,Identity(),output));Equal(output,sentinel);
    }
    auto bad=Identity();bad[0]=2;assert(!PoseScopedSupport(M16Key,Rig::None,bad,output));Equal(output,sentinel);
    bad=Identity();bad[12]=std::numeric_limits<float>::quiet_NaN();assert(!PoseScopedSupport(M16Key,Rig::None,bad,output));Equal(output,sentinel);
    std::printf("PASS: %u scoped-grip cases; actual ADS displacement reproduced, fixed wrist/steering agreement, finger subtree, late-pose coherence and invalid/unrelated guards\n",cases);
}
