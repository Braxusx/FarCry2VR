// Run the retail analog-look and heading integrator on a synthetic player.
// LoadLibraryEx maps the engine read-only from disk without its startup code.
#include "../src/sprint_stick_turn.h"
#include "../src/gameaddr.h"
#include <windows.h>
#include <array>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <limits>

void LogWrite(const char*, ...) {}
volatile bool g_diagLog=false;

template<class T> T& Field(void* object, size_t offset) {
    return *reinterpret_cast<T*>(static_cast<unsigned char*>(object)+offset);
}
static bool Near(float a,float b) { return std::fabs(a-b)<1.0e-6f; }

constexpr float campaignTurn = .2f; // Retail campaign player body tuning in both districts.
struct Frame { float yaw,pitch; };
struct Stick { float x,y,z=0; unsigned size=2; };
using AnalogFn=void(__thiscall*)(void*,const Stick*);
using OwnerFn=void(__thiscall*)(void*);
static const void* localPawn=nullptr;
static bool current=true;
static bool Owns(const void* pawn,float horizontal) {
    return pawn==localPawn && current && std::isfinite(horizontal) && horizontal!=0.f;
}
struct Player {
    alignas(16) std::array<unsigned char,0x40> pawn{},controller{};
    alignas(16) std::array<unsigned char,0x600> data{};
    Player() {
        Field<void*>(controller.data(),0x20)=pawn.data();
        Field<void*>(pawn.data(),0x10)=data.data();
    }
};
class Engine {
    AnalogFn readStick;
    OwnerFn integrate;
    OwnerFn endSprint;
    alignas(16) std::array<unsigned char,0x80> timer{};
    alignas(16) std::array<unsigned char,0xc0> preferences{};
public:
    Engine(uintptr_t base,bool steam) {
        auto rva=[&](uintptr_t gog){return base+gog+(steam?0xaa0:0);};
        readStick=reinterpret_cast<AnalogFn>(rva(0x142e20));
        integrate=reinterpret_cast<OwnerFn>(rva(0x1431a0));
        endSprint=reinterpret_cast<OwnerFn>(rva(0x142bb0));
        *reinterpret_cast<void**>(base+(steam?0x1606360:0x1555a60))=timer.data();
        *reinterpret_cast<void**>(base+(steam?0xfdecc4:0xf2e3c4))=preferences.data();
        Field<float>(preferences.data(),0xa8)=1.25f; // horizontal sensitivity
        Field<float>(preferences.data(),0xac)=.8f;    // independent pitch sensitivity
        Field<float>(preferences.data(),0xb0)=.95f;
    }
    void Time(double dt,bool paused=false) {
        Field<double>(timer.data(),0x38)=dt;
        timer[0x48]=paused;
    }
    Frame Apply(Player& p) const {
        // Put native angles away from the wrap boundary and real script limits.
        const float baseline=1.0f;
        for(auto offset:{0x308,0x30c,0x310}) Field<float>(p.data.data(),offset)=baseline;
        const float prior=Field<float>(p.controller.data(),0x14);
        integrate(p.controller.data());
        assert(Field<float>(p.controller.data(),0x14)==prior);
        return {Field<float>(p.data.data(),0x180)-baseline,Field<float>(p.data.data(),0x178)-baseline};
    }
    Frame Sample(Player& p,float x,bool sprint,float modifier=campaignTurn,bool locked=false) const {
        p.data[0x2d4]=sprint?0x40:0;
        p.controller[0x18]=locked;
        Field<float>(p.data.data(),0xa8)=modifier;
        const Stick sticks{x,.22f};
        readStick(p.controller.data(),&sticks);
        return Apply(p);
    }
    Frame Leave(Player& p) const {
        endSprint(p.controller.data());
        assert(!(p.data[0x2d4]&0x40));
        return Apply(p);
    }
};
static unsigned Exercise(Engine& engine,bool installed) {
    unsigned cases=0;
    Player p;
    localPawn=p.pawn.data();
    for(int hz:{45,72,90,120}) for(float x:{-.95f,-.13f,.13f,.95f}) {
        engine.Time(1./hz);
        const auto walk=engine.Sample(p,x,false);
        assert(std::fabs(walk.yaw)>1e-5f && std::fabs(walk.pitch)>1e-5f);
        for(int repetition=0;repetition<2;++repetition) {
            const auto run=engine.Sample(p,x,true);
            assert(Near(run.pitch,walk.pitch));
            assert(Near(run.yaw,walk.yaw*(installed?1.f:campaignTurn)));
            const auto held=engine.Apply(p);
            assert(Near(run.yaw,held.yaw));
            const auto stopped=engine.Leave(p);
            assert(Near(stopped.yaw,walk.yaw) && Near(stopped.pitch,walk.pitch));
            ++cases;
        }
        assert(Near(engine.Sample(p,x,true,campaignTurn,true).yaw,walk.yaw));
        localPawn=nullptr;
        assert(Near(engine.Sample(p,x,true).yaw,walk.yaw*campaignTurn));
        localPawn=p.pawn.data();current=false;
        assert(Near(engine.Sample(p,x,true).yaw,walk.yaw*campaignTurn));
        current=true;
        assert(Near(engine.Sample(p,0,true).yaw,0));
        engine.Time(1./hz,true);
        const auto paused=engine.Sample(p,x,true);
        assert(Near(paused.yaw,0) && Near(paused.pitch,0));
    }
    engine.Time(1./90);
    const auto walk=engine.Sample(p,.65f,false);
    for(float gain:{-.25f,0.f,1.f,1.25f}) {
        const auto r=engine.Sample(p,.65f,true,gain);
        assert(Near(r.yaw,walk.yaw*gain));
    }
    for(float gain:{.25f,.5f,.7f}) {
        const auto r=engine.Sample(p,.65f,true,gain);
        assert(Near(r.yaw,walk.yaw*(installed?1.f:gain)) && Near(r.pitch,walk.pitch));
    }
    // A corrupt body scalar must never turn a finite stored native rate into NaN.
    engine.Sample(p,.65f,true);
    for(float gain:{std::numeric_limits<float>::quiet_NaN(),std::numeric_limits<float>::infinity()}) {
        Field<float>(p.data.data(),0xa8)=gain;
        assert(Near(engine.Apply(p).yaw,walk.yaw*campaignTurn));
    }
    return cases;
}

