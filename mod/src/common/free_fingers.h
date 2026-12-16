#pragma once
#include "hold_transition.h"
#include <algorithm>

namespace fc2vr::presentation {
using FingerPose=std::array<Matrix,15>;
inline constexpr uint32_t PlayerFingerHashes[15][2]={
        {0x708401f6,0x14869815},{0xe98d504c,0x8d8fc9af},{0x9e8a60da,0xfa88f939},
        {0x07e83889,0x3e8f89d2},{0x9ee16933,0xa786d868},{0xe9e659a5,0xd081e8fe},
        {0x1930e6cb,0x7001c5d2},{0x8039b771,0xe9089468},{0xf73e87e7,0x9e0fa4fe},
        {0x346aedf6,0x50687415},{0xad63bc4c,0xc96125af},{0xda648cda,0xbe661539},
        {0x2951af9e,0x4d53367d},{0xb058fe24,0xd45a67c7},{0xc75fceb2,0xa35d5751}};
template<class Bone> inline bool MatchPlayerFingers(const Bone* bones,int n,int wrist,int side,int* ids) {
    if(n<=0 || n>512 || wrist<0 || wrist>=n)return false;
    for(int i=0;i<15;++i) {
        ids[i]=-1;
        for(int b=0;b<n;++b) if(bones[b].hash==PlayerFingerHashes[i][side]) {
            if(ids[i]>=0)return false;
            ids[i]=b;
        }
        if(ids[i]<0 || bones[ids[i]].parent!=(i%3?ids[i-1]:wrist))return false;
    }
    return true;
}
// Learn one settled native free-hand shape for this rig. A weapon switch must
// not replace it with a draw/reload grip. Held items bypass this presentation
// cache; no local animation matrices or gameplay state are changed.
template<unsigned Count> class SettledPose {
    std::uintptr_t owner=0;
    using Pose=std::array<Matrix,Count>;
    Pose first{},held{};
    double since=0,last=0;
    bool observing=false,have=false;
public:
    bool Update(std::uintptr_t rig,double now,bool capture,const Pose& sample,Pose& out) {
        if(owner!=rig || !rig || !std::isfinite(now) || now<last) { *this={};owner=rig; }
        if(!rig || !std::isfinite(now)) return false;
        if(have) { last=now;out=held;return true; }
        if(!capture) { observing=false;last=now;return false; }
        for(const auto& m:sample) if(!detail::Affine(m)) { observing=false;last=now;return false; }
        bool same=observing && now-last<.25;
        for(unsigned f=0;f<Count && same;++f) for(unsigned k=0;k<16;++k)
            if(std::fabs(sample[f][k]-first[f][k])>(k>=12?.001f:.005f)) { same=false;break; }
        if(!same) { first=sample;since=now;observing=true; }
        last=now;
        if(now-since<.3) return false;
        held=sample;have=true;out=held;return true;
    }
};
using FreeFingers=SettledPose<15>;

// The free hand has no object to grasp while the opposite hand holds the monocular.
// Preserve each native knuckle, joint length and bone roll. Give the four fingers
// a shallow resting curl even when the only available sample came from holding a map.
inline bool RelaxMonocularFingers(const FingerPose& source,FingerPose& out) {
    using namespace fc2vr::tracking;
    const auto position=[](const Matrix& m)->Vec3{return {m[12],m[13],m[14]};};
    const auto cross=[](Vec3 a,Vec3 b)->Vec3{return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};};
    const auto unit=[](Vec3 v)->Vec3 {
        const float length=std::sqrt(DotProduct(v,v));
        return length>1e-6f?Scale(v,1.f/length):Vec3{};
    };
    for(const auto& joint:source) if(!detail::Rigid(joint)) return false;
    const Vec3 index=position(source[0]),pinky=position(source[9]);
    const Vec3 forward=unit(Add(index,pinky)),side=unit(Subtract(index,pinky));
    Vec3 palm=unit(cross(side,forward));
    if(DotProduct(palm,palm)<.9f) return false;
    // The projecting thumb pad identifies the palm side on this left-hand rig.
    if(DotProduct(Subtract(position(source[12]),index),palm)<0) palm=Scale(palm,-1.f);
    FingerPose result=source;
    for(unsigned finger=0;finger<4;++finger) {
        const unsigned root=finger*3;
        const Vec3 spread=unit(Add(forward,Scale(side,.09f-.06f*finger)));
        Vec3 anchor=position(source[root]);
        Vec3 lastAxis{};float lastCos=1;
        for(unsigned j=0;j<3;++j) {
            auto& bone=result[root+j];
            Vec3 axis=lastAxis;float cosine=lastCos;
            Vec3 to{};float length=0;
            if(j<2) {
                const Vec3 segment=Subtract(position(source[root+j+1]),position(source[root+j]));
                length=std::sqrt(DotProduct(segment,segment));
                if(length<.005f || length>.08f) return false;
                const Vec3 from=Scale(segment,1.f/length);
                to=unit(Add(spread,Scale(palm,.14f+.30f*j+.045f*finger)));
                axis=cross(from,to);cosine=DotProduct(from,to);
                if(cosine<-.999f) return false;
                lastAxis=axis;lastCos=cosine;
            }
            for(unsigned row=0;row<3;++row) {
                const Vec3 v{bone[4*row],bone[4*row+1],bone[4*row+2]};
                const Vec3 turn=cross(axis,v);
                const Vec3 r=Add(Add(v,turn),Scale(cross(axis,turn),1.f/(1.f+cosine)));
                bone[4*row]=r.x;bone[4*row+1]=r.y;bone[4*row+2]=r.z;
            }
            bone[12]=anchor.x;bone[13]=anchor.y;bone[14]=anchor.z;
            if(j<2) anchor=Add(anchor,Scale(to,length));
        }
    }
    out=result;
    return true;
}

