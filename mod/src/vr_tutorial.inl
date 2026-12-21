// Included by main.cpp after the common OpenXR menu drawing code.
#include "common/objective_notice.h"
#include "common/russian_tutorial.h"
#include "notebook_display.h"
namespace vr_help=fc2vr::tutorial;

static bool g_monocularHelp=true;
static vr_help::Settings ReadTutorialSettings() {
    using notebook::Id;
    const auto values=ReadNotebookSettings();
    vr_help::Settings settings;
    settings.bindings=notebook::ReadBindings(values);
    settings.steamVr=xr::SteamVrRuntime();
    xr::HandState hands[2]{};XrPosef head{};bool valid=false;
    if(xr::InputSnapshot(hands,head,valid)) {
        settings.frameLeft=hands[0].frameLayout;
        settings.frameRight=hands[1].frameLayout;
        settings.indexLeft=hands[0].indexLayout;
    }
    settings.driver=controls::VehicleMode()==1;
    settings.radioDashboard=values[Id::RadioDisplay]!=0;
    settings.hold=values[Id::WeaponGrip]!=0;
    settings.separate=values[Id::HolsterLayout]!=0;
    settings.physicalGrenades=values[Id::PhysicalGrenades]!=0;
    settings.arc=values[Id::ThrowArc]!=0;
    settings.scopeGrip=values[Id::ScopeNeedsGrip]!=0;
    settings.manualPistol=values[Id::PistolReload]!=0;
    settings.steering=values[Id::MotionSteering]!=0;
    settings.handbrakeA=values[Id::HandbrakeA]!=0;
    settings.turret=values[Id::TurretMotion]!=0;
    settings.repair=arms::VehicleRepairRequested();
    settings.armSprint=values[Id::ArmSwingSprint]!=0;
    settings.gripUse=values[Id::GripInteract]!=0;
    if(controls::NormalControls() && arms::WeaponVisibleForHud() && !controls::MonocularOut())
        settings.reload=arms::ReloadTutorial();
    settings.physicalJam=settings.reload==vr_help::Lesson::Jam;
    settings.iedHandAim=arms::IedHandAim();
    settings.chargingTrigger=values[Id::ChargingInput]!=0;
    settings.monocular=g_monocularHelp;
    settings.machete=values[Id::MacheteHits]!=0;
    settings.mapStatus=values[Id::MapClock] || values[Id::MapHealth];
    return settings;
}

using TutorialLookup_t=const wchar_t* (__fastcall*)(void*,void*,uint32_t,uint32_t,uint32_t);
static TutorialLookup_t o_TutorialLookup=nullptr;
static const wchar_t* __fastcall Hook_TutorialLookup(void* self,void* edx,uint32_t first,uint32_t second,uint32_t third) {
    const auto* native=o_TutorialLookup(self,edx,first,second,third);
    if(!controls::Active() || !native || !*native) return native;
    // Script lookups and stock UI lookups can put the tutorial section at different
    // levels of the table. Probe the same level and keep the installed language.
    const bool sectionFirst=first==vr_help::Section;
    if(!sectionFirst && third!=vr_help::Section) return native;
    const uint32_t key=sectionFirst?second:first,header=vr_help::Crc("TU10_HEADER");
    const auto* languageProbe=sectionFirst?o_TutorialLookup(self,edx,first,header,third):
        o_TutorialLookup(self,edx,header,second,third);
    if(!languageProbe) return native;
    const bool english=std::wcscmp(languageProbe,L"PICK UP")==0;
    if(!english && (fc2vr::language::DisplayLanguage() != fc2vr::language::Language::Russian || *languageProbe < L'\u0400' || *languageProbe > L'\u04ff')) return native;
    try {
        auto text=english ? vr_help::HandedText(vr_help::NativeText(key,ReadTutorialSettings()),xr::LeftHanded())
                          : vr_help::RussianCarText(key,ReadTutorialSettings());
        if(text.empty()) return native;
        // UI owners can keep the pointer after the lookup returns.
        static std::mutex lock;
        static std::set<std::wstring> strings;
        const std::lock_guard<std::mutex> hold(lock);
        return strings.emplace(std::move(text)).first->c_str();
    } catch(const std::exception&) {
        return native;
    }
}
static void InstallTutorialTextHook() {
    constexpr uint8_t pro[]={0x83,0xec,0x08,0x8b,0x44,0x24,0x14};
    if(gameaddr::Verified())
        LOG("HUD: VR tutorial text hook %d",PatchJmpN(gameaddr::LocalAddress(g_base,0x104C4600),
            pro,sizeof pro,(void*)&Hook_TutorialLookup,(void**)&o_TutorialLookup));
}

