// Build on Windows with the Win32 SDK or llvm-mingw and link dxguid.
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#define LOG(...) ((void)0)
#include "../src/motion_mouse.h"
#include "../src/common/mounted_view.h"
#include "../src/common/shoulder_frame.h"
#include "../src/common/body_facing.h"
#include "../src/common/weapon_direction.h"
#include "../src/common/special_reload_rig.h"
#include "../src/common/manual_pump.h"
#include "../src/common/manual_shotgun.h"
#include "../src/common/special_reload.h"
#include "../src/common/physical_crouch.h"
#include "../src/common/turret_motion.h"
#include "../src/common/turret_grab.h"
#include "../src/common/support_pose.h"
#include "../src/common/free_fingers.h"
#include "../src/common/motion_steering.h"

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

static void testPivotEntryHeight() {
    using namespace fc2vr::tracking;
    PivotEntryEye approach;
    BodyOwner rig{4,5};
    approach.Observe(rig,1,100,37.066f);
    const auto* z=approach.Height(rig,1,800);
    check(z && *z==37.066f,"the last effective on-foot height survives the enter animation");
    check(!approach.Height(rig,2,800) && !approach.Height({4,6},1,800)
        && !approach.Height(rig,1,1700) && !approach.Height(rig,1,80),"stale poses and replaced players cannot set gunner height");
    GameBasis view;
    view.P={10,20,36.901f};
    MountedSeatView seat;
    seat.Update(view,{},true,false,1.67f,z);
    check(view.P.z==*z && seat.UsesPivotEye(),"mount starts at the exact on-foot height before support arrives");
    view.P.z=37.265f;
    seat.Update(view,{{},0,0,1,1},true,false,1.67f,nullptr);
    check(view.P.z==*z,"barrel pitch does not replace the on-foot height");
    PoseFrame frame;
    frame.game=view;
    const Vec3 eye{0,0,0};
    auto lowered=eye;
    lowered.y-=.22f;
    check(std::fabs(frame.WorldPosition(eye).z-frame.WorldPosition(lowered).z-.22f)<.0001f,
        "physically lowering the headset still lowers the view by the same amount");
    MountSupport rail{{10,20,35},0,5,1,1,true,35.6f};
    seat.Update(view,rail,true,false,1.67f,z);
    check(std::fabs(view.P.z-37.27f)<.0001f,"late rail identification still uses its native floor");
    seat.Update(view,{},false,false);
    view.P.z=44.5f;
    seat.Update(view,{{},0,0,2,2},true,false,1.67f,nullptr);
    check(view.P.z==44.5f && !seat.UsesPivotEye(),"a cold pivot mount uses the native height");
}

static void testWeaponHipDirection() {
    using fc2vr::weapons::LimitHipSightYaw;
    for(float x:{.82f,.91f,.98f}) for(float side:{-1.f,1.f}) {
        float ray[3]={x,side*std::sqrt(1-x*x-.01f),.10f};
        LimitHipSightYaw(ray);
        check(std::fabs(std::atan2(ray[1],ray[0]))<=.20944f && ray[2]==.10f
            && std::fabs(ray[0]*ray[0]+ray[1]*ray[1]+ray[2]*ray[2]-1)<.0001f,
            "untrusted hip directions keep pitch and unit length while rejecting a large left or right cant");
    }
    float accepted[3]={.953f,-.169f,.252f};
    LimitHipSightYaw(accepted);
    check(accepted[0]==.953f && accepted[1]==-.169f && accepted[2]==.252f,"normal carried rifle measurements stay unchanged");
    float invalid[3]={NAN,1,0};
    LimitHipSightYaw(invalid);
    check(invalid[0]==1 && invalid[1]==0 && invalid[2]==0,"invalid directions fall back to the model axis");
    using namespace fc2vr::special_reload;
    struct Bone {uint32_t hash;int parent;};
    Bone flame[8]{};
    for(int i=0;i<8;++i)flame[i]={FlameBones[i],i?0:-1};
    const auto* rig=Match(flame,8);
    check(rig && rig->kind==Kind::Flame,"the flamethrower can identify its nozzle basis on first draw");
    const uint32_t lengths[]={0,3,2,16,3,15,0,14};
    uint32_t prior=2166136261u^8u;
    for(int i=0;i<8;++i) {prior=(prior^flame[i].hash)*16777619u;prior=(prior^lengths[i])*16777619u;}
    check(prior==FlameHoldKey,"the flame identity keeps its existing saved offsets");
    flame[4].hash^=1;
    check(!Match(flame,8),"an unrelated eight-bone weapon cannot take the flame identity");
    float muzzle[]={1,0,0,0, 0,1,0,0, 0,0,1,0, -.019137f,.775589f,.115789f,1};
    fc2vr::tracking::Vec3 origin{},forward{};
    check(FlameNozzle(muzzle,origin,forward) && origin.y==FlameNozzleOrigin.y
        && forward.x==0 && forward.y==1,"the shipped muzzle is the FX_FIRE origin and Y axis");
    muzzle[0]=muzzle[5]=0;muzzle[1]=1;muzzle[4]=-1;
    check(FlameNozzle(muzzle,origin,forward) && forward.x==-1 && forward.y==0,
        "animated muzzle directions come from the native bone matrix");
    muzzle[0]=5;
    check(!FlameNozzle(muzzle,origin,forward) && forward.x==-1,"a malformed matrix cannot replace the muzzle ray");
}