namespace finger_detail {
using namespace fc2vr::tracking;
inline Vec3 Position(const Matrix& m) {return {m[12],m[13],m[14]};}
inline Vec3 Cross(Vec3 a,Vec3 b) {return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};}
inline float Length(Vec3 v) {return std::sqrt(DotProduct(v,v));}
inline Vec3 Unit(Vec3 v) {const auto l=Length(v);return l>1e-6f?Scale(v,1/l):Vec3{};}
struct HandAxes {
    Vec3 forward{},thumbSide{},palm{};
    explicit HandAxes(const FingerPose& hand) {
        const auto index=Position(hand[0]),pinky=Position(hand[9]),thumb=Position(hand[12]);
        forward=Unit(Add(index,pinky));
        const auto across=Subtract(index,pinky);
        thumbSide=Unit(Subtract(across,Scale(forward,DotProduct(across,forward))));
        palm=Cross(thumbSide,forward);
        if(DotProduct(Subtract(thumb,index),palm)<0)palm=Scale(palm,-1);
    }
};
inline bool Fits(const FingerPose& pose) {
    for(unsigned i=0;i<pose.size();++i) {
        if(!detail::Rigid(pose[i]))return false;
        const auto d=Subtract(Position(pose[i]),i%3?Position(pose[i-1]):Vec3{});
        const auto length=Length(d);
        if(length<.004f || length>(i%3?.09f:.18f))return false;
    }
    return true;
}
// Align a phalanx while keeping its roll and the original joint spacing.
inline bool AimDigit(FingerPose& pose,unsigned root,Vec3 proximal,Vec3 middle) {
    const Vec3 direction[]{Unit(proximal),Unit(middle)};
    Vec3 anchor=Position(pose[root]);
    Vec3 axis{};float cosine=1;
    for(unsigned joint=0;joint<3;++joint) {
        auto& bone=pose[root+joint];
        float length=0;
        if(joint<2) {
            const auto segment=Subtract(Position(pose[root+joint+1]),Position(bone));
            length=Length(segment);
            if(length<.004f)return false;
            const auto from=Scale(segment,1/length);
            axis=Cross(from,direction[joint]);cosine=DotProduct(from,direction[joint]);
            if(cosine<-.995f)return false;
        }
        for(unsigned row=0;row<3;++row) {
            const Vec3 v{bone[row*4],bone[row*4+1],bone[row*4+2]};
            const auto turn=Cross(axis,v);
            const auto r=Add(Add(v,turn),Scale(Cross(axis,turn),1/(1+cosine)));
            bone[row*4]=r.x;bone[row*4+1]=r.y;bone[row*4+2]=r.z;
        }
        bone[12]=anchor.x;bone[13]=anchor.y;bone[14]=anchor.z;
        if(joint<2)anchor=Add(anchor,Scale(direction[joint],length));
    }
    return true;
}
// Meet at a common target if both digits can reach it. The index and thumb
// bend in different directions, keeping an opening between their pads.
inline bool AimTip(FingerPose& pose,unsigned root,Vec3 target,Vec3 bend) {
    const auto start=Position(pose[root]),first=Position(pose[root+1]),tip=Position(pose[root+2]);
    const float a=Length(Subtract(first,start)),b=Length(Subtract(tip,first));
    const auto delta=Subtract(target,start);
    const auto axis=Unit(delta);
    bend=Unit(Subtract(bend,Scale(axis,DotProduct(axis,bend))));
    const float distance=std::clamp(Length(delta),std::fabs(a-b)+.001f,a+b-.001f);
    const float along=(a*a-b*b+distance*distance)/(2*distance);
    const auto joint=Add(Scale(axis,along),Scale(bend,std::sqrt(std::max(0.f,a*a-along*along))));
    return AimDigit(pose,root,joint,Subtract(Scale(axis,distance),joint));
}

