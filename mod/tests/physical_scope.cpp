#include "../src/common/physical_scope.h"
#include "../src/common/scope_reticle.h"
#include "../src/common/launcher_rig.h"
#include <array>
#include <cassert>
#include <cstdio>
#include <limits>
using namespace fc2vr::physical_scope;
using Matrix=std::array<float,16>;
static bool Near(float a,float b,float e=2e-5f){return std::fabs(a-b)<=e;}
static void Equal(Vec3 a,Vec3 b){assert(Near(a.x,b.x)&&Near(a.y,b.y)&&Near(a.z,b.z));}
static Matrix Mul(const Matrix&a,const Matrix&b){Matrix c{};for(int i=0;i<4;++i)for(int j=0;j<4;++j)for(int k=0;k<4;++k)c[i*4+j]+=a[i*4+k]*b[k*4+j];return c;}
static Matrix Pose(float y,float p,float r,Vec3 t){
 const float cy=std::cos(y),sy=std::sin(y),cp=std::cos(p),sp=std::sin(p),cr=std::cos(r),sr=std::sin(r);
 Matrix a={cy,sy,0,0,-sy,cy,0,0,0,0,1,0,0,0,0,1};
 Matrix b={1,0,0,0,0,cp,sp,0,0,-sp,cp,0,0,0,0,1};
 Matrix c={cr,0,-sr,0,0,1,0,0,sr,0,cr,0,t.x,t.y,t.z,1};return Mul(Mul(a,b),c);
}
static Vec3 Point(Vec3 v,const Matrix&m,bool dir=false){return {v.x*m[0]+v.y*m[4]+v.z*m[8]+(dir?0:m[12]),v.x*m[1]+v.y*m[5]+v.z*m[9]+(dir?0:m[13]),v.x*m[2]+v.y*m[6]+v.z*m[10]+(dir?0:m[14])};}
static std::uint32_t Crc(const std::uint8_t*p,std::size_t n){std::uint32_t c=~0u;for(std::size_t i=0;i<n;++i){c^=p[i];for(int b=0;b<8;++b)c=(c>>1)^((c&1)?0xedb88320u:0);}return ~c;}
int main(){
 unsigned frames=0,optics=0;
 assert(!Find(0)&&!Find(0x4d786da0));
 assert(Find(0x3f2a9792)->frameBone==2&&Find(0xd3f3fb35)->frameBone==2&&Find(0xdee682f4)->frameBone==4);
 const auto* crossbow=Find(0x70ad3c10);assert(crossbow&&crossbow->frameBone==1&&crossbow->frameName==0x743913c9&&crossbow->skinned);
 static_assert(sizeof(kProfiles)/sizeof(kProfiles[0])==8);
 const auto* ar16=Find(0x754de9d0);const auto* dart=Find(0x8aae16e2);
 const auto* gustaf=Find(fc2vr::launchers::GustafHoldKey);const auto* mgl=Find(fc2vr::launchers::MglHoldKey);
 assert(ar16&&dart&&gustaf&&mgl);
 assert(ar16->frameBone==2&&dart->frameBone==1&&gustaf->frameBone==1&&mgl->frameBone==2);
 assert(Near(ar16->nativeZoomFov,.6f)&&Near(dart->nativeZoomFov,.3f)&&Near(gustaf->nativeZoomFov,.5f)&&Near(mgl->nativeZoomFov,.29f));
 // The MGL lens is on ACCESSORY, not FRAME. Match its moving native part.
 assert(mgl->frameName==0xe5733bf3&&mgl->apertureCount==24&&ar16->apertureCount==24);
 struct StockLens {std::uint32_t key;Vec3 partTranslation,modelCenter;};
 const StockLens lenses[]={
  {ar16->key,{.00000004f,-.17409156f,-.01343611f},{.0046388535f,-.011488944f,.17052947f}},
  {dart->key,{0,-.31381354f,-.10257654f},{.00012207404f,-.058678806f,.15786843f}},
  {gustaf->key,{-.03710638f,-.37860775f,-.01156059f},{-.0961597f,-.04323986f,.10987256f}},
  {mgl->key,{0,.15791404f,.1490292f},{-.00003051851f,.15525894f,.22575273f}}};
 for(const auto& stock:lenses){Lens lens{};auto matrix=Pose(0,0,0,stock.partTranslation);
  assert(BuildLens(*Find(stock.key),matrix.data(),lens));Equal(lens.center,stock.modelCenter);
  Equal(lens.forward,{0,1,0});Equal(lens.right,{1,0,0});Equal(lens.up,{0,0,1});}
 assert(Near(Find(0x3f2a9792)->nativeZoomFov,.285f)&&Near(Find(0xd3f3fb35)->nativeZoomFov,.28f)&&Near(Find(0xdee682f4)->nativeZoomFov,.2f));
 for(const auto& p:kProfiles){
  assert(p.apertureCount==(p.skinned?20u:(p.key==ar16->key||p.key==mgl->key)?24u:10u));
  assert(p.rearSurfaceDepth>.002f&&p.rearSurfaceDepth<.008f);
  if(!p.skinned){assert(p.frameName==(p.key==mgl->key?0xe5733bf3u:0x42acfe7du));for(unsigned i=0;i<16;++i)assert(p.frameInverseBind[i]==(i%5==0?1.f:0.f));}
  float maxRadius=0;
  for(unsigned i=0;i<p.apertureCount;++i){const auto a=p.aperture[i],b=p.aperture[(i+1)%p.apertureCount],c=p.aperture[(i+2)%p.apertureCount];
   assert((b.x-a.x)*(c.y-b.y)-(b.y-a.y)*(c.x-b.x)>0);
   assert(std::fabs(a.x)<=p.halfSize.x+1e-7f&&std::fabs(a.y)<=p.halfSize.y+1e-7f);
   maxRadius=std::max(maxRadius,std::hypot(a.x,a.y));}
  assert(Near(maxRadius,p.radius,1e-7f));
  for(int i=0;i<120;++i){const Matrix frame=Pose(i*.052f,i*.03f,i*.08f,{3,-4,2});
   const Matrix late=Pose(-i*.001f,i*.0007f,i*.0003f,{.01f,.02f,-.03f});
   Lens a{},b{};assert(BuildLens(p,frame.data(),a)&&BuildLens(p,Mul(frame,late).data(),b));
   Equal(b.center,Point(a.center,late));Equal(b.forward,Point(a.forward,late,true));Equal(b.right,Point(a.right,late,true));Equal(b.up,Point(a.up,late,true));
   assert(b.radius==p.radius);
   const Vec3 e=Point({p.center.x+.005f*p.right.x-.003f*p.up.x-.08f*p.forward.x,
                      p.center.y+.005f*p.right.y-.003f*p.up.y-.08f*p.forward.y,
                      p.center.z+.005f*p.right.z-.003f*p.up.z-.08f*p.forward.z},Mul(frame,late));
   Eye ey{};assert(EyeAt(e,b.center,b.right,b.up,b.forward,ey));
   assert(Near(ey.lateral.x,.005f)&&Near(ey.lateral.y,-.003f)&&Near(ey.distance,.08f));++frames;
  }
  const float mag=Magnification(1.2f,p.nativeZoomFov);assert(mag>2&&mag<7);
  assert(Near(mag,std::tan(.6f)/std::tan(p.nativeZoomFov*.5f),1e-6f));
  Vec2 rt{};assert(ReticleTangents(p,mag,rt));
  for(float scale:{.5f,.8333333f,1.0f,1.5f}) {Vec2 scaled{};assert(ReticleTangents(p,mag,scaled,scale));assert(Near(scaled.x*scale,rt.x)&&Near(scaled.y*scale,rt.y));}
  for(float d:{.025f,.04f,.08f,.16f,.6f})for(float x:{-.032f,-.006f,0.f,.006f,.032f})for(float y:{-.004f,.004f}){
   Eye eye{{x,y},d};Vec2 it{};assert(PerEyeTangents(p.halfSize,d,mag,it));
   float source=0;assert(RequiredSourceTan(p.halfSize,eye,mag,source));source*=1.02f;
   for(unsigned i=0;i<p.apertureCount;++i){const auto corner=p.aperture[i];Vec2 uv{};assert(SourceUv({corner.x/p.halfSize.x,corner.y/p.halfSize.y},eye,p.halfSize,it,{source,source},uv));assert(uv.x>0&&uv.x<1&&uv.y>0&&uv.y<1);}
   // The same reticle mark and source ray coincide for both eyes / every relief.
   const Vec2 mark{.12f,-.26f};Vec2 projected{},uv{};
   assert(ReticlePosition(mark,rt,eye,p.halfSize,it,projected));
   assert(SourceUv(projected,eye,p.halfSize,it,{.4f,.4f},uv));
   assert(Near(uv.x,.5f+.5f*mark.x*rt.x/.4f)&&Near(uv.y,.5f-.5f*mark.y*rt.y/.4f));++optics;
  }
 }
 // Stock crossbow is skinned: every glass/reticle weight is Frame bone1 and its
 // mesh positions are model-space. Production profile is the actual inverse
 // bind transformed geometry, not a second application of the rotated node.
 const Matrix bind={.0003453056f,.0000009599997f,-.99999994f,0,
  -.00000000033149333f,1,.0000009599997f,0,
  .99999994f,0,.0003453056f,0,-.00018511039f,.2592234f,.042253528f,1};
 for(unsigned i=0;i<16;++i)assert(bind[i]==crossbow->frameInverseBind[i]);
 Matrix bindInverse{};bindInverse[15]=1;
 for(int i=0;i<3;++i)for(int j=0;j<3;++j)bindInverse[i*4+j]=bind[j*4+i];
 for(int i=0;i<3;++i)bindInverse[12+i]=-(bind[12]*bindInverse[i]+bind[13]*bindInverse[4+i]+bind[14]*bindInverse[8+i]);
 Lens rest{};assert(BuildLens(*crossbow,bindInverse.data(),rest));
 Equal(rest.center,{-.1205176f,-.11276589f,0});Equal(rest.right,{0,0,1});Equal(rest.up,{-1,0,0});Equal(rest.forward,{0,1,0});
 for(int i=0;i<40;++i){const Matrix actual=Mul(bindInverse,Pose(i*.1f,i*.023f,-i*.07f,{1,2,3}));Lens lens{};assert(BuildLens(*crossbow,actual.data(),lens));
  for(unsigned j=0;j<crossbow->apertureCount;++j){const auto p=crossbow->aperture[j];
   const auto native=Point({-.1205176f-p.y,-.11276589f,p.x},Mul(bind,actual));
   const Vec3 overlay={lens.center.x+p.x*lens.right.x+p.y*lens.up.x,lens.center.y+p.x*lens.right.y+p.y*lens.up.y,lens.center.z+p.x*lens.right.z+p.y*lens.up.z};Equal(native,overlay);}}
 assert(EyeVisibility({{0,0},.025f})==1&&EyeVisibility({{0,0},.6f})==1);
 assert(Near(EyeVisibility({{0,0},.8f}),.5f)&&Near(EyeVisibility({{.015f,0},.08f}),.5f));
 assert(EyeVisibility({{.018f,0},.08f})==0&&EyeVisibility({{.032f,0},.08f})==0);
 assert(EyeVisibility({{0,0},.0125f})==0&&EyeVisibility({{0,0},1.f})==0);
 assert(Near(EyeVisibility({{.0075f,0},.04f},.5f),.5f)); // units converted once
 const float nan=std::numeric_limits<float>::quiet_NaN();Vec2 untouched{17,19};
 assert(!PerEyeTangents({1,1},0,2,untouched)&&untouched.x==17&&untouched.y==19);
 assert(!PerEyeTangents({nan,1},1,2,untouched));assert(!Magnification(nan,.2f)&&!Magnification(.2f,.3f));
 assert(!ReticleTangents(kProfiles[0],2,untouched,0)&&!ReticleTangents(kProfiles[0],2,untouched,nan));
 assert(EyeVisibility({{nan,0},.08f})==0);
 Lens unchanged{};unchanged.radius=19;Matrix bad=Pose(0,0,0,{});bad[0]=2;assert(!BuildLens(kProfiles[0],bad.data(),unchanged)&&unchanged.radius==19);
 bad=Pose(0,0,0,{});bad[0]=-1;assert(!BuildLens(kProfiles[0],bad.data(),unchanged));bad[0]=1;bad[7]=1;assert(!BuildLens(kProfiles[0],bad.data(),unchanged));
 for(const auto mark:Crosshair)assert(Finite(mark.x)&&Finite(mark.y)&&std::fabs(mark.x)<=1&&std::fabs(mark.y)<=1);
 std::printf("physical scope: PASS %u rigid/late poses, %u binocular/crop/reticle cases, skinned crossbow aperture transforms and eight profiles\n",frames,optics);
}
