#include "physical_scope_reticle.h"
// Native scene integration helpers. No game object pointers survive a frame.
namespace physical_scope_scene {
namespace optics=fc2vr::physical_scope;
static V3 Surface(const arms::PhysicalScopeLens& lens,const optics::Profile& profile) {
    // Original glass is a shallow convex dome, not a flat disk at its rim.
    return lens.center-lens.forward*(profile.rearSurfaceDepth+.00015f);
}
static bool Draw(const arms::PhysicalScopeLens& lens,const optics::Profile& profile,
                 physical_scope_draw::Token token,float magnification,float sourceTan,
                 uint8_t* camera,V3 eye,V3 forward,float scale) {
    if(!g_physicalScopeStored || !g_eyeLinTex || lens.key!=token.profile
        || reinterpret_cast<uintptr_t>(lens.context.weapon)!=token.weapon) return false;
    const V3 center=Surface(lens,profile);
    optics::Eye opticalEye{};optics::Vec2 imageTan{},reticleTan{};
    if(!optics::EyeAt(eye,center,lens.right,lens.up,lens.forward,opticalEye)
        || !optics::PerEyeTangents(profile.halfSize,opticalEye.distance,magnification,imageTan)
        || !optics::ReticleTangents(profile,magnification,reticleTan,scale)) return false;
    physical_scope_draw::DrawParams p{};p.token=token;
    std::memcpy(p.viewProjection,&F<float>(camera,cam::ViewProj),sizeof p.viewProjection);
    auto put=[](float* out,V3 v){out[0]=v.x;out[1]=v.y;out[2]=v.z;};
    put(p.eye,eye);put(p.forward,forward);put(p.center,center);
    put(p.right,lens.right);put(p.up,lens.up);put(p.axis,lens.forward);
    p.apertureCount=profile.apertureCount;
    for(unsigned i=0;i<profile.apertureCount;++i){p.aperture[i][0]=profile.aperture[i].x;p.aperture[i][1]=profile.aperture[i].y;}
    p.halfSize[0]=profile.halfSize.x;p.halfSize[1]=profile.halfSize.y;
    p.sourceTan[0]=p.sourceTan[1]=sourceTan;
    p.imageTan[0]=imageTan.x;p.imageTan[1]=imageTan.y;
    p.reticleTan[0]=reticleTan.x;p.reticleTan[1]=reticleTan.y;
    p.linearDepthScale=dlssfc2::LinearDepthScale(F<float>(camera,cam::Far));
    p.depthBias*=scale;p.exitPupilRadius*=scale;p.clearPupilRadius*=scale;
    p.minRelief*=scale;p.clearRelief*=scale;p.maxRelief*=scale;
    p.reticle=optics::Reticle(profile.key);
    return physical_scope_draw::Draw(g_dev10,g_eyeTex,g_eyeLinTex,p,t_Draw?t_Draw:o_Draw);
}
}