inline bool ParentSpace(const FingerPose& wrist,FingerPose& local) {
    for(unsigned i=0;i<wrist.size();++i) {
        local[i]=wrist[i];
        if(i%3) {
            Matrix inverse;
            if(!Inverse(wrist[i-1],inverse))return false;
            local[i]=Multiply(wrist[i],inverse);
        }
    }
    return true;
}
}
// Tuck the thumb against the outside rim of the paper map. The four native
// support fingers keep their shape behind the map.
inline bool PaperMapGrip(const FingerPose& native,tracking::Vec3 lowerLeft,
                         tracking::Vec3 width,tracking::Vec3 height,FingerPose& out) {
    using namespace finger_detail;
    if(!Fits(native) || !detail::Finite(lowerLeft) || !detail::Finite(width) || !detail::Finite(height))return false;
    const float edgeLength=Length(height);
    if(edgeLength<.04f || edgeLength>.8f)return false;
    const auto up=Unit(height);
    const auto across=Subtract(width,Scale(up,DotProduct(up,width)));
    if(Length(across)<.04f || Length(across)>.8f)return false;
    const auto inward=Unit(across);
    auto front=Cross(inward,up);
    constexpr unsigned thumb=12;
    const auto tip=Position(native[thumb+2]);
    const auto fromCorner=Subtract(tip,lowerLeft);
    if(DotProduct(fromCorner,front)<0)front=Scale(front,-1);

    // Leave room for the skin beyond the joint. Slide the target along the
    // rim if the thumb cannot reach the original height from its knuckle.
    const auto edge=Add(Add(lowerLeft,Scale(inward,-.010f)),Scale(front,.006f));
    const auto base=Position(native[thumb]);
    const auto fromEdge=Subtract(base,edge);
    const float baseHeight=DotProduct(fromEdge,up);
    const auto acrossEdge=Subtract(fromEdge,Scale(up,baseHeight));
    const float reach=Length(Subtract(Position(native[thumb+1]),base))
        +Length(Subtract(tip,Position(native[thumb+1])))-.002f;
    const float heightRoom=std::sqrt(std::max(0.f,reach*reach-DotProduct(acrossEdge,acrossEdge)));
    const float alongEdge=std::clamp(baseHeight+std::clamp(DotProduct(fromCorner,up)-baseHeight,
        -heightRoom,heightRoom),.005f,edgeLength-.005f);
    const auto target=Add(edge,Scale(up,alongEdge));
    auto grip=native;
    if(!AimTip(grip,thumb,target,Add(Scale(inward,-1.f),Scale(front,.35f))))return false;
    out=grip;
    return true;
}

