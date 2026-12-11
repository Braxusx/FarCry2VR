// Included after the native HUD root has been bound in main.cpp.
namespace damage_hud {
using fc2vr::damage::History;
static SRWLOCK lock=SRWLOCK_INIT;
static History hits{};
static std::atomic<uint64_t> newest{0};
static bool installed=false;
// HUD setup and health updates run on the native HUD owner.
static uint8_t* healthOwner=nullptr;
static float previousHealth=-1;
static void* original asm("fc2vr_damage_legacy") __attribute__((used))=nullptr;
static void* cleanup asm("fc2vr_damage_done") __attribute__((used))=nullptr;

static void Clear() {
    AcquireSRWLockExclusive(&lock);
    hits={};
    newest.store(0);
    ReleaseSRWLockExclusive(&lock);
}
static void ResetOwner() {
    Clear();
    healthOwner=nullptr;
    previousHealth=-1;
}
static void Hit(V3 direction) {
    AcquireSRWLockExclusive(&lock);
    const auto now=GetTickCount64();
    hits.From(direction,now);
    newest.store(now);
    ReleaseSRWLockExclusive(&lock);
}
static int __cdecl Receive(uint8_t*,float,float,float) asm("fc2vr_damage_receive");
__attribute__((used,force_align_arg_pointer)) static int __cdecl Receive(uint8_t* hud,float x,float y,float z) {
    if(hud!=g_hudObj || !g_cfg.enable || !controls::Active()) return 0;
    if(g_cfg.hideHurt || g_cleanHud) return 1;
    if(!g_cfg.hideStatusHud) return 0;
    if(!controls::MenuControls() && !controls::LoadingControls()) {
        // The HUD just compared the damage source against its own player.
        auto* owner=*reinterpret_cast<uint8_t**>(hud+0x80);
        auto* player=owner?*reinterpret_cast<uint8_t**>(owner+8):nullptr;
        auto* entity=player?*reinterpret_cast<uint8_t**>(player+12):nullptr;
        V3 direction{};
        if(entity) {
            V3 position;memcpy(&position,entity+0x60,sizeof position);
            direction=V3{x,y,z}-position;
        }
        Hit(direction);
        DLOG("HUD: received damage source %.2f %.2f %.2f, bearing %.2f %.2f",x,y,z,direction.x,direction.y);
    }
    return 1;
}
// This presentation branch runs after retail resolves the source (XMM0..2)
// and before either HUD movie starts. Its normal tail releases the source
// handle. Both outgoing paths overwrite EAX, ECX, EDX and arithmetic flags.
__attribute__((naked,noinline)) static void OnResolvedSource() {
    __asm__("subl $12,%esp\n\t"
            "movss %xmm0,(%esp)\n\tmovss %xmm1,4(%esp)\n\tmovss %xmm2,8(%esp)\n\t"
            "pushl %ebx\n\tcall fc2vr_damage_receive\n\taddl $4,%esp\n\t"
            "movss (%esp),%xmm0\n\tmovss 4(%esp),%xmm1\n\tmovss 8(%esp),%xmm2\n\t"
            "addl $12,%esp\n\ttest %eax,%eax\n\tjz 1f\n\tjmp *fc2vr_damage_done\n\t"
            "1: jmp *fc2vr_damage_legacy");
}
static bool Install() {
    if(!gameaddr::Verified()) return false;
    const bool gog=gameaddr::Detect()==gameaddr::GOG;
    const auto site=g_base+(gog?0x7fc230:0x808fb0);
    const auto end=g_base+(gog?0x7fc2c4:0x809044);
    const uint8_t refRelease[]={0x83,0x45,0x08,0xff};
    const uint8_t selectSlot[]={0x33,0xff,0x8d,0x83,0x20,0x02,0x00,0x00};
    if(memcmp(reinterpret_cast<void*>(end),refRelease,sizeof refRelease)) return false;
    cleanup=reinterpret_cast<void*>(end);
    installed=PatchJmpN(site,selectSlot,sizeof selectSlot,reinterpret_cast<void*>(&OnResolvedSource),&original);
    return installed;
}

// Called immediately after the native health update, with its live owner.
static void ObserveHealth(uint8_t* hud,bool active) {
    const float hp=*reinterpret_cast<const float*>(hud+0x288);
    if(installed && active && std::isfinite(hp) && hp>=0) {
        if(healthOwner==hud && hp+.5f<previousHealth) {
            Hit({});
            DLOG("HUD: took damage, health %.1f to %.1f",previousHealth,hp);
        }
        healthOwner=hud;
        previousHealth=hp;
    } else {
        healthOwner=nullptr;
        previousHealth=-1;
    }
}
static void Prepare(const PoseFrame& pose,const xr::FrameViews& fv,bool gameplay) {
    const bool active=installed && gameplay && g_cfg.enable && g_cfg.hideStatusHud && !g_cfg.hideHurt && !g_cleanHud
        && controls::Active() && !controls::MenuControls() && !controls::LoadingControls() && g_hudObj;
    if(!active) {
        if(newest.load()) Clear();
        xr::SetDamageFeedback({},{0,0,0,1});
        return;
    }
    const auto now=GetTickCount64(),latest=newest.load();
    if(!latest || now-latest>=fc2vr::damage::DurationMs) {
        xr::SetDamageFeedback({},{0,0,0,1});
        return;
    }
    const auto& left=fv.views[0].pose.orientation;
    const auto& right=fv.views[1].pose.orientation;
    const float sign=left.x*right.x+left.y*right.y+left.z*right.z+left.w*right.w<0?-1.f:1.f;
    XrQuaternionf head{left.x+sign*right.x,left.y+sign*right.y,left.z+sign*right.z,left.w+sign*right.w};
    const float length=std::sqrt(head.x*head.x+head.y*head.y+head.z*head.z+head.w*head.w);
    if(!(length>.001f)) {xr::SetDamageFeedback({},{0,0,0,1});return;}
    head.x/=length;head.y/=length;head.z/=length;head.w/=length;
    const V3 f=pose.WorldDirection(QRot(head,{0,0,-1})),r=pose.WorldDirection(QRot(head,{1,0,0}));
    AcquireSRWLockShared(&lock);
    const auto view=hits.View(now,f,r);
    ReleaseSRWLockShared(&lock);
    if(g_diagLog) {
        static uint64_t reported=0;
        if(reported!=latest && view.confirmation>0) {
            const auto strongest=std::max_element(view.bearings.begin(),view.bearings.end(),[](const auto& a,const auto& b){return a.life<b.life;});
            DLOG("HUD: headset damage opacity %.2f, right %.2f forward %.2f life %.2f",view.confirmation,strongest->right,strongest->forward,strongest->life);
            reported=latest;
        }
    }
    xr::SetDamageFeedback(view,head);
}
}
