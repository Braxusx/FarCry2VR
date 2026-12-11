// The native swimmer reads only the desired velocity from this accessor call.
// Return a temporary wish vector there and leave both pawn states untouched.
static bool g_swimSupported=false;
static std::atomic<fc2vr::swimming::Mode> g_swimMode{fc2vr::swimming::Mode::Land};
static std::atomic<uint32_t> g_swimEpoch{0};
static std::atomic<uint64_t> g_swimShoreUntil{0};

static fc2vr::swimming::Mode NativeSwimMode(const uint8_t* pd) {
    using namespace fc2vr::swimming;
    if(!g_swimSupported || !pd || IsBadReadPtr(pd+0x128,3)) return Mode::Land;
    return NativeMode(pd[0x128],pd[0x129],pd[0x12a]);
}

static void PublishSwimMode(fc2vr::swimming::Mode mode) {
    using fc2vr::swimming::Mode;
    const auto old=g_swimMode.exchange(mode);
    if((old==Mode::Land)!=(mode==Mode::Land)) ++g_swimEpoch;
    if(old!=mode) LOG("swimming-229: native state %d -> %d",static_cast<int>(old),static_cast<int>(mode));
}

bool Swimming() {
    return !LoadingTransition() && g_swimMode.load()!=fc2vr::swimming::Mode::Land;
}

bool SwimmingOrShoreTransition() {
    return Swimming() || GetTickCount64()<g_swimShoreUntil.load();
}

using PawnStateGetter=uint8_t* (__fastcall*)(void*,void*);
static PawnStateGetter g_nativeSwimDesired=nullptr;
static uint8_t* __fastcall SwimDesiredState(void* pawn,void* edx) {
    using namespace fc2vr::swimming;
    uint8_t* native=g_nativeSwimDesired(pawn,edx);
    if(!native || !IsLocalPawn(pawn)) return native;
    const auto* pd=native-0x140;
    const auto mode=NativeSwimMode(pd);
    struct SwimInput {
        void* pawn=nullptr;
        uint32_t epoch=0;
        uint64_t generation=0,updateMs=0;
        Strokes strokes;
        float speed=0;
        Vec3 direction{};
    };
    static thread_local SwimInput state;
    xr::HandState hands[2];
    XrPosef head{};
    xr::InputStamp stamp;
    bool headValid=false;
    if(mode==Mode::Land || freecam::BlocksGameplay() || !g_csInit || LoadingTransition() || !controls::Active()
        || !controls::NormalControls() || controls::MenuControls() || controls::CinematicControls()
        || controls::VehicleMode()!=0 || controls::MountedWeapon()
        || !xr::InputSnapshot(hands,head,headValid,&stamp) || !headValid || !xr::HeadCurrent(stamp)) {
        state={};
        return native;
    }
    Frame frame;
    Lock();frame=g_frame;Unlock();
    if(!frame.valid || !frame.headAuthority || !xr::HeadCurrent(frame.source)
        || IsBadReadPtr(pd+0x90,0x1c) || IsBadReadPtr(pd+0x310,4)) {
        state={};
        return native;
    }
    const auto epoch=g_swimEpoch.load();
    if(state.pawn!=pawn || state.generation!=stamp.generation || state.epoch!=epoch) {
        state={};state.pawn=pawn;state.generation=stamp.generation;state.epoch=epoch;
    }
    const auto& q=head.orientation;
    const Vec3 gaze{-2*(q.x*q.z+q.w*q.y),2*(q.w*q.x-q.y*q.z),2*(q.x*q.x+q.y*q.y)-1};
    const Vec3 right{1-2*(q.y*q.y+q.z*q.z),2*(q.x*q.y+q.w*q.z),2*(q.x*q.z-q.w*q.y)};
    Hand tracked[2];
    for(int side=0;side<2;++side) {
        const auto& grip=hands[side].grip.position;
        tracked[side]={{grip.x,grip.y,grip.z},
            hands[side].poseAuthority && hands[side].gripEvidence.Tracked() && xr::InputCurrent(stamp,side),
            stamp.handGeneration[side]};
    }
    const Vec3 eyes{head.position.x,head.position.y,head.position.z};
    const bool surface=mode==Mode::Surface;
    const float stroke=g_c.motionSwimming ? state.strokes.Update(stamp.predictedTime,eyes,Heading(gaze,right),tracked,surface) : 0;
    const auto stick=hands[0].active ? hands[0].stick : XrVector2f{};
    const bool surfacePower=g_c.motionSwimming && surface && state.strokes.SurfacePower();
    const auto demand=Steer(gaze,right,stick.x,stick.y,stroke,surfacePower);
    const uint64_t now=GetTickCount64();
    const uint64_t elapsed=state.updateMs && now>=state.updateMs ? now-state.updateMs : 11;
    state.updateMs=now;
    if(elapsed>100) { state.speed=0;state.strokes={}; }
    float tuning[3];
    memcpy(tuning,pd+(surface?0x90:0x9c),sizeof tuning);
    if(demand.effort>0) state.direction=demand.direction;
    else if(state.speed<=0) return native;
    state.speed=ChangeSpeed(state.speed,demand.effort,tuning[0],tuning[1],tuning[2],float(std::min<uint64_t>(elapsed,50))*.001f);
    // The native velocity is world-space. Use the current pawn yaw for stick
    // turns and remove only the physical yaw already transported by build 228.
    float yaw;
    memcpy(&yaw,pd+0x310,sizeof yaw);
    if(!std::isfinite(yaw) || std::fabs(yaw)>7) return native;
    yaw+=fc2vr::body_yaw::Pi/2-AppliedBodyYaw();
    GameBasis basis;
    basis.F={std::cos(yaw),std::sin(yaw),0};basis.R={basis.F.y,-basis.F.x,0};
    const auto velocity=Scale(basis.Direction(frame.inputReference.Direction(state.direction)),state.speed);
    struct alignas(16) DesiredVelocity {
        uint8_t prefix[0xb0]{};
        float velocity[3]{};
    };
    static_assert(offsetof(DesiredVelocity,velocity)==0xb0);
    static thread_local DesiredVelocity wish;
    Put3(wish.velocity,velocity);
    static thread_local uint64_t lastLogged=0;
    if(g_c.bodyYawDiagnostics && state.speed>.1f && now-lastLogged>1000) {
        lastLogged=now;
        LOG("swimming-230: stroke=%.2f stick=%.2f surface=%d sustained=%d target=%.2f cap=%.2f speed=%.2f velocity=%.2f %.2f %.2f",
            stroke,std::hypot(stick.x,stick.y),surface,surfacePower,demand.effort*tuning[0],tuning[0],state.speed,velocity.x,velocity.y,velocity.z);
    }
    return reinterpret_cast<uint8_t*>(&wish);
}