class FingerGestures {
    FingerPose rest{},pinch{},point{},fist{},native{};
    bool ready=false,haveNative=false;
    float grip=0,trigger=0;
    double last=0;
public:
    bool Ready() const {return ready;}
    void Release() {grip=trigger=0;last=0;}
    bool SetRest(const FingerPose& sampled) {
        using namespace finger_detail;
        if(!Fits(sampled))return false;
        const HandAxes h(sampled);
        if(Length(h.palm)<.9f)return false;
        auto closed=sampled,pinched=sampled,pointing=sampled;
        for(unsigned digit=0;digit<4;++digit) {
            const auto direction=Unit(Add(h.forward,Scale(h.thumbSide,.10f-.065f*digit)));
            const auto curled=AimDigit(closed,digit*3,Add(Scale(direction,.44f),Scale(h.palm,.90f)),
                Add(Scale(direction,-.75f),Scale(h.palm,.66f)));
            if(!curled)return false;
            if(digit) {
                for(unsigned joint=0;joint<3;++joint)pointing[digit*3+joint]=closed[digit*3+joint];
                if(!AimDigit(pinched,digit*3,Add(Scale(direction,.76f),Scale(h.palm,.65f)),
                    Add(Scale(direction,.12f),Scale(h.palm,.99f))))return false;
            } else if(!AimDigit(pointing,0,direction,Add(direction,Scale(h.palm,.13f))))return false;
        }
        const auto thumb=Position(sampled[12]), index=Position(sampled[0]);
        const float indexLength=Length(Subtract(Position(sampled[1]),index))
            +Length(Subtract(Position(sampled[2]),Position(sampled[1])));
        const auto pinchTarget=Add(Add(index,Scale(h.forward,indexLength*.57f)),
            Add(Scale(h.palm,indexLength*.64f),Scale(h.thumbSide,indexLength*.13f)));
        if(!AimTip(pinched,0,pinchTarget,Scale(h.palm,-1))
            || !AimTip(pinched,12,Subtract(pinchTarget,Scale(h.thumbSide,.009f)),h.thumbSide))return false;
        const auto thumbRest=Add(Scale(Subtract(index,thumb),.56f),Scale(h.palm,indexLength*.66f));
        const auto tuck=Add(thumb,thumbRest);
        if(!AimTip(closed,12,tuck,h.thumbSide) || !AimTip(pointing,12,tuck,h.thumbSide))return false;
        ready=ParentSpace(sampled,rest)&&ParentSpace(pinched,pinch)&&ParentSpace(pointing,point)&&ParentSpace(closed,fist);
        return ready;
    }
    bool SetNativeFist(const FingerPose& pose) {
        using namespace finger_detail;
        if(haveNative || !Fits(pose))return false;
        const HandAxes axes(pose);
        // Accept only the curled driving shape. A straight or incomplete
        // native pose can occur during vehicle entry and changes of owner.
        unsigned curled=0;
        for(unsigned i=0;i<12;i+=3) {
            const auto a=Unit(Subtract(Position(pose[i+1]),Position(pose[i])));
            const auto b=Unit(Subtract(Position(pose[i+2]),Position(pose[i+1])));
            if(DotProduct(a,b)<.85f && std::fabs(DotProduct(b,axes.palm))>.28f)++curled;
        }
        return haveNative=curled>=3 && ParentSpace(pose,native);
    }
    bool Apply(double now,float squeeze,float pull,FingerPose& wrist,bool seated=false) {
        if(!ready || !std::isfinite(now) || !std::isfinite(squeeze) || !std::isfinite(pull)) {Release();return false;}
        const double dt=last>0 && now>=last?std::min(now-last,.05):1./90.;
        last=now;
        const float amount=1-std::exp(-float(dt)/.045f);
        auto filter=[amount](float current,float input) {
            const float target=std::clamp(input,0.f,1.f);
            const float value=current+(target-current)*amount;
            return std::fabs(value-target)<.002f?target:value;
        };
        grip=filter(grip,squeeze);trigger=filter(trigger,seated?0.f:pull);
        if(grip==0 && trigger==0 && !seated)return false;
        for(unsigned i=0;i<wrist.size();++i) {
            const auto open=hold_detail::Blend(rest[i],pinch[i],grip);
            auto closed=haveNative?native[i]:fist[i];
            // The open rig is authoritative for segment lengths and knuckles.
            for(unsigned k=12;k<15;++k)closed[k]=rest[i][k];
            const auto active=hold_detail::Blend(point[i],closed,grip);
            const auto joint=seated?hold_detail::Blend(rest[i],closed,grip):hold_detail::Blend(open,active,trigger);
            wrist[i]=i%3?Multiply(joint,wrist[i-1]):joint;
        }
        return true;
    }
};
}