static void testMountedHeadTravelAndCollar() {
    using namespace fc2vr::tracking;
    MountedHeadTravel travel;
    ReferenceFrame reference{{.02f,1.5f,-.04f}};
    const auto original=reference;
    check(!travel.Update(reference,{0,1.5f,0},1,true,false),"mount captures the physical head without snapping");
    travel.Update(reference,{.07f,1.35f,.04f},1,true,false);
    check(reference.origin.x==original.origin.x && reference.origin.z==original.origin.z,
        "ordinary lean and nod keep the native tracking scale");
    reference=original;
    const Vec3 away{1.4f,1.25f,.8f};
    travel.Update(reference,away,1,true,false);
    check(std::hypot(away.x-(reference.origin.x-original.origin.x),away.z-(reference.origin.z-original.origin.z))<.21f
        && reference.origin.y==original.origin.y,"a full sideways step stays near the station without changing head height");
    const auto seated=reference;
    reference=original;
    check(!travel.Update(reference,away,1,false,true) && reference.origin.x==seated.origin.x,"pause retains the station");
    reference=original;
    check(travel.Update(reference,away,1,false,false) && reference.origin.x==seated.origin.x,"dismount inherits the mounted view offset");
    check(!travel.Update(reference,away,1,false,false) && reference.origin.x==seated.origin.x,"exit rebases only once");
    reference=original;
    travel.Update(reference,{0,1.5f,0},1,true,false);
    check(!travel.Update(reference,away,2,true,false) && reference.origin.x==original.origin.x,"recenter discards the previous station");
    Vec3 forward{},right{};
    check(HeadFacing({0,0,-1},{0,1,0},forward,right) && forward.y==1 && right.x==1,
        "looking straight down still defines visual body yaw");
    check(HeadFacing({0,0,-1},{-1,0,0},forward,right) && forward.x==-1 && right.y==1,
        "turning while looking down rotates the visual body");
    using fc2vr::shoulder::ReachScale;
    check(ReachScale(.48f,.51f,1)==1 && ReachScale(.55f,.51f,1)==1
        && ReachScale(.8f,0,1)==1 && ReachScale(4,.51f,1)==1.36f,"ordinary reaches and overextension bounds");
    const float reach=ReachScale(.735f,.51f,1);
    check(std::fabs(.735f-reach*.51f-.05f)<.001f && reach==ReachScale(1.47f,1.02f,2),
        "Frank's extended wrist retains its target with five centimetres of shoulder travel");
    using fc2vr::shoulder::CollarDrop;
    fc2vr::shoulder::CollarMask collar;
    // torso, neck, head, Head Root, camera, camera child, clavicle, sleeve, arm helper
    int parents[]{-1,0,1,2,3,3,5,2,7,3};
    auto build=[&](int root) { collar.Build(10,root,5,[&](int i){return parents[i];},
        [](int i){return i==7 || i==9;}); };
    build(4);
    check(collar.head==3 && collar.weight[2]==.5f && collar.weight[3]==1 && collar.weight[4]==1,
        "neck and head follow the same bounded collar correction");
    for(int i:{0,1,5,6,7,8,9}) check(!collar.weight[i],"spine, camera subtree and arm helpers stay native");
    const float down=CollarDrop(-std::sin(50.f*.01745329252f),.015f,1.f);
    check(down>.06f && down<.07f && CollarDrop(-.34f,.015f,1.f)==0,
        "steep hatch view gains clearance while shallow view remains unchanged");
    build(-1);
    check(collar.head<0 && !collar.weight[3],"unknown replacement skeleton cannot inherit the previous mask");
    check(CollarDrop(0,0,1)==0 && CollarDrop(-1,.12f,1)==0,"clear collars and normal looks retain the authored pose");
    check(std::fabs(CollarDrop(-1,.015f,1)-.07f)<.0001f && CollarDrop(-1,-.2f,1)==.16f,
        "the collar clears a downward eye pose with bounded displacement");
}