static bool InstallSwimming() {
    if(!gameaddr::Verified()) return false;
    constexpr uint32_t site=0x006d3768;
    constexpr uint8_t expected[]={0xe8,0x43,0xa1,0x9a,0xff,0xf3,0x0f,0x10,0x80,0xb0,0,0,0,
        0x05,0xb0,0,0,0,0xf3,0x0f,0x11,0x44,0x24,0x1c,0xf3,0x0f,0x10,0x50,0x04,
        0xf3,0x0f,0x11,0x54,0x24,0x20,0xf3,0x0f,0x10,0x48,0x08};
    const auto address=gameaddr::LocalAddress(g_base,0x10000000+site);
    const auto getter=gameaddr::LocalAddress(g_base,0x1007d8b0);
    if(!address || !getter || !gameaddr::LocalMatch(g_base,site,expected,sizeof expected)) return false;
    auto* code=reinterpret_cast<uint8_t*>(address);
    int32_t displacement;
    memcpy(&displacement,code+1,sizeof displacement);
    if(address+5+displacement!=getter) return false;
    DWORD old;
    if(!VirtualProtect(code,5,PAGE_EXECUTE_READWRITE,&old)) return false;
    g_nativeSwimDesired=reinterpret_cast<PawnStateGetter>(getter);
    const auto next=uint32_t(reinterpret_cast<uintptr_t>(&SwimDesiredState)-(address+5));
    memcpy(code+1,&next,sizeof next);
    VirtualProtect(code,5,old,&old);
    FlushInstructionCache(GetCurrentProcess(),code,5);
    return true;
}
