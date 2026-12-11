// Map one retail GOG or Steam engine without running its entry point. Exercise the actual
// safety adapter against private synthetic pawn/config objects in this process.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "freecam_safety.h"
#include "gameaddr.h"
#include <array>
#include <cassert>
#include <cstdarg>
#include <cstdio>
#include <cstring>

void LogWrite(const char* format,...) {
    va_list args;va_start(args,format);std::vprintf(format,args);va_end(args);std::puts("");
}
volatile bool g_diagLog=false;
template<size_t N> struct Block {
    alignas(4) std::array<unsigned char,N> bytes{};
    uintptr_t address(){return reinterpret_cast<uintptr_t>(bytes.data());}
    void word(size_t at,uintptr_t value){std::memcpy(bytes.data()+at,&value,4);}
    int32_t integer(size_t at){int32_t value;std::memcpy(&value,bytes.data()+at,4);return value;}
};
int wmain(int argc,wchar_t** argv) {
    if(argc!=2)return 2;
    const auto module=LoadLibraryExW(argv[1],nullptr,DONT_RESOLVE_DLL_REFERENCES);
    if(!module)return 3;
    const auto base=reinterpret_cast<uintptr_t>(module);
    assert(freecam_safety::Install(module) && freecam_safety::Ready());
    const bool steam=gameaddr::Detect()==gameaddr::Steam;
    const auto vtable=base+(steam?0xe11000:0xd8ae28);
    auto* slot=reinterpret_cast<uintptr_t*>(base+(steam?0xfdecc4:0xf2e3c4));
    const auto original=*slot;
    Block<0x134> config,replacement;
    config.word(0,vtable);replacement.word(0,vtable);
    Block<0x20> pawn,pawn2,handle,data,data2;
    for(auto* p:{&pawn,&pawn2}) {
        p->word(0,vtable);p->word(8,handle.address());p->word(0x10,data.address());
    }
    *slot=config.address();
    assert(!freecam_safety::Enter(0) && config.integer(0xd0)==0);
    assert(freecam_safety::Enter(pawn.address()) && config.integer(0xd0)==1);
    assert(freecam_safety::Maintain(pawn.address()));
    // The profile can reload its saved zero during a session. Reassert while
    // owned, but restore the original zero when the drone ends.
    config.word(0xd0,0);
    assert(freecam_safety::Maintain(pawn.address()) && config.integer(0xd0)==1);
    freecam_safety::Leave();assert(config.integer(0xd0)==0);
    freecam_safety::Leave();assert(config.integer(0xd0)==0);
    config.word(0xd0,1);
    assert(freecam_safety::Enter(pawn.address()));
    freecam_safety::Leave();assert(config.integer(0xd0)==1); // original cheat preserved
    config.word(0xd0,0);
    assert(freecam_safety::Enter(pawn.address()));
    assert(!freecam_safety::Maintain(pawn2.address()) && config.integer(0xd0)==0);
    assert(!freecam_safety::Maintain(pawn.address())); // cannot silently re-enter
    assert(freecam_safety::Enter(pawn.address()));
    pawn.word(0x10,data2.address());
    assert(!freecam_safety::Maintain(pawn.address()) && config.integer(0xd0)==0);
    pawn.word(0x10,data.address());
    assert(freecam_safety::Enter(pawn.address()));
    assert(!freecam_safety::Maintain(0) && config.integer(0xd0)==0);
    assert(freecam_safety::Enter(pawn.address()));
    *slot=replacement.address();
    assert(!freecam_safety::Maintain(pawn.address()));
    assert(replacement.integer(0xd0)==0); // never leak into a different profile
    assert(config.integer(0xd0)==1); // stale object is deliberately not touched
    config.word(0xd0,0);*slot=config.address();
    config.word(0,vtable+4);
    assert(!freecam_safety::Enter(pawn.address()) && config.integer(0xd0)==0);
    config.word(0,vtable);config.word(0xd0,2);
    assert(!freecam_safety::Enter(pawn.address()) && config.integer(0xd0)==2);
    config.word(0xd0,0);
    // A failed restoration owns its original value until the same object can
    // be written again. No intervening capture may acquire a competing lease.
    auto* delayed=static_cast<Block<0x134>*>(VirtualAlloc(nullptr,4096,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE));
    assert(delayed);
    delayed->word(0,vtable);*slot=delayed->address();
    assert(freecam_safety::Enter(pawn.address()));
    DWORD prior=0;
    assert(VirtualProtect(delayed,4096,PAGE_READONLY,&prior));
    freecam_safety::Leave();
    assert(delayed->integer(0xd0)==1 && !freecam_safety::Ready());
    assert(!freecam_safety::Enter(pawn.address()));
    freecam_safety::RetryRestore();
    assert(delayed->integer(0xd0)==1 && !freecam_safety::Ready());
    assert(VirtualProtect(delayed,4096,PAGE_READWRITE,&prior));
    freecam_safety::RetryRestore();
    assert(delayed->integer(0xd0)==0 && freecam_safety::Ready());
    delayed->word(0xd0,1);
    assert(freecam_safety::Enter(pawn.address()));
    delayed->word(0xd0,0);
    freecam_safety::Leave();
    assert(delayed->integer(0xd0)==1 && freecam_safety::Ready());
    delayed->word(0xd0,0);
    assert(freecam_safety::Enter(pawn.address()));
    delayed->word(0xd0,22); // another owner assigned an unsupported value
    freecam_safety::Leave();
    assert(delayed->integer(0xd0)==22 && freecam_safety::Ready());
    *slot=config.address();
    assert(VirtualFree(delayed,0,MEM_RELEASE));
    // A modified reader must disable the feature even on a recognized image.
    auto* guard=reinterpret_cast<unsigned char*>(base+(steam?0xa050f2:0x9f3d32));const auto byte=*guard;
    DWORD protection=0;assert(VirtualProtect(guard,1,PAGE_EXECUTE_READWRITE,&protection));
    *guard^=1;
    assert(!freecam_safety::Install(module) && !freecam_safety::Ready());
    assert(!freecam_safety::Enter(pawn.address()) && config.integer(0xd0)==0);
    *guard=byte;DWORD unused=0;assert(VirtualProtect(guard,1,protection,&unused));
    assert(freecam_safety::Install(module));
    *slot=original;FreeLibrary(module);
    std::puts("Native freecam safety ownership/restoration regressions passed");
}
