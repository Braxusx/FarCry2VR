#include "outposts_native.h"
#include "outpost_engine_profile.h"
#include "outpost_content.h"
#include "common/outpost_catalog.h"
#include <algorithm>
#include <array>
#include "log.h"
#include <atomic>
#include <cstring>

namespace outposts_native {
namespace {
constexpr uint32_t MaxEntries=1u<<20;
struct Entry {uint64_t id;uintptr_t raw,owned;};
struct Vector {Entry* entries;uint32_t count,capacity;};
static_assert(sizeof(void*)==4 && sizeof(Entry)==16 && sizeof(Vector)==12);
using FilterFn=void(__fastcall*)(void*,void*,uint32_t,Vector*);
using DieFn=void(__fastcall*)(void*,void*,const uint32_t*,uint32_t,uint32_t);
using EraseFn=void*(__fastcall*)(void*,void*,Entry*,uint32_t);
uintptr_t base=0;
const outpost_engine::Profile* profile=nullptr;
size_t imageSize=0;
Callbacks callbacks{};
void* originalFilter=nullptr;
void* originalDie=nullptr;
EraseFn erase=nullptr;
bool attempted=false;
std::atomic<bool> ready{false};
SRWLOCK installLock=SRWLOCK_INIT;

bool Read(uintptr_t at,void* output,size_t size) {
    SIZE_T read=0;
    return at && size && at<=UINTPTR_MAX-size
        && ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(at),output,size,&read) && read==size;
}
template<class T> bool Read(uintptr_t at,T& output){return Read(at,&output,sizeof output);}
bool Writable(uintptr_t at,size_t size) {
    MEMORY_BASIC_INFORMATION region{};
    if(!at || !size || at>UINTPTR_MAX-size || !VirtualQuery(reinterpret_cast<void*>(at),&region,sizeof region)
        || region.State!=MEM_COMMIT || (region.Protect&(PAGE_GUARD|PAGE_NOACCESS)))return false;
    const DWORD access=region.Protect&0xff;
    const auto begin=reinterpret_cast<uintptr_t>(region.BaseAddress);
    return (access==PAGE_READWRITE || access==PAGE_WRITECOPY || access==PAGE_EXECUTE_READWRITE || access==PAGE_EXECUTE_WRITECOPY)
        && begin<=at && size<=region.RegionSize && at-begin<=region.RegionSize-size;
}
template<size_t N> bool Match(uintptr_t rva,const uint8_t(&expected)[N]) {
    uint8_t bytes[N];
    return rva<imageSize && N<=imageSize-rva && Read(base+rva,bytes,N) && !std::memcmp(bytes,expected,N);
}
bool Pointer(uintptr_t rva,uintptr_t targetRva) {
    uintptr_t value=0;
    return rva<imageSize && sizeof value<=imageSize-rva && Read(base+rva,value) && value==base+targetRva;
}
bool Verify() {
    const uint8_t filter[]={0x83,0xec,0x18,0x83,0xb9,0x84,0,0,0,0,0x89,0x0c,0x24,0x0f,0x84,0x80,0,0,0,
        0x53,0x57,0x8b,0x7c,0x24,0x28,0x8b,0x5f,0x04,0x83,0xeb,0x01,0x78,0x70};
    uint8_t lookup[]={0xe8,0xd4,0xf8,0xff,0xff,0x39,0x6c,0x24,0x30,0x74,0x33};
    outpost_engine::SetCallTarget<0>(lookup,profile->filter+0x47,profile->At(0x559da0,0x540190));
    uint8_t eraseCall[]={0xe8,0x9b,0xb6,0xcc,0xff,0x83,0xeb,0x01};
    outpost_engine::SetCallTarget<0>(eraseCall,profile->filter+0x80,profile->erase);
    const uint8_t eraseEntry[]={0x51,0x56,0x8b,0xf1,0x8b,0x46,0x04,0x8b,0x08,0x85,0xc9,0x89,0x4c,0x24,0x04,
        0x0f,0x84,0xa6,0,0,0,0x8b,0x54,0x24,0x10,0x85,0xd2};
    const uint8_t destructor[]={0x56,0x8b,0x74,0x24,0x08,0x57,0x8b,0x7c,0x24,0x10,0x3b,0xf7,0x74,0x1f,0x8b,0xff,
        0x8b,0xc6,0x8b,0x48,0x0c,0x83,0xc6,0x10,0x85,0xc9,0x74,0x0d,0x83,0x41,0x04,0xff,0x75,0x07,
        0x8b,0x01,0x8b,0x50,0x04,0xff,0xd2,0x3b,0xf7,0x75,0xe3,0x5f,0x5e,0xc3};
    const uint8_t dieHead[]={0xa1};
    const uint8_t dieTail[]={0x83,0xec,0x40,0xa8,0x01,0x53,0x56,0x57,0x8b,0xd9,0x75,0x12};
    uint8_t owner[]={0x8b,0x4c,0x24,0x58,0x8b,0x73,0x08,0x89,0x4c,0x24,0x48,0x89,0x44,0x24,0x44,
        0x8b,0x7e,0x0c,0x83,0x46,0x08,0x01,0x8b,0xcf,0xe8,0x11,0xff,0xe3,0xff};
    outpost_engine::SetCallTarget<24>(owner,profile->death+0x72,profile->At(0x4cfd30,0x4dd4f0));
    uint8_t dispatch[]={0x8b,0x73,0x08,0x8b,0x7e,0x0c,0x83,0x46,0x08,0x01,0x8b,0xcf,0xe8,0x4d,0xfe,0xe3,0xff,
        0x8b,0x17,0x8b,0x52,0x20,0x8d,0x44,0x24,0x0c,0x50,0x8b,0xcf,0xff,0xd2};
    outpost_engine::SetCallTarget<12>(dispatch,profile->death+0x142,profile->At(0x4cfd30,0x4dd4f0));
    const uint8_t dieReturn[]={0xc2,0x0c,0};
    const uint8_t worldGetter[]={0x83,0xb9,0xdc,0,0,0,0x10,0x72,0x07,0x8b,0x81,0xc8,0,0,0,0xc3,
        0x8d,0x81,0xc8,0,0,0,0xc3};
    const uint8_t worldLoad[]={0x8b,0x0d};
    uint8_t worldCall[]={0x83,0xc4,0x04,0xe8,0x36,0xec,0xb7,0xff};
    outpost_engine::SetCallTarget<3>(worldCall,profile->capture+0x22,profile->At(0x2a0a70,0x2a28c0));
    const uint8_t sectorCompute[]={0xd3,0xf8,0xd3,0xfa,0x0f,0xaf,0xc3,0x03,0xc2,0x8b,0xd8};
    const uint8_t sectorCompare[]={0x3b,0x5c,0x24,0x44,0x8b,0x3f,0x8b,0x00,0x75,0x6c};
    const uint8_t callContext[]={0x53,0x56,0x8b,0xf9,0xe8,0x4b,0xfd,0xff,0xff,0x8b,0x6c,0x24,0x20};
    uint8_t sectorAndVector[]={0x55,0x56,0xe8,0xfa,0x8f,0x02,0x00};
    outpost_engine::SetCallTarget<2>(sectorAndVector,profile->At(0x53147f,0x53f35f),profile->filter);
    const char dieName[]="Die";char actual[sizeof dieName]{};
    return Match(profile->At(0x5312aa,0x53f18a),sectorCompute) && Match(profile->At(0x5312ea,0x53f1ca),sectorCompare)
        && Match(profile->At(0x53146c,0x53f34c),callContext) && Match(profile->At(0x53147f,0x53f35f),sectorAndVector)
        && Match(profile->filter,filter) && Match(profile->filter+0x47,lookup) && Pointer(profile->filter+0x7c,profile->vectorOps)
        && Match(profile->filter+0x80,eraseCall) && Match(profile->erase,eraseEntry) && Match(profile->At(0x529d80,0x537d10),destructor)
        && Pointer(profile->vectorOps,profile->At(0x52a8d0,0x538860)) && Pointer(profile->vectorOps+4,profile->At(0x52b0e0,0x539070))
        && Match(profile->death,dieHead) && Pointer(profile->death+1,profile->At(0x1599f34,0x164ab54)) && Match(profile->death+5,dieTail)
        && Match(profile->death+0x72,owner) && Match(profile->death+0x142,dispatch) && Match(profile->death+0x1b7,dieReturn)
        && Pointer(profile->At(0xe0b310,0xe93718),profile->death) && Pointer(profile->At(0x68fb75,0x69d465),profile->At(0xd8eac8,0xe14d48))
        && Read(base+profile->At(0xd8eac8,0xe14d48),actual,sizeof actual) && !std::memcmp(actual,dieName,sizeof actual)
        && Match(profile->At(0x2a0a70,0x2a28c0),worldGetter) && Match(profile->capture+0x1c,worldLoad)
        && Pointer(profile->capture+0x1e,profile->world) && Match(profile->capture+0x22,worldCall);
}
// Index once at compile time so an unrelated streaming sector costs one lookup.
namespace catalog = fc2vr::outposts::catalog;
constexpr unsigned SectorKey(const catalog::Guard& guard) {
    return (unsigned(guard.world) << 16) | guard.sector;
}
constexpr auto GuardsBySector() {
    std::array<catalog::Guard,catalog::kGuardCount> sorted{};
    for (std::size_t i = 0; i < sorted.size(); ++i) {
        const auto guard = catalog::kGuards[i];
        std::size_t j = i;
        while (j && SectorKey(sorted[j - 1]) > SectorKey(guard)) {
            sorted[j] = sorted[j - 1];
            --j;
        }
        sorted[j] = guard;
    }
    return sorted;
}
constexpr auto guardsBySector = GuardsBySector();

bool Active() {
    return ready.load(std::memory_order_acquire) && callbacks.enabled();
}
bool ValidId(uint64_t id){return id && id!=UINT64_MAX;}
uint64_t OwnerId(void* component) {
    uintptr_t handle=0,owner=0,backHandle=0;
    uint64_t id=0,ownerId=0;
    uint32_t refs=0;
    const auto at=reinterpret_cast<uintptr_t>(component);
    if(!at || (at&3) || at>UINTPTR_MAX-12 || !Read(at+8,handle) || !handle || (handle&3)
        || handle>UINTPTR_MAX-16 || !Read(handle,id) || !ValidId(id) || !Read(handle+8,refs) || !refs
        || !Read(handle+12,owner) || !owner || (owner&3) || owner>UINTPTR_MAX-0x30
        || !Read(owner+8,ownerId) || ownerId!=id || !Read(owner+0x2c,backHandle) || backHandle!=handle)return 0;
    return id;
}
void __fastcall Filter(void* limiter,void*,uint32_t sector,Vector* list) {
    reinterpret_cast<FilterFn>(originalFilter)(limiter,nullptr,sector,list);
    if(!Active() || sector>UINT16_MAX)return;
    const int world=QueryWorld();
    if(!world)return;
    const unsigned sectorKey=(unsigned(world)<<16)|sector;
    const auto first=std::lower_bound(guardsBySector.begin(),guardsBySector.end(),sectorKey,
        [](const catalog::Guard& g,unsigned key){return SectorKey(g)<key;});
    if(first==guardsBySector.end() || SectorKey(*first)!=sectorKey)return;
    auto last=first+1;
    while(last!=guardsBySector.end() && SectorKey(*last)==sectorKey)++last;
    Vector snapshot{};
    const auto at=reinterpret_cast<uintptr_t>(list);
    if(!Read(at,snapshot) || !snapshot.count || snapshot.count>snapshot.capacity || snapshot.capacity>MaxEntries
        || !snapshot.entries || (reinterpret_cast<uintptr_t>(snapshot.entries)&3) || !Writable(at,sizeof(Vector))
        || !Writable(reinterpret_cast<uintptr_t>(snapshot.entries),size_t(snapshot.count)*sizeof(Entry)))return;
    // The original has already removed native-deleted entries. Native erase
    // balances the owning data node and shifts surviving records in order.
    uintptr_t descriptor[]{base+profile->vectorOps,at,0,at+4,sizeof(Entry)};
    for(uint32_t i=snapshot.count;i--;) {
        const uint64_t id=snapshot.entries[i].id;
        if(std::none_of(first,last,[id](const catalog::Guard& guard){return guard.entityId==id;}))continue;
        if(!Active() || QueryWorld()!=world)return;
        if(callbacks.suppress(world,id)) {
            if(!Active() || QueryWorld()!=world)return;
            erase(descriptor,nullptr,&snapshot.entries[i],1);
        } else {
            callbacks.spawning(world,id);
        }
    }
}
void __fastcall Die(void* component,void*,const uint32_t* reason,uint32_t low,uint32_t high) {
    const bool active=Active();
    const int world=active?QueryWorld():0;
    const uint64_t id=world?OwnerId(component):0;
    // Native listeners may remove this entity; never dereference it afterward.
    reinterpret_cast<DieFn>(originalDie)(component,nullptr,reason,low,high);
    if(id && Active() && QueryWorld()==world)callbacks.died(world,id);
}
}