static void testTurretAimAndFeedback() {
    using namespace fc2vr::turret;
    const auto wrist=HandlePitch(.06f,0,true,true,false);
    const auto lift=HandlePitch(0,.08f,true,true,false);
    check(wrist>.075f && lift>.16f,"a small wrist tilt or eight centimetres of lift requests a deliberate barrel movement");
    check(HandlePitch(0,-.08f,true,true,false)==-lift && HandlePitch(0,.08f,true,true,true)==-lift,
        "hand travel works in both directions and respects motion inversion");
    check(HandlePitch(0,.08f,false,true,false)<lift,"one-hand grip keeps a lighter contribution from height");
    check(HandlePitch(.06f,.28f,true,false,false)==.06f && HandlePitch(0,-.28f,false,false,false)==0,
        "pivot gun follows wrist tilt without lift gain");
    check(HandlePitch(.06f,0,false,false,true)==-.06f,"pivot retains pitch inversion");
    const float rover=RoverHandlePitch(.17f,.09f,true,false);
    const float truck=HandlePitch(.17f,.09f,true,true,false);
    check(rover>.12f && rover<truck*.55f,"Rover lift and wrist pitch are gentler than the truck rail");
    check(RoverHandlePitch(-.17f,-.09f,true,false)==-rover
        && RoverHandlePitch(.17f,.09f,true,true)==-rover,"Rover pitch keeps symmetry and configured inversion");
    check(RoverHandlePitch(2.f,1.f,true,false)==.88f,"Rover pitch does not overshoot by lifting at extreme angles");
    check(!AimSampleInterrupted(4,4.08) && AimSampleInterrupted(4,4.109) && AimSampleInterrupted(4,3.9),
        "a brief input interruption rebases while ordinary samples stay continuous");
    AimResponse roverResponse{true};
    check(std::fabs(roverResponse.Update(rover,0,1,true)-.74f)<.001f,"Rover pitch limits native stick gain above the dead zone");
    GripAim pitch{true};float origin=0;
    check(pitch.Axis(0,0,0,1,origin)==0,"capturing the grip does not move the barrel");
    check(pitch.Axis(0,lift,0,1.011,origin)>.42f,"a small lift clears the native pitch dead zone");
    check(pitch.Axis(.7f,lift,.10f,1.022,origin)==.7f,"deliberate stick tilt takes pitch authority");
    check(pitch.Axis(0,lift,.12f,1.033,origin)==0 && pitch.Axis(0,lift,.12f,1.044,origin)==0,
        "releasing the pitch stick rebases the hands at the new barrel angle");
    pitch.Reset();origin=0;
    check(pitch.Axis(0,0,0,2,origin)==0,"regrip clears the old desired pitch");
    AimResponse stop{true};
    for(int i=0;i<24;++i)stop.Update(2.3f,.3f,3+i*.011);
    check(stop.Update(2.33f,.3f,3.27)==0,"pitch releases input at a native stop");
    check(stop.Update(2.28f,.3f,3.281)<-.42f,"small reversal leaves a native stop without undoing all the overshoot");
    const auto held=ShotHaptics(1,true,true);
    check(held.right>held.left && held.left>0,"firing hand gets the strongest shot cue and the held support hand also responds");
    check(ShotHaptics(0,true,true).right==0 && ShotHaptics(0,true,true).left==0,"rumble off suppresses both shot cues");
    check(ShotHaptics(.5f,false,true).left==0 && ShotHaptics(.5f,false,true).right==held.right*.5f,
        "released support hand is quiet and rumble strength is respected");
    check(ShotHaptics(2,true,false).right==0,"an inactive controller never receives a shot cue");
}

