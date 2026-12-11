#include "../src/physical_scope_draw.h"
#include "../src/common/physical_scope.h"
#include "../src/physical_scope_reticle.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <vector>

using namespace physical_scope_draw;
namespace {
unsigned checks=0;
void Check(bool value,const char* what){++checks;if(!value){std::fprintf(stderr,"FAIL: %s\n",what);std::exit(1);}}
template<class T>void Drop(T*& p){if(p){p->Release();p=nullptr;}}
ID3D10Device* device=nullptr;
struct Surface {
 ID3D10Texture2D* texture=nullptr;ID3D10RenderTargetView* view=nullptr;
 ~Surface(){Drop(view);Drop(texture);}
};
void Target(Surface& s,unsigned w=256,unsigned h=256,DXGI_FORMAT format=DXGI_FORMAT_R8G8B8A8_UNORM,unsigned samples=1){
 Drop(s.view);Drop(s.texture);D3D10_TEXTURE2D_DESC d{};d.Width=w;d.Height=h;d.MipLevels=d.ArraySize=1;
 d.Format=format;d.SampleDesc.Count=samples;d.Usage=D3D10_USAGE_DEFAULT;d.BindFlags=D3D10_BIND_RENDER_TARGET|D3D10_BIND_SHADER_RESOURCE;
 Check(SUCCEEDED(device->CreateTexture2D(&d,nullptr,&s.texture)),"create target");
 Check(SUCCEEDED(device->CreateRenderTargetView(s.texture,nullptr,&s.view)),"create target view");
}
void Clear(Surface& s,float r=0,float g=1,float b=0){float c[]{r,g,b,1};device->ClearRenderTargetView(s.view,c);}
ID3D10Texture2D* Depth(unsigned width=128,unsigned height=128){
 D3D10_TEXTURE2D_DESC d{};d.Width=width;d.Height=height;d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;
 d.Format=DXGI_FORMAT_R32_FLOAT;d.Usage=D3D10_USAGE_DEFAULT;d.BindFlags=D3D10_BIND_SHADER_RESOURCE;
 ID3D10Texture2D* texture=nullptr;Check(SUCCEEDED(device->CreateTexture2D(&d,nullptr,&texture)),"create linear depth");return texture;
}
void FillDepth(ID3D10Texture2D* texture,float left,float right){
 D3D10_TEXTURE2D_DESC d{};texture->GetDesc(&d);std::vector<float> v(d.Width*d.Height);
 for(unsigned y=0;y<d.Height;++y)for(unsigned x=0;x<d.Width;++x)v[y*d.Width+x]=x<d.Width/2?left:right;
 device->UpdateSubresource(texture,0,nullptr,v.data(),d.Width*4,0);
}
std::vector<unsigned char> Pixels(ID3D10Texture2D* texture){
 D3D10_TEXTURE2D_DESC d{};texture->GetDesc(&d);Check(d.Format==DXGI_FORMAT_R8G8B8A8_UNORM&&d.SampleDesc.Count==1,"read RGBA8");
 auto stagingDesc=d;stagingDesc.Usage=D3D10_USAGE_STAGING;stagingDesc.BindFlags=0;stagingDesc.CPUAccessFlags=D3D10_CPU_ACCESS_READ;
 ID3D10Texture2D* staging=nullptr;Check(SUCCEEDED(device->CreateTexture2D(&stagingDesc,nullptr,&staging)),"create staging");
 device->CopyResource(staging,texture);D3D10_MAPPED_TEXTURE2D map{};Check(SUCCEEDED(staging->Map(0,D3D10_MAP_READ,0,&map)),"read staging");
 std::vector<unsigned char> result(d.Width*d.Height*4);
 for(unsigned y=0;y<d.Height;++y)std::memcpy(result.data()+y*d.Width*4,static_cast<unsigned char*>(map.pData)+y*map.RowPitch,d.Width*4);
 staging->Unmap(0);Drop(staging);return result;
}
void Bitmap(const char* name,const std::vector<unsigned char>& pixels,unsigned w=256,unsigned h=256){
 BITMAPFILEHEADER file{};file.bfType=0x4d42;file.bfOffBits=sizeof(file)+sizeof(BITMAPINFOHEADER);file.bfSize=file.bfOffBits+w*h*4;
 BITMAPINFOHEADER info{};info.biSize=sizeof(info);info.biWidth=w;info.biHeight=-static_cast<LONG>(h);info.biPlanes=1;info.biBitCount=32;info.biCompression=BI_RGB;
 auto bgra=pixels;for(size_t i=0;i<bgra.size();i+=4)std::swap(bgra[i],bgra[i+2]);
 auto* f=std::fopen(name,"wb");Check(f!=nullptr,"create preview");std::fwrite(&file,sizeof file,1,f);std::fwrite(&info,sizeof info,1,f);std::fwrite(bgra.data(),bgra.size(),1,f);std::fclose(f);
}
const unsigned char* At(const std::vector<unsigned char>& p,unsigned x,unsigned y,unsigned width=256){return &p[(y*width+x)*4];}
bool Green(const unsigned char* p){return p[0]<4&&p[1]>250&&p[2]<4;}
bool Black(const unsigned char* p){return p[0]<5&&p[1]<5&&p[2]<5;}
std::array<ReticleVertex,6> bar{{{{-.9f,-.035f},{0,0},{0,0,0,1}},{{.9f,-.035f},{1,0},{0,0,0,1}},{{.9f,.035f},{1,1},{0,0,0,1}},
 {{-.9f,-.035f},{0,0},{0,0,0,1}},{{.9f,.035f},{1,1},{0,0,0,1}},{{-.9f,.035f},{0,1},{0,0,0,1}}}};
DrawParams Params(float distance=.1f,float nearPlane=.01f){
 DrawParams p{};p.token={1,123,456};p.forward[2]=p.axis[2]=1;p.right[0]=p.up[1]=1;p.center[2]=distance;
 p.halfSize[0]=p.halfSize[1]=.03f;p.sourceTan[0]=p.sourceTan[1]=p.imageTan[0]=p.imageTan[1]=p.reticleTan[0]=p.reticleTan[1]=1;
 p.apertureCount=10;for(unsigned i=0;i<10;++i){float a=i*6.28318530718f/10;p.aperture[i][0]=.03f*std::cos(a);p.aperture[i][1]=.03f*std::sin(a);}
 p.viewProjection[0]=p.viewProjection[5]=distance*20;p.viewProjection[10]=100/(100-nearPlane);p.viewProjection[11]=1;p.viewProjection[14]=-nearPlane*100/(100-nearPlane);
 p.reticle.key=1;p.reticle.runCount=1;p.reticle.runs[0]={bar.data(),unsigned(bar.size()),false};return p;
}
void Gradient(Surface& source){
 D3D10_TEXTURE2D_DESC d{};source.texture->GetDesc(&d);std::vector<unsigned char> pixels(d.Width*d.Height*4);
 for(unsigned y=0;y<d.Height;++y)for(unsigned x=0;x<d.Width;++x){auto* p=&pixels[(y*d.Width+x)*4];p[0]=static_cast<unsigned char>(x*255/(d.Width-1));p[1]=((x/16+y/16)&1)?190:60;p[2]=static_cast<unsigned char>(y*255/(d.Height-1));p[3]=255;}
 device->UpdateSubresource(source.texture,0,nullptr,pixels.data(),d.Width*4,0);
}
unsigned calls=0;
void STDMETHODCALLTYPE RawDraw(ID3D10Device* d,UINT count,UINT start){++calls;d->Draw(count,start);}
void StateRestored(ID3D10RenderTargetView* expected,const D3D10_VIEWPORT& viewport,ID3D10ShaderResourceView* srv){
 ID3D10RenderTargetView* rtv=nullptr;device->OMGetRenderTargets(1,&rtv,nullptr);Check(rtv==expected,"render target restored");Drop(rtv);
 D3D10_VIEWPORT actual{};UINT count=1;device->RSGetViewports(&count,&actual);Check(count==1&&!std::memcmp(&actual,&viewport,sizeof actual),"viewport restored");
 D3D10_PRIMITIVE_TOPOLOGY topology{};device->IAGetPrimitiveTopology(&topology);Check(topology==D3D10_PRIMITIVE_TOPOLOGY_LINESTRIP,"topology restored");
 ID3D10ShaderResourceView* view=nullptr;device->PSGetShaderResources(0,1,&view);Check(view==srv,"shader resource restored");Drop(view);
 ID3D10VertexShader* vs=nullptr;device->VSGetShader(&vs);Check(vs==nullptr,"vertex shader restored");Drop(vs);
}
}
int main(int argc,char** argv){
 const HRESULT hr=D3D10CreateDevice(nullptr,D3D10_DRIVER_TYPE_WARP,nullptr,0,D3D10_SDK_VERSION,&device);
 Check(SUCCEEDED(hr),"create D3D10 WARP device");Check(Init(device),"compile real shaders and initialize renderer");
 Surface source,target,sentinel;Target(source);Target(target);Target(sentinel,32,32);Gradient(source);
 auto* depth=Depth();FillDepth(depth,10,10);auto p=Params();
 ID3D10ShaderResourceView* sourceView=nullptr;Check(SUCCEEDED(device->CreateShaderResourceView(source.texture,nullptr,&sourceView)),"sentinel SRV");
 D3D10_VIEWPORT viewport{2,3,19,23,.2f,.8f};device->OMSetRenderTargets(1,&sentinel.view,nullptr);device->RSSetViewports(1,&viewport);
 device->IASetPrimitiveTopology(D3D10_PRIMITIVE_TOPOLOGY_LINESTRIP);device->PSSetShaderResources(0,1,&sourceView);
 Check(StoreScene(device,source.texture,p.token),"capture RGBA scene");StateRestored(sentinel.view,viewport,sourceView);
 Clear(target);Check(Draw(device,target.texture,depth,p,RawDraw),"draw physical scope");Check(calls==2,"bypass function used for image and reticle");StateRestored(sentinel.view,viewport,sourceView);
 auto pixels=Pixels(target.texture);Check(Green(At(pixels,10,10)),"outside aperture untouched");Check(Black(At(pixels,128,128)),"black authored triangle center");Check(!Green(At(pixels,165,150)),"magnified scene inside aperture");
 if(argc>1){char path[1024];std::snprintf(path,sizeof path,"%s/scope-open.bmp",argv[1]);Bitmap(path,pixels);}
 FillDepth(depth,.05f,10);Clear(target);Check(Draw(device,target.texture,depth,p),"draw with foreground occluder");pixels=Pixels(target.texture);
 Check(Green(At(pixels,90,128)),"foreground hides reticle");Check(Green(At(pixels,90,150)),"foreground hides scene");Check(Black(At(pixels,165,128)),"far side reticle remains");Check(!Green(At(pixels,165,150)),"far side image remains");
 if(argc>1){char path[1024];std::snprintf(path,sizeof path,"%s/scope-occluded.bmp",argv[1]);Bitmap(path,pixels);}
 FillDepth(depth,.005f,1);p.linearDepthScale=10;Clear(target);Check(Draw(device,target.texture,depth,p),"scaled low resolution linear depth");pixels=Pixels(target.texture);Check(Green(At(pixels,90,150))&&!Green(At(pixels,165,150)),"depth scale and pixel remap agree");
 p=Params(.05f,.1f);FillDepth(depth,10,10);Clear(target);Check(Draw(device,target.texture,depth,p),"lens inside eye near plane");pixels=Pixels(target.texture);Check(Black(At(pixels,128,128))&&!Green(At(pixels,165,150)),"near plane clamp keeps physical lens visible");
 FillDepth(depth,.025f,.025f);Clear(target);Check(Draw(device,target.texture,depth,p),"near lens respects nearer object");pixels=Pixels(target.texture);Check(Green(At(pixels,128,128)),"near plane clamp never bypasses depth");
 for(float distance:{.05f,.1f,.3f,.6f}){
  p=Params(distance);FillDepth(depth,10,10);Clear(target);Check(Draw(device,target.texture,depth,p),"clear requested relief");pixels=Pixels(target.texture);Check(At(pixels,165,150)[0]>20,"image lit at requested relief");
  p.eye[0]=.064f;Clear(target);Check(Draw(device,target.texture,depth,p),"other eye 64mm separated");pixels=Pixels(target.texture);Check(Black(At(pixels,165,150)),"other eye outside exit pupil is dark");
 }
 p=Params();p.eye[0]=.015f;Clear(target);Check(Draw(device,target.texture,depth,p),"soft pupil edge");pixels=Pixels(target.texture);Check(At(pixels,165,150)[0]>5&&At(pixels,165,150)[0]<160,"pupil edge fades image");
 p=Params();p.sourceTan[0]=p.sourceTan[1]=2;Clear(target);Check(Draw(device,target.texture,depth,p),"actual source FOV crop");pixels=Pixels(target.texture);Check(std::abs(int(At(pixels,165,150)[0])-159)<=3,"source image tangent ratio applied once");
 auto vertical=bar;for(auto& vertex:vertical)std::swap(vertex.position[0],vertex.position[1]);
 p=Params();p.eye[0]=.006f;p.viewProjection[12]=-p.eye[0]*p.viewProjection[0];p.reticle.key=4;p.reticle.runs[0].vertices=vertical.data();
 Clear(target);Check(Draw(device,target.texture,depth,p),"lateral eye with corresponding view transform");pixels=Pixels(target.texture);
 Check(Black(At(pixels,128,128))&&!Black(At(pixels,112,128)),"reticle remains collimated while aperture shifts");
 Check(std::abs(int(At(pixels,165,150)[0])-190)<=3,"scene and reticle use matching per-eye parallax");
 p=Params();Clear(target);p.token.frame++;Check(!Draw(device,target.texture,depth,p),"stale frame rejected");p.token.frame--;p.token.weapon++;Check(!Draw(device,target.texture,depth,p),"wrong weapon rejected");p.token.weapon--;p.token.profile++;Check(!Draw(device,target.texture,depth,p),"wrong profile rejected");
 pixels=Pixels(target.texture);Check(Green(At(pixels,128,128)),"rejected identity never writes");
 p=Params();p.aperture[4][0]=0;p.aperture[4][1]=0;Check(!Draw(device,target.texture,depth,p),"nonconvex aperture rejected");p=Params();p.viewProjection[0]=std::numeric_limits<float>::quiet_NaN();Check(!Draw(device,target.texture,depth,p),"nonfinite pose rejected");
 p=Params();FillDepth(depth,std::numeric_limits<float>::quiet_NaN(),10);Clear(target);Check(Draw(device,target.texture,depth,p),"invalid depth handled in shader");pixels=Pixels(target.texture);Check(Green(At(pixels,90,150)),"NaN depth fails closed");
 FillDepth(depth,0,0);Clear(target);Check(Draw(device,target.texture,depth,p),"native zero cleared depth");pixels=Pixels(target.texture);Check(!Green(At(pixels,165,150)),"zero depth is native far/clear");
 // A zero-alpha original texture removes only its reticle, retaining the image.
 const unsigned char transparent[]{255,255,255,0};p.reticle.key=2;p.reticle.rgba=transparent;p.reticle.width=p.reticle.height=1;p.reticle.runs[0].alphaTest=true;
 Clear(target);Check(Draw(device,target.texture,depth,p),"alpha tested material run");pixels=Pixels(target.texture);Check(!Black(At(pixels,128,128)),"alpha test preserves cutout");
 const unsigned char accepted[]{255,255,255,192};p.reticle.key=3;p.reticle.rgba=accepted;
 Clear(target);Check(Draw(device,target.texture,depth,p),"alpha test accepts partial coverage");pixels=Pixels(target.texture);Check(Black(At(pixels,128,128)),"accepted stock black cutout remains opaque");
 // Source resolve and HDR input exercise the formats used by different game paths.
 Surface multi;Target(multi,64,64,DXGI_FORMAT_R8G8B8A8_UNORM,4);Clear(multi,.8f,.2f,.1f);p=Params();Check(StoreScene(device,multi.texture,p.token),"resolve MSAA scene");Clear(target);Check(Draw(device,target.texture,depth,p),"draw resolved scene");pixels=Pixels(target.texture);Check(At(pixels,165,150)[0]>190,"resolved scene sampled");
 Surface hdr;Target(hdr,64,64,DXGI_FORMAT_R16G16B16A16_FLOAT);Clear(hdr,.1f,.2f,.8f);Check(StoreScene(device,hdr.texture,p.token),"capture HDR scene");Clear(target);Check(Draw(device,target.texture,depth,p),"draw HDR scene");pixels=Pixels(target.texture);Check(At(pixels,165,150)[2]>190,"HDR scene sampled");
 Target(source,192,160);Gradient(source);Target(target,192,160);Drop(depth);depth=Depth(96,80);FillDepth(depth,10,10);
 Check(StoreScene(device,source.texture,p.token),"capture resized scene");Clear(target);Check(Draw(device,target.texture,depth,p),"draw resized targets");pixels=Pixels(target.texture);Check(Black(At(pixels,96,80,192)),"resized reticle center");
 // Start with an empty production reticle cache after the synthetic material checks.
 Release();Check(Init(device),"fresh production cache");
 Target(source,512,512);Clear(source,.75f,.82f,.9f);Target(target,512,512);Drop(depth);depth=Depth(256,256);FillDepth(depth,10,10);
 constexpr unsigned profileCount=sizeof(fc2vr::physical_scope::kProfiles)/sizeof(fc2vr::physical_scope::kProfiles[0]);
 static_assert(profileCount==8,"exercise all eight scoped weapons");
 std::array<DrawParams,profileCount> stockParams{};
 std::array<std::vector<unsigned char>,profileCount> stockPixels{};
 unsigned profileIndex=0;
 for(const auto& profile:fc2vr::physical_scope::kProfiles){
  namespace optical=fc2vr::physical_scope;
  p=Params(.08f);p.token.profile=profile.key;p.halfSize[0]=profile.halfSize.x;p.halfSize[1]=profile.halfSize.y;
  p.viewProjection[0]=.08f*.7f/profile.halfSize.x;p.viewProjection[5]=.08f*.7f/profile.halfSize.y;
  p.apertureCount=profile.apertureCount;for(unsigned i=0;i<p.apertureCount;++i){p.aperture[i][0]=profile.aperture[i].x;p.aperture[i][1]=profile.aperture[i].y;}
  optical::Vec2 tangent{};Check(optical::ReticleTangents(profile,6,tangent),"stock reticle angle");
  p.sourceTan[0]=p.imageTan[0]=p.reticleTan[0]=tangent.x;p.sourceTan[1]=p.imageTan[1]=p.reticleTan[1]=tangent.y;
  p.reticle=optical::Reticle(profile.key);
  Check(StoreScene(device,source.texture,p.token),"capture for physical reticle");Clear(target);Check(Draw(device,target.texture,depth,p),"render physical reticle geometry/materials");pixels=Pixels(target.texture);
  unsigned dark=0;for(size_t i=0;i<pixels.size();i+=4)if(pixels[i]<100&&pixels[i+1]<100&&pixels[i+2]<100)++dark;std::printf("stock %08x dark=%u\n",profile.key,dark);
  if(argc>1){char path[1024];std::snprintf(path,sizeof path,"%s/scope-stock-%08x.bmp",argv[1],profile.key);Bitmap(path,pixels,512,512);}
  if(profile.key==0x754de9d0u){
   const auto* center=At(pixels,256,256,512);
   Check(center[1]>200 && center[0]<90 && center[2]<90,"centered green AR-16 dot");
  }else Check(dark>100,"crosshair is visible");
  stockParams[profileIndex]=p;stockPixels[profileIndex++]=pixels;
 }
 for(unsigned i=0;i<3*profileCount;++i){
  const unsigned index=profileCount-1-i%profileCount;p=stockParams[index];p.token.frame=100+i;p.token.weapon=1000+index;
  Clear(target);Check(!Draw(device,target.texture,depth,p),"switch cannot reuse preceding weapon image");
  Check(StoreScene(device,source.texture,p.token),"eight-weapon switch capture");
  Check(Draw(device,target.texture,depth,p),"eight-weapon GPU asset cache reuse");
  Check(Pixels(target.texture)==stockPixels[index],"switched scope keeps exactly its own physical reticle");
 }
 InvalidateScene();Check(!Draw(device,target.texture,depth,p),"explicit invalidation rejects old capture");
 Release();Check(Init(device),"renderer release and recreate");Release();device->ClearState();Drop(sourceView);Drop(depth);Drop(device);
 std::printf("PASS: %u D3D10 WARP scope checks\n",checks);return 0;
}