static vr_help::Session g_tutorialSession;
static vr_help::IntroTiming g_introTiming;
// The notebook and launcher already save personal choices beside this DLL.
static void TutorialProgress(bool save) {
    char path[MAX_PATH],value[32]={};
    snprintf(path,sizeof path,"%sfc2vr.ini",g_dir);
    if(save) {
        snprintf(value,sizeof value,"%016llx",static_cast<unsigned long long>(g_tutorialSession.shown));
        if(!WritePrivateProfileStringA("VRFieldNotes","Shown",value,path))
            LOG("HUD: could not save field-note history (%lu)",GetLastError());
    } else {
        GetPrivateProfileStringA("VRFieldNotes","Shown","0",value,sizeof value,path);
        char* end=nullptr;
        const auto mask=strtoull(value,&end,16);
        if(end!=value && !*end) g_tutorialSession.shown=mask;
    }
}
static XrPosef g_tutorialPose{};
static vr_help::Lesson g_tutorialDrawn=vr_help::Lesson::None;
static double g_holsterHelpSince=0;
static fc2vr::weapon_swap::Offer g_drawnPickup;
static uint64_t g_cardTextureRevision=0;

static const wchar_t* PickupName(uint32_t id) {
    // Use the same Items lookup as the native shop. Read the current localization
    // manager afresh because it belongs to the game.
    if(!id || !o_TutorialLookup) return nullptr;
    const auto address=gameaddr::LocalAddress(g_base,0x11593b68);
    void* manager=address?*reinterpret_cast<void**>(address):nullptr;
    if(!manager) return nullptr;
    const auto* name=o_TutorialLookup(manager,nullptr,vr_help::Crc("Items"),id,0x079c5159);
    return name && *name && std::wcscmp(name,L" ")!=0?name:nullptr;
}

// The ObjectiveBox movie also carries other announcements. Match its current
// Magma text against the installed Mission table before changing the layout.
static bool IsNativeObjectiveUpdate(const uint8_t* textWidget) {
    using namespace fc2vr::hud_notice;
    if(!o_TutorialLookup) return false;
    const auto text=ReadObjectiveTitle(textWidget,[](const void* p,std::size_t size){return !IsBadReadPtr(p,size);});
    if(text.empty()) return false;

    const auto address=gameaddr::LocalAddress(g_base,0x11593b68);
    auto* manager=address?*reinterpret_cast<void**>(address):nullptr;
    if(!manager) return false;
    // Both eyes share the installed translation. Keep a bounded copy because
    // the game can replace its localization manager when the UI changes.
    static thread_local void* previousManager=nullptr;
    static thread_local wchar_t label[MaxObjectiveTitle+1]{};
    static thread_local std::size_t labelLength=0;
    if(manager!=previousManager) {
        const auto* native=o_TutorialLookup(manager,nullptr,vr_help::Crc("Mission"),
                                            vr_help::Crc("OBJECTIVE_UPDATED"),0x079c5159);
        if(!native || !*native) return false;
        const auto size=wcsnlen(native,MaxObjectiveTitle+1);
        if(size>MaxObjectiveTitle || (size==1 && native[0]==L' ')) return false;
        std::copy_n(native,size,label);
        labelLength=size;
        previousManager=manager;
    }
    return IsObjectiveTitle(text,{label,labelLength});
}

static void SuspendTutorials() {
    g_holsterHelpSince=0;
    g_introTiming.visible=vr_help::Lesson::None;
    g_tutorialSession.Update(NowMs(),false,{});
    g_tutorialDrawn=vr_help::Lesson::None;
    g_drawnPickup={};
}