static void testFingerGestures() {
    using namespace fc2vr::presentation;
    using namespace finger_detail;
    for(float mirror:{1.f,-1.f}) {
        FingerPose open;
        for(unsigned digit=0;digit<4;++digit)for(unsigned joint=0;joint<3;++joint) {
            auto& m=open[digit*3+joint];m=Identity();
            m[12]=mirror*(.023f-.016f*digit);m[13]=.004f-.001f*joint;
            m[14]=-.066f-.023f*joint+.002f*digit;
        }
        for(unsigned joint=0;joint<3;++joint) {
            auto& m=open[12+joint];m=Identity();
            m[12]=mirror*(.04f+.008f*joint);m[13]=.02f+.008f*joint;m[14]=-.025f-.018f*joint;
        }
        FingerGestures gestures;
        check(gestures.SetRest(open) && !gestures.SetNativeFist(open),"open fingers are not a native fist endpoint");
        double time=1;
        FingerPose posed,partial,pinch,fist,point;
        check(!gestures.Apply(time,0,0,posed),"released controllers preserve native fingers");
        check(gestures.Apply(time+=.01,.5f,0,partial),"analog grip begins curling the fingers");
        for(unsigned i=0;i<40;++i)gestures.Apply(time+=.011,1,0,pinch);
        check(Length(Subtract(Position(partial[2]),Position(open[2])))<Length(Subtract(Position(pinch[2]),Position(open[2]))),
            "partial grip travels less than a full pinch");
        for(unsigned i=0;i<40;++i)gestures.Apply(time+=.011,1,1,fist);
        for(unsigned i=0;i<40;++i)gestures.Apply(time+=.011,0,1,point);
        check(Position(point[2]).z<Position(fist[2]).z-.02f
            && Position(point[5]).z>Position(open[5]).z+.02f,"pointing extends only the index");
        check(Fits(pinch) && Fits(fist) && Fits(point),"all endpoints are rigid and anatomically connected");
        for(unsigned i=1;i<open.size();++i)if(i%3)
            check(std::fabs(Length(Subtract(Position(open[i]),Position(open[i-1])))
                -Length(Subtract(Position(fist[i]),Position(fist[i-1]))))<.0001f,"finger interpolation preserves the original bone length");
        check(gestures.SetNativeFist(fist),"a settled curled pose is a valid native endpoint");
        check(gestures.Apply(time+=.011,0,0,posed),"release begins from the visible gesture");
        for(unsigned i=0;i<40;++i)gestures.Apply(time+=.011,0,0,posed);
        check(!gestures.Apply(time+=.011,0,0,posed),"release settles to the native empty hand");
        check(gestures.Apply(time+=.011,0,1,posed,true)
            && Length(Subtract(Position(posed[2]),Position(open[2])))<.001f,"pedal trigger leaves the seated hand open");
        for(unsigned i=0;i<40;++i)gestures.Apply(time+=.011,1,0,posed,true);
        check(Length(Subtract(Position(posed[2]),Position(fist[2])))<.001f,"seated grip alone reaches the fist pose");
    }
}

