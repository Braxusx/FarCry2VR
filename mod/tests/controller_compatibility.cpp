// Build on Windows with the Win32 SDK or llvm-mingw and link dxguid.
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#define LOG(...) ((void)0)
#include "../src/motion_mouse.h"
#include "../src/common/mounted_view.h"
#include "../src/common/physical_crouch.h"
#include "../src/common/turret_motion.h"

static void check(bool ok,const char* message) {
    if(!ok) {std::fprintf(stderr,"%s\n",message);std::exit(1);}
}
static bool suppress=true;
static bool mouseGate() {return suppress;}
static HRESULT WINAPI readMouse(void*,DWORD bytes,void* result) {
    const LONG motion[]={33,147,-92,120};
    std::memcpy(result,motion,bytes);return S_OK;
}
static HRESULT WINAPI readEvents(void*,DWORD,LPDIDEVICEOBJECTDATA data,LPDWORD count,DWORD) {
    for(DWORD i=0;i<*count;++i) {data[i].dwOfs=i*4;data[i].dwData=77;}
    return S_OK;
}
static HRESULT WINAPI formatMouse(void*,LPCDIDATAFORMAT) {return S_OK;}
static ULONG WINAPI releaseMouse(void*) {return 0;}
static void testMouse() {
    void* native[32]{};
    native[2]=reinterpret_cast<void*>(releaseMouse);
    native[9]=reinterpret_cast<void*>(readMouse);native[10]=reinterpret_cast<void*>(readEvents);
    native[11]=reinterpret_cast<void*>(formatMouse);
    void** object=native;
    auto* mouse=motion_mouse::Mouse::Copy(&object,mouseGate);
    check(mouse!=nullptr,"allocate isolated mouse view");object=mouse->entries;
    DIOBJECTDATAFORMAT fields[]={{&GUID_XAxis,4,DIDFT_RELAXIS,0},{&GUID_YAxis,8,DIDFT_RELAXIS,0}};
    DIDATAFORMAT format={sizeof(DIDATAFORMAT),sizeof(DIOBJECTDATAFORMAT),DIDF_RELAXIS,16,2,fields};
    motion_mouse::SetFormat(&object,&format);
    LONG state[4]{};
    motion_mouse::State(&object,sizeof state,state);
    check(state[0]==33 && !state[1] && !state[2] && state[3]==120,"relative look isolated from wheel/buttons");
    DIDEVICEOBJECTDATA events[4]{};DWORD count=4;
    motion_mouse::Events(&object,sizeof events[0],events,&count,DIGDD_PEEK);
    check(count==4 && events[0].dwData==77 && !events[1].dwData && !events[2].dwData && events[3].dwData==77,"buffered and peek reads");
    suppress=false;motion_mouse::State(&object,sizeof state,state);
    check(state[1]==147 && state[2]==-92,"native menus retain cursor");
    suppress=true;format.dwFlags=DIDF_ABSAXIS;motion_mouse::SetFormat(&object,&format);
    motion_mouse::State(&object,sizeof state,state);check(state[1]==147,"absolute input is preserved");
    motion_mouse::Mouse::Release(&object);
}
int main() {
    using namespace fc2vr::tracking;
    PhysicalCrouch crouch;
    check(!crouch.Step(1,true,.43f,0,0),"no crouch inferred from first low pose");
    check(!crouch.Step(1,true,0,0,0) && crouch.Step(1,true,.40f,0,0),"tracked descent requests crouch");
    for(int i=0;i<400;++i)check(!crouch.Step(1,true,.40f,1,1),"sustained crouch issues one toggle");
    check(!crouch.Step(1,false,0,1,1) && crouch.Step(1,true,.05f,1,1),"tracking recovery restores owned stance once");
    check(!crouch.Step(1,true,.40f,1,1) && !crouch.Step(1,true,0,1,1),"physical stance leaves manual crouch alone");
    CrouchEyeHeight eyes;
    check(eyes.Correction(1,1.7f,false,0,0,0)==0,"standing reference");
    check(std::fabs(eyes.Correction(1,1.12f,true,1,1,200)-.58f)<.001f,"avoid double crouch");
    check(eyes.Correction(1,1.12f,false,1,1,210)>.57f,"last crouched skeleton arrives after the standing action");
    check(eyes.Correction(1,1.37f,false,0,1,450)>.32f && !eyes.Correction(1,1.37f,false,0,0,1700),"native standing transition has bounded ownership");
    check(!eyes.Correction(2,1.1f,true,1,1,1750),"replacement pawn cannot inherit standing height");
    BodyPose body{};body.valid=true;body.skeleton=1;body.graphics=2;body.timeMs=1000;body.root[14]=30;
    GameBasis view;view.P.z=31.65f;float feet=30;MountedViewHeight mount;
    check(mount.Update(view,body,1000,true,false,0,&feet),"mounted with no carried gun or pawn token");
    body.root[14]+=.4f;feet+=.1f;body.timeMs+=10;view.P.z+=.5f;
    check(mount.Update(view,body,1010,true,false,0,&feet) && std::fabs(view.P.z-31.75f)<.001f,"moving platform, animated rig and barrel move independently");
    check(!mount.Update(view,body,1020,false,false,0,&feet),"dismount releases viewpoint");
    MountedSeatView seat;MountSupport deck{{10,20,3},0,19,1};
    view.F={1,0,0};view.R={0,-1,0};view.P={11,20,4.6f};
    check(seat.Update(view,deck,true,false),"acquire hull");
    view.P={18,28,5};view.F={0,1,0};deck.position.y+=.3f;
    check(seat.Update(view,deck,true,false) && std::fabs(view.F.x-1)<.001f && std::fabs(view.P.x-11)<.001f
        && std::fabs(view.P.y-20.3f)<.001f,"barrel traverse cannot rotate the eye or drag it around the deck");
    deck.yaw=1.5707963f;seat.Update(view,deck,true,false);
    check(std::fabs(view.P.x-10)<.001f && std::fabs(view.P.y-21.3f)<.001f && view.F.y>.99f,"real platform turn and translation carry the headset");
    check(!seat.Update(view,{},false,false),"dismount releases the deck");
    for(bool both:{false,true}) {
        check(fc2vr::turret::RearHandleYaw(0,.10f,0,both)<-.18f,"rear handles right drives muzzle left");
        check(fc2vr::turret::RearHandleYaw(0,-.10f,0,both)>.18f,"rear handles left drives muzzle right");
    }
    testMouse();
    std::puts("Controller compatibility checks passed.");
}