static bool DrawTutorialCard(const vr_help::Card& card,float panelWidth) {
    const int width=xr::MenuW,height=xr::MenuH;
    static HDC dc=nullptr;
    static HBITMAP bitmap=nullptr;
    static uint32_t* bits=nullptr;
    static HFONT titleFont=nullptr,bodyFont=nullptr,compactBodyFont=nullptr;
    static HBRUSH marginInk=nullptr,ruleInk=nullptr;
    if(!dc) {
        dc=CreateCompatibleDC(nullptr);
        BITMAPINFO info{};
        info.bmiHeader.biSize=sizeof info.bmiHeader;
        info.bmiHeader.biWidth=width;
        info.bmiHeader.biHeight=-height;
        info.bmiHeader.biPlanes=1;
        info.bmiHeader.biBitCount=32;
        bitmap=CreateDIBSection(dc,&info,DIB_RGB_COLORS,(void**)&bits,nullptr,0);
        if(dc && bitmap) SelectObject(dc,bitmap);
        titleFont=CreateFontW(-33,0,0,0,FW_SEMIBOLD,FALSE,FALSE,FALSE,DEFAULT_CHARSET,0,0,ANTIALIASED_QUALITY,0,L"Segoe UI");
        bodyFont=CreateFontW(-26,0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,0,0,ANTIALIASED_QUALITY,0,L"Segoe UI");
        compactBodyFont=CreateFontW(-22,0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,0,0,ANTIALIASED_QUALITY,0,L"Segoe UI");
        marginInk=CreateSolidBrush(RGB(147,70,43));
        ruleInk=CreateSolidBrush(RGB(166,144,104));
        SetBkMode(dc,TRANSPARENT);
    }
    if(!bits || !titleFont || !bodyFont || !compactBodyFont || !marginInk || !ruleInk || !card.title || card.text.empty()) return false;
    static uint32_t pixels[xr::MenuW*xr::MenuH];
    static std::wstring previousTitle,previousText;
    if(previousTitle==card.title && previousText==card.text) {
        const bool resident=g_cardTextureRevision==xr::MenuPixelsRevision();
        xr::SetMenu(resident?nullptr:pixels,g_tutorialPose,panelWidth);
        g_cardTextureRevision=xr::MenuPixelsRevision();
        return true;
    }
    constexpr int paperMargin=15, left=53, right=45;
    SelectObject(dc,bodyFont);
    RECT measure{0,0,width-left-right,0};
    constexpr UINT wrap=DT_WORDBREAK|DT_NOPREFIX;
    DrawTextW(dc,card.text.c_str(),-1,&measure,DT_CALCRECT|wrap);
    HFONT selectedBody=bodyFont;
    if (measure.bottom > height-111) {
        selectedBody=compactBodyFont;
        SelectObject(dc,selectedBody);
        measure={0,0,width-left-right,0};
        DrawTextW(dc,card.text.c_str(),-1,&measure,DT_CALCRECT|wrap);
    }
    const int panelHeight=std::min(height-12,static_cast<int>(measure.bottom)+99);
    const int top=(height-panelHeight)/2, bottom=top+panelHeight;

    // Lightly mottled stock with worn corners. The pixels only change when a new card appears.
    for (int y=top;y<bottom;++y) {
        const int edge=std::max({0,5-(y-top),5-(bottom-1-y)});
        for (int x=paperMargin+edge;x<width-paperMargin-edge;++x) {
            uint32_t grain=uint32_t(x+y*width)*0x9e3779b9u;
            grain^=grain>>13;
            const int age=int(grain&7u)+6*(y-top)/panelHeight;
            bits[y*width+x]=uint32_t((230-age)<<16 | (213-age)<<8 | (175-age));
        }
    }
    const RECT margin{32,top+18,34,bottom-17},rule{left,top+63,width-right,top+65};
    FillRect(dc,&margin,marginInk);
    FillRect(dc,&rule,ruleInk);
    RECT title{left,top+16,width-right,top+59};
    SelectObject(dc,titleFont);
    SetTextColor(dc,RGB(56,44,30));
    DrawTextW(dc,card.title,-1,&title,DT_SINGLELINE|DT_NOPREFIX);
    RECT body{left,top+73,width-right,bottom-12};
    SelectObject(dc,selectedBody);
    SetTextColor(dc,RGB(47,39,29));
    DrawTextW(dc,card.text.c_str(),-1,&body,wrap);
    GdiFlush();
    memset(pixels,0,sizeof pixels);
    for (int y=top;y<bottom;++y) {
        const int edge=std::max({0,5-(y-top),5-(bottom-1-y)});
        for (int x=paperMargin+edge;x<width-paperMargin-edge;++x) {
            const auto p=bits[y*width+x];
            pixels[y*width+x]=0xFF000000u|((p&0xFFu)<<16)|(p&0xFF00u)|((p>>16)&0xFFu);
        }
    }
    xr::SetMenu(pixels,g_tutorialPose,panelWidth);
    previousTitle=card.title;previousText=card.text;
    g_cardTextureRevision=xr::MenuPixelsRevision();
    return true;
}