static void testSupportGripNeutralAim() {
    using namespace fc2vr::presentation;
    auto right=Identity(),left=Identity();
    left[12]=.10f;left[14]=-.52f;
    for(auto mode:{SupportMode::Rifle,SupportMode::Pump}) {
        SupportHold support;
        const Vec3 pivot{.03f,.01f,.02f};
        check(CaptureSupport(right,pivot,{-.04f,.08f,-.32f},mode,support),
            "capture native fore-end and palm pivot");
        support.trackedForegrip={left[12],left[13],left[14]};
        support.trackedForegripValid=true;
        Matrix steered,seated;
        check(SupportedControllers(right,left,support,steered,seated),
            "captured two-hand tracking span is usable");
        check(steered[0]==1 && steered[4]==0 && steered[5]==1 && steered[8]==0 && steered[10]==1,
            "the fore-end grip does not turn the weapon at acquisition");
        check(steered[12]==pivot.x && steered[13]==pivot.y && steered[14]==pivot.z
            && seated==steered,"support grip stays on the weapon around the right palm");

        auto moved=left;moved[12]+=.16f;
        check(SupportedControllers(right,moved,support,steered,seated)
            && steered[8]<-.25f && steered[12]==pivot.x,
            "moving the support hand after acquisition still steers around the palm");

        auto shiftedRight=right,shiftedLeft=left;
        shiftedRight[12]+=.3f;shiftedLeft[12]+=.3f;
        check(SupportedControllers(shiftedRight,shiftedLeft,support,steered,seated)
            && std::fabs(steered[8])<.0001f && std::fabs(steered[12]-.33f)<.0001f,
            "translating both hands equally preserves the captured aim");
    }
}

static void testTurretTransferView() {
    using namespace fc2vr::tracking;
    MountedHandoffView handoff;
    const BodyOwner player{17,21};
    GameBasis view;
    view.P={1,2,3};
    check(!handoff.Update(view,100,player,true,false,MountTransfer::None,{}),"on-foot pose passes through");
    view.P={7,8,1};view.F={1,0,0};
    check(handoff.Update(view,108,player,true,false,MountTransfer::Enter,{})
        && view.P.x==1 && view.P.z==3 && view.F.y==1,"native entry cannot push or turn the view on the default action map");
    view.P={5,6,1};
    check(handoff.Update(view,300,player,true,false,MountTransfer::Enter,{}) && view.P.z==3,
        "ongoing entry uses the same last playable pose with no blend");
    MountSupport carrier{{10,20,30},0,81,2,5,true};
    view.P={11,20,32};view.F={0,1,0};
    check(!handoff.Update(view,400,player,true,true,MountTransfer::None,carrier) && view.P.x==11 && view.P.z==32,
        "native mount confirmation cuts directly to the gunner view");
    view.P={40,20,29};
    check(handoff.Update(view,410,player,true,false,MountTransfer::None,carrier) && view.P.x==11,
        "the first unmounted poll cannot flash the transition camera");
    carrier.position.x+=2;
    carrier.yaw=1.5707963f;
    check(handoff.Update(view,450,player,true,false,MountTransfer::Exit,carrier) && std::fabs(view.P.x-12)<.001f
        && std::fabs(view.P.y-21)<.001f && view.P.z==32 && view.F.x<-.99f,
        "a dismount tracks carrier motion independently of the animation");
    view.P={17,18,35};
    check(handoff.Update(view,550,player,true,false,MountTransfer::None,{})
        && std::fabs(view.P.x-12)<.001f && handoff.Cover()==0,
        "a large exit stays at the gun while the cut fades out");
    view.P={17,18,35};
    check(handoff.Update(view,578,player,true,false,MountTransfer::None,{})
        && handoff.Cover()>.45f && handoff.Cover()<.6f,"cover ramps before a long dismount");
    view.P={17,18,35};
    check(!handoff.Update(view,605,player,true,false,MountTransfer::None,{})
        && view.P.x==17 && handoff.Cover()==1,"native landing position takes over at full cover");
    view.P={99,98,97};
    check(!handoff.Update(view,610,{23,24},true,false,MountTransfer::Enter,{}) && view.P.x==99 && handoff.Cover()==0,
        "a replacement rig cannot inherit the held camera or cover");
    check(!handoff.Update(view,615,player,false,false,MountTransfer::Enter,{}),"menu and loading clear the held camera");

    view.P={10,20,37.06f};view.F={0,1,0};view.R={1,0,0};
    handoff.Update(view,620,player,true,true,MountTransfer::None,{});
    view.P.z=36.87f;
    check(handoff.Update(view,660,player,true,false,MountTransfer::Exit,{}) && view.P.z==37.06f,
        "the shipped exit camera cannot drop the viewer during detach");
    view.P={10.03f,20,36.913f};view.F=RotateMountYaw({0,1,0},.10f);
    check(!handoff.Update(view,805,player,true,false,MountTransfer::None,{}) && view.P.z==37.06f
        && view.P.x==10 && std::fabs(view.F.x)<.0001f,"detach completes without a vertical or yaw snap");
    view.P={10.13f,20,36.913f};view.F=RotateMountYaw({0,1,0},.10f);
    handoff.Update(view,880,player,true,false,MountTransfer::None,{});
    check(std::fabs(view.P.x-10.115f)<.001f && std::fabs(view.P.z-36.9865f)<.001f
        && std::fabs(view.F.x+std::sin(.05f))<.001f,"residual correction decays while real movement keeps passing through");
    view.P={10.13f,20,36.913f};view.F=RotateMountYaw({0,1,0},.10f);
    handoff.Update(view,955,player,true,false,MountTransfer::None,{});
    check(view.P.z==36.913f && std::fabs(view.F.x+std::sin(.10f))<.001f,"on-foot view takes over fully after the short ease");

    view.P={10,20,37.06f};view.F={0,1,0};view.R={1,0,0};
    handoff.Update(view,1000,player,true,false,MountTransfer::None,{});
    handoff.Update(view,1020,player,true,false,MountTransfer::Enter,{});
    view.P={10.12f,20.03f,37.06f};
    check(!handoff.Update(view,1070,player,true,true,MountTransfer::None,{})
        && view.P.x==10 && view.P.z==37.06f,"entry engages immediately without shifting the approach height");
    view.P={10.12f,20.03f,37.06f};
    handoff.Update(view,1160,player,true,true,MountTransfer::None,{});
    check(view.P.x==10.12f && view.P.z==37.06f,"entry settles quickly with no native camera sway");
}