bool Install(HMODULE module,const Callbacks& requested,PatchFn patch) {
    AcquireSRWLockExclusive(&installLock);
    if(attempted) {
        const bool same=base==reinterpret_cast<uintptr_t>(module) && callbacks.suppress==requested.suppress
            && callbacks.spawning==requested.spawning && callbacks.died==requested.died && callbacks.enabled==requested.enabled;
        const bool result=same && ready.load(std::memory_order_acquire);
        ReleaseSRWLockExclusive(&installLock);return result;
    }
    base=reinterpret_cast<uintptr_t>(module);imageSize=0;profile=nullptr;
    IMAGE_DOS_HEADER dos{};IMAGE_NT_HEADERS32 nt{};
    const bool header=base && Read(base,dos) && dos.e_magic==IMAGE_DOS_SIGNATURE && dos.e_lfanew>0 && dos.e_lfanew<0x10000
        && Read(base+uintptr_t(dos.e_lfanew),nt) && nt.Signature==IMAGE_NT_SIGNATURE
        && nt.FileHeader.Machine==IMAGE_FILE_MACHINE_I386 && nt.OptionalHeader.Magic==IMAGE_NT_OPTIONAL_HDR32_MAGIC;
    if(header) {
        imageSize=nt.OptionalHeader.SizeOfImage;
        profile=outpost_engine::Select(gameaddr::Detect(),nt.FileHeader.TimeDateStamp,nt.OptionalHeader.SizeOfImage);
    }
    const bool verified=patch && requested.suppress && requested.spawning && requested.died && requested.enabled
        && profile && gameaddr::Verified() && Verify();
    bool filter=false,die=false;
    if(verified) {
        // Full instructions, with no relative branches in either stolen span.
        uint8_t filterPro[10],diePro[5];
        if(Read(base+profile->filter,filterPro,sizeof filterPro) && Read(base+profile->death,diePro,sizeof diePro)) {
            callbacks=requested;erase=reinterpret_cast<EraseFn>(base+profile->erase);attempted=true;
            filter=patch(base+profile->filter,filterPro,sizeof filterPro,reinterpret_cast<void*>(&Filter),&originalFilter);
            if(filter)die=patch(base+profile->death,diePro,sizeof diePro,reinterpret_cast<void*>(&Die),&originalDie);
        }
    }
    if(filter && die)outpost_content::Configure(module);
    ready.store(filter && die,std::memory_order_release);
    LOG("outposts: native guard=%d spawn hook=%d final-death hook=%d",int(verified),int(filter),int(die));
    ReleaseSRWLockExclusive(&installLock);return filter && die;
}
bool Ready(){return ready.load(std::memory_order_acquire);}
int QueryWorld() {
    if(!Ready())return 0;
    uintptr_t world=0,again=0;
    uint8_t field[28]{},check[28]{};
    if(!Read(base+profile->world,world) || !world || (world&3) || world>UINTPTR_MAX-0xe0
        || !Read(world+0xc4,field,sizeof field))return 0;
    uint32_t length=0,capacity=0;std::memcpy(&length,field+20,4);std::memcpy(&capacity,field+24,4);
    if(length!=6 || capacity<length || capacity>MaxEntries)return 0;
    uintptr_t chars=world+0xc8;if(capacity>=16)std::memcpy(&chars,field+4,4);
    char name[7]{};
    if(!Read(chars,name,sizeof name) || !Read(world+0xc4,check,sizeof check) || std::memcmp(field,check,sizeof field)
        || !Read(base+profile->world,again) || again!=world)return 0;
    return !std::memcmp(name,"world1",7)?1:!std::memcmp(name,"world2",7)?2:0;
}
}
