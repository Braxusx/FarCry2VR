#pragma once
#include <cmath>
#include <algorithm>
namespace fc2vr {
struct BladePush {
    float base[3]{},tip[3]{};
    bool valid=false;
    float scale=1;
    void set(const float* a,const float* b,bool fast){
        valid=true;scale=fast?.2f:1.f;
        for(int j=0;j<3;j++){base[j]=a[j];tip[j]=b[j];}
    }
    // Only the local patch of a moving sample may authorize a push.
    // Check the hand side too: a blade emerging through the far face
    // must never drag the body back toward its wielder.
    template<class Cast>
    static float pressure(const float* point,const float* previous,float dt,
                          const float* hand,const float* center,const float* velocity,
                          float* inward,Cast cast){
        if(!(dt>0 && dt<.09f))return 0;
        float travel[3],sq=0;
        for(int j=0;j<3;j++){
            travel[j]=point[j]-previous[j];sq+=travel[j]*travel[j];
        }
        if(!(sq>1e-8f && sq<dt*dt*35.f*35.f))return 0;
        float start[3],normal[3]{},len=std::sqrt(sq);
        float back=std::min(len,.018f);
        for(int j=0;j<3;j++){
            travel[j]/=len;start[j]=point[j]-back*travel[j];
        }
        if(!cast(start,travel,back+.003f,normal))return 0;
        float norm=0,approach=0,side=0,forward=0,speed=0;
        for(int j=0;j<3;j++){
            norm+=normal[j]*normal[j];
            approach-=normal[j]*travel[j];
            side-=normal[j]*(center[j]-hand[j]);
            forward-=normal[j]*(center[j]-point[j]);
            speed-=normal[j]*velocity[j];
        }
        if(!(norm>.95f && norm<1.05f && approach>.15f && side>0 && forward>0 && speed>.05f))return 0;
        for(int j=0;j<3;j++)inward[j]=-normal[j]/std::sqrt(norm);
        return std::min(speed,approach*len/dt)/std::sqrt(norm);
    }
    static float pushFraction(float length){
        // Reserve the last 8 cm for damage only. Never extend a shorter blade.
        return length>.16f ? (length-.08f)/length : .5f;
    }
    void point(float* dst,float fraction) const {
        for(int j=0;j<3;j++)dst[j]=base[j]+(tip[j]-base[j])*fraction;
    }
};
struct BladeContact {
    float hand[3]{},tip[3]{};
    double last=0,next=0;
    bool latched=false;
    unsigned probes=0;
    bool fitted=false;
    template<class Sweep,class Cast>
    bool Strike(double time,const float* h,const float* end,float speed,
                float threshold,float cooldown,Sweep sweep,Cast cast,bool useFit=false){
        probes=0;
        const double dt=time-last;
        const bool continuous=last && dt>0 && dt<.09;
        // Use the same body-relative speed sample as the audible swing.
        if(!continuous || speed<threshold*.5f)latched=false;
        bool hit=false;
        if(!latched && continuous && fitted==useFit && speed>=threshold && speed<35 && time>=next){
            auto probe=[&](const float* a,const float* b){++probes;return cast(a,b);};
            hit=sweep(hand,tip) || probe(h,end);
            // Sweep the moving edge, including thin pieces crossed between samples.
            for(int i=10;i>=1 && !hit;--i){
                float a[3],b[3];
                for(int j=0;j<3;++j){
                    a[j]=hand[j]+(tip[j]-hand[j])*(i*.1f);
                    b[j]=h[j]+(end[j]-h[j])*(i*.1f);
                }
                hit=probe(a,b);
            }
            if(!hit){
                // Fill gaps between edge paths. Probe both sides normal to
                // the swing plane, without extending the tip along the blade.
                float a[3],b[3],axis[3],travel[3],side[3];
                for(int j=0;j<3;j++){
                    a[j]=(hand[j]+h[j])*.5f;b[j]=(tip[j]+end[j])*.5f;
                    axis[j]=end[j]-h[j];travel[j]=end[j]-tip[j];
                }
                hit=probe(a,b);
                float sq=0;
                for(int j=0;j<3;j++){
                    int k=(j+1)%3,l=(j+2)%3;
                    side[j]=axis[k]*travel[l]-axis[l]*travel[k];
                    sq+=side[j]*side[j];
                }
                if(!hit && sq>1e-8f && std::isfinite(sq)){
                    float scale=.015f/std::sqrt(sq);
                    for(int sign=-1;sign<=1 && !hit;sign+=2){
                        for(int j=0;j<3;j++){
                            float delta=sign*scale*side[j];
                            a[j]=h[j]+delta;b[j]=end[j]+delta;
                        }
                        hit=probe(a,b);
                    }
                }
            }
            if(hit){latched=true;next=time+std::max(.15f,cooldown);}
        }
        last=time;fitted=useFit;
        for(int j=0;j<3;++j){hand[j]=h[j];tip[j]=end[j];}
        return hit;
    }
};
}