static void testTurretTapEntry() {
    using namespace fc2vr::turret;
    for(bool holdThroughEntry:{false,true}) for(bool rightHand:{false,true}) {
        Grab grab;
        GrabInput input;
        input.enabled=input.valid=true;input.now=100;
        grab.Update(input);
        auto& squeeze=rightHand?input.right:input.left;
        squeeze=1;input.nativeGripUse=true;input.now=200;
        check(!grab.Update(input).use && grab.EnteringMount(),"single grip adopts the ordinary native entry edge");
        input.nativeGripUse=false;input.transitioning=true;input.now=400;
        if(!holdThroughEntry)squeeze=0;
        check(!grab.Update(input).use,"animation consumes no second Use edge");
        input.transitioning=false;input.mounted=true;input.now=1880;
        check(!grab.Update(input).use,"native gunner confirmation must not queue exit");
        input.now=2090;squeeze=0;
        check(!grab.Update(input).use,"release of entry grip must not queue exit");
        input.now=2590;
        check(!grab.Update(input).use,"an ungripped mounted gun stays mounted after the entry animation");
        squeeze=1;input.now+=10;
        check(!grab.Update(input).use,"one aiming grip must not queue exit");
        squeeze=0;input.now+=500;
        check(!grab.Update(input).use,"releasing one aiming grip must keep the seat");
        input.left=input.right=1;input.now+=10;
        check(!grab.Update(input).use && grab.MountedGrip(),"both handles arm a deliberate release");
        input.left=0;input.now+=125;
        check(!grab.Update(input).use,"releasing only one handle keeps the seat");
        input.right=0;input.now+=1;
        check(!grab.Update(input).use,"both released starts debounce");
        input.now+=81;
        check(grab.Update(input).use,"deliberate two-handle release requests native dismount");
        input.now+=200;
        check(!grab.Update(input).use,"native exit is requested once");
    }
    Grab grab;
    GrabInput input;
    input.enabled=input.valid=input.handsNear=true;input.target=7;input.now=100;
    grab.Update(input);
    input.left=input.right=1;input.now=200;
    check(grab.Update(input).use,"physical two-grip chord requests a single native entry");
    input.left=input.right=0;input.transitioning=true;input.now=400;
    check(!grab.Update(input).use,"two grips can be released during native entry");
    input.transitioning=false;input.mounted=true;input.now=1800;
    check(!grab.Update(input).use,"two grips released before native confirmation do not request exit");
    input.now=2200;
    check(!grab.Update(input).use,"entry gesture does not dismount a released mounted gun");
}

