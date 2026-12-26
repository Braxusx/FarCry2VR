// Executes the actual retail ratio, engine and aerodynamics functions with bounded
// synthetic vehicles. Dunia is mapped without initialization; no game starts.
#include "vehicle_speed.h"
#include "vehicle_player.h"
#include "arms.h"
#include "gameaddr.h"
#include <array>
#include <cassert>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <vector>

void LogWrite(const char* format,...){va_list a;va_start(a,format);std::vprintf(format,a);va_end(a);std::puts("");}
volatile bool g_diagLog=false;
namespace {
bool steam=false;
uintptr_t selectedInstance=0;
uintptr_t Rva(uintptr_t gog,uintptr_t steamRva){return steam?steamRva:gog;}
}
namespace {
uintptr_t selected=0;
bool lease=false;
uint64_t driverSerial=1;
unsigned healthReads=0;
}
namespace vehicle_player {
bool IsPublishedHavok(uintptr_t h){return lease && h==selectedInstance;}
bool MatchesWheeledImpl(uintptr_t impl){return lease && impl==selected;}
DrivingLease CurrentDriver(){
    return lease ? DrivingLease{selectedInstance,selected,driverSerial} : DrivingLease{};
}
}
namespace arms {
bool ReadVehicleHealth(uintptr_t entity,VehicleHealthSample&) {
    assert(lease && entity==selected);
    ++healthReads;
    return false; // The optional diagnostic must not be required for a request.
}
}
namespace {
void CheckNitroRequest() {
    vehicle_speed::NitroSettings settings;
    settings.enabled=true;
    settings.mode=fc2vr::nitro::Activation::UpUp;
    vehicle_speed::SetNitroSettings(settings);
    const auto request=[] {
        for(float y:{0.f,1.f,0.f}) assert(!vehicle_speed::NitroInput(true,false,y).wake);
        return vehicle_speed::NitroInput(true,false,1.f);
    };
    lease=false;
    assert(!request().wake && healthReads==0);
    lease=true;
    if(vehicle_speed::Ready()) {
        assert(request().wake && healthReads==1);
        assert(!vehicle_speed::NitroInput(true,true,0.f).wake);
        assert(request().wake && healthReads==2);
        ++driverSerial;
        assert(!vehicle_speed::NitroInput(true,false,0.f).wake);
    } else {
        assert(!request().wake && healthReads==0);
    }
    vehicle_speed::SetNitroSettings({});
    assert(!request().wake);
}
uintptr_t base=0;unsigned patches=0;bool partial=false;
using RatioFn=float(__fastcall*)(void*,void*,void*,const void*);
using EngineFn=void(__fastcall*)(void*,void*,float,void*,const void*,const void*,float*);
using AeroFn=void(__fastcall*)(void*,void*,float,void*,float*);
using TransmissionFn=void(__fastcall*)(void*,void*,float,void*,void*);
template<size_t N> struct alignas(16) Bytes {
    std::array<uint8_t,N> bytes{};
    void* ptr(){return bytes.data();}
    template<class T> void put(size_t offset,T value){assert(offset+sizeof value<=N);std::memcpy(bytes.data()+offset,&value,sizeof value);}
};
bool Near(float a,float b,float relative=0.00004f){return std::fabs(a-b)<=0.002f+relative*(std::max)(std::fabs(a),std::fabs(b));}
void Change(uintptr_t at,const void* bytes,size_t size) {
    DWORD old=0;assert(VirtualProtect(reinterpret_cast<void*>(at),size,PAGE_EXECUTE_READWRITE,&old));
    std::memcpy(reinterpret_cast<void*>(at),bytes,size);DWORD unused=0;
    FlushInstructionCache(GetCurrentProcess(),reinterpret_cast<void*>(at),size);
    assert(VirtualProtect(reinterpret_cast<void*>(at),size,old,&unused));
}
bool Patch(uintptr_t at,const uint8_t* bytes,size_t n,void* hook,void** original) {
    ++patches;assert(!std::memcmp(reinterpret_cast<void*>(at),bytes,n));
    if(partial && patches==3)return false;
    auto* trampoline=static_cast<uint8_t*>(VirtualAlloc(nullptr,64,MEM_COMMIT|MEM_RESERVE,PAGE_EXECUTE_READWRITE));assert(trampoline);
    std::memcpy(trampoline,bytes,n);trampoline[n]=0xe9;
    int32_t displacement=int32_t(at+n-(reinterpret_cast<uintptr_t>(trampoline)+n+5));std::memcpy(trampoline+n+1,&displacement,4);
    FlushInstructionCache(GetCurrentProcess(),trampoline,n+5);*original=trampoline;
    uint8_t jump[16];assert(n<=sizeof jump);std::memset(jump,0x90,n);jump[0]=0xe9;
    displacement=int32_t(reinterpret_cast<uintptr_t>(hook)-(at+5));std::memcpy(jump+1,&displacement,4);Change(at,jump,n);return true;
}
struct Car {
    Bytes<0xe0> havok;Bytes<0x200> body;Bytes<0x80> data;Bytes<0x300> wheels;
    Bytes<0x34> transmission,engine;Bytes<0x40> aero;
    Bytes<0x20> state,input,engineOut;
    float gears[4]{3,2,1.4f,1};
    float torqueShares[4]{.25f,.25f,.25f,.25f};
    Car() {
        havok.put(0x18,reinterpret_cast<uintptr_t>(body.ptr()));havok.put(0x1c,reinterpret_cast<uintptr_t>(data.ptr()));
        havok.put(0x28,reinterpret_cast<uintptr_t>(engine.ptr()));havok.put(0x2c,reinterpret_cast<uintptr_t>(transmission.ptr()));
        havok.put(0x38,reinterpret_cast<uintptr_t>(aero.ptr()));havok.put(0xd4,uintptr_t(0x12345678));
        havok.put(0x48,reinterpret_cast<uintptr_t>(wheels.ptr()));
        body.put(0xe0,1.f);body.put(0xf4,1.f);body.put(0x108,1.f);body.put(0x19c,1.f/1500.f);
        data.put(0x20,uint8_t(4));data.put(0x38,1.f);data.put(0x40,1.f);
        transmission.put(0,base+Rva(0xe779b4,0xf00384));transmission.put(0x10,8.f);transmission.put(0x18,1.75f);
        transmission.put(0x1c,reinterpret_cast<uintptr_t>(gears));transmission.put(0x20,4u);
        transmission.put(0x08,3500.f);transmission.put(0x0c,6500.f);transmission.put(0x14,.25f);
        transmission.put(0x28,reinterpret_cast<uintptr_t>(torqueShares));transmission.put(0x2c,4u);
        engine.put(0,base+Rva(0xddf7c0,0xe67ab0));engine.put(0x08,1000.f);engine.put(0x0c,5500.f);engine.put(0x10,7500.f);
        engine.put(0x14,500.f);engine.put(0x18,.8f);engine.put(0x1c,.8f);
        engine.put(0x20,.05f);engine.put(0x24,.1f);engine.put(0x28,.3f);engine.put(0x2c,.5f);
        aero.put(0,base+Rva(0xddf7a0,0xe67a90));aero.put(0x08,1.3f);aero.put(0x0c,1.f);aero.put(0x10,.7f);
        aero.put(0x14,-.3f);aero.put(0x28,-5.f);aero.put(0x30,uint8_t(1));
    }
};
struct TransmissionResult {float rpm,torque,clutchSeconds;std::array<float,4> wheels;uint8_t reverse,gear,clutch;};
struct Reference {float speed,mass,ratio,engineTorque,engineRpm,highSpeedZ;std::array<float,8> aero;bool reverse,turned;unsigned gear;float throttle,rpm;TransmissionResult transmission;};
void Setup(Car& c,const Reference& r,float scale=1.f) {
    const float cosine=r.turned?.6f:1.f,sine=r.turned?.8f:0.f;
    c.body.put(0xe0,cosine);c.body.put(0xe4,sine);c.body.put(0xf0,-sine);c.body.put(0xf4,cosine);
    c.body.put(0x1a0,r.speed*scale*cosine);c.body.put(0x1a4,r.speed*scale*sine);
    c.body.put(0x1a8,2.f);c.body.put(0x1ac,0.f);
    c.body.put(0x19c,1.f/r.mass);c.state.put(0x0d,uint8_t(r.reverse));c.state.put(0x0e,uint8_t(r.gear));
    c.state.put(0,r.rpm);c.input.put(0,r.throttle);
}
TransmissionResult RunTransmission(Car& c,const Reference& r,float scale) {
    Bytes<0x20> output;TransmissionResult result{};
    for(unsigned i=0;i<4;++i)c.wheels.put(i*0xc0+0xa0,r.speed*scale/.4f);
    c.havok.put(0xb4,r.engineTorque*scale);c.havok.put(0xb0,uint8_t(r.reverse));
    output.put(0x08,reinterpret_cast<uintptr_t>(result.wheels.data()));output.put(0x0c,uint8_t(4));
    output.put(0x0d,uint8_t(r.reverse));output.put(0x0e,uint8_t(r.gear));
    reinterpret_cast<TransmissionFn>(base+Rva(0xbe72a0,0xbf85a0))(c.transmission.ptr(),nullptr,.016f,c.havok.ptr(),output.ptr());
    std::memcpy(&result.rpm,output.bytes.data(),4);std::memcpy(&result.torque,output.bytes.data()+4,4);
    std::memcpy(&result.clutchSeconds,output.bytes.data()+0x10,4);
    result.reverse=output.bytes[0x0d];result.gear=output.bytes[0x0e];result.clutch=output.bytes[0x0f];return result;
}
}
int wmain(int argc,wchar_t** argv) {
    assert(argc>=2);partial=argc>2 && !std::wcscmp(argv[2],L"--partial");
    void* reserved=nullptr;
    if(argc>2 && !std::wcscmp(argv[2],L"--relocated"))reserved=VirtualAlloc(reinterpret_cast<void*>(0x10000000),0x192a000,MEM_RESERVE,PAGE_NOACCESS);
    const auto module=LoadLibraryExW(argv[1],nullptr,DONT_RESOLVE_DLL_REFERENCES);assert(module);
    base=reinterpret_cast<uintptr_t>(module);assert(gameaddr::Verified());steam=gameaddr::Detect()==gameaddr::Steam;if(reserved)assert(base!=0x10000000);
    const auto ratio=reinterpret_cast<RatioFn>(base+Rva(0xbe7250,0xbf8550));
    const auto engine=reinterpret_cast<EngineFn>(base+Rva(0x4ba9e0,0x4c8100));
    const auto aero=reinterpret_cast<AeroFn>(base+Rva(0x4ba890,0x4c7fb0));
    std::vector<Reference> references;
    Car c;selectedInstance=reinterpret_cast<uintptr_t>(c.havok.ptr());
    for(float mass:{750.f,1500.f,3500.f})for(float speed:{0.f,5.f,16.f,16.66666f,17.f,20.f,30.f})
        for(unsigned gear=0;gear<4;++gear)for(bool reverse:{false,true})for(float throttle:{0.f,.5f,1.f})for(bool turned:{false,true}) {
            Reference r{};r.mass=mass;r.speed=speed;r.gear=gear;r.reverse=reverse;r.turned=turned;r.throttle=throttle;r.rpm=2000.f+gear*1500.f;
            Setup(c,r);r.ratio=ratio(c.transmission.ptr(),nullptr,c.havok.ptr(),c.state.ptr());
            float output[2]{0,0};engine(c.engine.ptr(),nullptr,.016f,c.havok.ptr(),c.input.ptr(),c.state.ptr(),output);
            r.engineTorque=output[0];r.engineRpm=output[1];aero(c.aero.ptr(),nullptr,.016f,c.havok.ptr(),r.aero.data());
            r.transmission=RunTransmission(c,r,1.f);
            Setup(c,r,1.3f);float faster[8]{};aero(c.aero.ptr(),nullptr,.016f,c.havok.ptr(),faster);r.highSpeedZ=faster[2];
            assert(std::isfinite(r.ratio) && std::isfinite(r.engineTorque));for(float f:r.aero)assert(std::isfinite(f));
            references.push_back(r);
        }
    const uint8_t old=*reinterpret_cast<uint8_t*>(base+Rva(0x4ba87e,0x4c7f9e)),bad=old^1;
    Change(base+Rva(0x4ba87e,0x4c7f9e),&bad,1);assert(!vehicle_speed::Install(module,&Patch) && !patches);Change(base+Rva(0x4ba87e,0x4c7f9e),&old,1);
    assert(vehicle_speed::Install(module,&Patch)==!partial && patches==(partial?3u:5u) && vehicle_speed::Ready()==!partial);
    assert(vehicle_speed::Install(module,&Patch)==!partial && patches==(partial?3u:5u));
    // Default-off still forwards native values even with an eligible occupied car.
    selected=0x12345678;lease=true;Setup(c,references.back());
    assert(Near(ratio(c.transmission.ptr(),nullptr,c.havok.ptr(),c.state.ptr()),references.back().ratio));
    unsigned count=0;
    for(int mode=0;mode<4;++mode) {
        selected=mode==1?0x99999999:0x12345678;lease=mode!=2;vehicle_speed::SetEnabled(mode!=3);
        const bool boost=mode==0 && !partial;
        for(const auto& r:references) {
            Setup(c,r,boost?1.3f:1.f);
            const auto originalAero=c.aero.bytes;
            const auto originalTransmission=c.transmission.bytes;
            const float actualRatio=ratio(c.transmission.ptr(),nullptr,c.havok.ptr(),c.state.ptr());
            assert(Near(actualRatio,r.ratio/(boost?1.3f:1.f)));
            float output[2]{};engine(c.engine.ptr(),nullptr,.016f,c.havok.ptr(),c.input.ptr(),c.state.ptr(),output);
            assert(Near(output[0],r.engineTorque*(boost?1.3f:1.f)) && Near(output[1],r.engineRpm));
            // Taller gearing plus torque compensation preserves wheel force at
            // corresponding RPM, including reverse and native engine braking.
            assert(Near(output[0]*actualRatio,r.engineTorque*r.ratio));
            std::array<float,8> forces{};aero(c.aero.ptr(),nullptr,.016f,c.havok.ptr(),forces.data());
            assert(Near(forces[0],r.aero[0]) && Near(forces[1],r.aero[1]));
            for(unsigned i=3;i<8;++i)assert(Near(forces[i],r.aero[i]));
            // Lift and extra gravity match the actual unmodified native
            // calculation at the faster physical speed, including nonzero vz.
            assert(Near(forces[2],boost?r.highSpeedZ:r.aero[2]));
            assert(c.aero.bytes==originalAero && c.transmission.bytes==originalTransmission);
            const auto actualTransmission=RunTransmission(c,r,boost?1.3f:1.f);
            assert(Near(actualTransmission.rpm,r.transmission.rpm));
            assert(Near(actualTransmission.torque,r.transmission.torque));
            assert(Near(actualTransmission.clutchSeconds,r.transmission.clutchSeconds));
            assert(actualTransmission.gear==r.transmission.gear && actualTransmission.reverse==r.transmission.reverse
                && actualTransmission.clutch==r.transmission.clutch);
            for(unsigned i=0;i<4;++i)assert(Near(actualTransmission.wheels[i],r.transmission.wheels[i]));
            ++count;
        }
    }
    // Repeated entry/exit never accumulates or changes shared tuning objects.
    vehicle_speed::SetEnabled(true);selected=0x12345678;
    for(unsigned i=0;i<1000;++i){lease=(i&1)!=0;Setup(c,references.back());const auto before=c.aero.bytes;
        float out[8]{};aero(c.aero.ptr(),nullptr,.016f,c.havok.ptr(),out);assert(c.aero.bytes==before);}
    CheckNitroRequest();
    if(!partial) {
        // Player and AI have separate transmission and engine storage.
        using Setter=void(__fastcall*)(void*,void*,float);
        auto power=reinterpret_cast<Setter>(base+Rva(0x49d0c0,0x4aacf0));
        auto gear=reinterpret_cast<Setter>(base+Rva(0x49d0e0,0x4aad10));
        Car other;
        Bytes<512> ai,driver;
        driver.put(0x40,1.f);driver.put(0x58,1.f);
        selected=uintptr_t(driver.ptr());c.havok.put(0xd4,selected);
        ai.put(0x184,uintptr_t(other.havok.ptr()));ai.put(0x1e0,100.f);ai.put(0x1dc,8.f);
        const auto check=[&](bool burst){
            power(ai.ptr(),nullptr,6.f);gear(ai.ptr(),nullptr,.5f);
            float p=0,g=0;
            memcpy(&p,ai.bytes.data()+0x1c4,4);memcpy(&g,other.transmission.bytes.data()+0x10,4);
            assert(Near(p,burst?100.f:600.f) && Near(g,burst?8.f:4.f));
        };
        vehicle_speed::NitroSettings cfg;cfg.enabled=true;cfg.mode=fc2vr::nitro::Activation::UpUp;
        vehicle_speed::SetNitroSettings(cfg);
        for(float y:{0.f,1.f,0.f,1.f})vehicle_speed::NitroInput(true,false,y);
        check(false); // pending only
        Setup(c,references.front());
        float out[8]{};aero(c.aero.ptr(),nullptr,.016f,c.havok.ptr(),out);
        check(true);
        vehicle_speed::NitroInput(true,true,0.f);
        check(false);
    }
    std::printf("vehicle_speed: %u actual native force/gear/engine/transmission RPM+clutch cases, shared objects unchanged, partial=%d relocated=%d PASS\n",count,int(partial),int(reserved!=nullptr));
}
