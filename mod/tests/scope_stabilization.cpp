#include "../src/common/scope_stabilization.h"
#include "../src/common/optic_trials.h"
#include <cassert>
#include <cstdio>
#include <limits>
using namespace fc2vr::presentation;
using namespace fc2vr::physical_scope;
static Matrix Yaw(float a){auto m=Identity();m[0]=m[5]=std::cos(a);m[1]=std::sin(a);m[4]=-m[1];return m;}
static bool Near(const Matrix& a,const Matrix& b,float tolerance=2e-5f){for(unsigned i=0;i<16;++i)if(std::fabs(a[i]-b[i])>tolerance)return false;return true;}
static StabilizationOwner Owner(){return {1,2,3,4,{5,6},7,true};}
int main(){
    assert(!optic_trials::PhysicalScopes() && !optic_trials::Stabilization());
    const auto baseline=optic_trials::CorrectionGeneration();
    optic_trials::SetGunstock(true);
    assert(optic_trials::Gunstock() && !optic_trials::PhysicalScopes());
    assert(optic_trials::CorrectionGeneration()==baseline+1);
    optic_trials::SetPhysicalScopes(true);
    optic_trials::SetGunstock(true);
    assert(optic_trials::CorrectionGeneration()==baseline+1);
    optic_trials::SetGunstock(false);
    assert(!optic_trials::Gunstock() && optic_trials::PhysicalScopes());
    optic_trials::SetPhysicalScopes(false);
    assert(!optic_trials::Stabilization() && optic_trials::CorrectionGeneration()==baseline+2);
    Stabilizer filter;Matrix correction;auto owner=Owner();
    assert(filter.Update(owner,1,1,true,.035f,Identity(),correction));assert(Near(correction,Identity()));
    double rawEnergy=0,filteredEnergy=0;
    for(unsigned i=2;i<182;++i){const float a=(i&1)?.001745329f:-.001745329f;const auto target=Yaw(a);
        assert(filter.Update(owner,i,1+(i-1)/90.,true,.035f,target,correction));
        const auto shown=Multiply(target,correction);const float angle=RotationAngle(Identity(),shown);
        rawEnergy+=a*a;filteredEnergy+=angle*angle;
        assert(RotationAngle(target,shown)<=Stabilizer::MaxCorrection+1e-5f);
    }
    assert(filteredEnergy<rawEnergy*.45);
    // The old 0.35-degree knee weakened smoothing on normal half-degree
    // tremor. Measure a continuous 10 Hz trace at the installed 55 ms setting.
    {
        Stabilizer scoped;Matrix fix;double raw=0,smoothed=0;
        for(unsigned i=0;i<450;++i) {
            const float a=.008726646f*std::sin(float(i)*6.283185307f*10.f/90.f);
            auto input=Yaw(a);
            assert(scoped.Update(owner,i+1,i/90.,true,.055f,input,fix));
            if(i>90){const auto value=RotationAngle(Identity(),Multiply(input,fix));raw+=a*a;smoothed+=value*value;}
        }
        const double ratio=std::sqrt(smoothed/raw);
        std::printf("scope tremor RMS ratio (filtered/raw): %.3f\n",ratio);
        assert(ratio<.5);
    }
    const auto before=correction;
    {
        Stabilizer ads,ordinary;Matrix a,b;double adsEnergy=0,ordinaryEnergy=0;
        for(unsigned i=1;i<=450;++i) {
            const auto input=Yaw(.008726646f*std::sin(i*6.283185307f*10/90));
            assert(ads.Update(owner,i,i/90.,true,.055f,input,a,true));
            assert(ordinary.Update(owner,i,i/90.,true,.055f,input,b));
            if(i>90){const float x=RotationAngle(Identity(),Multiply(input,a)),y=RotationAngle(Identity(),Multiply(input,b));adsEnergy+=x*x;ordinaryEnergy+=y*y;}
        }
        assert(adsEnergy<ordinaryEnergy*.5);
        std::printf("ADS jitter RMS relative to prior filter: %.3f\n",std::sqrt(adsEnergy/ordinaryEnergy));
        assert(ads.Update(owner,451,451/90.,true,.055f,Yaw(.4f),a,true));assert(Near(a,Identity(),1e-4f));
    }
    {
        Stabilizer warm,restarting;Matrix warmCorrection,oldCorrection;
        double warmEnergy=0,oldEnergy=0;
        for(unsigned i=1;i<=360;++i) {
            const auto target=Yaw(.008726646f*std::sin(i*6.283185307f*10/90));
            const bool inEyeBox=i%3!=0;
            assert(warm.Update(owner,i,i/90.,true,.055f,target,warmCorrection));
            restarting.Update(owner,i,i/90.,inEyeBox,.055f,target,oldCorrection);
            if(inEyeBox&&i>90) {
                const float a=RotationAngle(Identity(),Multiply(target,warmCorrection));
                const float b=RotationAngle(Identity(),Multiply(target,oldCorrection));
                warmEnergy+=a*a;oldEnergy+=b*b;
            }
        }
        assert(warmEnergy<oldEnergy*.3);
        std::printf("eye-box boundary jitter ratio (warm/restarting): %.3f\n",std::sqrt(warmEnergy/oldEnergy));
    }
    assert(filter.Update(owner,181,3,true,.035f,Yaw(.3f),correction));assert(Near(correction,before));
    assert(filter.Update(owner,182,3.011,true,.035f,Yaw(.3f),correction));assert(Near(correction,Identity(),1e-4f));
    // A smooth deliberate turn remains bounded at all frame rates.
    for(double hz:{45.,72.,90.,120.}){
        filter.Clear();assert(filter.Update(owner,1,0,true,.035f,Identity(),correction));
        for(unsigned i=2;i<180;++i){auto target=Yaw(float(i-1)*.5f/float(hz));
            assert(filter.Update(owner,i,(i-1)/hz,true,.035f,target,correction));
            assert(RotationAngle(target,Multiply(target,correction))<=Stabilizer::MaxCorrection+1e-5f);
        }
    }
    // Exit, disabled setting, invalid data, long gaps and ownership changes
    // restart at the live pose; there is no delayed return to hip firing.
    auto restart=[&](StabilizationOwner changed){filter.Clear();filter.Update(owner,1,0,true,.035f,Identity(),correction);
        filter.Update(owner,2,.01,true,.035f,Yaw(.002f),correction);
        assert(filter.Update(changed,3,.02,true,.035f,Yaw(.004f),correction));assert(Near(correction,Identity()));};
    auto changed=owner;changed.weapon++;restart(changed);changed=owner;changed.skeleton++;restart(changed);
    changed=owner;changed.graphics++;restart(changed);changed=owner;changed.generation++;restart(changed);
    changed=owner;changed.hand[0]++;restart(changed);changed=owner;changed.hand[1]++;restart(changed);
    changed=owner;changed.room++;restart(changed);changed=owner;changed.twoHand=false;restart(changed);
    assert(!filter.Update(owner,4,.03,false,.035f,Yaw(.2f),correction));assert(Near(correction,Identity()));
    assert(filter.Update(owner,5,.04,true,.035f,Yaw(.3f),correction));assert(Near(correction,Identity()));
    assert(!filter.Update(owner,6,.05,true,0,Yaw(.4f),correction));assert(Near(correction,Identity()));
    assert(filter.Update(owner,7,.06,true,.035f,Yaw(.5f),correction));
    assert(filter.Update(owner,8,.3,true,.035f,Yaw(.6f),correction));assert(Near(correction,Identity()));
    auto invalid=Identity();invalid[1]=std::numeric_limits<float>::quiet_NaN();
    assert(!filter.Update(owner,9,.31,true,.035f,invalid,correction));assert(Near(correction,Identity()));
    // Right-hand pivot has no translation lag. Supported hand follows the
    // same rigid delta, free hand and torso retain their exact native bytes.
    Matrix targets[3]={Yaw(.1f),Yaw(.2f),Yaw(.3f)};targets[1][12]=12.5f;targets[1][13]=-4;targets[1][14]=1.7f;
    targets[0][12]=13;targets[0][13]=-4;targets[0][14]=1.7f;
    const auto left=targets[0],right=targets[1],torso=targets[2];
    assert(StabilizeControllers(targets,Yaw(.003f),false));assert(Near(targets[0],left,0));assert(Near(targets[2],torso,0));
    for(unsigned j=12;j<15;++j)assert(targets[1][j]==right[j]);
    targets[0]=left;targets[1]=right;assert(StabilizeControllers(targets,Yaw(.003f),true));
    Matrix inverse;assert(Inverse(right,inverse));const auto delta=Multiply(inverse,targets[1]);
    assert(Near(targets[0],Multiply(left,delta)));assert(Near(targets[2],torso,0));
    // Native recoil stays as an independent local animation. The exact same
    // displayed FRAME transform supplies both the scope ray and lens camera.
    auto native=Yaw(.04f);native[12]=.02f;native[14]=-.01f;
    auto animated=Multiply(native,right),shown=Multiply(animated,delta);
    assert(Near(shown,Multiply(native,targets[1])));
    auto shownWithoutRecoil=targets[1];assert(RotationAngle(shown,shownWithoutRecoil)>.039f);
    std::puts("scope_stabilization: jitter, adaptive response, cap, lifecycle, pivot and native recoil coherence PASS");
}
