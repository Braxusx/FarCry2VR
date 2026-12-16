// Included inside late. GOG CCompassObjectives queues display tiles separately
// from the map/GPS meshes. See docs/OVERLAY_PRESENTATION.md for the native trace.
constexpr unsigned OverlayHistory=64, OverlayMatrices=256, OverlayViews=32;
struct AttachmentSource { Source source{}; Matrix world{}; uintptr_t entity=0; int side=-1; };
struct Overlay {
    AttachmentSource owner{}; uint64_t handle=0; unsigned count=0; DWORD updated=0;
    bool handheldGps=false;
    float screenWidth=0,screenHeight=0;
    Matrix raw[OverlayMatrices]{};
};
struct alignas(16) OverlayView {
    uint8_t resource[0xA0]{}; Matrix matrices[OverlayMatrices]{};
    uint8_t commands[256*0x38]{};
};
static Overlay overlays[OverlayHistory]; static unsigned overlayNext=0;
static thread_local OverlayView overlayViews[OverlayViews];
static thread_local unsigned overlayViewNext=0;
static volatile LONG overlaySeen=0,overlayMatched=0,overlayDraws[2]{};
using CompassUpdate_t=void (__fastcall *)(uint8_t*,void*,float,uint32_t);
static CompassUpdate_t originalCompassUpdate=nullptr;
static bool overlayInstalled=false;
static bool overlayDepthVerified=false;
static volatile LONG overlayDepthDraws=0;
struct OverlayMisses { unsigned source=0, context=0, ambiguous=0, transform=0, capacity=0; };
// These counters cover only native compass candidates in the render thread's map view.
static thread_local OverlayMisses overlayMisses;
static volatile LONG nestedMatched=0,nestedDraws=0;
struct EyeMapScreen {
    uintptr_t entity = 0;
    Matrix world{};
    bool corrected=false, worldDepth=false;
};
static thread_local EyeMapScreen eyeMapScreens[4];

static thread_local bool collectingEyeMapScreen=false;
static void RememberEyeMapScreen(uintptr_t entity,const Matrix& world,bool corrected,bool worldDepth=false) {
    if(!collectingEyeMapScreen) return;
    for(auto& entry:eyeMapScreens) {
        if(entry.entity && entry.entity!=entity) continue;
        if(!entry.corrected || corrected) entry={entity,world,corrected,worldDepth};
        return;
    }
}
// Negative lookup filter: unrelated world draws do not scan marker history.
// Bits only accumulate; false positives still require exact full-handle matches.
static uint64_t markerMask[64]{};
static unsigned MarkerBit(uint64_t handle) { return unsigned(handle^(handle>>32))&4095u; }
struct MapGraphics { uint8_t* entity=nullptr;uint8_t* graphics=nullptr; };
static MapGraphics mapGraphics[8];static unsigned mapGraphicsNext=0;
static void RememberMapGraphics(uint8_t* entity,uint8_t* graphics) { // g_cs held
    for(auto& entry:mapGraphics) if(entry.entity==entity) { entry.graphics=graphics;return; }
    mapGraphics[mapGraphicsNext++%8]={entity,graphics};
}

