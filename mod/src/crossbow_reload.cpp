#include "crossbow_reload.h"
#include "arms.h"
#include "gameaddr.h"
#include "log.h"
#include <atomic>
#include <cstring>

namespace crossbow_reload {
namespace {
struct ReloadLayout {
    int build;
    uint32_t timestamp, imageBytes;
    uintptr_t empty, update, canReload, reserve, owner, nameRegistration, nameString;
};
constexpr ReloadLayout layouts[] = {
    {gameaddr::GOG,   0x49fb4bf6, 0x192a000, 0x12fd70, 0x130f90, 0x12f220, 0x18bb00, 0x156190, 0x0f3d5a, 0xd8e160},
    {gameaddr::Steam, 0x4aae9636, 0x19e8000, 0x130940, 0x131bc0, 0x12fdf0, 0x18dc50, 0x156ba0, 0x0f4e1a, 0xe143c0}
};
constexpr uintptr_t AutomaticReturnOffset=0x34;
uintptr_t automaticCaller=0;
using EmptyFn=bool(__fastcall*)(void*,void*);
void* originalEmpty=nullptr;
uintptr_t base=0;size_t imageSize=0;
bool attempted=false;
std::atomic<bool> ready{false}, requested{false}, modelReady{false};
SRWLOCK installLock=SRWLOCK_INIT;
bool Read(uintptr_t at,void* output,size_t size) {
    SIZE_T got=0;return at && size && at<=UINTPTR_MAX-size
        && ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(at),output,size,&got) && got==size;
}
template<class T> bool Read(uintptr_t at,T& value){return Read(at,&value,sizeof value);}
template<size_t N> bool Match(uintptr_t rva,const uint8_t(&expected)[N]) {
    uint8_t bytes[N];return rva<imageSize && N<=imageSize-rva
        && Read(base+rva,bytes,N) && !std::memcmp(bytes,expected,N);
}
bool Pointer(uintptr_t rva,uintptr_t target) {
    uintptr_t value=0;return rva<imageSize && sizeof value<=imageSize-rva
        && Read(base+rva,value) && value==base+target;
}
bool Address(uintptr_t at,size_t span){return at && !(at&3) && at<=UINTPTR_MAX-span;}
struct Handle {uint64_t id;uint32_t references;uintptr_t entity;};
static_assert(sizeof(void*)==4 && sizeof(Handle)==16);
bool HandleOwner(uintptr_t at,Handle& out) {
    uint64_t entityId=0;uintptr_t entityHandle=0;
    return Address(at,sizeof out) && Read(at,out) && out.id && out.id!=UINT64_MAX
        && out.references && out.references<0x1000000 && Address(out.entity,0x30)
        && Read(out.entity+8,entityId) && entityId==out.id
        && Read(out.entity+0x2c,entityHandle) && entityHandle==at;
}
bool CrossbowName(uintptr_t properties) {
    // CommonProperties.sName is a native std::string at+8. Its storage starts
    // at+C, length+1C, capacity+20. Read the exact bounded name, never substrings.
    uint8_t field[28]{},again[28]{};uint32_t length=0,capacity=0;
    if(!Address(properties,0xa8) || !Read(properties+8,field,sizeof field))return false;
    std::memcpy(&length,field+20,4);std::memcpy(&capacity,field+24,4);
    if(length!=8 || capacity<length || capacity>0x100000)return false;
    uintptr_t chars=properties+12;if(capacity>=16)std::memcpy(&chars,field+4,4);
    char name[9]{};
    return Read(chars,name,sizeof name) && !std::memcmp(name,"crossbow",sizeof name)
        && Read(properties+8,again,sizeof again) && !std::memcmp(field,again,sizeof field);
}
bool Owned(void* weapon,void* requestedController=nullptr) {
    if(!Active() || !weapon || arms::CurrentWeapon()!=weapon || !arms::CrossbowReloadInputReady(weapon))return false;
    auto* pawn=arms::LocalPawnIdentity();
    const auto w=reinterpret_cast<uintptr_t>(weapon),p=reinterpret_cast<uintptr_t>(pawn);
    uintptr_t controller=0,backWeapon=0,properties=0,wielder=0,pawnHandle=0,weaponHandle=0;
    Handle player{},owner{},gun{};
    if(!Address(w,0x28) || !Address(p,0x14) || !Read(w+0x24,controller)
        || !Address(controller,0x6c) || (requestedController && controller!=reinterpret_cast<uintptr_t>(requestedController))
        || !Read(controller,backWeapon) || backWeapon!=w || !Read(controller+4,properties)
        || !CrossbowName(properties) || !Read(p+8,pawnHandle) || !HandleOwner(pawnHandle,player)
        || !Read(w+0x18,wielder) || !HandleOwner(wielder,owner)
        || owner.id!=player.id || owner.entity!=player.entity
        || !Read(w+8,weaponHandle) || !HandleOwner(weaponHandle,gun))return false;
    uintptr_t check=0;
    return Read(w+0x24,check) && check==controller && Read(controller+4,check) && check==properties
        && Read(w+0x18,check) && check==wielder && Read(p+8,check) && check==pawnHandle
        && arms::LocalPawnIdentity()==pawn && arms::CurrentWeapon()==weapon;
}
bool __fastcall EmptyForAutomaticReload(void* self,void*) {
    const auto caller=reinterpret_cast<uintptr_t>(__builtin_return_address(0));
    // This query also serves native empty-trigger sound/AI checks. Preserve its
    // result there: only the automatic-update call may decline a valid reload.
    const bool native=reinterpret_cast<EmptyFn>(originalEmpty)(self,nullptr);
    uintptr_t weapon=0;
    if(native && caller==automaticCaller && Ready()
        && Read(reinterpret_cast<uintptr_t>(self),weapon) && Owned(reinterpret_cast<void*>(weapon),self))return false;
    return native;
}
bool CallTo(uintptr_t rva,uintptr_t destination) {
    const uint8_t call[]={0xe8};
    int32_t displacement=0;
    return Match(rva,call) && rva+5<=imageSize && Read(base+rva+1,displacement)
        && int64_t(rva)+5+displacement==int64_t(destination);
}
bool Verify(const ReloadLayout& layout) {
    const uint8_t empty[]={0x56,0x8b,0xf1,0x8b,0x46,0x04,0x83,0xb8,0x94,0,0,0,0,
        0x7f,0x1a,0x80,0xb8,0xa4,0,0,0,0,0x74,0x08,0x8b,0x80,0x8c,0,0,0,0xeb,0x05,
        0xe8,0x3b,0xec,0xff,0xff,0x85,0xc0,0x7e,0x28,0x83,0x7e,0x20,0,0x75,0x22};
    const uint8_t reserveArgs[]={0x8b,0x46,0x04,0x05,0x88,0,0,0,0x50,0x8d,0x4e,0x08};
    const uint8_t reserveResult[]={0x84,0xc0,0x74,0x0d,0x83,0x7e,0x18,0,0x7f,0x07,0xb8,0x01,0,0,0,0x5e,0xc3,0x33,0xc0,0x5e,0xc3};
    const uint8_t automatic[]={0x80,0x7e,0x58,0,0x0f,0x84,0xbb,0,0,0,0x8b,0xce};
    const uint8_t emptyResult[]={0x84,0xc0,0x0f,0x84,0xac,0,0,0,0x8b,0xce};
    const uint8_t canReloadResult[]={0x84,0xc0,0x0f,0x84,0x9d,0,0,0};
    const uint8_t wrapper[]={0x8b,0x49,0x24,0xe9,0x38,0xff,0xff,0xff};
    const uint8_t owner[]={0x8b,0x41,0x18,0x56,0x8b,0x70,0x0c,0x85,0xf6};
    const uint8_t nameField[]={0xc7,0x46,0x0c,0x08,0,0,0};
    const uint8_t namePush[]={0x68};
    const char name[]="sName";char actual[sizeof name]{};
    return Match(layout.empty,empty) && Match(layout.empty+0x2f,reserveArgs)
        && CallTo(layout.empty+0x3b,layout.reserve) && Match(layout.empty+0x40,reserveResult)
        && CallTo(layout.update+0x14,layout.owner) && Match(layout.update+0x23,automatic)
        && CallTo(layout.update+AutomaticReturnOffset-5,layout.empty)
        && Match(layout.update+AutomaticReturnOffset,emptyResult) && CallTo(layout.update+0x3e,layout.canReload)
        && Match(layout.update+0x43,canReloadResult) && Match(layout.empty+0xc0,wrapper)
        && Match(layout.owner,owner) && Match(layout.nameRegistration+0x1a,nameField)
        && Match(layout.nameRegistration,namePush) && Pointer(layout.nameRegistration+1,layout.nameString)
        && Read(base+layout.nameString,actual,sizeof actual) && !std::memcmp(actual,name,sizeof name);
}
}
bool Install(HMODULE module,PatchFn patch) {
    AcquireSRWLockExclusive(&installLock);
    if(attempted) {const bool result=base==reinterpret_cast<uintptr_t>(module) && Ready();ReleaseSRWLockExclusive(&installLock);return result;}
    base=reinterpret_cast<uintptr_t>(module);imageSize=0;
    IMAGE_DOS_HEADER dos{};IMAGE_NT_HEADERS32 nt{};
    const bool header=base && Read(base,dos) && dos.e_magic==IMAGE_DOS_SIGNATURE && dos.e_lfanew>0
        && dos.e_lfanew<0x10000 && Read(base+uintptr_t(dos.e_lfanew),nt) && nt.Signature==IMAGE_NT_SIGNATURE
        && nt.FileHeader.Machine==IMAGE_FILE_MACHINE_I386 && nt.OptionalHeader.Magic==IMAGE_NT_OPTIONAL_HDR32_MAGIC;
    if(header)imageSize=nt.OptionalHeader.SizeOfImage;
    const ReloadLayout* layout=nullptr;
    if(patch && header && module==GetModuleHandleW(L"Dunia.dll") && gameaddr::Verified()) {
        const int build=gameaddr::Detect();
        for(const auto& candidate:layouts) {
            if(build==candidate.build && nt.FileHeader.TimeDateStamp==candidate.timestamp
                && imageSize==candidate.imageBytes && Verify(candidate)) {
                layout=&candidate;
                break;
            }
        }
    }
    bool hooked=false;
    if(layout) {
        uint8_t prologue[6];
        if(Read(base+layout->empty,prologue,sizeof prologue)) {
            automaticCaller=base+layout->update+AutomaticReturnOffset;
            attempted=true;hooked=patch(base+layout->empty,prologue,sizeof prologue,reinterpret_cast<void*>(&EmptyForAutomaticReload),&originalEmpty)
                && originalEmpty;
        }
    }
    ready.store(hooked,std::memory_order_release);
    LOG("crossbow reload: layout=%s automatic-only hook=%d; native reload button unchanged",
        layout ? (layout->build==gameaddr::Steam ? "Steam" : "GOG") : "unverified",int(hooked));
    ReleaseSRWLockExclusive(&installLock);return hooked;
}
bool Ready(){return ready.load(std::memory_order_acquire);}
void SetEnabled(bool enabled){
    requested.store(enabled,std::memory_order_release);
    if(!enabled)modelReady.store(false,std::memory_order_release);
}
bool Enabled(){return Ready() && requested.load(std::memory_order_acquire);}
void SetModelReady(bool available){modelReady.store(available,std::memory_order_release);}
bool Active(){return Enabled() && modelReady.load(std::memory_order_acquire);}
bool ManualOnly(void* weapon){return Owned(weapon);}
}
