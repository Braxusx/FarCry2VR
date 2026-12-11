// Actual GOG/Steam visibility loop/setter, synthetic graphics only; no game startup.
#include "physical_scope_native.h"
#include <array>
#include <vector>
#include <cassert>
#include <cstdio>
#include <cstdarg>
#include <cstring>
void LogWrite(const char* fmt,...){va_list a;va_start(a,fmt);std::vprintf(fmt,a);va_end(a);std::puts("");}
volatile bool g_diagLog=false;
#include "../src/physical_scope_native.cpp"
struct Code {
 std::vector<uint8_t> v;
 void b(uint8_t a){v.push_back(a);}void d(uintptr_t a){uint32_t x=uint32_t(a);auto* p=(uint8_t*)&x;v.insert(v.end(),p,p+4);}
 void s(std::initializer_list<uint8_t> a){v.insert(v.end(),a.begin(),a.end());}
 void* Make(){auto* p=(uint8_t*)VirtualAlloc(nullptr,v.size(),MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE);assert(p);
  memcpy(p,v.data(),v.size());DWORD old;assert(VirtualProtect(p,v.size(),PAGE_EXECUTE_READ,&old));FlushInstructionCache(GetCurrentProcess(),p,v.size());return p;}
};
template<size_t N>struct Block {
 std::array<uint8_t,N> b{};uintptr_t at(){return (uintptr_t)b.data();}
 template<class T>void put(size_t off,T a){assert(off+sizeof a<=N);memcpy(b.data()+off,&a,sizeof a);}
};
static Block<0x90> weapon;static Block<0x1c4> graphics;static Block<0x38> parts[3];static uintptr_t list[3];
static uintptr_t moduleBase=0,visibilityEntry=0,setter=0;static bool allow=true,failPatch=false;static unsigned checks=0,patches=0;
struct Snapshot {uint32_t regs[8]{},flags=0;alignas(16)uint8_t fx[512]{};};
static Snapshot before,after;
static bool Eligible(uintptr_t w,uintptr_t g){++checks;
 __asm__ __volatile__("pxor %%xmm0,%%xmm0\n\tfld1\n\tfstp %%st(0)":::"xmm0");
 return allow&&w==weapon.at()&&g==graphics.at();}