// Match the owning entity to the exact hand transform consumed by the native
// attachment. The display matrices must independently match this owner and its
// screen bone after the native update has finished synchronizing pending work.
static bool MapAttachment(uint8_t* ent,AttachmentSource& out,bool launcher=false) {
    if(!ent || IsBadReadPtr(ent+0x30,64) || IsBadReadPtr(ent+0x78,4)) return false;
    auto player=Entity((uint8_t*)g_playerGfx),at=*(uint8_t**)(ent+0x78);
    if(!player || !at || IsBadReadPtr(at,0xC0)) return false;
    auto parent=*(uint8_t**)(at+0x18);
    if(!parent || IsBadReadPtr(parent+12,4) || *(uint8_t**)(parent+12)!=player) return false;
    const int bone=*(int*)(at+0x1C);
    const auto hand=Affine(Read(at+0x40)),world=Affine(Read(ent+0x30));
    if(!Near(Multiply(Affine(Read(at+0x80)),hand),world,0.0005f)) return false;
    Lock();const Source* match=nullptr;int side=-1;bool ambiguous=false;
    for(unsigned i=0;i<History;++i) {
        const auto& s=poses[(poseNext+History-1-i)%History].source;
        const int which=bone==s.hand[0]?0:bone==s.hand[1]?1:-1;
        if(!s.body || s.frame.map==launcher || (!launcher && s.frame.twoHand) || s.frame.weapon!=g_curWeapon || which<0
            || (launcher && which!=1)
            || s.graphics!=(uintptr_t)g_playerGfx || !Near(s.handWorld[which],hand,0.0005f)) continue;
        if(match && (side!=which || !Equivalent(*match,s,which))) { ambiguous=true;break; }
        if(!match) { match=&s;side=which; }
    }
    if(match && !ambiguous) { out.source=*match;out.world=world;out.entity=(uintptr_t)ent;out.side=side; }
    Unlock();return match && !ambiguous;
}
static bool MapChildAttachment(uint8_t* ent,const Matrix& anchor,AttachmentSource& out,bool launcher=false) {
    if(!ent || IsBadReadPtr(ent+0x78,4)) return false;
    auto at=*(uint8_t**)(ent+0x78);
    if(!at || IsBadReadPtr(at,0xC0)) return false;
    auto handle=*(uint8_t**)(at+0x18);
    if(!handle || IsBadReadPtr(handle+12,4)) return false;
    auto parent=*(uint8_t**)(handle+12);
    if(!MapAttachment(parent,out,launcher)) return false;
    // Exactly one additional attachment level: display markers attached to a
    // held map/GPS bone. Never walk the objective's world-target entity list.
    const int bone=*(int*)(at+0x1C);auto expected=out.world;
    if(bone!=-1) {
        auto parentAt=*(uint8_t**)(parent+0x78);
        if(bone<0 || (!launcher && IsBadReadPtr(parentAt+0xC0,4))) return false;
        auto container=launcher?g_wSkel:*(uint8_t**)(parentAt+0xC0);
        if(!container || IsBadReadPtr(container+0x20,16)) return false;
        auto bones=*(Bone**)(container+0x20);const unsigned count=*(unsigned*)(container+0x2C);
        if(!bones || count>MaxBones || unsigned(bone)>=count || IsBadReadPtr(bones,count*sizeof(Bone))) return false;
        expected=Multiply(Affine(Read(bones[bone].model)),out.world);
    }
    return Near(expected,anchor,0.0005f);
}
static uint8_t* CompassEntity(uint8_t* secondary) {
    if(!secondary || IsBadReadPtr(secondary+4,4)) return nullptr;
    auto handle=*(uint8_t**)(secondary+4);
    return handle && !IsBadReadPtr(handle+12,4) ? *(uint8_t**)(handle+12) : nullptr;
}
static bool DisplayBone(const AttachmentSource& owner,int bone,Matrix& expected) {
    expected=owner.world;if(bone==-1) return true;
    if(bone<0) return false;
    auto ent=(uint8_t*)owner.entity;
    if(!ent || IsBadReadPtr(ent+0x78,4)) return false;
    auto at=*(uint8_t**)(ent+0x78);uint8_t* container=nullptr;
    if(at && !IsBadReadPtr(at+0xC0,4)) container=*(uint8_t**)(at+0xC0);
    // The native attachment populates its skeleton cache when it has children.
    // A display without marker children may not have that cache yet. A proven
    // publication supplies the same graphics container, without native queries.
    if(!container) {
        Lock();
        for(const auto& entry:mapGraphics) if(entry.entity==ent && Entity(entry.graphics)==ent
            && !IsBadReadPtr(entry.graphics+0x170,64) && Near(Affine(Read(entry.graphics+0x170)),owner.world,0.0005f)) {
            container=entry.graphics+0xE0;break;
        }
        Unlock();
    }
    if(!container || IsBadReadPtr(container+0x20,16)) return false;
    auto bones=*(Bone**)(container+0x20);const unsigned count=*(unsigned*)(container+0x2C);
    if(!bones || count>MaxBones || unsigned(bone)>=count || IsBadReadPtr(bones,count*sizeof(Bone))) return false;
    expected=Multiply(Affine(Read(bones[bone].model)),owner.world);return detail::Affine(expected);
}
// The native compass and its glyph children share this display bone. Keep
// this independent of Enemy Alert Detection so stock markers always align.
struct HandheldScreen {
    uintptr_t entity=0;
    DWORD tick=0;
    int bone=-1;
    float width=0,height=0,depth=0;
};
static HandheldScreen handheldScreen;
static constexpr float HandheldTileLift=.0015f, HandheldMarkerLift=.0007f;
static constexpr float HandheldLeftCoverage=.02f, HandheldTopCoverage=.04f;

