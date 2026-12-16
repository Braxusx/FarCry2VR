#include "vehicle_player.h"
#include "gameaddr.h"
#include "log.h"
#include <atomic>
#include <cstring>
#include <tuple>

namespace vehicle_player {
namespace {
static_assert(sizeof(void*)==4);
struct Layout {
    uintptr_t worldSlot,wrapperVtable,implVtable,seatHead,baseLink,wrapperLink,implLink;
    uintptr_t wrapperOwner,entityHandle,worldGetter,worldLoad;
};
constexpr Layout Gog{0x1555da0,0xddd6c0,0xddf088,0xd70b0,0x48529d,0x485901,0x49ea78,
    0x486534,0x4dc0cf,0x2a0a70,0x721e2c};
constexpr Layout Steam{0x16066a0,0xe659b0,0xe67390,0xd80a0,0x492e4d,0x4934f1,0x4ac668,
    0x4940a4,0x4e98df,0x2a28c0,0x72f2cc};
const Layout* layout=nullptr;
constexpr uint64_t FreshMs=250;
uintptr_t base=0;
size_t imageSize=0;
std::atomic<bool> ready{false};
std::atomic<bool> tracking{false};
std::atomic<uint64_t> generation{0};
std::atomic<uintptr_t> publishedHavok{0};
SRWLOCK lock=SRWLOCK_INIT;
struct State {
    Candidate owner{};
    uintptr_t pawnHandle=0,pawnEntity=0,vehicleHandle=0,data=0,seats=0,seat=0,wrapper=0,world=0;
    uint64_t pawnId=0,vehicleId=0;
    uint32_t seatCount=0;
    unsigned worldNumber=0;
};
struct Lease {State state{};uint64_t stamp=0,serial=0;bool valid=false;} lease;

bool Read(uintptr_t at,void* out,size_t size) {
    SIZE_T got=0;
    return at && size && at<=UINTPTR_MAX-size
        && ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<const void*>(at),out,size,&got) && got==size;
}
template<class T> bool Read(uintptr_t at,T& out){return Read(at,&out,sizeof out);}
bool Pointer(uintptr_t p){return p && !(p&3) && p<UINTPTR_MAX-0x200;}
bool EqPtr(uintptr_t at,uintptr_t expected){uintptr_t actual=0;return Read(at,actual) && actual==expected;}
template<size_t N> bool Match(uintptr_t rva,const uint8_t(&bytes)[N]) {
    uint8_t actual[N];return rva<imageSize && N<=imageSize-rva && Read(base+rva,actual,N) && !std::memcmp(actual,bytes,N);
}
bool Identity(uintptr_t object,uintptr_t& handle,uintptr_t& entity,uint64_t& id) {
    struct HandleData {uint64_t id;uint32_t refs;uintptr_t entity;} h{};
    uint64_t entityId=0;
    return Pointer(object) && Read(object+8,handle) && Pointer(handle) && Read(handle,h)
        && h.id && h.id!=UINT64_MAX && h.refs && Pointer(h.entity)
        && Read(h.entity+8,entityId) && entityId==h.id && EqPtr(h.entity+0x2c,handle)
        && (entity=h.entity,id=h.id,true);
}
bool World(uintptr_t& world,unsigned& number) {
    uint8_t field[28]{},again[28]{};
    if(!Read(base+layout->worldSlot,world) || !Pointer(world) || !Read(world+0xc4,field,sizeof field))return false;
    uint32_t length=0,capacity=0;std::memcpy(&length,field+20,4);std::memcpy(&capacity,field+24,4);
    if(length!=6 || capacity<length || capacity>0x100000)return false;
    uintptr_t chars=world+0xc8;if(capacity>=16)std::memcpy(&chars,field+4,4);
    char name[7]{};
    if(!Read(chars,name,sizeof name) || !Read(world+0xc4,again,sizeof again) || std::memcmp(field,again,sizeof field)
        || !EqPtr(base+layout->worldSlot,world))return false;
    number=!std::memcmp(name,"world1",7)?1:!std::memcmp(name,"world2",7)?2:0;return number!=0;
}
bool DriverSeat(const State& s) {
    uint32_t kind=0,status=0;uint64_t occupant=0;
    return Read(s.seat+0x10,kind) && kind==1 && Read(s.seat+0x28,occupant) && occupant==s.pawnId
        && Read(s.seat+0x30,status) && status==4;
}
bool Inspect(const Candidate& c,State& out) {
    if(!ready.load(std::memory_order_acquire) || !Pointer(c.pawn) || !Pointer(c.vehicle)
        || !Pointer(c.entity) || !Pointer(c.impl) || !Pointer(c.havok))return false;
    State s{};s.owner=c;
    uintptr_t vehicleEntity=0;int vehicleType=0;
    if(!World(s.world,s.worldNumber) || !Identity(c.pawn,s.pawnHandle,s.pawnEntity,s.pawnId)
        || !Identity(c.vehicle,s.vehicleHandle,vehicleEntity,s.vehicleId) || vehicleEntity!=c.entity
        || s.pawnId==s.vehicleId || !Read(c.vehicle+0x14,vehicleType) || vehicleType==1
        || !Read(c.vehicle+0x10,s.data) || !Pointer(s.data)
        || !Read(s.data+0xc,s.seats) || !Pointer(s.seats) || !Read(s.data+0x10,s.seatCount)
        || !s.seatCount || s.seatCount>32 || s.seats>UINTPTR_MAX-s.seatCount*0x50u)return false;
    // Match the stock first driver-role seat search. Requiring status4 adds the
    // native getter's fully-occupied test, excluding entry/exit animations.
    for(uint32_t i=0;i<s.seatCount;++i) {
        const uintptr_t seat=s.seats+i*0x50;uint32_t kind=0;
        if(!Read(seat+0x10,kind))return false;
        if(kind==1){s.seat=seat;break;}
    }
    uintptr_t wrapperHandle=0,wrapperEntity=0;uint64_t wrapperId=0;
    if(!s.seat || !DriverSeat(s) || !EqPtr(c.impl,base+layout->implVtable)
        || !Read(c.impl+0x180,s.wrapper) || !Pointer(s.wrapper)
        || !Identity(s.wrapper,wrapperHandle,wrapperEntity,wrapperId)
        || wrapperHandle!=s.vehicleHandle || wrapperEntity!=c.entity || wrapperId!=s.vehicleId
        || !EqPtr(s.wrapper,base+layout->wrapperVtable) || !EqPtr(s.wrapper+0x54,c.impl)
        || !EqPtr(s.wrapper+0x5c,c.impl) || !EqPtr(c.impl+0x184,c.havok)
        || !EqPtr(c.havok+0xd4,c.impl))return false;
    // Re-read ownership anchors after the graph walk so a normal seat/world
    // transition observed halfway through cannot publish a mixed snapshot.
    if(!DriverSeat(s) || !EqPtr(c.pawn+8,s.pawnHandle) || !EqPtr(c.vehicle+8,s.vehicleHandle)
        || !EqPtr(c.vehicle+0x10,s.data) || !EqPtr(s.data+0xc,s.seats)
        || !EqPtr(base+layout->worldSlot,s.world))return false;
    out=s;return true;
}
bool Same(const State& a,const State& b) {
    return std::tie(a.owner.pawn,a.owner.vehicle,a.owner.entity,a.owner.impl,a.owner.havok,
        a.pawnHandle,a.pawnEntity,a.vehicleHandle,a.data,a.seats,a.seat,a.wrapper,a.world,a.pawnId,a.vehicleId,a.seatCount,a.worldNumber)
        ==std::tie(b.owner.pawn,b.owner.vehicle,b.owner.entity,b.owner.impl,b.owner.havok,
        b.pawnHandle,b.pawnEntity,b.vehicleHandle,b.data,b.seats,b.seat,b.wrapper,b.world,b.pawnId,b.vehicleId,b.seatCount,b.worldNumber);
}
bool Snapshot(Lease& sample,MatchDiagnostic* diagnostic=nullptr) {
    AcquireSRWLockShared(&lock);sample=lease;ReleaseSRWLockShared(&lock);
    const uint64_t now=GetTickCount64();
    if(diagnostic){diagnostic->leasedVehicleId=sample.state.vehicleId;
        diagnostic->leaseAgeMs=sample.valid?(now>=sample.stamp?now-sample.stamp:UINT64_MAX):0;
        diagnostic->reason=MatchReason::NoLease;}
    if(!sample.valid)return false;
    if(now<sample.stamp || now-sample.stamp>FreshMs){if(diagnostic)diagnostic->reason=MatchReason::StaleLease;return false;}
    return true;
}
bool Validate(const Lease& sample,MatchDiagnostic* diagnostic=nullptr) {
    State live{};
    if(Inspect(sample.state.owner,live) && Same(sample.state,live))return true;
    if(diagnostic)diagnostic->reason=DriverSeat(sample.state)?MatchReason::OwnerGraph:MatchReason::DriverSeat;
    return false;
}
bool StillCurrent(const Lease& sample,MatchDiagnostic* diagnostic=nullptr) {
    AcquireSRWLockShared(&lock);
    const uint64_t now=GetTickCount64();
    const bool unchanged=lease.valid && lease.serial==sample.serial && now>=lease.stamp && now-lease.stamp<=FreshMs;
    ReleaseSRWLockShared(&lock);
    if(diagnostic)diagnostic->reason=unchanged?MatchReason::Matched:MatchReason::ContextChanged;
    return unchanged;
}
}

