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
static void testMountedSupportChanges() {
    using namespace fc2vr::tracking;
    MountedSeatView seat;
    GameBasis view;
    view.P={10,12,4};
    check(seat.Update(view,{},true,false),"hold entry before first game-thread sample");
    MountSupport unknown{{20,20,3},1.2f,0,1,1};
    view.P={30,40,5};view.F={1,0,0};
    seat.Update(view,unknown,true,false);
    unknown.position.x+=.6f;
    seat.Update(view,unknown,true,false);
    check(view.P.x==10 && view.P.y==12 && view.F.y==1,"unidentified mount ignores the animated operator");
    MountSupport deck{{7,8,3},0,42,1,1};
    seat.Update(view,deck,true,false);
    check(view.P.x==10 && view.P.y==12,"late hull acquisition preserves eye position");
    deck.position.x+=2;deck.position.z+=.25f;seat.Update(view,deck,true,false);
    check(view.P.x==12 && view.P.z==4.25f,"real vehicle translation carries the view");
    deck.yaw=1.5707963f;seat.Update(view,deck,true,false);
    check(std::fabs(view.P.x-5)<.001f && std::fabs(view.P.y-11)<.001f && view.F.x<-.99f,"turn about the hull origin");
    const auto held=view;
    deck.position.x=NAN;seat.Update(view,deck,true,false);
    view.P={99,99,99};seat.Update(view,{},true,false);
    check(view.P.x==held.P.x && view.F.x==held.F.x,"invalid and missing samples keep the last good view");
    view.P={98,98,98};seat.Update(view,{},false,true);
    check(view.P.z==held.P.z,"pause retains eye height through a publication gap");
    deck={{22,30,11},-1,77,1,1};
    seat.Update(view,deck,true,false);
    check(view.P.x==held.P.x && view.F.x==held.F.x,"replacement hull rebases without a jump");
    deck.position.y+=.5f;seat.Update(view,deck,true,false);
    check(std::fabs(view.P.y-held.P.y-.5f)<.001f,"translation resumes from the reacquired hull");
    view.P={-8,14,9};++deck.generation;seat.Update(view,deck,true,false);
    check(view.P.x==-8 && view.P.y==14,"same pawn on a new mount captures a fresh entry");
    view.P.x=15;deck.pawn=2;seat.Update(view,deck,true,false);
    check(view.P.x==15,"replacement pawn starts a fresh mount");
    check(!seat.Update(view,{},false,false),"exit releases the mounted reference");
    view.P.x=NAN;
    check(!seat.Update(view,{},true,false),"invalid entry pose can retry");
    view.P={1,2,3};seat.Update(view,{},true,false);
    check(view.P.x==1 && view.P.y==2,"fresh entry after dismount");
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
    testMountedSupportChanges();
    testMouse();
    std::puts("Controller compatibility checks passed.");
}
