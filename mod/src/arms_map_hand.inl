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