bool Initialize(HMODULE module) {
    AcquireSRWLockExclusive(&lock);
    if(ready.load(std::memory_order_acquire)) {const bool same=base==reinterpret_cast<uintptr_t>(module);ReleaseSRWLockExclusive(&lock);return same;}
    base=reinterpret_cast<uintptr_t>(module);imageSize=0;
    IMAGE_DOS_HEADER dos{};IMAGE_NT_HEADERS32 nt{};
    const bool header=base && Read(base,dos) && dos.e_magic==IMAGE_DOS_SIGNATURE && dos.e_lfanew>0 && dos.e_lfanew<0x10000
        && Read(base+uintptr_t(dos.e_lfanew),nt) && nt.Signature==IMAGE_NT_SIGNATURE
        && nt.FileHeader.Machine==IMAGE_FILE_MACHINE_I386 && nt.OptionalHeader.Magic==IMAGE_NT_OPTIONAL_HDR32_MAGIC;
    const int build=header && gameaddr::Verified()?gameaddr::Detect():gameaddr::Unknown;
    layout=nullptr;
    if(build==gameaddr::GOG && nt.FileHeader.TimeDateStamp==0x49fb4bf6 && nt.OptionalHeader.SizeOfImage==0x192a000)layout=&Gog;
    if(build==gameaddr::Steam && nt.FileHeader.TimeDateStamp==0x4aae9636 && nt.OptionalHeader.SizeOfImage==0x19e8000)layout=&Steam;
    if(layout)imageSize=nt.OptionalHeader.SizeOfImage;
    const uint8_t seatHead[]{0x8b,0x51,0x10,0x83,0xec,0x08,0x33,0xc0,0x85,0xd2,0x56,0x76,0x15,0x8b,0x71,0x0c,0x8d,0x4e,0x10,0x83,0x39,0x01};
    const uint8_t seatState[]{0x83,0x7c,0x31,0x30,0x04};
    const uint8_t seatId[]{0x8d,0x04,0x80,0xc1,0xe0,0x04,0x8b,0x54,0x30,0x28,0x03,0xc6,0x8b,0x40,0x2c};
    const uint8_t baseLink[]{0x89,0x7e,0x54},wrapperLink[]{0x89,0x7e,0x5c,0xc6,0x46,0x3c,0x01},implLink[]{0x89,0xbe,0x80,0x01,0,0};
    const uint8_t wrapperOwner[]{0x8b,0x48,0x04,0x89,0x4e,0x08,0x83,0x41,0x08,0x01};
    const uint8_t entityHandle[]{0x8b,0x76,0x2c,0x8b,0x4e,0x0c,0xbf,0x01,0,0,0,0x01,0x7e,0x08};
    const uint8_t worldGetter[]{0x83,0xb9,0xdc,0,0,0,0x10,0x72,0x07,0x8b,0x81,0xc8,0,0,0,0xc3,
        0x8d,0x81,0xc8,0,0,0,0xc3};
    const uint8_t worldLoad[]{0x8b,0x0d};
    const uint8_t worldCall[]{0x83,0xc4,0x04,0xe8};
    int32_t getterDisp=0;
    const bool valid=layout && Match(layout->seatHead,seatHead) && Match(layout->seatHead+0x42,seatState)
        && Match(layout->seatHead+0x6d,seatId) && Match(layout->baseLink,baseLink)
        && Match(layout->wrapperLink,wrapperLink) && Match(layout->implLink,implLink)
        && Match(layout->wrapperOwner,wrapperOwner) && Match(layout->entityHandle,entityHandle)
        && Match(layout->worldGetter,worldGetter) && Match(layout->worldLoad,worldLoad)
        && EqPtr(base+layout->worldLoad+2,base+layout->worldSlot) && Match(layout->worldLoad+6,worldCall)
        && Read(base+layout->worldLoad+10,getterDisp) && layout->worldLoad+14+getterDisp==layout->worldGetter;
    ready.store(valid,std::memory_order_release);ReleaseSRWLockExclusive(&lock);
    LogWrite("vehicle player identity: ready=%d build=%d driver seat and owner guards",int(valid),build);return valid;
}
void SetTracking(bool enabled) {
    enabled=enabled && ready.load(std::memory_order_acquire);
    AcquireSRWLockExclusive(&lock);
    if(tracking.load(std::memory_order_relaxed)!=enabled) {
        tracking.store(enabled,std::memory_order_release);
        ++generation;
        ++lease.serial;
        lease.valid=false;
        publishedHavok.store(0,std::memory_order_release);
    }
    ReleaseSRWLockExclusive(&lock);
}
bool Tracking(){return tracking.load(std::memory_order_acquire);}
uint64_t Generation(){return generation.load(std::memory_order_acquire);}
bool PublishCandidate(const Candidate& candidate,uint64_t nowMs,uint64_t observedGeneration) {
    if(!Tracking() || Generation()!=observedGeneration)return false;
    State state{};const uint64_t now=GetTickCount64();
    const bool valid=now>=nowMs && now-nowMs<=FreshMs && Inspect(candidate,state);
    AcquireSRWLockExclusive(&lock);
    if(!Tracking() || Generation()!=observedGeneration){ReleaseSRWLockExclusive(&lock);return false;}
    const bool changed=valid && (!lease.valid || !Same(lease.state,state));
    const bool lost=!valid && lease.valid;
    // Same-owner refreshes extend the lease without invalidating a physics
    // reader that already validated that exact graph.
    const uint64_t serial=lease.serial+unsigned(changed || lost);lease={state,nowMs,serial,valid};
    publishedHavok.store(valid?state.owner.havok:0,std::memory_order_release);
    ReleaseSRWLockExclusive(&lock);
    if(changed)LogWrite("vehicle player identity: driver world=%u pawn=%llx vehicle=%llx impl=%p havok=%p",
        state.worldNumber,static_cast<unsigned long long>(state.pawnId),static_cast<unsigned long long>(state.vehicleId),
        reinterpret_cast<void*>(state.owner.impl),reinterpret_cast<void*>(state.owner.havok));
    if(lost)LogWrite("vehicle player identity: released");
    return valid;
}
void Clear() {
    AcquireSRWLockExclusive(&lock);const bool lost=lease.valid;const uint64_t serial=lease.serial+1;
    ++generation;
    publishedHavok.store(0,std::memory_order_release);
    lease={};lease.serial=serial;ReleaseSRWLockExclusive(&lock);
    if(lost)LogWrite("vehicle player identity: cleared");
}
bool MatchesWheeledImpl(uintptr_t impl) {
    Lease sample{};
    return impl && Snapshot(sample) && sample.state.owner.impl==impl && Validate(sample) && StillCurrent(sample);
}
DrivingLease CurrentDriver() {
    Lease sample{};
    if(!Snapshot(sample)) return {};
    return {sample.state.owner.havok,sample.state.owner.entity,sample.serial};
}
bool IsPublishedHavok(uintptr_t havok){return havok && havok==publishedHavok.load(std::memory_order_acquire);}
bool MatchesVehiclePhysics(uintptr_t component) {
    return MatchesVehiclePhysics(component,nullptr);
}
bool MatchesVehiclePhysics(uintptr_t component,MatchDiagnostic* diagnostic) {
    if(diagnostic)*diagnostic={};
    Lease sample{};
    const bool current=Snapshot(sample,diagnostic);
    uintptr_t handle=0,entity=0,wrappers=0,wrapper=0;uint64_t id=0;uint32_t count=0;
    // Diagnostics may identify an otherwise valid AI vehicle after a rejected
    // lease, but never call into the engine or affect the match decision.
    const bool componentValid=(current || diagnostic) && Pointer(component) && Identity(component,handle,entity,id);
    if(diagnostic)diagnostic->componentVehicleId=componentValid?id:0;
    if(!current)return false;
    if(!componentValid){if(diagnostic)diagnostic->reason=MatchReason::InvalidComponent;return false;}
    const auto& s=sample.state;
    // The guarded damage call supplies CVehiclePhysComponent. Match its exact
    // owner and first wheeled wrapper rather than merely a nearby entity ID.
    if(handle!=s.vehicleHandle || entity!=s.owner.entity || id!=s.vehicleId){if(diagnostic)diagnostic->reason=MatchReason::DifferentOwner;return false;}
    if(!Validate(sample,diagnostic))return false;
    if(!Read(component+0x60,wrappers) || !Pointer(wrappers) || !Read(component+0x64,count) || !count || count>64
        || !Read(wrappers,wrapper) || wrapper!=s.wrapper || !EqPtr(wrapper+0x5c,s.owner.impl)){
        if(diagnostic)diagnostic->reason=MatchReason::Wrapper;return false;}
    if(!DriverSeat(s)){if(diagnostic)diagnostic->reason=MatchReason::DriverSeat;return false;}
    return StillCurrent(sample,diagnostic);
}
const char* MatchReasonName(MatchReason reason) {
    switch(reason) {
    case MatchReason::Matched:return "matched";
    case MatchReason::NoLease:return "no-lease";
    case MatchReason::StaleLease:return "stale-lease";
    case MatchReason::OwnerGraph:return "owner-graph";
    case MatchReason::ContextChanged:return "context-changed";
    case MatchReason::InvalidComponent:return "invalid-component";
    case MatchReason::DifferentOwner:return "different-owner";
    case MatchReason::Wrapper:return "wrapper";
    case MatchReason::DriverSeat:return "driver-seat";
    }
    return "unknown";
}
}
