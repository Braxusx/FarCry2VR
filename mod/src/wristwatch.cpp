#include "wristwatch.h"
#include "common/handedness.h"
#include "controls.h"
#include "log.h"
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>

namespace wristwatch {
namespace {
using namespace fc2vr::tracking;
using fc2vr::authority::Fresh;
constexpr float Circle=6.283185307f, Day=86400.f, HalfDay=43200.f;
constexpr unsigned ScaleOffset=0x25c;
constexpr unsigned TimeOffset=0x260;
using SetScale=void (__fastcall*)(uint8_t*,void*,float);
using UpdateClock=void (__fastcall*)(uint8_t*,void*);
using TickSeconds=float (__fastcall*)(void*);
SetScale setScale{};
UpdateClock updateClock{};
TickSeconds tickSeconds{};
void* const* timerSlot{};
std::atomic<bool> enabled{}, ownsGrip{}, onTop{};
std::atomic<uint64_t> lastDraw{};
SRWLOCK mutex=SRWLOCK_INIT;
struct Lock {
    Lock(){AcquireSRWLockExclusive(&mutex);}
    ~Lock(){ReleaseSRWLockExclusive(&mutex);}
};
Mount mount;
Stamp gripSource;
uintptr_t gripOwner{};
bool armed{}, usingY{};
float previousAngle{}, travel{}, preview{}, pending{}, remaining{}, elapsed{}, clock{};
float staged{};
uintptr_t stagedOwner{};
bool aDown=true,consumeA{};
std::atomic<uint64_t> dialUntil{};
void* const* soundSlot{};
bool turning{};
// CGadgetUseWatchStrategy clockwise start/stop, read from Equipped.Watch.
// Dispatch only on the native update thread, outside the tracking lock.
void DialAudio(bool active) {
    if(!soundSlot || active==turning)return;
    void* system=*soundSlot;
    if(!system){turning=false;return;}
    using Play=uint32_t(__fastcall*)(void*,void*,uint32_t,int,int,float);
    auto table=*static_cast<void***>(system);
    if(!table || !table[0x9c/4])return;
    auto play=reinterpret_cast<Play>(table[0x9c/4]);
    play(system,nullptr,active?0x004e8202u:0x004e1e17u,8,0,0.f);
    turning=active;
}
uint8_t* clockOwner{};

float Dot(Vec3 a,Vec3 b){return a.x*b.x+a.y*b.y+a.z*b.z;}
Vec3 Minus(Vec3 a,Vec3 b){return {a.x-b.x,a.y-b.y,a.z-b.z};}
bool FreshMount(const Stamp& current,uintptr_t owner) {
    const int left=fc2vr::handedness::PhysicalSide(0);
    return owner && mount.owner==owner && Fresh(mount.source,current,GetTickCount64(),left)
        && mount.source.publicationGaps==current.publicationGaps;
}
float ReadField(const uint8_t* manager,unsigned offset) {
    float value=0;
    std::memcpy(&value,manager+offset,sizeof value);
    return value;
}
void CancelLocked() {
    staged=0;stagedOwner=0;aDown=true;dialUntil=0;
    armed=false;
    gripOwner=0;
    travel=preview=0.f;
    pending=remaining=0.f;
}
struct ClockStep {float before{},scale{},clock{};bool active{};};
ClockStep BeginClock(uint8_t* manager,float delta,bool gameplay);
void EndClock(uint8_t* manager,const ClockStep& step);
void __fastcall Update(uint8_t* manager,void* edx) {
    if(!Enabled()) {DialAudio(false);updateClock(manager,edx);return;}
    auto* timer=*timerSlot;
    const float seconds=timer?tickSeconds(timer):0.f;
    const bool gameplay=controls::Active() && controls::NormalControls() && !controls::WatchActive()
        && !controls::MenuControls() && !controls::LoadingControls() && !controls::CinematicControls();
    const auto step=BeginClock(manager,seconds,gameplay);
    DialAudio(gameplay && GetTickCount64()<dialUntil.load());
    updateClock(manager,edx);
    EndClock(manager,step);
}
}

bool Install(uintptr_t dunia,bool gog,Patch patch) {
    // CDynamicEnvironmentManager::SetTimeScale, from the SDK watch's clock adapter.
    const auto* code=reinterpret_cast<const uint8_t*>(dunia+(gog?0x1160f0:0x116df0));
    const uint8_t head[]{0xf3,0x0f,0x10,0x44,0x24,0x04,0x0f,0x2f,0x05};
    const uint8_t tail[]{0x72,0x08,0xf3,0x0f,0x11,0x81,0x5c,0x02,0x00,0x00,0xc2,0x04,0x00};
    const auto site=dunia+(gog?0x120bb0:0x121870);
    const uint8_t entry[]{0x55,0x8b,0xec,0x83,0xe4,0xf0};
    if(!std::memcmp(code,head,sizeof head) && !std::memcmp(code+13,tail,sizeof tail)) {
        const auto* body=reinterpret_cast<const uint8_t*>(site);
        // The manager reads the game timer before multiplying its step by the clock scale.
        const uint8_t clockRead[]{0xd9,0x54,0x24,0x14,0xd9,0x86,0x5c,0x02,0x00,0x00};
        for(unsigned i=16;i<0x80;++i) {
            if(body[i]!=0x8b || body[i+1]!=0x0d || body[i+6]!=0xe8 ||
               std::memcmp(body+i+11,clockRead,sizeof clockRead)) continue;
            int32_t call{};
            std::memcpy(&call,body+i+7,sizeof call);
            const auto* getter=body+i+11+call;
            const uint8_t timerRead[]{0x51,0x80,0x79,0x48,0x00,0xf2,0x0f,0x10,0x41,0x38};
            if(std::memcmp(getter,timerRead,sizeof timerRead))break;
            std::memcpy(&timerSlot,body+i+2,sizeof timerSlot);
            tickSeconds=reinterpret_cast<TickSeconds>(const_cast<uint8_t*>(getter));
            setScale=reinterpret_cast<SetScale>(const_cast<uint8_t*>(code));
            patch(site,entry,sizeof entry,reinterpret_cast<void*>(&Update),reinterpret_cast<void**>(&updateClock));
            break;
        }
    }
    const auto* getter=reinterpret_cast<const uint8_t*>(dunia+(gog?0x6139e0:0x6215b0));
    uintptr_t slot{};
    std::memcpy(&slot,getter+1,sizeof(uint32_t));
    if(getter[0]==0xa1 && getter[5]==0xc3 && slot==dunia+(gog?0x15982e4:0x1648f04))
        soundSlot=reinterpret_cast<void* const*>(slot);
    LOG("wristwatch: native clock %s dial audio=%d",Ready()?"ready":"unavailable",soundSlot!=nullptr);
    return Ready();
}
bool Ready(){return updateClock!=nullptr;}
bool Enabled(){return Ready() && enabled.load();}
bool OnTop(){return onTop.load();}
void SetOnTop(bool top) {
    Lock lock;
    if(onTop.exchange(top)!=top) {
        mount={};
        lastDraw=0;
        CancelLocked();
        ownsGrip=false;
    }
    LOG("wristwatch: position=%s",top?"top":"bottom");
}
void SetEnabled(bool value) {
    enabled=value;
    if(!value) {lastDraw=0;CancelInput();}
}
void Publish(const Mount& sample) {
    Lock lock;
    mount=sample;
}
bool Read(const Stamp& stamp,uintptr_t owner,Display& out) {
    if(!Enabled()) return false;
    Lock lock;
    if(!FreshMount(stamp,owner))return false;
    // Keep the hands on live time. The ring marks the destination while
    // setting a wait and stays there as the hands catch up.
    const float wait=remaining>0?remaining:std::min(HalfDay,staged+preview);
    const float target=std::fmod(clock+wait,HalfDay)/HalfDay*Circle;
    out={mount,clock,(gripOwner || wait>0)?target:0.f,gripOwner!=0};
    return true;
}
bool OwnsGrip(){return ownsGrip.load();}
void MarkDrawn(){lastDraw=GetTickCount64();}
void CancelInput() {
    Lock lock;
    CancelLocked();
}

bool Confirm(const Stamp& stamp,bool down,bool eligible) {
    Lock lock;
    const bool press=down && !aDown;
    aDown=down;
    if(!down){consumeA=false;return false;}
    if(consumeA)return true;
    if(!press || !Enabled() || !eligible || !mount.freeRight || !FreshMount(stamp,mount.owner))return false;
    if(gripOwner)return consumeA=true; // require release and a fresh press
    if(!staged || stagedOwner!=mount.owner || pending || remaining)return false;
    const auto drawn=lastDraw.load(),now=GetTickCount64();
    if(!drawn || now<drawn || now-drawn>250)return false;
    pending=staged;
    LOG("wristwatch: A confirmed %.1f minutes",pending/60);
    consumeA=true;
    return true;
}

bool Capture(const Stamp& stamp,bool eligible,bool rightTracked,bool leftTracked,
    float grip,float trigger,Vec3 point,Vec3 x,Vec3 y) {
    Lock lock;
    const bool neutral=rightTracked && grip<=.24f;
    const bool held=ownsGrip.load();
    const auto drawn=lastDraw.load();
    const auto now=GetTickCount64();
    const auto fromWatch=Minus(point,mount.center);
    const auto fingers=Minus(mount.pinch,mount.center);
    const float range=std::sqrt(Dot(fromWatch,fromWatch));
    const float gap=mount.hasPinch?std::sqrt(Dot(fingers,fingers)):-1.f;
    const int rightRole=fc2vr::handedness::PhysicalSide(1);
    const bool contact=mount.hasPinch && Fresh(mount.source,stamp,now,rightRole)
        && gap<(held?.105f:.060f) && Dot(fingers,mount.normal)>-.022f;
    const bool withinReach=(contact && range<(held?.19f:.16f)) ||
        (range<(held?.125f:.070f) && Dot(fromWatch,mount.normal)>-.025f);
    const bool fresh=FreshMount(stamp,mount.owner);
    if(staged && (!eligible || (fresh && (mount.owner!=stagedOwner || !mount.freeRight)))) {
        staged=0;stagedOwner=0;pending=0;
    }
    const bool visible=drawn && now>=drawn && now-drawn<=150;
    const bool available=Enabled() && eligible && rightTracked && leftTracked && !remaining && !pending;
    const bool valid=available && mount.freeRight && fresh && visible && withinReach && trigger<.5f;
    if(held && !gripOwner) {
        if(neutral) {ownsGrip=false;armed=valid;}
        return !neutral;
    }
    if(gripOwner) {
        const bool context=valid && gripOwner==mount.owner
            && Fresh(gripSource,stamp,now,0) && Fresh(gripSource,stamp,now,1)
            && gripSource.publicationGaps==stamp.publicationGaps;
        if(!context || neutral) {
            if(context && neutral && preview>0) {
                staged=std::min(HalfDay,staged+preview);
                stagedOwner=mount.owner;
            }
            gripOwner=0;
            preview=0;
            if(!context)dialUntil=0;
            armed=neutral && valid;
            if(neutral) ownsGrip=false;
            return !neutral;
        }
        gripSource=stamp;
    } else {
        // Claim the same rising edge as world grabs. Never latch a grip
        // already held while approaching the dial.
        const bool pressed=armed && grip>=.35f;
        const bool start=pressed && valid;
        if(neutral) armed=Enabled() && leftTracked;
        else if(!rightTracked || !leftTracked || grip>=.35f) armed=false;
        if(!start)return false;
        usingY=std::fabs(Dot(y,mount.normal))<std::fabs(Dot(x,mount.normal));
        gripSource=stamp;
        gripOwner=mount.owner;
        ownsGrip=true;
        travel=preview=0;
        const Vec3 axis=usingY?y:x;
        previousAngle=std::atan2(Dot(axis,mount.right),Dot(axis,mount.up));
        return true;
    }
    const Vec3 axis=usingY?y:x;
    const float right=Dot(axis,mount.right), up=Dot(axis,mount.up);
    if(right*right+up*up<.12f) return true;
    const float angle=std::atan2(right,up);
    const float change=std::remainder(angle-previousAngle,Circle);
    previousAngle=angle;
    if(std::fabs(change)<.7f) {
        // Counterclockwise movement can take up slack but cannot set the clock back.
        travel=std::clamp(travel+change,-.10f,Circle);
        const float before=preview;
        preview=std::min(HalfDay-staged,std::max(preview,std::floor(travel/Circle*(HalfDay/300.f))*300.f));
        if(preview>before) dialUntil=now+115;
    }
    return true;
}

namespace {
ClockStep BeginClock(uint8_t* manager,float delta,bool gameplay) {
    if(!Enabled())return {};
    Lock lock;
    const float now=ReadField(manager,TimeOffset);
    if(std::isfinite(now) && now>=0.f && now<Day+.5f) {
        // Keep the selected hour fixed as normal game time passes between grips.
        if(staged>0 && !pending) {
            float passed=now-clock;
            if(passed<0)passed+=Day;
            staged=std::max(0.f,staged-passed);
        }
        clock=now;
    }
    else {CancelLocked();return {};}
    if(clockOwner!=manager) {
        clockOwner=manager;
        CancelLocked();
        return {};
    }
    if(!gameplay || !std::isfinite(delta) || delta<=0.f || delta>.25f
        || manager[0x30] || manager[0x3c4]) {
        CancelLocked();
        return {};
    }
    if(pending>0) {
        remaining=pending;
        pending=staged=preview=elapsed=0;
        stagedOwner=0;
    }
    if(remaining<=0)return {};
    const float old=ReadField(manager,ScaleOffset);
    if(!std::isfinite(old) || old<.01f || old>120.f || elapsed>=20.f) {
        remaining=0;
        return {};
    }
    elapsed+=delta;
    const float rate=std::max(old,std::min(4800.f,remaining/delta));
    setScale(manager,nullptr,rate);
    return {old,rate,now,true};
}
void EndClock(uint8_t* manager,const ClockStep& step) {
    if(!step.active)return;
    if(ReadField(manager,ScaleOffset)==step.scale)setScale(manager,nullptr,step.before);
    Lock lock;
    const float now=ReadField(manager,TimeOffset);
    if(!std::isfinite(now) || now<0.f || now>=Day+.5f) {remaining=0;return;}
    clock=now;
    float passed=now-step.clock;
    if(passed<0)passed+=Day;
    remaining=passed<=remaining+1200.f?std::max(0.f,remaining-passed):0.f;
    if(remaining<1.f) {
        remaining=0;
        LOG("wristwatch: fast forward ended gameSeconds=%.1f elapsed=%.2f",clock,elapsed);
    }
}
}
}