static void SnapshotCode(Code& c,Snapshot& out){
 for(unsigned r=0;r<8;++r){c.s({0x89,uint8_t(0x05|(r<<3))});c.d((uintptr_t)&out.regs[r]);}
 c.s({0x9c,0x8f,0x05});c.d((uintptr_t)&out.flags);c.s({0x0f,0xae,0x05});c.d((uintptr_t)out.fx);
}
static void* replay=nullptr;static void* stub=nullptr;
static bool Patch(uintptr_t address,const uint8_t* bytes,size_t count,void* hook,void** out){
 ++patches;assert(address==moduleBase+visibilityEntry+0xb0&&count==5&&!memcmp((void*)address,bytes,count));
 if(failPatch)return false;
 // Deliberately match main's unrelocated trampoline behavior. Production must
 // ignore this copy and use its own explicitly relocated original-call replay.
 Code generic;generic.v.insert(generic.v.end(),bytes,bytes+count);*out=generic.Make();
 replay=physical_scope_native::original;stub=hook;
 const auto* r=(const uint8_t*)replay;int32_t d=0;memcpy(&d,r+1,4);
 assert(r[0]==0xe8 && (uintptr_t)r+5+d==moduleBase+setter);
 memcpy(&d,r+6,4);assert(r[5]==0xe9 && (uintptr_t)r+10+d==address+5);
 Code a;SnapshotCode(a,after);a.s({0xff,0x25});a.d((uintptr_t)&replay);physical_scope_native::original=a.Make();
 Code b;SnapshotCode(b,before);b.s({0xff,0x25});b.d((uintptr_t)&stub);auto* wrapped=b.Make();
 DWORD old;assert(VirtualProtect((void*)address,5,PAGE_EXECUTE_READWRITE,&old));
 *(uint8_t*)address=0xe9;d=int32_t((uintptr_t)wrapped-(address+5));memcpy((void*)(address+1),&d,4);
 assert(VirtualProtect((void*)address,5,old,&old));FlushInstructionCache(GetCurrentProcess(),(void*)address,5);return true;
}
using RunFn=void(__cdecl*)();
static RunFn Harness(bool zoom){
 Code finish;finish.s({0x61,0x9d,0xc3});const auto done=finish.Make();
 Code c;c.s({0x9c,0x60});c.b(0x68);c.d(zoom?1:0);c.b(0x68);c.d((uintptr_t)done);
 // Stack consumed by the original ShowHiResScope epilogue and RET 4.
 for(unsigned i=0;i<4;++i){c.b(0x68);c.d(0x12340000+i);}
 c.b(0xbd);c.d(weapon.at());c.b(0xbf);c.d(graphics.at());c.b(0xbb);c.d(zoom?1:0);c.b(0xbe);c.d(0);
 c.b(0xb8);c.d(moduleBase+visibilityEntry+0x73);c.s({0xff,0xe0});return (RunFn)c.Make();
}
static void Check(RunFn run,bool zoom,bool physical){
 for(auto& p:parts)p.b[0x30]=0x7f;before={};after={};checks=0;run();
 assert(parts[0].b[0x30]==uint8_t(physical?1:!zoom));
 assert(parts[1].b[0x30]==uint8_t(physical?0:zoom));
 assert(parts[2].b[0x30]==uint8_t(physical?1:!zoom));
 assert(weapon.b[0x84]==uint8_t(zoom)); // native zoom state is untouched
 assert(!memcmp(before.regs,after.regs,sizeof before.regs)&&before.flags==after.flags);
 assert(!memcmp(before.fx,after.fx,sizeof before.fx));
}
int wmain(int argc,wchar_t** argv){
 assert(argc>=2);auto module=LoadLibraryExW(argv[1],nullptr,DONT_RESOLVE_DLL_REFERENCES);assert(module);moduleBase=(uintptr_t)module;
 auto* dos=(const IMAGE_DOS_HEADER*)module;
 auto* nt=(const IMAGE_NT_HEADERS32*)(moduleBase+dos->e_lfanew);
 if(nt->FileHeader.TimeDateStamp==0x49fb4bf6){visibilityEntry=0x6c6270;setter=0x50c450;}
 else if(nt->FileHeader.TimeDateStamp==0x4aae9636){visibilityEntry=0x6d3b80;setter=0x51a440;}
 if(argc>2 && !wcscmp(argv[2],L"unsupported")){
  // Exercise an unknown layout using this process's private mapped image.
  DWORD old;
  auto* timestamp=const_cast<DWORD*>(&nt->FileHeader.TimeDateStamp);
  assert(VirtualProtect(timestamp,sizeof(*timestamp),PAGE_READWRITE,&old));
  *timestamp=0;
  assert(VirtualProtect(timestamp,sizeof(*timestamp),old,&old));
  assert(!physical_scope_native::Install(module,Patch,Eligible)&&!patches&&!physical_scope_native::Ready());
  puts("PASS: unsupported edition leaves native visibility untouched");return 0;
 }
 if(argc>2 && !wcscmp(argv[2],L"bad")){
  DWORD old;auto* p=(uint8_t*)(moduleBase+visibilityEntry+0xbf);assert(VirtualProtect(p,1,PAGE_READWRITE,&old));*p^=1;
  assert(!physical_scope_native::Install(module,Patch,Eligible)&&!patches);
  puts("PASS: modified native zoom-state seam rejected before patching");return 0;
 }
 if(argc>2 && !wcscmp(argv[2],L"failure")){
  failPatch=true;assert(!physical_scope_native::Install(module,Patch,Eligible)&&patches==1);
  physical_scope_native::Enable(true);uint32_t visible=1;physical_scope_native::Visibility(weapon.at(),graphics.at(),parts[1].at(),&visible);
  assert(visible==1&&!checks&&!physical_scope_native::Enabled());puts("PASS: failed visibility patch stays native-only");return 0;
 }
 assert(physical_scope_native::Install(module,Patch,Eligible)&&physical_scope_native::Ready());
 for(int i=0;i<3;++i)list[i]=parts[i].at();graphics.put<uintptr_t>(0x30,(uintptr_t)list);graphics.put<unsigned>(0x34,3);
 graphics.put<unsigned>(0x1c0,1); // initialized native cache; no engine/entity calls
 parts[0].put<uint32_t>(0xc,0x42acfe7d);parts[1].put<uint32_t>(0xc,0xf1ffce61);parts[2].put<uint32_t>(0xc,0x12345678);
 const auto zoom=Harness(true),hip=Harness(false);
 for(bool active:{false,true})for(bool accepted:{false,true}){
  physical_scope_native::Enable(active);allow=accepted;Check(zoom,true,active&&accepted);Check(hip,false,active&&accepted);
 }
 allow=true;physical_scope_native::Enable(true);Check(zoom,true,true);
 physical_scope_native::Maintain(weapon.at(),graphics.at());
 // Disable while native zoom is already true: restore SCOPE_HI without changing
 // the native zoom state. Reenable without another native ADS edge restores FRAME.
 physical_scope_native::Enable(false);physical_scope_native::Maintain(weapon.at(),graphics.at());
 assert(!parts[0].b[0x30]&&parts[1].b[0x30]&&!parts[2].b[0x30]&&weapon.b[0x84]);
 physical_scope_native::Enable(true);physical_scope_native::Maintain(weapon.at(),graphics.at());
 assert(parts[0].b[0x30]&&!parts[1].b[0x30]&&parts[2].b[0x30]&&weapon.b[0x84]);
 parts[2].b[0x30]=0;physical_scope_native::Maintain(weapon.at(),graphics.at());assert(!parts[2].b[0x30]); // no repeated overwrite of reload visibility
 // Lowering the sight releases its native graphics slot without fetching a
 // stale dropped weapon. The untouched off path does not even inspect owners.
 Check(hip,false,true);physical_scope_native::Maintain(weapon.at(),graphics.at());
 assert(!physical_scope_native::outstanding.load());
 physical_scope_native::Enable(false);const auto calls=checks;
 physical_scope_native::Maintain(weapon.at(),graphics.at());assert(checks==calls);
 // Capacity exhaustion must keep the normal panel until the same live owner returns.
 for(uintptr_t i=1;i<=16;++i)assert(physical_scope_native::Find(i,i,true));
 assert(!physical_scope_native::CanTrack(17,17)&&physical_scope_native::CanTrack(16,16));
 assert(!physical_scope_native::Find(17,17,true));
 puts("PASS: actual native visibility loop and setter, explicit CALL relocation, all parts, zoom state, GPR/EFLAGS/FX, eligibility and renderer failure/recovery");return 0;
}