static void RecordFieldNote(vr_help::Lesson lesson,double now) {
    if(g_introTiming.Readable(lesson,now) && g_tutorialSession.Presented(lesson)) {
        TutorialProgress(true);
        LOG("HUD: VR tutorial %d",int(lesson));
    }
}
static void PresentFieldNote(const xr::FrameViews& fv,double now,vr_help::Lesson selected,
                            const fc2vr::weapon_swap::Offer& pickup,const vr_help::Settings& settings) {
    using vr_help::Lesson;
    if(selected==Lesson::None && !pickup.target) {
        g_introTiming.visible=g_tutorialDrawn=Lesson::None;g_drawnPickup={};return;
    }
    const float width=selected==Lesson::None?.72f:.90f;
    if(g_tutorialDrawn==selected && g_drawnPickup.SamePickup(pickup) && g_cardTextureRevision==xr::MenuPixelsRevision()) {
        xr::SetMenu(nullptr,g_tutorialPose,width);
        RecordFieldNote(selected,now);
        return;
    }
    const XrPosef& head=fv.views[0].pose;
    const V3 center=(ToV3(head.position)+ToV3(fv.views[1].pose.position))*0.5f;
    V3 forward=QRot(head.orientation,{0,0,-1});forward.y=0;
    if(Dot(forward,forward)<0.001f) {g_introTiming.visible=Lesson::None;return;}
    forward=Norm(forward);
    const V3 back=forward*-1.0f,up{0,1,0};
    const V3 pos=center+forward*1.55f+V3{0,-0.41f,0};
    g_tutorialPose={QuatFromBasis(Norm(Cross(up,back)),up,back),{pos.x,pos.y,pos.z}};
    auto card=vr_help::Instructions(selected,settings);
    if(selected==Lesson::Repair && fc2vr::language::DisplayLanguage() == fc2vr::language::Language::Russian)
        card={L"Ремонт вручную", L"Откройте капот, если он есть. Установите ключ, отпустите и снова возьмитесь за рукоятку. Качайте её в стороны. После ремонта снимите ключ."};
    if(pickup.target) {
        const auto* incoming=PickupName(pickup.incoming);
        const auto* outgoing=PickupName(pickup.outgoing);
        card.title=incoming?incoming:L"Weapon pickup";
        card.text=vr_help::SwapConsequence(pickup.category,pickup.replacement!=0,outgoing);
        if(selected==Lesson::Swap) card.text+=L"\n"+vr_help::SwapInstructions(settings);
        DLOG("HUD: pickup preview %ls / %ls",card.title,card.text.c_str());
    }
    card.text=vr_help::HandedText(std::move(card.text),xr::LeftHanded());
    if(DrawTutorialCard(card,width)) {
        g_tutorialDrawn=selected;
        g_drawnPickup=pickup;
        RecordFieldNote(selected,now);
    } else SuspendTutorials();
}

