#include "physical_scope_native.h"
#include "log.h"
#include <atomic>
#include <cstring>
#include <initializer_list>
namespace physical_scope_native { namespace {
struct Layout {
 DWORD timestamp, imageSize;
 uintptr_t visibility, getObject, setVisible;
};
constexpr Layout Gog{0x49fb4bf6,0x192a000,0x6c6270,0x50b780,0x50c450};
constexpr Layout Steam{0x4aae9636,0x19e8000,0x6d3b80,0x519770,0x51a440};
constexpr uintptr_t SelectPart=0x9f, SetPart=0xb0, Finish=0xb5;
constexpr uint32_t ScopeHi=0xf1ffce61;
uintptr_t base=0;
void* original=nullptr;
EligibleFn eligible=nullptr;
std::atomic<bool> ready{false},enabled{false};
bool attempted=false;
SRWLOCK mutex=SRWLOCK_INIT;
// Restore only when the game republishes the same live graphic.
struct State {uintptr_t weapon=0,graphics=0;bool applied=false;};
State tracked[16]{};
std::atomic<unsigned> outstanding{0};
State* Find(uintptr_t weapon,uintptr_t graphics,bool acquire) {
 State* freeSlot=nullptr;
 for(auto& state:tracked) {
  if(state.weapon==weapon && state.graphics==graphics)return &state;
  if(!state.weapon && !freeSlot)freeSlot=&state;
 }
 if(!acquire || !freeSlot)return nullptr;
 *freeSlot={weapon,graphics,false};
 outstanding.fetch_add(1,std::memory_order_relaxed);return freeSlot;
}
using GetObjectFn=uint8_t*(__thiscall*)(void*,unsigned);
using SetVisibleFn=bool(__thiscall*)(void*,unsigned,bool);
GetObjectFn getObject=nullptr;
SetVisibleFn setVisible=nullptr;
bool Read(uintptr_t at,void* out,size_t size) {
 SIZE_T got=0;return at && size && at<=UINTPTR_MAX-size
  && ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(at),out,size,&got) && got==size;
}
template<class T>bool Read(uintptr_t at,T& out){return Read(at,&out,sizeof out);}
template<size_t N>bool Match(uintptr_t rva,const uint8_t(&expected)[N]) {
 uint8_t found[N];return Read(base+rva,found,N)&&!std::memcmp(found,expected,N);
}
void __cdecl Visibility(uintptr_t weapon,uintptr_t graphics,uintptr_t part,uint32_t* visible) {
 uint32_t name=0;
 if(ready.load(std::memory_order_acquire)&&enabled.load(std::memory_order_acquire)
  &&eligible&&eligible(weapon,graphics)&&part<=UINTPTR_MAX-12&&Read(part+12,name) && *visible!=uint32_t(name!=ScopeHi))
 {
  AcquireSRWLockExclusive(&mutex);
  if(enabled.load(std::memory_order_acquire) && Find(weapon,graphics,true))*visible=name!=ScopeHi;
  ReleaseSRWLockExclusive(&mutex);
 }
}
void* MakeStub() {
 auto* memory=static_cast<uint8_t*>(VirtualAlloc(nullptr,128,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE));
 if(!memory)return nullptr;uint8_t* q=memory;
 const auto b=[&](uint8_t v){*q++=v;};
 const auto d=[&](uintptr_t v){uint32_t x=uint32_t(v);std::memcpy(q,&x,4);q+=4;};
 b(0x9c);b(0x60);b(0x89);b(0xe5); // flags/GPRs; saved frame
 b(0x81);b(0xec);d(528);b(0x83);b(0xe4);b(0xf0);
 b(0x0f);b(0xae);b(0x04);b(0x24);b(0x89);b(0xe7); // FX save, edi=FX
 b(0x8d);b(0x45);b(0x28);b(0x50); // original ESP+4 = saved frame+40: visibility argument
 b(0xff);b(0x75);b(0x1c); // saved EAX = native object
 b(0xff);b(0x75);b(0x18); // saved ECX = native graphic component
 b(0xff);b(0x75);b(0x08); // saved EBP = native CFCXWeapon
 b(0xe8);d(reinterpret_cast<uintptr_t>(&Visibility)-(reinterpret_cast<uintptr_t>(q)+4));
 b(0x83);b(0xc4);b(0x10);b(0x0f);b(0xae);b(0x0f);
 b(0x89);b(0xec);b(0x61);b(0x9d);b(0xff);b(0x25);d(reinterpret_cast<uintptr_t>(&original));
 DWORD old=0;if(!VirtualProtect(memory,128,PAGE_EXECUTE_READ,&old)){VirtualFree(memory,0,MEM_RELEASE);return nullptr;}
 FlushInstructionCache(GetCurrentProcess(),memory,size_t(q-memory));return memory;
}
void* MakeReplay(const Layout& layout) {
 auto* memory=static_cast<uint8_t*>(VirtualAlloc(nullptr,16,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE));
 if(!memory)return nullptr;
 memory[0]=0xe8;int32_t relative=int32_t((base+layout.setVisible)-(reinterpret_cast<uintptr_t>(memory)+5));
 std::memcpy(memory+1,&relative,4);memory[5]=0xe9;
 relative=int32_t((base+layout.visibility+SetPart+5)-(reinterpret_cast<uintptr_t>(memory)+10));std::memcpy(memory+6,&relative,4);
 DWORD old=0;if(!VirtualProtect(memory,16,PAGE_EXECUTE_READ,&old)){VirtualFree(memory,0,MEM_RELEASE);return nullptr;}
 FlushInstructionCache(GetCurrentProcess(),memory,10);return memory;
}
}
bool Install(HMODULE module,PatchFn patch,EligibleFn match) {
 static_assert(sizeof(void*)==4,"Native scope adapter is x86 only");
 if(attempted)return base==reinterpret_cast<uintptr_t>(module)&&Ready();
 attempted=true;base=reinterpret_cast<uintptr_t>(module);eligible=match;
 IMAGE_DOS_HEADER dos{};IMAGE_NT_HEADERS32 nt{};
 bool header=base&&patch&&match&&Read(base,dos)&&dos.e_magic==IMAGE_DOS_SIGNATURE
  &&dos.e_lfanew>0&&dos.e_lfanew<0x10000&&Read(base+uintptr_t(dos.e_lfanew),nt)
  &&nt.Signature==IMAGE_NT_SIGNATURE&&nt.FileHeader.Machine==IMAGE_FILE_MACHINE_I386
  &&nt.OptionalHeader.Magic==IMAGE_NT_OPTIONAL_HDR32_MAGIC;
 const Layout* layout=nullptr;
 for(const auto* candidate:{&Gog,&Steam})
  if(header && nt.FileHeader.TimeDateStamp==candidate->timestamp && nt.OptionalHeader.SizeOfImage==candidate->imageSize)
   layout=candidate;
 if(!layout)return false;
 const auto site=layout->visibility+SetPart;
 uint8_t call[5]={0xe8};
 const int32_t relative=int32_t(layout->setVisible-(site+5));
 std::memcpy(call+1,&relative,sizeof relative);
 // All proof windows are relative instructions or field operations; no absolute
 // image addresses are assumed inside the guards.
 const uint8_t entry[]={0x53,0x8b,0x5c,0x24,0x08,0x55,0x8b,0xe9,0x38,0x9d,0x84,0,0,0};
 const uint8_t select[]={0x39,0x48,0x0c,0x8b,0xcf,0x75,0x03,0x53,0xeb,0x06,0x84,0xdb,0x0f,0x94,0xc2,0x52,0x56};
 const uint8_t finish[]={0x83,0xc6,0x01,0x3b,0x77,0x34,0x7c,0xb6,0x5f,0x5e,0x88,0x9d,0x84,0,0,0,0x5d,0x5b,0xc2,0x04,0};
 const uint8_t get[]={0x8b,0x44,0x24,0x04,0x3b,0x41,0x34,0x73,0x09,0x8b,0x49,0x30,0x8b,0x04,0x81,0xc2,0x04,0x00};
 const uint8_t set[]={0x8b,0x44,0x24,0x04,0x56,0x57,0x50,0x8b,0xf9,0xe8,0xf2,0xfd,0xff,0xff};
 bool ok=Match(layout->visibility,entry)&&Match(layout->visibility+SelectPart,select)&&Match(site,call)
  &&Match(layout->visibility+Finish,finish)&&Match(layout->getObject,get)&&Match(layout->setVisible,set);
 original=ok?MakeReplay(*layout):nullptr;auto hook=original?MakeStub():nullptr;void* unused=nullptr;
 // The shared patcher copies bytes without relocating relative CALLs. Replay
 // this call explicitly; never execute its generic copied trampoline.
 ok=ok&&hook&&patch(base+site,call,sizeof call,hook,&unused);
 if(ok){getObject=reinterpret_cast<GetObjectFn>(base+layout->getObject);setVisible=reinterpret_cast<SetVisibleFn>(base+layout->setVisible);}
 ready.store(ok,std::memory_order_release);LOG("physical scopes: native visibility ready=%d",ok?1:0);return ok;
}
bool Ready(){return ready.load(std::memory_order_acquire);}
bool CanTrack(uintptr_t weapon,uintptr_t graphics) {
 if(!weapon||!graphics)return false;
 AcquireSRWLockShared(&mutex);
 bool available=false;
 for(const auto& state:tracked)if(!state.weapon || (state.weapon==weapon && state.graphics==graphics)){available=true;break;}
 ReleaseSRWLockShared(&mutex);
 return available;
}
void Enable(bool value){enabled.store(value,std::memory_order_release);}
bool Enabled(){return Ready()&&enabled.load(std::memory_order_acquire);}
void Maintain(uintptr_t weapon,uintptr_t graphics) {
 if(!Ready() || (!Enabled()&&!outstanding.load(std::memory_order_relaxed))
  || !weapon || !graphics || !eligible || !eligible(weapon,graphics))return;
 uint8_t zoom=0;unsigned count=0;
 if(weapon>UINTPTR_MAX-0x84||graphics>UINTPTR_MAX-0x34||!Read(weapon+0x84,zoom)
  ||!Read(graphics+0x34,count)||!count||count>64)return;
 bool apply=false;
 AcquireSRWLockExclusive(&mutex);
 const bool physical=Enabled();
 // The native hip state already shows the physical frame. Release its slot on
 // lowering the gun so ordinary weapon changes leave no restoration work.
 const bool overrideZoom=physical && zoom!=0;
 if(State* state=Find(weapon,graphics,overrideZoom)) {
  apply=zoom!=0 && (!physical || !state->applied);
  if(overrideZoom){state->applied=true;}
  else{*state={};outstanding.fetch_sub(1,std::memory_order_relaxed);}
 }
 ReleaseSRWLockExclusive(&mutex);
 if(!apply)return;
 // Run only on this owned graphic's native publication path. This changes
 // object visibility using its own native setter, never the weapon zoom flag.
 for(unsigned i=0;i<count;++i) {
  auto* part=getObject(reinterpret_cast<void*>(graphics),i);uint32_t name=0;
  if(!part||!Read(reinterpret_cast<uintptr_t>(part)+12,name))continue;
  const bool high=physical?false:zoom!=0;
  setVisible(reinterpret_cast<void*>(graphics),i,name==ScopeHi?high:!high);
 }
}
}
