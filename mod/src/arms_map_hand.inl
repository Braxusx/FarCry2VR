// The phone and paper map share an input. Read map-specific fields only from
// the installed edition's map strategy when its gadget belongs to this pawn.
static uint8_t* LocalGadget(uint8_t* strategy,uintptr_t type,const uint8_t* player,size_t size) {
    if(!type || !player || controls::LoadingControls() || !strategy
        || IsBadReadPtr(strategy,sizeof(uintptr_t)) || *reinterpret_cast<uintptr_t*>(strategy)!=type
        || IsBadReadPtr(strategy,size)) return nullptr;
    const auto gadget=*reinterpret_cast<uint8_t**>(strategy+0x38);
    if(!gadget || IsBadReadPtr(gadget+0x18,4)) return nullptr;
    const auto owner=*reinterpret_cast<uint8_t**>(gadget+0x18);
    if(!owner || IsBadReadPtr(owner+0xC,4) || *reinterpret_cast<uint8_t**>(owner+0xC)!=player) return nullptr;
    return gadget;
}
static uint8_t* LocalMapGadget(uint8_t* strategy,uintptr_t mapType,const uint8_t* player) {
    return LocalGadget(strategy,mapType,player,0x2DA);
}

// The map's native idle wrist is distinct from the saved empty-hand wrist.
// Keep the calibration private alongside other saved holds, never in a stock
// INI or a compiled game-animation table. An uncalibrated install retains the
// native map hold and learns once its draw animation has settled.
static bool MapLeftHold(Bone* bones,const M4& nativeRelative,bool capture,M4& result) {
    using namespace fc2vr::presentation;
    static Bone* owner=nullptr;
    static bool tried=false,have=false,wasMap=false;
    static Matrix held{};
    static SettledPose<1> settled;
    static double entered=0;
    const double now=QpcSec();
    if(owner!=bones) { owner=bones;tried=have=wasMap=false;settled={}; }
    if(!tried && g_ini[0]) {
        tried=true;char value[1024];
        GetPrivateProfileStringA("Holds","MapLeft","",value,sizeof value,g_ini);
        const char* p=value;unsigned count=0;
        while(*p && count<16) { char* end;const float v=strtof(p,&end);if(end==p) break;held[count++]=v;p=end;while(*p==' ' || *p==',') ++p; }
        have=count==16 && !*p && detail::Rigid(held);
        if(have) { held[12]=held[13]=held[14]=0;LOG("map-117: saved map wrist calibration loaded"); }
    }
    if(capture && !wasMap) entered=now;
    wasMap=capture;
    if(!have) {
        Matrix sample;memcpy(sample.data(),nativeRelative.m,64);sample[12]=sample[13]=sample[14]=0;
        std::array<Matrix,1> pose;
        if(settled.Update((uintptr_t)bones,now,capture && now-entered>=.6 && detail::Rigid(sample),{sample},pose)) {
            held=pose[0];have=true;
            char value[512];int offset=0;
            for(unsigned i=0;i<16;++i) offset+=snprintf(value+offset,sizeof value-offset,"%s%.6f",i?" ":"",held[i]);
            if(g_ini[0]) WritePrivateProfileStringA("Holds","MapLeft",value,g_ini);
            LOG("map-117: settled native map wrist calibration retained");
        }
    }
    if(have) memcpy(result.m,held.data(),64);
    return have;
}


// Preserve the native map arm shape in camera space. The solver still aims
// both chains at the current controllers and places the shoulders on the torso.
// Keep finger animation wrist-relative so this pass leaves the item grips alone.
static bool KeepMapArmPose(const uint8_t* skel,const Bone* bones,int count,const Frame& f,
                           const M4& camera,const M4& inverse,M4* world,M4* animated) {
    static struct {
        const uint8_t* skeleton=nullptr;
        const Bone* bones=nullptr;
        const void* pawn=nullptr;
        int count=0;
        uint64_t room=0;
        bool ready=false;
        M4 held[512];
        int digitWrist[512];
    } pose;
    if(!f.map || f.phone || f.fittingHands || controls::MonocularOut() || controls::VehicleMode()
        || controls::LoadingControls() || controls::MenuControls() || controls::CinematicControls()) {
        pose.ready=false;
        return false;
    }
    const int wrists[]={g_slot[20],g_slot[12]};
    if(!g_c.ik || !g_c.freeLeftHand || !f.leftValid) return false;
    for(const int wrist:wrists)
        if(wrist<0 || wrist>=count || !g_armMask[wrist])return false;
    if(!pose.ready || pose.skeleton!=skel || pose.bones!=bones || pose.pawn!=g_pawn
        || pose.count!=count || pose.room!=f.roomEpoch) {
        pose.ready=false;
        if(!controls::LocalMapControls())return false;
        for(int i=0;i<count;++i) {
            pose.digitWrist[i]=-1;
            if(g_armMask[i]) {
                for(int parent=bones[i].parent,hops=0;parent>=0 && parent<count && hops<64;
                    parent=bones[parent].parent,++hops) {
                    if(parent==wrists[0] || parent==wrists[1]) {
                        pose.digitWrist[i]=parent==wrists[0]?0:1;
                        break;
                    }
                }
                if(pose.digitWrist[i]<0)pose.held[i]=Mul(animated[i],inverse);
            } else if(g_follow[i]>=0)pose.held[i]=Mul(g_folAnim[i],inverse);
        }
        pose.skeleton=skel;pose.bones=bones;pose.pawn=g_pawn;pose.count=count;pose.room=f.roomEpoch;
        pose.ready=true;
        LOG("paper map: both arm chains use a fixed animation reference");
    }
    M4 wristDelta[2];
    for(int side=0;side<2;++side) {
        const int wrist=wrists[side];
        M4 from;
        if(!Inv(animated[wrist],from))return false;
        wristDelta[side]=Mul(from,Mul(pose.held[wrist],camera));
    }
    for(int i=0;i<count;++i) {
        if(g_armMask[i]) {
            const int side=pose.digitWrist[i];
            world[i]=animated[i]=side<0 ? Mul(pose.held[i],camera) : Mul(animated[i],wristDelta[side]);
        } else if(g_follow[i]>=0)g_folAnim[i]=Mul(pose.held[i],camera);
    }
    return true;
}

static bool TransitionLeftHold(Bone* bones,const M4& controller,bool eligible,bool map,M4& hand) {
    using namespace fc2vr::presentation;
    static HoldTransition transition;
    Matrix anchor,world,inverse,local,posed;
    memcpy(anchor.data(),controller.m,64);memcpy(world.data(),hand.m,64);
    if(!Inverse(anchor,inverse)) { transition={};return false; }
    local=Multiply(world,inverse);
    if(!transition.Update((uintptr_t)bones,QpcSec(),eligible,map,local,posed)) return false;
    const auto result=Multiply(posed,anchor);memcpy(hand.m,result.data(),64);return true;
}