int wmain(int argc,wchar_t** argv) {
    assert(argc>=2 && argc<=3);
    const bool mismatch=argc==3 && !std::wcscmp(argv[2],L"mismatch");
    const bool relocated=argc==3 && !std::wcscmp(argv[2],L"relocated");
    const auto reserved=relocated?VirtualAlloc(reinterpret_cast<void*>(0x10000000u),0x2000000,MEM_RESERVE,PAGE_NOACCESS):nullptr;
    assert(!relocated || reserved);
    auto image=LoadLibraryExW(argv[1],nullptr,DONT_RESOLVE_DLL_REFERENCES);
    assert(image && gameaddr::Verified());
    const bool steam=gameaddr::Detect()==gameaddr::Steam;
    auto base=reinterpret_cast<uintptr_t>(image);
    assert(!relocated || base!=0x10000000u);
    auto* yawCall=reinterpret_cast<unsigned char*>(base+(steam?0x143c5f:0x1431bf));
    auto* pitchCall=yawCall-18;
    std::array<unsigned char,5> pitch{},originalYaw{};
    std::memcpy(pitch.data(),pitchCall,pitch.size());
    std::memcpy(originalYaw.data(),yawCall,originalYaw.size());
    assert(pitch[0]==0xe8 && originalYaw[0]==0xe8);
    Engine engine(base,steam);
    const unsigned prior=Exercise(engine,false);
    if(mismatch) {
        DWORD protection=0;
        assert(VirtualProtect(yawCall,5,PAGE_EXECUTE_READWRITE,&protection));
        yawCall[1]^=1;
        const unsigned char altered=yawCall[1];
        assert(VirtualProtect(yawCall,5,protection,&protection));
        assert(!sprint_stick_turn::Install(image,Owns) && yawCall[1]==altered);
    } else {
        assert(sprint_stick_turn::Install(image,Owns));
        assert(std::memcmp(originalYaw.data(),yawCall,originalYaw.size())!=0);
        assert(Exercise(engine,true)==prior);
    }
    assert(!std::memcmp(pitch.data(),pitchCall,pitch.size()));
    std::printf("%s retail native sprint look replay: %u walk/sprint/hold/exit comparisons at 0.2x campaign gain, mismatch=%d relocated=%d\n",
        steam?"Steam":"GOG",prior,mismatch,relocated);
    FreeLibrary(image);
    if(reserved) VirtualFree(reserved,0,MEM_RELEASE);
}