static Vec3 HandheldMarkerSeat(const AttachmentSource& owner,const Matrix& native) {
    using namespace fc2vr::tracking;
    if(!owner.entity) return {};
    Lock();const auto screen=handheldScreen;Unlock();
    if(owner.entity!=screen.entity || !screen.tick || GetTickCount()-screen.tick>=200) return {};
    Matrix plane;
    if(!DisplayBone(owner,screen.bone,plane)) return {};
    const auto right=Read3(plane.data()),up=Read3(plane.data()+4),normal=Read3(plane.data()+8);
    const float xx=DotProduct(right,right),yy=DotProduct(up,up),zz=DotProduct(normal,normal);
    if(!(xx>1e-6f && yy>1e-6f && zz>1e-6f)) return {};
    const auto relative=Subtract(Read3(native.data()+12),Read3(plane.data()+12));
    const float x=DotProduct(relative,right)/xx,y=DotProduct(relative,up)/yy;
    const float z=DotProduct(relative,normal)/zz;
    if(!(std::abs(x)<screen.width*.8f && std::abs(y)<screen.height*.8f &&
        std::abs(z-screen.depth)<.025f)) return {};
    const float fitX=gameaddr::Detect()==gameaddr::GOG ? HandheldLeftCoverage : 0.f;
    const float fitY=gameaddr::Detect()==gameaddr::GOG ? HandheldTopCoverage : 0.f;
    const float seatedX=std::clamp(x,-.44f*screen.width,.44f*screen.width)*(1+fitX)-screen.width*fitX*.5f;
    const float seatedY=std::clamp(y,-.44f*screen.height,.44f*screen.height)*(1+fitY)+screen.height*fitY*.5f;
    const float lift=(HandheldTileLift+HandheldMarkerLift)/std::sqrt(zz);
    return Add(Add(Scale(right,seatedX-x),Scale(up,seatedY-y)),Scale(normal,screen.depth+lift-z));
}