static void testShotgunPump() {
    using namespace fc2vr::weapons;
    PumpStroke stroke;
    PumpSample input;
    input.owner=1;input.enabled=input.allowed=input.leftTracked=input.rightTracked=true;
    input.source={1,1000,1,{1,1},0,true,true};
    auto sample=[&](float pull,bool grip=true) {
        input.nowMs=input.source.receivedMs+=11;
        ++input.source.sequence;input.current=input.source;
        input.pullbackMeters=pull;input.grip=grip;
        return stroke.Update(input);
    };
    fc2vr::shotgun::State chamber;
    chamber.Init(3);
    sample(0,false);
    for(int i=0;i<3;++i) {
        check(sample(.04f).fraction==0 && !sample(.08f).reachedRear && sample(.02f).fraction==0,
            "loaded Ithaca keeps its fore-end locked even with repeated support-hand movement");
        check(chamber.CanFire(3),"loaded Ithaca can fire at a bent-arm grip");
    }
    chamber.Shot(2);input.cycle=1;
    check(sample(0).captureReference,"held support hand captures its current position after the shot");
    check(!sample(.04f).reachedRear && sample(.08f).reachedRear && !chamber.CanFire(2),
        "first shot permits one rear stroke and still blocks firing");
    sample(.04f);
    check(!sample(.017f).completed && !chamber.CanFire(2),"a partial return keeps the chamber locked");
    const auto closed=sample(.01f);
    check(closed.completed && closed.returnedFront && closed.fraction==0,"closing the stroke locks the slide fully forward");
    chamber.PumpCompleted(2);
    check(chamber.CanFire(2) && !sample(.04f).reachedRear && !sample(.08f).completed,
        "full cycle chambers once and extra hand travel cannot reopen the action");
    chamber.Shot(0);input.cycle=2;
    sample(0);sample(.04f);sample(.08f);sample(.04f);check(sample(0).completed,"last shot still permits spent-case extraction");
    chamber.PumpCompleted(0);
    check(!chamber.CanFire(1) && chamber.NeedsChamber(1),"first shell after empty requires one chambering cycle");
    input.cycle=3;sample(0);sample(.04f);sample(.08f);sample(.04f);
    check(sample(0).completed,"one empty-reload pump completes at the new hold position");
    chamber.PumpCompleted(1);
    check(chamber.CanFire(1),"a single shell loaded from empty can now fire");
    using namespace fc2vr::special_reload;
    Cycle spas;
    check(spas.CanFire() && !spas.CanGrabAction(Kind::Spas,3,3,12),"loaded SPAS fore-end is already locked");
    spas.AwaitPump();
    check(!spas.CanFire() && spas.CanGrabAction(Kind::Spas,2,4,12),"SPAS enables its manual stroke after a shot");
}

