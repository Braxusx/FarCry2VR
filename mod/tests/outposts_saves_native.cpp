// Real retail bytes are mapped without invoking its entry point. Only synthetic
// objects and mock original functions are executed; no save/game file is changed.
#include "outposts_saves_native.h"
#include "outpost_engine_profile.h"
#include <array>
#include <cassert>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

void LogWrite(const char* fmt,...){va_list a;va_start(a,fmt);std::vprintf(fmt,a);va_end(a);std::puts("");}
volatile bool g_diagLog=false;
template<size_t N> struct Block {
    alignas(4) std::array<unsigned char,N> data{};
    uintptr_t address()const{return reinterpret_cast<uintptr_t>(data.data());}
    void word(size_t offset,uintptr_t value){assert(offset+4<=N);std::memcpy(data.data()+offset,&value,4);}
    void string(size_t offset,const std::string& value){
        assert(offset+0x1c<=N);std::memset(data.data()+offset,0,0x1c);
        word(offset+0x14,value.size());word(offset+0x18,value.size()<16?15:value.size());
        if(value.size()<16)std::memcpy(data.data()+offset+4,value.c_str(),value.size()+1);
        else word(offset+4,reinterpret_cast<uintptr_t>(value.c_str()));
    }
};
using VoidFn=void(__fastcall*)(void*,void*);
using LoadFn=bool(__fastcall*)(void*,void*);
static uintptr_t moduleBase,expectedFile;
static VoidFn workerHook,newGameHook;
static LoadFn captureHook,loadHook;
static int patches=0,failAt=0,nativeCapture=0,nativeWorker=0,nativeLoad=0,captures=0,completions=0,loads=0,results=0;
static uint32_t writeStatus=1;
static bool observing=true,reenter=false;
static int contested=0;
static bool loadAccepted=true,lastSuccess=false,lastAccepted=false,captureAccepted=true;
static int nativeNewGame=0,newGames=0;
static int invalidCompletions=0,invalidLoads=0;
static std::string lastPath;
static std::vector<char> order;
bool __fastcall NativeCapture(void*,void* edx){assert(edx==reinterpret_cast<void*>(17));++nativeCapture;order.push_back('N');return captureAccepted;}
void __fastcall NativeWorker(void* worker,void* edx){
    assert(edx==reinterpret_cast<void*>(17));++nativeWorker;order.push_back('W');
    if(reenter){reenter=false;workerHook(worker,edx);}
    std::memcpy(static_cast<char*>(worker)+0xe0,&writeStatus,4);
}
bool __fastcall NativeLoad(void*,void* edx){assert(edx==reinterpret_cast<void*>(17));++nativeLoad;order.push_back('L');return loadAccepted;}
void __fastcall NativeNewGame(void*,void* edx){assert(edx==reinterpret_cast<void*>(17));++nativeNewGame;order.push_back('G');}
const outpost_engine::Profile* profile=nullptr;
bool Patch(uintptr_t at,const uint8_t* expected,size_t n,void* hook,void** original){
    ++patches;assert(n==6 && !std::memcmp(reinterpret_cast<void*>(at),expected,n));
    if(patches==failAt)return false;
    if(at==moduleBase+profile->capture){captureHook=reinterpret_cast<LoadFn>(hook);*original=reinterpret_cast<void*>(&NativeCapture);}
    else if(at==moduleBase+profile->worker){workerHook=reinterpret_cast<VoidFn>(hook);*original=reinterpret_cast<void*>(&NativeWorker);}
    else if(at==moduleBase+profile->load){loadHook=reinterpret_cast<LoadFn>(hook);*original=reinterpret_cast<void*>(&NativeLoad);}
    else if(at==moduleBase+profile->newGame){newGameHook=reinterpret_cast<VoidFn>(hook);*original=reinterpret_cast<void*>(&NativeNewGame);}
    else assert(false);
    return true;
}
void Captured(uintptr_t file){assert(file==expectedFile);++captures;order.push_back('C');}
void Completed(uintptr_t file,const char* path,bool success){assert(file==expectedFile);++completions;lastPath=path?path:"";lastSuccess=success;order.push_back('D');if(!outposts_saves_native::WriteIsUncontested())++contested;if(!path){assert(!success);++invalidCompletions;}}
uint64_t Loading(const char* path){++loads;lastPath=path?path:"";order.push_back('S');if(!path)++invalidLoads;return 15ull<<32|loads;}
void Result(uint64_t token,bool accepted){assert(token==(15ull<<32|loads));++results;lastAccepted=accepted;order.push_back('R');}
void NewGame(){++newGames;order.push_back('B');}
int wmain(int argc,wchar_t** argv){
    assert(argc>=2);
    auto module=LoadLibraryExW(argv[1],nullptr,DONT_RESOLVE_DLL_REFERENCES);assert(module);
    moduleBase=reinterpret_cast<uintptr_t>(module);
    profile=gameaddr::Detect()==gameaddr::Steam ? &outpost_engine::Steam : &outpost_engine::Gog;
    outposts_saves_native::Callbacks callbacks{Captured,Completed,Loading,Result,NewGame,[]{return observing;}};
    Block<0x78> file;Block<0x104> worker;Block<0x148> service;
    expectedFile=file.address();file.word(0,moduleBase+profile->campaignVtable);
    std::string name="Saved Games\\1234567890.sav",empty,root="C:\\Synthetic FC2\\",overrideRoot="D:\\Alternate\\";
    file.string(0x10,name);file.string(0x2c,empty);
    worker.word(0xe4,file.address());worker.string(0xe8,root);
    service.word(0x44,file.address());service.string(0x68,root);
    if(argc==3 && std::wcscmp(argv[2],L"unsupported")==0){
        assert(!outposts_saves_native::Install(module,callbacks,Patch) && patches==0);
        std::puts("Unsupported edition rejected before any patch");return 0;
    }
    if(argc==3 && std::wcscmp(argv[2],L"bad")==0){
        auto* instruction=reinterpret_cast<unsigned char*>(moduleBase+profile->worker+0xe3);DWORD protection=0;
        assert(VirtualProtect(instruction,1,PAGE_EXECUTE_READWRITE,&protection));*instruction^=1;
        assert(!outposts_saves_native::Install(module,callbacks,Patch) && !outposts_saves_native::Ready() && patches==0);
        std::puts("Modified native save result guard rejected");return 0;
    }
    if(argc==3 && std::wcscmp(argv[2],L"partial")==0){
        failAt=2;assert(!outposts_saves_native::Install(module,callbacks,Patch) && !outposts_saves_native::Ready());
        assert(captureHook && patches==2);captureHook(file.data.data(),reinterpret_cast<void*>(17));
        assert(nativeCapture==1 && captures==0);
        assert(!outposts_saves_native::Install(module,callbacks,Patch) && patches==2);
        std::puts("Partial save hook install preserves native calls and disables callbacks");return 0;
    }
    assert(outposts_saves_native::Install(module,callbacks,Patch) && outposts_saves_native::Ready() && patches==4);
    assert(outposts_saves_native::Install(module,callbacks,Patch) && patches==4);
    assert(captureHook(file.data.data(),reinterpret_cast<void*>(17)));assert(nativeCapture==1 && captures==1 && order==std::vector<char>({'C','N'}));
    captureAccepted=false;assert(!captureHook(file.data.data(),reinterpret_cast<void*>(17)));assert(nativeCapture==2 && captures==2 && completions==1 && invalidCompletions==1);
    completions=invalidCompletions=contested=0;
    order.clear();workerHook(worker.data.data(),reinterpret_cast<void*>(17));
    assert(nativeWorker==1 && completions==1 && lastSuccess && lastPath==root+name && order==std::vector<char>({'W','D'}));
    writeStatus=12;workerHook(worker.data.data(),reinterpret_cast<void*>(17));assert(nativeWorker==2 && completions==2 && !lastSuccess);
    writeStatus=0;workerHook(worker.data.data(),reinterpret_cast<void*>(17));assert(!lastSuccess);
    writeStatus=1;file.string(0x2c,overrideRoot);workerHook(worker.data.data(),reinterpret_cast<void*>(17));assert(lastPath==overrideRoot+name);
    order.clear();assert(loadHook(service.data.data(),reinterpret_cast<void*>(17)));
    assert(loads==1 && results==1 && lastAccepted && lastPath==overrideRoot+name && order==std::vector<char>({'S','L','R'}));
    loadAccepted=false;assert(!loadHook(service.data.data(),reinterpret_cast<void*>(17)));assert(loads==2 && results==2 && !lastAccepted);
    // Mixed SSO representations, including an inline filename and a heap root.
    std::string shortName="a.sav";file.string(0x10,shortName);file.string(0x2c,empty);
    workerHook(worker.data.data(),reinterpret_cast<void*>(17));assert(lastPath==root+shortName);
    const int goodCompletions=completions,goodLoads=loads,goodCaptures=captures;
    // An unrelated map gamefile must never acquire campaign metadata.
    file.word(0,moduleBase+profile->campaignVtable+4);captureHook(file.data.data(),reinterpret_cast<void*>(17));
    workerHook(worker.data.data(),reinterpret_cast<void*>(17));loadHook(service.data.data(),reinterpret_cast<void*>(17));
    assert(completions==goodCompletions+1 && loads==goodLoads+1 && captures==goodCaptures && invalidCompletions==1 && invalidLoads==1);
    file.word(0,moduleBase+profile->campaignVtable);
    // Malformed inline length, unreadable heap data, embedded NUL, and overflow.
    file.word(0x10+0x14,16);workerHook(worker.data.data(),reinterpret_cast<void*>(17));
    file.string(0x10,name);file.word(0x14,1);workerHook(worker.data.data(),reinterpret_cast<void*>(17));
    std::string broken("a\0b.sav",7);file.string(0x10,broken);workerHook(worker.data.data(),reinterpret_cast<void*>(17));
    std::string huge(1023,'x');file.string(0x10,huge);workerHook(worker.data.data(),reinterpret_cast<void*>(17));
    assert(completions==goodCompletions+5 && invalidCompletions==5);
    file.string(0x10,name);service.word(0x44,1);order.clear();loadHook(service.data.data(),reinterpret_cast<void*>(17));
    assert(loads==goodLoads+2 && invalidLoads==2 && order==std::vector<char>({'S','L','R'}));
    file.string(0x10,"..\\escape.sav");workerHook(worker.data.data(),reinterpret_cast<void*>(17));assert(!lastSuccess && lastPath.empty());
    file.string(0x10,"other.bin");workerHook(worker.data.data(),reinterpret_cast<void*>(17));assert(!lastSuccess && lastPath.empty());
    file.string(0x10,name);reenter=true;workerHook(worker.data.data(),reinterpret_cast<void*>(17));assert(!lastSuccess && contested==2);
    observing=false;captureAccepted=true;
    const int beforeCapture=captures,beforeComplete=completions,beforeWorker=nativeWorker;
    assert(captureHook(file.data.data(),reinterpret_cast<void*>(17)));
    workerHook(worker.data.data(),reinterpret_cast<void*>(17));
    assert(captures==beforeCapture && completions==beforeComplete && nativeWorker==beforeWorker+1);
    order.clear();newGameHook(service.data.data(),reinterpret_cast<void*>(17));
    assert(newGames==1 && nativeNewGame==1 && order==std::vector<char>({'B','G'}));
    std::printf("Save hooks PASS: native capture=%d worker=%d load=%d; campaign callbacks %d/%d/%d; native vtables, SSO, failure and ordering checked\n",
        nativeCapture,nativeWorker,nativeLoad,captures,completions,loads);
    FreeLibrary(module);
}