static bool OverlayData(uint8_t* resource,const Matrix*& matrices,unsigned& count) {
    if(!resource || IsBadReadPtr(resource,0xA0)) return false;
    matrices=*(Matrix**)(resource+0x5C);count=*(unsigned*)(resource+0x60);
    if(!matrices || count<2 || count>OverlayMatrices || IsBadReadPtr(matrices,count*64)) return false;
    auto commands=*(uint8_t**)(resource+0x68);const unsigned commandsCount=*(unsigned*)(resource+0x6C);
    if(!commands || !commandsCount || commandsCount>256 || IsBadReadPtr(commands,commandsCount*0x38)) return false;
    // This display path uses explicit world transforms; index zero is the
    // resource's default matrix. Unknown/default-matrix commands stay native.
    for(unsigned i=0;i<commandsCount;++i) {
        const unsigned index=*(unsigned*)(commands+i*0x38+0x28);
        if(!index || index>=count) return false;
    }
    for(unsigned i=0;i<count;++i) if(!detail::Affine(matrices[i])) return false;
    return true;
}
static void RememberOverlay(uint8_t* resource,uint64_t handle,const AttachmentSource& owner,
                            const Matrix& expected,bool handheldGps,float screenWidth,float screenHeight) {
    const Matrix* matrices;unsigned count;
    if(!OverlayData(resource,matrices,count)) return;
    // Native 100893E0 copies this boneModel * ownerWorld for every tile. Prove
    // which completed pose actually produced the queue instead of guessing
    // from its age or requiring the owner to stay still across a native wait.
    for(unsigned i=1;i<count;++i) if(!Near(matrices[i],expected,0.0005f)) return;
    Lock();auto& saved=overlays[overlayNext++%OverlayHistory];
    saved.owner=owner;saved.handle=handle;saved.count=count;saved.updated=GetTickCount();saved.handheldGps=handheldGps;
    saved.screenWidth=screenWidth;saved.screenHeight=screenHeight;
    memcpy(saved.raw,matrices,count*64);
    InterlockedIncrement(&overlayMatched);Unlock();
}
static void __fastcall CompassUpdate(uint8_t* self,void* edx,float dt,uint32_t opaque) {
    originalCompassUpdate(self,edx,dt,opaque);
    const bool watch=installed && writeGet && controls::MapPresentation() && controls::MapControls()
        && !controls::PhoneOut() && !controls::VehicleMode() && !controls::LoadingControls()
        && self && !IsBadReadPtr(self+0x2C,4) && !IsBadReadPtr(self+0xA8,8);
    if(!watch) return;
    InterlockedIncrement(&overlaySeen);AttachmentSource owner{};Matrix expected;
    auto* entity=CompassEntity(self);
    const bool handheldGps=entity && Entity(GpsGfx())==entity;
    float screenWidth=0,screenHeight=0;
    if(handheldGps && !IsBadReadPtr(self+0xb4,0x1c)) {
        // Secondary base at +4, matching the full compass's native B8/BC/D0.
        const float width=*reinterpret_cast<const float*>(self+0xb4);
        const float height=*reinterpret_cast<const float*>(self+0xb8);
        const float depth=*reinterpret_cast<const float*>(self+0xcc);
        if(width>.005f && width<.2f && height>.005f && height<.2f && std::abs(depth)<.1f) {
            screenWidth=width;screenHeight=height;
            Lock();handheldScreen={reinterpret_cast<uintptr_t>(entity),GetTickCount(),
                *reinterpret_cast<const int*>(self+0x2c),width,height,depth};Unlock();
        }
    }
    if(!MapAttachment(entity,owner)) {
        // A lost controller pose can disable late presentation while the game
        // still draws the GPS. Establish ownership without a hand prediction.
        if(!handheldGps || (!GpsPursuitEnabled() && !screenWidth) || IsBadReadPtr(entity+0x30,64)) return;
        owner.entity=reinterpret_cast<uintptr_t>(entity);
        owner.world=Affine(Read(entity+0x30));
    }
    if(!DisplayBone(owner,*(int*)(self+0x2C),expected)) return;
    const auto handles=*(uint64_t**)(self+0xA8);const unsigned count=*(unsigned*)(self+0xAC);
    if(!handles || count!=4 || IsBadReadPtr(handles,count*8)) return;
    for(unsigned i=0;i<count;++i) {
        const auto handle=handles[i];
        // Pure write-bank lookup, not the allocating/COW resolver 1044AA40.
        auto resource=writeGet((void*)sites.overlayPool,nullptr,&handle);
        RememberOverlay(resource,handle,owner,expected,handheldGps,screenWidth,screenHeight);
    }
}
static bool WorldOverlayDepth(OverlayView& view,const uint8_t* resource) {
    if(!overlayDepthVerified || !g_nearViewport) return false;
    // Only the known CCompassObjectives world-tile recipe. Keep late motion
    // correction even when an unfamiliar recipe cannot use this depth route.
    if(resource[0x8E] || *(const unsigned*)(resource+0x90)!=1
        || *(const unsigned*)(resource+0x94)!=1) return false;
    const auto commands=*(uint8_t* const*)(resource+0x68);
    const unsigned count=*(const unsigned*)(resource+0x6C); // OverlayData checked
    for(unsigned i=0;i<count;++i) {
        const auto c=commands+i*0x38;
        if(*(const unsigned*)c!=0 || *(const unsigned*)(c+4)!=0x81
            || *(const unsigned*)(c+8)!=0) return false;
    }
    memcpy(view.commands,commands,count*0x38);
    unsigned nearMask=0;
    for(unsigned i=0;i<count;++i) {
        auto& mask=*(unsigned*)(view.commands+i*0x38+0x18);
        nearMask|=mask;mask=0;
    }
    // 103A205E/103A2C88: bypass the special view-mask submission and use the
    // regular 3D tile queue. 103A2C77: a command +18 mask would otherwise select
    // OpaqueNearZ (pass 4), so clear it in the copy as well. The result is the
    // native Opaque world pass (0), with its normal per-pixel depth test.
    // Native buffers, textures, vertices, state flags and geometry stay intact.
    *(unsigned*)(view.resource+0x94)=0;
    *(uint8_t**)(view.resource+0x68)=view.commands;
    const LONG draws=InterlockedIncrement(&overlayDepthDraws);
    if(draws<=4) LOG("interaction-21 screen depth: commands=%u nearMask=%08x specialViewMask=1 -> world opaque",count,nearMask);
    return true;
}
static void FitHandheldScreen(OverlayView& view,const Overlay& source) {
    if(!source.handheldGps || source.screenWidth<=0 || source.screenHeight<=0
        || gameaddr::Detect()!=gameaddr::GOG) return;
    // Overdraw the narrow green strip on the top and left inside the bezel.
    // Keep the right and bottom edges fixed and retain the native tile pass.
    for(unsigned i=1;i<source.count;++i) {
        auto& tile=view.matrices[i];
        for(unsigned axis=0;axis<3;++axis) {
            tile[12+axis]+=
                (-tile[axis]*source.screenWidth*HandheldLeftCoverage+tile[4+axis]*source.screenHeight*HandheldTopCoverage)*.5f;
            tile[axis]*=1.f+HandheldLeftCoverage;
            tile[4+axis]*=1.f+HandheldTopCoverage;
        }
    }
    static thread_local bool logged=false;
    if(!logged) {
        LOG("handheld GPS map: extended top and left tile coverage for %.3fx%.3f screen",
            source.screenWidth,source.screenHeight);
        logged=true;
    }
}
static bool DepthTestHandheld(OverlayView& view,const Overlay& source,const uint8_t* resource) {
    if(!source.handheldGps || !g_c.worldBodyOcclusion || source.screenWidth<=0 || source.screenHeight<=0) return false;
    const bool depth=WorldOverlayDepth(view,resource);
    static thread_local bool reported[2]{};
    if(!reported[depth]) {
        const auto* command=*reinterpret_cast<uint8_t* const*>(resource+0x68);
        LOG("handheld GPS map: %s, recipe=%u/%u/%u/%u",
            depth ? "world depth" : "native depth fallback",
            *reinterpret_cast<const unsigned*>(resource+0x94),*reinterpret_cast<const unsigned*>(command),
            *reinterpret_cast<const unsigned*>(command+4),*reinterpret_cast<const unsigned*>(command+8));
        reported[depth]=true;
    }
    if(!depth) return false;
    // The bezel and the paper map already draw in world depth. Bias just
    // the display plane forward enough to avoid fighting its recessed glass.
    for(unsigned i=1;i<source.count;++i) {
        auto& tile=view.matrices[i];
        const auto normal=Read3(tile.data()+8);
        const float length=sqrtf(DotProduct(normal,normal));
        if(length>1e-6f)
            for(unsigned k=0;k<3;++k) tile[12+k]+=tile[8+k]*(HandheldTileLift/length);
    }
    return true;
}
static uint8_t* PresentOverlay(uint8_t* resource,const uint64_t* handle) {
    const bool canCorrect=eye && render.map && overlayViewNext<OverlayViews;
    if(!canCorrect && !collectingEyeMapScreen) return resource;
    if(!handle || IsBadReadPtr(handle,8)) return resource;
    if(eye && render.map && overlayViewNext>=OverlayViews) ++overlayMisses.capacity;
    const Matrix* matrices;unsigned count;
    if(!OverlayData(resource,matrices,count)) return resource;
    const DWORD now=GetTickCount();
    Lock();const Overlay* match=nullptr;bool ambiguous=false,rawMatch=false;
    uintptr_t nativeOwner=0;
    const Overlay* nativeFit=nullptr;
    bool nativeAmbiguous=false;
    for(unsigned i=0;i<OverlayHistory;++i) {
        const auto& s=overlays[(overlayNext+OverlayHistory-1-i)%OverlayHistory];
        if(s.handle!=*handle) continue;
        if(s.count!=count) continue;
        if(memcmp(s.raw,matrices,count*64)) continue;
        rawMatch=true;
        if(collectingEyeMapScreen && now-s.updated<200) {
            if(nativeOwner && nativeOwner!=s.owner.entity) nativeAmbiguous=true;
            nativeOwner=s.owner.entity;
            if(!nativeFit && s.handheldGps && s.screenWidth>0 && s.screenHeight>0) nativeFit=&s;
        }
        if(!canCorrect || s.owner.side<0 || !Compatible(s.owner.source)) continue;
        if(match && (match->owner.entity!=s.owner.entity || match->owner.side!=s.owner.side
            || !Equivalent(match->owner.source,s.owner.source,s.owner.side))) ambiguous=true;
        if(!match) match=&s;
    }
    Matrix delta[3],worldDelta;
    const bool correct=match && !ambiguous && Deltas(match->owner.source,delta,&worldDelta,match->owner.side);
    if(correct) {
        auto& view=overlayViews[overlayViewNext];bool valid=true;
        view.matrices[0]=matrices[0];
        for(unsigned i=1;i<count;++i) {
            auto relative=matrices[i];
            for(unsigned k=0;k<3;++k) relative[12+k]-=match->owner.source.root[12+k];
            auto corrected=Multiply(relative,worldDelta);
            for(unsigned k=0;k<3;++k) corrected[12+k]+=match->owner.source.root[12+k];
            valid=valid && detail::Affine(corrected);view.matrices[i]=corrected;
        }
        if(valid) {
            memcpy(view.resource,resource,sizeof view.resource);
            *(Matrix**)(view.resource+0x5C)=view.matrices;
            bool worldDepth=false;
            if(match->handheldGps) {
                FitHandheldScreen(view,*match);
                worldDepth=DepthTestHandheld(view,*match,resource);
            } else {
                WorldOverlayDepth(view,resource);
            }
            RememberEyeMapScreen(match->owner.entity,view.matrices[1],true,worldDepth);
            ++overlayViewNext;InterlockedIncrement(&overlayDraws[match->owner.side]);
            Record(3,view.resource,match->owner.source,delta,match->owner.side);
            Unlock();return view.resource;
        }
    }
    if(nativeOwner && !nativeAmbiguous) {
        if(nativeFit && overlayViewNext<OverlayViews) {
            auto& view=overlayViews[overlayViewNext++];
            memcpy(view.resource,resource,sizeof view.resource);
            memcpy(view.matrices,matrices,count*sizeof(Matrix));
            *(Matrix**)(view.resource+0x5C)=view.matrices;
            FitHandheldScreen(view,*nativeFit);
            const bool worldDepth=DepthTestHandheld(view,*nativeFit,resource);
            RememberEyeMapScreen(nativeOwner,view.matrices[1],false,worldDepth);
            Unlock();return view.resource;
        }
        RememberEyeMapScreen(nativeOwner,matrices[1],false);
    }
    Unlock();
    if(!canCorrect) return resource;
    if(ambiguous) ++overlayMisses.ambiguous;
    else if(match) ++overlayMisses.transform;
    else if(rawMatch) ++overlayMisses.context;
    else ++overlayMisses.source;
    return resource;
}
