// Hornet's Nest asks twice, first for the prompt and again on Use. Supply
// one tracked view per check. The script still owns availability and repair.
namespace barge_hatch {
using CheckFn=bool (__fastcall*)(uint8_t*,void*,void*);
using ViewFn=uint8_t* (__fastcall*)(void*,void*);
static CheckFn nativeCheck=nullptr;
static ViewFn nativeView=nullptr;

static bool Sample(uint8_t* trigger,void* arg,Look& sample) {
    if(!ready || !trigger || !arg || IsBadReadPtr(trigger,0x23) || !trigger[0x22]) return false;
    const auto* target=*reinterpret_cast<Handle**>(trigger+8);
    if(!target || IsBadReadPtr(target,sizeof *target) || RepairId(target)!=fc2vr::mission_hatch::Trigger ||
        IsBadReadPtr(target->ent+0x60,12) || IsBadReadPtr(arg,sizeof(Handle*))) return false;
    const auto* asker=*static_cast<Handle**>(arg);
    if(!asker || IsBadReadPtr(asker,sizeof *asker) || !asker->ent || asker->ent!=g_interactionPlayer ||
        asker->ent!=g_playerEntR || !g_interactionPawn || g_interactionPawn!=g_pawn ||
        !g_c.useFromHead || LoadingTransition() || freecam::BlocksGameplay() ||
        !controls::NormalControls() || controls::VehicleMode() || controls::MountedWeapon() ||
        controls::MenuControls() || controls::MapOpen() || controls::PhoneOut() || controls::CinematicControls()) return false;

    Lock();
    const auto& f=g_frame;
    const bool tracked=f.valid && f.headValid && f.headAuthority && !f.fittingHands && f.roomEpoch==g_roomLedger.Epoch();
    const auto stamp=f.source;
    const auto eye=f.game.Position(Read3(f.headO));
    const auto dir=f.game.Direction(Read3(f.headF));
    Unlock();
    if(!tracked || !xr::HeadCurrent(stamp)) return false;
    barge_hatch::watching.store(true);
    sample.pawn=g_interactionPawn;
    Put3(sample.eye,eye);
    float forward[3];
    Put3(forward,dir);
    return fc2vr::mission_hatch::LookAngles(sample.eye,forward,
        reinterpret_cast<const float*>(target->ent+0x60),sample.view.angles);
}

static bool __fastcall CheckHatch(uint8_t* trigger,void* edx,void* arg) {
    Look sample;
    auto* previous=current;
    current=Sample(trigger,arg,sample)?&sample:nullptr;
    const bool result=nativeCheck(trigger,edx,arg);
    current=previous;
    return result;
}

static uint8_t* __fastcall ReadView(void* pawn,void* edx) {
    if(current && current->pawn==pawn) return reinterpret_cast<uint8_t*>(&current->view);
    return nativeView(pawn,edx);
}

using LoadLua=int (__cdecl*)(void*,const char*,unsigned,const char*);
static LoadLua loadLua=nullptr;
static int __cdecl CompileGraph(void* vm,const char* source,unsigned size,const char* name) {
    if(!name || std::strcmp(name,"1518132424")) return loadLua(vm,source,size,name);
    std::string graph;
    const bool replace=source && VehicleRepairRequested() &&
        fc2vr::mission_hatch::ManualGraph({source,size},graph);
    const int rc=loadLua(vm,replace?graph.c_str():source,size,name);
    manualGraph.store(replace && rc==0);
    LOG("barge mission: manual repair path=%d",int(manualGraph.load()));
    return rc;
}

static bool Install(PatchFn patch) {
    if(!gameaddr::Verified()) return false;
    const bool gog=gameaddr::Detect()==gameaddr::GOG;
    const auto entry=g_base+(gog?0xba550:0xbb2e0);
    const auto getter=g_base+(gog?0x7d8c0:0x7e1c0);
    constexpr uint8_t prologue[]{0x55,0x8b,0xec,0x83,0xe4,0xf0,0x83,0xec,0x44};
    constexpr uint8_t origin[]{0x8d,0x4c,0x24,0x38,0x51,0x6a,0x03,0x8b,0xc8};
    constexpr uint8_t self[]{0x8b,0xc8};
    constexpr uint8_t pawn[]{0x8b,0x4c,0x24,0x14};
    constexpr uint8_t view[]{0xf6,0x40,0x04,0x04,0x74,0x05,0x83,0xc0,0x54,0xeb,0x03,0x83,
        0xc0,0x38,0x8b,0x08,0x8b,0x50,0x04,0x8b,0x40,0x08};
    const auto match=[entry](uintptr_t offset,const auto& bytes) {
        return !memcmp(reinterpret_cast<const void*>(entry+offset),bytes,sizeof bytes);
    };
    const auto calls=[entry](uintptr_t offset,uintptr_t expected) {
        auto* at=reinterpret_cast<const uint8_t*>(entry+offset);
        int32_t displacement;
        memcpy(&displacement,at+1,sizeof displacement);
        return at[0]==0xe8 && entry+offset+5+displacement==expected;
    };
    if(IsBadReadPtr(reinterpret_cast<const void*>(entry),0x21f+sizeof view) ||
        !match(0,prologue) || !match(0x1ce,origin) || !calls(0x1d7,getter+0x20) ||
        !match(0x1dc,self) || !calls(0x1de,A(0x1010D780)) ||
        !match(0x216,pawn) || !calls(0x21a,getter) || !match(0x21f,view)) return false;
    originReturn=entry+0x1e3;
    nativeView=reinterpret_cast<ViewFn>(getter);
    if(!patch(entry,prologue,sizeof prologue,reinterpret_cast<void*>(&CheckHatch),
              reinterpret_cast<void**>(&nativeCheck))) return false;
    ready=RedirectKnownCall(entry+0x21a,getter,reinterpret_cast<void*>(&ReadView),"mission hatch view");
    if(ready && VehicleRepairSupported()) {
        const auto compiler=g_base+(gog?0x2bea10:0x2c0990);
        constexpr uint8_t head[]{0x83,0xec,0x20,0x8b,0x44,0x24,0x30};
        if(!patch(compiler,head,sizeof head,reinterpret_cast<void*>(&CompileGraph),
                  reinterpret_cast<void**>(&loadLua))) LOG("barge mission: stock repair retained");
    }
    return ready;
}
}
