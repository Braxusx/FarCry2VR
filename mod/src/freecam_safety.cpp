#include "freecam_safety.h"
#include "gameaddr.h"
#include "log.h"
#include <cstring>
#include <atomic>

namespace freecam_safety {
namespace {
// The reflected IgnorePlayer setting is read by both initial AI targeting
// and updates to an existing target. All offsets are verified before use.
struct Profile {
    uintptr_t slot, vtable, name, nameReference, classAssignment, candidate, target;
};
constexpr Profile Gog   {0xf2e3c4,0xd8ae28,0xd8a8e0,0x4a6a4,0x4c04d,0x9f3d2c,0xa147c4};
constexpr Profile Steam {0xfdecc4,0xe11000,0xe10ab8,0x4a6e4,0x4c08d,0xa050ec,0xa26004};
const Profile* profile=nullptr;
std::atomic<bool> restorePending{false};
constexpr uintptr_t IgnoreOffset=0xd0;
constexpr size_t ConfigSize=0x134;
uintptr_t base=0;
size_t imageSize=0;
bool ready=false;
SRWLOCK lock=SRWLOCK_INIT;
struct Guard { Guard(){AcquireSRWLockExclusive(&lock);}~Guard(){ReleaseSRWLockExclusive(&lock);} };
struct Pawn {
    uintptr_t address=0, vtable=0, handle=0, data=0;
    bool operator==(const Pawn& b) const {
        return address==b.address && vtable==b.vtable && handle==b.handle && data==b.data;
    }
};
struct Lease { Pawn pawn{};uintptr_t config=0;int32_t previous=0;bool active=false; } lease;

bool Read(uintptr_t at,void* out,size_t size) {
    SIZE_T count=0;
    return at && size && at<=UINTPTR_MAX-size
        && ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(at),out,size,&count) && count==size;
}
template<class T> bool Read(uintptr_t at,T& out){return Read(at,&out,sizeof out);}
bool Writable(uintptr_t at,size_t size) {
    MEMORY_BASIC_INFORMATION m{};
    if(!at || !size || at>UINTPTR_MAX-size || !VirtualQuery(reinterpret_cast<void*>(at),&m,sizeof m)
        || m.State!=MEM_COMMIT || (m.Protect&(PAGE_GUARD|PAGE_NOACCESS)))return false;
    const DWORD access=m.Protect&0xff;
    const auto start=reinterpret_cast<uintptr_t>(m.BaseAddress);
    return (access==PAGE_READWRITE || access==PAGE_WRITECOPY || access==PAGE_EXECUTE_READWRITE || access==PAGE_EXECUTE_WRITECOPY)
        && start<=at && m.RegionSize>=size && at-start<=m.RegionSize-size;
}
bool ImageAddress(uintptr_t at){return base && at>=base && at-base<imageSize;}
bool Match(uintptr_t rva,const uint8_t* bytes,size_t size) {
    uint8_t actual[64];
    return size<=sizeof actual && rva<imageSize && size<=imageSize-rva
        && Read(base+rva,actual,size) && !std::memcmp(actual,bytes,size);
}
bool Immediate(uintptr_t rva,uintptr_t expected){uintptr_t value=0;return Read(base+rva,value)&&value==expected;}
bool Verify() {
    // Property name, int descriptor field offset, and constructor class identity.
    const char name[]="IgnorePlayer";char actual[sizeof name]{};
    const uint8_t member[]={0xc7,0x46,0x0c,0xd0,0,0,0};
    const uint8_t ctor[]={0xc7,0x06};
    const uint8_t candidate[]={0x8b,0x0d};
    const uint8_t candidateTail[]={0x83,0xb9,0xd0,0,0,0,0,0x74,0x08,0x84,0xc0,0x0f,0x85,0xd3,0,0,0};
    const uint8_t target[]={0xa1};
    const uint8_t targetTail[]={0x83,0xb8,0xd0,0,0,0,0,0x0f,0x84,0x81,0,0,0,0x8b,0x46,0x48,0x83,0xf8,1,0x74,5,0x83,0xf8,2};
    const auto& p=*profile;
    return Read(base+p.name,actual,sizeof actual) && !std::memcmp(actual,name,sizeof name)
        && Immediate(p.nameReference,base+p.name) && Immediate(p.nameReference+10,base+p.name)
        && Match(p.nameReference+25,member,sizeof member)
        && Match(p.classAssignment,ctor,sizeof ctor) && Immediate(p.classAssignment+2,base+p.vtable)
        && Match(p.candidate,candidate,sizeof candidate) && Immediate(p.candidate+2,base+p.slot)
        && Match(p.candidate+6,candidateTail,sizeof candidateTail)
        && Match(p.target,target,sizeof target) && Immediate(p.target+1,base+p.slot)
        && Match(p.target+5,targetTail,sizeof targetTail);
}
bool CurrentConfig(uintptr_t& config,int32_t& value) {
    uintptr_t vtable=0;
    return ready && Read(base+profile->slot,config) && config && !(config&3)
        && Read(config,vtable) && vtable==base+profile->vtable
        && Writable(config,ConfigSize) && Read(config+IgnoreOffset,value)
        && (value==0 || value==1);
}
bool CurrentPawn(uintptr_t at,Pawn& out) {
    Pawn p;p.address=at;
    if(!at || (at&3) || !Read(at,p.vtable) || !ImageAddress(p.vtable)
        || !Read(at+8,p.handle) || !Read(at+0x10,p.data) || !p.handle || !p.data)return false;
    uintptr_t live=0;
    if(!Read(p.handle,live) || !Read(p.data,live))return false;
    out=p;return true;
}
bool Write(uintptr_t config,int32_t wanted) {
    uintptr_t current=0;int32_t value=0;
    if(!CurrentConfig(current,value) || current!=config)return false;
    if(value==wanted)return true;
    SIZE_T count=0;
    // Do not change page protection. A stale/retired config can never be a target.
    if(!WriteProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(config+IgnoreOffset),&wanted,sizeof wanted,&count)
        || count!=sizeof wanted)return false;
    return CurrentConfig(current,value) && current==config && value==wanted;
}
void LeaveLocked() {
    if(!lease.active)return;
    uintptr_t current=0;
    if(Read(base+profile->slot,current)) {
        uintptr_t table=0;
        // Never restore an old value into a replacement profile. An unreadable
        // owner may be temporary, so only a confirmed retirement ends the lease.
        const bool same=current==lease.config;
        const bool identified=same && Read(current,table);
        const bool retired=!same || (identified && table!=base+profile->vtable);
        int32_t value=0;
        const bool observed=identified && !retired && Read(current+IgnoreOffset,value);
        const bool reassigned=observed && value!=0 && value!=1;
        const bool restored=observed && !reassigned &&
            (value==lease.previous || Write(current,lease.previous));
        if(retired || restored || reassigned) {
            LOG("freecam safety: AI cleanup restored=%d retired=%d reassigned=%d",restored,retired,reassigned);
            lease={};
            restorePending.store(false,std::memory_order_release);
            return;
        }
    }
    if(!restorePending.exchange(true,std::memory_order_acq_rel))
        LOG("freecam safety: waiting to restore original AI setting");
}
bool MaintainLocked(uintptr_t pawn) {
    Pawn current;uintptr_t config=0;int32_t value=0;
    if(!lease.active || !CurrentPawn(pawn,current) || !(current==lease.pawn)
        || !CurrentConfig(config,value) || config!=lease.config || !Write(config,1)) {
        LeaveLocked();return false;
    }
    return true;
}
}

