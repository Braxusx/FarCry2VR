// Production identity validation against a mapped retail GOG or Steam image.
// Synthetic live objects exercise native seat/handle/wrapper layouts. No game
// code is executed, game files written, or entity methods called.
#include "vehicle_player.h"
#include "gameaddr.h"
#include <array>
#include <cassert>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <thread>
#include <atomic>

void LogWrite(const char* f,...){va_list a;va_start(a,f);std::vprintf(f,a);va_end(a);std::puts("");}
volatile bool g_diagLog=false;
namespace {
template<size_t N> using Bytes=std::array<uint8_t,N>;
template<class T,size_t N> void Put(Bytes<N>& b,size_t at,T value){assert(at+sizeof value<=N);std::memcpy(b.data()+at,&value,sizeof value);}
template<size_t N> uintptr_t Ptr(Bytes<N>& b){return reinterpret_cast<uintptr_t>(b.data());}
struct Owner {alignas(8) Bytes<0x30> entity{};alignas(8) Bytes<0x10> handle{};};
void InitOwner(Owner& o,uint64_t id){o={};Put(o.handle,0,id);Put(o.handle,8,1u);Put(o.handle,12,Ptr(o.entity));Put(o.entity,8,id);Put(o.entity,0x2c,Ptr(o.handle));}
uintptr_t base=0;
uintptr_t seatRva=0xd70b0,worldSlot=0x1555da0,wrapperRva=0xddd6c0,implRva=0xddf088;
void SelectLayout(HMODULE) {
    assert(gameaddr::Verified());
    if(gameaddr::Detect()==gameaddr::Steam) {
        seatRva=0xd80a0;worldSlot=0x16066a0;wrapperRva=0xe659b0;implRva=0xe67390;
    } else assert(gameaddr::Detect()==gameaddr::GOG);
}
alignas(8) Bytes<0xe0> world{};
Owner pawnOwner,carOwner,otherOwner;
alignas(8) Bytes<0x20> pawn{},car{},data{};
alignas(8) Bytes<0xa0> seats{};
alignas(8) Bytes<0x60> wrapper{};
alignas(8) Bytes<0x190> impl{};
alignas(8) Bytes<0xe0> havok{};
alignas(8) Bytes<0x110> physics{};
alignas(8) Bytes<4> wrappers{};
vehicle_player::Candidate candidate{};
constexpr uint64_t PawnId=0x123456789abcdef0ull,CarId=0x223456789abcdef0ull;
void World(const char* name){world={};std::memcpy(world.data()+0xc8,name,std::strlen(name)+1);Put(world,0xd8,uint32_t(std::strlen(name)));Put(world,0xdc,15u);}
void Init(){
    pawn={};car={};data={};seats={};wrapper={};impl={};havok={};physics={};wrappers={};
    World("world1");InitOwner(pawnOwner,PawnId);InitOwner(carOwner,CarId);InitOwner(otherOwner,CarId+1);
    Put(pawn,8,Ptr(pawnOwner.handle));Put(car,8,Ptr(carOwner.handle));Put(car,0x10,Ptr(data));
    Put(data,0xc,Ptr(seats));Put(data,0x10,2u);
    // Driver role is deliberately second, proving this is not seat-index zero.
    Put(seats,0x10,2u);Put(seats,0x28,CarId+2);Put(seats,0x30,4u);
    Put(seats,0x60,1u);Put(seats,0x78,PawnId);Put(seats,0x80,4u);
    Put(wrapper,0,base+wrapperRva);Put(wrapper,8,Ptr(carOwner.handle));Put(wrapper,0x54,Ptr(impl));Put(wrapper,0x5c,Ptr(impl));
    Put(impl,0,base+implRva);Put(impl,0x180,Ptr(wrapper));Put(impl,0x184,Ptr(havok));Put(havok,0xd4,Ptr(impl));
    Put(physics,8,Ptr(carOwner.handle));Put(physics,0x60,Ptr(wrappers));Put(physics,0x64,1u);Put(wrappers,0,Ptr(wrapper));
    candidate={Ptr(pawn),Ptr(car),Ptr(carOwner.entity),Ptr(impl),Ptr(havok)};
}
void ChangeByte(uintptr_t at,uint8_t value){DWORD p=0,u=0;assert(VirtualProtect(reinterpret_cast<void*>(at),1,PAGE_EXECUTE_READWRITE,&p));*reinterpret_cast<uint8_t*>(at)=value;assert(VirtualProtect(reinterpret_cast<void*>(at),1,p,&u));}
unsigned checks=0;
bool Publish(const vehicle_player::Candidate& c,uint64_t now){return vehicle_player::PublishCandidate(c,now,vehicle_player::Generation());}
void Good(){assert(Publish(candidate,GetTickCount64()));assert(vehicle_player::IsPublishedHavok(Ptr(havok)));assert(vehicle_player::MatchesWheeledImpl(Ptr(impl)));assert(vehicle_player::MatchesVehiclePhysics(Ptr(physics)));++checks;}
void BadLive(){assert(!vehicle_player::MatchesWheeledImpl(Ptr(impl)));assert(!vehicle_player::MatchesVehiclePhysics(Ptr(physics)));assert(!Publish(candidate,GetTickCount64()));++checks;}
template<class Fn> void Mutation(Fn fn){Init();Good();fn();BadLive();}
}
int wmain(int argc,wchar_t** argv){
    assert(argc>=2);
    void* reserved=nullptr;
    if(argc>2 && !std::wcscmp(argv[2],L"--relocated"))reserved=VirtualAlloc(reinterpret_cast<void*>(0x10000000),0x192a000,MEM_RESERVE,PAGE_NOACCESS);
    auto module=LoadLibraryExW(argv[1],nullptr,DONT_RESOLVE_DLL_REFERENCES);assert(module);base=reinterpret_cast<uintptr_t>(module);if(reserved)assert(base!=0x10000000);
    SelectLayout(module);
    // Byte guard failures reject before the data layout is trusted. A retry
    // with the exact image succeeds; a different module remains rejected.
    const auto original=*reinterpret_cast<uint8_t*>(base+seatRva);
    ChangeByte(base+seatRva,original^1);assert(!vehicle_player::Initialize(module));ChangeByte(base+seatRva,original);
    assert(vehicle_player::Initialize(module));assert(vehicle_player::Initialize(module));assert(!vehicle_player::Initialize(nullptr));
    auto* slot=reinterpret_cast<uintptr_t*>(base+worldSlot);const auto old=*slot;*slot=Ptr(world);
    Init();assert(!vehicle_player::Tracking());assert(!Publish(candidate,GetTickCount64()));
    vehicle_player::SetTracking(true);assert(vehicle_player::Tracking());
    Init();Good();assert(!vehicle_player::MatchesWheeledImpl(Ptr(impl)+4));assert(!vehicle_player::MatchesVehiclePhysics(1));
    // Passenger, turret, AI driver, unoccupied, entry and exit all fail closed.
    Mutation([]{Put(seats,0x78,CarId+1);});
    for(uint32_t status=0;status<8;++status)if(status!=4)Mutation([=]{Put(seats,0x80,status);});
    Mutation([]{Put(seats,0x60,2u);});
    Mutation([]{Put(seats,0x10,1u);}); // earlier driver-role seat owns authority.
    Mutation([]{Put(car,0x14,1u);}); // watercraft.
    Mutation([]{Put(data,0x10,0u);});Mutation([]{Put(data,0x10,33u);});
    Mutation([]{Put(data,0xc,uintptr_t(1));});
    Mutation([]{Put(pawnOwner.handle,0,PawnId+1);});
    Mutation([]{Put(pawnOwner.entity,8,PawnId+1);});
    Mutation([]{Put(pawnOwner.entity,0x2c,Ptr(otherOwner.handle));});
    Mutation([]{Put(carOwner.handle,8,0u);});
    Mutation([]{Put(car,8,Ptr(otherOwner.handle));});
    Mutation([]{Put(wrapper,8,Ptr(otherOwner.handle));}); // mixed vehicle/physics candidate.
    Mutation([]{Put(impl,0,base+implRva+4);});
    Mutation([]{Put(wrapper,0,base+wrapperRva+4);});
    Mutation([]{Put(wrapper,0x54,Ptr(impl)+4);});
    Mutation([]{Put(wrapper,0x5c,Ptr(impl)+4);});
    Mutation([]{Put(impl,0x180,Ptr(wrapper)+4);});
    Mutation([]{Put(impl,0x184,Ptr(havok)+4);});
    Mutation([]{Put(havok,0xd4,Ptr(impl)+4);});
    Mutation([]{World("tmpla");});
    Init();Good();World("world2");assert(!vehicle_player::MatchesWheeledImpl(Ptr(impl)));assert(Publish(candidate,GetTickCount64()));assert(vehicle_player::MatchesWheeledImpl(Ptr(impl)));
    Init();Good();Put(physics,8,Ptr(otherOwner.handle));assert(!vehicle_player::MatchesVehiclePhysics(Ptr(physics)));assert(vehicle_player::MatchesWheeledImpl(Ptr(impl)));
    Init();Good();Put(wrappers,0,Ptr(wrapper)+4);assert(!vehicle_player::MatchesVehiclePhysics(Ptr(physics)));
    Init();Good();Put(physics,0x64,0u);assert(!vehicle_player::MatchesVehiclePhysics(Ptr(physics)));
    Init();Good();Put(physics,0x64,65u);assert(!vehicle_player::MatchesVehiclePhysics(Ptr(physics)));
    Init();Good();vehicle_player::Clear();assert(!vehicle_player::MatchesWheeledImpl(Ptr(impl)));assert(!vehicle_player::MatchesVehiclePhysics(Ptr(physics)));
    Good();assert(!Publish({},GetTickCount64()));assert(!vehicle_player::MatchesWheeledImpl(Ptr(impl)));
    Good();assert(!Publish(candidate,GetTickCount64()+1000));assert(!vehicle_player::MatchesWheeledImpl(Ptr(impl)));
    const auto now=GetTickCount64();assert(now>251);assert(!Publish(candidate,now-251));
    Good();Sleep(270);assert(!vehicle_player::MatchesWheeledImpl(Ptr(impl)));
    // Concurrent same-owner refreshes must not revoke coherent physics reads.
    Good();
    auto retiredGeneration=vehicle_player::Generation();
    vehicle_player::Clear();
    assert(!vehicle_player::PublishCandidate(candidate,GetTickCount64(),retiredGeneration));
    Good();retiredGeneration=vehicle_player::Generation();
    vehicle_player::SetTracking(false);
    assert(!vehicle_player::IsPublishedHavok(Ptr(havok)));
    assert(!vehicle_player::MatchesVehiclePhysics(Ptr(physics)));
    assert(!Publish(candidate,GetTickCount64()));
    vehicle_player::SetTracking(true);
    assert(!vehicle_player::PublishCandidate(candidate,GetTickCount64(),retiredGeneration));
    Good();assert(!vehicle_player::IsPublishedHavok(Ptr(havok)+4));
    std::atomic<bool> run{true};std::thread publisher([&]{while(run.load())assert(Publish(candidate,GetTickCount64()));});
    for(unsigned i=0;i<2000;++i){assert(vehicle_player::MatchesWheeledImpl(Ptr(impl)));assert(vehicle_player::MatchesVehiclePhysics(Ptr(physics)));}
    run=false;publisher.join();vehicle_player::Clear();*slot=old;
    std::printf("PASS vehicle_player: %u ownership/seat cases, 2000 concurrent refresh pairs, build=%d relocated=%d\n",checks,gameaddr::Detect(),int(base!=0x10000000));
    return 0;
}
