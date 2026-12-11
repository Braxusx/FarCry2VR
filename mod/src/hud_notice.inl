// The single-player Magma HUD supplies independent AreaInstances for campaign
// hints, objectives and subtitles. Edit only the resolved retail notice on the
// native HUD update thread. Its own renderer still shapes the installed text.
#include "common/hud_notice_layout.h"
#include "common/objective_notice.h"
static bool IsNativeObjectiveUpdate(const uint8_t* textWidget);
namespace native_notice {
using fc2vr::hud_notice::Geometry;
using fc2vr::hud_notice::ReadGeometry;
using fc2vr::hud_notice::SameGeometry;
using fc2vr::hud_notice::WriteGeometry;
static std::atomic<bool> campaignVisible{false};
static std::atomic<bool> floatingVisible{false};
static float GameplayDistance(float distance,bool menu) {
    return !menu && floatingVisible.load() ? distance*1.18f : distance;
}
static const uint8_t* boundRoot=nullptr;
static const uint8_t* lastNativeObjective=nullptr;
static ULONGLONG retryAt=0;

template<class T> static T Read(const uint8_t* base,unsigned offset) {
    T value;
    std::memcpy(&value,base+offset,sizeof value);
    return value;
}
template<class T> static void Write(uint8_t* base,unsigned offset,T value) {
    std::memcpy(base+offset,&value,sizeof value);
}
static uint8_t* Child(uint8_t* parent,uint32_t id,unsigned& index) {
    uint8_t **first,**end;
    if(!UiChildren(parent,first,end)) return nullptr;
    for(auto it=first;it!=end;++it) {
        auto* child=*it;
        if(child && !IsBadReadPtr(child,0x38) && Read<uint8_t*>(child,4)==parent && Read<uint32_t>(child,8)==id) {
            index=static_cast<unsigned>(it-first);return child;
        }
    }
    return nullptr;
}
struct Binding {
    uint8_t *live=nullptr,*key=nullptr,*area=nullptr,*text=nullptr;
    uint8_t *element=nullptr,*instance=nullptr,*keyOwner=nullptr,*leaf=nullptr;
    unsigned elementIndex=0,leafIndex=0;
    Geometry last{};
    bool Bind(uint8_t* root,uint32_t elementId,uint32_t keyId,uint32_t textId,Geometry original) {
        element=Child(root,elementId,elementIndex);
        if(!element) return false;
        auto** keys=Read<uint8_t**>(element,0x1c);
        if(!keys || Read<uint8_t**>(element,0x20)!=keys+1 || IsBadReadPtr(keys,sizeof(void*))) return false;
        auto* first=*keys;
        instance=Read<uint8_t*>(element,0x14);
        if(!first || IsBadReadPtr(first,0x20) || Read<uint32_t>(first,8)!=keyId || Read<uint8_t*>(first,4)!=element
            || !instance || IsBadReadPtr(instance,0x40) || Read<uint8_t*>(instance,4)!=element) return false;
        auto* current=Read<uint8_t*>(instance,8);
        auto* originalKey=Read<uint8_t*>(first,0x14);
        auto* inner=Read<uint8_t*>(instance,0x3c);
        if(!current || IsBadWritePtr(current,0x34) || Read<uint8_t*>(current,4)!=instance
            || !originalKey || IsBadWritePtr(originalKey,0x34) || Read<uint8_t*>(originalKey,4)!=first
            || !SameGeometry(ReadGeometry(originalKey),original) || !SameGeometry(ReadGeometry(current),original)
            || !inner || IsBadReadPtr(inner,0x54) || Read<uint32_t>(inner,0x34)!=elementId) return false;
        if(textId) {
            leaf=Child(inner,textId,leafIndex);
            text=leaf?Read<uint8_t*>(leaf,0x14):nullptr;
            if(!text || IsBadReadPtr(text,0x34) || Read<uint8_t*>(text,4)!=leaf) return false;
        }
        live=current;key=originalKey;keyOwner=first;area=inner;last=original;
        return true;
    }
    static bool OwnsChild(const uint8_t* parent,unsigned index,const uint8_t* expected) {
        auto** first=Read<uint8_t**>(parent,0x28);
        const auto begin=reinterpret_cast<uintptr_t>(first),end=Read<uintptr_t>(parent,0x2c);
        return first && end>begin && end-begin<=4096*sizeof(void*) && index<(end-begin)/sizeof(void*) && first[index]==expected;
    }
    bool AreaAttached(const uint8_t* root) const {
        return live && root && OwnsChild(root,elementIndex,element) && Read<uint8_t*>(element,0x14)==instance
            && Read<uint8_t*>(instance,0x3c)==area;
    }
    bool OwnedBy(const uint8_t* root) const {
        // Follow the live parent links in ownership order. A same-address
        // page can swap its vector, instance, resolved area or text object.
        if(!AreaAttached(root) || Read<uint8_t*>(instance,8)!=live) return false;
        auto** keys=Read<uint8_t**>(element,0x1c);
        return keys && Read<uint8_t**>(element,0x20)==keys+1 && *keys==keyOwner && Read<uint8_t*>(keyOwner,0x14)==key
            && (!leaf || (OwnsChild(area,leafIndex,leaf) && Read<uint8_t*>(leaf,0x14)==text));
    }
    bool LeafAttached(const uint8_t* root) const {
        return leaf && AreaAttached(root) && OwnsChild(area,leafIndex,leaf);
    }
    void RestoreReachable(const uint8_t* root,Geometry original) {
        if(!live || SameGeometry(last,original) || !OwnsChild(root,elementIndex,element)) return;
        // A replacement text object or evaluated state can leave the original
        // placement key attached. Restore each state still owned by this page.
        auto** keys=Read<uint8_t**>(element,0x1c);
        const bool hasKey=keys && Read<uint8_t**>(element,0x20)==keys+1 && *keys==keyOwner && Read<uint8_t*>(keyOwner,0x14)==key;
        if(Read<uint8_t*>(element,0x14)==instance) {
            auto* current=Read<uint8_t*>(instance,8);
            // A new evaluation can already contain the surviving placement key.
            if(current==live || (hasKey && current && !IsBadWritePtr(current,0x34)
                && Read<uint8_t*>(current,4)==instance && SameGeometry(ReadGeometry(current),last)))
                WriteGeometry(current,original);
        }
        if(hasKey) WriteGeometry(key,original);
    }
    void Set(Geometry desired) {
        if(!live || SameGeometry(last,desired)) return;
        // The engine reapplies the static placement key when its timeline
        // changes. Update both this instance and its one authored placement.
        WriteGeometry(key,desired);WriteGeometry(live,desired);last=desired;
    }
    unsigned Frame() const {
        return area && (area[0x48]&1)?Read<unsigned>(area,0x50):0;
    }
};
static Binding floating,objective,ammo,grenade;
static Binding reload;
static Geometry reloadOriginal{};
static ULONGLONG reloadRetryAt=0;

static bool OwnsReloadMovie(const Binding& placement,const uint8_t* native) {
    uint8_t **first,**end;
    if(!native || !UiChildren(placement.area,first,end) || end-first!=2) return false;
    unsigned index=0;
    if(!Child(placement.area,0x47cc8c92,index)) return false; // Action metadata.
    auto* movie=Child(placement.area,0x7f2649f0,index);
    auto* instance=movie?Read<uint8_t*>(movie,0x14):nullptr;
    return instance && !IsBadReadPtr(instance,0x40) && Read<uint8_t*>(instance,4)==movie
        && Read<uint8_t*>(instance,0x3c)==native && !IsBadReadPtr(native,0x54)
        && Read<uint32_t>(native,8)==0x41de1a6d;
}
static void RestoreReload(uint8_t* root) {
    if(reload.live && ammo.AreaAttached(root)) reload.RestoreReachable(ammo.area,reloadOriginal);
    reload={};reloadRetryAt=0;
}
static void BindReload(uint8_t* ammoArea,const uint8_t* native) {
    // The prompt movie has four animated placement keys. Its dedicated
    // wrapper has one static key shared by the prompt and its action metadata.
    unsigned index=0;
    constexpr uint32_t elementId=0x9136ee8b;
    auto* element=Child(ammoArea,elementId,index);
    if(!element) return;
    auto** keys=Read<uint8_t**>(element,0x1c);
    if(!keys || Read<uint8_t**>(element,0x20)!=keys+1 || IsBadReadPtr(keys,sizeof(void*))
        || !*keys || IsBadReadPtr(*keys,0x18)) return;
    auto* state=Read<uint8_t*>(*keys,0x14);
    if(!state || IsBadReadPtr(state,0x34)) return;
    const auto original=ReadGeometry(state);
    if(original.scaleX!=1 || original.scaleY!=1) return;
    Binding found;
    if(found.Bind(ammoArea,elementId,Read<uint32_t>(*keys,8),0,original) && OwnsReloadMovie(found,native)) {
        reload=found;reloadOriginal=original;
    }
}
static void UpdateReload(uint8_t* root,const uint8_t* native,bool wrist) {
    if(reload.live && (!wrist || !ammo.AreaAttached(root) || !reload.OwnedBy(ammo.area)
        || !OwnsReloadMovie(reload,native))) RestoreReload(root);
    if(!reload.live && wrist && native && ammo.AreaAttached(root)) {
        const auto now=GetTickCount64();
        if(now>=reloadRetryAt) {
            reloadRetryAt=now+500;
            BindReload(ammo.area,native);
        }
    }
    if(reload.live) reload.Set({reloadOriginal.x,reloadOriginal.y,0,0});
}
static constexpr Geometry grenadeOriginal{79,0,1,1};
static constexpr Geometry objectiveOriginal{129,18,1,1};
static bool styled=false,inkAvailable=false;
static uint8_t* editStates[6]{};
static uint8_t* editKeys[5]{};
static void Forget() {
    boundRoot=nullptr;lastNativeObjective=nullptr;retryAt=0;floating={};objective={};ammo={};grenade={};
    styled=false;inkAvailable=false;campaignVisible.store(false);floatingVisible.store(false);
}
static bool CollectInk(uint8_t* (&states)[6],bool enhanced) {
    // Preserve native timing and alpha, including both transparent keyframes.
    // The two calibrated stock layouts use these same five text keyframes.
    constexpr uint32_t ids[]={0x94fdcebf,0x7af3af93,0xd2e678b7,0xf9cb2b74,0x10a88e41};
    auto* leaf=Read<uint8_t*>(floating.text,4);
    auto** keys=Read<uint8_t**>(leaf,0x1c);
    if(!keys || Read<uint8_t**>(leaf,0x20)!=keys+5 || IsBadReadPtr(keys,5*sizeof(void*))) return false;
    states[0]=Read<uint8_t*>(floating.text,8);
    if(!states[0] || IsBadWritePtr(states[0],0x4c) || Read<uint8_t*>(states[0],4)!=floating.text) return false;
    for(unsigned i=0;i<5;++i) {
        auto* key=keys[i];
        if(!key || IsBadReadPtr(key,0x20) || Read<uint32_t>(key,8)!=ids[i] || Read<uint8_t*>(key,4)!=leaf) return false;
        auto* state=Read<uint8_t*>(key,0x14);
        if(!state || IsBadWritePtr(state,0x4c) || Read<uint8_t*>(state,4)!=key
            || Read<float>(state,0x40)!=(enhanced?24:20) || Read<int16_t>(state,0x3c)!=(enhanced?28:25)) return false;
        states[i+1]=state;
    }
    return true;
}
static void ApplyInk(uint8_t* state,bool enable) {
    const uint32_t color=Read<uint32_t>(state,0x10),shadow=Read<uint32_t>(state,0x44);
    const uint32_t from=enable?0x95a4aa:0xf7f3e9,to=enable?0xf7f3e9:0x95a4aa;
    if((color&0xffffff)==from) Write(state,0x10,(color&0xff000000)|to);
    if(shadow==(enable?0x32000000u:0xb0000000u)) Write(state,0x44,enable?0xb0000000u:0x32000000u);
    Write(state,0x40,enable?24.0f:20.0f);
    Write<int16_t>(state,0x3c,enable?28:25);
}
static void RestoreInk(const uint8_t* root) {
    if(!styled || !floating.LeafAttached(root)) return;
    auto** keys=Read<uint8_t**>(floating.leaf,0x1c);
    bool all=keys && Read<uint8_t**>(floating.leaf,0x20)==keys+5 && !IsBadReadPtr(keys,5*sizeof(void*));
    if(all) for(unsigned i=0;i<5;++i) {
        auto* k=keys[i];
        if(k!=editKeys[i] || Read<uint8_t*>(k,4)!=floating.leaf || Read<uint8_t*>(k,0x14)!=editStates[i+1]) {all=false;continue;}
        auto* state=Read<uint8_t*>(k,0x14);
        if(Read<uint8_t*>(state,4)!=k) {all=false;continue;}
        ApplyInk(state,false);
    }
    // A newly evaluated text run can inherit our five surviving authored
    // states. Its predecessor may already have been freed.
    auto* current=Read<uint8_t*>(floating.leaf,0x14);
    if(!current || IsBadReadPtr(current,0x0c) || Read<uint8_t*>(current,4)!=floating.leaf) return;
    auto* state=Read<uint8_t*>(current,8);
    if((all || state==editStates[0]) && state && !IsBadWritePtr(state,0x4c) && Read<uint8_t*>(state,4)==current
        && Read<float>(state,0x40)==24 && Read<int16_t>(state,0x3c)==28) ApplyInk(state,false);
}
static void SetFloatingInk(bool enable) {
    if(!inkAvailable || styled==enable) return;
    if(enable) {
        if(!CollectInk(editStates,false)) {inkAvailable=false;return;}
        for(unsigned i=0;i<5;++i) editKeys[i]=Read<uint8_t*>(editStates[i+1],4);
        for(auto* state:editStates) ApplyInk(state,true);
    } else RestoreInk(boundRoot);
    styled=enable;
}
static void ReleaseObjective(uint8_t* root) {
    objective.RestoreReachable(root,objectiveOriginal);
    objective={};
}
static void BeforeSetup(uint8_t* root) {
    // Reinitializing the same page can keep its placement keys. Restore only
    // keys still reached from the incoming root, before the game rebinds them.
    if(root && root==boundRoot) {
        RestoreInk(root);
        RestoreReload(root);
        floating.RestoreReachable(root,fc2vr::hud_notice::FloatingOriginal);
        ReleaseObjective(root);
        if(ammo.AreaAttached(root)) grenade.RestoreReachable(ammo.area,grenadeOriginal);
    }
    Forget();
}
static void Update(uint8_t* root,bool wrist,float aspect,uint8_t* nativeObjective=nullptr,
    uint8_t* nativeGrenade=nullptr,uint8_t* nativeReload=nullptr) {
    if(root!=boundRoot) {RestoreReload(root);Forget();boundRoot=root;}
    if(!root) return;
    if(floating.live && (!floating.OwnedBy(root) || (styled && Read<uint8_t*>(floating.text,8)!=editStates[0]))) {
        RestoreInk(root);
        floating.RestoreReachable(root,fc2vr::hud_notice::FloatingOriginal);
        floating={};inkAvailable=false;styled=false;retryAt=0;
    }
    if(objective.live && !objective.OwnedBy(root)) {ReleaseObjective(root);retryAt=0;}
    if(ammo.live && !ammo.OwnedBy(root)) {
        RestoreReload(root);
        if(ammo.AreaAttached(root)) grenade.RestoreReachable(ammo.area,grenadeOriginal);
        ammo={};grenade={};retryAt=0;
    }
    if(grenade.live && (grenade.area!=nativeGrenade || !grenade.OwnedBy(ammo.area))) {
        grenade.RestoreReachable(ammo.area,grenadeOriginal);grenade={};retryAt=0;
    }
    if(lastNativeObjective!=nativeObjective) {
        ReleaseObjective(root);
        lastNativeObjective=nativeObjective;retryAt=0;
    }
    if(!floating.live || !objective.live || (nativeGrenade && !grenade.live) || (wrist && nativeReload && !ammo.live)) {
        const auto now=GetTickCount64();
        if(now>=retryAt) {
            retryAt=now+500;
            if(!IsBadReadPtr(root,0x4c) && Read<uint32_t>(root,8)==0xf2cdba4c) {
                // The animated counter and both throwable icons live in this
                // single static placement in the standard and widescreen HUDs.
                if((nativeGrenade || (wrist && nativeReload)) && !ammo.live && !ammo.Bind(root,0x4fa801e9,0x3160d7f8,0,{835,666,1,1}))
                    ammo.Bind(root,0x4fa801e9,0x3160d7f8,0,{965,682,1,1});
                if(nativeGrenade && ammo.live && !grenade.live) {
                    Binding found;
                    if(found.Bind(ammo.area,0x4b3bb8c4,0xbb0b078e,0,grenadeOriginal) && found.area==nativeGrenade)
                        grenade=found;
                }
                if(!floating.live && floating.Bind(root,0x16b0848f,0x71eeb727,0x6155a54b,fc2vr::hud_notice::FloatingOriginal))
                    inkAvailable=true;
                if(nativeObjective && !objective.live) {
                    Binding found;
                    if(found.Bind(root,fc2vr::hud_notice::ObjectiveElement,fc2vr::hud_notice::ObjectiveKey,
                                  fc2vr::hud_notice::ObjectiveText,objectiveOriginal) && found.area==nativeObjective)
                        objective=found;
                }
            }
        }
    }
    floating.Set(wrist?fc2vr::hud_notice::FloatingGeometry(aspect):fc2vr::hud_notice::FloatingOriginal);
    grenade.Set(wrist?Geometry{79,0,0,0}:grenadeOriginal);
    UpdateReload(root,nativeReload,wrist);
    SetFloatingInk(wrist);
    const unsigned objectiveFrame=objective.Frame();
    const bool showObjective=nativeObjective==objective.area && objectiveFrame>0 && objectiveFrame<30
        && IsNativeObjectiveUpdate(objective.text);
    objective.Set(wrist && showObjective?fc2vr::hud_notice::ObjectiveGeometry:objectiveOriginal);
    const bool showFloating=fc2vr::hud_notice::FloatingTextVisible(floating.Frame());
    floatingVisible.store(wrist && showFloating);
    campaignVisible.store(showObjective || showFloating);
}
}
