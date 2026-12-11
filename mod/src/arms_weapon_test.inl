// Explicit developer testing, queued onto the normal game owner update.
namespace weapon_testing {
using namespace fc2vr::weapon_test;
static SRWLOCK mutex=SRWLOCK_INIT;
static Owner published;
static Request request;
struct Grant {uintptr_t pawn=0;uint64_t epoch=0,at=0;int index=-1;bool vehicle=false;};
static Grant grant;
static Owner reserveOwner;
static uint64_t reserveAt=0;
static char message[160]{};
#include "weapon_test_console.inl"
#include "weapon_test_reserve.inl"
static void Report(const char* text) {
    LOG("test menu: %s",text);
    AcquireSRWLockExclusive(&mutex);snprintf(message,sizeof message,"%s",text);ReleaseSRWLockExclusive(&mutex);
}
static void Reset() {
    AcquireSRWLockExclusive(&mutex);published={};request={};grant={};reserveOwner={};reserveAt=0;message[0]=0;ReleaseSRWLockExclusive(&mutex);
}
static void Tick(uint8_t* pawn) {
    Owner current{reinterpret_cast<uintptr_t>(g_curWeapon),reinterpret_cast<uintptr_t>(pawn),g_loadingEpoch.load(),0};
    Request next;Grant nextGrant;
    const bool gameplay=WeaponPresentationAllowed()&&!controls::PassiveRide()
        &&!LoadingTransition()&&!controls::WeaponTestMenuActive();
    const bool ready=gameplay&&WeaponAttachmentAllowed();
    const auto now=GetTickCount64();
    AcquireSRWLockExclusive(&mutex);
    current.revision=published.revision;
    if(current.weapon!=published.weapon||current.pawn!=published.pawn||current.epoch!=published.epoch)++current.revision;
    published=current;
    if(request.pending&&(ready||!request.Matches(current,GetTickCount64()))) {next=request;request={};}
    const bool grantValid=grant.pawn&&grant.pawn==current.pawn&&grant.epoch==current.epoch
        &&now>=grant.at&&now-grant.at<=30000;
    if(grant.index>=0&&(gameplay||!grantValid)){nextGrant=grant;grant={};}
    ReleaseSRWLockExclusive(&mutex);
    if(nextGrant.index>=0) {
        if(!grantValid)Report("Test request cancelled: loaded, changed owner, or timed out");
        else if(nextGrant.vehicle || Weapons[nextGrant.index].pickup) {
            const auto& model=nextGrant.vehicle?Vehicles[nextGrant.index]:*Weapons[nextGrant.index].pickup;
            if(const char* failure=SpawnTestEntity(model,pawn)) Report(failure);
            else {
                char text[160];snprintf(text,sizeof text,nextGrant.vehicle?"Spawned %s ahead":"Pick up %s in front of you",model.name);Report(text);
            }
        }
        else {
            wchar_t command[80]{};const char* source=Weapons[nextGrant.index].command;
            for(size_t i=0;source[i]&&i+1<sizeof command/sizeof command[0];++i)command[i]=wchar_t(source[i]);
            if(ExecuteNativeTestCommand(command)) {
                char text[160];snprintf(text,sizeof text,"Requested %s; draw it from its normal holster",Weapons[nextGrant.index].name);Report(text);
            } else Report("Weapon grant unavailable: native console validation failed");
        }
        return; // Native inventory callbacks may have changed the held weapon.
    }
    auto read=[](uintptr_t p,void* out,size_t n){return fc2vr::diagnostics::CopyReadable(p,out,n)==n;};
    if(ready&&g_c.weaponTestingReserve&&current.weapon&&gameaddr::Verified()
        &&(!(reserveOwner==current)||now<reserveAt||now-reserveAt>=500)) {
        const bool changed=!(reserveOwner==current);reserveOwner=current;reserveAt=now;
        State state;const int ammo=Read(current.weapon,read,state)?RefillTestReserve(current.weapon,state):-1;
        if(changed)LOG("weapon-test-164: reserve owner=%p count=%d (clip and native reliability preserved)",(void*)current.weapon,ammo);
    }
    if(!next.pending)return;
    if(!next.Matches(current,GetTickCount64())) {Report("Weapon test cancelled: weapon changed, loaded, or timed out");return;}
    State before;
    if(!gameaddr::Verified()||!Read(current.weapon,read,before)) {Report("Weapon test: hold a supported firearm first");return;}
    if(next.percent) {
        if(!CanSet(before,next.percent)) {Report("Weapon test: clear the jam first; replace a broken weapon");return;}
        // Both exact images use the same setter except its absolute 1.0 constant.
        const uintptr_t setter=g_base+(gameaddr::Detect()==gameaddr::GOG?0x12E390:0x12EF60);
        constexpr unsigned char prefix[]={0x8b,0x41,0x24,0xf3,0x0f,0x10,0x40,0x10,0xf3,0x0f,0x10,0x4c,0x24,0x04};
        unsigned char bytes[sizeof prefix];
        if(!read(setter,bytes,sizeof bytes)||memcmp(bytes,prefix,sizeof prefix)) {Report("Weapon test unavailable: native setter mismatch");return;}
        using Set=void (__fastcall*)(void*,void*,float);
        ((Set)setter)((void*)current.weapon,nullptr,RequestedCondition(next.percent,before.maximum));
    }
    State after;
    if(!Read(current.weapon,read,after)||after.controller!=before.controller||after.properties!=before.properties
       ||after.maximum!=before.maximum||after.clip!=before.clip||after.jam!=before.jam) {
        Report("Weapon test: unexpected native readback; see log");return;
    }
    if(next.percent&&after.clip>0&&!ReplanNativeJam(current.weapon)) {
        Report("Condition changed; native jam scheduling unavailable (see log)");return;
    }
    char text[160];snprintf(text,sizeof text,"Condition %.1f%% (%.1f/%.1f), ammo %d, jam %d",ConditionPercent(after),after.condition,after.maximum,after.clip,after.jam);
    Report(text);
}
}
bool WeaponTestCommand(const char* text,bool devMode,char* reply,size_t size) {
    using namespace fc2vr::weapon_test;
    int percent=0;const auto command=Parse(text,percent);
    if(command==Command::Other)return false;
    const char* result="Usage: fc2vr_condition [1..100]; no number reads condition";
    if(!devMode)result="Type devmodeon first to use weapon testing";
    else if(command!=Command::Invalid) {
        AcquireSRWLockExclusive(&weapon_testing::mutex);
        if(LoadingTransition()||!weapon_testing::published.weapon||!weapon_testing::published.pawn)result="Hold a firearm in a loaded game first";
        else {
            weapon_testing::request={weapon_testing::published,GetTickCount64(),command==Command::Condition?percent:0,true};
            weapon_testing::grant={};
            result="Weapon test queued; return to gameplay within 30 seconds";
        }
        ReleaseSRWLockExclusive(&weapon_testing::mutex);
    }
    snprintf(reply,size,"%s",result);weapon_testing::Report(result);return true;
}
static void RequestTestGrant(int index,bool vehicle) {
    const int count=vehicle?fc2vr::weapon_test::VehicleCount:fc2vr::weapon_test::WeaponCount;
    if(index<0||index>=count)return;
    AcquireSRWLockExclusive(&weapon_testing::mutex);
    const auto owner=weapon_testing::published;
    const bool valid=!LoadingTransition()&&owner.pawn;
    if(valid) {
        weapon_testing::grant={owner.pawn,owner.epoch,GetTickCount64(),index,vehicle};
        weapon_testing::request={};
    }
    ReleaseSRWLockExclusive(&weapon_testing::mutex);
    weapon_testing::Report(valid?(vehicle?"Vehicle spawn queued":"Weapon grant queued")
        :"Load into normal gameplay before using the test menu");
}
void RequestTestWeapon(int index) { RequestTestGrant(index,false); }
void RequestTestVehicle(int index) { RequestTestGrant(index,true); }
bool PollWeaponTestMessage(char* out,size_t size) {
    AcquireSRWLockExclusive(&weapon_testing::mutex);
    const bool have=weapon_testing::message[0]!=0;
    if(have){snprintf(out,size,"%s",weapon_testing::message);weapon_testing::message[0]=0;}
    ReleaseSRWLockExclusive(&weapon_testing::mutex);return have;
}
