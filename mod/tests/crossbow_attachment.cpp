#include <windows.h>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "../src/common/crossbow_attachment.h"
#include "../src/common/launcher_rig.h"

// Compile the production pointer/ownership/deferred-depth adapter itself.
struct Bone {uint32_t hash;uint8_t pad0[12];float local[16],model[16];int parent;uint8_t locked,pad1[11];};
static_assert(sizeof(Bone)==0xA0 && sizeof(void*)==4);
static uint8_t *g_wGfx=nullptr,*g_wSkel=nullptr,*g_playerGfx=nullptr;
static int g_slot[21]{};static void* currentWeapon=nullptr;static bool g_nearViewport=true;
static void* CurrentWeapon(){return currentWeapon;}
static void Lock(){}static void Unlock(){}
static unsigned depthCalls=0;static uint8_t* depthGraphics=nullptr;
static bool WorldBodyOcclusion(uint8_t* graphics,uint8_t*,const char*){++depthCalls;depthGraphics=graphics;return true;}
static bool trackedCrossbow=true;
static bool CrossbowPresentationEnabled(){return trackedCrossbow;}
#include "../src/arms_gadget_depth.inl"
#define LOG(...) ((void)0)
#define g_curWeapon currentWeapon
static void setVisible(uint8_t* ent,void*,int value){
 auto& flag=*reinterpret_cast<uint32_t*>(ent+0x70);
 flag=(flag&~0x100u)|(value?0x100u:0u);
}
#include "../src/arms_stowed_bolt.inl"
#undef g_curWeapon
#undef LOG
static unsigned checks=0;
static void Check(bool result,const char* name){++checks;if(!result){std::fprintf(stderr,"FAIL %s\n",name);std::exit(1);}}
template<class T>static void Put(uint8_t* base,size_t offset,T value){std::memcpy(base+offset,&value,sizeof value);}
struct Object {
 alignas(16) uint8_t graphics[0x220]{},entity[0x100]{},handle[16]{},attachment[0xD0]{};
 void Init(uint64_t id){Put(graphics,8,handle);Put(entity,8,id);Put(entity,0x2c,handle);Put(entity,0x78,attachment);Put(handle,0,id);Put(handle,8,uint32_t(1));Put(handle,12,entity);}
 void Parent(Object& parent,int bone){Put(attachment,0x18,parent.handle);Put(attachment,0x1C,bone);}
 void Rig(Bone* bones,int count){Put(graphics,0x100,bones);Put(graphics,0x10c,count);}
};
int main(){
 namespace rig=fc2vr::crossbow_attachment;
 Object player,gun,arrow,other,foreign;player.Init(1);gun.Init(2);arrow.Init(3);other.Init(4);foreign.Init(5);
 std::array<Bone,18> bones{};for(int i=0;i<18;++i){bones[i].hash=rig::Hashes[i];bones[i].parent=rig::Parents[i];}
 Bone arrowBone{};arrowBone.hash=0x19f6c13a;arrowBone.parent=-1;
 gun.Rig(bones.data(),18);arrow.Rig(&arrowBone,1);other.Rig(&arrowBone,1);
 gun.Parent(player,81);arrow.Parent(gun,16);other.Parent(foreign,16);
 alignas(16) uint8_t weapon[0x30]{};Put(weapon,8,gun.handle);currentWeapon=weapon;
 g_playerGfx=player.graphics;g_wGfx=gun.graphics;g_wSkel=gun.graphics+0xe0;g_slot[12]=81;g_slot[20]=36;
 Check(HeldCrossbowRig(),"exact current local crossbow");
 trackedCrossbow=false;Check(!LoadedCrossbowRound(arrow.graphics,gun.entity,16),"other held weapons cannot move the bolt");
 trackedCrossbow=true;Check(LoadedCrossbowRound(arrow.graphics,gun.entity,16),"authored loaded arrow socket");
 Check(!LoadedLauncherRound(gun.entity,16),"crossbow never becomes manual launcher");
 for(int i=0;i<18;++i){bones[i].hash^=1;Check(!HeldCrossbowRig(),"each incorrect bone hash rejected");bones[i].hash^=1;
  const int original=bones[i].parent;bones[i].parent=99;Check(!HeldCrossbowRig(),"each incorrect parent rejected");bones[i].parent=original;}
 for(int count:{0,1,17,19,1000000}){gun.Rig(bones.data(),count);Check(!HeldCrossbowRig(),"unsupported rig count rejected");}gun.Rig(bones.data(),18);
 for(int bone=-1;bone<19;++bone)Check(LoadedCrossbowRound(arrow.graphics,gun.entity,bone)==(bone==16),"only exact projectile socket accepted");
 arrow.Parent(gun,17);Check(!LoadedCrossbowRound(arrow.graphics,gun.entity,16),"caller cannot fake native socket");arrow.Parent(gun,16);
 Check(!LoadedCrossbowRound(other.graphics,gun.entity,16),"unrelated projectile rejected by actual parent");
 Check(!LoadedCrossbowRound(arrow.graphics,foreign.entity,16),"foreign requested parent rejected");
 arrow.Parent(foreign,16);Check(!LoadedCrossbowRound(arrow.graphics,gun.entity,16),"detached or foreign projectile rejected");arrow.Parent(gun,16);
 arrowBone.hash^=1;Check(!LoadedCrossbowRound(arrow.graphics,gun.entity,16),"other ammunition model rejected");arrowBone.hash^=1;
 arrowBone.parent=0;Check(!LoadedCrossbowRound(arrow.graphics,gun.entity,16),"invalid arrow root rejected");arrowBone.parent=-1;
 arrow.Rig(&arrowBone,2);Check(!LoadedCrossbowRound(arrow.graphics,gun.entity,16),"multi-bone other attachment rejected");arrow.Rig(&arrowBone,1);
 currentWeapon=nullptr;Check(!HeldCrossbowRig()&&!LoadedCrossbowRound(arrow.graphics,gun.entity,16),"no equipped owner rejected");currentWeapon=weapon;
 Put(weapon,8,foreign.handle);Check(!HeldCrossbowRig(),"switched current weapon rejected");Put(weapon,8,gun.handle);
 gun.Parent(foreign,81);Check(!HeldCrossbowRig(),"NPC-owned crossbow rejected");gun.Parent(player,81);
 gun.Parent(player,36);Check(!HeldCrossbowRig(),"wrong hand attachment rejected");gun.Parent(player,81);
 g_wSkel=foreign.graphics+0xe0;Check(!HeldCrossbowRig(),"stale skeleton pointer rejected");g_wSkel=gun.graphics+0xe0;
 Check(!LoadedCrossbowRound(nullptr,gun.entity,16)&&!LoadedCrossbowRound(arrow.graphics,nullptr,16),"null inputs rejected");
 // Queue only a positively identified bound bolt, then independently recheck
 // its live graph on the native update thread before changing render passes.
 if(LoadedCrossbowRound(arrow.graphics,gun.entity,16))QueueGadgetDepth(arrow.graphics,arrow.entity);
 Check(!VisibleCrossbowRound(gun.entity),"hidden native bolt permits the manual visual");
 Put(arrow.entity,0x70,uint32_t(0x100));
 Check(VisibleCrossbowRound(gun.entity),"visible native bolt owns the rail");
 Check(!VisibleCrossbowRound(foreign.entity),"foreign visible bolt cannot suppress the manual visual");
 UpdateGadgetDepth();Check(depthCalls==1&&depthGraphics==arrow.graphics,"only owned arrow receives world depth");
 arrow.Parent(foreign,16);UpdateGadgetDepth();Check(depthCalls==1,"old queue cannot reach foreign attachment");
 Put(arrow.entity,0x78,static_cast<uint8_t*>(nullptr));UpdateGadgetDepth();Check(depthCalls==1,"released projectile is not touched");
 Put(arrow.entity,0x78,arrow.attachment);arrow.Parent(gun,16);
 Put(arrow.graphics,8,other.handle);UpdateGadgetDepth();Check(depthCalls==1,"reused graphics pointer rejected");Put(arrow.graphics,8,arrow.handle);
 gun.Parent(foreign,81);UpdateGadgetDepth();Check(depthCalls==1,"old queued weapon no longer belongs to local player");gun.Parent(player,81);
 g_nearViewport=false;UpdateGadgetDepth();Check(depthCalls==1,"missing verified native setter fails open");
 uint8_t controller[0x58]{};
 Put(weapon,0x24,controller);Put(controller,0x20,1);
 auto visible=[&]{return bool(*(uint32_t*)(arrow.entity+0x70)&0x100);};
 setVisible(arrow.entity,nullptr,1);
 StowBolt(weapon,gun.entity,true);Check(!visible(),"hidden weapon hides loaded native child");
 StowBolt(weapon,gun.entity,true);
 StowBolt(weapon,gun.entity,false);Check(visible(),"loaded draw restores same child");
 StowBolt(weapon,gun.entity,true);Put(controller,0x20,0);
 StowBolt(weapon,gun.entity,false);Check(!visible(),"empty chamber stays hidden");
 Put(controller,0x20,1);setVisible(arrow.entity,nullptr,1);
 StowBolt(weapon,gun.entity,true);Put(arrow.handle,0,uint64_t(99));
 StowBolt(weapon,gun.entity,false);Check(!visible(),"reused handle is not restored");
 Put(arrow.handle,0,uint64_t(3));setVisible(arrow.entity,nullptr,1);
 StowBolt(weapon,gun.entity,true);arrow.Parent(foreign,16);
 StowBolt(weapon,gun.entity,false);Check(!visible(),"transferred bolt stays untouched");
 arrow.Parent(gun,16);
 StowBolt(weapon,gun.entity,true);StowBolt(weapon,gun.entity,false);
 Check(!visible(),"pre-hidden bolt never restored");
 // Native shot roll + translation must not move the held root. Internal
 // bolt/limb offsets remain animated rather than restoring every saved bone.
 fc2vr::weapons::AttachmentOwner owner{1,2,3,4,5,6,7,81,15,8},live=owner;
 float rest[16]={1,0,0,0,0,1,0,0,0,0,1,0,.02f,.03f,.04f,1};
 float offset[16];int attached=12;
 auto reset=[&] {
  std::memcpy(offset,rest,sizeof rest);offset[12]=.4f;
  for(int i=0;i<18;++i) {
   float rolled[16]={0,1,0,0,-1,0,0,0,0,0,1,0,1,2+float(i)*.01f,3,1};
   std::memcpy(bones[i].model,rolled,sizeof rolled);
  }
 };
 auto anchor=[&](bool enabled,bool held,uint64_t now,uint32_t hash) {
  return rig::AnchorHeld(owner,live,now,2000,enabled,held,attached,hash,offset,rest,bones.data(),18,rest);
 };
 for(int binding : {81,15,12}) {
  reset();attached=binding;
  Check(anchor(true,true,2000,binding==12?0x1630abf4u:0),"held hand/camera/Spine2 attachment anchored");
  Check(attached==81&&!std::memcmp(offset,rest,sizeof rest),"resting hand binding restored");
  Check(!std::memcmp(bones[0].model,rest,sizeof rest),"rolled root restored");
  Check(std::fabs(bones[16].model[12]-(rest[12]+.16f))<1e-5f,"animated arrow socket relative motion preserved");
  const auto once=bones;
  Check(anchor(true,true,2000,0)&&!std::memcmp(once.data(),bones.data(),sizeof bones),"repeated pose/attachment callback is idempotent");
 }
 reset();attached=12;const auto before=bones;float oldOffset[16];std::memcpy(oldOffset,offset,sizeof offset);
 Check(!anchor(false,true,2000,0x1630abf4u),"disabled freeze leaves native motion");
 Check(!anchor(true,false,2000,0x1630abf4u),"released/holstered crossbow not pinned");
 Check(!anchor(true,true,2251,0x1630abf4u),"stale rest rejected");
 Check(!anchor(true,true,1999,0x1630abf4u),"future rest rejected");
 Check(!anchor(true,true,2000,0),"unidentified body binding rejected");
 live.weapon=99;Check(!anchor(true,true,2000,0x1630abf4u),"different weapon rejected");live=owner;
 live.parent=99;Check(!anchor(true,true,2000,0x1630abf4u),"different pawn rejected");live=owner;
 bones[3].hash^=1;Check(!anchor(true,true,2000,0x1630abf4u),"different weapon rig rejected");bones[3].hash^=1;
 Check(attached==12&&!std::memcmp(before.data(),bones.data(),sizeof bones)&&!std::memcmp(oldOffset,offset,sizeof offset),"rejected cases leave native data untouched");
 float world[16]={0,1,0,0,-1,0,0,0,0,0,1,0,10,20,30,1};
 float unit[16]={1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
 for(auto& b:bones)std::memcpy(b.model,unit,sizeof unit);
 bones[16].model[12]=.1f;bones[16].model[13]=.2f;bones[16].model[14]=.3f;
 float muzzle[3]{},direction[3]{};
 Check(rig::Bore(bones.data(),18,world,muzzle,direction),"one-handed physical bore available without a support hand");
 Check(std::fabs(muzzle[0]-9.8f)<1e-5f&&std::fabs(muzzle[1]-20.1f)<1e-5f&&std::fabs(muzzle[2]-30.3f)<1e-5f,"muzzle is displayed arrow socket");
 Check(std::fabs(direction[0]+1)<1e-5f&&std::fabs(direction[1])<1e-5f&&std::fabs(direction[2])<1e-5f,"shot follows rotated visible barrel");
 Check(!rig::Bore(bones.data(),17,world,muzzle,direction),"other rig cannot override projectile aim");
 world[0]=std::nanf("");Check(!rig::Bore(bones.data(),18,world,muzzle,direction),"invalid physical transform rejected");
 std::printf("PASS: %u crossbow rig, ownership, socket, depth, pose and bore checks\n",checks);
}