bool Install(HMODULE dunia) {
    Guard guard;
    LeaveLocked();
    if(lease.active)return false;
    ready=false;profile=nullptr;base=reinterpret_cast<uintptr_t>(dunia);imageSize=0;
    IMAGE_DOS_HEADER dos{};IMAGE_NT_HEADERS32 nt{};
    if(!base || !Read(base,dos) || dos.e_magic!=IMAGE_DOS_SIGNATURE || dos.e_lfanew<0
        || !Read(base+uintptr_t(dos.e_lfanew),nt) || nt.Signature!=IMAGE_NT_SIGNATURE
        || nt.FileHeader.Machine!=IMAGE_FILE_MACHINE_I386 || nt.OptionalHeader.Magic!=IMAGE_NT_OPTIONAL_HDR32_MAGIC
        || !gameaddr::Verified())return false;
    const int build=gameaddr::Detect();
    if(build==gameaddr::GOG)profile=&Gog;
    else if(build==gameaddr::Steam)profile=&Steam;
    else return false;
    imageSize=nt.OptionalHeader.SizeOfImage;
    ready=imageSize>profile->slot+4 && Verify();
    LOG("freecam safety: native IgnorePlayer guard=%d (profile +D0)",ready);
    return ready;
}
bool Ready(){Guard guard;return ready && !restorePending.load();}
bool Enter(uintptr_t pawn) {
    Guard guard;
    if(!ready)return false;
    if(restorePending.load()) {
        LeaveLocked();
        if(lease.active)return false;
    }
    if(lease.active)return MaintainLocked(pawn);
    Pawn owner;uintptr_t config=0;int32_t previous=0;
    if(!CurrentPawn(pawn,owner) || !CurrentConfig(config,previous))return false;
    lease={owner,config,previous,true};
    if(!Write(config,1)){LeaveLocked();return false;}
    LOG("freecam safety: native IgnorePlayer ON, saved=%d pawn=%p",int(previous),reinterpret_cast<void*>(pawn));
    return true;
}
bool Maintain(uintptr_t pawn){Guard guard;return !restorePending.load() && MaintainLocked(pawn);}
void Leave(){Guard guard;LeaveLocked();}
void RetryRestore() {
    if(!restorePending.load(std::memory_order_acquire))return;
    Guard guard;
    if(restorePending.load())LeaveLocked();
}
}