static void testWheelRim() {
    using namespace fc2vr::wheel;
    Input input;
    input.allowed=input.headTracked=input.useRim=input.tracked[0]=input.tracked[1]=true;
    input.generation=1;input.handGeneration[0]=input.handGeneration[1]=1;
    input.fullLockDegrees=45;
    check(DriverRim({-.18f,1.1f,-.45f},{.18f,1.1f,-.45f},{1,0,0},{0,1,0},{0,0,-1},input.rim),
        "authored seated grip establishes the wheel rim");
    auto point=[&](float angle) {
        return Add(input.rim.center,Add(Scale(input.rim.right,std::cos(angle)*input.rim.radius),
            Scale(input.rim.up,std::sin(angle)*input.rim.radius)));
    };
    auto step=[&](Steering& wheel) {
        input.sequence++;input.seconds+=.012;
        return wheel.Update(input);
    };
    Steering wheel;
    input.hand[0]=point(2.6f);input.hand[1]=input.rim.center;
    check(!step(wheel).engaged,"released hands leave steering to the vehicle");
    input.squeeze[1]=1;
    check(!step(wheel).engaged,"the hub does not grab as part of the rim");
    input.hand[1]=point(1.2f);
    auto result=step(wheel);
    check(result.engaged && result.held[1] && !result.held[0]
        && std::fabs(result.contactOffset[1]-1.2f)<.001f && result.axis==0,
        "one right hand grips the upper rim without initial steering");
    input.hand[1]=point(1.08f);
    result=step(wheel);
    check(result.axis>.12f,"right-hand motion steers from the acquired angle");
    const float established=result.axis;
    input.squeeze[0]=1;
    result=step(wheel);
    check(result.held[0] && result.held[1] && result.axis==established
        && std::fabs(result.contactOffset[0])>.5f,"second hand grabs its own position without steering jump");
    input.tracked[1]=false;input.handGeneration[1]++;
    result=step(wheel);
    check(result.held[0] && !result.held[1] && result.axis==established,
        "one tracked hand keeps steering when the other loses tracking");
    input.hand[0]=point(2.50f);
    check(step(wheel).axis>established,"the remaining left grip turns the wheel");
    input.squeeze[0]=0;
    check(!step(wheel).engaged,"releasing the last grip immediately hands steering back");
    input.tracked[1]=true;input.squeeze[1]=0;
    for(int side=0;side<2;++side)for(int hour=0;hour<12;++hour) {
        wheel.Reset();
        const float phase=3.14159265f*hour/6;
        input.hand[side]=point(phase);
        check(!step(wheel).engaged,"rewinding the rim test starts with open hands");
        input.squeeze[side]=1;
        result=step(wheel);
        const float phaseOnRim=input.rim.nativePhase[side]+result.contactOffset[side];
        check(result.held[side] && std::fabs(std::remainder(phaseOnRim-phase,6.28318531f))<.001f,
            "both hands can acquire all twelve rim positions");
        input.squeeze[side]=0;
    }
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
        check(fc2vr::turret::HandleYaw(0,.10f,0,both,false)<-.18f,"rear handles right drives muzzle left");
        check(fc2vr::turret::HandleYaw(0,-.10f,0,both,false)>.18f,"rear handles left drives muzzle right");
    }
    for(bool both:{false,true}) {
        const auto yaw=[&](float wrist,float travel,bool rail){return fc2vr::turret::HandleYaw(wrist,travel,0,both,rail);};
        check(yaw(0,.10f,true)>.18f && yaw(0,-.10f,true)<-.18f,"rail follows lateral hand travel");
        check(yaw(.15f,0,true)==yaw(.15f,0,false),"rail keeps wrist pointing direction");
    }
    GunnerEyeHeight gunner;
    gunner.Observe(1,true,1.72f);
    gunner.Observe(1,false,.95f);
    MountSupport rail{{10,20,3},0,19,1,1,true,4.25f};
    view.P={11,20,3.9f};
    seat.Update(view,{},true,false,gunner.standing);
    seat.Update(view,rail,true,false,gunner.standing);
    check(std::fabs(view.P.z-5.97f)<.001f,"late rail uses its authored gunner floor and the standing eye");
    view.P.z=13;rail.position.z+=.4f;rail.gunnerFloorZ+=.4f;
    seat.Update(view,rail,true,false,gunner.standing);
    check(std::fabs(view.P.z-6.37f)<.001f,"rail follows carrier height without barrel pitch or double translation");
    seat.Update(view,{},false,true,gunner.standing);
    check(std::fabs(view.P.z-6.37f)<.001f,"paused rail preserves the last standing eye");
    auto roverRail=rail;roverRail.rigRoot=0x114917f3;
    check(roverRail.RoverRail() && !rail.RoverRail(),"Rover pitch correction is scoped to its rail carrier");
    const Vec3 bodyRoot{12,28,4.3f};
    auto shifted=roverRail;shifted.position.z+=.40f;shifted.gunnerFloorZ+=1.f;
    check(std::fabs(MountCarrierPoint(bodyRoot,roverRail,shifted).z-4.7f)<.001f,
        "the gunner body follows carrier movement without borrowing the eye-height rule");
    gunner.Observe(2,false,.95f);
    check(gunner.standing==1.67f,"cold gunner cannot inherit another character's height");
    testMountedSupportChanges();
    testShotgunPump();
    testTurretTapEntry();
    testTurretTransferView();
    testSupportGripNeutralAim();
    testFingerGestures();
    testWheelRim();
    testTurretAimAndFeedback();
    testMountedHeadTravelAndCollar();
    testPivotEntryHeight();
    testWeaponHipDirection();
    testMouse();
    std::puts("Controller compatibility checks passed.");
}