static void TutorialTick(const xr::FrameViews& fv) {
    using vr_help::Lesson;
    const bool map=controls::MapPresentation() && controls::MapControls() && !controls::MonocularOut();
    const int vehicle=controls::VehicleMode();
    const bool onFoot=controls::NormalControls() && !vehicle && !controls::MapOpen();
    const bool mounted=controls::MountedWeapon();
    const bool peaceful=controls::WalkingBriefing() && !map;
    const double now=NowMs();
    const bool menu=controls::MenuControls() || notebook::MenuVisibleForCapture();
    const bool loading=controls::LoadingControls();
    const bool campaign=native_notice::campaignVisible.load();
    g_introTiming.Frame(now,g_cleanHud || menu || loading || campaign || !fv.shouldRender);
    if(g_cleanHud || !fv.shouldRender || !fv.HasTrackedHead() || !controls::Active()
        || !xr::InputCurrent() || menu || loading
        || controls::CinematicControls() || controls::PhoneOut() || controls::PassiveRide()
        || g_loadingPresentation.Active(loading)
        || g_scopeOn || (g_toast[0] && now<g_toastUntil) || (!onFoot && !peaceful && !map && !vehicle && !mounted)) {
        SuspendTutorials();
        return;
    }

    const auto pickup=(onFoot || peaceful)?controls::ReadWeaponSwap():fc2vr::weapon_swap::Offer{};
    if(!pickup.target && campaign) {SuspendTutorials();return;}
    if(!g_cfg.vrTutorials && !pickup.target) {SuspendTutorials();return;}

    // Read the live owners at a lower rate than the XR refresh. A menu,
    // tracking gap or loading screen still withdraws the card immediately.
    static double sampleAt=0;
    static vr_help::Settings settings;
    static bool loaded=false;
    if(!loaded) {TutorialProgress(false);loaded=true;}
    if(g_cfg.vrTutorials && now>=sampleAt) {
        sampleAt=now+150;
        settings=ReadTutorialSettings();
    }
    if(pickup.target) {
        const auto lesson=g_tutorialSession.Update(now,g_cfg.vrTutorials && controls::WeaponSwapLessonPending(),{Lesson::Swap});
        PresentFieldNote(fv,now,lesson,pickup,settings);
        return;
    }
    uintptr_t iedOwner=0;
    const bool ied=onFoot && arms::IedMode(iedOwner)>=0;
    const bool grenade=onFoot && controls::PhysicalThrowHand()>=0;
    const bool repair=onFoot && arms::VehicleRepairOwnsHands();
    const bool swim=onFoot && arms::Swimming();
    const bool haveWeapon=onFoot && !ied && !swim && arms::WeaponVisibleForHud();
    const bool driving=vehicle==1 && !map;
    const bool mortar=onFoot && controls::MortarControls();
    const bool ordinary=onFoot && !ied && !swim && !repair && !mortar
        && !controls::MonocularOut() && arms::LocalPawnIdentity();
    if(!ordinary) g_holsterHelpSince=0;
    else if(!g_holsterHelpSince) g_holsterHelpSince=now;
    const bool introduce=g_introTiming.Ready(now);
    const bool teachHolsters=introduce && ordinary && now-g_holsterHelpSince>=1500;
    const bool canTeachGrip=introduce && settings.gripUse && (ordinary || peaceful) && !map && !mounted
        && !vehicle && !grenade && !arms::ClimbingActive() && !controls::WeaponSwapAiming();
    // Once drawn, leave the instructions readable when the player turns away
    // from the object. A scripted HUD prompt or a different activity still wins.
    const bool teachGrip=canTeachGrip && (g_tutorialSession.active==Lesson::GripInteract
        || (!g_tutorialSession.Seen(Lesson::GripInteract) && arms::GripInteractionOffered()));
    const Lesson selected=g_tutorialSession.Update(now,true,{
        ied && controls::IedControls()?Lesson::Ied:Lesson::None,
        grenade?Lesson::Grenade:Lesson::None,
        repair?Lesson::Repair:Lesson::None,
        introduce && map?Lesson::Map:Lesson::None,
        mounted && settings.turret?Lesson::Turret:Lesson::None,
        driving && !mounted && controls::DriverSidearmSeat() && controls::DriverSidearmAvailable()?Lesson::DriverSidearm:Lesson::None,
        driving?(controls::BoatDriver()?Lesson::Boat:Lesson::Steering):Lesson::None,
        introduce && driving && !mounted && !controls::MapControls() && !controls::DrivingSidearm()
            && !freecam::BlocksGameplay() && radio::ControlsEnabled()
            ?g_tutorialSession.RadioFieldNote(radio::TrackCount()):Lesson::None,
        swim && arms::MotionSwimmingEnabled()?Lesson::Swim:Lesson::None,
        onFoot && arms::ClimbingActive()?Lesson::Climb:Lesson::None,
        teachGrip?Lesson::GripInteract:Lesson::None,
        onFoot && controls::FlashlightOn()?Lesson::Flashlight:Lesson::None,
        onFoot && controls::MotionSprintCurrent()?Lesson::Sprint:Lesson::None,
        teachHolsters?Lesson::Holsters:Lesson::None,
        vr_help::ReloadFieldNote(settings.reload,haveWeapon,teachHolsters,mortar,mortar && arms::MortarPhysicalMode()),
        teachHolsters && haveWeapon && controls::MacheteEquipped() && settings.machete?Lesson::Machete:Lesson::None,
        teachHolsters && haveWeapon && !controls::MacheteEquipped() && settings.scopeGrip?Lesson::Support:Lesson::None,
        teachHolsters && haveWeapon && arms::ManualAmmoPouchAvailable()?Lesson::AmmoPouch:Lesson::None,
    });
    PresentFieldNote(fv,now,selected,{},settings);
}
