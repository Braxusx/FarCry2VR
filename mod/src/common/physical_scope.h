#pragma once
#include "tracking_frame.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

// Geometry is authored in ordinary FRAME-local game metres, never SCOPE_HI space.
// The aperture is the stock rear glass rim; +forward points toward the muzzle.
namespace fc2vr::physical_scope {
using Vec3 = tracking::Vec3;
struct Vec2 { float x=0,y=0; };
struct Profile {
    std::uint32_t key;
    int frameBone;
    Vec3 center,right,up,forward;
    float radius;
    Vec2 halfSize;
    Vec2 aperture[32];
    unsigned apertureCount;
    float nativeZoomFov;
    float rearSurfaceDepth;
    std::uint32_t frameName=0x42acfe7d; // exact authored bone name: FRAME by default
    bool skinned=false; // geometry already transformed by this bone's inverse bind
    float frameInverseBind[16]={1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
};
}
#include "physical_scope_profiles.h"
namespace fc2vr::physical_scope {
inline const Profile* Find(std::uint32_t key) {
    for (const auto& profile : kProfiles) if (profile.key==key) return &profile;
    return nullptr;
}
inline bool Finite(float f) { return std::isfinite(f); }
inline bool Finite(Vec3 v) { return Finite(v.x)&&Finite(v.y)&&Finite(v.z); }
inline float Dot(Vec3 a,Vec3 b) { return a.x*b.x+a.y*b.y+a.z*b.z; }
inline Vec3 Sub(Vec3 a,Vec3 b) { return {a.x-b.x,a.y-b.y,a.z-b.z}; }
struct Lens { Vec3 center{},right{},up{},forward{}; float radius=0; };
// Row-vector native FRAME world, already composed with the same late rigid delta
// as the weapon draw. Reject scaling/shear so lengths keep their authored units.
inline bool BuildLens(const Profile& p,const float* m,Lens& out) {
    if (!m) return false;
    for(unsigned i=0;i<16;++i) if(!Finite(m[i])) return false;
    const Vec3 rows[3]={{m[0],m[1],m[2]},{m[4],m[5],m[6]},{m[8],m[9],m[10]}};
    for(unsigned i=0;i<3;++i) if(std::fabs(Dot(rows[i],rows[i])-1)>.002f) return false;
    if(std::fabs(Dot(rows[0],rows[1]))>.002f||std::fabs(Dot(rows[0],rows[2]))>.002f||
       std::fabs(Dot(rows[1],rows[2]))>.002f||std::fabs(m[3])>.0001f||
       std::fabs(m[7])>.0001f||std::fabs(m[11])>.0001f||std::fabs(m[15]-1)>.0001f) return false;
    const Vec3 cross{rows[0].y*rows[1].z-rows[0].z*rows[1].y,
                     rows[0].z*rows[1].x-rows[0].x*rows[1].z,
                     rows[0].x*rows[1].y-rows[0].y*rows[1].x};
    if(Dot(cross,rows[2])<.998f) return false;
    auto dir=[&](Vec3 v)->Vec3{return {v.x*m[0]+v.y*m[4]+v.z*m[8],
        v.x*m[1]+v.y*m[5]+v.z*m[9],v.x*m[2]+v.y*m[6]+v.z*m[10]};};
    Lens value{dir(p.center),dir(p.right),dir(p.up),dir(p.forward),p.radius};
    value.center.x+=m[12];value.center.y+=m[13];value.center.z+=m[14];
    if(!Finite(value.center)||!Finite(value.right)||!Finite(value.up)||!Finite(value.forward)||
       !Finite(value.radius)||value.radius<=0) return false;
    out=value;return true;
}
inline float Magnification(float nativeUnaimedFov,float nativeZoomFov) {
    if (!Finite(nativeUnaimedFov)||!Finite(nativeZoomFov)||nativeZoomFov<=0.01f||
        nativeUnaimedFov<nativeZoomFov||nativeUnaimedFov>=3.0f) return 0;
    return std::tan(nativeUnaimedFov*.5f)/std::tan(nativeZoomFov*.5f);
}
// imageTan is the world half-angle visible across the actual aperture at this eye.
// It is not the capture FOV. sourceTan belongs to the one shared rendered image.
inline bool PerEyeTangents(Vec2 halfSize,float axialDistance,float magnification,Vec2& out) {
    if (!Finite(halfSize.x)||!Finite(halfSize.y)||halfSize.x<=0||halfSize.y<=0||
        !Finite(axialDistance)||axialDistance<=0||!Finite(magnification)||magnification<1) return false;
    Vec2 value{halfSize.x/(axialDistance*magnification),halfSize.y/(axialDistance*magnification)};
    if (!Finite(value.x)||!Finite(value.y)) return false;
    out=value; return true;
}
// Keep the complete authored pattern at 8cm nominal relief, then collimate it.
// This is a presentation calibration, not a new ballistic zero or stock camera claim.
inline bool ReticleTangents(const Profile& profile,float magnification,Vec2& out,float unitsPerMetre=1) {
    if(!Finite(unitsPerMetre)||unitsPerMetre<=0) return false;
    return PerEyeTangents(profile.halfSize,.08f*unitsPerMetre,magnification,out);
}
struct Eye { Vec2 lateral; float distance=0; };
inline bool EyeAt(Vec3 eye,Vec3 center,Vec3 right,Vec3 up,Vec3 forward,Eye& out) {
    if (!Finite(eye)||!Finite(center)||!Finite(right)||!Finite(up)||!Finite(forward)) return false;
    if (std::fabs(Dot(right,right)-1)>.002f||std::fabs(Dot(up,up)-1)>.002f||
        std::fabs(Dot(forward,forward)-1)>.002f||std::fabs(Dot(right,up))>.002f||
        std::fabs(Dot(right,forward))>.002f||std::fabs(Dot(up,forward))>.002f) return false;
    const Vec3 d=Sub(eye,center);
    Eye value{{Dot(d,right),Dot(d,up)},-Dot(d,forward)};
    if (!Finite(value.distance)||value.distance<=0) return false;
    out=value; return true;
}
inline bool SourceUv(Vec2 lensNormalized,const Eye& eye,Vec2 halfSize,
                     Vec2 imageTan,Vec2 sourceTan,Vec2& out) {
    if (!Finite(lensNormalized.x)||!Finite(lensNormalized.y)||!Finite(eye.lateral.x)||
        !Finite(eye.lateral.y)||halfSize.x<=0||halfSize.y<=0||sourceTan.x<=0||sourceTan.y<=0||
        !Finite(halfSize.x)||!Finite(halfSize.y)||!Finite(imageTan.x)||!Finite(imageTan.y)||
        !Finite(sourceTan.x)||!Finite(sourceTan.y)||imageTan.x<=0||imageTan.y<=0) return false;
    Vec2 uv{.5f+.5f*(lensNormalized.x-eye.lateral.x/halfSize.x)*imageTan.x/sourceTan.x,
            .5f-.5f*(lensNormalized.y-eye.lateral.y/halfSize.y)*imageTan.y/sourceTan.y};
    if (!Finite(uv.x)||!Finite(uv.y)) return false;
    out=uv; return true;
}
inline bool ReticlePosition(Vec2 authored,Vec2 reticleTan,const Eye& eye,
                            Vec2 halfSize,Vec2 imageTan,Vec2& out) {
    if (!Finite(authored.x)||!Finite(authored.y)||!Finite(reticleTan.x)||!Finite(reticleTan.y)||
        reticleTan.x<=0||reticleTan.y<=0||halfSize.x<=0||halfSize.y<=0||
        !Finite(halfSize.x)||!Finite(halfSize.y)||!Finite(imageTan.x)||!Finite(imageTan.y)||
        imageTan.x<=0||imageTan.y<=0||!Finite(eye.lateral.x)||!Finite(eye.lateral.y)) return false;
    Vec2 p{authored.x*reticleTan.x/imageTan.x+eye.lateral.x/halfSize.x,
           authored.y*reticleTan.y/imageTan.y+eye.lateral.y/halfSize.y};
    if (!Finite(p.x)||!Finite(p.y)) return false;
    out=p; return true;
}
// Conservative user-comfort eye box; these limits are policy, not stock asset data.
inline float EyeVisibility(const Eye& eye,float unitsPerMetre=1) {
    if (!Finite(unitsPerMetre)||unitsPerMetre<=0||!Finite(eye.distance)||
        !Finite(eye.lateral.x)||!Finite(eye.lateral.y)) return 0;
    const float d=eye.distance/unitsPerMetre;
    const float r=std::hypot(eye.lateral.x,eye.lateral.y)/unitsPerMetre;
    auto smooth=[](float a,float b,float x){const float t=std::clamp((x-a)/(b-a),0.0f,1.0f);return t*t*(3-2*t);};
    return smooth(.0125f,.025f,d)*(1-smooth(.6f,1.0f,d))*(1-smooth(.012f,.018f,r));
}
// Capture enough rays for an entire eye aperture, including its off-axis shift.
inline bool RequiredSourceTan(Vec2 halfSize,const Eye& eye,float magnification,float& out) {
    Vec2 image{}; if (!PerEyeTangents(halfSize,eye.distance,magnification,image)||
        !Finite(eye.lateral.x)||!Finite(eye.lateral.y)) return false;
    const float value=std::max((1+std::fabs(eye.lateral.x)/halfSize.x)*image.x,
                               (1+std::fabs(eye.lateral.y)/halfSize.y)*image.y);
    if (!Finite(value)) return false;
    out=value; return true;
}
} // namespace fc2vr::physical_scope
