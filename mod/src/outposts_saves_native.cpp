#include "outposts_saves_native.h"
#include "outpost_engine_profile.h"
#include "log.h"
#include <atomic>
#include <cstring>

namespace outposts_saves_native {
namespace {
constexpr size_t MaxPath=1024;
static_assert(sizeof(void*)==4);
using VoidFn=void(__fastcall*)(void*,void*);
using LoadFn=bool(__fastcall*)(void*,void*);
uintptr_t base=0;
const outpost_engine::Profile* profile=nullptr;
size_t imageSize=0;
Callbacks callbacks{};
void* originalCapture=nullptr;
void* originalWorker=nullptr;
void* originalLoad=nullptr;
void* originalNewGame=nullptr;
bool attempted=false;
std::atomic<bool> ready{false};
SRWLOCK installLock=SRWLOCK_INIT;
std::atomic<unsigned> workers{0};
std::atomic<uint64_t> workerStarts{0};
thread_local uint64_t completingWorker=0;
bool Observing(){return ready.load(std::memory_order_acquire) && (!callbacks.observing || callbacks.observing());}

bool Read(uintptr_t at,void* output,size_t size) {
    SIZE_T count=0;
    return at && size && at<=UINTPTR_MAX-size
        && ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(at),output,size,&count) && count==size;
}
template<class T> bool Read(uintptr_t at,T& output){return Read(at,&output,sizeof output);}
template<size_t N> bool Match(uintptr_t rva,const uint8_t(&expected)[N]) {
    uint8_t bytes[N];
    return rva<imageSize && N<=imageSize-rva && Read(base+rva,bytes,N) && !std::memcmp(bytes,expected,N);
}
bool Pointer(uintptr_t rva,uintptr_t target) {
    uintptr_t value=0;
    return rva<imageSize && sizeof value<=imageSize-rva && Read(base+rva,value) && value==base+target;
}
bool Campaign(uintptr_t file) {
    uintptr_t vtable=0;
    return file && !(file&3) && file<=UINTPTR_MAX-0x78 && Read(file,vtable) && vtable==base+profile->campaignVtable;
}
// Retail CryStringBase<char>: allocator at+0, union inline[16]/pointer at+4,
// size at+14, capacity at+18. No engine methods are called on these objects.
bool String(uintptr_t object,char (&output)[MaxPath],size_t& length) {
    struct Sso {uint32_t allocator;char data[16];uint32_t size,capacity;} s{};
    static_assert(sizeof(Sso)==0x1c);
    if(!Read(object,s) || s.size>=MaxPath || s.size>s.capacity || s.capacity>0x100000
        || (s.capacity<16 && s.capacity!=15))return false;
    uintptr_t chars=object+4;
    if(s.capacity>=16)std::memcpy(&chars,s.data,4);
    char temporary[MaxPath];
    if(!Read(chars,temporary,size_t(s.size)+1) || temporary[s.size]!=0)return false;
    for(uint32_t i=0;i<s.size;++i)if(static_cast<unsigned char>(temporary[i])<32)return false;
    std::memcpy(output,temporary,size_t(s.size)+1);length=s.size;return true;
}
bool Path(uintptr_t file,uintptr_t defaultRoot,char (&output)[MaxPath]) {
    if(!Campaign(file))return false;
    char name[MaxPath],root[MaxPath];size_t nameSize=0,rootSize=0;
    const uintptr_t descriptor=file+0x10;
    if(!String(descriptor,name,nameSize) || !nameSize || !String(descriptor+0x1c,root,rootSize))return false;
    if(!rootSize && !String(defaultRoot,root,rootSize))return false;
    // Mirror native concatenation exactly. The filename normally includes
    // "Saved Games\\"; the default root comes from the active storage device.
    if(rootSize<3 || rootSize+nameSize>=MaxPath || root[1]!=':' || root[2]!='\\'
        || !((root[0]>='A' && root[0]<='Z') || (root[0]>='a' && root[0]<='z'))
        || root[rootSize-1]!='\\' || name[0]=='\\' || name[0]=='/' || std::strpbrk(name,":*?\"<>|/")
        || nameSize<5 || _stricmp(name+nameSize-4,".sav"))return false;
    for(const char* part=name;part && *part;) {
        const char* end=std::strchr(part,'\\');
        const size_t length=end?size_t(end-part):std::strlen(part);
        if(!length || part[length-1]=='.' || part[length-1]==' ')return false;
        part=end?end+1:nullptr;
    }
    std::memcpy(output,root,rootSize);std::memcpy(output+rootSize,name,nameSize+1);return true;
}
bool __fastcall Capture(void* file,void* edx) {
    const auto at=reinterpret_cast<uintptr_t>(file);
    const bool observed=Observing() && Campaign(at);
    if(observed)callbacks.capture(at);
    const bool success=reinterpret_cast<LoadFn>(originalCapture)(file,edx);
    if(observed && !success)callbacks.completed(at,nullptr,false);
    return success;
}
void __fastcall Worker(void* object,void* edx) {
    const auto at=reinterpret_cast<uintptr_t>(object);
    uintptr_t file=0;char path[MaxPath]{};
    const bool alone=workers.fetch_add(1)==0;
    const uint64_t token=workerStarts.fetch_add(1)+1;
    const bool observed=Observing() && at && at<=UINTPTR_MAX-0x104
        && Read(at+0xe4,file) && file;
    const bool validPath=observed && Path(file,at+0xe8,path);
    reinterpret_cast<VoidFn>(originalWorker)(object,edx);
    uint32_t status=0;
    if(observed && Observing()) {
        const uint64_t previous=completingWorker;
        completingWorker=alone?token:0;
        callbacks.completed(file,validPath?path:nullptr,validPath && WriteIsUncontested() && Read(at+0xe0,status) && status==1);
        completingWorker=previous;
    }
    --workers;
}
bool __fastcall Load(void* service,void* edx) {
    const auto at=reinterpret_cast<uintptr_t>(service);
    uintptr_t file=0;char path[MaxPath]{};
    const bool observed=ready.load(std::memory_order_acquire);
    const bool validPath=observed && at && at<=UINTPTR_MAX-0x144
        && Read(at+0x44,file) && Path(file,at+0x68,path);
    const uint64_t token=observed?callbacks.loading(validPath?path:nullptr):0;
    const bool accepted=reinterpret_cast<LoadFn>(originalLoad)(service,edx);
    if(observed && ready.load(std::memory_order_acquire) && callbacks.loadResult)callbacks.loadResult(token,accepted);
    return accepted;
}
void __fastcall NewGame(void* page,void* edx) {
    if(ready.load(std::memory_order_acquire))callbacks.newGame();
    reinterpret_cast<VoidFn>(originalNewGame)(page,edx);
}
bool Verify() {
    const uint8_t capture[]={0x55,0x8b,0xec,0x83,0xe4,0xf8,0x81,0xec,0x90,0,0,0,0x53,0x55,0x56};
    const uint8_t worker[]={0x83,0xec,0x20,0x53,0x56,0x57,0x8b,0xf9,0x8b,0xb7,0xe4,0,0,0};
    const uint8_t load[]={0x81,0xec,0xec,0x01,0,0,0x56,0x57,0x8b,0xf9,0x8b,0x77,0x44,0x85,0xf6,0x74,0x2a};
    uint8_t writer[]={0x56,0x51,0xe8,0x65,0xc2,0x01,0};
    outpost_engine::SetCallTarget<2>(writer,profile->worker+0xc4,profile->At(0x1e70f0,0x1e9890));
    uint8_t close[]={0x83,0xc4,0x08,0x8a,0xd8,0x56,0x80,0xe3,0x01,0xe8,0xb1,0xaf,0x07,0};
    outpost_engine::SetCallTarget<9>(close,profile->worker+0xd1,profile->At(0x245e50,0x248660));
    const uint8_t result[]={0xf6,0xdb,0x1b,0xdb,0x83,0xe3,0xf5,0x83,0xc3,0x0c,0x83,0x7c,0x24,0x28,0x10,
        0x89,0x9f,0xe0,0,0,0};
    const uint8_t pathPart[]={0x83,0x7e,0x30,0,0x6a,0xff,0x8d,0x4c,0x24,0x14,0x6a,0,0x74,0x06,
        0x8d,0x56,0x1c,0x52,0xeb,0x07,0x8d,0x87,0xe8,0,0,0,0x50};
    const uint8_t loadType[]={0x83,0x78,0x04,0x02,0x72,0x0b,0x8b,0x40,0x0c,0x3b,0x05};
    const uint8_t captureReturn[]={0xb0,0x01,0x5e,0x5d,0x5b,0x8b,0xe5,0x5d,0xc3};
    const uint8_t newGame[]={0x81,0xec,0x24,0x01,0,0,0x53,0x56,0x57,0x8b,0xf1,0x33,0xdb};
    const uint8_t avatar[]={0x8b,0x86,0x78,0x01,0,0,0x8b,0x80,0xd4,0,0,0,0x6b,0xc0,0x54,
        0x03,0x86,0x80,0x01,0,0};
    uint8_t avatarSet[]={0xe8,0x59,0x63,0xe6,0xff,0x6a,0x01};
    outpost_engine::SetCallTarget<0>(avatarSet,profile->newGame+0x42,profile->At(0x721860,0x72ed00));
    uint8_t waitPlay[]={0xe8,0x27,0x62,0xe6,0xff};
    outpost_engine::SetCallTarget<0>(waitPlay,profile->newGame+0x54,profile->At(0x721740,0x72ebe0));
    uint8_t switchWorld[]={0xe8,0x8e,0x62,0x78,0xff};
    outpost_engine::SetCallTarget<0>(switchWorld,profile->newGame+0x11d,profile->At(0x41870,0x41820));
    const uint8_t newGameCaller[]={0xe8,0x64,0xfe,0xff,0xff};
    const char world[]="world1";char actualWorld[sizeof world]{};
    return Match(profile->capture,capture) && Match(profile->worker,worker) && Match(profile->load,load)
        && Pointer(profile->campaignVtable+8,profile->capture) && Pointer(profile->At(0xda22a4,0xe286ac),profile->worker)
        && Match(profile->worker+0xc4,writer) && Match(profile->worker+0xd1,close) && Match(profile->worker+0xe3,result)
        && Match(profile->worker+0x4f,pathPart) && Match(profile->load+0x2a,loadType) && Pointer(profile->load+0x35,profile->At(0x15995a8,0x164a1c8))
        && Pointer(profile->At(0x7218f5,0x72ed95),profile->campaignVtable) && Match(profile->At(0x72261e,0x72fabe),captureReturn)
        && Match(profile->newGame,newGame) && Match(profile->newGame+0x21,avatar)
        && Match(profile->newGame+0x42,avatarSet) && Match(profile->newGame+0x54,waitPlay) && Match(profile->newGame+0x11d,switchWorld)
        && Match(profile->At(0x8bb657,0x8cbed7),newGameCaller) && Pointer(profile->newGame+0x83,profile->At(0xe0b5a8,0xe939c0)) && Pointer(profile->newGame+0x92,profile->At(0xe0b5a8,0xe939c0))
        && Read(base+profile->At(0xe0b5a8,0xe939c0),actualWorld,sizeof actualWorld) && !std::memcmp(actualWorld,world,sizeof world);
}
}
bool Install(HMODULE module,const Callbacks& requested,PatchFn patch) {
    AcquireSRWLockExclusive(&installLock);
    if(attempted) {
        const bool same=base==reinterpret_cast<uintptr_t>(module) && callbacks.capture==requested.capture
            && callbacks.completed==requested.completed && callbacks.loading==requested.loading
            && callbacks.loadResult==requested.loadResult && callbacks.newGame==requested.newGame && callbacks.observing==requested.observing;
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
    const bool verified=patch && requested.capture && requested.completed && requested.loading && requested.loadResult && requested.newGame
        && profile && gameaddr::Verified() && Verify();
    bool capture=false,worker=false,load=false,newGame=false;
    if(verified) {
        uint8_t a[6],b[6],c[6],d[6];
        if(Read(base+profile->capture,a,sizeof a) && Read(base+profile->worker,b,sizeof b) && Read(base+profile->load,c,sizeof c)
            && Read(base+profile->newGame,d,sizeof d)) {
            callbacks=requested;attempted=true;
            capture=patch(base+profile->capture,a,sizeof a,reinterpret_cast<void*>(&Capture),&originalCapture);
            if(capture)worker=patch(base+profile->worker,b,sizeof b,reinterpret_cast<void*>(&Worker),&originalWorker);
            if(worker)load=patch(base+profile->load,c,sizeof c,reinterpret_cast<void*>(&Load),&originalLoad);
            if(load)newGame=patch(base+profile->newGame,d,sizeof d,reinterpret_cast<void*>(&NewGame),&originalNewGame);
        }
    }
    ready.store(capture && worker && load && newGame,std::memory_order_release);
    LOG("outposts: save guard=%d capture=%d completed=%d selected-load=%d new-game=%d",int(verified),int(capture),int(worker),int(load),int(newGame));
    ReleaseSRWLockExclusive(&installLock);return capture && worker && load && newGame;
}
bool Ready(){return ready.load(std::memory_order_acquire);}
bool WriteIsUncontested(){return completingWorker && workers.load()==1 && workerStarts.load()==completingWorker;}
}
