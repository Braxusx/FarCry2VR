#include "common/seat_center.h"
// main.cpp - Far Cry 2 VR (Steam v1.03, Dunia.dll SHA256 6353936a...862765, DX10 renderer)
//
// Loaded as a dinput8.dll proxy from FarCry2\bin. Stereo is produced inside the engine:
// CSceneRenderer::RenderFrame calls RenderViewport (vtbl[4], 0x1033F6F0) once per 3D viewport;
// we intercept the main-loop call (return address 0x1034626A) and run the original once per eye
// with a per-eye render camera (viewport+0x3F0). After each pass the backbuffer holds that eye's
// finished, post-processed 3D image (the HUD is drawn later by Render2DView), which is copied
// into a shared texture and submitted to OpenXR.
#include <smmintrin.h>
#include <x86intrin.h>
#include <vector>
#include <windows.h>
#include "load_limiter.h"
#include <d3d10_1.h>
#include <wrl/client.h>
#include <dxgi.h>
#include <cmath>
#include <cstdio>
#include <cstdarg>
#include <cstdint>
#include <cstring>
#include <algorithm>
#include "xr.h"
#include "common/safehouse_sleep.h"
#include "radio_archives.h"
#include "controls.h"
#include "radio.h"
#include "common/radio_dial.h"
#include "arms.h"
#include "wristwatch.h"
#include "physical_scope_draw.h"
#include "common/physical_scope.h"
#include "common/optic_trials.h"
#include "common/setting_lease.h"
#include "log.h"
#include "xr_layer_session.h"
#include "diag.h"
#include "dxdiag_startup.h"
#include "gameaddr.h"
#include "perf.h"
#include "hang.h"
#include "dlss_fc2.h"
#include "dlss_skin.h"
#include "road_vertex.h"
#include "body_yaw_fixture.h"
#include "grass_facing_dx10.h"
namespace sounddiag { void Tick(); }
#include "afw_fc2.h"
#include "common/pose_frame.h"
#include "common/controller_fit.h"
#include "common/body_transport.h"
#include "common/room_scale.h"
#include "common/mounted_view.h"
#include "common/driver_seat_view.h"
#include "common/physical_crouch.h"
#include "common/prone.h"
#include "common/prone_clothing.h"
#include "common/view_comfort.h"
#include "common/reset_height.h"
#include "common/ride_detector.h"
#include "common/quad_view.h"
#include "common/diagnostic_gate.h"
#include "common/diagnostic_memory.h"
#include "common/loading_presentation.h"
#include "common/interaction_prompt.h"
#include "common/native_loading_fast.h"
#include "common/loading_reference.h"
#include "common/desktop_mirror.h"
#include "common/scope_release.h"
#include "common/monocular_presentation.h"
#include "common/support_pose.h"
#include "common/vr_tutorial.h"
#include <set>
#include <cwchar>
#include <mutex>
#include "notebook.h"
#include "notebook_persistence.h"
#include "audio_diagnostics.h"
#include "rescue_filter.h"
#include "freecam.h"
#include "freecam_desktop_input.h"
#include "freecam_safety.h"
#include "vehicle_player.h"
#include "vehicle_speed.h"
#include "driver_graph.h"
#include "native_call.h"
#include "sprint_stick_turn.h"
#include "vehicle_durability.h"
#include "outposts.h"
#include "crossbow_reload.h"
#include "common/geometry_jobs.h"
#include "common/frame_pacing.h"
#include "common/render_visibility_config.h"
#include "common/barge_render.h"
#include "common/scene_job_scheduler.h"
#include "../../version.h"
#include "visibility_reuse.inl"

// ============================================================ logging
static CRITICAL_SECTION g_logCs;
static FILE* g_log = nullptr;
volatile bool g_diagLog = false;
static char g_dir[MAX_PATH] = "";
#include "map_alternative.inl"

void LogWrite(const char* fmt, ...) {
    if (!g_log) return;
    EnterCriticalSection(&g_logCs);
    if (!g_log) { LeaveCriticalSection(&g_logCs); return; }   // handed over to the next process (vr_startup::Again)
    SYSTEMTIME t; GetLocalTime(&t);
    fprintf(g_log, "[%02d:%02d:%02d.%03d] ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    va_list a; va_start(a, fmt); vfprintf(g_log, fmt, a); va_end(a);
    fputc('\n', g_log); fflush(g_log);
    LeaveCriticalSection(&g_logCs);
}

// 32-bit address space report: total/available virtual memory and the largest free block.
static void LogVA(const char* tag) {
    MEMORYSTATUSEX ms{ sizeof(ms) }; GlobalMemoryStatusEx(&ms);
    MEMORY_BASIC_INFORMATION mbi; uintptr_t a = 0x10000, largest = 0;
    while (a < 0xFFFF0000u && VirtualQuery((void*)a, &mbi, sizeof(mbi))) {
        if (mbi.State == MEM_FREE && mbi.RegionSize > largest) largest = mbi.RegionSize;
        uintptr_t next = (uintptr_t)mbi.BaseAddress + mbi.RegionSize;
        if (next <= a) break; a = next;
    }
    LogWrite("VA[%s]: total=%llu MB avail=%llu MB largestFree=%u MB", tag,
             ms.ullTotalVirtual >> 20, ms.ullAvailVirtual >> 20, (unsigned)(largest >> 20));
}

// ============================================================ config (fc2vr.ini next to the DLL)
struct Config {
    int   enable = 1;           // 0 = load but never touch rendering
    float worldScale = 1.0f;    // game units per metre
    float cullMargin = 1.25f;   // culling-frustum enlargement over the union of both eye FOVs
    int   adaptiveDetail = 1;     // cull mode 1/3: widen the detail (LOD) FOV toward the VR FOV while the CPU misses the frame budget
    float adaptiveTarget = 10.0f; // ms of main-thread work per frame to stay under
    float adaptiveMax = 1.0f;     // how far toward the VR FOV it may go (0..1)
    float renderScale = 1.0f;   // eye resolution relative to the headset's recommended size
    int steadyCam = 1;          // SteadyCamera: no camera bob / sway while running (v209)
    float monoForward = 0.30f;
    float flashForward = 0.10f;   // FlashlightForward (v220)  // MonocularForward: the monocular view starts this far in front of the eye (past the hand)
    int   dpiAware = 1;           // see DllMain
    bool controllerDiagnostics=false;
    float heightAdapt = 15.0f;    // seconds for the height reference to follow sustained posture (0 = fixed at recenter)
    float heightOffset = 0.0f;
    int   fixNearPass = 1;
    int   hudLayer = 1;           // HUD/menus as a separate quad layer
    float hudDistance = 3.0f;     // metres
    float hudFov = 60.0f;         // angular width of the HUD quad, degrees        // weapon/arms near pass uses the eye's off-axis projection
    float menuDistance = 3.0f;    // metres to the menu/loading screen
    float menuWidth = 2.4f;       // metres
    int worldPanels = 1;         // HUD/menu/movie panels stay in LOCAL space until reopened/recentered
    bool radioDisplay = true;
    int cinematicPanels = 0;     // opt-in flat presentation for scripted 3D scenes, independent of panel anchoring
    int sceneViewMatchNative = 1; // use the render camera's body sample outside vehicles too
    int   uiMode = 1;             // 1 = per-eye UI viewport: centred on the gun's aim point, scaled (fixes doubled reticle/menus)
    float uiDepth = 6.0f;         // metres: distance at which the UI converges (aim point)
    float uiScale = 0.7f;         // UI size relative to the eye image
    char  uiSkipTex[512] = "256x512x71v18";
    int   uiBoxProbe = 0, uiBoxProbe2 = 0, uiVertDump = 0;         // v234 test: log where small HUD draws land
    int   uiPromptCenter = 1;     // v234: the interaction hand icon is drawn at the centre of the view (over the object)
    char  uiPromptTex[160] = "64x64x77v6#4b9ead2e";   // the hand print first (measured), then any draws that always move with it   // UI textures (WxHxFormat, comma-separated) not drawn into the layer
    int   reticleTexMax = 256;      // UI draws whose texture has at most this many texels go to the aim-locked reticle layer
    int   fixBouncingNpcs = 1, npcFixThreads = 1, npcFixJobThreads = 1;
    bool  visibilityReuse = true;
    bool  stereoOcclusion = false;
    int   scopeMode = 1;              // flat screen for binoculars / scopes
     // seconds; gentle controller rotation filtering inside the eye box
    float scopeFovRatio = 0.6f;       // zoom is detected when the camera FOV drops below this fraction of normal
    float scopeDistance = 1.5f, scopeWidth = 1.2f;   // metres
    int   scopeFollowHead = 0;        // 0 = screen stays where you looked when zooming, 1 = follows the head
    int   devConsole = 0;             // 1 = "devmodeon" console command works, 2 = dev mode on automatically
    int   symmetricFov = 1;          // render each eye with a symmetric frustum (fixes water reflection streaks)
    float overscanH = 0.15f, overscanV = 0.25f;
    int   shadowFix = 1;
    int shadowExpanded = 0;       // ShadowExpanded: opt into the costly expanded cascade coverage
    float shadowFarScale = 3.0f;   // last sun shadow cascade range x this (1 = game)
    float shadowRadial = 7.0f;     // sun shadow cascades centered on the eye, radius = range x this (0 = game's fit)
    float grabDistance = 0.15f;
    int   scopeGameReticle = 1; float scopeAmmoSize = 0.28f, scopeAmmoX = 0.59f, scopeAmmoY = -0.30f; int hideStatusHud = 1, scopeAmmoMask = 1, scopeAmmoKey = 12, scopeAmmoLight = 90, scopeAmmoOwn = 1, hidePrompts = 0, hideHurt = 0, ironSights = 0; float scopeTestMs = 500.0f;
    int   scopeInstant = 1; int scopeNeedsGrip = 1;   // scope view only with the left hand on the weapon   // scoped weapons: scope view opens/closes with the face distance, no raise animation
    int   scopeRound = 1; float scopeRoundSize = 0.8f, scopeHudX = 0.83f, scopeHudY = 0.925f;   // round scope window, ammo crop
    int   scopeFromWeapon = 1; float scopeSmoothing = 0.06f; float scopeForward = 1.0f;   // v234 test 87: the scope camera this far along the sight line (m)   // scope view follows the weapon (s of smoothing)
    int   reticleDot = 1; float reticleDistance = 10.0f, reticleSize = 0.06f;   // aiming dot
    int   ammoPanel = 1; float ammoPanelWidth = 0.055f, ammoPanelRight = 0.05f, ammoPanelRight2 = 0.06f, ammoPanelUp = 0.04f, ammoPanelFwd = 0.06f, ammoPanelYaw = 20.0f, ammoPanelTilt = 15.0f;
    int   vrTutorials = 1, grenPanel = 1; float grenPanelWidth = 0.045f, grenPanelLeft = 0.06f, grenPanelUp = 0.02f, grenPanelFwd = 0.0f, grenPanelSecs = 3.0f, grenPanelTilt = 30.0f;
    int   mapClock = 1, mapClock24 = 0; float mapClockWidth = 0.07f, mapClockUp = 0.0f;
    int   noDesktopVsync = 1;   // v234: DesktopVsync=0
    int   desktopMirror = 1;   // notebook runtime preference; black desktop during an active VR session
    int   gpuHandover = 1;      // v234 test 54: EndFrameWait=0
    int   shadowSnap = 1;       // v234 test 74: ShadowSnap - sun shadow zones move in whole shadow-map pixels
    int   dxvk = 0;             // v234 test 57: Dxvk=1 - DXVK trial (bin\\dxvk\\dxgi.dll + d3d11.dll)
    int   mapHealth = 1; float mapHealthWidth = 0.06f, mapPanelGap = 0.004f;   // v234: health + syrettes beside the clock under the map   // v234: clock under the map   // v234: grenade counter by the left hand   // v234: ammo panel beside the weapon    // m: left hand this close to the foregrip + left grip = two-handed
    int   shadowMapSize = 2720;    // sun shadow cascade resolution (game: 2048 at Ultra High), max 2730, 0 = game's           // sun shadow cascades cover the whole VR view in cull mode 1   // hidden extra render area per side (fraction of the half-FOV) for screen-space reflections
    int   hangWatch = 0;            // freeze/crash reports (fc2vr_hang_N.txt/.dmp)
    float pauseMenuScale = 0.75f;  // in-game pause menu panel size factor (on top of HudScale)
    float hudScale = 0.8f;        // extra scale of the head-locked menu/prompt layer
    float lodScaleMul = 2.0f, killLodScaleMul = 3.0f, clustersLodScaleMul = 2.0f, realTreesLodScaleMul = 2.0f, detailDistMul = 2.0f, minSizeMul = 0.5f;
    float uiHeadY = 0.0f;         // metres: vertical offset of the head-locked UI layer
    int   cullMode = 1;           // see g_cullMode
    int   shareShadows = 1;       // render the shadow maps once per frame (left eye) and reuse them for the right eye
    int   uiScope = 2;            // 0 = only while the UI's own render target is bound, 1 = whole UI tail    // metres added to the view height (negative = lower)
    int   profile = 0;            // 1 = continuous CPU+GPU; 2 = bounded armed CPU+GPU; 3 = GPU timings only
    int   skipRedundantReset = 1; // skip swap-chain resizes that change nothing (breaks a per-frame resize loop)
    int   recenterKey = VK_F8;
    int   toggleKey = VK_F9;
    int   hudSnap = 0;              // v228 test: HUD + eye snapshots when a UI element appears in gameplay (HudSnap)
    int   vehicleViewPrev = 1;      // legacy fixed-offset selection, used when native matching is disabled
    int   vehicleViewMatchNative = 1; // identify the scene's seat from its unmodified native camera
    int   autoVehicleTrace = 0;     // one bounded capture per process; diagnostics only
    int   onFootTrace = 0;          // OnFootTrace: bounded CPU-only movement trace
    float vehicleViewSmooth = 0.2f; // VehicleViewSmoothing (v232): seconds; 0 = view on the Camera bone in vehicles
    int   devKeys = 0;              // DevKeys: 1 = the developer test keys (F2 F3 F5 F6 F7 F10 F11 Pause) - off for release (v225)
} g_cfg;
static bool g_treeCache = false;
static volatile LONG g_treeCacheHits = 0;
static volatile LONG g_treeParked = 0, g_treeFreed = 0;
static double g_treeMakeMs = 0, g_rfMs = 0; static uint64_t g_rfCycles = 0;   // v234 test 59: render thread CPU cycles inside RenderFrame
static volatile LONG g_resetSkips = 0, g_resetCalls = 0;
static void TreeParkAge();

static SHORT DevKey(int vk);
static float IniF(const char* k, float def) {
    char path[MAX_PATH]; snprintf(path, MAX_PATH, "%sfc2vr.ini", g_dir);
    char buf[64], d[64]; snprintf(d, 64, "%g", def);
    GetPrivateProfileStringA("VR", k, d, buf, 64, path);
    return (float)atof(buf);
}
static std::atomic<bool> g_liveAlignment{false};
static SRWLOCK g_notebookLock=SRWLOCK_INIT;
static std::atomic<int> g_handSmoothingPercent{100};
static std::atomic<bool> g_cleanHud{false};
static std::atomic<HMODULE> g_pendingDriverGraph{nullptr};
static std::atomic<bool> g_rescueFilterReady{false};
// Fixed for this process. The notebook can stage a different choice for next launch.
namespace jackalfix_vr { static bool requested; }
static notebook::Values g_notebookValues;
using CheatBridge=unsigned (__cdecl*)(unsigned,unsigned);
static std::atomic<CheatBridge> g_cheatBridge{nullptr};
static constexpr notebook::Id cheatIds[]={notebook::Id::CheatGodMode,notebook::Id::CheatUnlimitedAmmo,notebook::Id::CheatNoGunJam,notebook::Id::CheatUnlockAllWeapons,notebook::Id::CheatUnlimitedDiamonds};
static unsigned CheatBit(notebook::Id id) {
    for(unsigned i=0;i<std::size(cheatIds);++i)if(id==cheatIds[i])return 1u<<i;
    return 0;
}
static notebook::Mask g_notebookRenderChanged=0;
static std::atomic<bool> g_notebookMalariaReady{false},g_notebookVehicleReady{false};
static std::atomic<bool> g_notebookShadowFitReady{false},g_notebookShadowShareReady{false},g_notebookUiMaskReady{false};
static bool NotebookSettingAvailable(notebook::Id id) {
    using notebook::Id;
    if(const unsigned bit=CheatBit(id)) {
        auto bridge=g_cheatBridge.load();
        return bridge && (bridge(0,0)&(bit<<8));
    }
    if(!controls::NotebookSettingAvailable(id) || !arms::NotebookSettingAvailable(id)) return false;
    if(id==Id::MalariaAttacks || id==Id::UnlimitedPills) return g_notebookMalariaReady.load();
    if(id==Id::ProtectBuggy || id==Id::ProtectGlider || id==Id::ProtectATV) return g_notebookVehicleReady.load();
    if(id==Id::DriverSidearm) return controls::DriverSidearmAvailable();
    if(id==Id::PhysicalScopes) return arms::PhysicalScopesReady();
    if(id==Id::SniperVirtualGunstock) return arms::AdsPresentationReady();
    if(id==Id::ManualCrossbowReload) return crossbow_reload::Ready();
    if(id==Id::OutpostCooldown) return outposts::Ready();
    if(id==Id::GpsAlerts) return arms::GpsPursuitAvailable();
    if(id==Id::FanEnabled || id==Id::FanPercent || id==Id::FanBurst)
        return gameaddr::Verified();
    if(notebook::Def(id).page==notebook::Page::Nitro || id==Id::VehicleSpeedBoost) return vehicle_speed::Ready();
    if(id==Id::VehicleDamageReduction) return vehicle_durability::Ready();
    if(id==Id::GripInteract) return arms::NotebookGripInteractAvailable();
    if(id==Id::WeaponGrip) return arms::NotebookWeaponGripAvailable();
    if(id==Id::ManualPump) return arms::ManualPumpAvailable();
    if(id==Id::SpasPump) return arms::SpasPumpAvailable();
    if(id==Id::ScopeCrosshair) return g_cfg.scopeRound!=0;
    if(id==Id::RemoveRescueFilter) return g_rescueFilterReady.load();
    if(id==Id::HidePrompts || id==Id::HideHurt || id==Id::ReticleDot || id==Id::HideStatusHud || id==Id::CleanHud) return g_notebookUiMaskReady.load();
    if(id==Id::HudScale) return !g_cfg.worldPanels && g_cfg.uiMode==2;
    if(id==Id::ShadowExpanded || id==Id::ShadowReach) return g_notebookShadowFitReady.load();
    if(id==Id::ShareShadows) return g_notebookShadowShareReady.load();
    return true;
}
static notebook::Values ReadNotebookSettings() {
    AcquireSRWLockShared(&g_notebookLock);
    // The pump setting reads the persisted choice while the frame producer applies it.
    auto value=g_notebookValues;
    ReleaseSRWLockShared(&g_notebookLock);
    if(auto bridge=g_cheatBridge.load()) {
        const unsigned bits=bridge(0,0);
        for(auto id:cheatIds)value[id]=(bits&CheatBit(id))!=0;
    }
    controls::ReadNotebookControls(value);
    arms::ReadNotebookSettings(value);
    value[notebook::Id::GripInteract]=arms::ReadNotebookGripInteract()?1:0;
    return value;
}
// Developer A/B changes share the notebook readback, without overwriting an
// already queued Apply or silently persisting a temporary diagnostic choice.
static void ObserveNotebookSetting(notebook::Id id,float nativeValue) {
    AcquireSRWLockExclusive(&g_notebookLock);
    if(!(g_notebookRenderChanged&notebook::Bit(id)))
        g_notebookValues[id]=notebook::DisplayValue(id,nativeValue);
    ReleaseSRWLockExclusive(&g_notebookLock);
}
static unsigned g_playSetupVersion=0;
static unsigned PlaySetupVersion() {return g_playSetupVersion;}
static bool SaveNotebookSettings(const char* name,const notebook::Values& value,notebook::Mask mask,bool finishSetup) {
    if(!notebook::Valid(value,mask)) return false;
    const auto current=ReadNotebookSettings();
    auto changed=notebook::Changed(current,value,mask);
    // The notebook rounds custom INI values for display. An explicit preset
    // also owns off-grid values (e.g. 47 degrees shown as 45) and old missing keys.
    if(finishSetup) for(const auto& def:notebook::kDefinitions) if(mask&notebook::Bit(def.id)) {
        const float actual=IniF(def.key,-10000.f);
        if(!std::isfinite(actual) || std::fabs(actual-notebook::NativeValue(def.id,value[def.id]))>.00001f)
            changed|=notebook::Bit(def.id);
    }
    if(!changed && (!finishSetup || g_playSetupVersion>=notebook::setup::Version)) return true;
    fc2vr::notebook_settings::Edits edits;
    if(finishSetup && g_playSetupVersion<notebook::setup::Version)
        edits.emplace_back(notebook::setup::VersionKey,std::to_string(notebook::setup::Version));
    for(const auto& def:notebook::kDefinitions) if(changed&notebook::Bit(def.id)) {
        if(!NotebookSettingAvailable(def.id)) return false;
        edits.emplace_back(def.key,notebook::IniValue(def.id,value[def.id]));
    }
    constexpr auto ithacaPump=notebook::Id::ManualPump,spasPump=notebook::Id::SpasPump;
    const char* spasKey=notebook::Def(spasPump).key;
    // Each checkbox remains independent after editing a single weapon class.
    const auto bolt=notebook::Id::ManualCrossbowReload;
    const char* boltKey=notebook::Def(bolt).key;
    if((changed&notebook::Bit(notebook::Id::RifleReload)) && !(changed&notebook::Bit(bolt)) && IniF(boltKey,-1)<0)
        edits.emplace_back(boltKey,notebook::IniValue(bolt,current[bolt]));
    // Pin the inherited SPAS choice before replacing the old shared value.
    if((changed&notebook::Bit(ithacaPump)) && !(changed&notebook::Bit(spasPump)) && IniF(spasKey,-1)<0)
        edits.emplace_back(spasKey,notebook::IniValue(spasPump,current[spasPump]));
    char path[MAX_PATH];snprintf(path,sizeof path,"%sfc2vr.ini",g_dir);DWORD error=0;
    if(!notebook_persistence::Save(path,edits,error)) {
        LOG("notebook: save failed error=%lu; live settings unchanged",error);return false;
    }
    AcquireSRWLockExclusive(&g_notebookLock);
    notebook::Merge(g_notebookValues,value,changed);
    g_notebookRenderChanged|=changed;
    ReleaseSRWLockExclusive(&g_notebookLock);
    if(auto bridge=g_cheatBridge.load()) {
        unsigned mask=0,bits=0;
        for(auto id:cheatIds)if(changed&notebook::Bit(id)) {
            mask|=CheatBit(id);
            if(value[id])bits|=CheatBit(id);
        }
        if(mask){const auto applied=bridge(mask,bits); LOG("VR gameplay cheats: changed=%02x requested=%02x",mask,applied&31u);}
    }
    controls::QueueNotebookControls(value,changed);
    arms::QueueNotebookSettings(value,changed);
    if(changed&notebook::Bit(notebook::Id::GripInteract))
        arms::QueueNotebookGripInteract(value[notebook::Id::GripInteract]!=0);
    if(changed&notebook::Bit(notebook::Id::ManualPump))
        arms::QueueManualPump(value[notebook::Id::ManualPump]!=0);
    if(changed&notebook::Bit(notebook::Id::SpasPump))
        arms::SetManualSpasPump(value[notebook::Id::SpasPump]!=0);
    const auto watchPosition=notebook::Bit(notebook::Id::WristwatchPosition);
    const auto mapSetting=notebook::Bit(notebook::Id::MapAlternative);
    if(changed & mapSetting) map_alt::Enable(value[notebook::Id::MapAlternative]!=0);
    if(changed & watchPosition)
        wristwatch::SetOnTop(value[notebook::Id::WristwatchPosition]!=0);
    if(changed & notebook::Bit(notebook::Id::Wristwatch))
        wristwatch::SetEnabled(value[notebook::Id::Wristwatch]!=0);
    if(finishSetup) g_playSetupVersion=std::max(g_playSetupVersion,notebook::setup::Version);
    LOG("notebook: saved page=%s changed=%016llx:%016llx",name,static_cast<unsigned long long>(changed.high),static_cast<unsigned long long>(changed.low));
    return true;
}
static bool ApplyNotebookSettings(notebook::Page page,const notebook::Values& value) {
    if(page==notebook::Page::Bindings && !fc2vr::gameplay_bindings::Valid(notebook::ReadBindings(value))) return false;
    return SaveNotebookSettings(notebook::PageName(page),value,notebook::PageMask(page),false);
}
static bool SavePlaySetup(const notebook::setup::Choices* choices,int weaponHand) {
    auto current=ReadNotebookSettings();
    if(weaponHand<0 || weaponHand>1) return false;
    current[notebook::Id::WeaponHand]=weaponHand;
    const auto handMask=notebook::Bit(notebook::Id::WeaponHand);
    if(!choices) return SaveNotebookSettings("keep current",current,handMask,true);
    if(!notebook::setup::ValidChoices(*choices)) return false;
    const auto desired=notebook::setup::ApplyTo(current,*choices);
    const auto changes=handMask|notebook::setup::SettingsMask(NotebookSettingAvailable);
    return SaveNotebookSettings("play style",desired,changes,true);
}
static void ApplyNotebookRenderSettings();
static void ApplyPlayerVehicleSettings(const notebook::Values& value) {
    const bool speed = value[notebook::Id::VehicleSpeedBoost] && vehicle_speed::Ready();
    const bool durability = value[notebook::Id::VehicleDamageReduction] && vehicle_durability::Ready();
    vehicle_speed::SetEnabled(speed);
    vehicle_durability::SetEnabled(durability);
    vehicle_player::SetTracking(speed || durability || vehicle_speed::NitroEnabled());
    LOG("Player vehicle settings: speed boost=%d, damage reduction=%d", int(speed), int(durability));
}
static void ApplyNitroSettings(const notebook::Values& value) {
    using notebook::Id;
    arms::ConfigureFanNitro(g_cfg.enable==1,value);
    vehicle_speed::SetNitroSettings({g_cfg.enable==1 && value[Id::NitroEnabled]!=0,
        value[Id::NitroPercent],value[Id::NitroBurst],value[Id::NitroCooldown],
        fc2vr::nitro::Activation(value[Id::NitroGesture])});
}
static void InstallNotebookSettings() {
    char ini[MAX_PATH];snprintf(ini,sizeof ini,"%sfc2vr.ini",g_dir);
    g_playSetupVersion=GetPrivateProfileIntA("VR",notebook::setup::VersionKey,0,ini);
    auto value=notebook::ReadConfiguredValues(IniF);
    value[notebook::Id::JackalFix]=jackalfix_vr::requested;
    value[notebook::Id::HidePrompts]=g_cfg.hidePrompts!=0;
    value[notebook::Id::HideStatusHud]=g_cfg.hideStatusHud!=0;
    value[notebook::Id::TutorialCards]=g_cfg.vrTutorials!=0;
    controls::ReadNotebookControls(value);
    arms::ReadNotebookSettings(value);
    value[notebook::Id::GripInteract]=arms::ReadNotebookGripInteract()?1:0;
    g_cleanHud=value[notebook::Id::CleanHud]!=0;
    rescue_filter::SetEnabled(value[notebook::Id::RemoveRescueFilter]!=0);
    arms::SetGpsPursuitEnabled(value[notebook::Id::GpsAlerts]!=0);
    ApplyNitroSettings(value);
    controls::SetNitroSoundVolume(value[notebook::Id::NitroSoundVolume]);
    ApplyPlayerVehicleSettings(value);
    outposts::SetEnabled(value[notebook::Id::OutpostCooldown]!=0);
    controls::SetDriverSidearmEnabled(value[notebook::Id::DriverSidearm]!=0);
    optic_trials::SetPhysicalScopes(value[notebook::Id::PhysicalScopes]!=0);
    xr::SetLeftHanded(value[notebook::Id::WeaponHand]!=0);
    g_handSmoothingPercent=value[notebook::Id::HandSmoothing];
    arms::SetSniperGunstockEnabled(value[notebook::Id::SniperVirtualGunstock]!=0);
    crossbow_reload::SetEnabled(value[notebook::Id::ManualCrossbowReload]!=0);
    LOG("VR settings: magnified scopes=%d, manual crossbow reload=%d, manual rifle reload=%d",
        value[notebook::Id::PhysicalScopes],value[notebook::Id::ManualCrossbowReload],value[notebook::Id::RifleReload]);
    g_cfg.radioDisplay=value[notebook::Id::RadioDisplay]!=0;
    radio::SetControlsEnabled(value[notebook::Id::RadioControls]!=0);
    radio::SetAfterExit(value[notebook::Id::RadioAfterExit]!=0);
    map_alt::Enable(value[notebook::Id::MapAlternative]!=0);
    fc2vr::prone::hideBody=value[notebook::Id::HideBody]!=0;
    fc2vr::prone::enabled=value[notebook::Id::GoingProne]!=0;
    wristwatch::SetOnTop(value[notebook::Id::WristwatchPosition]!=0);
    wristwatch::SetEnabled(value[notebook::Id::Wristwatch]!=0);
    g_notebookValues=value;
    // Opening a page never rewrites custom values. Apply saves changed fields
    // only; siblings, startup settings, private Holds and Sights remain intact.
}
// v234: an ini from 1.0.3 keeps its old values when the launcher adds new keys - update the two whose old default is now
// wrong (only when they still hold that old default), once, then mark the ini as IniVersion=234
static void MigrateIni() {
    char path[MAX_PATH]; snprintf(path, MAX_PATH, "%sfc2vr.ini", g_dir);
    if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES || (int)IniF("IniVersion", 0) >= 234) return;
    char v[512];
    GetPrivateProfileStringA("VR", "CameraOnBodyClock", "", v, sizeof v, path);
    if (!strcmp(v, "1")) { WritePrivateProfileStringA("VR", "CameraOnBodyClock", "2", path); LOG("ini: CameraOnBodyClock 1 -> 2 (v234 view on the drawn body update)"); }
    GetPrivateProfileStringA("VR", "UiSkipTex", "", v, sizeof v, path);
    if (!strcmp(v, "256x512x71v18,128x32x77v6,512x256x71v24,8x16x77v24,8x16x77v12,64x64x77v6#d8a4a289,64x64x77v6#f10a347f,64x64x77v6#72fa7106")) {
        WritePrivateProfileStringA("VR", "UiSkipTex", "256x512x71v18,512x256x71v24,8x16x77v24,8x16x77v12,64x64x77v6#d8a4a289,64x64x77v6#72fa7106", path);
        LOG("ini: UiSkipTex updated (weapon swap icons and prompt arrow shown again)"); }
    WritePrivateProfileStringA("VR", "IniVersion", "234", path);
}
static void LoadConfig() {
    MigrateIni();
    grass_facing::Configure(true);
    g_cfg.enable     = (int)IniF("Enable", 1);
    g_cfg.worldScale = IniF("WorldScale", 1.0f);
    g_cfg.cullMargin = IniF("CullMargin", 1.25f);
    g_cfg.adaptiveDetail = 0;   /* v201: removed - it swung distant detail on and off around its target (pop-in at 150% + DLAA) and never saved frame time */ g_cfg.adaptiveTarget = IniF("AdaptiveDetailTargetMs", 10.0f); g_cfg.adaptiveMax = IniF("AdaptiveDetailMax", 1.0f);
    g_cfg.renderScale = IniF("RenderScale", 1.0f); g_cfg.shadowSnap = (int)IniF("ShadowSnap", 1);
    g_cfg.steadyCam = (int)IniF("SteadyCamera", 0);
    g_cfg.monoForward = IniF("MonocularForward", 0.30f);
    g_cfg.flashForward = IniF("FlashlightForward", 0.10f);
    xr::SetMonoViewScale(IniF("MonocularViewScale", 1.15f));
    xr::SetMonoRingSize(IniF("MonocularRingSize", 0.90f));
    xr::SetHudTopBand(IniF("HudTopBand", 0.22f), IniF("HudTopDrop", 0.22f));
    g_cfg.skipRedundantReset = (int)IniF("SkipRedundantReset", 1);
    g_treeCache = IniF("TreeCache", 0) != 0;     // experimental; unnecessary once DpiAware stops the resize loop
    g_cfg.profile = (int)IniF("Profile", 0);
    // Retired Pala stage capture (4) and unknown modes must remain inactive.
    if (g_cfg.profile < 0 || g_cfg.profile > 3) g_cfg.profile = 0;
    g_cfg.devKeys = (int)IniF("DevKeys", 0);
    road_vertex::enabled = IniF("RoadVertexFix",1)!=0;
    LOG("road vertex fix: %s (shader matching at creation)",road_vertex::enabled?"on":"off");
    g_cfg.vehicleViewSmooth = IniF("VehicleViewSmoothing", 0.2f); g_cfg.vehicleViewPrev = (int)IniF("VehicleViewPrevious", 1);
    g_cfg.autoVehicleTrace = (int)IniF("AutoVehicleTrace", 0);
    g_cfg.onFootTrace = (int)IniF("OnFootTrace", 0);
    g_cfg.vehicleViewMatchNative = (int)IniF("VehicleViewMatchNative", 1);
    g_cfg.hudSnap = (int)IniF("HudSnap", 0);
    g_cfg.dpiAware = (int)IniF("DpiAware", 1);
    g_cfg.controllerDiagnostics=IniF("ControllerDiagnostics",0)!=0;
    g_cfg.heightAdapt = IniF("HeightAdapt", 15.0f);
    g_cfg.heightOffset = IniF("HeightOffset", 0.0f);
    g_cfg.menuDistance = IniF("MenuDistance", 2.5f);
    g_cfg.fixNearPass = (int)IniF("FixNearPass", 1);
    g_cfg.hudLayer = (int)IniF("HudLayer", 1);
    g_cfg.hudDistance = IniF("HudDistance", 3.0f);
    g_cfg.hudFov = IniF("HudFov", 60.0f);
    g_cfg.menuWidth = IniF("MenuWidth", 2.2f);
    g_cfg.worldPanels = (int)IniF("WorldPanels", 1);
    g_cfg.cinematicPanels = (int)IniF("CinematicPanels", 0);
    g_cfg.sceneViewMatchNative = (int)IniF("SceneViewMatchNative", 1);
    g_cfg.uiMode = (int)IniF("UiMode", 2);
    g_cfg.uiDepth = IniF("UiDepth", 6.0f);
    g_cfg.uiScale = IniF("UiScale", 0.7f);
    g_cfg.uiScope = (int)IniF("UiScope", 3);
    g_cfg.uiHeadY = IniF("UiHeadY", 0.0f);
    g_cfg.hudScale = IniF("HudScale", 0.8f);
    g_cfg.pauseMenuScale = IniF("PauseMenuScale", 0.75f);
    g_cfg.fixBouncingNpcs = (int)IniF("FixBouncingNpcs", 1);
    g_cfg.hangWatch = (int)IniF("HangWatch", 0);
    g_cfg.symmetricFov = (int)IniF("SymmetricFov", 1);
    g_cfg.shadowFix = (int)IniF("ShadowFix", 1);
    g_cfg.shadowExpanded = IniF("ShadowExpanded", 0) != 0;
    g_cfg.shadowRadial = IniF("ShadowRadialScale", 7.0f); if (g_cfg.shadowRadial < 0) g_cfg.shadowRadial = 0; if (g_cfg.shadowRadial > 10) g_cfg.shadowRadial = 10;
    g_cfg.shadowFarScale = IniF("ShadowFarScale", 3.0f); if (g_cfg.shadowFarScale < 1.0f) g_cfg.shadowFarScale = 1.0f; if (g_cfg.shadowFarScale > 5.0f) g_cfg.shadowFarScale = 5.0f;
    g_cfg.shadowMapSize = (int)IniF("ShadowMapSize", 2720); if (g_cfg.shadowMapSize > 2730) g_cfg.shadowMapSize = 2730; if (g_cfg.shadowMapSize < 0) g_cfg.shadowMapSize = 0; g_cfg.shadowMapSize &= ~15;
    g_cfg.overscanH = fmaxf(0.0f, fminf(1.0f, IniF("OverscanH", 0.15f)));
    g_cfg.overscanV = fmaxf(0.0f, fminf(1.0f, IniF("OverscanV", 0.25f)));
    g_cfg.devConsole = (int)IniF("DevConsole", 0);
    g_cfg.scopeMode = (int)IniF("ScopeMode", 1);
    g_cfg.scopeFovRatio = IniF("ScopeFovRatio", 0.6f);
    g_cfg.scopeDistance = IniF("ScopeDistance", 1.5f);
    g_cfg.scopeWidth = IniF("ScopeWidth", 1.2f);
    g_cfg.scopeFollowHead = (int)IniF("ScopeFollowHead", 0);
    g_cfg.npcFixThreads = (int)IniF("NpcFixThreads", 1); g_cfg.npcFixJobThreads = (int)IniF("NpcFixJobThreads", 1);
    g_cfg.visibilityReuse = IniF("VisibilityReuse", 1) != 0;
    g_cfg.stereoOcclusion = IniF("StereoOcclusion",0)!=0;
    g_cfg.lodScaleMul = IniF("LodScaleMul", 2.0f);
    { extern bool g_lodOn; g_lodOn = IniF("LodBoost", 1.0f) != 0.0f; }   // ini only (the F4 keys are gone)
    { extern float g_lodLevelIni; g_lodLevelIni = 1.0f;   /* v199: the game's own graphics menu decides LOD (LodLevel > 1 raised LodScale, which lowers detail) */ extern int g_noAntiPortals, g_noVisTest; g_noAntiPortals = (int)IniF("DisableAntiPortals", 1); g_noVisTest = (int)IniF("DisableVisibilityTest", 1); }
    g_cfg.killLodScaleMul = IniF("KillLodScaleMul", 3.0f);
    g_cfg.clustersLodScaleMul = IniF("ClustersLodScaleMul", 2.0f);
    g_cfg.realTreesLodScaleMul = IniF("RealTreesLodScaleMul", 2.0f);
    g_cfg.detailDistMul = IniF("DetailDistanceMul", 2.0f);
    g_cfg.minSizeMul = IniF("MinSizeMul", 0.5f);
    g_cfg.reticleTexMax = (int)IniF("ReticleTexMax", 256);
    { char path[MAX_PATH]; snprintf(path, MAX_PATH, "%sfc2vr.ini", g_dir); GetPrivateProfileStringA("VR", "UiSkipTex", "256x512x71v18", g_cfg.uiSkipTex, sizeof g_cfg.uiSkipTex, path); }
    { char path[MAX_PATH]; snprintf(path, MAX_PATH, "%sfc2vr.ini", g_dir); GetPrivateProfileStringA("VR", "UiPromptTex", "64x64x77v6#4b9ead2e", g_cfg.uiPromptTex, sizeof g_cfg.uiPromptTex, path);
      g_cfg.uiPromptCenter = (int)IniF("UiPromptCenter", 1); g_cfg.uiBoxProbe = (int)IniF("UiBoxProbe", 0); g_cfg.uiBoxProbe2 = (int)IniF("UiElementDump", 0); g_cfg.uiVertDump = (int)IniF("UiVertDump", 0); }
    g_cfg.shareShadows = (int)IniF("ShareShadows", 1);
    g_cfg.cullMode = (int)IniF("CullMode", 1); if (g_cfg.cullMode < 0 || g_cfg.cullMode > 3) g_cfg.cullMode = 1;
    if (g_cfg.uiMode) g_cfg.hudLayer = 0;
    LOG("config: enable=%d worldScale=%g cullMargin=%g renderScale=%g", g_cfg.enable, g_cfg.worldScale, g_cfg.cullMargin, g_cfg.renderScale);
    { dlssfc2::Config dc; dc.enable = (int)IniF("Dlss", 0); dc.preset = (int)IniF("DlssPreset", 11); dc.jitter = (int)IniF("DlssJitter", 1);
      dc.phases = (int)IniF("DlssJitterPhases", 16); dc.mask = (int)IniF("DlssMask", 1); dc.guideHandover = (int)IniF("DlssGuideHandover", 1); dc.sharpness = IniF("DlssSharpness", 0.0f); dc.autoExposure = (int)IniF("DlssAutoExposure", 0);
      dc.quality = (int)IniF("DlssQuality", 0); if (dc.quality < 0 || dc.quality > 5) dc.quality = 0;
      dlss_skin::Configure(dc.enable && IniF("DlssCharacterMotion",1)!=0);
      dlssfc2::Configure(dc, g_dir); }
    { afw::Config ac; ac.enable = (int)IniF("Afw", 0); ac.gridStep = (int)IniF("AfwGridStep", 2); ac.handDepth = IniF("AfwHandDepth", 0.3f);
      ac.handMin = IniF("AfwHandMinDepth", 0.30f); ac.debug = (int)IniF("AfwDebug", 0); ac.hands = (int)IniF("AfwHands", 0); ac.handMotion = (int)IniF("AfwHandMotion", 2); afw::Configure(ac); }
}

// ============================================================ engine addresses (preferred base 0x10000000)
static uintptr_t g_base = 0;
static int g_capState = 0;       // F7 capture: 0 idle, 1 armed (next frame), 2 capturing this frame
static ID3D10Texture2D* g_eyeTex = nullptr;  // the D3D10 texture inside the engine eye colour target
static inline uintptr_t A(uintptr_t va) { uint32_t v = gameaddr::Xlate((uint32_t)va); return v ? g_base + (v - 0x10000000) : 0; }   // Steam VA -> loaded address (GOG translated)
static inline uint32_t V(uint32_t va) { return gameaddr::Xlate(va); }   // Steam VA -> this build's VA (for compares against reverse-mapped addresses)

static uint32_t g_nativeLoadingGlobal=0,g_nativeLoadingVtable=0;
static bool LoadingRead(uint32_t address,void* out,size_t size) {
    return fc2vr::diagnostics::CopyReadable(address,out,size)==size;
}
static uint32_t NativeLoadingOwner() {
    const auto owner=fc2vr::presentation::ReadActiveLoadingOwnerWithInactiveProbe(
        fc2vr::presentation::ReadLoadingProbeBytes,LoadingRead,g_nativeLoadingGlobal,g_nativeLoadingVtable);
    arms::ManualPumpLoading(owner!=0);
    return owner;
}
static void InitNativeLoading() {
    if(!gameaddr::Verified()) return;
    const bool steam=gameaddr::Detect()==gameaddr::Steam;
    if(!g_base || g_base>UINT32_MAX-(steam?0x01649EF4u:0x015992D4u)) return;
    const auto address=[&](uint32_t va)->uint32_t {
        const uint32_t rva=va-0x10000000u;
        return g_base && g_base<=UINT32_MAX-rva ? uint32_t(g_base)+rva : 0;
    };
    const uint32_t table=address(steam?0x10E8DA80:0x10E05618);
    const uint32_t getter=address(steam?0x1006B570:0x10C47740);
    const uint32_t show=address(steam?0x100D0BC0:0x100CFC60);
    const uint32_t hide=address(steam?0x100D0C10:0x100CFCB0);
    const auto matches=[&](uint32_t at,const uint8_t* expected,size_t n) {
        uint8_t bytes[8]{};return at && n<=sizeof bytes && LoadingRead(at,bytes,n) && !memcmp(bytes,expected,n);
    };
    const uint8_t activeGetter[]={0x8A,0x41,0x20,0xC3};
    const uint8_t lifetimeEntry[]={0x56,0x8B,0xF1,0x80,0x7E,0x20,0x00};
    const uint8_t showFlag[]={0xC6,0x46,0x20,0x01},hideFlag[]={0xC6,0x46,0x20,0x00};
    uint32_t virtualGetter=0;
    if(table && LoadingRead(table+0x14,&virtualGetter,sizeof virtualGetter) && virtualGetter==getter
        && matches(getter,activeGetter,sizeof activeGetter)
        && matches(show,lifetimeEntry,sizeof lifetimeEntry) && matches(show+0x16,showFlag,sizeof showFlag)
        && matches(hide,lifetimeEntry,sizeof lifetimeEntry) && matches(hide+0x16,hideFlag,sizeof hideFlag)) {
        g_nativeLoadingGlobal=address(steam?0x11649EF4:0x115992D4);g_nativeLoadingVtable=table;
    }
    LOG("native loading presentation: exact %s lifecycle verified=%d",gameaddr::Name(),g_nativeLoadingGlobal!=0);
}

namespace eng {
constexpr uintptr_t RenderViewport   = 0x1033F6F0; // __thiscall, 13 stack args, ret 34h
constexpr uintptr_t RenderViewportRA = 0x1034626A; // return address inside RenderFrame's viewport loop
constexpr uintptr_t PresentWrapper   = 0x10420D50; // CGraphicsD3D10 present, __thiscall(int), ret 4
constexpr uintptr_t UpdateMatrices   = 0x1040C800; // SceneCamera rebuild, this in ECX
constexpr uintptr_t BuildFrustum     = 0x104324B0; // cdecl(frustum = cam+0x22C, cam)
constexpr uintptr_t GraphicsDriver   = 0x11609668; // CGraphicsD3D10*
constexpr uintptr_t DriverVtableD3D10 = 0x10E52CA8;
constexpr uintptr_t CreateColorTarget = 0x1040D040; // cdecl(w,h,1,fmt,1,0,0,0,1,2) -> engine RT (as the screenshot path)
constexpr uintptr_t CreateDepthTarget = 0x1040D9F0; // cdecl(w,h,0x4B D24S8,1,0,0,0)
constexpr int EngineFmtLDR = 0x16;                   // colour format the screenshot path uses for LDR tiles
const uint8_t RenderViewportPrologue[5] = { 0x83, 0xEC, 0x24, 0x53, 0x56 };
const uint8_t PresentPrologue[5]        = { 0x53, 0x55, 0x56, 0x8B, 0xF1 };
}
namespace cam { // SceneCamera field offsets (0x3D0 bytes), verified live
constexpr int Aspect = 0x18, View = 0x30, World = 0xB0, Proj = 0xF0, InvProj = 0x130,
              ViewProj = 0x170, InvViewProj = 0x1B0, Pos = 0x1F0, Near = 0x220, Far = 0x224, Fov = 0x228,
              Frustum = 0x22C, InDir = 0x3B8, InUp = 0x3C4;
}
namespace vp { constexpr int CullCam = 0x20, RenderCam = 0x3F0; }

typedef void (__fastcall *UpdateMatrices_t)(void* cam);
typedef void (__cdecl *BuildFrustum_t)(void* frustum, void* cam);
typedef void* (__cdecl *CreateColorTarget_t)(int, int, int, int, int, int, int, int, int, int);
typedef void* (__cdecl *CreateDepthTarget_t)(int, int, int, int, int, int, int);

// ============================================================ inline patching
static void* MakeTrampoline(uintptr_t target, const uint8_t* prologue, size_t n) {
    if(!target || !prologue || n>59) return nullptr;
    uint8_t* t = (uint8_t*)VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if(!t) return nullptr;
    memcpy(t, prologue, n);
    t[n] = 0xE9; *(int32_t*)(t + n + 1) = (int32_t)((target + n) - ((uintptr_t)t + n + 5));
    FlushInstructionCache(GetCurrentProcess(), t, 64);
    return t;
}
static bool PatchJmpN(uintptr_t target, const uint8_t* expect, size_t n, void* hook, void** tramp) {
    if (!target) { LOG("patch: no address on this game version, not applied"); return false; }
    if(!expect || !hook || !tramp || n<5 || n>16) return false;
    if (memcmp((void*)target, expect, n) != 0) {
        const uint8_t* b = (const uint8_t*)target;
        LOG("patch %08x: unexpected bytes %02x %02x %02x %02x %02x", (unsigned)target, b[0], b[1], b[2], b[3], b[4]);
        return false;
    }
    void* prepared=MakeTrampoline(target, expect, n);
    if(!prepared) { LOG("patch %08x: trampoline allocation failed",(unsigned)target);return false; }
    DWORD old=0;
    if(!VirtualProtect((void*)target, n, PAGE_EXECUTE_READWRITE, &old)) {
        VirtualFree(prepared,0,MEM_RELEASE);LOG("patch %08x: protection change failed",(unsigned)target);return false;
    }
    *tramp = prepared;
    uint8_t j[16]; memset(j, 0x90, sizeof(j));
    j[0] = 0xE9; *(int32_t*)(j + 1) = (int32_t)((uintptr_t)hook - (target + 5));
    memcpy((void*)target, j, n);
    VirtualProtect((void*)target, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)target, n);
    return true;
}
static bool PatchJmp(uintptr_t target, const uint8_t* expect, void* hook, void** tramp) {
    return PatchJmpN(target, expect, 5, hook, tramp);
}

// ============================================================ math (row-vector convention, as the engine)
using V3 = fc2vr::tracking::Vec3;
static inline V3 operator+(V3 a, V3 b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
static inline V3 operator-(V3 a, V3 b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
static inline V3 operator*(V3 a, float s) { return { a.x * s, a.y * s, a.z * s }; }
static inline float Dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline V3 Norm(V3 a) { float l = sqrtf(Dot(a, a)); return l > 1e-8f ? a * (1.0f / l) : a; }
static inline V3 QRot(const XrQuaternionf& q, V3 v) { // v' = q v q*
    V3 u{ q.x, q.y, q.z }; float s = q.w;
    V3 c1{ u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x };
    V3 c2{ u.y * c1.z - u.z * c1.y, u.z * c1.x - u.x * c1.z, u.x * c1.y - u.y * c1.x };
    return v + c1 * (2.0f * s) + c2 * 2.0f;
}
static inline V3 ToV3(const XrVector3f& v) { return { v.x, v.y, v.z }; }

static void MatMul(const float* a, const float* b, float* o) { // o = a*b (4x4 row-major)
    float r[16];
    for (int i = 0; i < 4; ++i) for (int j = 0; j < 4; ++j)
        r[i * 4 + j] = a[i * 4] * b[j] + a[i * 4 + 1] * b[4 + j] + a[i * 4 + 2] * b[8 + j] + a[i * 4 + 3] * b[12 + j];
    memcpy(o, r, sizeof(r));
}
static bool MatInv(const float* m, float* o) {
    float inv[16];
    inv[0] = m[5]*m[10]*m[15]-m[5]*m[11]*m[14]-m[9]*m[6]*m[15]+m[9]*m[7]*m[14]+m[13]*m[6]*m[11]-m[13]*m[7]*m[10];
    inv[4] = -m[4]*m[10]*m[15]+m[4]*m[11]*m[14]+m[8]*m[6]*m[15]-m[8]*m[7]*m[14]-m[12]*m[6]*m[11]+m[12]*m[7]*m[10];
    inv[8] = m[4]*m[9]*m[15]-m[4]*m[11]*m[13]-m[8]*m[5]*m[15]+m[8]*m[7]*m[13]+m[12]*m[5]*m[11]-m[12]*m[7]*m[9];
    inv[12] = -m[4]*m[9]*m[14]+m[4]*m[10]*m[13]+m[8]*m[5]*m[14]-m[8]*m[6]*m[13]-m[12]*m[5]*m[10]+m[12]*m[6]*m[9];
    inv[1] = -m[1]*m[10]*m[15]+m[1]*m[11]*m[14]+m[9]*m[2]*m[15]-m[9]*m[3]*m[14]-m[13]*m[2]*m[11]+m[13]*m[3]*m[10];
    inv[5] = m[0]*m[10]*m[15]-m[0]*m[11]*m[14]-m[8]*m[2]*m[15]+m[8]*m[3]*m[14]+m[12]*m[2]*m[11]-m[12]*m[3]*m[10];
    inv[9] = -m[0]*m[9]*m[15]+m[0]*m[11]*m[13]+m[8]*m[1]*m[15]-m[8]*m[3]*m[13]-m[12]*m[1]*m[11]+m[12]*m[3]*m[9];
    inv[13] = m[0]*m[9]*m[14]-m[0]*m[10]*m[13]-m[8]*m[1]*m[14]+m[8]*m[2]*m[13]+m[12]*m[1]*m[10]-m[12]*m[2]*m[9];
    inv[2] = m[1]*m[6]*m[15]-m[1]*m[7]*m[14]-m[5]*m[2]*m[15]+m[5]*m[3]*m[14]+m[13]*m[2]*m[7]-m[13]*m[3]*m[6];
    inv[6] = -m[0]*m[6]*m[15]+m[0]*m[7]*m[14]+m[4]*m[2]*m[15]-m[4]*m[3]*m[14]-m[12]*m[2]*m[7]+m[12]*m[3]*m[6];
    inv[10] = m[0]*m[5]*m[15]-m[0]*m[7]*m[13]-m[4]*m[1]*m[15]+m[4]*m[3]*m[13]+m[12]*m[1]*m[7]-m[12]*m[3]*m[5];
    inv[14] = -m[0]*m[5]*m[14]+m[0]*m[6]*m[13]+m[4]*m[1]*m[14]-m[4]*m[2]*m[13]-m[12]*m[1]*m[6]+m[12]*m[2]*m[5];
    inv[3] = -m[1]*m[6]*m[11]+m[1]*m[7]*m[10]+m[5]*m[2]*m[11]-m[5]*m[3]*m[10]-m[9]*m[2]*m[7]+m[9]*m[3]*m[6];
    inv[7] = m[0]*m[6]*m[11]-m[0]*m[7]*m[10]-m[4]*m[2]*m[11]+m[4]*m[3]*m[10]+m[8]*m[2]*m[7]-m[8]*m[3]*m[6];
    inv[11] = -m[0]*m[5]*m[11]+m[0]*m[7]*m[9]+m[4]*m[1]*m[11]-m[4]*m[3]*m[9]-m[8]*m[1]*m[7]+m[8]*m[3]*m[5];
    inv[15] = m[0]*m[5]*m[10]-m[0]*m[6]*m[9]-m[4]*m[1]*m[10]+m[4]*m[2]*m[9]+m[8]*m[1]*m[6]-m[8]*m[2]*m[5];
    float det = m[0] * inv[0] + m[1] * inv[4] + m[2] * inv[8] + m[3] * inv[12];
    if (fabsf(det) < 1e-20f) return false;
    det = 1.0f / det;
    for (int i = 0; i < 16; ++i) o[i] = inv[i] * det;
    return true;
}

// ============================================================ camera access
template <class T> static inline T& F(uint8_t* p, int off) { return *(T*)(p + off); }
static inline V3 GetV3(uint8_t* c, int off) { return { F<float>(c, off), F<float>(c, off + 4), F<float>(c, off + 8) }; }
static inline void SetV3(uint8_t* c, int off, V3 v) { F<float>(c, off) = v.x; F<float>(c, off + 4) = v.y; F<float>(c, off + 8) = v.z; }

struct CamSave { V3 pos, dir, up; float fov, aspect; };
static CamSave SaveCam(uint8_t* c) {
    return { GetV3(c, cam::Pos), GetV3(c, cam::InDir), GetV3(c, cam::InUp), F<float>(c, cam::Fov), F<float>(c, cam::Aspect) };
}
static void Rebuild(uint8_t* c) { ((UpdateMatrices_t)A(eng::UpdateMatrices))(c); }
static void RestoreCam(uint8_t* c, const CamSave& s) {
    SetV3(c, cam::Pos, s.pos); SetV3(c, cam::InDir, s.dir); SetV3(c, cam::InUp, s.up);
    F<float>(c, cam::Fov) = s.fov; F<float>(c, cam::Aspect) = s.aspect;
    Rebuild(c);
}

// Place a SceneCamera at pos looking along dir/up with the given (possibly asymmetric) tangent extents.
// tl/tr/td/tu are tan(angle) as OpenXR reports them (tl, td negative).
// The eye camera currently posed with an off-axis projection (read by the near-pass projection hook).
static uint8_t* g_eyeCam = nullptr;
static float g_eyeTan[4];   // left, right, down, up
static void PoseCamera(uint8_t* c, V3 pos, V3 dir, V3 up, float tl, float tr, float td, float tu, bool exactProj) {
    // Symmetric bounding values for consumers that read scalar fov/aspect (LOD, near-plane size).
    float th = fmaxf(fabsf(tl), fabsf(tr)), tv = fmaxf(fabsf(td), fabsf(tu));
    SetV3(c, cam::Pos, pos); SetV3(c, cam::InDir, dir); SetV3(c, cam::InUp, up);
    F<float>(c, cam::Fov) = 2.0f * atanf(th);   // FOV mode 0: horizontal
    F<float>(c, cam::Aspect) = th / tv;
    Rebuild(c);                                   // View, World, symmetric Proj, inverses, frustum
    if (!exactProj) return;
    g_eyeCam = c; g_eyeTan[0] = tl; g_eyeTan[1] = tr; g_eyeTan[2] = td; g_eyeTan[3] = tu;
    // Exact off-axis projection, same convention as the engine's builder (RH, [11] = -1, standard depth).
    float n = F<float>(c, cam::Near), f = F<float>(c, cam::Far);
    float* P = &F<float>(c, cam::Proj);
    memset(P, 0, 64);
    P[0] = 2.0f / (tr - tl);
    P[5] = 2.0f / (tu - td);
    P[8] = (tr + tl) / (tr - tl);
    P[9] = (tu + td) / (tu - td);
    P[10] = f / (n - f);
    P[11] = -1.0f;
    P[14] = n * f / (n - f);
    MatInv(P, &F<float>(c, cam::InvProj));
    MatMul(&F<float>(c, cam::View), P, &F<float>(c, cam::ViewProj));
    MatInv(&F<float>(c, cam::ViewProj), &F<float>(c, cam::InvViewProj));
    ((BuildFrustum_t)A(eng::BuildFrustum))(c + cam::Frustum, c);
}

// ============================================================ head tracking -> game space
static double g_refYTime = 0;
static int g_rsDelay = 1; static bool g_rsOn = false;
static V3 g_rsTraceTaken{}, g_rsTraceApplied{}; // render-thread observations only
static V3 g_rsApplied{},g_rsPending[4]{};static uint64_t g_rsEpoch=0;static int g_rsPendingCount=0;
static int g_motionTrace = 0;
static int g_motionDiag = 0; static int g_camBodyClock = 1;   // v231 CameraOnBodyClock   // v231: frames left to trace camera / bone / player positions (F4)   // v231 room-scale (see arms RoomScaleUpdate)
struct Recenter {
    bool valid = false;
    V3 pos{}, fwdH{0,0,-1}, rightH{1,0,0};

    void Capture(const XrPosef& head, V3 forward) {
        float yaw=0;
        if(fc2vr::body_yaw::HeadYaw(forward.x,forward.z,yaw)) fwdH=Norm({forward.x,0,forward.z});
        pos=ToV3(head.position);
        rightH={-fwdH.z,0,fwdH.x};
        valid=true;
    }
};
static Recenter g_ref, g_viewRef;
static fc2vr::tracking::RoomScalePivot g_roomPivot;

static void DoRecenter(const XrPosef& head) {
    if (!fc2vr::authority::FinitePosition(head) || !fc2vr::authority::FiniteOrientation(head)) return;
    arms::ResetBodyYaw();
    V3 f = QRot(head.orientation, { 0, 0, -1 });
    const V3 up=QRot(head.orientation,{0,1,0});
    g_roomPivot.Calibrate({f.x,f.y,f.z},{up.x,up.y,up.z});
    g_ref.Capture(head,f);
    g_viewRef={};
    g_rsEpoch=arms::ResetRoomScale();g_rsApplied={};
    for(auto& pending:g_rsPending) pending={};g_rsPendingCount=0;
    xr::InvalidateForRecenter();
    xr::ResetPanelAnchor();
    g_refYTime = 0;   // set by caller via NowMs when available
    LOG("recentered (head y=%.3f)", head.position.y);
}
// Height: the game's camera already sits at the character's eye height, so only deviations from the player's
// *sustained* real head height should move it. The vertical reference follows the head slowly
// (HeightAdapt seconds); it snaps for the first second of tracking and on F8.
static void UpdateHeightRef(float headY, double nowMs) {
    if (!g_ref.valid) return;
    static double last = 0, startMs = 0;
    if (startMs == 0) startMs = nowMs;
    double dt = last > 0 ? (nowMs - last) * 0.001 : 0; last = nowMs;
    if (nowMs - startMs < 1000.0 || nowMs - g_refYTime < 1000.0) { g_ref.pos.y = headY; return; }
    if(controls::MortarControls() && arms::MortarPhysicalMode())return;
    // A sustained physical crouch must keep the height captured while standing.
    // Only follow small changes or a higher standing posture in room scale.
    if(g_rsOn && headY < g_ref.pos.y - .10f)return;
    if (g_cfg.heightAdapt > 0 && dt > 0 && dt < 0.5) {
        float k = (float)(1.0 - exp(-dt / g_cfg.heightAdapt));
        g_ref.pos.y += (headY - g_ref.pos.y) * k;
    }
}
static inline fc2vr::tracking::ReferenceFrame TrackingReference(const Recenter& ref=g_ref) {
    return { ref.pos, ref.rightH, ref.fwdH, g_cfg.heightOffset };
}
using GameBasis = fc2vr::tracking::GameBasis;
using PoseFrame = fc2vr::tracking::PoseFrame;
// Yaw-only basis from the game's camera: the mouse still turns the body; the headset adds look.
static GameBasis BasisFromGameCam(uint8_t* c) {
    const float* W = &F<float>(c, cam::World);         // rows: right, forward, up, position
    V3 fwd{ W[4], W[5], W[6] };
    V3 Fh = Norm({ fwd.x, fwd.y, 0 });
    if (fabsf(Fh.x) + fabsf(Fh.y) < 1e-4f) Fh = Norm({ W[0], W[1], 0 }), Fh = { -Fh.y, Fh.x, 0 };
    GameBasis b;
    b.F = Fh; b.U = { 0, 0, 1 }; b.R = { Fh.y, -Fh.x, 0 };  // R = F x U
    b.P = GetV3(c, cam::Pos);
    return b;
}
// OpenXR can supply usable eye poses before positional tracking or the local
// player's animation is ready. Anchor the picture once in this scene/space.
static PoseFrame PrepareViewOnlyFrame(uint32_t sequence, uint8_t* camera, const xr::FrameViews& views) {
    if(!g_ref.valid && !g_viewRef.valid) {
        const XrPosef head=views.HeadPose();
        g_viewRef.Capture(head,QRot(head.orientation,{0,0,-1}));
    }
    PoseFrame frame{};
    frame.raw=frame.game=frame.gameplay=BasisFromGameCam(camera);
    frame.nativeOrigin=frame.raw.P;
    frame.reference=TrackingReference(g_ref.valid ? g_ref : g_viewRef);
    frame.worldScale=g_cfg.worldScale;
    frame.sequence=sequence;
    return frame;
}
// Existing SteadyCamera policy: smooth native lateral/vertical camera bob and
// sprint yaw sway at stick rest; follow forward motion and deliberate turns.
// Bypass in vehicles, mounted guns and special controls. Prepare once, then share.
static inline double NowMs();
static bool g_riding = false;

static bool g_runtimePalmAnchor=true;
static bool g_otherControllerPalms=true;
static fc2vr::controllers::ControllerFit g_controllerFit[2];
static bool g_handFitActive=false;
static std::atomic<ULONGLONG> g_handFitDeadline{0};
enum class FitWorld { Idle, Requested, Loading, Ready, LeaveRequested, Leaving };
static std::atomic<FitWorld> g_fitWorld{FitWorld::Idle};
static bool g_fitWorldAvailable=false;
using QuickSaveFn=void (__fastcall*)(void*,void*,int);
static QuickSaveFn o_QuickSave=nullptr;
static void __fastcall Hook_QuickSave(void* self,void* edx,int kind) {
    const auto scene=g_fitWorld.load();
    if(scene==FitWorld::Loading || scene==FitWorld::Ready || scene==FitWorld::LeaveRequested || scene==FitWorld::Leaving) {
        LOG("controller calibration: skipped quicksave in the fitting room");
        return;
    }
    o_QuickSave(self,edx,kind);
}
static XrVector3f g_fitRoomCenter{};
static uint64_t g_fitRoomSpace=0;
static std::atomic<const wchar_t*> g_fitNotice{nullptr};
static const wchar_t* QueueHandFit(bool title) {
    g_fitNotice=nullptr;
    if(title) {
        if(!g_fitWorldAvailable)return L"Load a save and calibrate with empty hands";
        g_handFitDeadline=0;
        FitWorld idle=FitWorld::Idle;
        g_fitWorld.compare_exchange_strong(idle,FitWorld::Requested);
        return L"Loading the campaign player";
    }
    g_handFitDeadline=GetTickCount64()+7000;
    return L"Resuming for calibration";
}
static const wchar_t* TakeFitNotice(){return g_fitNotice.exchange(nullptr);}
static void TickFitWorld() {
    static ULONGLONG since=0;
    switch(g_fitWorld.load()) {
    case FitWorld::Requested:
        if(!notebook::FitPageVisible()){g_fitWorld=FitWorld::Idle;return;}
        since=GetTickCount64();
        xr::CoverFitRoom(true);
        arms::SetFitRoomSpawn(true);
        g_fitWorld=FitWorld::Loading;
        notebook::StartFitWorld(false);
        break;
    case FitWorld::Loading:
        if(GetTickCount64()-since>45000) {
            g_fitNotice=L"Player unavailable - load a save to calibrate";
            g_fitWorld=FitWorld::LeaveRequested;
        }
        break;
    case FitWorld::Ready:
        if(xr::FitRoomPresentationStalled()) {
            g_fitNotice=L"Room rendering unavailable - load a save to calibrate";
            g_fitWorld=FitWorld::LeaveRequested;
        }
        break;
    case FitWorld::LeaveRequested:
        arms::SetFitRoomSpawn(false);
        g_fitWorld=FitWorld::Leaving;
        notebook::StartFitWorld(true);
        break;
    case FitWorld::Leaving:
        if(notebook::TitlePageVisible()) {
            xr::CoverFitRoom(false);
            g_fitWorld=FitWorld::Idle;
        }
        break;
    default:break;
    }
}
static fc2vr::controllers::QuestPreset g_handAlignment;
// Render-thread history. Reset even dormant seat and mounted views together
// so their first frame after a crash cannot blend from the previous seat.
static struct BodyViewHistory {
    fc2vr::tracking::PoseFrameBuilder builder;
    fc2vr::tracking::PoseFrameBuilder gameplayBuilder;
    fc2vr::tracking::TurnIntent turnIntent;
    fc2vr::tracking::QuadView quadView;
    fc2vr::tracking::RideDetector detector;
    fc2vr::tracking::DriverSeatView driverView;
    fc2vr::tracking::QuadSidearmHeading quadHeading;
    fc2vr::tracking::ShotViewComfort shotComfort;
    fc2vr::tracking::PivotEntryEye pivotEntryEye;
    fc2vr::tracking::MountedViewHeight mountedHeight;
    fc2vr::tracking::MountedSeatView seatView;
    fc2vr::tracking::GunnerEyeHeight gunnerEye;
    fc2vr::tracking::CrouchEyeHeight crouchEye;
    fc2vr::prone::View proneView;
    fc2vr::tracking::MountedHandoffView handoff;
    float seatOffset[3]{};
    bool seatValid=false;
    double seatTime=0;
    V3 offsets[2]{},previous[2]{},repair{};
    bool smoothed=false;
    double carryTime=0,repairTime=0;
    uint64_t carrySequence=~0ull,repairSequence=~0ull;
} g_bodyView;

static PoseFrame PreparePoseFrame(uint32_t sequence, uint8_t* rc, bool stabilize,float headY) {
    auto& builder=g_bodyView.builder;
    auto& gameplayBuilder=g_bodyView.gameplayBuilder;
    fc2vr::tracking::SteadyInput input;
    input.nowMs = NowMs();
    using fc2vr::tracking::MountTransfer;
    const auto transfer=arms::VisualMountTransfer();
    float pos[3]{}, heading = 0;
    const bool havePlayer = arms::PlayerState(pos, &heading);   // v232: always read (the ride check needs it in every mode)
    input.eligible = stabilize && g_cfg.steadyCam && controls::HandPresentationControls() && controls::VehicleMode() == 0
        && !controls::MountedWeapon() && transfer==MountTransfer::None && havePlayer;
    if(arms::Swimming()) input.eligible=false;
    input.playerPosition = {pos[0],pos[1],pos[2]};
    auto& turnIntent=g_bodyView.turnIntent;
    input.turning = turnIntent.Update(input.nowMs,fabsf(xr::Hand(1).stick.x)>0.15f,input.eligible);
    const auto body = arms::ReadBodyPoses();
    // Timestamp after the copy: a worker can publish between input.nowMs and
    // this snapshot. Its rig identity is still current, not a future sample.
    const auto bodyOwner=fc2vr::tracking::OwnerFor(body.latest,NowMs());
    auto& quadView=g_bodyView.quadView;
    const bool leavingQuad=quadView.Update(input.nowMs,controls::QuadDriverSeat(),controls::VehicleMode(),
        controls::CinematicControls(),controls::LoadingControls() || arms::LoadingTransition() ||
        controls::MenuControls() || controls::MountedWeapon() || transfer!=MountTransfer::None);
    if(g_diagLog) diag::QuadPace(leavingQuad,controls::CinematicControls(),controls::QuadTransition());
    {   // The intro uses the default action map. A passive ride is still a ride
        // while stopped; require an input/posture/owner transition to leave it.
        auto& detector=g_bodyView.detector;
        const xr::HandState& L = xr::Hand(0); bool stick = fabsf(L.stick.x) > 0.2f || fabsf(L.stick.y) > 0.2f;
        const bool riding=detector.Update(input.nowMs,input.playerPosition,body.latest.skeleton,body.latest.graphics,
            havePlayer && body.latest.valid,stick,controls::VehicleMode()!=0,
            leavingQuad || controls::MenuControls() || controls::LoadingControls() || (controls::VehicleMode()==0
                && (arms::SwimmingOrShoreTransition() || arms::PhysicalLocomotion() || arms::TurretExitTransition() || arms::VehicleRepairOwnsHands()
                    || controls::OwnsPhysicalCrouch(body.latest.nativeView.pawnData)
                    || arms::CurrentWeapon()!=nullptr || !controls::NormalControls())),
            body.latest.camera.z-body.latest.root[14]);
        if (riding!=g_riding) LOG("steady camera: %s (ride continuity)",riding ? "riding (off)" : "on foot");
        g_riding=riding;
        controls::SetPassiveRide(detector.PassengerControls() && controls::VehicleMode()==0);
        static uint64_t prevMs=0;
        static float prevPos[3]{};
        static unsigned prior=~0u;
        const unsigned state=unsigned(havePlayer)+2*riding+4*detector.PassengerControls()+8*controls::PassiveRide();
        const auto dt=input.nowMs-prevMs;
        if(dt>=250 || state!=prior){
            const bool valid=prevMs && (prior&1) && havePlayer && dt && dt<=750;
            float scale=valid?1000.f/dt:0.f;
            DLOG("body t=%llu player=%d pos=%.3f,%.3f,%.3f velocityValid=%d estimatedVelocity=%.2f,%.2f,%.2f cameraRide=%d detectedPassenger=%d passive=%d",
                (unsigned long long)input.nowMs,int(havePlayer),pos[0],pos[1],pos[2],int(valid),(pos[0]-prevPos[0])*scale,(pos[1]-prevPos[1])*scale,(pos[2]-prevPos[2])*scale,int(riding),int(detector.PassengerControls()),int(controls::PassiveRide()));
            prevMs=input.nowMs;prior=state;for(int k=0;k<3;k++)prevPos[k]=pos[k];
        }
        if (g_riding) input.eligible=false;
    }
    GameBasis gb = BasisFromGameCam(rc);
    bool trackedHeading=false;
    {
        float corrected=0,transferred=0;uint64_t reference=0;
        const bool onFoot=controls::LocomotionControls() && controls::VehicleMode()==0 && !controls::MountedWeapon() && !g_riding;
        if(arms::BodyYawBasis(atan2f(gb.F.y,gb.F.x),onFoot,corrected,transferred,reference)){
            trackedHeading=onFoot;
            gb.F={cosf(corrected),sinf(corrected),0};gb.R={gb.F.y,-gb.F.x,0};
        }
    }
    const V3 nativeOrigin = gb.P;
    V3 mortarViewOrigin{};
    const bool plantedMortar=controls::MortarControls() && arms::MortarPlantRequested(&mortarViewOrigin,
        (headY-g_ref.pos.y+g_cfg.heightOffset)*g_cfg.worldScale,g_cfg.worldScale);
    fc2vr::tracking::BodyPose nativeBody;
    auto anchor = fc2vr::tracking::AnchorFor(body.latest, false);
    if (g_cfg.sceneViewMatchNative) {
        nativeBody=body.MatchCamera(nativeOrigin,input.nowMs);
        anchor=fc2vr::tracking::SceneAnchor(nativeBody,nativeOrigin,input);
    }
    {   // v231 camera on the body clock: the game's camera is one game frame behind the player's body (it moves by the
        // body's previous step), so the body, arms and weapon jitter by the frame-to-frame step difference. The body's
        // Camera bone from the latest skeleton update is where the camera will be next frame: use it.
        static long lastSeq = 0; long seq = arms::CamBoneSeq();
        float bp[3], bw[16];
        // v234 CameraOnBodyClock=2: the Camera bone of the skeleton update this frame DRAWS (the one before the latest).
        // With the latest update (1) the view led the drawn body by one game step - while strafing at 5 m/s ~5 cm, so
        // the body, arms, hands and weapon trailed sideways behind the view (the same fix as VehicleViewPrevious).
        if (!g_cfg.sceneViewMatchNative && g_camBodyClock == 2 && arms::CamBoneRoot(bp, bw, true)) {
            float dx = bp[0] - gb.P.x, dy = bp[1] - gb.P.y, dz = bp[2] - gb.P.z;
            if (dx * dx + dy * dy + dz * dz < 0.6f * 0.6f) {
                gb.P = { bp[0], bp[1], bp[2] };
                // test 3: SteadyCamera works on the camera's offset from the player. Take the player's position from the SAME
                // update (its skeleton world matrix), not the entity's newest position: mixing the two put a whole game step
                // (or none, depending on thread timing) into the offset - the forward part passes straight through, so the
                // view jumped ~5 cm back and forth while walking.
                input.playerPosition = { bw[12], bw[13], bw[14] };
                {   // test 3 diagnostic: the camera-to-player offset along the view, from the entity's newest position vs the
                    // drawn update's skeleton; and how many skeleton updates arrive per render frame
                    static double se = 0, se2 = 0, sw = 0, sw2 = 0; static int n = 0, upd[3] = {}; static long ls = 0; static double lt = 0;
                    float fx = gb.F.x, fy = gb.F.y;
                    double oe = (bp[0] - pos[0]) * fx + (bp[1] - pos[1]) * fy, ow = (bp[0] - bw[12]) * fx + (bp[1] - bw[13]) * fy;
                    se += oe; se2 += oe * oe; sw += ow; sw2 += ow * ow; ++n;
                    long d = seq - ls; ls = seq; ++upd[d <= 0 ? 0 : d == 1 ? 1 : 2];
                    if (input.nowMs - lt > 10000 && n > 100) {
                        double me = se / n, mw = sw / n;
                        DLOG("view clock 2: camera-player offset along the view - entity %.1f mm (std %.1f), drawn skeleton %.1f mm (std %.1f); skeleton updates per frame 0:%d 1:%d 2+:%d",
                            me * 1000, sqrt(fmax(0, se2 / n - me * me)) * 1000, mw * 1000, sqrt(fmax(0, sw2 / n - mw * mw)) * 1000, upd[0], upd[1], upd[2]);
                        lt = input.nowMs; se = se2 = sw = sw2 = 0; n = 0; upd[0] = upd[1] = upd[2] = 0;
                    }
                }
            }
        } else if (!g_cfg.sceneViewMatchNative && g_camBodyClock == 1 && seq != lastSeq && arms::CamBonePos(bp)) {
            float dx = bp[0] - gb.P.x, dy = bp[1] - gb.P.y, dz = bp[2] - gb.P.z;
            if (dx * dx + dy * dy + dz * dz < 0.6f * 0.6f) { gb.P = { bp[0], bp[1], bp[2] }; }
        }
        lastSeq = seq;
        // v232 vehicles and rides: the Camera bone moves against the seated body (driver / passenger animation, ~10 mm
        // of jerk per frame), so the view shook against the car. The view rides on the skeleton's world matrix (the
        // seat) plus the Camera bone's offset from it, low-passed in the seat's frame (VehicleViewSmoothing, seconds).
        {   auto& ls=g_bodyView.seatOffset;auto& have=g_bodyView.seatValid;auto& lt=g_bodyView.seatTime;
            const auto driver=controls::DriverSidearmSeat();
            const double seatNow=driver?NowMs():input.nowMs;
            const auto seat = g_cfg.vehicleViewMatchNative
                ? body.MatchCamera({nativeOrigin.x,nativeOrigin.y,nativeOrigin.z},input.nowMs)
                : body.Select(g_cfg.vehicleViewPrev != 0);
            const float cp[3] = {seat.camera.x,seat.camera.y,seat.camera.z}; const float* Wm = seat.root.data();
            double tn = input.nowMs; float dt = lt > 0 ? (float)((tn - lt) * 0.001) : 1.0f; lt = tn;
            bool veh = g_cfg.vehicleViewSmooth > 0 && (controls::VehicleMode() != 0 || g_riding);
            if (veh && g_cfg.vehicleViewMatchNative) {
                // The CPU worker may be ahead of the queued draw. Latest/previous
                // is a scheduling accident, not a render-state identity. On a
                // missing/ambiguous match, preserve the native camera and rebase
                // hands from that camera instead of guessing a seat transform.
                gb.P=nativeOrigin;
                anchor={{nativeOrigin.x,nativeOrigin.y,nativeOrigin.z},0,true,false};
            }
            if (veh && seat.valid) {
                float d[3] = { cp[0] - Wm[12], cp[1] - Wm[13], cp[2] - Wm[14] }, l[3];
                for (int r = 0; r < 3; ++r) { float n2 = Wm[r * 4] * Wm[r * 4] + Wm[r * 4 + 1] * Wm[r * 4 + 1] + Wm[r * 4 + 2] * Wm[r * 4 + 2]; l[r] = n2 > 1e-8f ? (d[0] * Wm[r * 4] + d[1] * Wm[r * 4 + 1] + d[2] * Wm[r * 4 + 2]) / n2 : 0; }
                if (!have || dt > 0.25f || l[0] * l[0] + l[1] * l[1] + l[2] * l[2] > 9.0f) { memcpy(ls, l, 12); have = true; }
                else { float k = 1.0f - expf(-dt / g_cfg.vehicleViewSmooth); for (int r = 0; r < 3; ++r) ls[r] += (l[r] - ls[r]) * k; }
                float p[3]; for (int c = 0; c < 3; ++c) p[c] = Wm[12 + c] + ls[0] * Wm[c] + ls[1] * Wm[4 + c] + ls[2] * Wm[8 + c];
                float ex = p[0] - gb.P.x, ey = p[1] - gb.P.y, ez = p[2] - gb.P.z;
                if (ex * ex + ey * ey + ez * ez < 0.5f * 0.5f) { gb.P = { p[0], p[1], p[2] }; anchor = fc2vr::tracking::AnchorFor(seat,true,true); }
            } else have = false;
            auto& driverView=g_bodyView.driverView;
            // A hierarchy update can arrive between input.nowMs and the copied pose history.
            const auto scene=driver && (!g_cfg.vehicleViewMatchNative || !seat.valid)
                ? body.MatchCamera(nativeOrigin,seatNow) : seat;
            const bool drawing=arms::DriverSidearmAnimating(driver);
            const bool adjusted=driverView.Update(driver,drawing,body,scene,seatNow,nativeOrigin,gb,anchor);
            if(adjusted) have=false; // restart ordinary smoothing from the holstered driving pose
            auto& quadHeading=g_bodyView.quadHeading;
            quadHeading.Update(driver==controls::QuadDriverSeat()?driver:0,drawing || adjusted,body.latest,seatNow,gb);
            if (veh && g_cfg.vehicleViewMatchNative) {
                static unsigned matched=0,missed=0;
                if (anchor.root) ++matched; else ++missed;
                if ((matched+missed)%900==0) LOG("vehicle camera: %u seat-anchored, %u native fallbacks",matched,missed);
            }
        }
    }
    if(plantedMortar) {
        gb.P=mortarViewOrigin;
        input.eligible=false;
        anchor={gb.P,0,true,false};
    }
    quadView.Apply(gb);
    const GameBasis beforeComfort=gb;
    auto& shotComfort=g_bodyView.shotComfort;
    // Weapon impulses are a comfort rule independent of optional running bob.
    const bool recoilComfort=stabilize && havePlayer && !arms::IsolatesOnFootShotView() && controls::LocomotionControls() && !g_riding
        && !controls::VehicleMode() && !controls::MountedWeapon() && !plantedMortar
        && transfer==MountTransfer::None && !arms::SwimmingOrShoreTransition();
    if(recoilComfort && !g_cfg.sceneViewMatchNative) nativeBody=body.MatchCamera(nativeOrigin,input.nowMs);
    const auto comfort=shotComfort.Update(gb,nativeBody,recoilComfort,&body.latest,NowMs(),trackedHeading);
    PoseFrame frame = builder.Build(sequence, comfort.basis, TrackingReference(), g_cfg.worldScale, input);
    frame.gameplay=gameplayBuilder.Build(sequence,beforeComfort,TrackingReference(),g_cfg.worldScale,input).game;
    frame.raw=beforeComfort;frame.comfortActive=comfort.active;
    frame.preserveShotHeading=comfort.active && trackedHeading;
    frame.bodyAnchor=comfort.active ? comfort.bodyAnchor : anchor;
    frame.gameplayCameraTransport=comfort.active && anchor.valid && !anchor.root;
    frame.gameplayCameraAnchor=anchor.position;
    frame.nativeOrigin=nativeOrigin;
    frame.bodyOwner=bodyOwner;
    {   // v232: when SteadyCamera stops applying (riding, a vehicle), its offset fades out instead of jumping
        auto& carry=g_bodyView.offsets;auto& lastOff=g_bodyView.previous;
        auto& wasSmoothed=g_bodyView.smoothed;auto& lt=g_bodyView.carryTime;auto& lastSeq=g_bodyView.carrySequence;
        GameBasis* bases[2]={&frame.game,&frame.gameplay};
        if (sequence != lastSeq) {
            lastSeq = sequence; double tn = input.nowMs; float dt = lt > 0 ? (float)((tn - lt) * 0.001) : 1; lt = tn;
            bool smoothed = input.eligible;
            for(int i=0;i<2;++i) {
                const bool shotView=i==0 && comfort.active;
                V3 off=(shotView?frame.gameplay.P:bases[i]->P)-frame.raw.P;
                if(wasSmoothed && !smoothed && Dot(lastOff[i],lastOff[i])<0.25f) carry[i]=lastOff[i];
                lastOff[i]=off;
                if(plantedMortar || shotView)carry[i]={};
                else if(!smoothed) { carry[i]=carry[i]*(dt<1?expf(-dt/0.3f):0.0f);bases[i]->P=frame.raw.P+carry[i]; }
                else carry[i]={0,0,0};
            }
            wasSmoothed=smoothed;
        } else if(!input.eligible) {
            for(int i=comfort.active?1:0;i<2;++i) bases[i]->P=frame.raw.P+carry[i];
        }
    }
    auto& pivotEntryEye=g_bodyView.pivotEntryEye;
    const bool mountLoading=controls::LoadingControls() || arms::LoadingTransition();
    const bool mountPending=transfer==MountTransfer::Enter || controls::TurretMountViewPending()
        || controls::TurretMountGripPending();
    const bool mounted=!mountLoading && controls::MountedWeapon();
    const bool mountPaused=!mountLoading && controls::MenuControls();
    const auto mountPawn=body.latest.nativeView.pawnData;
    if(mountLoading || (!mounted && !mountPending && controls::VehicleMode())) pivotEntryEye={};
    const auto* pivotEntryZ=pivotEntryEye.Height(bodyOwner,mountPawn,input.nowMs);
    const auto support=(mounted || mountPaused || controls::VehicleMode() || transfer!=MountTransfer::None)
        ? arms::MountedSupport() : fc2vr::tracking::MountSupport{};
    {   // Keep the mounted view's standing height out of barrel-pitch animation.
        // Apply after comfort carry, to presentation only. The native gun camera
        // still supplies SetMountedCamera, the world sight line and mounted shots.
        auto& mountedHeight=g_bodyView.mountedHeight;
        const auto matched=mounted || mountPaused ? body.MatchCamera(nativeOrigin,input.nowMs) : fc2vr::tracking::BodyPose{};
        // Firing adds recoil to the render camera, so it no longer identifies
        // a Camera bone within 1 mm. Root translation is still authoritative:
        // continue with the fresh native root instead of dropping the height
        // correction and relearning the gun's current elevation.
        const auto& rootSample=matched.valid ? matched : body.latest;
        const bool active=mountedHeight.Update(frame.game,rootSample,NowMs(),mounted,mountPaused,rootSample.nativeView.pawnData,havePlayer ? pos+2 : nullptr);
        auto& seatView=g_bodyView.seatView;
        auto& gunnerEye=g_bodyView.gunnerEye;
        const auto& stance=body.latest.nativeView;
        if(mountLoading) gunnerEye={};
        else if(stance.valid && havePlayer) {
            const bool standing=controls::LocomotionControls() && !mountPending && transfer==MountTransfer::None
                && !mounted && !mountPaused && !g_riding
                && !controls::VehicleMode() && !controls::CinematicControls()
                && !stance.desiredStance && !stance.effectiveStance;
            gunnerEye.Observe(stance.pawnData,standing,nativeOrigin.z-pos[2]);
        }
        const bool seated=seatView.Update(frame.game,support,mounted,mountPaused,gunnerEye.standing,pivotEntryZ);
        const bool pivotHeightActive=seated && mounted && !support.rail && seatView.UsesPivotEye();
        if(active && matched.valid) frame.bodyAnchor=fc2vr::tracking::AnchorFor(matched,true);
        static bool wasActive=false;static double lastLog=0;
        if(active!=wasActive || (active && input.nowMs-lastLog>2000)) {
            LOG("motion-112 mounted height: active=%d matched=%d nativeZ=%.3f viewZ=%.3f rootZ=%.3f support=%016llx rail=%d gunnerFloor=%.3f standing=%.3f onFootEye=%d",active,matched.valid,nativeOrigin.z,frame.game.P.z,rootSample.root[14],(unsigned long long)support.id,support.rail,support.gunnerFloorZ,gunnerEye.standing,pivotHeightActive);
            wasActive=active;lastLog=input.nowMs;
        }
    }
    if(stabilize && !g_riding && !controls::MountedWeapon()) {
        auto& reach=g_bodyView.repair;auto& last=g_bodyView.repairTime;auto& lastSequence=g_bodyView.repairSequence;
        if(arms::LoadingTransition() || controls::VehicleMode() || controls::MenuControls()) reach={};
        if(lastSequence!=sequence) {
            const double dt=(input.nowMs-last)*.001;
            const auto desired=arms::VehicleRepairReach();
            reach=dt>0 && dt<.10 ? reach+(desired-reach)*(1.f-expf(-float(dt)/.18f)) : V3{};
            last=input.nowMs;lastSequence=sequence;
        }
        frame.repairReach=reach;
        frame.game.P=frame.game.P+reach;
    }
    if (sequence % 900 == 0) DLOG("pose frame shared-camera-1 seq=%llu steadyEligible=%d rawP=%.3f,%.3f,%.3f effectiveP=%.3f,%.3f,%.3f rawF=%.4f,%.4f effectiveF=%.4f,%.4f",
        (unsigned long long)frame.sequence, input.eligible, frame.raw.P.x, frame.raw.P.y, frame.raw.P.z,
        frame.game.P.x, frame.game.P.y, frame.game.P.z, frame.raw.F.x, frame.raw.F.y, frame.game.F.x, frame.game.F.y);
    // The HMD already supplies the entire physical drop. Remove the native
    // stance animation once from the shared eyes/hands/interaction basis.
    auto& crouchEye=g_bodyView.crouchEye;
    const auto& stance=body.latest.nativeView;
    // RideDetector can classify an empty-handed, stationary pawn as riding
    // while its capsule settles on a wall or deck. Actual native stance
    // ownership determines physical crouch. Record the upright reference
    // before the gesture even when the ride heuristic is active.
    const bool stanceContext=havePlayer && g_rsOn && !controls::MountedWeapon() && !controls::VehicleMode();
    float correction=0;
    if(!stanceContext) crouchEye={};
    else if(stance.valid && stance.pawnData && bodyOwner.skeleton) {
        correction=crouchEye.Correction(stance.pawnData,nativeOrigin.z-pos[2],
            controls::OwnsPhysicalCrouch(stance.pawnData),stance.desiredStance,stance.effectiveStance,input.nowMs);
    }
    // Apply the same vertical translation to the eyes, controllers and aim.
    // Leave the native body anchor intact for late pose transport.
    auto& proneView=g_bodyView.proneView;
    if(!mountPaused && (fc2vr::prone::enabled || proneView.owner)) {
        const bool onFoot=fc2vr::prone::enabled && havePlayer && stance.valid && stance.pawnData && bodyOwner.skeleton
            && !mountLoading && !mounted && !mountPending && transfer==MountTransfer::None
            && !controls::VehicleMode() && !controls::PassiveRide() && !controls::CinematicControls()
            && !arms::SwimmingOrShoreTransition() && !arms::ClimbingActive() && !controls::WalkingBriefing()
            && (controls::LocomotionControls() || controls::NormalControls() || controls::MapControls());
        const auto pawn=onFoot ? stance.pawnData : 0;
        const bool manual=pawn && stance.desiredStance==1 && stance.effectiveStance==1
            && !controls::OwnsPhysicalCrouch(pawn);
        fc2vr::prone::Observe(manual ? pawn : 0);
        correction+=proneView.Offset(pawn,fc2vr::prone::Active(),frame.game.P.z-pos[2],input.nowMs);
    }
    // Restore standing eye height only for a freshly recovered local rig.
    // HMD motion, physical crouch and the configured HeightOffset remain independent.
    static fc2vr::reset_height::Lift lift;
    const bool upright=havePlayer && stance.valid && !stance.desiredStance && !stance.effectiveStance
        && !mountLoading && !mountPaused && !mounted && !mountPending && transfer==MountTransfer::None
        && !controls::VehicleMode() && !controls::PassiveRide() && !controls::CinematicControls()
        && !arms::SwimmingOrShoreTransition() && !arms::ClimbingActive() && !fc2vr::prone::Active()
        && !controls::OwnsPhysicalCrouch(stance.pawnData) && controls::NormalControls();
    const float targetEye=upright?arms::RecoveryEyeHeight(stance.pawnData,bodyOwner.skeleton):0.f;
    const float baseEye=frame.game.P.z-pos[2];
    const float raise=lift.Step(stance.pawnData,bodyOwner.skeleton,input.nowMs,targetEye,baseEye);
    correction+=raise;
    static double lastHeightReport=0;
    if(targetEye>0 && input.nowMs-lastHeightReport>500){
        lastHeightReport=input.nowMs;
        DLOG("eye base=%.3f target=%.3f lift=%.3f headDelta=%.3f",baseEye,targetEye,raise,
            (headY-g_ref.pos.y+g_cfg.heightOffset)*g_cfg.worldScale);
    }
    frame.game.P.z+=correction;
    frame.gameplay.P.z+=correction;
    {
        auto& handoff=g_bodyView.handoff;
        const bool allowed=stabilize && !mountLoading && !mountPaused
            && (!controls::CinematicControls() || transfer!=MountTransfer::None || mounted);
        frame.mountHandoff=handoff.Update(frame.game,input.nowMs,bodyOwner,allowed,mounted,transfer,support);
        frame.mountCover=std::max(handoff.Cover(),quadView.Cover());
        if(frame.mountHandoff) frame.bodyAnchor={frame.game.P,0,false,false};
        static bool held=false;
        if(held!=frame.mountHandoff) {
            held=frame.mountHandoff;
            LOG("turret transition: held=%d native=%d mounted=%d eye=%.3f,%.3f,%.3f cover=%.2f",
                held,int(transfer),mounted,frame.game.P.x,frame.game.P.y,frame.game.P.z,frame.mountCover);
        }
    }
    if(stabilize && !mountLoading && !mounted && !mountPending && !mountPaused && !frame.mountHandoff && !g_riding
        && !controls::VehicleMode() && !controls::CinematicControls() && controls::LocomotionControls())
        pivotEntryEye.Observe(bodyOwner,mountPawn,input.nowMs,frame.game.P.z);
    if(g_cfg.controllerDiagnostics && havePlayer) {
        static double lastTrace=0;
        if(input.nowMs-lastTrace>=250) {
            lastTrace=input.nowMs;
            LOG("controller trace: feet=%.3f,%.3f,%.3f heading=%.4f forward=%.4f,%.4f nativeZ=%.3f viewZ=%.3f headDrop=%.3f stance=%u/%u eyeCorrection=%.3f mounted=%d climbing=%d stick=%.3f pitch=%.3f nativeYaw=%.4f viewXY=%.3f,%.3f",
                pos[0],pos[1],pos[2],heading,frame.game.F.x,frame.game.F.y,nativeOrigin.z,frame.game.P.z,
                g_ref.pos.y-headY,stance.desiredStance,stance.effectiveStance,correction,controls::MountedWeapon(),arms::ClimbingActive(),
                std::hypot(xr::Hand(0).stick.x,xr::Hand(0).stick.y),F<float>(rc,cam::World+24),atan2f(F<float>(rc,cam::World+20),F<float>(rc,cam::World+16)),frame.game.P.x,frame.game.P.y);
        }
    }
    return frame;
}
static void GripsGame(const PoseFrame& frame, float out[2][6]) {   // the controllers' grips and a point 0.4 m ahead of each, game space (AFW hands)
    for (int i = 0; i < 2; ++i) {
        const xr::HandState& h = xr::Hand(i);
        for (int k = 0; k < 6; ++k) out[i][k] = NAN;
        if (!h.gripValid) continue;
        V3 p = frame.WorldPosition(ToV3(h.grip.position));
        out[i][0] = p.x; out[i][1] = p.y; out[i][2] = p.z;
        if (!h.aimValid) continue;
        V3 tp = ToV3(h.grip.position) + QRot(h.aim.orientation, { 0, 0, -1 }) * 0.4f;
        V3 t = frame.WorldPosition(tp);
        out[i][3] = t.x; out[i][4] = t.y; out[i][5] = t.z;
    }
}


static void ModOff(uintptr_t a, char* out, size_t n);
// ============================================================ profiling
static double g_qpcToMs = 0;
static inline double NowMs() { LARGE_INTEGER c; QueryPerformanceCounter(&c); return c.QuadPart * g_qpcToMs; }
static bool g_treeSuppress = false;
static volatile LONG g_treeMakes = 0, g_treeMakesEye = 0;
static uint32_t g_frame = 0;
static bool g_inEye = false;
static bool g_physicalScopePass=false,g_physicalScopeStored=false,g_physicalScopeFault=false;
static physical_scope_draw::Token g_physicalScopeToken{};
static std::atomic<bool> g_opticalDeviceReset{false};
static unsigned g_opticalFailures=0;
static bool g_freecamNearPass=false;
static inline bool FreecamHideNearDraw();
static ID3D10Device* g_dev10 = nullptr;
static int g_renderEye = -1;   // eye whose scene is being rendered (-1 = none)
static thread_local bool g_trackEyeColour = false;
static thread_local bool g_nativeEyeColour = false;
static thread_local bool g_fallbackEyeColour = false;
static float (__cdecl* g_jackalSaturation)() = nullptr;
static int g_eyeSize[2] = { 0, 0 };
static int g_outSize[2] = { 0, 0 };   // DLSS upscaling: the shown eye size (the eyes render g_eyeSize); 0 = same size
static bool g_upscale = false;
static volatile float g_nearMaxDepth = 0.0f;       // largest depth the near pass (arms, weapon) writes (DLSS mask)
static volatile LONG g_treeCalls = 0, g_treeRebuilds = 0, g_treeSkipped = 0;
static volatile LONG g_nearProjEye = 0, g_uiBegins = 0;
struct Prof { double wait = 0, eye0 = 0, eye1 = 0, cams = 0, copies = 0, end = 0, present = 0, frame = 0; int n = 0; } g_prof;
static double g_lastFrameStart = 0;
static volatile LONG g_texCreates = 0, g_rtvCreates = 0;
static LONG g_texLogged = 0;
static LONG g_rtvLogged = 0;

typedef HRESULT (STDMETHODCALLTYPE *CreateTexture2D_t)(ID3D10Device*, const D3D10_TEXTURE2D_DESC*, const D3D10_SUBRESOURCE_DATA*, ID3D10Texture2D**);
typedef HRESULT (STDMETHODCALLTYPE *CreateRTV_t)(ID3D10Device*, ID3D10Resource*, const D3D10_RENDER_TARGET_VIEW_DESC*, ID3D10RenderTargetView**);
static bool g_profArmed = false;   // log resource creation only once VR frames are running
static CreateTexture2D_t o_CreateTexture2D = nullptr;
typedef HRESULT (STDMETHODCALLTYPE *CreateBuffer_t)(ID3D10Device*, const D3D10_BUFFER_DESC*, const D3D10_SUBRESOURCE_DATA*, ID3D10Buffer**);
static CreateBuffer_t o_CreateBuffer = nullptr;
static volatile LONG g_bufCreates = 0; static LONGLONG g_bufBytes = 0;
static void ModOff(uintptr_t a, char* out, size_t n);
struct BufSite { uint32_t c[4]; int usage, bind; uint32_t n; uint64_t bytes; };
static BufSite g_bufSites[128];
static void* g_capRTV0 = nullptr; static int g_capEye = 0;
#include <string>
#include <vector>
static void ShowToast(const char* t);

namespace cbcap { void HookCreatePS(void**); }

namespace jackalfix_vr {
using RunGame = bool (__cdecl*)(HINSTANCE,const char*);
using Init = BOOL (__cdecl*)(unsigned,BOOL,void (__cdecl*)(void**),const void*);
using AppendOptions = void (__cdecl*)(void*);
using NpcFix = BOOL (__cdecl*)();
using Rewrite = size_t (__cdecl*)(const void*,size_t,void*,size_t);
static RunGame originalRunGame;
static Rewrite rewrite;
static bool autoJobs, nativePhysics, nativeShadowFilter, deferredNpc, initialized, threadHook;
static std::atomic<unsigned> rewritten{};
static void LoadOptions(const char* path) {
    requested=GetPrivateProfileIntA("JackalFix","Enabled",1,path)!=0;
    nativeShadowFilter=requested && GetPrivateProfileIntA("JackalFix","NativeShadowFilter",0,path)!=0;
    char value[16]{};
    GetPrivateProfileStringA("VR","JobThreads","auto",value,sizeof value,path);
    autoJobs=requested && !_stricmp(value,"auto");
    GetPrivateProfileStringA("VR","PhysicsThreads","1",value,sizeof value,path);
    nativePhysics=requested && !_stricmp(value,"game");
}
static bool EnabledUtilisation() {
    char file[MAX_PATH]{};
    snprintf(file,sizeof file,"%splugins\\FC2JackalFix.ini",g_dir);
    return GetPrivateProfileIntA("Graphics","ImprovedUtilisation",1,file)!=0;
}
static std::wstring PluginPath(const wchar_t* name) {
    wchar_t path[32768]{};
    HMODULE proxy{};
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(&PluginPath),&proxy)) return {};
    const auto count=GetModuleFileNameW(proxy,path,std::size(path));
    if (!count || count>=std::size(path)) return {};
    std::wstring result(path,count);
    const auto slash=result.find_last_of(L"\\/");
    if (slash==std::wstring::npos) return {};
    result.resize(slash+1);
    return result+L"plugins\\"+name;
}
// The general scheduler has a separate early return for stereo occlusion.
// Report its actual selection, including when it overrides the auto policy.
static void LogSettings(int workers=-1) {
    const auto file=PluginPath(L"FC2JackalFix.ini");
    auto get=[&](const wchar_t* section,const wchar_t* key,int fallback=0) {
        return GetPrivateProfileIntW(section,key,fallback,file.c_str());
    };
    LOG("Jackal Fix VR: Enabled=%d loaded=%d (%s) BeyondUltraGeometry=%u BeyondUltraTerrain=%u "
        "BeyondUltraShadows=%u ShadowFiltering=%u ImprovedUtilisation=%u VolumetricFog=%u VolumetricClouds=%u JOB_THREADS=%s receiver=%s",
        int(requested),int(initialized),initialized?"startup":"inactive settings",
        get(L"BeyondUltra",L"BeyondUltraGeometry"),get(L"BeyondUltra",L"BeyondUltraTerrain"),
        get(L"BeyondUltra",L"BeyondUltraShadows"),get(L"Graphics",L"ShadowFiltering",1),
        get(L"Graphics",L"ImprovedUtilisation",1),get(L"Graphics",L"VolumetricFog"),get(L"Graphics",L"VolumetricClouds"),
        workers<0?"game-managed":std::to_string(workers).c_str(),rewrite ? "Jackal" : "native");
}
static bool Load(bool allowNpc) {
    if (!requested) return false;
    const auto standalone=PluginPath(L"FC2JackalFix.asi");
    if (!standalone.empty() && GetFileAttributesW(standalone.c_str())!=INVALID_FILE_ATTRIBUTES)
        LOG("Jackal Fix VR: standalone ASI present; the VR loader never loads it");
    if (GetModuleHandleW(L"FC2JackalFix.asi") || !gameaddr::Verified()) {
        LOG("Jackal Fix VR: skipped (standalone loaded or unsupported Dunia image)");
        return false;
    }
    const auto path=PluginPath(L"FC2JackalFixVR.asi");
    const auto plugin=path.empty() ? nullptr : LoadLibraryW(path.c_str());
    if (!plugin) {
        LOG("Jackal Fix VR: plugin load failed (%lu)",GetLastError());
        return false;
    }
    auto init=reinterpret_cast<Init>(reinterpret_cast<uintptr_t>(GetProcAddress(plugin,"FC2JackalFixVR_InitializeWithOptions")));
    auto append=reinterpret_cast<AppendOptions>(reinterpret_cast<uintptr_t>(GetProcAddress(plugin,"FC2JackalFixVR_AppendOptions")));
    auto npc=reinterpret_cast<NpcFix>(reinterpret_cast<uintptr_t>(GetProcAddress(plugin,"FC2JackalFixVR_NpcFix")));
    auto shader=reinterpret_cast<Rewrite>(reinterpret_cast<uintptr_t>(GetProcAddress(plugin,"FC2JackalFixVR_ShadowReceiver")));
    if (!init || !append || !npc || !shader) {
        LOG("Jackal Fix VR: initialization exports missing");
        return false;
    }
    using ColorFilterQuery = BOOL (__cdecl*)();
    using SetColorFilterQuery = void (__cdecl*)(ColorFilterQuery);
    const auto setColorFilterQuery = reinterpret_cast<SetColorFilterQuery>(
        reinterpret_cast<uintptr_t>(GetProcAddress(plugin, "FC2JackalFixVR_SetColorFilterQuery")));
    if (g_cfg.enable && setColorFilterQuery) {
        setColorFilterQuery(+[]() -> BOOL { return arms::BrownColourFilterRemovalActive() ? TRUE : FALSE; });
        LOG("Jackal Fix VR: live brown colour filter priority registered");
    }
    using ColorFilterTrace = void (__cdecl*)(BOOL, float, float, float);
    using SetColorFilterTrace = void (__cdecl*)(ColorFilterTrace);
    const auto setColorFilterTrace = reinterpret_cast<SetColorFilterTrace>(
        reinterpret_cast<uintptr_t>(GetProcAddress(plugin, "FC2JackalFixVR_SetColorFilterTrace")));
    if (g_cfg.enable && setColorFilterTrace) {
        setColorFilterTrace(+[](BOOL overrideActive, float prior, float saved, float effective) {
            if (g_trackEyeColour) g_nativeEyeColour = true;
            struct Sample { bool seen = false; BOOL overrideActive = FALSE; float saved = 0; };
            static thread_local Sample previous[3];
            const int eye = g_renderEye == 0 || g_renderEye == 1 ? g_renderEye : -1;
            auto& sample = previous[eye + 1];
            if (sample.seen && sample.overrideActive == overrideActive && sample.saved == saved) return;
            sample = {true, overrideActive, saved};
            static std::atomic<unsigned> count{0};
            if (count.fetch_add(1, std::memory_order_relaxed) < 48)
                LOG("colour trace: adaptive bloom eye=%d override=%d prior=%.3f saved=%.3f effective=%.3f",
                    eye, int(overrideActive), prior, saved, effective);
        });
    }
    // The optional native path changes only the pixel shader that samples
    // sun shadows. Keep VR cascade sizing, sharing and all other Jackal hooks.
    rewrite=(g_cfg.enable && nativeShadowFilter) ? nullptr : shader;
    const void* optionsSite=notebook::OptionsBuildSite();
    const auto cascadeSize = g_cfg.enable ? g_cfg.shadowMapSize : 0;
    if (!init(cascadeSize,allowNpc,&cbcap::HookCreatePS,optionsSite)) {
        rewrite=nullptr;
        LOG("Jackal Fix VR: plugin rejected or initialization unavailable");
        return false;
    }
    initialized=true;
    g_cheatBridge.store(reinterpret_cast<CheatBridge>(reinterpret_cast<uintptr_t>(GetProcAddress(plugin,"FC2JackalFixVR_Cheats"))));
    if (optionsSite) notebook::SetOptionsExtension(append);
    if (g_cfg.enable && setColorFilterTrace)
        g_jackalSaturation = reinterpret_cast<decltype(g_jackalSaturation)>(
            reinterpret_cast<uintptr_t>(GetProcAddress(plugin, "FC2JackalFixVR_GetSaturation")));
    const bool active=npc()!=FALSE;
    LOG("Jackal Fix VR: plugin initialized; VR shadow size override=%d; NPC support hook=%d",cascadeSize,int(active));
    return active;
}
static bool __cdecl StartGame(HINSTANCE instance,const char* args);
static bool HookStartup(HMODULE dunia) {
    const auto exe=GetModuleHandleW(nullptr);
    const auto native=reinterpret_cast<RunGame>(reinterpret_cast<uintptr_t>(
        GetProcAddress(dunia,"?RunGame@@YA_NPAUHINSTANCE__@@PBD@Z")));
    if (!exe || !native) return false;
    auto* image=reinterpret_cast<uint8_t*>(exe);
    auto* dos=reinterpret_cast<IMAGE_DOS_HEADER*>(image);
    if (dos->e_magic!=IMAGE_DOS_SIGNATURE || dos->e_lfanew<sizeof(*dos) || dos->e_lfanew>4096) return false;
    const auto* nt=reinterpret_cast<const IMAGE_NT_HEADERS32*>(image+dos->e_lfanew);
    if (nt->Signature!=IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic!=IMAGE_NT_OPTIONAL_HDR32_MAGIC) return false;
    const auto limit=nt->OptionalHeader.SizeOfImage;
    auto within=[limit](DWORD rva,size_t size) { return rva!=0 && rva<limit && size<=limit-rva; };
    const auto& imports=nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!within(imports.VirtualAddress,imports.Size)) return false;
    const auto* entry=reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(image+imports.VirtualAddress);
    for (size_t i=0;i<imports.Size/sizeof(*entry) && entry[i].Name;++i) {
        if (!within(entry[i].Name,sizeof("Dunia.dll")) ||
            _strnicmp(reinterpret_cast<const char*>(image+entry[i].Name),"Dunia.dll",sizeof("Dunia.dll"))) continue;
        const auto values=entry[i].FirstThunk;
        if (!within(values,sizeof(RunGame))) return false;
        auto* slots=reinterpret_cast<RunGame*>(image+values);
        for (size_t j=0;j<(limit-values)/sizeof(*slots) && slots[j];++j) {
            if (slots[j]!=native) continue;
            DWORD old{};
            if (!VirtualProtect(&slots[j],sizeof(slots[j]),PAGE_READWRITE,&old)) return false;
            originalRunGame=native;
            InterlockedExchangePointer(reinterpret_cast<void* volatile*>(&slots[j]),reinterpret_cast<void*>(&StartGame));
            DWORD discarded{};
            VirtualProtect(&slots[j],sizeof(slots[j]),old,&discarded);
            return true;
        }
    }
    return false;
}
}

namespace cbcap { void NoteBuffer(ID3D10Buffer* b); void HookCreateVS(void** vt); void Install(void** vt); void Arm(); void Present(const char* dir); void NoteBones(const float* W, const float* models, int n); }
// v234: a CPU copy of the HUD's dynamic vertex buffer (every HUD piece's corners as screen fractions, 24-byte vertices),
// filled from the game's own writes (ID3D10Buffer::Map / Unmap), so each HUD draw can be placed before it is drawn
struct VbShadow { ID3D10Buffer* b; uint8_t* data; UINT size; uint8_t cover[1024]; uint32_t stamp[1024]; void* mapped; UINT lastEnd; bool synced; int maps, mapsLast; uint32_t lastUse; };
static const int kVbMax = 32; static VbShadow g_vbs[kVbMax]; static int g_vbN = 0; static ID3D10Buffer* g_uiVB = nullptr;   // g_uiVB: any followed buffer (the HUD is on)
static uint32_t g_vbFrameNo = 1; static uint64_t g_vbBytesFrame = 0;
static int g_vbStatDraws = 0, g_vbStatMoved = 0, g_vbStatStale = 0, g_vbStatOther = 0, g_vbStatFrames = 0; static uint64_t g_vbStatBytes = 0; static int g_vbStatMaps = 0;
static VbShadow* VbFind(ID3D10Buffer* b) { for (int i = 0; i < g_vbN; ++i) if (g_vbs[i].b == b) return &g_vbs[i]; return nullptr; }
// v234 test 29: the game writes the followed HUD buffers into our own (cached, write-watched) copy instead of the GPU
// memory; at Unmap only the 4 KB pages it touched are forwarded to the real buffer. No slow reads of GPU upload memory,
// and the copy always holds exactly what the GPU draws.
static bool g_vbRedirect = true;
// read write-combined (GPU upload) memory with streaming loads: a plain memcpy reads it uncached, many times slower
__attribute__((target("sse4.1"))) static void VbReadWC(uint8_t* dst, const uint8_t* src, UINT n) {
    UINT i = 0;
    if (((uintptr_t)src & 15) == 0) for (; i + 64 <= n; i += 64) {
        __m128i a = _mm_stream_load_si128((__m128i*)(src + i)), b = _mm_stream_load_si128((__m128i*)(src + i + 16));
        __m128i c = _mm_stream_load_si128((__m128i*)(src + i + 32)), d = _mm_stream_load_si128((__m128i*)(src + i + 48));
        _mm_storeu_si128((__m128i*)(dst + i), a); _mm_storeu_si128((__m128i*)(dst + i + 16), b); _mm_storeu_si128((__m128i*)(dst + i + 32), c); _mm_storeu_si128((__m128i*)(dst + i + 48), d);
    }
    if (i < n) memcpy(dst + i, src + i, n - i);
}
static bool VbSseOk() { static int k = -1; if (k < 0) k = __builtin_cpu_supports("sse4.1") ? 1 : 0; return k == 1; }
static void* VbOnMap(ID3D10Buffer* b, int mapType, void* p) {
    VbShadow* v = VbFind(b); if (!v || !p) return p;
    if (!g_vbRedirect) return p;
    {   D3D10_BUFFER_DESC bd; b->GetDesc(&bd);   // the game freed it and a different buffer got the same address
        if (bd.ByteWidth != v->size) {
            uint8_t* d = (uint8_t*)VirtualAlloc(nullptr, (bd.ByteWidth + 4095) & ~4095u, MEM_RESERVE | MEM_COMMIT | MEM_WRITE_WATCH, PAGE_READWRITE);
            if (!d) { v->b = nullptr; return p; }
            VirtualFree(v->data, 0, MEM_RELEASE); v->data = d; v->size = bd.ByteWidth; v->synced = false; memset(v->cover, 0, sizeof v->cover);
        } }
    v->lastUse = g_vbFrameNo;
    if (mapType == D3D10_MAP_WRITE_DISCARD) { memset(v->cover, 0, sizeof v->cover); v->synced = true; }
    ++v->maps;
    if (!v->synced) {   // first write since we started following: take the buffer's current contents once (the GPU may still draw them)
        if (VbSseOk()) VbReadWC(v->data, (const uint8_t*)p, v->size); else memcpy(v->data, p, v->size);
        g_vbBytesFrame += v->size; v->synced = true; memset(v->cover, 1, sizeof v->cover);
    }
    ResetWriteWatch(v->data, v->size);   // start clean
    v->mapped = p;
    return v->data;
}
static void VbOnUnmap(ID3D10Buffer* b) {
    VbShadow* v = VbFind(b); if (!v || !v->mapped) return;
    void* pages[64]; ULONG_PTR n = 64; DWORD g = 4096;
    if (GetWriteWatch(WRITE_WATCH_FLAG_RESET, v->data, v->size, pages, &n, &g) != 0 || n == 64) {   // failed / too many: forward everything
        memcpy(v->mapped, v->data, v->size); g_vbBytesFrame += v->size;
        for (UINT k = 0; k < v->size / 256 && k < 1024; ++k) { v->cover[k] = 1; v->stamp[k] = g_vbFrameNo; }
    } else for (ULONG_PTR i = 0; i < n; ++i) {
        UINT off = (UINT)((uint8_t*)pages[i] - v->data), len = g; if (off >= v->size) continue; if (off + len > v->size) len = v->size - off;
        memcpy((uint8_t*)v->mapped + off, v->data + off, len); g_vbBytesFrame += len;
        for (UINT k = off / 256; k < (off + len) / 256 && k < 1024; ++k) { v->cover[k] = 1; v->stamp[k] = g_vbFrameNo; }
    }
    v->mapped = nullptr;
}
static void VbFrame() {
    for (int i = 0; i < g_vbN; ++i) { g_vbs[i].mapsLast = g_vbs[i].maps; g_vbStatMaps += g_vbs[i].maps; g_vbs[i].maps = 0; }
    ++g_vbFrameNo;
    g_vbStatBytes += g_vbBytesFrame; g_vbBytesFrame = 0;
    if (++g_vbStatFrames >= 720 && g_uiVB) {   // every ~10 s
        DLOG("UI: HUD vertex copy - %d buffers, %d frames, %.1f maps and %.1f KB copied per frame; HUD draws checked %d, moved %d, unreadable this frame %d, other buffers %d",
            g_vbN, g_vbStatFrames, g_vbStatMaps / (float)g_vbStatFrames, g_vbStatBytes / 1024.0 / g_vbStatFrames, g_vbStatDraws, g_vbStatMoved, g_vbStatStale, g_vbStatOther);
        g_vbStatFrames = 0; g_vbStatMaps = 0; g_vbStatBytes = 0; g_vbStatDraws = g_vbStatMoved = g_vbStatStale = g_vbStatOther = 0;
    }
}
static HRESULT STDMETHODCALLTYPE Hook_CreateBuffer(ID3D10Device* d, const D3D10_BUFFER_DESC* bd, const D3D10_SUBRESOURCE_DATA* init, ID3D10Buffer** out) {
    InterlockedIncrement(&g_bufCreates);
    if (bd) g_bufBytes += bd->ByteWidth;
    if (g_profArmed && bd) {
        uint32_t c[4] = { 0, 0, 0, 0 }; int found = 0;
        uintptr_t* sp = (uintptr_t*)__builtin_frame_address(0);
        for (int i = 0; i < 600 && found < 4; ++i) { uintptr_t v = sp[i]; if (g_base && v > g_base + 0x1000 && v < g_base + 0xE00000) c[found++] = (uint32_t)(v - g_base + 0x10000000); }
        for (auto& e : g_bufSites) {
            if (e.n && memcmp(e.c, c, sizeof c) == 0 && e.usage == (int)bd->Usage && e.bind == (int)bd->BindFlags) { ++e.n; e.bytes += bd->ByteWidth; break; }
            if (!e.n) { memcpy(e.c, c, sizeof c); e.usage = bd->Usage; e.bind = bd->BindFlags; e.n = 1; e.bytes = bd->ByteWidth; break; }
        }
    }
    HRESULT hr = o_CreateBuffer(d, bd, init, out);
    if (SUCCEEDED(hr) && bd && out && *out) {
        grass_facing::Created(*out,*bd); // also invalidate a recycled non-CB pointer
        if(bd->BindFlags & D3D10_BIND_CONSTANT_BUFFER) cbcap::NoteBuffer(*out);
        dlss_skin::RegisterBuffer(*out, *bd, init ? init->pSysMem : nullptr);
    }
    return hr;
}
static CreateRTV_t o_CreateRTV = nullptr;
#include "gps_screen.inl"
static HRESULT STDMETHODCALLTYPE Hook_CreateTexture2D(ID3D10Device* d, const D3D10_TEXTURE2D_DESC* td, const D3D10_SUBRESOURCE_DATA* init, ID3D10Texture2D** out) {
    InterlockedIncrement(&g_texCreates);
    if (g_profArmed && td && g_texLogged < 40) { ++g_texLogged; LogWrite("  CreateTexture2D %ux%u fmt=%d bind=%x misc=%x", td->Width, td->Height, (int)td->Format, td->BindFlags, td->MiscFlags); }
    if (td && init && out && td->MipLevels <= 9 &&
        gps_screen::Match(*td, 0, init->pSysMem, init->SysMemPitch)) {
        D3D10_SUBRESOURCE_DATA clean[9]{};
        for (UINT i = 0; i < 9; ++i)
            clean[i] = {gps_screen::clearBlocks, gps_screen::Pitch(td->Width >> i), 0};
        HRESULT hr = o_CreateTexture2D(d, td, clean, out);
        if (SUCCEEDED(hr)) {
            gps_screen::Report(td->Width, "create");
            return hr;
        }
    }
    return o_CreateTexture2D(d, td, init, out);
}
static HRESULT STDMETHODCALLTYPE Hook_CreateRTV(ID3D10Device* d, ID3D10Resource* r, const D3D10_RENDER_TARGET_VIEW_DESC* desc, ID3D10RenderTargetView** out) {
    InterlockedIncrement(&g_rtvCreates);
    if (g_profArmed && g_rtvLogged < 30) {
        ++g_rtvLogged;
        ID3D10Texture2D* tx = nullptr; D3D10_TEXTURE2D_DESC td{};
        if (r && SUCCEEDED(r->QueryInterface(__uuidof(ID3D10Texture2D), (void**)&tx))) { tx->GetDesc(&td); tx->Release(); }
        char c1[96] = "", c2[96] = "", c3[96] = "";
        uintptr_t* sp = (uintptr_t*)__builtin_frame_address(0);
        int found = 0; char* outs[3] = { c1, c2, c3 };
        for (int i = 0; i < 256 && found < 3; ++i) { uintptr_t v = sp[i]; if (g_base && v > g_base + 0x1000 && v < g_base + 0xE00000) ModOff(v, outs[found++], 96); }
        LogWrite("  CreateRTV on %ux%u fmt=%d  callers: %s %s %s", td.Width, td.Height, (int)td.Format, c1, c2, c3);
    }
    return o_CreateRTV(d, r, desc, out);
}

// ---- capture-frame draw tracing (eye 0 only): run-length log of render-target switches and draw callers
typedef void (STDMETHODCALLTYPE *DrawIndexed_t)(ID3D10Device*, UINT, UINT, INT);
typedef void (STDMETHODCALLTYPE *Draw_t)(ID3D10Device*, UINT, UINT);
typedef void (STDMETHODCALLTYPE *OMSetRT_t)(ID3D10Device*, UINT, ID3D10RenderTargetView* const*, ID3D10DepthStencilView*);
static DrawIndexed_t o_DrawIndexed = nullptr; static Draw_t o_Draw = nullptr; static OMSetRT_t o_OMSetRT = nullptr;
static bool g_traceDraws = false;
static uint32_t g_runKey = 0, g_runCount = 0, g_runC[3]; static uintptr_t g_curRT = 0; static int g_drawSeq = 0;
static void FlushRun() {
    if (g_runCount) LogWrite("  draws x%-4u rt=%08x  %08x <- %08x <- %08x", g_runCount, (unsigned)g_curRT, g_runC[0], g_runC[1], g_runC[2]);
    g_runCount = 0; g_runKey = 0;
}
static ID3D10Device* g_vtDev = nullptr;
static void* g_seenSrv[256]; static int g_nSeenSrv = 0;
static inline void PwDraw();
static void NoteDraw(void* frame, ID3D10Device* dev) {
    if (!g_traceDraws) return;
    uint32_t c[3] = { 0, 0, 0 }; int found = 0;
    uintptr_t* sp = (uintptr_t*)frame;
    for (int i = 0; i < 300 && found < 3; ++i) { uintptr_t v = sp[i]; if (g_base && v > g_base + 0x1000 && v < g_base + 0xE00000) c[found++] = (uint32_t)(v - g_base + 0x10000000); }
    uint32_t key = c[0] * 31 + c[1] * 7 + c[2] + (uint32_t)g_curRT;
    if (key != g_runKey) { FlushRun(); g_runKey = key; memcpy(g_runC, c, sizeof c); }
    ++g_runCount; ++g_drawSeq;
    // Water capture: every texture a pixel shader samples is logged the first time it is seen this frame, so render-to-
    // texture results (reflection maps etc.) can be matched with the render targets saved by the capture.
    if (dev) {
        ID3D10ShaderResourceView* srv[16] = {}; dev->PSGetShaderResources(0, 16, srv);
        for (int k = 0; k < 16; ++k) if (srv[k]) {
            ID3D10Resource* r = nullptr; srv[k]->GetResource(&r);
            bool seen = false; for (int i = 0; i < g_nSeenSrv; ++i) if (g_seenSrv[i] == (void*)r) { seen = true; break; }
            if (!seen && r && g_nSeenSrv < 256) {
                g_seenSrv[g_nSeenSrv++] = r;
                ID3D10Texture2D* t = nullptr; char d[64] = "not 2D";
                if (SUCCEEDED(r->QueryInterface(__uuidof(ID3D10Texture2D), (void**)&t))) { D3D10_TEXTURE2D_DESC td; t->GetDesc(&td); snprintf(d, sizeof d, "%ux%u fmt=%d mips=%u bind=%x", td.Width, td.Height, (int)td.Format, td.MipLevels, td.BindFlags); t->Release(); }
                FlushRun();
                LogWrite("   PS t%d = tex %p %s  (draw %d, rt %08x, %08x <- %08x <- %08x)", k, (void*)r, d, g_drawSeq, (unsigned)g_curRT, c[0], c[1], c[2]);
            }
            if (r) r->Release(); srv[k]->Release();
        }
    }
}
namespace cbcap { void OnDraw(uint32_t kind, uint32_t a, uint32_t b, uint32_t c, uint32_t e, uint32_t f, void* rtv, int eye); }
#include "tree_horizon_shader.h"
#include "tree_fog_test.inl"
static volatile LONG g_drawSkipFlag = 0;
#include "tree_frame_capture.inl"


static bool g_uiShift=false;
static thread_local bool g_replayingNativeDraw=false;
static void STDMETHODCALLTYPE ReplayNativeDraw(ID3D10Device* device,UINT indices,UINT start,INT base) {
    g_replayingNativeDraw=true;
    device->DrawIndexed(indices,start,base);
    g_replayingNativeDraw=false;
}
static bool TryIndexedReplacement(ID3D10Device* device,UINT indices,UINT start,INT base) {
    using namespace fc2vr::prone;
    if(indices==martySkinIndices && g_inEye && !g_uiShift && fc2vr::prone::Active()) {
        // Only the local player's compressed-depth pass. Buffer offsets can
        // vary with batching, so keep both native offsets on replay.
        UINT n=1;
        D3D10_VIEWPORT vp{};
        device->RSGetViewports(&n,&vp);
        D3D10_PRIMITIVE_TOPOLOGY topology{};
        device->IAGetPrimitiveTopology(&topology);
        if(n==1 && vp.Width==UINT(g_eyeSize[0]) && vp.Height==UINT(g_eyeSize[1]) &&
           vp.MaxDepth>0.f && vp.MaxDepth<.999f && topology==D3D10_PRIMITIVE_TOPOLOGY_TRIANGLELIST) {
            DrawWithoutNeck(start,base,[&](UINT count,UINT first,INT vertex) {
                ReplayNativeDraw(device,count,first,vertex);
            });
            static LONG reported=0;
            const LONG bit=g_renderEye==0?1:2;
            if(!(InterlockedOr(&reported,bit)&bit))
                LOG("comfort: prone neck panel skipped eye=%d start=%u base=%d",int(g_renderEye),start,base);
            return true;
        }
    }
    if((indices==96 || indices==120) && g_inEye && !g_uiShift && !controls::MenuControls()
        && fc2vr::prone::StowedMap(fc2vr::prone::Active(),controls::MapPresentation(),
            controls::MapControls(),controls::VehicleMode()!=0) && map_alt::StowedPaper(device,g_frame,indices)){
        static bool noted=false;
        if(!noted){DLOG("prone stowed map paper suppressed");noted=true;}
        return true;
    }
    return (indices==96 || indices==120) && g_inEye && !g_uiShift &&
        (controls::MapOpen() || controls::MapControls()) &&
        map_alt::PaperDraw(device,g_renderEye,g_frame,indices,start,base,ReplayNativeDraw);
}
static void STDMETHODCALLTYPE Hook_DrawIndexed(ID3D10Device* d, UINT n, UINT s0, INT b) {
    if(g_replayingNativeDraw){o_DrawIndexed(d,n,s0,b);return;}
    if(FreecamHideNearDraw() || TryIndexedReplacement(d,n,s0,b))return;
    FC2VR_TREE_FOG_DRAW(d); FC2VR_TREE_FRAME_DRAW(d, "indexed", n, 1); cbcap::OnDraw(0x101, n, s0, (uint32_t)b, 0, 0, g_capRTV0, g_inEye ? g_capEye : 3); o_DrawIndexed(d, n, s0, b); }
static void STDMETHODCALLTYPE Hook_Draw(ID3D10Device* d, UINT n, UINT s0) { if(FreecamHideNearDraw())return; FC2VR_TREE_FOG_DRAW(d); FC2VR_TREE_FRAME_DRAW(d, "draw", n, 1); cbcap::OnDraw(0x102, n, s0, 0, 0, 0, g_capRTV0, g_inEye ? g_capEye : 3); o_Draw(d, n, s0); }
typedef void (STDMETHODCALLTYPE *DrawIdxInst_t)(ID3D10Device*, UINT, UINT, UINT, INT, UINT);
typedef void (STDMETHODCALLTYPE *DrawInst_t)(ID3D10Device*, UINT, UINT, UINT, UINT);
static DrawIdxInst_t o_DrawIdxInst = nullptr; static DrawInst_t o_DrawInst = nullptr;
static void STDMETHODCALLTYPE Hook_DrawIdxInst(ID3D10Device* d, UINT a, UINT b, UINT c, INT e, UINT f) { if(FreecamHideNearDraw())return; FC2VR_TREE_FOG_DRAW(d); FC2VR_TREE_FRAME_DRAW(d, "indexed-instanced", a, b); cbcap::OnDraw(0x103, a, b, c, (uint32_t)e, f, g_capRTV0, g_inEye ? g_capEye : 3); o_DrawIdxInst(d, a, b, c, e, f); }
static void STDMETHODCALLTYPE Hook_DrawInst(ID3D10Device* d, UINT a, UINT b, UINT c, UINT e) { if(FreecamHideNearDraw())return; FC2VR_TREE_FOG_DRAW(d); FC2VR_TREE_FRAME_DRAW(d, "instanced", a, b); o_DrawInst(d, a, b, c, e); }
// Inline hooks on the runtime implementations (catch every caller, cached pointers included).
static DrawIndexed_t t_DrawIndexed = nullptr; static Draw_t t_Draw = nullptr; static DrawIdxInst_t t_DrawIdxInst = nullptr; static DrawInst_t t_DrawInst = nullptr; static OMSetRT_t t_OMSetRT = nullptr;
namespace cbcap { void OnDraw(uint32_t kind, uint32_t a, uint32_t b, uint32_t c, uint32_t e, uint32_t f, void* rtv, int eye); }
static void STDMETHODCALLTYPE I_DrawIndexed(ID3D10Device* d, UINT n, UINT s0, INT b) {
    if(g_replayingNativeDraw){t_DrawIndexed(d,n,s0,b);return;}
    if(FreecamHideNearDraw() || TryIndexedReplacement(d,n,s0,b))return;
    FC2VR_TREE_FOG_DRAW(d); FC2VR_TREE_FRAME_DRAW(d, "indexed", n, 1); PwDraw(); NoteDraw(__builtin_frame_address(0), d); cbcap::OnDraw(1, n, s0, (uint32_t)b, 0, 0, g_capRTV0, g_inEye ? g_capEye : 3); t_DrawIndexed(d, n, s0, b); }
static void STDMETHODCALLTYPE I_Draw(ID3D10Device* d, UINT n, UINT s0) { if(FreecamHideNearDraw())return; FC2VR_TREE_FOG_DRAW(d); FC2VR_TREE_FRAME_DRAW(d, "draw", n, 1); PwDraw(); NoteDraw(__builtin_frame_address(0), d); cbcap::OnDraw(2, n, s0, 0, 0, 0, g_capRTV0, g_inEye ? g_capEye : 3); t_Draw(d, n, s0); }
static void STDMETHODCALLTYPE I_DrawIdxInst(ID3D10Device* d, UINT a, UINT b, UINT c, INT e, UINT f) { if(FreecamHideNearDraw())return; FC2VR_TREE_FOG_DRAW(d); FC2VR_TREE_FRAME_DRAW(d, "indexed-instanced", a, b); PwDraw(); NoteDraw(__builtin_frame_address(0), d); cbcap::OnDraw(3, a, b, c, (uint32_t)e, f, g_capRTV0, g_inEye ? g_capEye : 3); t_DrawIdxInst(d, a, b, c, e, f); }
static void STDMETHODCALLTYPE I_DrawInst(ID3D10Device* d, UINT a, UINT b, UINT c, UINT e) { if(FreecamHideNearDraw())return; FC2VR_TREE_FOG_DRAW(d); FC2VR_TREE_FRAME_DRAW(d, "instanced", a, b); PwDraw(); NoteDraw(__builtin_frame_address(0), d); cbcap::OnDraw(4, a, b, c, e, 0, g_capRTV0, g_inEye ? g_capEye : 3); t_DrawInst(d, a, b, c, e); }
// ---- per-eye UI viewport (UiMode 1)
typedef void (STDMETHODCALLTYPE *RSSetVP_t)(ID3D10Device*, UINT, const D3D10_VIEWPORT*);
static RSSetVP_t o_RSSetVP = nullptr, t_RSSetVP = nullptr;
static bool g_uiOnEye = false, g_uiVpShifted = false;
// UiMode 2: the UI is drawn (eye 0 only) into a transparent eye-sized texture shown as a head-locked quad layer.
static ID3D10RenderTargetView* g_uiLayerRTV = nullptr;
static ID3D10RenderTargetView* g_promptRTV = nullptr;
static ID3D10RenderTargetView* g_uiSavedEyeRTV = nullptr; static ID3D10DepthStencilView* g_uiSavedEyeDSV = nullptr;
static void* g_scopeBBres = nullptr;   // scope view: screen-sized targets are treated as the eye target so the UI goes to the HUD layer
static UINT g_scrW = 0, g_scrH = 0;          // backbuffer size the screen-quad swapchain was made for
static bool ScopeUiTarget(ID3D10Resource* r) {   // during the scope view: any screen-sized render target
    if (!g_scopeBBres || !r) return false;
    if ((void*)r == g_scopeBBres) return true;
    ID3D10Texture2D* t = nullptr; bool ok = false;
    if (SUCCEEDED(r->QueryInterface(__uuidof(ID3D10Texture2D), (void**)&t))) { D3D10_TEXTURE2D_DESC d; t->GetDesc(&d); ok = d.Width == g_scrW && d.Height == g_scrH; t->Release(); }
    return ok;
}
static bool g_uiRedirect = false, g_uiLayerFresh = false; static int g_uiCurEye = -1, g_uiDrawOrd = 0;
static int g_uiPrimary = 0;   // the eye whose pass draws the UI layer this frame (0; under AFW whichever eye is rendered)
static ID3D10RenderTargetView* g_uiRetRTV = nullptr; static ID3D10RenderTargetView* g_uiBoundLayer = nullptr; static bool g_uiRetFresh = false;
// Additive UI draws (dest blend ONE) would write opaque alpha into the layer; they get a copy of their blend state
// without alpha writes.
struct BlendFix { ID3D10BlendState* orig; ID3D10BlendState* fixed; };
static BlendFix g_blendFix[32]; static int g_nBlendFix = 0; static ID3D10BlendState* g_blendSetFixed = nullptr; static ID3D10BlendState* g_blendSetOrig = nullptr;
static bool g_uiShiftRT = false;          // the UI's render target is bound (scope 0)
static uintptr_t g_uiShiftRTV = 0;
static float g_uiCx = 0.5f, g_uiCy = 0.5f; // UI centre in the eye image, normalised (0..1, y down)
static D3D10_VIEWPORT g_uiVpOrig{}; static bool g_uiVpValid = false;
static V3 g_uiAim{}; static bool g_uiAimValid = false;   // aim point in game space for this frame
static D3D10_VIEWPORT UiXform(const D3D10_VIEWPORT& v) {
    D3D10_VIEWPORT o = v;
    float s = g_cfg.uiScale;
    float w = v.Width * s, h = v.Height * s;
    float cx = v.TopLeftX + g_uiCx * v.Width, cy = v.TopLeftY + g_uiCy * v.Height;
    o.TopLeftX = (INT)lroundf(cx - 0.5f * w); o.TopLeftY = (INT)lroundf(cy - 0.5f * h);
    o.Width = (UINT)lroundf(w); o.Height = (UINT)lroundf(h);
    return o;
}
static inline bool FreecamHideNearDraw() { return g_freecamNearPass && g_inEye && !g_uiShift; }
static inline bool UiShiftNow() { return g_uiShift && (g_cfg.uiScope == 1 || g_uiShiftRT); }
static void ScanDrawSlots();
namespace cbcap { void NoteVP(const D3D10_VIEWPORT* vp, UINT n); void NoteRT(ID3D10RenderTargetView* rtv); }
static void STDMETHODCALLTYPE I_RSSetVP(ID3D10Device* d, UINT n, const D3D10_VIEWPORT* vp) {
#if defined(FC2VR_TREE_FRAME_CAPTURE)
    if (tree_frame_capture::diagnosticDraw) { t_RSSetVP(d, n, vp); return; }
#endif
    ScanDrawSlots();
    g_freecamNearPass=g_inEye && (freecam::Active() || g_physicalScopePass) && n==1 && vp && vp->Width==UINT(g_eyeSize[0])
        && vp->Height==UINT(g_eyeSize[1]) && vp->MaxDepth>0.f && vp->MaxDepth<.999f;
    // the near pass (arms, weapon) draws into a compressed depth range: its viewport's MaxDepth is where it ends (DLSS mask)
    if (g_inEye && n && vp && vp[0].MaxDepth < 0.999f && vp[0].MaxDepth > 0.0f && (int)vp[0].Width == g_eyeSize[0]) {
        if (vp[0].MaxDepth != g_nearMaxDepth) { static int logged = 0; if (logged++ < 4) LOG("eye viewport with depth range %.5f..%.5f (near pass)", vp[0].MinDepth, vp[0].MaxDepth); }
        g_nearMaxDepth = vp[0].MaxDepth;
    }
    cbcap::NoteVP(vp, n);
    if (g_traceDraws && n && vp) LogWrite(" RSSetViewports %d,%d %ux%u%s", vp[0].TopLeftX, vp[0].TopLeftY, vp[0].Width, vp[0].Height, g_uiShift ? " [UI]" : "");
    if (g_uiShift && n >= 1 && vp) {
        g_uiVpOrig = vp[0]; g_uiVpValid = true;
        if (g_cfg.uiScope == 3) { g_uiVpShifted = false; t_RSSetVP(d, n, vp); return; }
        if (UiShiftNow()) { D3D10_VIEWPORT t[16]; UINT k = n > 16 ? 16 : n; for (UINT i = 0; i < k; ++i) t[i] = UiXform(vp[i]); t_RSSetVP(d, k, t); return; }
    }
    t_RSSetVP(d, n, vp);
}
static void TraceMark(const char* m) { if (g_traceDraws) { FlushRun(); LogWrite(" ---- %s (draws so far %d)", m, g_drawSeq); } }
static void STDMETHODCALLTYPE Hook_OMSetRT(ID3D10Device* d, UINT n, ID3D10RenderTargetView* const* rtv, ID3D10DepthStencilView* dsv) { o_OMSetRT(d, n, rtv, dsv); }
static ID3D10Texture2D* g_capRTs[64]; static int g_nCapRTs = 0; static bool g_capCollect = false;
// DLSS: which depth buffers (and eye-size colour targets) the eye render really binds, with how often
struct BindCount { ID3D10Texture2D* t; int n; bool depth; };
static BindCount g_eyeBinds[24]; static int g_nEyeBinds = 0; static bool g_eyeBindsOn = false;
static void NoteEyeBind(ID3D10View* v, bool depth) {
    if (!v) return;
    ID3D10Resource* r = nullptr; v->GetResource(&r); if (!r) return;
    ID3D10Texture2D* t = nullptr; if (FAILED(r->QueryInterface(__uuidof(ID3D10Texture2D), (void**)&t)) || !t) { r->Release(); return; }
    r->Release();
    D3D10_TEXTURE2D_DESC td; t->GetDesc(&td);
    if ((int)td.Width == g_eyeSize[0] && (int)td.Height == g_eyeSize[1]) {
        for (int i = 0; i < g_nEyeBinds; ++i) if (g_eyeBinds[i].t == t) { ++g_eyeBinds[i].n; t->Release(); return; }
        if (g_nEyeBinds < 24) { g_eyeBinds[g_nEyeBinds++] = { t, 1, depth }; return; }   // keeps the reference
    }
    t->Release();
}
static void STDMETHODCALLTYPE I_OMSetRT(ID3D10Device* d, UINT n, ID3D10RenderTargetView* const* rtv, ID3D10DepthStencilView* dsv) {
#if defined(FC2VR_TREE_FRAME_CAPTURE)
    if (tree_frame_capture::diagnosticDraw) { t_OMSetRT(d, n, rtv, dsv); return; }
#endif
    g_capRTV0 = (rtv && n) ? (void*)rtv[0] : nullptr;
    cbcap::NoteRT((rtv && n) ? rtv[0] : nullptr);
    ScanDrawSlots();
    if (g_eyeBindsOn && g_inEye) { NoteEyeBind(dsv, true); if (rtv) for (UINT k = 0; k < n && k < 8; ++k) NoteEyeBind(rtv[k], false); }
    if (g_capCollect && rtv) for (UINT k = 0; k < n && k < 8; ++k) if (rtv[k] && g_nCapRTs < 64) {
        ID3D10Resource* r = nullptr; rtv[k]->GetResource(&r); ID3D10Texture2D* t = nullptr;
        if (r && SUCCEEDED(r->QueryInterface(__uuidof(ID3D10Texture2D), (void**)&t))) {
            bool have = false; for (int i = 0; i < g_nCapRTs; ++i) if (g_capRTs[i] == t) have = true;
            D3D10_TEXTURE2D_DESC td; t->GetDesc(&td);
            if (!have && td.SampleDesc.Count == 1) g_capRTs[g_nCapRTs++] = t; else t->Release();
        }
        if (r) r->Release();
    }
    if (g_traceDraws) {
        uintptr_t rt = (n && rtv && rtv[0]) ? (uintptr_t)rtv[0] : 0;
        if (rt != g_curRT) { FlushRun(); g_curRT = rt;
            char desc[64] = "";
            if (rt) { ID3D10Resource* r = nullptr; rtv[0]->GetResource(&r); ID3D10Texture2D* t = nullptr;
                if (r && SUCCEEDED(r->QueryInterface(__uuidof(ID3D10Texture2D), (void**)&t))) { D3D10_TEXTURE2D_DESC td; t->GetDesc(&td); snprintf(desc, 64, "tex %p %ux%u fmt=%d%s", (void*)r, td.Width, td.Height, (int)td.Format, t == g_eyeTex ? " [EYE]" : ""); t->Release(); }
                if (r) r->Release(); }
            LogWrite(" OMSetRenderTargets rt=%08x %s", (unsigned)rt, desc); }
    }
    if (g_uiShift && g_cfg.uiMode == 2) {
        bool on = false;
        if (n && rtv && rtv[0]) { ID3D10Resource* r = nullptr; rtv[0]->GetResource(&r); on = r && ((void*)r == (void*)g_eyeTex || ScopeUiTarget(r)); if (r) r->Release(); }
        g_uiOnEye = on; g_uiRedirect = false;
    } else if (g_uiShift && g_cfg.uiScope == 3) {
        bool on = false;
        if (n && rtv && rtv[0]) { ID3D10Resource* r = nullptr; rtv[0]->GetResource(&r); on = r && (void*)r == (void*)g_eyeTex; if (r) r->Release(); }
        g_uiOnEye = on;
        if (!on && g_uiVpShifted && g_uiVpValid) { t_OMSetRT(d, n, rtv, dsv); t_RSSetVP(d, 1, &g_uiVpOrig); g_uiVpShifted = false; return; }
    } else if (g_uiShift && g_cfg.uiScope != 1) {
        bool on;
        if (g_cfg.uiScope == 0) on = (n && rtv && (uintptr_t)rtv[0] == g_uiShiftRTV);
        else { on = false; if (n && rtv && rtv[0]) { ID3D10Resource* r = nullptr; rtv[0]->GetResource(&r); on = r && (void*)r == (void*)g_eyeTex; if (r) r->Release(); } }
        if (on != g_uiShiftRT) {
            g_uiShiftRT = on;
            t_OMSetRT(d, n, rtv, dsv);
            if (g_uiVpValid && t_RSSetVP) { D3D10_VIEWPORT v = on ? UiXform(g_uiVpOrig) : g_uiVpOrig; t_RSSetVP(d, 1, &v); }
            if (g_traceDraws) LogWrite(" UI shift %s", on ? "on" : "off");
            return;
        }
    }
    t_OMSetRT(d, n, rtv, dsv);
}
static void HookDrawTable(void** vt, const char* who) {
    DWORD o2; VirtualProtect(&vt[8], 17 * 4, PAGE_EXECUTE_READWRITE, &o2);
    if (vt[8] != (void*)&Hook_DrawIndexed) { o_DrawIndexed = (DrawIndexed_t)vt[8]; vt[8] = (void*)&Hook_DrawIndexed; }
    if (vt[9] != (void*)&Hook_Draw) { o_Draw = (Draw_t)vt[9]; vt[9] = (void*)&Hook_Draw; }
    if (vt[14] != (void*)&Hook_DrawIdxInst) { o_DrawIdxInst = (DrawIdxInst_t)vt[14]; vt[14] = (void*)&Hook_DrawIdxInst; }
    if (vt[15] != (void*)&Hook_DrawInst) { o_DrawInst = (DrawInst_t)vt[15]; vt[15] = (void*)&Hook_DrawInst; }
    if (vt[24] != (void*)&Hook_OMSetRT) { o_OMSetRT = (OMSetRT_t)vt[24]; vt[24] = (void*)&Hook_OMSetRT; }
    VirtualProtect(&vt[8], 17 * 4, o2, &o2);
    LOG("draw hooks on %s vtable %p", who, (void*)vt);
}
// The engine caches D3D10 method pointers (draws bypass the device vtable). Find copies of the original method
// addresses in Dunia's data section and in the driver object, and point them at our hooks.
static void PatchCachedPointers(uint8_t* drv) {
    struct { void* orig; void* hook; const char* name; } t[] = {
        { (void*)o_DrawIndexed, (void*)&Hook_DrawIndexed, "DrawIndexed" }, { (void*)o_Draw, (void*)&Hook_Draw, "Draw" },
        { (void*)o_DrawIdxInst, (void*)&Hook_DrawIdxInst, "DrawIndexedInstanced" }, { (void*)o_DrawInst, (void*)&Hook_DrawInst, "DrawInstanced" },
        { (void*)o_OMSetRT, (void*)&Hook_OMSetRT, "OMSetRenderTargets" } };
    auto scan = [&](uint8_t* base, size_t size, const char* region) {
        MEMORY_BASIC_INFORMATION m;
        for (uint8_t* p = base; p < base + size; ) {
            if (!VirtualQuery(p, &m, sizeof m)) break;
            uint8_t* end = (uint8_t*)m.BaseAddress + m.RegionSize; if (end > base + size) end = base + size;
            bool rw = m.State == MEM_COMMIT && (m.Protect & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE));
            if (rw) for (uint32_t* q = (uint32_t*)(((uintptr_t)p + 3) & ~3); (uint8_t*)(q + 1) <= end; ++q)
                for (auto& e : t) if (e.orig && *q == (uint32_t)(uintptr_t)e.orig) { LOG("cached %s pointer at %p (%s) -> hooked", e.name, (void*)q, region); *q = (uint32_t)(uintptr_t)e.hook; }
            p = end;
        }
    };
    // whole process: every committed private read-write region (the engine keeps its D3D method cache on the heap)
    MEMORY_BASIC_INFORMATION m; uint8_t* p = (uint8_t*)0x10000;
    int regions = 0;
    while ((uintptr_t)p < 0x7FFE0000 && VirtualQuery(p, &m, sizeof m)) {
        if (m.State == MEM_COMMIT && m.Type == MEM_PRIVATE && (m.Protect & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE)) && !(m.Protect & PAGE_GUARD)) {
            char tag[48]; snprintf(tag, sizeof tag, "region %p", m.BaseAddress);
            scan((uint8_t*)m.BaseAddress, m.RegionSize, tag); ++regions;
        }
        p = (uint8_t*)m.BaseAddress + m.RegionSize;
    }
    LOG("cached-pointer scan: %d regions", regions);
}
// ---- dynamic draw-variant hooks. The D3D10-on-11 runtime rewrites the draw slots of the device's per-instance
// vtable as pipeline state changes, so every variant that appears there gets its own inline thunk.
static int g_drawPolicy(uintptr_t* sp, int slot);
static bool DrawCleanupPending();
namespace cbcap { bool CaptureActive(); }
#include "draw_dispatch.inl"
static int __cdecl MapDispatch(uintptr_t* sp,int slot) {
    if(g_replayingNativeDraw){g_drawSkipFlag=0;return 0;}
    if(OnDrawThunk(sp,slot))return 1;
    if(slot==14 && sp[2]==6 && g_inEye && !g_uiShift && controls::MapPresentation()) {
        static unsigned seen[2]{};
        const unsigned n=sp[3];
        if(n>1 && n<32 && unsigned(g_renderEye)<2 && !(seen[g_renderEye]&(1u<<n))) {
            seen[g_renderEye]|=1u<<n;
            LOG("map markers: quad batch eye=%d instances=%u start=%u first=%u",g_renderEye,n,unsigned(sp[4]),unsigned(sp[6]));
        }
    }
    if(slot==8 && TryIndexedReplacement(reinterpret_cast<ID3D10Device*>(sp[1]),UINT(sp[2]),UINT(sp[3]),INT(sp[4]))) {
        g_drawSkipFlag=1;
        return 1;
    }
    return 0;
}
static void __cdecl IndexedMotionThunk(uintptr_t* sp, int slot) {
    if (MapDispatch(sp, slot) || !dlss_skin::InEye() || g_uiShift) return;
    // The verified native call uses the D3D10-on-11 driver's current indexed-draw variant.
    static const uint8_t call[]{0x8b,0x42,0x20,0x51,0xff,0xd0,0x5f,0x5e,0x5b};
    static const uintptr_t opaqueIndexed = []{
        if(!gameaddr::Verified()) return uintptr_t(0);
        const uintptr_t site=g_base+(gameaddr::Detect()==gameaddr::GOG?0x412986:0x4207c6);
        return memcmp(reinterpret_cast<const void*>(site),call,sizeof call)==0 ? site+6 : uintptr_t(0);
    }();
    if (sp[0] == opaqueIndexed &&
        dlss_skin::WriteDraw(reinterpret_cast<ID3D10Device*>(sp[1]), UINT(sp[2]), UINT(sp[3]), INT(sp[4])))
        g_drawSkipFlag = 1;  // the draw already executed with its motion output
}
struct DrawVariant { uintptr_t fn; int slot; };
static DrawVariant g_variants[64]; static int g_nVariants = 0;
static uintptr_t g_badVariants[32]; static int g_nBad = 0;
template<bool Motion>
static void __cdecl FreecamDispatch(uintptr_t* sp,int slot) {
    if(FreecamHideNearDraw()) {
        OnDrawThunk(sp,slot); // finish pending UI cleanup before skipping the near draw
        g_drawSkipFlag=1;
    } else if constexpr(Motion) IndexedMotionThunk(sp,slot);
    else MapDispatch(sp,slot);
}
#if defined(FC2VR_TREE_FRAME_CAPTURE)
using DrawVariantDispatch = void (__cdecl*)(uintptr_t*, int);

// D3D10-on-11 can replace its per-instance draw vtable slots. When that native
// path is used, capture around its trampoline rather than the initial methods.
static void __cdecl CaptureDrawVariant(uintptr_t* args, int slot, uintptr_t original, DrawVariantDispatch dispatch) {
    if (tree_frame_capture::diagnosticDraw) { g_drawSkipFlag = 0; return; }
    if (!tree_frame_capture::active.load(std::memory_order_relaxed)) {
        dispatch(args, slot);
        return;
    }
    auto* device = reinterpret_cast<ID3D10Device*>(args[1]);
    const char* kind = slot == 8 ? "variant-indexed" : slot == 9 ? "variant-draw" :
                       slot == 14 ? "variant-indexed-instanced" : "variant-instanced";
    tree_frame_capture::Draw capture(device, kind, UINT(args[2]), slot >= 14 ? UINT(args[3]) : 1);
    dispatch(args, slot);
    if (g_drawSkipFlag) return;
    capture.Probe([&] {
        switch (slot) {
        case 8: device->DrawIndexed(UINT(args[2]), UINT(args[3]), INT(args[4])); break;
        case 9: device->Draw(UINT(args[2]), UINT(args[3])); break;
        case 14: device->DrawIndexedInstanced(UINT(args[2]), UINT(args[3]), UINT(args[4]), INT(args[5]), UINT(args[6])); break;
        case 15: device->DrawInstanced(UINT(args[2]), UINT(args[3]), UINT(args[4]), UINT(args[5])); break;
        }
    });
    switch (slot) {
    case 8:
        reinterpret_cast<DrawIndexed_t>(original)(device, UINT(args[2]), UINT(args[3]), INT(args[4]));
        break;
    case 9:
        reinterpret_cast<Draw_t>(original)(device, UINT(args[2]), UINT(args[3]));
        break;
    case 14:
        reinterpret_cast<DrawIdxInst_t>(original)(device, UINT(args[2]), UINT(args[3]),
            UINT(args[4]), INT(args[5]), UINT(args[6]));
        break;
    case 15:
        reinterpret_cast<DrawInst_t>(original)(device, UINT(args[2]), UINT(args[3]), UINT(args[4]), UINT(args[5]));
        break;
    }
    g_drawSkipFlag = 1;
}
#endif
static void HookDrawVariant(uintptr_t fn, int slot) {
    for (int i = 0; i < g_nVariants; ++i) if (g_variants[i].fn == fn) return;
    for (int i = 0; i < g_nBad; ++i) if (g_badVariants[i] == fn) return;
    static const uint8_t hot[5] = { 0x8B, 0xFF, 0x55, 0x8B, 0xEC };
    const uint8_t* b = (const uint8_t*)fn;
    char where[96]; ModOff(fn, where, sizeof where);
    if (g_nVariants >= 64 || memcmp(b, hot, 5) != 0) {
        if (g_nBad < 32) g_badVariants[g_nBad++] = fn;
        LOG("draw variant slot %d at %s: prologue %02x %02x %02x %02x %02x %02x, not hooked", slot, where, b[0], b[1], b[2], b[3], b[4], b[5]);
        return;
    }
    int argBytes = slot == 8 ? 16 : slot == 9 ? 12 : slot == 14 ? 24 : 20;
    uint8_t* tr = (uint8_t*)MakeTrampoline(fn, hot, 5);
    if(!tr) return;
    uint8_t* t = (uint8_t*)VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if(!t) { VirtualFree(tr,0,MEM_RELEASE);return; }
    size_t k = 0;
    t[k++] = 0x60;                                   // pushad
    t[k++] = 0x9C;                                   // pushfd
    const bool motion = slot == 8 && dlss_skin::Enabled();
    auto dispatch = motion ? uintptr_t(&IndexedMotionThunk) : uintptr_t(&MapDispatch);
    if(freecam::Enabled())
        dispatch = motion ? uintptr_t(&FreecamDispatch<true>) : uintptr_t(&FreecamDispatch<false>);
#if defined(FC2VR_TREE_FRAME_CAPTURE)
    // Push the normal handler and trampoline after the 36 bytes of saved registers.
    t[k++] = 0x68; *(uint32_t*)(t + k) = uint32_t(dispatch); k += 4;
    t[k++] = 0x68; *(uint32_t*)(t + k) = uintptr_t(tr); k += 4;
    dispatch = uintptr_t(&CaptureDrawVariant);
    constexpr uint8_t stackOffset = 48, stackCleanup = 16;
#else
    constexpr uint8_t stackOffset = 40, stackCleanup = 8;
#endif
    t[k++] = 0x6A; t[k++] = (uint8_t)slot;           // push slot
    t[k++] = 0x8D; t[k++] = 0x44; t[k++] = 0x24; t[k++] = stackOffset;
    t[k++] = 0x50;                                   // push original stack pointer
    t[k++] = 0xE8; *(int32_t*)(t + k) = (int32_t)(dispatch - ((uintptr_t)t + k + 4)); k += 4;
    t[k++] = 0x83; t[k++] = 0xC4; t[k++] = stackCleanup;
    t[k++] = 0x9D;                                   // popfd
    t[k++] = 0x61;                                   // popad
    t[k++] = 0x83; t[k++] = 0x3D; *(uint32_t*)(t + k) = (uint32_t)(uintptr_t)&g_drawSkipFlag; k += 4; t[k++] = 0x00;   // cmp dword [flag],0
    t[k++] = 0x74; t[k++] = 0x03;                    // je +3
    t[k++] = 0xC2; *(uint16_t*)(t + k) = (uint16_t)argBytes; k += 2;   // ret argBytes
    t[k++] = 0xE9; *(int32_t*)(t + k) = (int32_t)((uintptr_t)tr - ((uintptr_t)t + k + 4)); k += 4;
    FlushInstructionCache(GetCurrentProcess(), t, 64);
    DWORD old; VirtualProtect((void*)fn, 5, PAGE_EXECUTE_READWRITE, &old);
    uint8_t j[5]; j[0] = 0xE9; *(int32_t*)(j + 1) = (int32_t)((uintptr_t)t - (fn + 5));
    memcpy((void*)fn, j, 5);
    VirtualProtect((void*)fn, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)fn, 5);
    g_variants[g_nVariants++] = { fn, slot };
    LOG("draw variant slot %d at %s hooked (%d total)", slot, where, g_nVariants);
}
static void ScanDrawSlots() {
    if (!g_vtDev) return;
    void** vt = *(void***)g_vtDev;
    static const int slots[4] = { 8, 9, 14, 15 };
    for (int s2 : slots) {
        uintptr_t f = (uintptr_t)vt[s2];
        if (f == (uintptr_t)&Hook_DrawIndexed || f == (uintptr_t)&Hook_Draw || f == (uintptr_t)&Hook_DrawIdxInst || f == (uintptr_t)&Hook_DrawInst) continue;
        HookDrawVariant(f, s2);
    }
}
// UiScope 3: inside the UI tail, while the eye target is bound, every draw except the engine's full-screen
// composite (called from 0x10379C36) is UI and gets the per-eye UI viewport.
// Capture-only probe: after each UI draw, the bounding box of the layer pixels it changed.
static ID3D10Texture2D* g_probeSt = nullptr; static uint32_t* g_probePrev = nullptr; static int g_probeW = 0, g_probeH = 0;
static void UiProbe(int prevOrd) {
    ID3D10Texture2D* hud = xr::HudTexture(); if (!hud) return;
    D3D10_TEXTURE2D_DESC d; hud->GetDesc(&d);
    if (!g_probeSt) { D3D10_TEXTURE2D_DESC sd = d; sd.Usage = D3D10_USAGE_STAGING; sd.BindFlags = 0; sd.CPUAccessFlags = D3D10_CPU_ACCESS_READ; sd.MiscFlags = 0; sd.MipLevels = 1;
        if (FAILED(g_vtDev->CreateTexture2D(&sd, nullptr, &g_probeSt))) { g_probeSt = nullptr; return; }
        g_probeW = d.Width / 4; g_probeH = d.Height / 4; g_probePrev = (uint32_t*)calloc((size_t)g_probeW * g_probeH, 4); }
    g_vtDev->CopyResource(g_probeSt, hud);
    D3D10_MAPPED_TEXTURE2D m;
    if (FAILED(g_probeSt->Map(0, D3D10_MAP_READ, 0, &m))) return;
    int x0 = 1 << 30, y0 = 1 << 30, x1 = -1, y1 = -1; long n = 0;
    for (int y = 0; y < g_probeH; ++y) { const uint32_t* r = (const uint32_t*)((const uint8_t*)m.pData + (size_t)y * 4 * m.RowPitch);
        for (int x = 0; x < g_probeW; ++x) { uint32_t v = r[x * 4]; uint32_t& pv = g_probePrev[(size_t)y * g_probeW + x];
            if (v != pv) { if (prevOrd >= 0) { ++n; if (x < x0) x0 = x; if (x > x1) x1 = x; if (y < y0) y0 = y; if (y > y1) y1 = y; } pv = v; } } }
    g_probeSt->Unmap(0);
    if (prevOrd >= 0) {
        if (n) LogWrite("  UI draw #%d changed %ld px, bbox x %.3f-%.3f y %.3f-%.3f", prevOrd, n, x0 / (float)g_probeW, (x1 + 1) / (float)g_probeW, y0 / (float)g_probeH, (y1 + 1) / (float)g_probeH);
        else LogWrite("  UI draw #%d changed nothing", prevOrd);
    }
}
// UI census: which UI draws (texture size/format, vertex count) appear and disappear, logged with what happens in the
// game at that moment, to find the draws of the interaction icon and the damage overlay
struct CensusEntry { char key[72]; double last; bool shown; };
static CensusEntry g_census[256]; static int g_nCensus = 0;
static double g_snapAt = 0, g_snapLast = -1e9; static int g_snaps = 0; static bool g_snapGame = false;
static void SnapRequest(double now) { if (g_cfg.hudSnap && g_snapGame && g_snaps < 12 && !g_snapAt && now - g_snapLast > 4000.0) g_snapAt = now + 700.0; }
static double g_loadPicMs = -1e9;   // v229: the loading screen's picture (1280x800 A8 draw) last drawn
static fc2vr::presentation::LoadingPresentation g_loadingPresentation;
static fc2vr::tracking::LoadingReference g_loadingReference;
static void ObserveLoadingReference(bool loading);
static void UiCensus(const char* key) {
    double now = NowMs();
    if (!strncmp(key, "1280x800x65", 11)) g_loadPicMs = now;
    for (int i = 0; i < g_nCensus; ++i) if (!strcmp(g_census[i].key, key)) {
        if (!g_census[i].shown) { g_census[i].shown = true; LOG("UI census: %s appears", key); SnapRequest(now); }
        g_census[i].last = now; return;
    }
    if (g_nCensus < 256) { CensusEntry& e = g_census[g_nCensus++]; snprintf(e.key, sizeof e.key, "%s", key); e.last = now; e.shown = true; LOG("UI census: %s appears (new)", key); SnapRequest(now); }
}
static void UiCensusTick() {
    double now = NowMs();
    for (int i = 0; i < g_nCensus; ++i) if (g_census[i].shown && now - g_census[i].last > 600.0) { g_census[i].shown = false; LOG("UI census: %s gone", g_census[i].key); }
}
// Small UI textures get a content hash (first mip, read back once per texture), so textures of the same size and format
// - the interaction hand print and the shotgun reticle - can be told apart in UiSkipTex ("64x64x77v6#1a2b3c4d").
static volatile bool g_reticleOnUi = false;   // the game would show a weapon reticle now (HUD +0x188)
static uint32_t UiTexHash(ID3D10Texture2D* t, const D3D10_TEXTURE2D_DESC& td) {
    struct C { void* p; uint32_t h; }; static C cache[512]; static int n = 0, next = 0;
    for (int i = 0; i < n; ++i) if (cache[i].p == t) return cache[i].h;
    uint32_t h = 0;
    if (td.Width * td.Height <= 512 * 512 && td.SampleDesc.Count == 1) {
        D3D10_TEXTURE2D_DESC sd = td; sd.MipLevels = 1; sd.ArraySize = 1; sd.Usage = D3D10_USAGE_STAGING; sd.BindFlags = 0; sd.CPUAccessFlags = D3D10_CPU_ACCESS_READ; sd.MiscFlags = 0;
        ID3D10Texture2D* st = nullptr;
        if (SUCCEEDED(g_vtDev->CreateTexture2D(&sd, nullptr, &st)) && st) {
            g_vtDev->CopySubresourceRegion(st, 0, 0, 0, 0, t, 0, nullptr);
            D3D10_MAPPED_TEXTURE2D m{};
            if (SUCCEEDED(st->Map(0, D3D10_MAP_READ, 0, &m)) && m.pData) {
                bool bc = td.Format >= 70 && td.Format <= 84;   // block-compressed: rows of 4x4 blocks
                UINT rows = bc ? (td.Height + 3) / 4 : td.Height;
                h = 2166136261u;
                const uint8_t* p = (const uint8_t*)m.pData;
                for (UINT y = 0; y < rows; ++y) { const uint8_t* row = p + (size_t)y * m.RowPitch; for (UINT x = 0; x < m.RowPitch; x += 4) { h ^= *(const uint32_t*)(row + x); h *= 16777619u; } }
                st->Unmap(0);
            }
            st->Release();
        }
    }
    C& c = n < 512 ? cache[n++] : cache[next++ % 512]; c.p = t; c.h = h;
    return h;
}
// v234: the interaction hand icon, drawn by the game at a fixed HUD spot below the centre, is moved to the centre of the
// view - over the object the view centre is on. Its spot is measured once (layer pixels before / after its first draw),
// then each of its draws gets the viewport shifted by the difference and restored at the next draw.
static bool g_pIconRestore = false, g_pIconHave = false; static int g_pIconMeasure = 0; static D3D10_VIEWPORT g_pIconVp;
static fc2vr::prompt::Pass g_promptPass;
static bool g_promptLastPass=false;
static int g_pIconDx = 0, g_pIconDy = 0; static ID3D10Texture2D* g_pSt[2] = { nullptr, nullptr };
static ID3D10Texture2D* PromptLayerTex() {
    if (!g_uiLayerRTV) return nullptr; ID3D10Resource* r = nullptr; g_uiLayerRTV->GetResource(&r); if (!r) return nullptr;
    ID3D10Texture2D* t = nullptr; r->QueryInterface(__uuidof(ID3D10Texture2D), (void**)&t); r->Release(); return t;   // caller releases
}
static void PromptIconAfter() {
    if (g_pIconRestore) { if (t_RSSetVP) t_RSSetVP(g_vtDev, 1, &g_pIconVp); g_pIconRestore = false; }
    if (g_pIconMeasure != 1) return;
    g_pIconMeasure = 2;
    ID3D10Texture2D* lt = PromptLayerTex(); if (!lt || !g_pSt[0]) { if (lt) lt->Release(); return; }
    if (!g_pSt[1]) { D3D10_TEXTURE2D_DESC d; g_pSt[0]->GetDesc(&d); if (FAILED(g_vtDev->CreateTexture2D(&d, nullptr, &g_pSt[1]))) g_pSt[1] = nullptr; }
    if (g_pSt[1]) g_vtDev->CopyResource(g_pSt[1], lt);
    lt->Release();
    if (!g_pSt[1]) return;
    D3D10_TEXTURE2D_DESC d; g_pSt[0]->GetDesc(&d);
    D3D10_MAPPED_TEXTURE2D m0{}, m1{};
    if (SUCCEEDED(g_pSt[0]->Map(0, D3D10_MAP_READ, 0, &m0)) && SUCCEEDED(g_pSt[1]->Map(0, D3D10_MAP_READ, 0, &m1))) {
        int x0 = 1 << 30, y0 = 1 << 30, x1 = -1, y1 = -1;
        for (UINT y = 0; y < d.Height; y += 2) {
            const uint32_t* a = (const uint32_t*)((const uint8_t*)m0.pData + (size_t)y * m0.RowPitch), *b = (const uint32_t*)((const uint8_t*)m1.pData + (size_t)y * m1.RowPitch);
            for (UINT x = 0; x < d.Width; x += 2) if (a[x] != b[x]) { if ((int)x < x0) x0 = x; if ((int)x > x1) x1 = x; if ((int)y < y0) y0 = y; if ((int)y > y1) y1 = y; }
        }
        g_pSt[1]->Unmap(0); g_pSt[0]->Unmap(0);
        if (x1 >= 0 && x1 - x0 < (int)d.Width / 4 && y1 - y0 < (int)d.Height / 4) {
            float cx = 0.5f * (x0 + x1), cy = 0.5f * (y0 + y1);
            g_pIconDx = (int)lroundf(d.Width * 0.5f - cx); g_pIconDy = (int)lroundf(d.Height * 0.5f - cy); g_pIconHave = true;
            LOG("UI: interaction icon drawn at %d-%d, %d-%d of the %ux%u layer (centre %.3f, %.3f) - moved to the centre (%+d, %+d px)",
                x0, x1, y0, y1, d.Width, d.Height, cx / d.Width, cy / d.Height, g_pIconDx, g_pIconDy);
        } else { LOG("UI: interaction icon not measured (changed %d-%d, %d-%d) - trying again", x0, x1, y0, y1); g_pIconMeasure = 0; }
    } else { g_pIconMeasure = 0; }
    if (g_pIconHave) for (auto& t : g_pSt) if (t) { t->Release(); t = nullptr; }
}
static void PromptIconDraw(bool first) {
    if (g_pIconHave) {
        UINT n = 1; D3D10_VIEWPORT vp; g_vtDev->RSGetViewports(&n, &vp);
        if (n && t_RSSetVP) { g_pIconVp = vp; vp.TopLeftX += g_pIconDx; vp.TopLeftY += g_pIconDy; t_RSSetVP(g_vtDev, 1, &vp); g_pIconRestore = true; }
        return;
    }
    if (g_pIconMeasure != 0 || !first) return;   // only the hand print itself is measured
    ID3D10Texture2D* lt = PromptLayerTex(); if (!lt) return;
    if (!g_pSt[0]) { D3D10_TEXTURE2D_DESC sd; lt->GetDesc(&sd); sd.Usage = D3D10_USAGE_STAGING; sd.BindFlags = 0; sd.CPUAccessFlags = D3D10_CPU_ACCESS_READ; sd.MiscFlags = 0; sd.MipLevels = 1; sd.ArraySize = 1;
        if (FAILED(g_vtDev->CreateTexture2D(&sd, nullptr, &g_pSt[0]))) g_pSt[0] = nullptr; }
    if (g_pSt[0]) { g_vtDev->CopyResource(g_pSt[0], lt); g_pIconMeasure = 1; }
    lt->Release();
}
// v234 test 18 diagnostic (UiBoxProbe=1): where small HUD draws land in the UI layer - layer pixels before / after a draw,
// for the first few draws of each texture (up to 60 in all), logged as fractions of the layer
static ID3D10Texture2D* g_bbSt[2] = { nullptr, nullptr }; static char g_bbKey[72] = ""; static bool g_bbPend = false; static int g_bbN = 0;
struct BbSeen { char key[72]; int n; }; static BbSeen g_bbSeen[64]; static int g_bbSeenN = 0;
static void BoxProbeAfter() {
    if (!g_bbPend) return; g_bbPend = false;
    ID3D10Texture2D* lt = PromptLayerTex(); if (!lt) return;
    if (!g_bbSt[1]) { D3D10_TEXTURE2D_DESC d; g_bbSt[0]->GetDesc(&d); if (FAILED(g_vtDev->CreateTexture2D(&d, nullptr, &g_bbSt[1]))) g_bbSt[1] = nullptr; }
    if (g_bbSt[1]) g_vtDev->CopyResource(g_bbSt[1], lt);
    lt->Release(); if (!g_bbSt[1]) return;
    D3D10_TEXTURE2D_DESC d; g_bbSt[0]->GetDesc(&d); D3D10_MAPPED_TEXTURE2D m0{}, m1{};
    if (SUCCEEDED(g_bbSt[0]->Map(0, D3D10_MAP_READ, 0, &m0))) {
        if (SUCCEEDED(g_bbSt[1]->Map(0, D3D10_MAP_READ, 0, &m1))) {
            int x0 = 1 << 30, y0 = 1 << 30, x1 = -1, y1 = -1;
            for (UINT y = 0; y < d.Height; y += 4) {
                const uint32_t* a = (const uint32_t*)((const uint8_t*)m0.pData + (size_t)y * m0.RowPitch), *b = (const uint32_t*)((const uint8_t*)m1.pData + (size_t)y * m1.RowPitch);
                for (UINT x = 0; x < d.Width; x += 4) if (a[x] != b[x]) { if ((int)x < x0) x0 = x; if ((int)x > x1) x1 = x; if ((int)y < y0) y0 = y; if ((int)y > y1) y1 = y; }
            }
            if (x1 >= 0) LOG("UI bbox %s: x %.3f-%.3f y %.3f-%.3f", g_bbKey, x0 / (float)d.Width, (x1 + 4) / (float)d.Width, y0 / (float)d.Height, (y1 + 4) / (float)d.Height);
            else LOG("UI bbox %s: changed nothing", g_bbKey);
            g_bbSt[1]->Unmap(0);
        }
        g_bbSt[0]->Unmap(0);
    }
}
static void BoxProbeBefore(const char* key) {
    if (g_bbN >= 60 || g_pIconMeasure == 1) return;
    int i = 0; for (; i < g_bbSeenN; ++i) if (!strcmp(g_bbSeen[i].key, key)) break;
    if (i == g_bbSeenN) { if (g_bbSeenN >= 64) return; snprintf(g_bbSeen[i].key, sizeof g_bbSeen[i].key, "%s", key); g_bbSeen[i].n = 0; ++g_bbSeenN; }
    if (g_bbSeen[i].n >= 4) return;
    ID3D10Texture2D* lt = PromptLayerTex(); if (!lt) return;
    if (!g_bbSt[0]) { D3D10_TEXTURE2D_DESC sd; lt->GetDesc(&sd); sd.Usage = D3D10_USAGE_STAGING; sd.BindFlags = 0; sd.CPUAccessFlags = D3D10_CPU_ACCESS_READ; sd.MiscFlags = 0; sd.MipLevels = 1; sd.ArraySize = 1;
        if (FAILED(g_vtDev->CreateTexture2D(&sd, nullptr, &g_bbSt[0]))) g_bbSt[0] = nullptr; }
    if (g_bbSt[0]) { g_vtDev->CopyResource(g_bbSt[0], lt); ++g_bbSeen[i].n; ++g_bbN; g_bbPend = true; snprintf(g_bbKey, sizeof g_bbKey, "%s", key); }
    lt->Release();
}
// v234: everything else the game draws in the interaction prompt row (the hand's glow, the weapon-swap icons, the arrow and
// their glows, prompt text) moves with the hand: a draw whose corners (from the vertex buffer copy) all lie in the prompt
// row gets the hand's viewport shift. Pieces elsewhere - the ammo / grenade counters and their glows - stay.
static void RowShift() {
    UINT n = 1; D3D10_VIEWPORT vp; g_vtDev->RSGetViewports(&n, &vp);
    if (n && t_RSSetVP) { g_pIconVp = vp; vp.TopLeftX += g_pIconDx; vp.TopLeftY += g_pIconDy; t_RSSetVP(g_vtDev, 1, &vp); g_pIconRestore = true; }
}
static int g_rowLogged = 0;
static bool DrawInPromptRow(uintptr_t* sp, const char* key) {
    ID3D10Buffer* vb = nullptr; UINT stride = 0, off = 0; g_vtDev->IAGetVertexBuffers(0, 1, &vb, &stride, &off);
    if (!vb) return false;
    VbShadow* v = VbFind(vb);
    if (!v) {   // a HUD vertex buffer not followed yet (the game rotates several)
        D3D10_BUFFER_DESC bd; vb->GetDesc(&bd);
        if (bd.Usage == D3D10_USAGE_DYNAMIC && (bd.BindFlags & D3D10_BIND_VERTEX_BUFFER) && bd.ByteWidth <= 256 * 1024 && stride == 24) {
            int slot = -1;
            if (g_vbN < kVbMax) slot = g_vbN;
            else {   // all slots used: reuse the one the game has not written for the longest (not mapped right now)
                uint32_t best = 0xFFFFFFFFu;
                for (int i = 0; i < g_vbN; ++i) if (!g_vbs[i].mapped && g_vbs[i].lastUse < best) { best = g_vbs[i].lastUse; slot = i; }
            }
            uint8_t* d = slot >= 0 ? (uint8_t*)VirtualAlloc(nullptr, (bd.ByteWidth + 4095) & ~4095u, MEM_RESERVE | MEM_COMMIT | MEM_WRITE_WATCH, PAGE_READWRITE) : nullptr;
            if (d) {
                if (slot < g_vbN && g_vbs[slot].data) VirtualFree(g_vbs[slot].data, 0, MEM_RELEASE);
                if (slot == g_vbN) ++g_vbN;
                v = &g_vbs[slot]; memset(v, 0, sizeof *v); v->b = vb; v->data = d; v->size = bd.ByteWidth; v->lastUse = g_vbFrameNo; g_uiVB = vb;
                static int nl = 0; if (nl++ < 40) LOG("UI: HUD vertex buffer %d: %p (%u bytes) followed", slot + 1, (void*)vb, bd.ByteWidth);
            }
        }
    }
    vb->Release();
    static uint8_t lastDecision[512]; int ord = g_uiDrawOrd - 1;
    // first sight of a buffer (its data comes from its next write): repeat what this draw did last frame
    if (!v || stride != 24) { ++g_vbStatOther; bool r = stride == 24 && ord >= 0 && ord < 512 && lastDecision[ord]; if (r) ++g_vbStatMoved; return r; }
    UINT cnt = (UINT)sp[2], start = (UINT)sp[3];
    if (cnt == 0 || cnt > 600) return false;
    UINT a = off + start * 24, e = a + cnt * 24; if (e > v->size) return false;
    v->lastEnd = e;
    ++g_vbStatDraws;
    // unreadable this frame (not copied since the game wrote it): repeat what this draw (same place in the draw order) did last frame
    bool fresh = true; for (UINT k = a / 256; k <= (e - 1) / 256; ++k) if (!v->cover[k]) { fresh = false; break; }
    if (!fresh) { ++g_vbStatStale; bool r = ord >= 0 && ord < 512 && lastDecision[ord]; if (r) ++g_vbStatMoved; return r; }
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    for (UINT q = 0; q < cnt; ++q) { const float* f = (const float*)(v->data + a + q * 24); if (!std::isfinite(f[0]) || !std::isfinite(f[1])) return false;
        if (f[0] < x0) x0 = f[0]; if (f[0] > x1) x1 = f[0]; if (f[1] < y0) y0 = f[1]; if (f[1] > y1) y1 = f[1]; }
    bool row = x0 >= 0.28f && x1 <= 0.72f && y0 >= 0.64f && y1 <= 0.82f && x1 > x0 && y1 > y0;
    if (ord >= 0 && ord < 512) lastDecision[ord] = row ? 1 : 0;
    if (row) ++g_vbStatMoved;
    if (g_rowLogged < 40) { static char last[64][80]; static int nl = 0; char k2[80]; snprintf(k2, sizeof k2, "%s%d", key, row ? 1 : 0); bool seen = false;
        for (int i = 0; i < nl; ++i) if (!strcmp(last[i], k2)) seen = true;
        if (!seen && nl < 64) { snprintf(last[nl++], 80, "%s", k2); ++g_rowLogged; LOG("UI: %s drawn at x %.3f-%.3f y %.3f-%.3f - %s", key, x0, x1, y0, y1, row ? "prompt row, moves with the hand" : "stays"); } }
    return row;
}
static int g_drawPolicy(uintptr_t* sp, int slot) {
    if (g_cfg.uiMode == 2) {
        if (g_pIconRestore || g_pIconMeasure == 1) PromptIconAfter();
        if (g_bbPend) BoxProbeAfter();
        if (!g_uiShift || !g_uiOnEye || !g_uiLayerRTV) return 0;
        uint32_t c[2] = { 0, 0 }; int found = 0;
        for (int i = 0; i < 300 && found < 2; ++i) { uintptr_t v = sp[i]; if (v > g_base + 0x1000 && v < g_base + 0xE00000) c[found++] = (uint32_t)(v - g_base + 0x10000000); }
        if (c[1] == V(0x10379C36)) return g_loadingPresentation.FilterScene(controls::LoadingControls()) ? 1 : 0;
        int ord = g_uiDrawOrd++;
        if (g_traceDraws && g_uiCurEye == g_uiPrimary) {
            ID3D10ShaderResourceView* srv = nullptr; g_vtDev->PSGetShaderResources(0, 1, &srv);
            char d[96] = "none";
            if (srv) { ID3D10Resource* r = nullptr; srv->GetResource(&r); ID3D10Texture2D* t = nullptr;
                if (r && SUCCEEDED(r->QueryInterface(__uuidof(ID3D10Texture2D), (void**)&t))) { D3D10_TEXTURE2D_DESC td; t->GetDesc(&td); snprintf(d, sizeof d, "tex %p %ux%u fmt=%d", (void*)t, td.Width, td.Height, (int)td.Format); t->Release(); }
                if (r) r->Release(); srv->Release(); }
            ID3D10BlendState* bs = nullptr; FLOAT bf[4]; UINT sm = 0; g_vtDev->OMGetBlendState(&bs, bf, &sm);
            int wm = -1, be = -1; if (bs) { D3D10_BLEND_DESC bd; bs->GetDesc(&bd); wm = bd.RenderTargetWriteMask[0]; be = bd.BlendEnable[0]; bs->Release(); }
            LogWrite("  UI draw #%d slot %d args %u %u  ps0: %s  blend %d mask %x", ord, slot, (unsigned)sp[2], (unsigned)sp[3], d, be, wm);
        }
        if (g_uiCurEye != g_uiPrimary) return 1;           // the other eye skips the UI
        if (g_capState == 2) UiProbe(ord - 1);
        // Reticle: drawn with a tiny texture (8x16 in the default crosshair).
        bool ret = false, skip = false, promptIcon = false, promptFirst = false, promptBacking=false; char probeKey[72] = "";
        {
            ID3D10ShaderResourceView* srv = nullptr; g_vtDev->PSGetShaderResources(0, 1, &srv);
            if (srv) { ID3D10Resource* r = nullptr; srv->GetResource(&r); ID3D10Texture2D* t = nullptr;
                if (r && SUCCEEDED(r->QueryInterface(__uuidof(ID3D10Texture2D), (void**)&t))) {
                    D3D10_TEXTURE2D_DESC td; t->GetDesc(&td); ret = !g_scopeBBres && g_uiRetRTV && (int)(td.Width * td.Height) <= g_cfg.reticleTexMax;   // in the scope view the reticle stays with the UI
                    if(g_loadingPresentation.ObserveTexture(td.Width,td.Height,(uint32_t)td.Format)) {
                        // The first picture can follow a scene copy in this UI
                        // pass before the native loading action map is active.
                        const float black[4]={0,0,0,0};g_dev10->ClearRenderTargetView(g_uiLayerRTV,black);
                    }
                    if(g_loadingPresentation.Active(false))ObserveLoadingReference(true);
                    const bool scene=fc2vr::presentation::LoadingSceneTexture(td.Width,td.Height,(uint32_t)td.Format,
                        td.BindFlags,(uint32_t)sp[2],g_eyeSize[0],g_eyeSize[1]);
                    if(scene && g_loadingPresentation.SkipSceneDraw(controls::LoadingControls())) skip=true;
                    char key[48]; snprintf(key, sizeof key, "%ux%ux%dv%u,", td.Width, td.Height, (int)td.Format, (unsigned)sp[2]);
                    uint32_t th = (td.Width * td.Height <= 512 * 512) ? UiTexHash(t, td) : 0;
                    char keyH[64]; snprintf(keyH, sizeof keyH, "%ux%ux%dv%u#%08x%s", td.Width, td.Height, (int)td.Format, (unsigned)sp[2], th, g_reticleOnUi ? " (reticle on)" : "");
                    UiCensus(keyH);
                    char list[520]; snprintf(list, sizeof list, ",%s,", g_cfg.uiSkipTex);
                    char k2[52]; snprintf(k2, sizeof k2, ",%s", key);   // key already ends with ','
                    char k3[64]; snprintf(k3, sizeof k3, ",%ux%ux%dv%u#%08x,", td.Width, td.Height, (int)td.Format, (unsigned)sp[2], th);
                    char k4[64]; snprintf(k4, sizeof k4, ",%ux%ux%dv%u@r,", td.Width, td.Height, (int)td.Format, (unsigned)sp[2]);   // only while a weapon reticle is up
                    if (g_cfg.uiSkipTex[0] && (strstr(list, k2) || strstr(list, k3) || (g_reticleOnUi && strstr(list, k4)))) skip = true;
                    if (td.Width * td.Height <= 256 * 256 && td.Width <= 256) snprintf(probeKey, sizeof probeKey, "%ux%ux%dv%u#%08x", td.Width, td.Height, (int)td.Format, (unsigned)sp[2], th);
                    if (g_promptPass.gameplay && g_cfg.uiPromptTex[0]) {   // the first entry is the hand print (measured), the rest move with it
                        char pl[170]; snprintf(pl, sizeof pl, ",%s,", g_cfg.uiPromptTex);
                        if (strstr(pl, k3)) { const char* c = strchr(g_cfg.uiPromptTex, ','); size_t n0 = c ? (size_t)(c - g_cfg.uiPromptTex) : strlen(g_cfg.uiPromptTex);
                            promptIcon = true; promptFirst = strlen(k3) == n0 + 2 && !strncmp(k3 + 1, g_cfg.uiPromptTex, n0); } }
                    // Both the hand and the barge's repair symbol bypass the HUD
                    // masks. Other Use symbols follow the same distinctive backing.
                    if (g_promptPass.gameplay) {
                        promptBacking=!strcmp(k3,",128x64x77v6#b966bedd,");
                        if (fc2vr::prompt::NativeIcon(k3))
                            promptIcon=promptFirst=true;
                        else if (g_promptPass.backing && !strcmp(key,"64x64x77v6,")) promptIcon=true;
                        g_promptPass.backing=promptBacking;
                        if (g_promptPass.hidden && (promptIcon || promptBacking)) skip=true;
                    }
                    t->Release(); }
                if (r) r->Release(); srv->Release(); }
        }
        if (skip) return 1;     // draws that only put an opaque black box into the transparent layer
        if (ret && (g_cfg.reticleDot || g_liveAlignment) && controls::Active()) return 1;   // the game's crosshair is replaced by the aiming dot
        const bool separate=g_promptRTV && t_RSSetVP && g_cfg.uiPromptCenter;
        const bool row=g_cfg.uiPromptCenter && (g_promptPass.native || g_promptLastPass) && !promptIcon && !ret
            && (separate || g_pIconHave) && (promptBacking || DrawInPromptRow(sp,probeKey[0]?probeKey:"draw"));
        const bool toPrompt=separate && (promptIcon || promptBacking || row);
        ID3D10RenderTargetView* want = toPrompt ? g_promptRTV : ret ? g_uiRetRTV : g_uiLayerRTV;
        if (!g_uiRedirect) {
            if (g_uiSavedEyeRTV) { g_uiSavedEyeRTV->Release(); g_uiSavedEyeRTV = nullptr; }
            if (g_uiSavedEyeDSV) { g_uiSavedEyeDSV->Release(); g_uiSavedEyeDSV = nullptr; }
            g_vtDev->OMGetRenderTargets(1, &g_uiSavedEyeRTV, &g_uiSavedEyeDSV);
            g_uiBoundLayer = nullptr; g_uiRedirect = true;
        }
        if (g_uiBoundLayer != want) { t_OMSetRT(g_vtDev, 1, &want, toPrompt?nullptr:g_uiSavedEyeDSV); g_uiBoundLayer = want; }
        if (ret) g_uiRetFresh = true;
        if (promptIcon) g_promptPass.native=true;
        if (toPrompt) {
            using namespace fc2vr::prompt;
            if (!g_promptPass.separated) {
                const float clear[4]={};
                g_vtDev->ClearRenderTargetView(g_promptRTV,clear);
                g_promptPass.separated=true;
            }
            UINT n=1;
            g_vtDev->RSGetViewports(&n,&g_pIconVp);
            D3D10_VIEWPORT vp{Left,Top,PanelWidth,PanelHeight,0,1};
            t_RSSetVP(g_vtDev,1,&vp);
            g_pIconRestore=n!=0;
        }
        else if (promptIcon && g_cfg.uiPromptCenter) PromptIconDraw(promptFirst);
        else if (row) RowShift();
        else if (!promptIcon && g_cfg.uiBoxProbe && probeKey[0]) BoxProbeBefore(probeKey);
        // alpha fix for additive draws
        {
            ID3D10BlendState* bs = nullptr; FLOAT bf[4]; UINT sm = 0; g_vtDev->OMGetBlendState(&bs, bf, &sm);
            if (bs && bs == g_blendSetFixed) { bs->Release(); bs = nullptr; }   // still our replacement from the previous draw
            else if (g_blendSetFixed) g_blendSetFixed = nullptr;
            if (bs) {
                ID3D10BlendState* fixedBs = nullptr;
                for (int i = 0; i < g_nBlendFix; ++i) if (g_blendFix[i].orig == bs) { fixedBs = g_blendFix[i].fixed; break; }
                if (!fixedBs && g_nBlendFix < 32) {
                    D3D10_BLEND_DESC bd; bs->GetDesc(&bd);
                    LOG("UI layer: blend state %p: enable %d src %d dst %d op %d srcA %d dstA %d opA %d mask %x", (void*)bs, bd.BlendEnable[0], bd.SrcBlend, bd.DestBlend, bd.BlendOp, bd.SrcBlendAlpha, bd.DestBlendAlpha, bd.BlendOpAlpha, bd.RenderTargetWriteMask[0]);
                    bool srcNormal = bd.SrcBlend == D3D10_BLEND_ONE || bd.SrcBlend == D3D10_BLEND_SRC_ALPHA;
                    if (bd.BlendEnable[0] && (bd.DestBlend == D3D10_BLEND_ONE || !srcNormal) && (bd.RenderTargetWriteMask[0] & 8)) {
                        bd.RenderTargetWriteMask[0] &= 7;
                        if (FAILED(g_vtDev->CreateBlendState(&bd, &fixedBs))) fixedBs = nullptr;
                    }
                    bs->AddRef(); g_blendFix[g_nBlendFix++] = { bs, fixedBs };
                    if (fixedBs) LOG("UI layer: blend state %p -> RGB-only copy", (void*)bs);
                }
                if (fixedBs) { g_vtDev->OMSetBlendState(fixedBs, bf, sm); g_blendSetFixed = fixedBs; g_blendSetOrig = bs; }
                bs->Release();
            }
        }
        return 0;
    }
    (void)slot;
    if (!g_uiShift || g_cfg.uiScope != 3 || !g_uiVpValid || !t_RSSetVP) return 0;
    bool want = false;
    if (g_uiOnEye) {
        uint32_t c[2] = { 0, 0 }; int found = 0;
        for (int i = 0; i < 300 && found < 2; ++i) { uintptr_t v = sp[i]; if (v > g_base + 0x1000 && v < g_base + 0xE00000) c[found++] = (uint32_t)(v - g_base + 0x10000000); }
        want = c[1] != V(0x10379C36);
    }
    if (want != g_uiVpShifted) {
        D3D10_VIEWPORT v = want ? UiXform(g_uiVpOrig) : g_uiVpOrig;
        t_RSSetVP(g_vtDev, 1, &v);
        g_uiVpShifted = want;
    }
    return 0;
}
static bool DrawCleanupPending() {
    // Cleanup precedes the UI-active guard in g_drawPolicy. Retain that work
    // even if a transition has already cleared g_uiShift.
    return g_pIconRestore || g_pIconMeasure == 1 || g_bbPend;
}
static void InlineHookImpl(void* fn, void* hook, void** tramp, const char* name) {
    static const uint8_t hot[5] = { 0x8B, 0xFF, 0x55, 0x8B, 0xEC };
    uint8_t* p = (uint8_t*)fn;
    if (!p) return;
    if (memcmp(p, hot, 5) != 0) { LOG("inline %s: prologue %02x %02x %02x %02x %02x %02x, not hooked", name, p[0], p[1], p[2], p[3], p[4], p[5]); return; }
    bool ok = PatchJmpN((uintptr_t)p, hot, 5, hook, tramp);
    char where[96]; ModOff((uintptr_t)p, where, sizeof where);
    LOG("inline %s at %s: %d", name, where, ok);
}

// ---------------------------------------------------------------- v232 arm jitter: GPU constant capture (Ctrl+F4)
// Records 3 consecutive frames: every constant buffer write (Map/Unmap, UpdateSubresource), VS constant-buffer and
// shader bindings, every draw (with the bound VS CBs, render target, eye), and the arm skeleton the mod wrote (from the
// game thread). Written to fc2vr_cbcap.bin with the bytecode of the vertex shaders used, for offline analysis.
namespace cbcap {
typedef void (STDMETHODCALLTYPE *VSSetCB_t)(ID3D10Device*, UINT, UINT, ID3D10Buffer* const*);
typedef void (STDMETHODCALLTYPE *VSSetShader_t)(ID3D10Device*, ID3D10VertexShader*);
typedef void (STDMETHODCALLTYPE *UpdSub_t)(ID3D10Device*, ID3D10Resource*, UINT, const D3D10_BOX*, const void*, UINT, UINT);
typedef HRESULT (STDMETHODCALLTYPE *CreateVS_t)(ID3D10Device*, const void*, SIZE_T, ID3D10VertexShader**);
typedef HRESULT (STDMETHODCALLTYPE *BufMap_t)(ID3D10Buffer*, D3D10_MAP, UINT, void**);
typedef void (STDMETHODCALLTYPE *BufUnmap_t)(ID3D10Buffer*);
static VSSetCB_t t_VSSetCB; static VSSetShader_t t_VSSetShader; static UpdSub_t t_UpdSub; static CreateVS_t o_CreateVS; static BufMap_t t_Map; static BufUnmap_t t_Unmap;
static CRITICAL_SECTION cs; static bool csInit; static volatile int state;   // 0 idle, 1 armed (starts at next present), 2 capturing
static int frames; static std::string out; static ID3D10Buffer* cb[16]; static void* curVS;
struct MapRec { ID3D10Buffer* b; void* p; D3D10_MAP type; }; static MapRec maps[64];
struct VsCode { void* vs; std::string code; }; static std::vector<VsCode> vsCodes; static CRITICAL_SECTION vsCs; static bool vsInit;
static void Put(char type, const void* a, uint32_t na, const void* b = nullptr, uint32_t nb = 0) {
    if (out.size() > (64u << 20)) return;
    uint32_t len = na + nb; out.push_back(type); out.append((const char*)&len, 4); out.append((const char*)a, na); if (b && nb) out.append((const char*)b, nb);
}
bool CaptureActive() { return state==2; }
void CaptureRecord(char type,const void* data,uint32_t size) {
    if (!CaptureActive()) return;
    EnterCriticalSection(&cs);
    if (CaptureActive()) Put(type,data,size);
    LeaveCriticalSection(&cs);
}
static bool lite = false;   // Ctrl+Shift+F4 motion capture: per-frame poses + skeleton only (540 frames)
static bool On() { return state == 2 && !lite; }
float mx[96]; bool mxValid = false;   // this frame's 'X' record (render thread)
static void STDMETHODCALLTYPE I_VSSetCB(ID3D10Device* d, UINT start, UINT n, ID3D10Buffer* const* b) {
    if (b) for (UINT i = 0; i < n && start + i < 16; ++i) cb[start + i] = b[i];
    if (dlss_skin::Enabled()) dlss_skin::BindConstants(start, n, b);
    grass_facing::Bound(curVS,start,n,b);
    if (On()) { EnterCriticalSection(&cs); uint32_t h[2 + 16] = { start, n }; for (UINT i = 0; i < n && i < 16; ++i) h[2 + i] = (uint32_t)(uintptr_t)(b ? b[i] : nullptr); Put('S', h, 8 + 4 * (n < 16 ? n : 16)); LeaveCriticalSection(&cs); }
    t_VSSetCB(d, start, n, b);
}
static void STDMETHODCALLTYPE I_VSSetShader(ID3D10Device* d, ID3D10VertexShader* vs) { curVS = vs;
    if (dlss_skin::Enabled()) dlss_skin::BindVertex(vs); grass_facing::Bound(curVS,0,16,cb); t_VSSetShader(d, vs); }
static void BufData(ID3D10Buffer* b, const void* data,char kind='B') {
    D3D10_BUFFER_DESC bd; b->GetDesc(&bd); if (!(bd.BindFlags & D3D10_BIND_CONSTANT_BUFFER) || bd.ByteWidth > 65536) return;
    uint32_t h[2] = { (uint32_t)(uintptr_t)b, bd.ByteWidth }; EnterCriticalSection(&cs); Put(kind, h, 8, data, bd.ByteWidth); LeaveCriticalSection(&cs);
}
static void STDMETHODCALLTYPE I_UpdSub(ID3D10Device* d, ID3D10Resource* r, UINT sub, const D3D10_BOX* box, const void* data, UINT rp, UINT dp) {
    if (r && data && rp >= 16 && sub < 9 && (!box || (!box->left && !box->top && !box->front))) {
        D3D10_RESOURCE_DIMENSION dim;
        r->GetType(&dim);
        if (dim == D3D10_RESOURCE_DIMENSION_TEXTURE2D) {
            D3D10_TEXTURE2D_DESC td{};
            static_cast<ID3D10Texture2D*>(r)->GetDesc(&td);
            const UINT width = td.Width >> sub, height = td.Height >> sub;
            if ((!box || (box->right == width && box->bottom == (height ? height : 1) && box->back == 1)) &&
                gps_screen::Match(td, sub, data, rp)) {
                t_UpdSub(d, r, sub, box, gps_screen::clearBlocks, gps_screen::Pitch(width), 0);
                gps_screen::Report(width, "upload");
                return;
            }
        }
    }
    alignas(16) BYTE corrected[1008];
    if (!box && data && r && (On() || grass_facing::Qualified(r) || dlss_skin::TracksBuffer(reinterpret_cast<ID3D10Buffer*>(r)))) {
        D3D10_RESOURCE_DIMENSION dim;r->GetType(&dim);
        if(dim==D3D10_RESOURCE_DIMENSION_BUFFER){
            auto* b=(ID3D10Buffer*)r;D3D10_BUFFER_DESC desc{};b->GetDesc(&desc);
#if defined(FC2VR_BODY_YAW_TESTING)
            if(On() && grass_facing::Enabled())BufData(b,data,'N');
#endif
            if(grass_facing::Enabled() && desc.ByteWidth==sizeof corrected){memcpy(corrected,data,sizeof corrected);if(grass_facing::Patch(b,corrected))data=corrected;}
            if(On())BufData(b,data);
            dlss_skin::Upload(b, data);
        }
    }
    t_UpdSub(d, r, sub, box, data, rp, dp);
}
static HRESULT STDMETHODCALLTYPE I_Map(ID3D10Buffer* b, D3D10_MAP t, UINT f, void** pp) {
    HRESULT hr = t_Map(b, t, f, pp);
    if (SUCCEEDED(hr) && pp && t != D3D10_MAP_READ) *pp = VbOnMap(b, (int)t, *pp);   // v234: followed HUD buffers -> write-watched copy
    if ((On() || grass_facing::Candidate(b) || dlss_skin::TracksBuffer(b)) && csInit && SUCCEEDED(hr) && pp && *pp && t != D3D10_MAP_READ) { EnterCriticalSection(&cs); for (auto& m : maps) if (!m.b || m.b == b) { m = { b, *pp, t }; break; } LeaveCriticalSection(&cs); }
    return hr;
}
static void STDMETHODCALLTYPE I_Unmap(ID3D10Buffer* b) {
    void* p=nullptr;D3D10_MAP type=D3D10_MAP_READ;
    if ((On() || grass_facing::Candidate(b) || dlss_skin::TracksBuffer(b)) && csInit) {
        EnterCriticalSection(&cs);for(auto& m:maps)if(m.b==b){p=m.p;type=m.type;m.b=nullptr;break;}LeaveCriticalSection(&cs);
        if(p){
#if defined(FC2VR_BODY_YAW_TESTING)
            if(On() && grass_facing::Enabled())BufData(b,p,'N');
#endif
            if(type==D3D10_MAP_WRITE_DISCARD)grass_facing::Patch(b,p);   // before VbOnUnmap forwards a redirected copy
            if(type==D3D10_MAP_WRITE_DISCARD || type==D3D10_MAP_WRITE) dlss_skin::Upload(b, p);
        }
    }
    VbOnUnmap(b);
    if(p && On())BufData(b,p);
    t_Unmap(b);
}
static HRESULT STDMETHODCALLTYPE H_CreateVS(ID3D10Device* d, const void* code, SIZE_T n, ID3D10VertexShader** out_) {
    HRESULT hr = E_FAIL;
    // Road vertex fix. Create once, before either eye renders. Pass the
    // actual compiled program to downstream registration, as for tree horizon.
    const auto* road=road_vertex::Match(code,n);
    const auto patched=road?road_vertex::RemoveFixedOffset(code,n,*road):
        tree_horizon_shader::MatchDepthHorizon(code, n);
    if (!patched.empty()) {
        const auto length = patched.size() * sizeof(uint32_t);
        hr = o_CreateVS(d, patched.data(), length, out_);
        if (SUCCEEDED(hr)) {
            code = patched.data();
            n = length;
            if(road){
                unsigned bit=1u<<unsigned(road-road_vertex::profiles);
                if(!(road_vertex::applied.fetch_or(bit)&bit))
                    LOG("road vertex fix: applied %s %.12s",road->name,road->sha256);
            }else{
                static volatile LONG count = 0;
                LOG("tree horizon: matched depth curvature in shadowed trunk vertex shader %ld",
                    InterlockedIncrement(&count));
            }
        } else if(!road) {
            LOG("tree horizon: revised trunk shader rejected (0x%08lX), using stock", static_cast<unsigned long>(hr));
        }
    }
    if(road && FAILED(hr)){
        unsigned bit=1u<<unsigned(road-road_vertex::profiles);
        if(!(road_vertex::rejected.fetch_or(bit)&bit))
            LOG("road vertex fix: rejected %s hr=%08lx, using original",road->name,(unsigned long)hr);
    }
    if (FAILED(hr)) hr = o_CreateVS(d, code, n, out_);
#if defined(FC2VR_TREE_FRAME_CAPTURE)
    if (SUCCEEDED(hr) && out_) tree_frame_capture::Register(*out_, code, n);
#endif
#if defined(FC2VR_TREE_FOG_TEST)
    if (SUCCEEDED(hr) && out_ && *out_ && code) tree_fog_test::RegisterVertex(d, *out_, code, n, o_CreateVS);
#endif
    if(SUCCEEDED(hr) && out_ && *out_ && code)grass_facing::ShaderCreated(*out_,code,n);
    if (SUCCEEDED(hr) && out_ && *out_) dlss_skin::RegisterVertex(d, *out_, code, n);
    if (SUCCEEDED(hr) && out_ && *out_ && code && n < 262144) { if (!vsInit) { InitializeCriticalSection(&vsCs); vsInit = true; } EnterCriticalSection(&vsCs); vsCodes.push_back({ *out_, std::string((const char*)code, n) }); LeaveCriticalSection(&vsCs); }
    return hr;
}
void NoteVP(const D3D10_VIEWPORT* vp, UINT n) {   // 'V': x, y, w, h of the first viewport
    if (!On() || !vp || !n) return; int32_t h[4] = { vp[0].TopLeftX, vp[0].TopLeftY, (int32_t)vp[0].Width, (int32_t)vp[0].Height };
    EnterCriticalSection(&cs); Put('V', h, 16); LeaveCriticalSection(&cs);
}
void NoteRT(ID3D10RenderTargetView* rtv) {   // 'T': view, its texture, width, height, format
    if (!On()) return; uint32_t h[5] = { (uint32_t)(uintptr_t)rtv, 0, 0, 0, 0 };
    if (rtv) { ID3D10Resource* r = nullptr; rtv->GetResource(&r); ID3D10Texture2D* t = nullptr;
        if (r && SUCCEEDED(r->QueryInterface(__uuidof(ID3D10Texture2D), (void**)&t)) && t) { D3D10_TEXTURE2D_DESC d; t->GetDesc(&d); h[1] = (uint32_t)(uintptr_t)t; h[2] = d.Width; h[3] = d.Height; h[4] = d.Format; t->Release(); }
        if (r) r->Release(); }
    EnterCriticalSection(&cs); Put('T', h, 20); LeaveCriticalSection(&cs);
}
typedef void (STDMETHODCALLTYPE *RSSetSc_t)(ID3D10Device*, UINT, const D3D10_RECT*);
static RSSetSc_t t_RSSetSc;
static void STDMETHODCALLTYPE I_RSSetSc(ID3D10Device* d, UINT n, const D3D10_RECT* r) {   // 'R': scissor rect
#if defined(FC2VR_TREE_FRAME_CAPTURE)
    if (tree_frame_capture::diagnosticDraw) { t_RSSetSc(d, n, r); return; }
#endif
    if (On() && n && r) { int32_t h[4] = { r[0].left, r[0].top, r[0].right, r[0].bottom }; EnterCriticalSection(&cs); Put('R', h, 16); LeaveCriticalSection(&cs); }
    t_RSSetSc(d, n, r);
}
void NoteBuffer(ID3D10Buffer* b) {   // first constant buffer created: hook Map/Unmap on the runtime implementation
    static bool done = false; if (done || !b) return; done = true;
    void** vt = *(void***)b;
    InlineHookImpl(vt[10], (void*)&I_Map, (void**)&t_Map, "ID3D10Buffer::Map");
    InlineHookImpl(vt[11], (void*)&I_Unmap, (void**)&t_Unmap, "ID3D10Buffer::Unmap");
}
void Install(void** vt) {
    if (!csInit) { InitializeCriticalSection(&cs); csInit = true; }
    if (!vsInit) { InitializeCriticalSection(&vsCs); vsInit = true; }
    InlineHookImpl(vt[3], (void*)&I_VSSetCB, (void**)&t_VSSetCB, "VSSetConstantBuffers");
    InlineHookImpl(vt[7], (void*)&I_VSSetShader, (void**)&t_VSSetShader, "VSSetShader");
    InlineHookImpl(vt[34], (void*)&I_UpdSub, (void**)&t_UpdSub, "UpdateSubresource");
    InlineHookImpl(vt[31], (void*)&I_RSSetSc, (void**)&t_RSSetSc, "RSSetScissorRects");
}
void HookCreateVS(void** vt) { DWORD o; VirtualProtect(&vt[79], 4, PAGE_EXECUTE_READWRITE, &o); o_CreateVS = (CreateVS_t)vt[79]; vt[79] = (void*)&H_CreateVS; VirtualProtect(&vt[79], 4, o, &o); }
using CreatePS = HRESULT (STDMETHODCALLTYPE*)(ID3D10Device*, const void*, SIZE_T, ID3D10PixelShader**);
static CreatePS originalCreatePS = nullptr;
static HRESULT STDMETHODCALLTYPE HookCreatePixel(ID3D10Device* d, const void* code, SIZE_T n, ID3D10PixelShader** out) {
    if (jackalfix_vr::rewrite && code && n>=32 && n<=1024u*1024u) {
        thread_local std::vector<unsigned char> output;
        output.resize(2*n+65536);
        const auto size=jackalfix_vr::rewrite(code,n,output.data(),output.size());
        if (size && size<=output.size()) {
            const HRESULT patched=originalCreatePS(d,output.data(),size,out);
            if (SUCCEEDED(patched)) {
#if defined(FC2VR_TREE_FRAME_CAPTURE)
                if (out) tree_frame_capture::Register(*out, output.data(), size);
#endif
                if (out && *out) dlss_skin::RegisterPixel(d,*out,output.data(),size);
#if defined(FC2VR_TREE_FOG_TEST)
                if (out && *out) tree_fog_test::RegisterPixel(d, *out, output.data(), size, originalCreatePS);
#endif
                LOG("Jackal Fix VR: rewritten DX10 shadow receivers=%u",++jackalfix_vr::rewritten);
                return patched;
            }
            LOG("Jackal Fix VR: rewritten shader rejected, using original");
        }
    }
    const HRESULT hr = originalCreatePS(d, code, n, out);
#if defined(FC2VR_TREE_FRAME_CAPTURE)
    if (SUCCEEDED(hr) && out) tree_frame_capture::Register(*out, code, n);
#endif
#if defined(FC2VR_TREE_FOG_TEST)
    if (SUCCEEDED(hr) && out && *out) tree_fog_test::RegisterPixel(d, *out, code, n, originalCreatePS);
#endif
    if (SUCCEEDED(hr) && out && *out) dlss_skin::RegisterPixel(d, *out, code, n);
    return hr;
}
void HookCreatePS(void** vt) {
    DWORD old = 0;
    if (vt[82]==reinterpret_cast<void*>(&HookCreatePixel)) return;
    if ((!dlss_skin::Enabled() && !jackalfix_vr::rewrite) ||
        !VirtualProtect(&vt[82],4,PAGE_EXECUTE_READWRITE,&old)) return;
    originalCreatePS = reinterpret_cast<CreatePS>(vt[82]);
    vt[82] = reinterpret_cast<void*>(&HookCreatePixel);
    VirtualProtect(&vt[82], 4, old, &old);
}
static long drawCalls[2];
void OnDraw(uint32_t kind, uint32_t a, uint32_t b, uint32_t c, uint32_t e, uint32_t f, void* rtv, int eye) {
    if (!On()) return;
    InterlockedIncrement(&drawCalls[(kind & 0x300) ? 1 : 0]);
    uint32_t h[8 + 8] = { kind, a, b, c, e, f, (uint32_t)(uintptr_t)curVS, (uint32_t)(uintptr_t)rtv | ((uint32_t)(eye & 3) << 30) };
    for (int i = 0; i < 8; ++i) h[8 + i] = (uint32_t)(uintptr_t)cb[i];
    EnterCriticalSection(&cs); Put('D', h, sizeof h); LeaveCriticalSection(&cs);
}
void NoteBones(const float* W, const float* models, int n) {   // game thread, after the arm write
    if (state != 2 && state != 1) return;
    uint32_t h[2] = { GetCurrentThreadId(), (uint32_t)n }; EnterCriticalSection(&cs);
    std::string buf((const char*)h, 8); buf.append((const char*)W, 64); buf.append((const char*)models, n * 64);
    if (lite) { float p[3], fw[3]; uint64_t sq = 0; arms::DiagApplied(p, fw, &sq); double t = NowMs(); buf.append((const char*)&sq, 8); buf.append((const char*)p, 12); buf.append((const char*)fw, 12); buf.append((const char*)&t, 8); }
    Put('K', buf.data(), (uint32_t)buf.size()); LeaveCriticalSection(&cs);
}
void Arm(bool mocap) { if (state == 0) { lite = mocap; state = 1; LOG(mocap ? "mocap: armed (540 frames)" : "cbcap: armed (6 frames)"); ShowToast(mocap ? "Motion capture: 6 s" : "GPU capture: 6 frames"); } }
#if defined(FC2VR_BODY_YAW_TESTING)
static char fixtureCapturePath[MAX_PATH]{};
void FixtureCapture() {
    static char root[MAX_PATH]{};static bool init=false;
    if(!init){init=true;const DWORD length=GetEnvironmentVariableA("FC2VR_GRASS_CAPTURE_DIR",root,MAX_PATH);if(length>=MAX_PATH)root[0]=0;}
    const auto& test=body_yaw_fixture::current;
    if(!root[0] || !test.configured)return;
    const auto phase=test.sequence/100000;
    static unsigned long long last=0;static uint64_t since=0;static bool done=false;
    if(phase!=last){last=phase;since=GetTickCount64();done=false;}
    if(!((phase>=2 && phase<=7) || phase==14 || phase==15 || phase==16) || done || state || GetTickCount64()-since<1000)return;
    snprintf(fixtureCapturePath,sizeof fixtureCapturePath,"%s/phase-%llu/",root,phase);
    if(!CreateDirectoryA(fixtureCapturePath,nullptr) && GetLastError()!=ERROR_ALREADY_EXISTS){LOG("grass capture: directory failed %lu",GetLastError());return;}
    Arm(false);done=true;
}
#endif
void Present(const char* iniDir) {   // render thread, each present
    if (state == 1) { EnterCriticalSection(&cs); out.clear(); frames = 0; for (auto& m : maps) m.b = nullptr; LeaveCriticalSection(&cs); state = 2; }
    if (state != 2) return;
    double t = NowMs(); uint32_t h[3] = { (uint32_t)frames, 0, 0 }; memcpy(&h[1], &t, 8);
    EnterCriticalSection(&cs); Put('F', h, 12); if (mxValid) Put('X', mx, sizeof mx); mxValid = false; LeaveCriticalSection(&cs);
    int limit=lite?540:6;
#if defined(FC2VR_BODY_YAW_TESTING)
    if(fixtureCapturePath[0]){iniDir=fixtureCapturePath;limit=2;}
#endif
    if (++frames <= limit) return;
    state = 3;
    // vertex shaders used
    std::vector<void*> used; size_t i = 0;
    while (i + 5 <= out.size()) { char ty = out[i]; uint32_t len; memcpy(&len, &out[i + 1], 4); if (ty == 'D' && len >= 28) { uint32_t vs; memcpy(&vs, &out[i + 5 + 24], 4); bool k = false; for (auto u : used) if (u == (void*)(uintptr_t)vs) k = true; if (!k) used.push_back((void*)(uintptr_t)vs); } i += 5 + len; }
    EnterCriticalSection(&vsCs);
    for (auto& v : vsCodes) for (auto u : used) if (u == v.vs) { uint32_t p = (uint32_t)(uintptr_t)v.vs; Put('C', &p, 4, v.code.data(), (uint32_t)v.code.size()); }
    LeaveCriticalSection(&vsCs);
    char path[MAX_PATH]; snprintf(path, sizeof path, lite ? "%sfc2vr_mocap.bin" : "%sfc2vr_cbcap.bin", iniDir);
    FILE* fp = fopen(path, "wb"); if (fp) { fwrite(out.data(), 1, out.size(), fp); fclose(fp); }
    LOG("cbcap: %u bytes written to %s (%u vertex shaders; draws seen: inline %ld, vtable/variant %ld)", (unsigned)out.size(), path, (unsigned)used.size(), drawCalls[0], drawCalls[1]); drawCalls[0] = drawCalls[1] = 0;
    ShowToast(lite ? "Motion capture saved" : "GPU capture saved");
    out.clear(); out.shrink_to_fit(); state = 0;
}
}

// ---------------------------------------------------------------- v232 frame pacing
// The game's frame timer (global timer object at 0x11606360, Update 0x1029B290) measures each frame's length from the
// wall clock. In VR the frames are shown at a fixed rate, but when the game thread wakes varies by +-1 ms, so the player
// (and every vehicle) moved by uneven steps: at 5 m/s +-3.5 mm per frame, in a taxi at 11 m/s +-6 mm - the world and
// the car judder past the view. With FramePacing=1 the measured step is replaced by a whole number of display periods;
// the difference is kept as a debt and paid back a little each frame so game time never drifts from real time.
// Layout: +0x18 last real time, +0x28 game time, +0x30 unpaused time, +0x38 scaled dt, +0x40 dt, +0x48 paused,
// +0x50 time scale, +0x60 fixed-step mode (left alone).
typedef void (__fastcall *TimerUpdate_t)(uint8_t*, void*);
static TimerUpdate_t o_TimerUpdate = nullptr;
static int g_framePacing = 1; static fc2vr::frame_pacing::Clock g_paceClock; static long g_paceFrames = 0, g_paceSkipped = 0;
#include "radio_music_mix.inl"
static void __fastcall Hook_TimerUpdate(uint8_t* t, void* edx) {
    dxdiag_startup::ReleaseOnStartupThread();
    o_TimerUpdate(t, edx);
    uintptr_t gp = A(0x11606360);
    if (!gp || t != *(uint8_t**)gp) return;
    if (g_pendingDriverGraph.load(std::memory_order_acquire)) {
        if (auto engine=g_pendingDriverGraph.exchange(nullptr)) {
            const bool graphReady=driver_graph::Installed(engine);
            controls::SetDriverSidearmGraphReady(graphReady);
            LOG("driver sidearm: installed vehicle graph verified=%d",int(graphReady));
        }
    }
    if (vehicle_player::Tracking() && (t[0x48] || g_fitWorld.load()!=FitWorld::Idle ||
        controls::LoadingControls() || controls::MenuControls() || controls::CinematicControls() ||
        arms::LoadingTransition())) {
        vehicle_player::Clear();
    }
    outposts::SetSceneExcluded(g_fitWorld.load()!=FitWorld::Idle);
    if(outposts::Enabled()) {
        const bool paused=t[0x48] || t[0x60] || controls::MenuControls() || controls::LoadingControls()
            || controls::CinematicControls() || arms::LoadingTransition() || freecam::FlightOwnsInput();
        outposts::Tick(GetTickCount64(),paused);
    }
    radio_music_mix::Tick();
    TickFitWorld();
    if (!g_framePacing || t[0x60]) { g_paceClock={}; return; }
    double P = xr::DisplayPeriod();
    double& dtRaw = *(double*)(t + 0x40); double& dtScaled = *(double*)(t + 0x38);
    double dt;
    if (!g_paceClock.Step(dtRaw,P,dt)) { ++g_paceSkipped; return; }
    double scale = *(double*)(t + 0x50), ns = dt * scale, d = ns - dtScaled;
    *(double*)(t + 0x28) += d; if (!t[0x48]) *(double*)(t + 0x30) += d;
    dtScaled = ns; dtRaw = dt; ++g_paceFrames;
    static double lastL = 0; double tn = NowMs();
    if (tn - lastL > 30000.0) { lastL = tn; LOG("frame pacing: %ld frames paced, %ld left as measured, debt %.2f ms, period %.3f ms", g_paceFrames, g_paceSkipped, g_paceClock.debt * 1000.0, P * 1000.0); g_paceFrames = g_paceSkipped = 0; }
}
static void InstallFramePacing() {
    static const uint8_t pro[6] = { 0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF8 };
    // Both mappings are required: without the singleton the hook would install
    // successfully but Hook_TimerUpdate would silently leave every step alone.
    const uintptr_t update = A(0x1029B290), timer = A(0x11606360);
    bool ok = update && timer && PatchJmpN(update, pro, 6, (void*)&Hook_TimerUpdate, (void**)&o_TimerUpdate);
    outposts::SetTimerHookReady(ok);
    LOG("frame pacing hook (game timer update): %s, FramePacing=%d", ok ? "ok" : "FAILED", g_framePacing);
    LOG("frame pacing mappings (gog-pacing-1): update=%08x timer=%08x", (unsigned)update, (unsigned)timer);
}
static void HookStateCounters(void** vt);
#if defined(FC2VR_TREE_FRAME_CAPTURE)
using ClearTreeDepth_t = void (STDMETHODCALLTYPE*)(ID3D10Device*, ID3D10DepthStencilView*, UINT, FLOAT, UINT8);
static ClearTreeDepth_t t_ClearTreeDepth = nullptr;
static void STDMETHODCALLTYPE I_ClearTreeDepth(ID3D10Device* d, ID3D10DepthStencilView* v,
                                                UINT flags, FLOAT value, UINT8 stencil) {
    t_ClearTreeDepth(d, v, flags, value, stencil);
    tree_frame_capture::NoteDepthClear(d, v, flags, value, stencil);
}
#endif
static void InstallInlineDrawHooks() {
    static bool done = false; if (done) return; done = true;
    InlineHookImpl((void*)o_DrawIndexed, (void*)&I_DrawIndexed, (void**)&t_DrawIndexed, "DrawIndexed");
    InlineHookImpl((void*)o_Draw, (void*)&I_Draw, (void**)&t_Draw, "Draw");
    InlineHookImpl((void*)o_DrawIdxInst, (void*)&I_DrawIdxInst, (void**)&t_DrawIdxInst, "DrawIndexedInstanced");
    InlineHookImpl((void*)o_DrawInst, (void*)&I_DrawInst, (void**)&t_DrawInst, "DrawInstanced");
    InlineHookImpl((void*)o_OMSetRT, (void*)&I_OMSetRT, (void**)&t_OMSetRT, "OMSetRenderTargets");
    if (o_RSSetVP) InlineHookImpl((void*)o_RSSetVP, (void*)&I_RSSetVP, (void**)&t_RSSetVP, "RSSetViewports");
#if defined(FC2VR_TREE_FRAME_CAPTURE)
    if (g_vtDev) InlineHookImpl((*(void***)g_vtDev)[36], (void*)&I_ClearTreeDepth,
                               (void**)&t_ClearTreeDepth, "ClearDepthStencilView (tree capture)");
#endif
    if (g_vtDev) cbcap::Install(*(void***)g_vtDev);
    if (g_vtDev && g_cfg.profile) HookStateCounters(*(void***)g_vtDev);
    arms::SetBoneSink(&cbcap::NoteBones);
    arms::SetDiagnosticSink(&cbcap::CaptureActive,&cbcap::CaptureRecord);
}
// DLSS upscaling: the eyes render smaller than shown, so texture detail is picked one or more mip levels too blurry.
// While an eye renders, every pixel-shader sampler is swapped for a copy with MipLODBias += log2(render / output)
// (NVIDIA's DLSS guide); shadow-map comparison samplers and samplers without mips are left alone.
typedef void (STDMETHODCALLTYPE *PSSetSamplers_t)(ID3D10Device*, UINT, UINT, ID3D10SamplerState* const*);
typedef HRESULT (STDMETHODCALLTYPE *CreateSampler_t)(ID3D10Device*, const D3D10_SAMPLER_DESC*, ID3D10SamplerState**);
static PSSetSamplers_t o_PSSetSamplers = nullptr; static CreateSampler_t o_CreateSampler = nullptr;
static float g_lodBias = 0.0f;
struct SampMap { ID3D10SamplerState* src; ID3D10SamplerState* biased; };
static SampMap g_samp[512]; static int g_nSamp = 0;
static ID3D10SamplerState* BiasedSampler(ID3D10Device* d, ID3D10SamplerState* s) {
    if (!s) return s;
    uint32_t h = (uint32_t)(((uintptr_t)s >> 4) * 2654435761u) & 511;
    for (int i = 0; i < 512; ++i) { SampMap& m = g_samp[(h + i) & 511]; if (m.src == s) return m.biased ? m.biased : s; if (!m.src) break; }
    D3D10_SAMPLER_DESC sd; s->GetDesc(&sd);
    ID3D10SamplerState* b = nullptr;
    if (!(sd.Filter & 0x80) && sd.MaxLOD > sd.MinLOD) {
        sd.MipLODBias += g_lodBias;
        if (FAILED(o_CreateSampler(d, &sd, &b))) b = nullptr;
    }
    if (g_nSamp < 448) {
        for (int i = 0; i < 512; ++i) { SampMap& m = g_samp[(h + i) & 511]; if (!m.src) { s->AddRef(); m.src = s; m.biased = b; ++g_nSamp; break; } }
        static int logged = 0; if (logged < 1 && g_nSamp >= 8) { ++logged; LOG("DLSS upscaling: texture LOD bias %.2f on the eye render's samplers", g_lodBias); }
    } else if (b) { b->Release(); b = nullptr; }
    return b ? b : s;
}
static void STDMETHODCALLTYPE Hook_PSSetSamplers(ID3D10Device* d, UINT start, UINT n, ID3D10SamplerState* const* ss) {
    if (g_inEye && g_lodBias < 0 && ss && n && n <= 16) {
        ID3D10SamplerState* rep[16];
        for (UINT i = 0; i < n; ++i) rep[i] = BiasedSampler(d, ss[i]);
        o_PSSetSamplers(d, start, n, rep); return;
    }
    o_PSSetSamplers(d, start, n, ss);
}
// ---- v234 test 60: CPU work measurement (Profile=1 only). Per eye: time in the shadow renderer's caster culling,
// gathering and pass execution, and draws inside / outside the shadow passes. Per frame: device state calls by kind and
// how many of them repeat what is already bound (what a redundant-state filter could drop).
static double g_pwShT[2][3]; static long g_pwDraws[2][2]; static bool g_pwInShDraw = false;
enum { SC_VSCB, SC_PSSRV, SC_PSSH, SC_VSSH, SC_PSCB, SC_IL, SC_VB, SC_IB, SC_TOPO, SC_VSSRV, SC_BLEND, SC_DS, SC_RS, SC_N };
static const char* kScName[SC_N] = { "VSConstBuf", "PSTextures", "PSShader", "VSShader", "PSConstBuf", "InputLayout", "VertexBuf", "IndexBuf", "Topology", "VSTextures", "Blend", "DepthStencil", "Rasterizer" };
static long g_scCalls[SC_N], g_scSame[SC_N];
static void* g_scLast[SC_N][16];
static inline int PwEye() { return g_renderEye == 1 ? 1 : 0; }
static inline void PwDraw() { if (g_renderEye >= 0) ++g_pwDraws[PwEye()][g_pwInShDraw ? 1 : 0]; }
static inline void ScArr(int k, UINT start, UINT n, void* const* v) {
    ++g_scCalls[k]; bool same = start + n <= 16 && v;
    for (UINT i = 0; same && i < n; ++i) same = g_scLast[k][start + i] == v[i];
    if (same) ++g_scSame[k];
    if (v) for (UINT i = 0; i < n && start + i < 16; ++i) g_scLast[k][start + i] = v[i];
}
static inline void ScOne(int k, void* v) { ++g_scCalls[k]; if (g_scLast[k][0] == v) ++g_scSame[k]; g_scLast[k][0] = v; }
typedef void (STDMETHODCALLTYPE *SetArr_t)(ID3D10Device*, UINT, UINT, void* const*);
typedef void (STDMETHODCALLTYPE *SetOne_t)(ID3D10Device*, void*);
typedef void (STDMETHODCALLTYPE *SetVB_t)(ID3D10Device*, UINT, UINT, void* const*, const UINT*, const UINT*);
typedef void (STDMETHODCALLTYPE *SetIB_t)(ID3D10Device*, void*, UINT, UINT);
typedef void (STDMETHODCALLTYPE *SetTopo_t)(ID3D10Device*, UINT);
typedef void (STDMETHODCALLTYPE *SetBlend_t)(ID3D10Device*, void*, const FLOAT*, UINT);
typedef void (STDMETHODCALLTYPE *SetDS_t)(ID3D10Device*, void*, UINT);
static SetArr_t o_scVSCB, o_scPSSRV, o_scPSCB, o_scVSSRV; static SetOne_t o_scPSSH, o_scVSSH, o_scIL, o_scRS;
static SetVB_t o_scVB; static SetIB_t o_scIB; static SetTopo_t o_scTopo; static SetBlend_t o_scBlend; static SetDS_t o_scDS;
static void STDMETHODCALLTYPE Sc_VSCB(ID3D10Device* d, UINT s, UINT n, void* const* v) { ScArr(SC_VSCB, s, n, v); o_scVSCB(d, s, n, v); }
static void STDMETHODCALLTYPE Sc_PSSRV(ID3D10Device* d, UINT s, UINT n, void* const* v) { ScArr(SC_PSSRV, s, n, v); o_scPSSRV(d, s, n, v); }
static void STDMETHODCALLTYPE Sc_PSCB(ID3D10Device* d, UINT s, UINT n, void* const* v) { ScArr(SC_PSCB, s, n, v); o_scPSCB(d, s, n, v); }
static void STDMETHODCALLTYPE Sc_VSSRV(ID3D10Device* d, UINT s, UINT n, void* const* v) { ScArr(SC_VSSRV, s, n, v); o_scVSSRV(d, s, n, v); }
static void STDMETHODCALLTYPE Sc_PSSH(ID3D10Device* d, void* v) { ScOne(SC_PSSH, v); o_scPSSH(d, v); }
static void STDMETHODCALLTYPE Sc_VSSH(ID3D10Device* d, void* v) { ScOne(SC_VSSH, v); o_scVSSH(d, v); }
static void STDMETHODCALLTYPE Sc_IL(ID3D10Device* d, void* v) { ScOne(SC_IL, v); o_scIL(d, v); }
static void STDMETHODCALLTYPE Sc_RS(ID3D10Device* d, void* v) { ScOne(SC_RS, v); o_scRS(d, v); }
static void STDMETHODCALLTYPE Sc_VB(ID3D10Device* d, UINT s, UINT n, void* const* v, const UINT* st, const UINT* of) {
    ++g_scCalls[SC_VB]; bool same = s + n <= 8 && v && st && of;
    static UINT lastSt[8], lastOf[8];
    for (UINT i = 0; same && i < n; ++i) same = g_scLast[SC_VB][s + i] == v[i] && lastSt[s + i] == st[i] && lastOf[s + i] == of[i];
    if (same) ++g_scSame[SC_VB];
    if (v && st && of) for (UINT i = 0; i < n && s + i < 8; ++i) { g_scLast[SC_VB][s + i] = v[i]; lastSt[s + i] = st[i]; lastOf[s + i] = of[i]; }
    o_scVB(d, s, n, v, st, of); }
static void STDMETHODCALLTYPE Sc_IB(ID3D10Device* d, void* b, UINT f, UINT o) {
    static UINT lf, lo; ++g_scCalls[SC_IB]; if (g_scLast[SC_IB][0] == b && lf == f && lo == o) ++g_scSame[SC_IB]; g_scLast[SC_IB][0] = b; lf = f; lo = o; o_scIB(d, b, f, o); }
static void STDMETHODCALLTYPE Sc_Topo(ID3D10Device* d, UINT t) { ScOne(SC_TOPO, (void*)(uintptr_t)(t + 1)); o_scTopo(d, t); }
static void STDMETHODCALLTYPE Sc_Blend(ID3D10Device* d, void* b, const FLOAT* f, UINT m) {
    static FLOAT lf[4]; static UINT lm; ++g_scCalls[SC_BLEND];
    bool same = g_scLast[SC_BLEND][0] == b && lm == m && (!f || memcmp(lf, f, 16) == 0); if (same) ++g_scSame[SC_BLEND];
    g_scLast[SC_BLEND][0] = b; lm = m; if (f) memcpy(lf, f, 16); o_scBlend(d, b, f, m); }
static void STDMETHODCALLTYPE Sc_DS(ID3D10Device* d, void* s, UINT r) {
    static UINT lr; ++g_scCalls[SC_DS]; if (g_scLast[SC_DS][0] == s && lr == r) ++g_scSame[SC_DS]; g_scLast[SC_DS][0] = s; lr = r; o_scDS(d, s, r); }
static void HookStateCounters(void** vt) {   // vt: the device's own vtable; the implementations are hooked inline,
    static bool done = false; if (done) return; done = true;   // because the engine calls cached method pointers
    InlineHookImpl(vt[4], (void*)&Sc_PSSRV, (void**)&o_scPSSRV, "count PSSetShaderResources");
    InlineHookImpl(vt[5], (void*)&Sc_PSSH, (void**)&o_scPSSH, "count PSSetShader");
    InlineHookImpl(vt[10], (void*)&Sc_PSCB, (void**)&o_scPSCB, "count PSSetConstantBuffers");
    InlineHookImpl(vt[11], (void*)&Sc_IL, (void**)&o_scIL, "count IASetInputLayout");
    InlineHookImpl(vt[12], (void*)&Sc_VB, (void**)&o_scVB, "count IASetVertexBuffers");
    InlineHookImpl(vt[13], (void*)&Sc_IB, (void**)&o_scIB, "count IASetIndexBuffer");
    InlineHookImpl(vt[18], (void*)&Sc_Topo, (void**)&o_scTopo, "count IASetPrimitiveTopology");
    InlineHookImpl(vt[19], (void*)&Sc_VSSRV, (void**)&o_scVSSRV, "count VSSetShaderResources");
    InlineHookImpl(vt[25], (void*)&Sc_Blend, (void**)&o_scBlend, "count OMSetBlendState");
    InlineHookImpl(vt[26], (void*)&Sc_DS, (void**)&o_scDS, "count OMSetDepthStencilState");
    InlineHookImpl(vt[29], (void*)&Sc_RS, (void**)&o_scRS, "count RSSetState");
    LOG("perf: state call counters on (Profile=1; VS constant buffers / VS shader not counted)");
}
static void PerfWorkReport(int frames) {
    if (!g_cfg.profile || frames <= 0) return;
    const double k = 1.0 / frames;
    LOG("WORK per frame: eye0 shadows cull %.2f gather %.2f draw %.2f ms, draws %ld scene + %ld shadow | eye1 shadows cull %.2f gather %.2f draw %.2f ms, draws %ld scene + %ld shadow",
        g_pwShT[0][0] * k, g_pwShT[0][1] * k, g_pwShT[0][2] * k, (long)(g_pwDraws[0][0] * k), (long)(g_pwDraws[0][1] * k),
        g_pwShT[1][0] * k, g_pwShT[1][1] * k, g_pwShT[1][2] * k, (long)(g_pwDraws[1][0] * k), (long)(g_pwDraws[1][1] * k));
    char b[900]; int o = 0; long tc = 0, ts = 0;
    for (int i = 0; i < SC_N; ++i) { tc += g_scCalls[i]; ts += g_scSame[i]; o += snprintf(b + o, sizeof b - o, " %s %ld (%ld%% repeat)", kScName[i], (long)(g_scCalls[i] * k), g_scCalls[i] ? 100 * g_scSame[i] / g_scCalls[i] : 0); }
    LOG("STATE calls per frame: %ld total, %ld%% repeat what is bound |%s", (long)(tc * k), tc ? 100 * ts / tc : 0, b);
    memset(g_pwShT, 0, sizeof g_pwShT); memset(g_pwDraws, 0, sizeof g_pwDraws); memset(g_scCalls, 0, sizeof g_scCalls); memset(g_scSame, 0, sizeof g_scSame);
}
static void HookDeviceVtable(ID3D10Device* dev) {
    g_vtDev = dev;
    void** vt = *(void***)dev;
    DWORD old; VirtualProtect(&vt[71], 6 * 4, PAGE_EXECUTE_READWRITE, &old);
    o_CreateBuffer = (CreateBuffer_t)vt[71]; vt[71] = (void*)&Hook_CreateBuffer;
    cbcap::HookCreateVS(vt);
    cbcap::HookCreatePS(vt);
    { DWORD o2; VirtualProtect(&vt[8], 17 * 4, PAGE_EXECUTE_READWRITE, &o2);
      o_DrawIndexed = (DrawIndexed_t)vt[8]; vt[8] = (void*)&Hook_DrawIndexed;
      o_Draw = (Draw_t)vt[9]; vt[9] = (void*)&Hook_Draw;
      o_OMSetRT = (OMSetRT_t)vt[24]; vt[24] = (void*)&Hook_OMSetRT;
      o_DrawIdxInst = (DrawIdxInst_t)vt[14]; vt[14] = (void*)&Hook_DrawIdxInst;
      o_DrawInst = (DrawInst_t)vt[15]; vt[15] = (void*)&Hook_DrawInst;
      VirtualProtect(&vt[8], 17 * 4, o2, &o2); }
    o_RSSetVP = (RSSetVP_t)vt[30];
    { DWORD o3; VirtualProtect(&vt[6], 4, PAGE_EXECUTE_READWRITE, &o3); o_PSSetSamplers = (PSSetSamplers_t)vt[6]; vt[6] = (void*)&Hook_PSSetSamplers; VirtualProtect(&vt[6], 4, o3, &o3);
      VirtualProtect(&vt[86], 4, PAGE_EXECUTE_READWRITE, &o3); o_CreateSampler = (CreateSampler_t)vt[86]; VirtualProtect(&vt[86], 4, o3, &o3); }
    o_CreateTexture2D = (CreateTexture2D_t)vt[73]; vt[73] = (void*)&Hook_CreateTexture2D;
    o_CreateRTV = (CreateRTV_t)vt[76]; vt[76] = (void*)&Hook_CreateRTV;
    VirtualProtect(&vt[71], 6 * 4, old, &old);
    LOG("device vtable hooked (CreateTexture2D, CreateRenderTargetView)");
}
static int g_traceLeft = 0;   // event trace for a few frames
static void Trace(const char* ev) { hang::Mark(ev); if (g_traceLeft > 0) LogWrite("TRACE %-10s tid=%lu t=%.3f", ev, GetCurrentThreadId(), NowMs()); }
static double g_tPresentEnd = 0, g_tRFStart = 0, g_tHookStart = 0, g_tHookEnd = 0, g_tRFEnd = 0;
struct Sections { double sim = 0, rfPre = 0, hook = 0, rfPost = 0, mid = 0, present = 0; int n = 0; } g_sec;
static void SecReport() {
    Sections& s = g_sec; if (!s.n) return; double k = 1.0 / s.n;
    { static int rep = 0; if (!g_cfg.profile && rep++ % 30 != 0) { s = Sections{}; return; } }   // v225 release: every ~30 s unless Profile=1
    LOG("SECTIONS avg %d frames (ms): sim=%.2f rfPre=%.2f hook=%.2f rfPost=%.2f rfEnd->present=%.2f present=%.2f",
        s.n, s.sim * k, s.rfPre * k, s.hook * k, s.rfPost * k, s.mid * k, s.present * k);
    s = Sections{};
}
static void ProfReport() {
    Prof& p = g_prof; if (p.n == 0) return;
    double k = 1.0 / p.n;
    static int profRep = 0; const bool quiet = !g_cfg.profile && profRep++ % 30 != 0;   // v225 release: every ~30 s unless Profile=1
    if (!quiet) LOG("PROF avg over %d frames (ms): frame=%.2f wait=%.2f cams=%.2f eye0=%.2f eye1=%.2f copies+sync=%.2f end=%.2f present=%.2f | texCreates=%ld rtvCreates=%ld bufCreates=%ld (%.1f MB) tree calls=%ld rebuilds=%ld skipped=%ld treeMakes=%ld (in eye %ld, %.2f ms/frame) cacheHits=%ld nearProjEye=%ld uiBegins=%ld",
        p.n, p.frame * k, p.wait * k, p.cams * k, p.eye0 * k, p.eye1 * k, p.copies * k, p.end * k, p.present * k, g_texCreates, g_rtvCreates, g_bufCreates, g_bufBytes / 1048576.0, g_treeCalls, g_treeRebuilds, g_treeSkipped, g_treeMakes, g_treeMakesEye, g_treeMakeMs / p.n, g_treeCacheHits, g_nearProjEye, g_uiBegins);
    g_nearProjEye = 0; g_uiBegins = 0;
    g_treeMakeMs = 0;
    g_treeMakes = g_treeMakesEye = 0; g_treeCacheHits = 0;
    g_treeCalls = g_treeRebuilds = g_treeSkipped = 0;
    InterlockedExchange(&g_bufCreates, 0); g_bufBytes = 0;
    { static int rep = 0; if (g_cfg.profile && ++rep % 10 == 0) {
        std::sort(g_bufSites, g_bufSites + 128, [](const BufSite& a, const BufSite& b) { return a.n > b.n; });
        LogWrite("CreateBuffer sites over last ~900 frames:");
        for (int i = 0; i < 12 && g_bufSites[i].n; ++i) { auto& e = g_bufSites[i];
            LogWrite("  n=%u (%.1f/frame) avg=%u B usage=%d bind=%x  %08x <- %08x <- %08x <- %08x", e.n, e.n / 900.0, (unsigned)(e.bytes / e.n), e.usage, e.bind, e.c[0], e.c[1], e.c[2], e.c[3]); }
        memset(g_bufSites, 0, sizeof g_bufSites);
    } }
    InterlockedExchange(&g_texCreates, 0); InterlockedExchange(&g_rtvCreates, 0);
    {   // v234 test 54: before/after line for the end-of-frame handover (EndFrameWait, Ctrl+F11), about every 10 s
        static Prof acc; static int reps = 0;
        acc.frame += p.frame; acc.wait += p.wait; acc.eye0 += p.eye0; acc.eye1 += p.eye1; acc.end += p.end; acc.n += p.n;
        if (++reps >= 8 && acc.n) {
            double ho = 0, hoMax = 0; int hoN = 0; bool gpu = false; xr::HandoverStats(ho, hoMax, hoN, gpu);
            const double q = 1.0 / acc.n;
            DLOG("HANDOVER %s: frame %.2f ms, render thread busy %.2f ms (eye0 %.2f, eye1 %.2f, end %.2f), spare %.2f ms (xrWaitFrame) | handover wait %.2f ms (max %.2f)",
                gpu ? "GPU (no wait)" : "render thread waits", acc.frame * q, (acc.eye0 + acc.eye1 + acc.end) * q, acc.eye0 * q, acc.eye1 * q, acc.end * q, acc.wait * q, ho, hoMax);
            { double a = 0, am = 0; int af = 0, aw = 0;
              if (xr::FrameAheadStats(a, am, af, aw)) DLOG("FRAME AHEAD: waited for the previous frame's GPU work in %d of %d frames, avg %.2f ms (max %.2f)", aw, af, a, am); }
            PerfWorkReport(acc.n);
            acc = Prof{}; reps = 0;
        }
    }
    p = Prof{};
}

// ============================================================ hooks
typedef void (__fastcall *RenderViewport_t)(void*, void*, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t,
                                           uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
typedef void (__fastcall *Present_t)(void*, void*, int);
typedef void (__fastcall *RenderFrame_t)(void*);
static RenderFrame_t o_RenderFrame = nullptr;
// ---- Bouncing NPCs fix (same result as the "Fix Bouncing NPCs" mod, done in code instead of data files).
// That mod sets CCharacterPhysComponent.CharacterParams.bUseRigidBased (+0xC2) to 0 for every human in both
// worlds' entity libraries and keeps it 1 for animals - exactly the archetypes with bUpdateRotation (+0xC0) set.
// The controller factory at 0x10493CA0 tests [params+0xC2]; testing +0xC0 instead gives the same per-archetype
// result for every entity library (DLC included). It also limits the physics and job thread counts to 1.
typedef int (__fastcall *IdealThreads_t)(void*, void*, const char*);
static IdealThreads_t o_IdealThreads = nullptr;
static bool g_stereoOcclusionInstalled=false;
static bool g_geometryJobsInstalled=false;
static uintptr_t g_sceneSchedulerReturn=0;
static std::atomic<unsigned> g_sceneJobWorkers{0};
static uintptr_t VerifySceneSchedulerReturn() {
    namespace jobs=fc2vr::scene_jobs;
    if(!gameaddr::Verified())return 0;
    const auto layout=gameaddr::Detect()==gameaddr::Steam ? jobs::Steam : jobs::Gog;
    if(!g_base || g_base>UINT32_MAX-layout.nameRva)return 0;
    uint8_t code[14]{};char name[sizeof jobs::GeneralName]{};
    if(fc2vr::diagnostics::CopyReadable(g_base+layout.pushRva,code,sizeof code)!=sizeof code ||
       fc2vr::diagnostics::CopyReadable(g_base+layout.nameRva,name,sizeof name)!=sizeof name)return 0;
    return jobs::ConstructorReturn(g_base,layout,code,name);
}
static int __fastcall Hook_IdealThreads(void* self, void* edx, const char* name) {
    int n = o_IdealThreads(self, edx, name);
    auto jobs=[](int workers) {
        static std::once_flag reported;
        std::call_once(reported,[workers]{ jackalfix_vr::LogSettings(workers); });
        return workers;
    };
    if (g_cfg.npcFixJobThreads && g_sceneSchedulerReturn && name && !strcmp(name,fc2vr::scene_jobs::GeneralName)
        && reinterpret_cast<uintptr_t>(__builtin_return_address(0))==g_sceneSchedulerReturn) {
        if (!g_stereoOcclusionInstalled && !(jackalfix_vr::autoJobs && jackalfix_vr::EnabledUtilisation())) {
            g_sceneJobWorkers.store(1,std::memory_order_relaxed);
            LOG("thread count %s: %d -> 1 (NPC fix)",name,n);
            return jobs(1);
        }
        SYSTEM_INFO system{};
        GetSystemInfo(&system);
        unsigned available=system.dwNumberOfProcessors;
        DWORD_PTR processMask=0,systemMask=0;
        if (GetProcessAffinityMask(GetCurrentProcess(),&processMask,&systemMask) && processMask)
            available=unsigned(__builtin_popcountll(processMask));
        const unsigned workers=g_stereoOcclusionInstalled ? (available>4 ? 4 : (std::max)(1u,available/2)) :
            static_cast<unsigned>((std::max)(n,std::clamp(static_cast<int>(available)-2,1,6)));
        g_sceneJobWorkers.store(workers,std::memory_order_relaxed);
        LOG("stereo occlusion: native scheduler created with %u general workers",workers);
        return jobs(static_cast<int>(workers));
    }
    // the physics threads are what the bouncing-NPC fix needs limited; the job threads run the scene culling (shadow
    // cascades, visibility) - with one job thread the render thread ends up doing most of it itself (NpcFixJobThreads)
    if (name && !strcmp(name,"PHYSIC_THREADS")) {
        const auto selected=jackalfix_vr::nativePhysics ? n : 1;
        LOG("thread count %s: %d -> %d",name,n,selected);
        return selected;
    }
    if (name && !strcmp(name,"JOB_THREADS") && jackalfix_vr::autoJobs && jackalfix_vr::EnabledUtilisation()) {
        DWORD_PTR process{}, system{};
        SYSTEM_INFO fallback{};
        GetSystemInfo(&fallback);
        const int available=GetProcessAffinityMask(GetCurrentProcess(),&process,&system) && process ?
            __builtin_popcountll(process) : static_cast<int>(fallback.dwNumberOfProcessors);
        const int selected=(std::max)(n,std::clamp(available-2,1,6));
        LOG("thread count %s: %d -> %d (Jackal Fix policy)",name,n,selected);
        return jobs(selected);
    }
    if (name && g_cfg.npcFixJobThreads && !strcmp(name,"JOB_THREADS")) {
        LOG("thread count %s: %d -> 1 (legacy policy)",name,n);
        return jobs(1);
    }
    if (name && !strcmp(name, "JOB_THREADS")) {
        LOG("thread count %s: %d (left to the game)", name, n);
        return jobs(n);
    }
    return n;
}
// ---- Developer console (same patch as Far Cry 2 Multi Fixer's "devmodeon"): the console command dispatcher call at
// 0x1029741B -> 0x10291D70 (thiscall, arg = std::string) is redirected; "devmodeon"/"devmodeoff" set the dev-mode byte at
// this+0x68, which unlocks commands such as domino_<weapon>, cheat_GodMode, env_hour. DevConsole=2 turns it on at once.
typedef char (__fastcall *ConsoleCmd_t)(void*, void*, uint8_t*);
static ConsoleCmd_t o_ConsoleCmd = nullptr;
static char __fastcall Hook_ConsoleCmd(void* self, void* edx, uint8_t* str) {
    if (self && str) {
        const char* s = *(uint32_t*)(str + 0x18) < 0x10 ? (const char*)(str + 4) : *(const char**)(str + 4);
        if (s) {
            if (!_stricmp(s, "devmodeon")) { *((uint8_t*)self + 0x68) = 1; LOG("console: dev mode on"); }
            else if (!_stricmp(s, "devmodeoff")) { *((uint8_t*)self + 0x68) = 0; LOG("console: dev mode off"); }
            else if (g_cfg.devConsole >= 2) *((uint8_t*)self + 0x68) = 1;
            char reply[160];
            if(arms::WeaponTestCommand(s,*((uint8_t*)self+0x68)!=0,reply,sizeof reply)) {ShowToast(reply);return 1;}
        }
    }
    return o_ConsoleCmd(self, edx, str);
}
// ============================================================ v234 game content fixes
// Bonus content the retail and Steam releases ship but leave locked, and the Jackal tape bug from patch 1.03. All in
// memory (Dunia.dll on disk is untouched); each checks the game's bytes first and is skipped if they differ.
//  - Predecessor missions (7 "Intel" missions from the anonymous caller): gated by a partner / pre-order key check.
//    GOG (retail 1.03) asks HKCU\Software\Ubisoft\Far Cry 2\PartnerKey1 / PartnerKey2 == 1; the Steam (Fortune's)
//    build asks its UniqueKey manager for key 1000 instead. Steam 0x100488B0 / GOG 0x10048900, one argument (the key
//    number), ret 4, true in AL. Our hook answers yes for this check only (the game's other key checks are untouched).
//  - Bonus machetes (Options > Game > Machete Type: Primitive, Homemade): HKCU\...\MachetesKey == 1.
//    Steam 0x100488D0 / GOG 0x100489A0, no arguments, true in AL. Our hook answers yes.
//  - Jackal tapes: picking up a tape walks the list of 17 tapes (0x78 bytes each, +0x74 taken, +0x75 from the first
//    map) for the first untaken tape of the current map. Since 1.03 a taken tape falls through to the map test, so on
//    the second map tape #9 "Stealing Boots" plays again and again and the later tapes are never marked. The jump
//    taken by an already-taken tape (Steam 0x1074E464 / GOG 0x10740F54: jne +0Ah) is pointed at the "next tape" step
//    (+14h). (Problem analysed publicly by FoxAhead; this is our own implementation.)
static int s_partnerAsks = 0, s_macheteAsks = 0;
static uint32_t __stdcall Hook_PartnerKey(int key) {
    if (s_partnerAsks++ < 4) LOG("game fixes: partner content key %d asked - unlocked (predecessor missions)", key);
    return 1;
}
static uint32_t Hook_MachetesKey() {
    if (s_macheteAsks++ < 2) LOG("game fixes: bonus machetes asked - unlocked");
    return 1;
}
static bool PatchByte(uintptr_t at, const uint8_t* expect, size_t n, size_t index, uint8_t value) {
    if (!at) return false;
    uint8_t* p = (uint8_t*)at;
    if (p[index] == value && memcmp(p, expect, index) == 0 && memcmp(p + index + 1, expect + index + 1, n - index - 1) == 0) return true;   // already fixed (patched DLL)
    if (memcmp(p, expect, n) != 0) { LOG("patch %08x: unexpected bytes %02x %02x %02x %02x %02x %02x", (unsigned)at, p[0], p[1], p[2], p[3], p[4], p[5]); return false; }
    DWORD old; VirtualProtect(p + index, 1, PAGE_EXECUTE_READWRITE, &old);
    p[index] = value;
    VirtualProtect(p + index, 1, old, &old); FlushInstructionCache(GetCurrentProcess(), p + index, 1);
    return true;
}
// v234: malaria. The player's malaria component update (Steam 0x106A9130 / GOG 0x1069B820, thiscall, float dt) is called
// from one site (Steam 0x106A94B0 / GOG 0x1069BBA0). Its fields: +0xE8 CurrentAttackType (0 = no attack), +0xEC
// CurrentNbOfAttack, +0xF0 RemainingPills (4 = the game's own "unlimited pills" mode, set by its SetUnlimitedPills event),
// +0xF4 TimeSinceLastAttack (counts up; the warning and the attack fire when it passes +0x104 (first) / +0x10C (later)).
// MalariaAttacks=0 holds that clock at 0 between attacks, so no timed attack (or its warning) ever starts; scripted
// story attacks are left alone. UnlimitedPills=1 keeps the pill count in the unlimited mode.
typedef void (__fastcall *MalariaUpd_t)(uint8_t* comp, void* edx, float dt);
static MalariaUpd_t o_MalariaUpd = nullptr;
static std::atomic<bool> s_noMalaria{false},s_pillsUnlimited{false};
static void __fastcall Hook_MalariaUpd(uint8_t* comp, void* edx, float dt) {
    if (comp && !IsBadWritePtr(comp + 0xE8, 0x10)) {
        static int nl = 0;
        if (s_noMalaria && *(int*)(comp + 0xE8) == 0) {
            float& since = *(float*)(comp + 0xF4);
            if (since != 0.0f && nl < 3) { ++nl; LOG("game fixes: malaria clock held at 0 (was %.0f s; first attack at %.0f s, later every %.0f s)", since, *(float*)(comp + 0x104), *(float*)(comp + 0x10C)); }
            since = 0.0f;
        }
        static fc2vr::SettingLease<int,1> pills;
        pills.Apply(reinterpret_cast<uintptr_t>(comp),(int*)(comp+0xF0),s_pillsUnlimited.load(),{4});
    }
    o_MalariaUpd(comp, edx, dt);
}
// v234 test 56: the game makes its DXGI factory with CreateDXGIFactory (DXGI 1.0), and a D3D10.1 device on a DXGI 1.0
// adapter cannot create or open keyed-mutex textures (E_INVALIDARG), which the GPU frame handover needs. The device
// setup's "call [CreateDXGIFactory]" (Steam 0x1042167D, 6 bytes) becomes a call to this: a DXGI 1.1 factory, handed out
// through the interface the game asked for (IDXGIFactory1 is an IDXGIFactory). Falls back to the game's own call.
typedef HRESULT (WINAPI *CreateFactory_t)(REFIID, void**);
static CreateFactory_t* g_gameCreateFactory = nullptr;
// v234 test 57: DXVK trial (ini Dxvk=1). DXVK's 32-bit dxgi.dll + d3d11.dll from bin\dxvk\ (loaded by full path when
// the game makes its factory, not under the loader lock). The factory and the D3D10.1 device come from DXVK: the device is
// made the way DXVK's own d3d10core does it (D3D11CoreCreateDevice on a DXVK adapter, then its ID3D10Device1). Windows'
// d3d10_1.dll would never reach DXVK on its own (it uses the system D3D10.1 core).
static bool g_dxvkWanted = false, g_dxvkOn = false;
static HMODULE g_dxvkDxgi = nullptr, g_dxvkD3d11 = nullptr;
static bool DxvkLoad() {
    if (g_dxvkDxgi && g_dxvkD3d11) return true;
    {   // bin\dxvk\dxvk.conf (if present) is DXVK's config, e.g. dxgi.hideNvidiaGpu = False so the game sees the real GPU
        char cf[MAX_PATH]; snprintf(cf, MAX_PATH, "%sdxvk\\dxvk.conf", g_dir);
        if (GetFileAttributesA(cf) != INVALID_FILE_ATTRIBUTES) { SetEnvironmentVariableA("DXVK_CONFIG_FILE", cf); LOG("DXVK: config %s", cf); }
    }
    char p1[MAX_PATH], p2[MAX_PATH];
    snprintf(p1, MAX_PATH, "%sdxvk\\dxgi.dll", g_dir); snprintf(p2, MAX_PATH, "%sdxvk\\d3d11.dll", g_dir);
    g_dxvkDxgi = LoadLibraryExA(p1, nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    g_dxvkD3d11 = g_dxvkDxgi ? LoadLibraryExA(p2, nullptr, LOAD_WITH_ALTERED_SEARCH_PATH) : nullptr;
    LOG("DXVK: %s -> %p, %s -> %p (error %lu)", p1, (void*)g_dxvkDxgi, p2, (void*)g_dxvkD3d11, GetLastError());
    return g_dxvkDxgi && g_dxvkD3d11;
}
static HRESULT WINAPI Hook_CreateDXGIFactory(REFIID riid, void** out) {
    const ULONGLONG started=GetTickCount64();
    LOG("startup-148: entered game DXGI factory creation");
    if (g_dxvkWanted && DxvkLoad()) {
        CreateFactory_t f = (CreateFactory_t)GetProcAddress(g_dxvkDxgi, "CreateDXGIFactory1");
        HRESULT hr = f ? f(riid, out) : E_NOINTERFACE;
        LOG("DXVK: game factory made by DXVK hr=%08lx", (unsigned long)hr);
        if (SUCCEEDED(hr)) { g_dxvkOn = true; return hr; }
    }
    IDXGIFactory1* f1 = nullptr;
    HRESULT hr = CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&f1);
    if (SUCCEEDED(hr) && f1) { hr = f1->QueryInterface(riid, out); f1->Release(); }
    LOG("DXGI: game factory made as DXGI 1.1 (for the GPU frame handover) hr=%08lx elapsed=%llu ms", (unsigned long)hr,GetTickCount64()-started);
    if (SUCCEEDED(hr)) return hr;
    return (g_gameCreateFactory && *g_gameCreateFactory) ? (*g_gameCreateFactory)(riid, out) : hr;
}
typedef HRESULT (WINAPI *CreateDevice1_t)(IDXGIAdapter*, UINT, HMODULE, UINT, UINT, UINT, ID3D10Device1**);
static CreateDevice1_t* g_gameCreateDevice1 = nullptr;
static HRESULT WINAPI Hook_D3D10CreateDevice1(IDXGIAdapter* ad, UINT type, HMODULE sw, UINT flags, UINT level, UINT sdk, ID3D10Device1** out) {
    if (g_dxvkOn && ad) {
        typedef HRESULT (WINAPI *Core_t)(IDXGIFactory*, IDXGIAdapter*, UINT, HMODULE, UINT, const UINT*, UINT, UINT, ID3D11Device**, UINT*);
        Core_t core = (Core_t)GetProcAddress(g_dxvkD3d11, "D3D11CoreCreateDevice");
        IDXGIFactory* fac = nullptr; ad->GetParent(__uuidof(IDXGIFactory), (void**)&fac);
        ID3D11Device* d11 = nullptr; const UINT fl = level;
        HRESULT hr = core ? core(fac, ad, 0 /* D3D_DRIVER_TYPE_UNKNOWN */, nullptr, flags, &fl, 1, 7 /* D3D11_SDK_VERSION */, &d11, nullptr) : E_NOINTERFACE;
        if (fac) fac->Release();
        if (SUCCEEDED(hr) && d11) {
            ID3D10Multithread* mt = nullptr;
            if (SUCCEEDED(d11->QueryInterface(__uuidof(ID3D10Multithread), (void**)&mt)) && mt) { mt->SetMultithreadProtected(!(flags & D3D10_CREATE_DEVICE_SINGLETHREADED)); mt->Release(); }
            struct IDxvkDev : IUnknown { virtual void STDMETHODCALLTYPE SetAPIVersion(UINT) = 0; virtual UINT STDMETHODCALLTYPE GetAPIVersion() = 0; };
            static const GUID g1 = { 0x92a5d77b, 0xb6e1, 0x420a, { 0xb2, 0x60, 0xfd, 0xf7, 0x01, 0x27, 0x28, 0x27 } };
            static const GUID g2 = { 0x92a5d77b, 0xb6e1, 0x420a, { 0xb2, 0x60, 0xfd, 0xd7, 0x01, 0x27, 0x28, 0x27 } };
            IDxvkDev* dv = nullptr;
            if ((SUCCEEDED(d11->QueryInterface(g1, (void**)&dv)) || SUCCEEDED(d11->QueryInterface(g2, (void**)&dv))) && dv) { dv->SetAPIVersion(10); dv->Release(); }
            else LOG("DXVK: no API version interface");
            hr = d11->QueryInterface(__uuidof(ID3D10Device1), (void**)out);
            d11->Release();
        }
        LOG("DXVK: D3D10.1 device (flags %x, level %x) made by DXVK hr=%08lx", flags, level, (unsigned long)hr);
        if (SUCCEEDED(hr)) return hr;
        LOG("DXVK: falling back to the system D3D10.1 device");
    }
    return (g_gameCreateDevice1 && *g_gameCreateDevice1) ? (*g_gameCreateDevice1)(ad, type, sw, flags, level, sdk, out) : E_FAIL;
}
static bool PatchFactoryCall() {
    uint8_t* p = (uint8_t*)A(0x1042167D);
    if (!p || p[0] != 0xFF || p[1] != 0x15) { LOG("DXGI 1.1 factory patch: unexpected bytes - skipped"); return false; }
    g_gameCreateFactory = *(CreateFactory_t**)(p + 2);
    DWORD old; VirtualProtect(p, 6, PAGE_EXECUTE_READWRITE, &old);
    p[0] = 0xE8; *(int32_t*)(p + 1) = (int32_t)((uintptr_t)&Hook_CreateDXGIFactory - (uintptr_t)(p + 5)); p[5] = 0x90;
    VirtualProtect(p, 6, old, &old); FlushInstructionCache(GetCurrentProcess(), p, 6);
    if (g_dxvkWanted) {   // "mov eax,[D3D10CreateDevice1]" (Steam 0x104216E4) -> "mov eax,Hook_D3D10CreateDevice1"
        uint8_t* q = (uint8_t*)A(0x104216E4);
        if (!q || q[0] != 0xA1) { LOG("DXVK: device patch: unexpected bytes - DXVK off"); g_dxvkWanted = false; return true; }
        g_gameCreateDevice1 = *(CreateDevice1_t**)(q + 1);
        VirtualProtect(q, 5, PAGE_EXECUTE_READWRITE, &old);
        q[0] = 0xB8; *(uint32_t*)(q + 1) = (uint32_t)(uintptr_t)&Hook_D3D10CreateDevice1;
        VirtualProtect(q, 5, old, &old); FlushInstructionCache(GetCurrentProcess(), q, 5);
        LOG("DXVK trial on: device creation patched");
    }
    return true;
}
// v234 test 62: the engine's dynamic buffer allocator (Steam 0x10380xxx) checks every freshly mapped D3D buffer pointer
// with IsBadWritePtr (call at Steam 0x1038110E / GOG 0x1037311E). That probes every page of the mapped GPU memory by
// reading and writing it back - reads from write-combined GPU memory are slow - about 0.4 ms per VR frame on an RTX 5090
// (profiler: KERNEL32!IsBadWritePtr in both eyes). A pointer returned by a successful Map is always writable for the
// mapped size, so only a null pointer is "bad". FastMapCheck=0 keeps the game's check.
static BOOL WINAPI FastIsBadWritePtr(void* p, UINT_PTR n) { return p == nullptr && n != 0; }
static void PatchMapCheck() {
    uint8_t* p = (uint8_t*)A(0x1038110E);
    if (!p || p[0] != 0xFF || p[1] != 0x15) { LOG("fast map check: unexpected bytes - not patched"); return; }
    DWORD old; VirtualProtect(p, 6, PAGE_EXECUTE_READWRITE, &old);
    p[0] = 0xE8; *(int32_t*)(p + 1) = (int32_t)((uintptr_t)&FastIsBadWritePtr - (uintptr_t)(p + 5)); p[5] = 0x90;
    VirtualProtect(p, 6, old, &old); FlushInstructionCache(GetCurrentProcess(), p, 6);
    LOG("fast map check: on (the buffer allocator's IsBadWritePtr probe replaced)");
}
// v234: indestructible buggy / hang glider (optional). Every health loss of a vehicle goes through
// CVehiclePhysComponent::ApplyHealthDamage (Steam 0x10067170, thiscall phys, float dmg, ret 4); explosions through the
// engine's explosion trigger 0x10107BF0 (ret 4) and explode 0x101075F0 (ret 8, also run by explosion events); engine
// death 0x10107B00. For a protected vehicle these return at once. Vehicle: entity -> CVehicle (0x1007F440, ecx = entity);
// CVehicle+0x14 vehicle type (2 = paraglider); buggy = colour index (Implementation +0x1DC) 1-4, 27 or 34.
typedef void* (__fastcall *GetVehicle_t)(void* ent, void* edx);
static std::atomic<bool> s_protBuggy{false},s_protGlider{false},s_protAtv{false}; static float g_vehMaxHealth = -1;
static uint8_t* VehEntFromPhys(uint8_t* phys) {
    if (!phys || IsBadReadPtr(phys + 8, 4)) return nullptr; uint8_t* h = *(uint8_t**)(phys + 8);
    if (!h || IsBadReadPtr(h + 0xC, 4)) return nullptr; return *(uint8_t**)(h + 0xC);
}
static uint8_t* VehEntFromEngine(uint8_t* eng) {
    if (!eng || IsBadReadPtr(eng + 4, 4)) return nullptr; return VehEntFromPhys(*(uint8_t**)(eng + 4));
}
static bool VehProtected(uint8_t* ent, const char* why) {
    if (!ent || IsBadReadPtr(ent, 0x10)) return false;
    uint8_t* veh = (uint8_t*)((GetVehicle_t)A(0x1007F440))(ent, nullptr);
    if ((uintptr_t)veh < 0x10000 || IsBadReadPtr(veh + 0x10, 8)) return false;   // no vehicle (the lookup returns a small offset of null)
    int type = *(int*)(veh + 0x14); uint8_t* impl = *(uint8_t**)(veh + 0x10);
    int colour = impl && !IsBadReadPtr(impl + 0x1DC, 4) ? *(int*)(impl + 0x1DC) : -1;
    int anim = impl && !IsBadReadPtr(impl + 4, 4) ? *(int*)(impl + 4) : -1;   // iAnimVehicleType (rider animation set)
    int cmin = impl && !IsBadReadPtr(impl + 0x1E0, 8) ? *(int*)(impl + 0x1E0) : -1, cmax = impl && !IsBadReadPtr(impl + 0x1E4, 4) ? *(int*)(impl + 0x1E4) : -1;
    bool glider = type == 2, buggy = colour == 1 || colour == 2 || colour == 3 || colour == 4 || colour == 27 || colour == 34;
    bool atv = !glider && anim == 5;   // Fortune's Pack ATV: its own rider animation type (5), 1800 max health
    bool prot = (glider && s_protGlider) || (buggy && s_protBuggy) || (atv && s_protAtv);
    static void* seen[48]; static int nSeen = 0; bool known = false;
    for (int i = 0; i < nSeen; ++i) if (seen[i] == ent) { known = true; break; }
    if (!known && nSeen < 48) { seen[nSeen++] = ent; LOG("vehicles: %s on vehicle %p: type %d colour %d (random %d-%d) anim type %d max health %.0f -> %s%s", why, (void*)ent, type, colour, cmin, cmax, anim, g_vehMaxHealth, glider ? "hang glider" : buggy ? "buggy" : atv ? "ATV" : "other", prot ? " (protected)" : ""); }
    return prot;
}
void VehDescribe(void* ent) { VehProtected((uint8_t*)ent, "offered to get on"); }   // called by the use diagnostics
typedef void (__fastcall *VehDmg_t)(uint8_t* phys, void* edx, float dmg);
typedef void (__fastcall *VehBoom_t)(uint8_t* eng, void* edx, int a);
typedef void (__fastcall *VehExplode_t)(uint8_t* eng, void* edx, int a, int b);
typedef void (__fastcall *VehKill_t)(uint8_t* eng, void* edx);
static VehDmg_t o_VehDmg; static VehBoom_t o_VehBoom; static VehExplode_t o_VehExplode; static VehKill_t o_VehKill;
static void __fastcall Hook_VehDmg(uint8_t* phys, void* edx, float dmg) {
    g_vehMaxHealth = phys && !IsBadReadPtr(phys + 0x88, 4) ? *(float*)(phys + 0x88) : -1;
    bool prot = VehProtected(VehEntFromPhys(phys), "damage"); g_vehMaxHealth = -1;
    if (prot) return;
    o_VehDmg(phys, edx, dmg);
}
static void __fastcall Hook_VehBoom(uint8_t* eng, void* edx, int a) { if (VehProtected(VehEntFromEngine(eng), "explosion")) return; o_VehBoom(eng, edx, a); }
static void __fastcall Hook_VehExplode(uint8_t* eng, void* edx, int a, int b) { if (VehProtected(VehEntFromEngine(eng), "explode")) return; o_VehExplode(eng, edx, a, b); }
static void __fastcall Hook_VehKill(uint8_t* eng, void* edx) { if (VehProtected(VehEntFromEngine(eng), "engine kill")) return; o_VehKill(eng, edx); }
static void InstallGameFixes() {
    const bool gog = gameaddr::Detect() == gameaddr::GOG;
    void* unused = nullptr;
    if (IniF("PredecessorMissions", 1) != 0) {
        static const uint8_t steamPro[8] = { 0xC7, 0x44, 0x24, 0x04, 0xE8, 0x03, 0x00, 0x00 };   // mov dword [esp+4],1000 (key id)
        static const uint8_t gogPro[6] = { 0x81, 0xEC, 0x10, 0x01, 0x00, 0x00 };                // sub esp,110h
        bool ok = gog ? PatchJmpN(A(0x100488B0), gogPro, 6, (void*)&Hook_PartnerKey, &unused)
                      : PatchJmpN(A(0x100488B0), steamPro, 8, (void*)&Hook_PartnerKey, &unused);
        LOG("game fixes: predecessor missions unlock %s", ok ? "on" : "not applied");
    } else LOG("game fixes: predecessor missions unlock off (PredecessorMissions=0)");
    if (IniF("BonusMachetes", 1) != 0) {
        static const uint8_t pro[8] = { 0x83, 0xEC, 0x10, 0x53, 0x8D, 0x44, 0x24, 0x08 };     // sub esp,10h; push ebx; lea eax,[esp+8]
        bool ok = PatchJmpN(A(0x100488D0), pro, 8, (void*)&Hook_MachetesKey, &unused);
        LOG("game fixes: bonus machetes unlock %s", ok ? "on" : "not applied");
    } else LOG("game fixes: bonus machetes unlock off (BonusMachetes=0)");
    {
        static const uint8_t site[6] = { 0x75, 0x0A, 0x3B, 0xCA, 0x75, 0x0A };   // jne +0A (taken); cmp ecx,edx; jne +0A
        uintptr_t at = A(0x1074E465); bool ok = at && PatchByte(at - 1, site, 6, 1, 0x14);
        LOG("game fixes: Jackal tape fix %s", ok ? "on" : "not applied");
    }
    s_noMalaria = IniF("MalariaAttacks", 1) == 0; s_pillsUnlimited = IniF("UnlimitedPills", 0) != 0;
    if (gameaddr::Verified()) {
        bool ok = native_call::Redirect(A(0x106A94B0), A(0x106A9130), (void*)&Hook_MalariaUpd, (void**)&o_MalariaUpd);
        g_notebookMalariaReady.store(ok);
        LOG("game fixes: malaria - timed attacks %s, unlimited pills %s (%s)", s_noMalaria ? "off" : "on", s_pillsUnlimited ? "on" : "off", ok ? "applied" : "not applied");
    }
    s_protBuggy = IniF("IndestructibleBuggy", 0) != 0; s_protGlider = IniF("IndestructibleGlider", 0) != 0; s_protAtv = IniF("IndestructibleATV", 0) != 0;
    if (gameaddr::Verified()) {
        static const uint8_t pDmg[7] = { 0x80, 0xB9, 0x02, 0x01, 0x00, 0x00, 0x00 }, pBoom[6] = { 0x83, 0xEC, 0x54, 0x56, 0x8B, 0xF1 },
                             pExp[6] = { 0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF0 }, pKill[9] = { 0x56, 0x8B, 0xF1, 0x8B, 0x86, 0x18, 0x01, 0x00, 0x00 };
        bool a = PatchJmpN(A(0x10067170), pDmg, 7, (void*)&Hook_VehDmg, (void**)&o_VehDmg);
        bool b = PatchJmpN(A(0x10107BF0), pBoom, 6, (void*)&Hook_VehBoom, (void**)&o_VehBoom);
        bool c = PatchJmpN(A(0x101075F0), pExp, 6, (void*)&Hook_VehExplode, (void**)&o_VehExplode);
        bool d = PatchJmpN(A(0x10107B00), pKill, 9, (void*)&Hook_VehKill, (void**)&o_VehKill);
        g_notebookVehicleReady.store(a && b && c && d);
        LOG("game fixes: indestructible buggy %s, hang glider %s, ATV %s (damage %d, explosion %d/%d, engine kill %d)", s_protBuggy ? "on" : "off", s_protGlider ? "on" : "off", s_protAtv ? "on" : "off", a, b, c, d);
    }
}
static void InstallDevConsole() {
    if (!g_cfg.devConsole) return;
    uint8_t* site = (uint8_t*)A(0x1029741B);
    uintptr_t target = A(0x10291D70);
    if (site[0] != 0xE8 || (uintptr_t)(site + 5) + *(int32_t*)(site + 1) != target) { LOG("dev console: unexpected call site, not applied"); return; }
    o_ConsoleCmd = (ConsoleCmd_t)target;
    DWORD old; VirtualProtect(site, 5, PAGE_EXECUTE_READWRITE, &old);
    *(int32_t*)(site + 1) = (int32_t)((uintptr_t)&Hook_ConsoleCmd - (uintptr_t)(site + 5));
    VirtualProtect(site, 5, old, &old); FlushInstructionCache(GetCurrentProcess(), site, 5);
    LOG("dev console: devmodeon/devmodeoff enabled%s", g_cfg.devConsole >= 2 ? " (dev mode on with any command)" : "");
}
// Water reflection camera. The planar water reflection (WaterReflectionRenderer, 0x103A8640) copies the viewport's
// culling camera and rebuilds its projection from the scalar FOV/aspect. Cull mode 1 gives that camera the game's flat
// FOV for LOD, so the reflection only covered the middle of the VR view (streaks at the sides, reflections lost when
// looking up/down). The copy is redirected here and gets the wide VR values back; everything else keeps the flat ones.
static volatile bool g_reflWide = false; static float g_reflFov = 0, g_reflAsp = 0; static int g_reflLogged = 0;
static float g_waterFov = 0, g_waterAsp = 0;
typedef void* (__fastcall *CamCopy_t)(void* self, void* edx, void* src);
static void* __fastcall Hook_ReflCamCopy(void* self, void* edx, void* src) {
    void* r = ((CamCopy_t)A(0x1039FEA0))(self, edx, src);
    if (g_reflWide && g_reflFov > 0) {
        uint8_t* c = (uint8_t*)self;
        const bool shadow=(uintptr_t)__builtin_return_address(0)==A(0x103AE09D);
        const float fov=shadow ? g_reflFov : g_waterFov, aspect=shadow ? g_reflAsp : g_waterAsp;
        if (g_reflLogged < 4) { ++g_reflLogged; LOG("%s camera copy: fov %.3f aspect %.3f -> %.3f %.3f", shadow ? "sun shadow" : "water reflection", F<float>(c, 0x228), F<float>(c, 0x18), fov, aspect); }
        F<float>(c, 0x228) = fov; F<float>(c, 0x18) = aspect;   // cam::Fov / cam::Aspect (rebuilt by the caller)
    }
    return r;
}
// Sun shadow cascades (ShadowRenderer 0x103AE000): the caster-culling camera is another copy of the culling camera
// (0x103AE098), and the cascade split spheres (0x103AD0D0) are fitted from a FOV value and the culling camera's
// aspect. With the flat values the cascades only covered the middle of the VR view, so shadows vanished at the edges.
// The cascades are fitted to slices of the view frustum by depth (distance along the view direction), so a far point
// at the side of the wide VR view is still inside the last cascade but drops out of it once it is looked at directly:
// distant shadows (cliffs, rocks) came and went while turning the head. The last cascade's range is stretched by
// ShadowFarScale (about 1 / cos of the half view angle) so it reaches as far straight ahead as it does at the edges.
static bool g_shadowFarOn = false;  // initialized from ShadowExpanded at graphics setup
static V3 g_reloadSun{};
static void ToggleShadowCoverage(const char* source) {
    if (!g_cfg.shadowFix) { ShowToast("Shadow test unavailable: fix disabled"); LOG("shadow-test-8: rejected (%s), ShadowFix=0", source); return; }
    g_shadowFarOn = !g_shadowFarOn;
    g_cfg.shadowExpanded=g_shadowFarOn?1:0;
    ObserveNotebookSetting(notebook::Id::ShadowExpanded,float(g_cfg.shadowExpanded));
    LOG("shadow-test-8: mode=%s source=%s farScale=%.2f radialScale=%.2f mapSize=%d shared=%d (shadows remain enabled)",
        g_shadowFarOn ? "EXPANDED" : "REDUCED", source,
        g_shadowFarOn ? g_cfg.shadowFarScale : 1.0f, g_shadowFarOn ? g_cfg.shadowRadial : 0.0f,
        g_cfg.shadowMapSize, g_cfg.shareShadows);
    ShowToast(g_shadowFarOn ? "Shadows: EXPANDED range" : "Shadows: REDUCED range");
    xr::Haptic(0, 0.65f, 0.18f);
}
typedef void (__cdecl *CascadeFit_t)(float*, float*, int, int, float*, float*, int, void*);
static void __cdecl Hook_CascadeFit(float* a1, float* a2, int a3, int cam, float* fov, float* ranges, int a7, void* a8) {
    // The shadow renderer supplies the sun vector in its caller frame.
    const uint8_t* caller=(const uint8_t*)&a1+32;
    if(!IsBadReadPtr(caller+0x3c,12)) {
        V3 light;memcpy(&light,caller+0x3c,12);
        const float length=Dot(light,light);
        if(length>.81f && length<1.21f && fabsf(light.z)<.999f)
            g_reloadSun=light*(light.z<0?-1.f:1.f);
    }
    if (!g_reflWide || g_reflFov <= 0 || !cam) { ((CascadeFit_t)A(0x103AD0D0))(a1, a2, a3, cam, fov, ranges, a7, a8); return; }
    static int logged = 0;
    float r[4] = { 0, 0, 0, 0 }; float* useR = ranges;
    if (ranges && !IsBadReadPtr(ranges, 12)) {
        r[0] = ranges[0]; r[1] = ranges[1]; r[2] = ranges[2];
        if (g_cfg.shadowFarScale > 1.0f && g_shadowFarOn) { r[2] *= g_cfg.shadowFarScale; useR = r; }
    }
    if (logged < 2) { ++logged; LOG("sun shadow cascades: fov %.3f aspect %.3f -> %.3f %.3f, ranges %.1f %.1f %.1f -> last %.1f", *fov, *(float*)(cam + 0x18), g_reflFov, g_reflAsp, ranges ? ranges[0] : 0, ranges ? ranges[1] : 0, ranges ? ranges[2] : 0, r[2]); }
    float asp = *(float*)(cam + 0x18); *(float*)(cam + 0x18) = g_reflAsp;
    float wf = g_reflFov;
    // With radial cascades the game's own spheres still decide which shadow casters are drawn (the light-space
    // culling volume it builds from them). Those spheres lie ahead of the eye, so casters at the edges of the view
    // (a pebble's or a bush's shadow on a rock) dropped out there. The fit is run with the ranges stretched so its
    // spheres reach around the radial ones across the whole view.
    const bool radial = g_cfg.shadowRadial > 0 && g_shadowFarOn && useR;
    float fitR[4] = { 0, 0, 0, 0 }; float* fitUse = useR;
    if (radial) { fitR[0] = useR[0] * g_cfg.shadowRadial; fitR[1] = useR[1] * g_cfg.shadowRadial; fitR[2] = useR[2]; fitUse = fitR; }
    ((CascadeFit_t)A(0x103AD0D0))(a1, a2, a3, cam, &wf, fitUse, a7, a8);
    *(float*)(cam + 0x18) = asp;
    // Radial cascades. The game fits each cascade to a sphere around a slice of the view frustum (entries of
    // center xyz + radius; the center lies on the view axis at depth radius + near). With the very wide VR view those
    // spheres sit far ahead, so which cascade covers a spot (and which small casters - bushes, grass - leave a shadow
    // there) changed as the head turned, with a hard edge. Centering every sphere on the eye with radius = range x
    // ShadowRadialScale makes the coverage the same in every direction.
    if (radial && a3) {
        float* sp = (float*)a3; const float n = *(float*)(cam + 0x220);
        const float c0 = sp[3] + n, c1 = sp[7] + n;
        if (c1 - c0 > 1e-3f && std::isfinite(c0) && std::isfinite(c1)) {
            float fw[3], P[3];
            for (int k = 0; k < 3; ++k) { fw[k] = (sp[4 + k] - sp[k]) / (c1 - c0); P[k] = sp[k] - fw[k] * c0; }
            const float fl = sqrtf(fw[0] * fw[0] + fw[1] * fw[1] + fw[2] * fw[2]);
            if (fl > 0.9f && fl < 1.1f && std::isfinite(P[0]) && std::isfinite(P[1]) && std::isfinite(P[2])) {
                static int lg = 0;
                if (lg < 2) { ++lg; LOG("sun shadow cascades: radii %.1f %.1f %.1f (centers %.1f %.1f %.1f m ahead) -> radial %.1f %.1f %.1f around the eye", sp[3], sp[7], sp[11], c0, c1, sp[11] + n, useR[0] * g_cfg.shadowRadial, useR[1] * g_cfg.shadowRadial, useR[2] * (g_cfg.shadowRadial > 1.0f ? 1.0f : g_cfg.shadowRadial)); }
                // a1 = how far the sphere center moves (in light space) per meter of radius; the shaders pick a pixel's
                // cascade from it (spheres touching the eye and reaching forward). With all spheres on the eye it is 0,
                // so the cascade is picked by distance from the eye, matching the radial maps. a2 (the eye on the light
                // plane) stays as the game computed it.
                if (a1 && !IsBadWritePtr(a1, 8)) {
                    static int la = 0; if (la < 2) { ++la; LOG("sun shadow cascades: cascade pick %.3f %.3f -> 0 0 (radial)", a1[0], a1[1]); }
                    a1[0] = 0.0f; a1[1] = 0.0f;
                }
                // v234 test 74: the centred zones move with the eye, so the shadow-map pixel grid slid across the world
                // every frame you walked and thin or distant shadows shimmered. Each zone's centre is snapped to whole
                // pixels of its map on the plane facing the sun (light direction from ShadowRenderer's frame, [esp+3C],
                // read through the caller's stack; Dunia is Z-up). ShadowSnap=0: off.
                float L[3] = { 0, 0, 0 }; bool snap = false;
                if (g_cfg.shadowSnap && g_cfg.shadowMapSize > 0) {
                    const uint8_t* fr = (const uint8_t*)&a1 + 32;   // the caller's esp before its 8 pushes
                    if (!IsBadReadPtr(fr + 0x3C, 12)) { memcpy(L, fr + 0x3C, 12);
                        const float ll = sqrtf(L[0] * L[0] + L[1] * L[1] + L[2] * L[2]);
                        snap = std::isfinite(ll) && ll > 0.9f && ll < 1.1f && fabsf(L[2] / ll) < 0.999f;
                        static int lg2 = 0; if (lg2 < 3) { ++lg2; LOG("sun shadow cascades: light direction %.3f %.3f %.3f (length %.3f) - pixel snapping %s", L[0], L[1], L[2], ll, snap ? "on" : "off (not a direction)"); }
                        if (snap) for (int k = 0; k < 3; ++k) L[k] /= ll; }
                }
                float U[3] = { L[1], -L[0], 0.0f }, V[3];   // L x (0,0,1), then L x U
                if (snap) { const float ul = sqrtf(U[0] * U[0] + U[1] * U[1]); U[0] /= ul; U[1] /= ul;
                            V[0] = L[1] * U[2] - L[2] * U[1]; V[1] = L[2] * U[0] - L[0] * U[2]; V[2] = L[0] * U[1] - L[1] * U[0]; }
                for (int i = 0; i < 3; ++i) {
                    const float rad = useR[i] * (i < 2 ? g_cfg.shadowRadial : (g_cfg.shadowRadial > 1.0f ? 1.0f : g_cfg.shadowRadial));
                    float C[3] = { P[0], P[1], P[2] };
                    if (snap && rad > 0) {
                        const float tex = 2.0f * rad / (float)g_cfg.shadowMapSize;
                        const float pu = C[0] * U[0] + C[1] * U[1] + C[2] * U[2], pv = C[0] * V[0] + C[1] * V[1] + C[2] * V[2];
                        const float du = floorf(pu / tex + 0.5f) * tex - pu, dv = floorf(pv / tex + 0.5f) * tex - pv;
                        for (int k = 0; k < 3; ++k) C[k] += du * U[k] + dv * V[k];
                    }
                    sp[i * 4 + 0] = C[0]; sp[i * 4 + 1] = C[1]; sp[i * 4 + 2] = C[2];
                    sp[i * 4 + 3] = rad;
                }
            }
        }
    }
}
static bool PatchCall(uintptr_t va, uintptr_t callee, void* fn, const char* what) {   // va: a "call callee" (Steam VAs)
    uint8_t* p = (uint8_t*)A(va); uintptr_t want = A(callee);
    if (!p || !want || p[0] != 0xE8 || (uintptr_t)p + 5 + *(int32_t*)(p + 1) != want) { LOG("%s: unexpected bytes, not applied", what); return false; }
    DWORD old; VirtualProtect(p, 5, PAGE_EXECUTE_READWRITE, &old);
    *(int32_t*)(p + 1) = (int32_t)((uintptr_t)fn - ((uintptr_t)p + 5));
    VirtualProtect(p, 5, old, &old); FlushInstructionCache(GetCurrentProcess(), p, 5);
    LOG("%s installed", what);
    return true;
}
// Shadow resolution. The sun's three cascades are packed side by side in one shadow map of
// CascadedShadowMapSize*3 x CascadedShadowMapSize (quality config +0x7C8, 2048 at Ultra High). The shadow renderer
// reserves that map when it is created (0x103AEC00), so the size is raised there. D3D10 limits textures to 8192
// texels, so the largest cascade is 2730.
typedef void (__fastcall *ShadowInit_t)(uint32_t* self);
static ShadowInit_t o_ShadowInit = nullptr; static uint8_t* g_shadowCfg = nullptr;
static void __fastcall Hook_ShadowInit(uint32_t* self) {
    uint8_t* cfg = self ? (uint8_t*)(uintptr_t)self[3] : nullptr;
    if (cfg && g_cfg.shadowMapSize > 0) {
        int want = g_cfg.shadowMapSize, cur = *(int*)(cfg + 0x7C8);
        if (want > cur) { *(int*)(cfg + 0x7C8) = want; g_shadowCfg = cfg; }
        LOG("shadow map: cascade size %d -> %d (map %dx%d)", cur, *(int*)(cfg + 0x7C8), *(int*)(cfg + 0x7C8) * 3, *(int*)(cfg + 0x7C8));
    }
    o_ShadowInit(self);
}
static void KeepShadowSize() {   // the quality presets may write the value again later; keep it matching the map
    if (g_shadowCfg && *(int*)(g_shadowCfg + 0x7C8) != g_cfg.shadowMapSize) {
        { static int nl = 0; if (nl++ < 20) LOG("shadow map: cascade size reset to %d by the game, restoring %d", *(int*)(g_shadowCfg + 0x7C8), g_cfg.shadowMapSize); }
        *(int*)(g_shadowCfg + 0x7C8) = g_cfg.shadowMapSize;
    }
}
// ---- Shared sun shadow maps. Both eyes' scenes are rendered from the same head-centred culling camera, so the sun's
// cascades (one atlas texture, three passes) come out identical for both eyes; culling and gathering their casters is
// over half of the main thread's time in a busy town. With ShareShadows the right eye, for the sun only:
//  - skips the casters' culling in the shadow renderer's setup (0x103AE000 -> culler setup 0x103766A0 at 0x103AEB82,
//    traversal 0x10375260 at 0x103AEB93; the light being set up is the caller's [esp+2Ch], type +4: 0 = sun),
//  - skips gathering casters into the sun's passes (0x103A9140, thiscall(view, passId)),
//  - and when the passes are executed (0x103A9950 -> 0x1039D900 per pass) its sun passes only reset (no clear, no
//    draw), so it samples the atlas the left eye drew. Other lights (fires, explosions) cast per eye as before: their
//    maps are sized and placed from each eye's own view. The sun atlas is the texture several left-eye passes share.
static bool Readable(const void* p, size_t n);
typedef void (__fastcall *ShGather_t)(void* self, void* edx, void* view, uint32_t pass);
typedef void (__fastcall *ShSimple_t)(void* self);
static ShGather_t o_ShGather = nullptr; static ShSimple_t o_ShDraw = nullptr, o_PassExec = nullptr;
static ID3D10Texture2D* ShTex(void* obj);   // below (needs the device)
static ID3D10Texture2D* g_shLeftTex[64]; static uint32_t g_shLeftId[64]; static int g_shLeftN = 0; static bool g_shLeftDone = false;
static uint8_t* g_shKept[64]; static int g_shKeptN = 0;   // right-eye sun pass objects this scene
static ID3D10Texture2D* g_shAtlas = nullptr;   // the left eye's sun atlas (null: nothing to share this frame)
static bool g_shInDraw = false, g_shSkipCull = false;
static volatile LONG g_shShared = 0, g_shRendered = 0, g_shPassReset = 0, g_shCullSkipped = 0, g_shGatherSkipped = 0, g_shOddAtlas = 0;
static ID3D10Texture2D* ShPassDepth(void* self, uint32_t id) {
    uint8_t* mgr = *(uint8_t**)((uint8_t*)self + 0x18); if (!mgr) return nullptr;
    uint8_t** passes = *(uint8_t***)(mgr + 4); if (!passes || id >= 0x4000) return nullptr;
    uint8_t* p = passes[id]; if (!p) return nullptr;
    void* o = *(void**)(p + 0x38); return o ? ShTex(o) : nullptr;
}
static bool ShRightShares() { return g_renderEye == 1 && g_cfg.shareShadows && g_shLeftDone && g_shAtlas; }
static void __fastcall Hook_ShGatherImpl(void* self, void* edx, void* view, uint32_t pass);
static void __fastcall Hook_ShGather(void* self, void* edx, void* view, uint32_t pass) {
    if (!g_cfg.profile || g_renderEye < 0) { Hook_ShGatherImpl(self, edx, view, pass); return; }
    double t0 = NowMs(); Hook_ShGatherImpl(self, edx, view, pass); g_pwShT[PwEye()][1] += NowMs() - t0;
}
static void __fastcall Hook_ShGatherImpl(void* self, void* edx, void* view, uint32_t pass) {
    if (g_renderEye == 0) {
        ID3D10Texture2D* t = ShPassDepth(self, pass);
        if (g_shLeftDone) { g_shLeftDone = false; g_shLeftN = 0; g_shAtlas = nullptr; }   // a new left eye: record afresh
        if (g_shLeftN < 64) { g_shLeftId[g_shLeftN] = pass; g_shLeftTex[g_shLeftN++] = t; }
    } else if (ShRightShares() && [&] { for (int i = 0; i < g_shLeftN; ++i) if (g_shLeftId[i] == pass && g_shLeftTex[i] == g_shAtlas) return true; return false; }()) {
        // nothing is gathered, but the pass must look non-empty: for a light whose passes are all empty the shadow
        // pass execution (0x103A9950) clears the map and turns that light's shadow off for this scene. The count is
        // put back to 0 before the pass executes (Hook_PassExec), so it only resets.
        uint8_t* p = (*(uint8_t***)(*(uint8_t**)((uint8_t*)self + 0x18) + 4))[pass];
        if (p && *(uint8_t**)p && *(int*)(*(uint8_t**)p + 4) == 0) *(int*)(*(uint8_t**)p + 4) = 1;
        if (p && g_shKeptN < 64) g_shKept[g_shKeptN++] = p;
        uint8_t* p1 = (*(uint8_t***)(*(uint8_t**)((uint8_t*)self + 0x18) + 4))[pass | 1];   // its 0x1C1 companion pass
        if (p1 && g_shKeptN < 64) g_shKept[g_shKeptN++] = p1;
        InterlockedIncrement(&g_shGatherSkipped); return;
    }
    o_ShGather(self, edx, view, pass);
}
static void __fastcall Hook_ShDrawImpl(void* self);
static void __fastcall Hook_ShDraw(void* self) {
    if (!g_cfg.profile || g_renderEye < 0) { Hook_ShDrawImpl(self); return; }
    double t0 = NowMs(); g_pwInShDraw = true; Hook_ShDrawImpl(self); g_pwInShDraw = false; g_pwShT[PwEye()][2] += NowMs() - t0;
}
static void __fastcall Hook_ShDrawImpl(void* self) {   // executes the shadow passes, once per scene
    if (g_renderEye == 0) {
        o_ShDraw(self); InterlockedIncrement(&g_shRendered); g_shLeftDone = true;
        g_shAtlas = nullptr;   // the sun atlas: a texture used by more than one pass
        for (int i = 0; i < g_shLeftN && !g_shAtlas; ++i) for (int j = i + 1; j < g_shLeftN; ++j) if (g_shLeftTex[i] && g_shLeftTex[i] == g_shLeftTex[j]) { g_shAtlas = g_shLeftTex[i]; break; }
        return;
    }
    bool share = ShRightShares();
    if (share) InterlockedIncrement(&g_shShared);
    if (g_renderEye == 1) {
        static DWORD last = 0; DWORD now = GetTickCount();
        if (now - last > 10000) { last = now; LOG("shared sun shadows: %ld of %ld right eyes shared (culls skipped %ld, gathers skipped %ld, passes kept %ld, other atlas %ld; %d passes)",
            InterlockedExchange(&g_shShared, 0), InterlockedExchange(&g_shRendered, 0), InterlockedExchange(&g_shCullSkipped, 0), InterlockedExchange(&g_shGatherSkipped, 0), InterlockedExchange(&g_shPassReset, 0), InterlockedExchange(&g_shOddAtlas, 0), g_shLeftN); }
    }
    g_shInDraw = share; o_ShDraw(self); g_shInDraw = false; g_shKeptN = 0;
}
static void __fastcall Hook_PassExec(void* pass) {   // 0x1039D900: execute (clear + draw) and reset a render pass
    if (g_shInDraw) {
        bool kept = false; for (int i = 0; i < g_shKeptN; ++i) kept |= g_shKept[i] == (uint8_t*)pass;
        // A pass recorded by the gather hook already has an authoritative
        // sharing decision. Texture discovery cannot change that decision.
        void* o = kept ? nullptr : *(void**)((uint8_t*)pass + 0x38);
        ID3D10Texture2D* t = o ? ShTex(o) : nullptr;
        if (kept || (t && t == g_shAtlas)) {   // a right-eye sun pass: nothing gathered; no clears, so it only resets
            uint8_t* p = (uint8_t*)pass;
            *(int*)(p + 4) = 0; *(int*)(p + 0x2C) = 0; *(int*)(p + 0x30) = 0; p[0x74] = 0;
            if (*(uint8_t**)p) *(int*)(*(uint8_t**)p + 4) = 0;   // the count Hook_ShGather made look non-empty
            InterlockedIncrement(&g_shPassReset);
        } else if (t) { D3D10_TEXTURE2D_DESC a{}, b{}; t->GetDesc(&a); g_shAtlas->GetDesc(&b); if (a.Width == b.Width && a.Height == b.Height) InterlockedIncrement(&g_shOddAtlas); }
    }
    o_PassExec(pass);
}
// the casters' culling: skipped for the sun in the right eye (the caller's light at its [esp+2Ch], 7 args pushed)
#include "shadow_cull.inl"
static void InstallShadowShare() {
    static const uint8_t proG[8] = { 0x83, 0xEC, 0x10, 0x53, 0x8B, 0x5C, 0x24, 0x1C };   // sub esp,10h; push ebx; mov ebx,[esp+1Ch]
    static const uint8_t pro[6] = { 0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF0 };                 // push ebp; mov ebp,esp; and esp,-16
    static const uint8_t proX[6] = { 0x83, 0xEC, 0x18, 0x53, 0x33, 0xDB };                // sub esp,18h; push ebx; xor ebx,ebx
    bool a = PatchJmpN(A(0x103A9140), proG, 8, (void*)&Hook_ShGather, (void**)&o_ShGather);
    bool b = a && PatchJmpN(A(0x103A9950), pro, 6, (void*)&Hook_ShDraw, (void**)&o_ShDraw);
    bool x = b && PatchJmpN(A(0x1039D900), proX, 6, (void*)&Hook_PassExec, (void**)&o_PassExec);
    o_ShCullSetup = (CullSetup_t)A(0x103766A0);
    o_ShCullRun = (CullRun_t)A(0x10375260);
    g_shNativeLightVerified = gameaddr::Verified();
    bool c = x && o_ShCullSetup && o_ShCullRun && PatchCall(0x103AEB82, 0x103766A0, (void*)&ShCullSetup, "shared shadow maps: caster culling setup");
    bool d = c && PatchCall(0x103AEB93, 0x10375260, (void*)&ShCullRun, "shared shadow maps: caster culling run");
    g_notebookShadowShareReady.store(d);
    LOG("shared sun shadows: hooks %d %d %d %d %d (%s)", a, b, x, c, d, g_cfg.shareShadows ? "on" : "off");
    LOG("pala-124 shadow hotpath: native light lifetime verified=%d",g_shNativeLightVerified);
}
static void InstallReflFix() {
    g_shadowFarOn = g_cfg.shadowExpanded != 0;
    LOG("shadow coverage startup: %s (ShadowExpanded=%d)",g_shadowFarOn ? "EXPANDED" : "REDUCED",g_cfg.shadowExpanded);
    PatchCall(0x103A8B9D, 0x1039FEA0, (void*)&Hook_ReflCamCopy, "water reflection fix");      // call camera copy (water reflection)
    if (g_cfg.shadowFix) {
        PatchCall(0x103AE098, 0x1039FEA0, (void*)&Hook_ReflCamCopy, "shadow caster camera fix"); // call camera copy (sun shadows)
        g_notebookShadowFitReady.store(PatchCall(0x103AE5BC, 0x103AD0D0, (void*)&Hook_CascadeFit, "shadow cascade fix"));        // call cascade fit
    }
    if (g_cfg.shadowMapSize > 0) {
        static const uint8_t pro[5] = { 0x83, 0xEC, 0x14, 0x53, 0x56 };   // sub esp,14h; push ebx; push esi
        LOG("shadow map size hook %d", PatchJmpN(A(0x103AEC00), pro, 5, (void*)&Hook_ShadowInit, (void**)&o_ShadowInit));
    }
}
static void InstallAmmoHook();
// The game's bullet counter (HUD): CBulletCounter vtable slot 6, 0x1086A1F0 (thiscall, clip, pouch, mode; ret 12) sets the
// "AmmoInClipText" / "AmmoInPouchText" numbers. Its values are drawn by the mod in the scope view.
typedef void (__fastcall *SetAmmo_t)(void* self, void* edx, uint32_t clip, uint32_t pouch, uint32_t mode);
static SetAmmo_t o_SetAmmo = nullptr;
static volatile LONG g_hudClip = -1, g_hudPouch = -1, g_hudAmmoSeq = 0;
static void __fastcall Hook_SetAmmo(void* self, void* edx, uint32_t clip, uint32_t pouch, uint32_t mode) {
    if (clip != (uint32_t)g_hudClip || pouch != (uint32_t)g_hudPouch) { g_hudClip = (LONG)clip; g_hudPouch = (LONG)pouch; InterlockedIncrement(&g_hudAmmoSeq); arms::NotifyClip((int)clip, (int)pouch); }
    o_SetAmmo(self, edx, clip, pouch, mode);
}
// These methods update Magma before it queues the HUD draw list. Masking
// already queued geometry in the D3D callback misses the first equip fade.
namespace stock_ammo {
using Visible=void (__fastcall*)(void*,void*,int);
using Fade=void (__fastcall*)(void*,void*);
static Visible visible=nullptr;
static Fade fadeIn=nullptr,fadeOut=nullptr;
static bool WristMode() {return g_cfg.enable && g_cfg.hideStatusHud && controls::Active();}
static void __fastcall Show(void* counter,void* edx,int show) {
    visible(counter,edx,WristMode()?0:show);
}
static void __fastcall In(void* counter,void* edx) {
    fadeIn(counter,edx);
    if(WristMode()) visible(counter,edx,0);
}
static void __fastcall Out(void* counter,void* edx) {
    fadeOut(counter,edx);
    if(WristMode()) visible(counter,edx,0);
}
static bool Install() {
    if(!gameaddr::Verified())return false;
    const bool gog=gameaddr::Detect()==gameaddr::GOG;
    auto** table=reinterpret_cast<void**>(g_base+(gog?0xe2a0f0:0xeb2580));
    const uintptr_t expected[]={g_base+(gog?0x85cd90:0x8698e0),g_base+(gog?0x85cef0:0x869a40),
        g_base+(gog?0x85cfe0:0x869b30),A(0x1086A1F0)};
    if(memcmp(table+3,expected,sizeof expected)!=0) return false;
    DWORD old;
    if(!VirtualProtect(table+3,3*sizeof(void*),PAGE_READWRITE,&old))return false;
    visible=reinterpret_cast<Visible>(table[3]);
    fadeIn=reinterpret_cast<Fade>(table[4]);fadeOut=reinterpret_cast<Fade>(table[5]);
    table[3]=reinterpret_cast<void*>(&Show);table[4]=reinterpret_cast<void*>(&In);table[5]=reinterpret_cast<void*>(&Out);
    DWORD ignored;VirtualProtect(table+3,3*sizeof(void*),old,&ignored);
    return true;
}
}
static void InstallAmmoHook() {
    static const uint8_t pro[5] = { 0x83, 0xEC, 0x08, 0x33, 0xC0 };   // sub esp,8; xor eax,eax
    LOG("HUD: native ammo visibility and fades %d",stock_ammo::Install());
    LOG("bullet counter hook %d", PatchJmpN(A(0x1086A1F0), pro, 5, (void*)&Hook_SetAmmo, (void**)&o_SetAmmo));
}
// ---- HUD elements. The main HUD's setup (0x1080BB30, thiscall(hud, root), ret 4) hands us the root UI element.
// Element: id hash +8 (game hash 0x10AA7150 of the name), children vector +0x28/+0x2C, flags +0x48 (bit 0 = visible).
// The interaction prompts are hidden for good; the reticle group "a_crosshair" is hidden too, but its per-weapon
// children ("a_ak47", "a_m249", ...) still tell us when the game would show a reticle (the dot replaces it).
typedef void (__fastcall *HudSetup_t)(void* hud, void* edx, void* root);
static HudSetup_t o_HudSetup = nullptr;
static uint8_t* volatile g_hudRoot = nullptr; static uint8_t* volatile g_hudObj = nullptr;
namespace damage_hud { static void ResetOwner(); }
namespace native_notice { static void BeforeSetup(uint8_t* root); }
static void __fastcall Hook_HudSetup(void* hud, void* edx, void* root) {
    native_notice::BeforeSetup(static_cast<uint8_t*>(root));
    o_HudSetup(hud, edx, root);
    damage_hud::ResetOwner();
    g_hudObj = (uint8_t*)hud; g_hudRoot = (uint8_t*)root; LOG("HUD %p root element %p page root %p", hud, root, *(void**)((uint8_t*)hud + 0x11C));
}
static uint32_t UiHash(const char* name) { typedef void (__cdecl *H_t)(uint32_t* out, const char* s); uint32_t h = 0; ((H_t)A(0x10AA7150))(&h, name); return h; }
static bool UiChildren(uint8_t* e, uint8_t**& b, uint8_t**& en) {
    if (!e || IsBadReadPtr(e, 0x4C)) return false;
    b = *(uint8_t***)(e + 0x28); en = *(uint8_t***)(e + 0x2C);
    if (!b || en < b || en - b > 4096 || IsBadReadPtr(b, (en - b) * 4)) return false;
    return true;
}
static uint8_t* UiFind(uint8_t* e, uint32_t h, int depth) {
    if (!e || depth > 10 || IsBadReadPtr(e, 0x4C)) return nullptr;
    if (*(uint32_t*)(e + 8) == h) return e;
    uint8_t **b, **en; if (!UiChildren(e, b, en)) return nullptr;
    for (uint8_t** c = b; c < en; ++c) if (uint8_t* r = UiFind(*c, h, depth + 1)) return r;
    return nullptr;
}
// Mask only while the native UI draws. Restore exactly the visibility bits
// observed at entry so a live toggle never forces a stale prompt/damage icon on.
static uint8_t* g_hudElements[24]{};
static uint8_t* g_hudElementRoot=nullptr;
static uint8_t* g_hudMasked[56]{};
static int g_hudMaskCount=0,g_hudMaskDepth=0;
static uint8_t* g_hudCross=nullptr;
// The scope renders the optical reticle in its native UI pass, even in flat fallback.
static bool g_scopeHudPass=false;
static uint8_t* g_maskedHudRoot=nullptr;
static bool HideGameplayHud() {
    return g_cleanHud && g_cfg.enable && xr::SessionRunning() && !g_liveAlignment
        && !g_handFitActive && !g_handFitDeadline.load() && g_fitWorld.load()==FitWorld::Idle
        && !g_loadingPresentation.Active(controls::LoadingControls())
        && !controls::MenuControls() && !controls::MapControls() && !controls::MapOpen()
        && !controls::PhoneOut() && !notebook::MenuVisibleForCapture() && !notebook::MissionPromptOwnsInput();
}
static void HudVisibilityBegin(bool inEye) {
    if(!g_notebookUiMaskReady.load()) return;
    if(g_hudMaskDepth++) return;
    g_hudMaskCount=0;
    g_maskedHudRoot=g_hudRoot;
    const bool clean=HideGameplayHud();
    if((!inEye && !clean) || controls::MenuControls() || controls::LoadingControls()) return;
    auto mask=[](uint8_t* e) {
        if(e && !IsBadWritePtr(e+0x48,1) && (e[0x48]&1) && g_hudMaskCount<int(std::size(g_hudMasked))) {
            g_hudMasked[g_hudMaskCount++]=e;e[0x48]&=~1;
        }
    };
    if(clean && !g_scopeHudPass) {
        mask(g_maskedHudRoot);
        return;
    }
    if(g_hudElementRoot!=g_maskedHudRoot) return;
    const bool hideStatus=clean || g_cfg.hideStatusHud;
    const bool hidePrompts=clean || g_cfg.hidePrompts;
    for(int i=0;i<24;++i) {
        if(i>=7?(g_cfg.hideHurt || hideStatus):(i<6 && hidePrompts)) mask(g_hudElements[i]);
    }
    if(!(clean && g_scopeHudPass) && (g_cfg.reticleDot || g_liveAlignment)) mask(g_hudCross);
    auto* hud=g_hudObj;
    if(!gameaddr::Verified() || !hud || IsBadReadPtr(hud,0x2B4)) return;
    auto widget=[&](unsigned offset){return *reinterpret_cast<uint8_t**>(hud+offset);};
    if(hidePrompts) {
        // Only the interaction icons. Keep the shared text and tutorial pages.
        for(unsigned offset:{0x140,0x144,0x148,0x14C,0x150}) mask(widget(offset));
    }
    if(g_cfg.hideHurt || hideStatus) mask(widget(0x210));
    if(!hideStatus) return;
    // Live native bindings for grenade groups, health, infamy and the diamond
    // balance. Keep the campaign notices and utility HUD live.
    for(unsigned offset:{0x124,0x128,0x134,0x160,0x164,0x1F0}) mask(widget(offset));
    auto** syrettes=*reinterpret_cast<uint8_t***>(hud+0x2AC);
    const unsigned count=*reinterpret_cast<const unsigned*>(hud+0x2B0);
    if(syrettes && count<=8 && !IsBadReadPtr(syrettes,count*sizeof(void*)))
        for(unsigned i=0;i<count;++i) mask(syrettes[i]);
    const auto setAmmo=A(0x1086A1F0);
    for(unsigned offset:{0x154,0x158}) {
        const auto* counter=widget(offset);
        if(!setAmmo || !counter || IsBadReadPtr(counter,0x34)) continue;
        auto* const* table=*reinterpret_cast<void* const* const*>(counter);
        if(!table || IsBadReadPtr(table,7*sizeof(void*)) || reinterpret_cast<uintptr_t>(table[6])!=setAmmo)
            continue;
        for(unsigned part:{0x4,0x24,0x28,0x2C,0x30})
            mask(*reinterpret_cast<uint8_t* const*>(counter+part));
    }
}
static void HudVisibilityEnd() {
    if(!g_notebookUiMaskReady.load() || !g_hudMaskDepth || --g_hudMaskDepth) return;
    if(g_maskedHudRoot==g_hudRoot)
        for(int i=0;i<g_hudMaskCount;++i) if(!IsBadReadPtr(g_hudMasked[i],0x4c)) g_hudMasked[i][0x48]|=1;
    g_hudMaskCount=0;
}
static void HudTick() {   // every frame
    static uint8_t* root = nullptr; static int nHide = 0; static uint8_t* cross = nullptr;
    static double nextScan = 0; static int scans = 0; static bool found[24] = {};
    static const char* names[] = { "InteractionSwitchGroup", "CurrentInteractionIcon", "TargetInteractionIcon", "CurrentInteractionIconFade", "TargetInteractionIconFade",
                                   "interact", "hudprompt", "Hit_Borders", "HitIndicator_0", "HitIndicator_1", "HitIndicator_2", "HitIndicator_3",
                                   "HitIndicator_4", "HitIndicator_5", "HitIndicator_6", "HitIndicator_7" };
    const int nNames = (int)(sizeof names / sizeof names[0]);
    uint8_t* r = g_hudRoot; uint8_t* hud = g_hudObj;
    if (!r || !hud) return;
    if (r != root) { root = r; nHide = 0; cross = nullptr; nextScan = 0; scans = 0; memset(found, 0, sizeof found); memset(g_hudElements,0,sizeof g_hudElements); g_hudCross=nullptr; g_hudElementRoot=r; }
    double now = NowMs();
    if (now >= nextScan && scans < 30) {   // elements can be added after the HUD setup: look again for a while
        ++scans; nextScan = now + 2000.0;
        for (int i = 0; i < nNames; ++i) {
            if (found[i]) continue;
            uint8_t* e = UiFind(root, UiHash(names[i]), 0);
            if (e && nHide < 24) { g_hudElements[i] = e; ++nHide; found[i] = true; LOG("HUD: cached %s (%p)", names[i], (void*)e); }
        }
        if (!cross) cross = UiFind(root, UiHash("a_crosshair"), 0);
        g_hudCross=cross;
        if (scans == 1 || scans == 30) LOG("HUD: scan %d: %d elements hidden, reticle group %p", scans, nHide, (void*)cross);
        if (scans == 15) {   // the element tree (name hashes), to find what to hide
            struct D { static void Dump(uint8_t* e, int depth, int& cnt) {
                if (!e || depth > 8 || cnt > 600 || IsBadReadPtr(e, 0x4C)) return;
                uint8_t **b, **en; bool ch = UiChildren(e, b, en);
                char pad[20]; int d = depth < 18 ? depth : 18; memset(pad, ' ', d); pad[d] = 0;
                LOG("HUD tree %s%08x vis %d kids %d (%p)", pad, *(uint32_t*)(e + 8), e[0x48] & 1, ch ? (int)(en - b) : -1, (void*)e); ++cnt;
                if (ch) for (uint8_t** c = b; c < en; ++c) Dump(*c, depth + 1, cnt);
            } };
            int cnt = 0; D::Dump(root, 0, cnt);
        }
    }
    if (g_cfg.uiBoxProbe2) {   // v234 test 21: dump the prompt / ammo elements (to find their position fields), when found and when shown
        static const char* dn[] = { "hudprompt", "interact", "InteractionSwitchGroup", "CurrentInteractionIcon", "TargetInteractionIcon",
                                    "CurrentInteractionIconFade", "TargetInteractionIconFade", "GrenadeGroup", "AmmoCount", "ReloadPrompt", "GrenadeCountGroup" };
        const int nd = (int)(sizeof dn / sizeof dn[0]);
        static uint8_t* de[16] = {}; static uint8_t lastVis[16] = {}; static int dumps[16] = {}; static double nextFind = 0; static uint8_t* droot = nullptr;
        if (droot != root) { droot = root; memset(de, 0, sizeof de); memset(dumps, 0, sizeof dumps); nextFind = 0; }
        if (now >= nextFind) { nextFind = now + 2000.0; for (int i = 0; i < nd; ++i) if (!de[i]) de[i] = UiFind(root, UiHash(dn[i]), 0); }
        for (int i = 0; i < nd; ++i) {
            uint8_t* e = de[i]; if (!e || IsBadReadPtr(e, 0x140)) continue;
            uint8_t v = e[0x48] & 1;
            if ((dumps[i] == 0 || (v && !lastVis[i])) && dumps[i] < 3) {
                ++dumps[i];
                char line[1600]; int o = snprintf(line, sizeof line, "HUD element %s (%p) vis %d:", dn[i], (void*)e, v);
                for (int k = 0; k < 0x140 && o < (int)sizeof line - 40; k += 4) {
                    uint32_t u = *(uint32_t*)(e + k); float f; memcpy(&f, &u, 4);
                    if (std::isfinite(f) && fabsf(f) > 1e-4f && fabsf(f) < 1e5f && (u & 0x7F800000) != 0) o += snprintf(line + o, sizeof line - o, " +%02X=%.4g", k, f);
                    else if (u) o += snprintf(line + o, sizeof line - o, " +%02X:%08x", k, u);
                }
                LOG("%s", line);
                uint8_t **b, **en; if (UiChildren(e, b, en)) { char kids[400]; int q = 0; for (uint8_t** c = b; c < en && q < 360; ++c) if (*c && !IsBadReadPtr(*c, 12)) q += snprintf(kids + q, sizeof kids - q, " %08x(%p)", *(uint32_t*)(*c + 8), (void*)*c); LOG("HUD element %s children:%s", dn[i], kids); }
            }
            lastVis[i] = v;
        }
    }
    // the HUD's reticle update (0x1080AF10) keeps the current weapon's reticle at +0x188 (0 = this weapon has none)
    bool req = !IsBadReadPtr(hud + 0x188, 4) && *(uint32_t*)(hud + 0x188) != 0;
    static bool lastReq = false; if (req != lastReq) { lastReq = req; LOG("HUD: game reticle %s", req ? "on" : "off"); }
    g_reticleOnUi = req;
    {   // the current weapon's type for the saved weapon holds: the reticle element's name id
        uint32_t v = req ? *(uint32_t*)(hud + 0x188) : 0, key = 0;
        if (v && !IsBadReadPtr((void*)(uintptr_t)v, 0x0C)) key = *(uint32_t*)((uint8_t*)(uintptr_t)v + 8); else key = v;
        static uint32_t lastKey = 1; if (key != lastKey) { lastKey = key; LOG("HUD: weapon type %08x (reticle %08x)", key, v); }
        arms::SetWeaponKey(key);
    }
    UiCensusTick();
    // top-level HUD pages: log when one shows or hides
    { uint8_t **b, **en; static uint8_t lastVis[64]; static bool init = false;
      if (UiChildren(root, b, en) && en - b <= 64) { for (int i = 0; i < en - b; ++i) { uint8_t* e = b[i]; if (!e || IsBadReadPtr(e, 0x4C)) continue;
          uint8_t v = e[0x48] & 1; if (init && v != lastVis[i]) LOG("HUD page %08x %s", *(uint32_t*)(e + 8), v ? "shown" : "hidden"); lastVis[i] = v; } init = true; } }
}
// The retail HUD animates one parent movie for the health bar and syringes.
// Its child bindings have different names in the shipped movie. Apply the
// preference to the parent immediately after the native HUD updates its fades.
#include "hud_damage.inl"
#include "hud_notice.inl"
namespace stock_health {
using Tick=void (__fastcall*)(uint8_t*,void*,float);
static Tick tick=nullptr;
static uint8_t* hiddenOwner=nullptr;
static uint8_t* hiddenMovie=nullptr;

static uint8_t* HealthMovie(uint8_t* groups) {
    auto* entries=*reinterpret_cast<uint8_t**>(groups);
    const auto count=*reinterpret_cast<uint32_t*>(groups+4);
    for(uint32_t i=0;entries && i<count;++i) {
        auto* entry=entries+0x60*i;
        if(*reinterpret_cast<uint32_t*>(entry+4)==fc2vr::dunia::Crc("healthbar"))
            return *reinterpret_cast<uint8_t**>(entry+0x0c);
    }
    return nullptr;
}
static void __fastcall Update(uint8_t* groups,void* edx,float dt) {
    auto* hud=g_hudObj;
    const bool hide=hud && groups==hud+0x244 && g_cfg.enable && g_cfg.hideStatusHud
        && controls::Active() && !controls::MenuControls() && !controls::LoadingControls();
    const bool restore=hiddenMovie && groups==hiddenOwner;
    auto* movie=(hide || restore)?HealthMovie(groups):nullptr;
    // Restore just the flag we suppressed for this same live owner. The native
    // update observes its true previous state, including either end of a fade.
    if(restore) {
        if(movie==hiddenMovie) movie[0x48]|=1;
        hiddenMovie=nullptr;
        hiddenOwner=nullptr;
    }
    tick(groups,edx,dt);
    if(hud && groups==hud+0x244) {
        damage_hud::ObserveHealth(hud,hide && !g_cfg.hideHurt && !g_cleanHud);
        const float aspect=g_scrH>0?float(g_scrW)/g_scrH:0;
        auto* page=*reinterpret_cast<uint8_t**>(hud+0x11c);
        native_notice::Update(page==g_hudRoot?page:nullptr,hide,aspect,
            *reinterpret_cast<uint8_t**>(hud+fc2vr::hud_notice::ObjectiveHudOffset),*reinterpret_cast<uint8_t**>(hud+0x124),
            *reinterpret_cast<uint8_t**>(hud+0x120)); // native ReloadPrompt area
        if(g_diagLog && native_notice::reload.live) {
            static bool logged=false;
            if(!logged) {logged=true;LOG("HUD: native ReloadPrompt placement resolved");}
        }
    }
    if(hide && movie && (movie[0x48]&1)) {
        movie[0x48]&=~1;
        hiddenMovie=movie;
        hiddenOwner=groups;
        if(g_diagLog) {
            static unsigned reports=0;
            if(reports++<2) DLOG("HUD: suppressed native health group after fade");
        }
    }
}
}
static void InstallHudHook() {
    LOG("HUD: native headset damage feedback %d",damage_hud::Install());
    if(gameaddr::Verified()) {
        stock_health::tick=reinterpret_cast<stock_health::Tick>(A(0x1086B0B0));
        PatchCall(0x1080DF9B,0x1086B0B0,reinterpret_cast<void*>(&stock_health::Update),"HUD health fade");
    }
    static const uint8_t pro[5] = { 0x83, 0xEC, 0x7C, 0x53, 0x55 };   // sub esp,7Ch; push ebx; push ebp
    LOG("HUD setup hook %d", PatchJmpN(A(0x1080BB30), pro, 5, (void*)&Hook_HudSetup, (void**)&o_HudSetup));
}
static void InstallLegacyNpcFix() {
    if (g_cfg.fixBouncingNpcs && gameaddr::Verified()) {
        uint8_t* p = (uint8_t*)A(0x10493CB2);
        static const uint8_t expect[7] = { 0x80, 0xBB, 0xC2, 0x00, 0x00, 0x00, 0x00 };   // cmp byte [ebx+0C2h],0
        if (memcmp(p, expect, 7) == 0) {
            DWORD old; VirtualProtect(p + 2, 1, PAGE_EXECUTE_READWRITE, &old); p[2] = 0xC0; VirtualProtect(p + 2, 1, old, &old);
            FlushInstructionCache(GetCurrentProcess(), p, 7);
            LOG("NPC fix: rigid-body character controller only for archetypes with bUpdateRotation (animals)");
        } else LOG("NPC fix: unexpected bytes at 0x10493CB2, not applied");
    }
}
#include "common/vr_setup.h"
#include "vr_startup_worker.inl"
namespace jackalfix_vr {
static bool __cdecl StartGame(HINSTANCE instance,const char* args) {
    if (vr_startup::Direct() && !vr_startup::AllowLaunch()) return false;
    if (GetEnvironmentVariableW(L"FC2VR_FLAT",nullptr,0)) { vr_startup::flat=true; LOG("startup check: starting without VR, chosen in the launcher"); }
    if (g_cfg.enable && !vr_startup::flat) { vr_startup::PickRuntime(); args=vr_startup::Options(args); }
    if (!requested) return originalRunGame(instance,args);
    static std::once_flag once;
    std::call_once(once,[] {
        if (!g_cfg.enable) {
            Load(false);
            return;
        }
        char path[MAX_PATH];
        snprintf(path,sizeof path,"%sfc2vr.ini",g_dir);
        char choiceText[16]{};
        GetPrivateProfileStringA("VR","FixBouncingNpcs","auto",choiceText,sizeof choiceText,path);
        const int choice=!strcmp(choiceText,"1") ? 1 : (!strcmp(choiceText,"0") ? 0 : -1);
        g_cfg.fixBouncingNpcs=choice!=0;
        const bool jackal=Load(choice!=1);
        if (!threadHook) LogSettings();
        if (choice!=0 && !jackal) InstallLegacyNpcFix();
        if (jackal) LOG("NPC fix: Jackal Fix support check owns rigid characters");
        else if (choice==0) LOG("NPC fix: legacy patch disabled in fc2vr.ini");
    });
    return originalRunGame(instance,args);
}
}
static void InstallNpcFix() {
    if (!jackalfix_vr::deferredNpc) InstallLegacyNpcFix();
    if (g_cfg.npcFixThreads || jackalfix_vr::autoJobs || jackalfix_vr::nativePhysics) {
        g_sceneSchedulerReturn=VerifySceneSchedulerReturn();
        static const uint8_t pro[5] = { 0x83, 0xEC, 0x24, 0x53, 0x56 };   // sub esp,24h; push ebx; push esi
        bool ok = PatchJmpN(A(0x102B3E80), pro, 5, (void*)&Hook_IdealThreads, (void**)&o_IdealThreads);
        jackalfix_vr::threadHook=ok;
        LOG("NPC fix: thread-count hook %d", ok);
    }
    if (!jackalfix_vr::threadHook && !jackalfix_vr::deferredNpc) jackalfix_vr::LogSettings();
}

// LOD / draw-distance boost. The renderer's config object (this+0x2C in RenderFrame) holds the "Geometry"
// quality section at +0x660 (LodScale, KillLodScale, ... registered in 0x103F5xxx).
// LodLevel (ini, 1..8) scales every distance-type field up and every minimum-size field down by the same factor. The RealTree*MinSize fields hide tree parts that look small on screen: distant trunks
// (nodes) vanished while their leaves stayed.
struct LodField { int off; const char* name; int kind; float orig, written; bool have; };   // kind 0 = distance (x level), 1 = min size (/ level)
int g_noAntiPortals = 1, g_noVisTest = 1; float g_lodLevelIni = 2.0f; static float g_lodLevel = -1.0f;
static LodField g_lod[] = {
    { 0x6b4, "LodScale", 0 },
    { 0x6b8, "KillLodScale", 0 },
    { 0x6b0, "ClustersLodScale", 0 },
    { 0x6ac, "RealTreesLodScale", 0 },
    { 0x6a8, "RealTreeCapsMaxDistance", 0 },
    { 0x6c0, "DetailDistanceScaleModifier", 0 },
    { 0x6ec, "SceneObjectMinSize", 1 },
    { 0x6f0, "SceneObjectDepthPassMinSize", 1 },
    { 0x6e4, "ClusterObjectMinSize", 1 },
    { 0x6d4, "RealTreeLeafMinSize", 1 },
    { 0x6d8, "RealTreeHLeafMinSize", 1 },
    { 0x6dc, "RealTreeNodeMinSize", 1 },
};
bool g_lodOn = false; static volatile double g_macheteCalAt = 0; static XrPosef g_menuPoseX{};   // set from LodBoost at startup
static void ShowToast(const char* t);
#include "binocular_occlusion.inl"
static void ApplyLod(void* self) {
    KeepShadowSize();
    { static bool prev = false; bool k = (DevKey(VK_F2) & 0x8000) != 0; bool sh = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0, ct = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
      if (k && !prev && (sh || ct)) {   // Shift+F2 / Ctrl+F2: sharp-shadow reach up / down (live; ini ShadowRadialScale)
          g_cfg.shadowRadial += sh ? 0.5f : -0.5f; if (g_cfg.shadowRadial < 1.0f) g_cfg.shadowRadial = 1.0f; if (g_cfg.shadowRadial > 10.0f) g_cfg.shadowRadial = 10.0f;
          { float farR = 240.0f * g_cfg.shadowFarScale, medR = 60.0f * g_cfg.shadowRadial; if (medR > farR * 0.8f) { g_cfg.shadowFarScale = medR / 0.8f / 240.0f; if (g_cfg.shadowFarScale > 5.0f) g_cfg.shadowFarScale = 5.0f; } }
          ObserveNotebookSetting(notebook::Id::ShadowReach,g_cfg.shadowRadial);
          LOG("sun shadows: radial x%.1f -> sharp shadows reach %.0f m, medium %.0f m", g_cfg.shadowRadial, 20.0f * g_cfg.shadowRadial, 60.0f * g_cfg.shadowRadial);
          prev = k; } else
      if (k && !prev) { ToggleShadowCoverage("F2"); } prev = k; }
    {   // occlusion culling tested from the flat culling camera: anti-portals (occluder volumes inside rocks / hills) and
        // the visibility tests (occlusion queries) can hide what the eyes do see. CRenderConfig (*0x11609560) +0x70
        // DisableAntiPortals, +0x84 DisableVisibilityTest (ini DisableAntiPortals / DisableVisibilityTest).
        extern int g_noAntiPortals, g_noVisTest;
        {   // Home: cycle the two occlusion settings live (performance A/B tests); Pause: a marker line in the log
            // v202: the Home key (shared shadows on/off) removed - set in the launcher
            static bool prevP = false; bool p = (DevKey(VK_PAUSE) & 0x8000) != 0;
            if (p && !prevP) { static int n = 0; ++n; LOG("===== MARK %d (Pause key) =====", n); char t[48]; snprintf(t, sizeof t, "Log mark %d", n); ShowToast(t); }
            prevP = p;
        }
        if (gameaddr::Verified()) {
            namespace vis=fc2vr::render_visibility;
            const auto layout=gameaddr::Detect()==gameaddr::GOG ? vis::Gog : vis::Steam;
            const uintptr_t address=A(0x11609560);
            auto* defaults=address ? *reinterpret_cast<uint8_t**>(address) : nullptr;
            const uint32_t anti=g_noAntiPortals!=0, visibility=g_noVisTest!=0;
            // Dunia copies the template at construction and again on preset
            // refresh. Existing cullers read the renderer-owned copy.
            auto* live=self ? *reinterpret_cast<uint8_t**>(static_cast<uint8_t*>(self)+0x2c) : nullptr;
            if (vis::Matches(defaults,g_base,layout)) vis::Apply(defaults,anti,visibility);
            if (live!=defaults && vis::Matches(live,g_base,layout)) vis::Apply(live,anti,visibility);
            static uint8_t* lastLive=nullptr;
            if (live!=lastLive) {
                lastLive=live;
                LOG("render config %p: DisableAntiPortals = %u, DisableVisibilityTest = %u (template %p, live type verified=%d)",
                    live,anti,visibility,defaults,int(vis::Matches(live,g_base,layout)));
            }
        }
    }
    if (g_lodLevel < 0) { g_lodLevel = g_lodLevelIni; if (g_lodLevel < 1.0f) g_lodLevel = 1.0f; if (g_lodLevel > 8.0f) g_lodLevel = 8.0f; }
    if (!self || g_lodLevel <= 1.0f) return;   // v199: LOD left to the game
    uint8_t* cfg = *(uint8_t**)((uint8_t*)self + 0x2C);
    if (!cfg || IsBadReadPtr(cfg + 0x660, 0xA0)) return;
    static bool logged = false, bad = false;
    if (bad) return;
    { float ls = *(float*)(cfg + 0x6b4), ks = *(float*)(cfg + 0x6b8);
      if (!g_lod[0].have && !(ls > 0.01f && ls < 100.f && ks > 0.01f && ks < 100.f)) { bad = true; LogWrite("LOD config at %p looks wrong (LodScale %g, KillLodScale %g); LOD boost disabled", (void*)cfg, ls, ks); return; } }
    // Loading with the boost already on left many objects, buildings and trees missing until the level was stepped
    // down to x1 (logs: Ctrl+F4 pressed down to x1.0 after every load). So the world loads at the game's own values
    // (x1) and the boost is brought in afterwards, in steps of 0.5 (as the key presses did): x1 until 2 s after the
    // controls leave a loading screen (or the game resets the values), then +0.5 every 0.3 s.
    static double rampBase = -1; static bool wasNormal = true; static double notNormalSince = 0; static float lastLevel = -1;
    double now = NowMs();
    { bool ld = controls::LoadingControls();   // "wasNormal" = not on the loading-screen controls
      if (ld && wasNormal) notNormalSince = now;
      if (!ld && !wasNormal && notNormalSince > 0 && now - notNormalSince > 1500.0) rampBase = now;
      if (ld && notNormalSince > 0 && now - notNormalSince > 1500.0) rampBase = -2;   // a loading screen: hold at x1
      wasNormal = !ld; }
    for (auto& f : g_lod) { float v = *(float*)(cfg + f.off); if (!f.have || v != f.written) { rampBase = now; break; } }
    float level = g_lodLevel;
    if (rampBase == -2) level = 1.0f;
    else if (rampBase >= 0) {
        double t = now - rampBase - 2000.0;
        level = t < 0 ? 1.0f : fminf(g_lodLevel, 1.0f + 0.5f * (float)(1 + (int)(t / 300.0)));
        if (level >= g_lodLevel) rampBase = -1;
    }
    if (level != lastLevel) { static int nl = 0; if (nl++ < 60) LOG("LOD: level x%.1f%s", level, level >= g_lodLevel ? " (full)" : ""); lastLevel = level; }
    for (auto& f : g_lod) {
        float& v = *(float*)(cfg + f.off);
        if (!f.have || v != f.written) { f.orig = v; f.have = true; }   // first time, or the game reloaded its settings
        float want = !g_lodOn ? f.orig : f.kind == 0 ? f.orig * level : f.orig / level;
        v = want; f.written = want;
    }

    if (!logged) { logged = true; char b[512]; int o = snprintf(b, sizeof b, "LOD config at %p:", (void*)cfg);
        for (auto& f : g_lod) o += snprintf(b + o, sizeof b - o, " %s=%g", f.name, f.orig); LogWrite("%s (level %g, %s)", b, g_lodLevel, g_lodOn ? "on" : "off"); }
}
static void __fastcall Hook_RenderFrame(void* self) {
    ApplyLod(self);
    g_tRFStart = NowMs();
    if (g_tPresentEnd > 0) g_sec.sim += g_tRFStart - g_tPresentEnd;
    g_tHookStart = g_tHookEnd = 0;
    perf::SetPhase(perf::P_RFPRE);
    Trace("RF>");
    if (g_capState == 2) TraceMark("RenderFrame begin");
    ULONG64 cyc0 = 0; QueryThreadCycleTime(GetCurrentThread(), &cyc0);
    o_RenderFrame(self);
    { ULONG64 cyc1 = 0; QueryThreadCycleTime(GetCurrentThread(), &cyc1); g_rfCycles += cyc1 - cyc0; }
    if (g_capState == 2) TraceMark("RenderFrame end");
    Trace("RF<");
    perf::SetPhase(perf::P_MID);
    g_tRFEnd = NowMs();
    g_rfMs += g_tRFEnd - g_tRFStart;
    if (g_tHookStart > 0) { g_sec.rfPre += g_tHookStart - g_tRFStart; g_sec.hook += g_tHookEnd - g_tHookStart; g_sec.rfPost += g_tRFEnd - g_tHookEnd; }
}
static RenderViewport_t o_RenderViewport = nullptr;
static Present_t        o_Present = nullptr;

static bool g_stereoOn = true;
static float g_detailT = 0; static double* g_detailLastWaitPtr = nullptr;   // adaptive detail (0 = flat FOV for LOD)
static int g_cullMode = 1;   // F6: 0 = wide VR culling camera, 1 = wide planes + flat FOV/projection, 2 = game's own culling camera
static bool g_xrFailed = false;
static bool g_eyesThisFrame = false;
static bool g_vpThisPresent = false;
static int g_fovMode = 2;   // 0 = headset's own frustums, 1 = symmetric, 2 = symmetric + hidden overscan border (F3 cycles)
static bool g_vpEyes = false, g_screenFrame = false, g_screenNativeLoading = false; static xr::FrameViews g_screenFv;
// Frame-path recorder: one letter per presented frame, logged as runs when the pattern changes.
// E = stereo eyes, Z = scope screen, Q = flat screen inside a VP frame, S = flat screen (menu/loading), x = backbuffer
// size mismatch (nothing submitted), - = no backbuffer.
static char g_pathLast = 0; static int g_pathRun = 0; static char g_pathLine[256]; static int g_pathLen = 0; static DWORD g_pathT = 0;
static void PathFlush() { if (g_pathLen) { LogWrite("frames: %.*s", g_pathLen, g_pathLine); g_pathLen = 0; } }
static void PathNote(char c) {
    if (!g_log) return;
    if (g_pathLen && GetTickCount() - g_pathT > 1000) { g_pathT = GetTickCount(); if (g_pathLast) g_pathLen += snprintf(g_pathLine + g_pathLen, sizeof g_pathLine - g_pathLen, "(%c%d...) ", g_pathLast, g_pathRun); PathFlush(); }
    if (c == g_pathLast) { ++g_pathRun; return; }
    if (g_pathLast) { g_pathLen += snprintf(g_pathLine + g_pathLen, sizeof g_pathLine - g_pathLen, "%c%d ", g_pathLast, g_pathRun); }
    bool interesting = g_pathLast && (g_pathLast != 'E' || c != 'E');
    g_pathLast = c; g_pathRun = 1;
    if (g_pathLen > 200 || (!interesting && g_pathLen)) PathFlush();
    if (GetTickCount() - g_pathT > 2000) { g_pathT = GetTickCount(); PathFlush(); }
}
// Scope / binocular mode: while the game zooms (camera FOV well below its normal value) the frame is rendered flat,
// as the game does, and shown as a single screen in front of the player with black around it (as CrysisVR does).
static bool g_scopeOn = false, g_scopeFrame = false; static volatile bool g_twoHandGrip = false;
static fc2vr::presentation::ScopeRelease g_scopeRelease;
static void ObserveLoadingReference(bool loading) {
    if(!loading)return;
    outposts::ObserveCampaignLoading();
    g_viewRef={};
    arms::SetLoadingTransition(true);
    if(!g_loadingReference.Observe(NowMs()))return;
    g_ref.valid=false;g_scopeOn=false;g_twoHandGrip=false;g_scopeRelease.Reset();
    arms::SubmitFrame({});controls::SetLeftGripClaimed(false);
    controls::SetBodyForward(0,-1,false,false);
    g_rsEpoch=arms::ResetRoomScale();g_rsApplied={};
    for(auto& pending:g_rsPending)pending={};g_rsPendingCount=0;
    LOG("tracking-162: loading invalidated world poses and room-scale reference");
}
static float g_fovBase = 0.0f;
static XrPosef g_scopePose{};
static xr::FrameViews g_scopeFv;
static bool TrackedLookOwnsMouse() {
    return controls::Active() && !controls::MenuControls() && !controls::LoadingControls()
        && (controls::LocomotionControls() || controls::MountedWeapon() || controls::VehicleMode());
}
// Some window paths deliver mouse movement as a message even when the game
// has a DirectInput device. Filter only the VR game window's look movement.
static std::atomic<HWND> g_mouseWindow{nullptr};
static LRESULT CALLBACK FilterGameplayMouse(int code,WPARAM removed,LPARAM param) {
    if(code==HC_ACTION && removed==PM_REMOVE) {
        auto* msg=reinterpret_cast<MSG*>(param);
        if(msg->message==WM_MOUSEMOVE && msg->hwnd==g_mouseWindow.load() && TrackedLookOwnsMouse()) {
            msg->message=WM_NULL;
            if(g_cfg.controllerDiagnostics) {
                static ULONGLONG last=0;
                if(GetTickCount64()-last>=500) {last=GetTickCount64();LOG("VR mouse: discarded desktop look in gameplay");}
            }
        }
    }
    return CallNextHookEx(nullptr,code,removed,param);
}
static void WatchGameMouse(HWND window) {
    static HHOOK hook=nullptr;
    if(!window || window==g_mouseWindow.load())return;
    DWORD process=0;
    const DWORD thread=GetWindowThreadProcessId(window,&process);
    if(!thread || process!=GetCurrentProcessId())return;
    if(hook)UnhookWindowsHookEx(hook);
    hook=SetWindowsHookExW(WH_GETMESSAGE,FilterGameplayMouse,nullptr,thread);
    g_mouseWindow=hook?window:nullptr;
}
static IDXGISwapChain* g_swap = nullptr;
static UINT g_xrW = 0, g_xrH = 0;      // backbuffer size the XR swapchains were created for
static bool g_haveDevice = false;

// The engine resizes the swap chain via ResizeBuffers (0x1042060C) and ignores failure, so we must
// never keep a reference to the backbuffer across frames. Fetch per use and release immediately.
static ID3D10Texture2D* AcquireBackbuffer(D3D10_TEXTURE2D_DESC* desc = nullptr) {
    uint8_t* drv = *(uint8_t**)A(eng::GraphicsDriver);
    IDXGISwapChain* sc = drv ? *(IDXGISwapChain**)(drv + 0x40) : nullptr;
    ID3D10Texture2D* bb = nullptr;
    if (!sc || FAILED(sc->GetBuffer(0, __uuidof(ID3D10Texture2D), (void**)&bb))) return nullptr;
    if (desc) bb->GetDesc(desc);
    static UINT lastW = 0, lastH = 0;
    D3D10_TEXTURE2D_DESC d; bb->GetDesc(&d);
    if (d.Width != lastW || d.Height != lastH) { LogWrite("backbuffer is now %ux%u", d.Width, d.Height); lastW = d.Width; lastH = d.Height; }
    return bb;
}


// ---- off-screen eye targets (headset resolution, independent of the desktop backbuffer)
static bool HideDesktopMirror() {
    return desktop_mirror::Hidden(g_cfg.desktopMirror != 0, g_cfg.enable,
                                 xr::Ready(), xr::SessionRunning());
}

static void* g_eyeRT = nullptr;              // engine colour target object
static void* g_eyeDepth = nullptr;           // engine depth target object
static ID3D10Texture2D* g_eyeDepthTex = nullptr;   // its D3D10 texture (DLSS reads depth from it)
static ID3D10Texture2D* g_eyeLinTex = nullptr;     // the engine's linear depth target (metres), found by the census
#include "reload_round_draw.inl"
static V3 Cross(V3 a, V3 b);
#include "wrist_ammo.inl"
#include "fit_room_walls.inl"
static int g_eyePos[2] = { 0, 0 };

static bool Readable(const void* p, size_t n) {
    MEMORY_BASIC_INFORMATION m;
    if (!p || !VirtualQuery(p, &m, sizeof(m)) || m.State != MEM_COMMIT) return false;
    if (m.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return false;
    return (uintptr_t)p + n <= (uintptr_t)m.BaseAddress + m.RegionSize;
}
// The D3D10 texture behind an engine render-target / view object (up to two levels down), matched by COM vtable.
static ID3D10Texture2D* ShTex(void* obj) {
    static uintptr_t vt = 0;
    if (!vt) {
        D3D10_TEXTURE2D_DESC td{}; td.Width = td.Height = 1; td.MipLevels = td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1; td.BindFlags = D3D10_BIND_RENDER_TARGET;
        ID3D10Texture2D* probe = nullptr; if (!g_dev10 || FAILED(g_dev10->CreateTexture2D(&td, nullptr, &probe))) return nullptr;
        vt = *(uintptr_t*)probe; probe->Release();
    }
    auto scan = [&](uint8_t* base, int depth, auto& self) -> ID3D10Texture2D* {
        if (!Readable(base, 0x60)) return nullptr;
        for (int off = 0; off < 0x60; off += 4) { uint8_t* p = *(uint8_t**)(base + off); if (Readable(p, 4) && *(uintptr_t*)p == vt) return (ID3D10Texture2D*)p; }
        if (depth < 2) for (int off = 4; off < 0x60; off += 4) { uint8_t* p = *(uint8_t**)(base + off); if (p && p != base && Readable(p, 0x60)) if (ID3D10Texture2D* r = self(p, depth + 1, self)) return r; }
        return nullptr;
    };
    static void* ko[32]; static ID3D10Texture2D* kt[32]; static int kn = 0;   // engine objects are pooled: cache
    for (int k = 0; k < 32; ++k) if (ko[k] == obj && kt[k]) return kt[k];
    ID3D10Texture2D* t = scan((uint8_t*)obj, 0, scan);
    if (t) { ko[kn] = obj; kt[kn] = t; kn = (kn + 1) & 31; }
    return t;
}
// Find the ID3D10Texture2D held (directly or one level down) by an engine render-target object,
// by matching the COM vtable of a real D3D10 texture from the same device and the expected size.
static ID3D10Texture2D* FindTexture(void* obj, UINT w, UINT h, UINT needBind = 0) {
    D3D10_TEXTURE2D_DESC td{}; td.Width = td.Height = 1; td.MipLevels = td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1; td.BindFlags = D3D10_BIND_RENDER_TARGET;
    ID3D10Texture2D* probe = nullptr;
    if (FAILED(g_dev10->CreateTexture2D(&td, nullptr, &probe))) return nullptr;
    uintptr_t vt = *(uintptr_t*)probe; probe->Release();
    auto scan = [&](uint8_t* base, int depth, auto& self) -> ID3D10Texture2D* {
        if (!Readable(base, 0x200)) return nullptr;
        for (int off = 0; off < 0x200; off += 4) {
            uint8_t* p = *(uint8_t**)(base + off);
            if (!Readable(p, 4)) continue;
            if (*(uintptr_t*)p == vt) {
                ID3D10Texture2D* t = (ID3D10Texture2D*)p; D3D10_TEXTURE2D_DESC d; t->GetDesc(&d);
                if (d.Width == w && d.Height == h && (d.BindFlags & needBind) == needBind) { LOG("eye texture found at +0x%x (depth %d) fmt=%d bind=0x%x", off, depth, (int)d.Format, d.BindFlags); return t; }
            } else if (depth == 0) {
                if (ID3D10Texture2D* r = self(p, 1, self)) return r;
            }
        }
        return nullptr;
    };
    return scan((uint8_t*)obj, 0, scan);
}
static bool CreateEyeTargets(UINT w, UINT h) {
    g_eyeRT = ((CreateColorTarget_t)A(eng::CreateColorTarget))((int)w, (int)h, 1, eng::EngineFmtLDR, 1, 0, 0, 0, 1, 2);
    g_eyeDepth = ((CreateDepthTarget_t)A(eng::CreateDepthTarget))((int)w, (int)h, 0x4B, 1, 0, 0, 0);
    LOG("engine eye targets %ux%u: colour=%p depth=%p", w, h, g_eyeRT, g_eyeDepth);
    if (!g_eyeRT || !g_eyeDepth) return false;
    g_eyeTex = FindTexture(g_eyeRT, w, h);
    if (!g_eyeTex) { LOG("could not locate the D3D10 texture inside the eye target"); return false; }
    g_eyeTex->AddRef();
    g_eyeDepthTex = FindTexture(g_eyeDepth, w, h, D3D10_BIND_DEPTH_STENCIL);
    if (g_eyeDepthTex) g_eyeDepthTex->AddRef(); else LOG("eye depth texture not found (DLSS unavailable)");
    g_eyeSize[0] = (int)w; g_eyeSize[1] = (int)h;
    return true;
}

// Enable=2: flat diagnostics. Same hooks and counters, no OpenXR, normal flat rendering.
static void FlatDiagEnsureDevice() {
    if (g_haveDevice) return;
    uint8_t* drv = *(uint8_t**)A(eng::GraphicsDriver);
    if (!drv || *(uintptr_t*)drv != A(eng::DriverVtableD3D10)) return;
    IDXGISwapChain* sc = *(IDXGISwapChain**)(drv + 0x40);
    if (!sc || FAILED(sc->GetDevice(__uuidof(ID3D10Device), (void**)&g_dev10))) return;
    g_haveDevice = true;
    HookDeviceVtable(g_dev10);
    g_profArmed = true;
    LOG("flat diagnostics mode: device hooked");
}
static ID3D10RenderTargetView* g_hudRTV = nullptr;
static ID3D10Texture2D* g_preUi = nullptr;        // copy of the finished 3D eye image before the UI is drawn
static ID3D10RenderTargetView* g_eyeRTV = nullptr; // our view of the eye texture (for clearing)
static void InstallUiPatches();
static void ShowToast(const char* t);
static bool EnsureXr() {
    if (xr::Ready()) return true;
    if (g_xrFailed || vr_startup::flat) return false;
    uint8_t* drv = *(uint8_t**)A(eng::GraphicsDriver);
    if (!drv || *(uintptr_t*)drv != A(eng::DriverVtableD3D10)) { vr_startup::Schedule(1); LOG("not the D3D10 renderer; VR disabled"); g_xrFailed = true; return false; }
    if (!g_haveDevice) {
        g_swap = *(IDXGISwapChain**)(drv + 0x40);
        if (!g_swap || FAILED(g_swap->GetDevice(__uuidof(ID3D10Device), (void**)&g_dev10))) {
            vr_startup::Schedule(2); LOG("could not get D3D10 device"); g_xrFailed = true; return false;
        }
        g_haveDevice = true;
        HookDeviceVtable(g_dev10);
        {
            void* engDev = *(void**)(drv + 0x38);
            LOG("engine device at drv+0x38 = %p (g_dev10 %p), vtables %p / %p", engDev, (void*)g_dev10, engDev ? *(void**)engDev : nullptr, *(void**)g_dev10);
            if (engDev && *(void**)engDev != *(void**)g_dev10) HookDrawTable(*(void***)engDev, "engine");
            InstallInlineDrawHooks();
        }
        if (g_cfg.profile) { perf::GpuInit(g_dev10); if (g_cfg.profile==1) perf::StartSampler(GetCurrentThreadId()); }
    }
    static DWORD nextTry = 0;
    if (GetTickCount() < nextTry) return false;
    D3D10_TEXTURE2D_DESC bbd;
    ID3D10Texture2D* bb = AcquireBackbuffer(&bbd);
    if (!bb) return false;
    bb->Release();
    LogVA("before XR init");
    uint32_t rw = 0, rh = 0;
    if (!xr::InitInstance(g_dev10, rw, rh)) {
        if (xr::Fatal()) { vr_startup::Schedule(3); LOG("OpenXR init failed: %s (VR disabled for this run)", xr::LastError()); g_xrFailed = true; return false; }
        LOG("OpenXR init failed: %s (retrying in 5 s)", xr::LastError());
        vr_startup::Waiting(4000);
        nextTry = GetTickCount() + 5000;
        return false;
    }
    if (!g_eyeTex) {
        UINT w = (UINT)(rw * g_cfg.renderScale * (1.0f + g_cfg.overscanH) + 0.5f) & ~1u, h = (UINT)(rh * g_cfg.renderScale * (1.0f + g_cfg.overscanV) + 0.5f) & ~1u;
        const float rr = dlssfc2::RenderRatio();
        UINT tw = w, th = h;
        if (rr < 0.999f) { tw = (UINT)(w * rr + 0.5f) & ~1u; th = (UINT)(h * rr + 0.5f) & ~1u; }
        if (!CreateEyeTargets(tw, th)) LOG("falling back to rendering eyes in the backbuffer (%ux%u)", bbd.Width, bbd.Height);
        else if (tw != w) {
            g_upscale = true; g_outSize[0] = (int)w; g_outSize[1] = (int)h;
            xr::SetEyeOutputSize(w, h); dlssfc2::SetOutputSize(w, h);
            LOG("DLSS upscaling: eyes render %ux%u (%.0f%%), shown %ux%u", tw, th, rr * 100.0f, w, h);
            if (IniF("DlssLodBias", 1) != 0) g_lodBias = log2f((float)tw / (float)w);
            if (afw::Wanted()) { afw::Toggle(); LOG("AFW is off with DLSS upscaling (it needs DLAA)"); }
        }
    }
    D3D10_TEXTURE2D_DESC eyed = bbd;
    if (g_eyeTex) g_eyeTex->GetDesc(&eyed);
    if (!xr::InitSwapchains(eyed, bbd)) { vr_startup::Schedule(4); LOG("OpenXR swapchain init failed: %s (VR disabled for this run)", xr::LastError()); g_xrFailed = true; return false; }
    xr::SetEyeFilter(&dlssfc2::Evaluate11);
    dlssfc2::SetNotify(&ShowToast);
    g_xrW = eyed.Width; g_xrH = eyed.Height; g_scrW = bbd.Width; g_scrH = bbd.Height;
    if (g_cfg.hudLayer && xr::HudTexture() && g_eyeTex) {
        D3D10_TEXTURE2D_DESC ed; g_eyeTex->GetDesc(&ed); ed.MiscFlags = 0; ed.BindFlags = D3D10_BIND_RENDER_TARGET | D3D10_BIND_SHADER_RESOURCE;
        if (SUCCEEDED(g_dev10->CreateTexture2D(&ed, nullptr, &g_preUi)) && SUCCEEDED(g_dev10->CreateRenderTargetView(g_eyeTex, nullptr, &g_eyeRTV)))
            g_hudRTV = g_eyeRTV;   // marks the HUD path as available
    }
    if (g_cfg.uiMode == 2 && xr::HudTexture() && !g_uiLayerRTV) {
        if (FAILED(g_dev10->CreateRenderTargetView(xr::HudTexture(), nullptr, &g_uiLayerRTV))) { g_uiLayerRTV = nullptr; LOG("UI layer RTV failed; falling back to UiMode 1"); g_cfg.uiMode = 1; }
        if (xr::ReticleTexture() && FAILED(g_dev10->CreateRenderTargetView(xr::ReticleTexture(), nullptr, &g_uiRetRTV))) g_uiRetRTV = nullptr;
        if (xr::PromptTexture() && FAILED(g_dev10->CreateRenderTargetView(xr::PromptTexture(), nullptr, &g_promptRTV))) g_promptRTV = nullptr;
    }
    if (g_cfg.uiMode == 2 && !g_uiLayerRTV) g_cfg.uiMode = 1;
    if (g_cfg.uiMode && !g_hudRTV) { InstallUiPatches(); LOG("UI mode %d: depth %.1f m, scale %.2f, scope %d (RSSetViewports hook %s)", g_cfg.uiMode, g_cfg.uiDepth, g_cfg.uiScale, g_cfg.uiScope, t_RSSetVP ? "on" : "MISSING"); }
    if (g_hudRTV) {
        InstallUiPatches();
        LOG("HUD layer on (distance %.2f m, %.0f deg)", g_cfg.hudDistance, g_cfg.hudFov);
    }
    LogVA("after XR init");
    return true;
}

static void Hotkeys(const XrPosef* head) {
#if defined(FC2VR_TREE_FRAME_CAPTURE)
    static bool captureHeld = false;
    const bool captureKey = (GetAsyncKeyState(VK_F12) & 0x8000)
        && (GetAsyncKeyState(VK_CONTROL) & 0x8000) && (GetAsyncKeyState(VK_MENU) & 0x8000)
        && !(GetAsyncKeyState(VK_SHIFT) & 0x8000);
    if (captureKey && !captureHeld) {
        DWORD pid = 0;
        GetWindowThreadProcessId(GetForegroundWindow(), &pid);
        if (pid == GetCurrentProcessId()) tree_frame_capture::Arm();
    }
    captureHeld = captureKey;
#endif
#if defined(FC2VR_TREE_FOG_TEST)
    static bool treeShadowKeyHeld = false;
    const bool treeShadowKey = (DevKey(VK_F12) & 0x8000)
        && (GetAsyncKeyState(VK_CONTROL) & 0x8000) && (GetAsyncKeyState(VK_MENU) & 0x8000)
        && !(GetAsyncKeyState(VK_SHIFT) & 0x8000);
    if (treeShadowKey && !treeShadowKeyHeld)
        ShowToast(tree_fog_test::ToggleShadows() ? "Tree sun shadows: BYPASSED" : "Tree sun shadows: STOCK");
    treeShadowKeyHeld = treeShadowKey;
#endif
    static bool prevR = false, prevT = false;
    bool r = (GetAsyncKeyState(g_cfg.recenterKey) & 0x8000) != 0;
    bool t = (GetAsyncKeyState(g_cfg.toggleKey) & 0x8000) != 0;
    if (r && !prevR && head) { DoRecenter(*head); g_refYTime = NowMs(); }
    if (t && !prevT) { g_stereoOn = !g_stereoOn; LOG("stereo %s", g_stereoOn ? "on" : "off"); }
    { static bool prevF4 = false; bool f4 = (DevKey(VK_F4) & 0x8000) != 0 && !(GetAsyncKeyState(VK_MENU) & 0x8000);   // v231: 3 s motion trace
      bool sh = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
      if (f4 && !prevF4 && sh && !(GetAsyncKeyState(VK_CONTROL) & 0x8000)) { g_framePacing = !g_framePacing; g_paceClock = {}; LOG("frame pacing %d (Shift+F4)", g_framePacing); ShowToast(g_framePacing ? "Frame pacing: ON" : "Frame pacing: OFF"); }
      if (f4 && !prevF4 && (GetAsyncKeyState(VK_CONTROL) & 0x8000)) cbcap::Arm(sh); else
      if (f4 && !prevF4 && !sh && !(GetAsyncKeyState(VK_CONTROL) & 0x8000)) { bool on = arms::ClavFix(true); LOG("shoulder fix %d (F4)", on); ShowToast(on ? "Shoulder fix: ON" : "Shoulder fix: OFF (old arms)"); }

      prevF4 = f4; }
    { static bool p7 = false; static float keep = 0.2f; bool k7 = (DevKey(VK_F7) & 0x8000) && (GetAsyncKeyState(VK_CONTROL) & 0x8000) && !(GetAsyncKeyState(VK_MENU) & 0x8000); if (k7 && !p7) {   // matched scene -> previous -> latest -> off
        if (g_cfg.vehicleViewSmooth > 0 && g_cfg.vehicleViewMatchNative) { g_cfg.vehicleViewMatchNative=0; g_cfg.vehicleViewPrev=1; }
        else if (g_cfg.vehicleViewSmooth > 0 && g_cfg.vehicleViewPrev) g_cfg.vehicleViewPrev = 0;
        else if (g_cfg.vehicleViewSmooth > 0) { keep = g_cfg.vehicleViewSmooth; g_cfg.vehicleViewSmooth = 0; }
        else { g_cfg.vehicleViewSmooth = keep; g_cfg.vehicleViewPrev = 1; g_cfg.vehicleViewMatchNative=1; }
        LOG("vehicle view smoothing %.2f match %d previous %d (Ctrl+F7)", g_cfg.vehicleViewSmooth,g_cfg.vehicleViewMatchNative,g_cfg.vehicleViewPrev);
        ShowToast(g_cfg.vehicleViewSmooth <= 0 ? "Vehicle view: OFF (head bone)" : g_cfg.vehicleViewMatchNative ? "Vehicle view: matched scene" : g_cfg.vehicleViewPrev ? "Vehicle view: previous update" : "Vehicle view: latest update"); } p7 = k7; }
    {   // v234 test 54: Ctrl+F11 switches the end-of-frame handover (GPU / render thread waits) for a before/after measurement
        static bool p = false; bool k = (DevKey(VK_F11) & 0x8000) && (GetAsyncKeyState(VK_CONTROL) & 0x8000);   // 1.0.4: dev key
        if (k && !p) { bool on = !xr::GpuHandover(); xr::SetGpuHandover(on); ShowToast(!xr::GpuHandoverAvailable() ? "Frame handover: GPU mode unavailable (see log)" : xr::GpuHandover() ? "Frame handover: GPU (new)" : "Frame handover: CPU waits (old)"); }
        p = k; }
    {   // v234 test: Ctrl+F10 cycles the view's body clock 2 (drawn update) -> 1 (latest update, 1.0.3) -> 0 (game camera)
        static bool p = false; bool k = (DevKey(VK_F10) & 0x8000) && (GetAsyncKeyState(VK_CONTROL) & 0x8000);   // 1.0.4: dev key
        if (k && !p) { g_camBodyClock = g_camBodyClock == 2 ? 1 : g_camBodyClock == 1 ? 0 : 2; LOG("camera body clock %d (Ctrl+F10)", g_camBodyClock);
            ShowToast(g_camBodyClock == 2 ? "View: 2 drawn body update (new)" : g_camBodyClock == 1 ? "View: 1 latest body update (1.0.3)" : "View: 0 game camera"); }
        p = k; }
    { static bool p5 = false; bool k5 = (DevKey(VK_F5) & 0x8000) && (GetAsyncKeyState(VK_CONTROL) & 0x8000); if (k5 && !p5) { bool on = arms::LocalFrameToggle(); LOG("arm local frame %d (Ctrl+F5)", on); ShowToast(on ? "Arm precision fix: ON" : "Arm precision fix: OFF"); } p5 = k5; }
    {   // v232 test keys (jitter A/B): Insert = DLSS on/off, Page Down = DLSS debug mode (1 = no sub-pixel jitter)
        static bool pI = false, pN = false; bool i = (DevKey(VK_INSERT) & 0x8000) != 0, nx = (DevKey(VK_NEXT) & 0x8000) != 0;
        if (i && !pI) dlssfc2::Toggle(); if (nx && !pN) dlssfc2::CycleDebug(); pI = i; pN = nx; }
    { static bool prevF10 = false; bool f10 = (DevKey(VK_F10) & 0x8000) != 0; if (f10 && !prevF10) g_traceLeft = 4; prevF10 = f10; }
    { static bool prevF3 = false; bool f3 = (DevKey(VK_F3) & 0x8000) != 0; if (f3 && !prevF3) { g_fovMode = (g_fovMode + 1) % 3; static const char* nm[3] = { "headset frustums", "symmetric", "symmetric + overscan" }; LOG("eye frustum mode %d: %s", g_fovMode, nm[g_fovMode]); } prevF3 = f3; }
    { static bool prevF5 = false; bool f5 = (DevKey(VK_F5) & 0x8000) != 0; if (f5 && !prevF5) { g_cfg.uiScope = (g_cfg.uiScope + 1) % 4; LOG("UI scope %d", g_cfg.uiScope); } prevF5 = f5; }
    { static bool prevF6 = false; bool f6 = (DevKey(VK_F6) & 0x8000) != 0; if (f6 && !prevF6 && !(GetAsyncKeyState(VK_CONTROL) & 0x8000)) { g_cullMode = (g_cullMode + 1) % 4; static const char* cn[4] = { "wide VR camera", "wide planes + flat FOV/projection, wide water reflection (default)", "game's own camera", "wide planes/projection + flat FOV (water-safe)" }; LOG("cull mode %d: %s", g_cullMode, cn[g_cullMode]);ObserveNotebookSetting(notebook::Id::CullMode,float(g_cullMode)); } prevF6 = f6; }
    { static bool prevF7 = false; bool f7 = (DevKey(VK_F7) & 0x8000) != 0 && !(GetAsyncKeyState(VK_MENU) & 0x8000); if (f7 && !prevF7) dlssfc2::ArmCapture(); if (f7 && !prevF7 && g_capState == 0) { g_capState = 1; LOG("capture armed"); } prevF7 = f7; }
    prevR = r; prevT = t;
}


// ---- F7 capture: save the left-eye image and the backbuffer as BMPs and log every viewport call in that frame.
static void SaveTexBmp(ID3D10Texture2D* src, const char* name, int step) {
    if (!src || !g_dev10) return;
    D3D10_TEXTURE2D_DESC d; src->GetDesc(&d);
    if (d.SampleDesc.Count != 1) { LOG("capture %s: MSAA texture skipped", name); return; }
    D3D10_TEXTURE2D_DESC sd = d; sd.Usage = D3D10_USAGE_STAGING; sd.BindFlags = 0; sd.CPUAccessFlags = D3D10_CPU_ACCESS_READ; sd.MiscFlags = 0; sd.MipLevels = 1;
    ID3D10Texture2D* st = nullptr;
    if (FAILED(g_dev10->CreateTexture2D(&sd, nullptr, &st))) { LOG("capture %s: staging failed", name); return; }
    g_dev10->CopySubresourceRegion(st, 0, 0, 0, 0, src, 0, nullptr);
    D3D10_MAPPED_TEXTURE2D m;
    if (SUCCEEDED(st->Map(0, D3D10_MAP_READ, 0, &m))) {
        int w = (int)d.Width / step, h = (int)d.Height / step, row = (w * 3 + 3) & ~3;
        static int capN = 0; if (strstr(name, "eye0")) ++capN;
        char path[MAX_PATH]; snprintf(path, MAX_PATH, "%s%d_%s", g_dir, capN, name);
        FILE* f = fopen(path, "wb");
        if (f) {
            uint8_t hdr[54] = { 'B', 'M' }; *(uint32_t*)(hdr + 2) = 54 + row * h; *(uint32_t*)(hdr + 10) = 54; *(uint32_t*)(hdr + 14) = 40;
            *(int32_t*)(hdr + 18) = w; *(int32_t*)(hdr + 22) = h; *(uint16_t*)(hdr + 26) = 1; *(uint16_t*)(hdr + 28) = 24;
            fwrite(hdr, 1, 54, f);
            uint8_t* line = (uint8_t*)calloc(row, 1);
            bool bgra = d.Format == DXGI_FORMAT_B8G8R8A8_UNORM || d.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
            for (int y = h - 1; y >= 0; --y) {
                const uint8_t* sr = (const uint8_t*)m.pData + (size_t)(y * step) * m.RowPitch;
                bool half4 = d.Format == DXGI_FORMAT_R16G16B16A16_FLOAT, f4 = d.Format == DXGI_FORMAT_R32G32B32A32_FLOAT;
                int bpp = half4 ? 8 : f4 ? 16 : 4;
                auto h2f = [](uint16_t h) -> float { uint32_t e = (h >> 10) & 31, m = h & 1023; float v = e == 0 ? m / 16777216.0f : e == 31 ? 65504.0f : ldexpf(1.0f + m / 1024.0f, (int)e - 15); return (h & 0x8000) ? -v : v; };
                auto to8 = [](float v) -> uint8_t { v = v / (1.0f + v); if (!(v > 0)) v = 0; return (uint8_t)(powf(v, 1.0f / 2.2f) * 255.0f + 0.5f); };   // tone-mapped
                for (int x = 0; x < w; ++x) { const uint8_t* px = sr + (size_t)x * step * bpp;
                    if (half4 || f4) {
                        float c[4]; for (int k = 0; k < 4; ++k) c[k] = half4 ? h2f(((const uint16_t*)px)[k]) : ((const float*)px)[k];
                        if (strstr(name, "alpha")) { line[x * 3] = line[x * 3 + 1] = line[x * 3 + 2] = to8(c[3]); continue; }
                        line[x * 3 + 0] = to8(c[2]); line[x * 3 + 1] = to8(c[1]); line[x * 3 + 2] = to8(c[0]); continue;
                    }
                    if (strstr(name, "alpha")) { line[x * 3] = line[x * 3 + 1] = line[x * 3 + 2] = px[3]; continue; }
                    line[x * 3 + 0] = bgra ? px[0] : px[2]; line[x * 3 + 1] = px[1]; line[x * 3 + 2] = bgra ? px[2] : px[0]; }
                fwrite(line, 1, row, f);
            }
            free(line); fclose(f);
            LOG("capture: wrote %s (%dx%d from %ux%u fmt=%d)", name, w, h, d.Width, d.Height, (int)d.Format);
        }
        st->Unmap(0);
    }
    st->Release();
}
typedef void (__fastcall *Render2DView_t)(void*, void*, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
static Render2DView_t o_Render2DView = nullptr;
static void __fastcall Hook_Render2DView(void* self, void* edx, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4, uint32_t a5) {
    if (g_capState == 2) LogWrite("capture: Render2DView self=%p a=%08x %08x %08x %08x %08x", self, a1, a2, a3, a4, a5);
    o_Render2DView(self, edx, a1, a2, a3, a4, a5);
}

// ---- HUD / menus as a separate layer. The game draws its UI at the end of every 3D dispatch, inside the frame
// execute function 0x10355F60: 2DPostFx pass, two UI renderers, Text pass (0x10356B44 .. 0x10356BAE). Mid-function
// patches bracket that tail: in eye 0 the UI is redirected into an eye-sized transparent HUD texture, in eye 1 it
// is discarded (no render target bound). The HUD is then shown as a quad along the gun's aim direction.
static int g_uiEye = -1;                          // eye being dispatched (-1 = not an eye pass)
static bool g_uiActive = false;
static bool g_hudFresh = false;
static DXGI_FORMAT TypelessFamily10(DXGI_FORMAT f) {
    switch (f) { case DXGI_FORMAT_R8G8B8A8_UNORM: case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: case DXGI_FORMAT_R8G8B8A8_TYPELESS: return DXGI_FORMAT_R8G8B8A8_TYPELESS;
    case DXGI_FORMAT_B8G8R8A8_UNORM: case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: case DXGI_FORMAT_B8G8R8A8_TYPELESS: return DXGI_FORMAT_B8G8R8A8_TYPELESS; default: return f; }
}
// Find the finished-scene texture: the eye-sized shader resource bound to the pixel shader stage when the UI
// starts, or failing that the currently bound eye-sized render target that is not the eye target.
// The game renders with MSAA: when the UI starts, the bound target is the multisampled scene buffer. The UI is
// drawn into it, and the engine resolves it into the eye texture afterwards (0x1037F860 / end of the dispatch).
static ID3D10Texture2D* g_uiTarget = nullptr; static UINT g_uiSamples = 1; static DXGI_FORMAT g_uiFmt = DXGI_FORMAT_UNKNOWN;
static bool g_uiIsolated[2] = { false, false };
// Scope view: the scene is kept aside when the UI starts and the UI is drawn onto black, so the ammo counter can be shown
// on its own (no world behind it); the scope window uses the kept scene.

// v231 diagnostic: mean brightness of the centre 16x16 of a texture (R11G11B10_FLOAT or 8-bit RGBA), -1 if unreadable
static float DecodeF11(uint32_t v, int mbits) { uint32_t e = (v >> mbits) & 31, m = v & ((1u << mbits) - 1); if (!e) return (float)m / (1 << mbits) * 6.1035e-5f; if (e == 31) return 65504.0f; return ldexpf(1.0f + (float)m / (1 << mbits), (int)e - 15); }
static float CentreLuma(ID3D10Texture2D* t) {
    if (!t || !g_dev10) return -1;
    D3D10_TEXTURE2D_DESC d; t->GetDesc(&d);
    if (d.SampleDesc.Count > 1 || d.Width < 16 || d.Height < 16) return -1;
    static ID3D10Texture2D* st = nullptr; static DXGI_FORMAT stf = DXGI_FORMAT_UNKNOWN;
    if (!st || stf != d.Format) { if (st) st->Release(); st = nullptr;
        D3D10_TEXTURE2D_DESC sd = d; sd.Width = sd.Height = 16; sd.MipLevels = 1; sd.ArraySize = 1; sd.Usage = D3D10_USAGE_STAGING; sd.BindFlags = 0; sd.CPUAccessFlags = D3D10_CPU_ACCESS_READ; sd.MiscFlags = 0;
        if (FAILED(g_dev10->CreateTexture2D(&sd, nullptr, &st))) { st = nullptr; return -1; } stf = d.Format; }
    D3D10_BOX b{ d.Width / 2 - 8, d.Height / 2 - 8, 0, d.Width / 2 + 8, d.Height / 2 + 8, 1 };
    g_dev10->CopySubresourceRegion(st, 0, 0, 0, 0, t, 0, &b);
    D3D10_MAPPED_TEXTURE2D m; if (FAILED(st->Map(0, D3D10_MAP_READ, 0, &m))) return -1;
    double sum = 0;
    for (int y = 0; y < 16; ++y) { const uint32_t* row = (const uint32_t*)((const uint8_t*)m.pData + y * m.RowPitch);
        for (int x = 0; x < 16; ++x) { uint32_t v = row[x]; float r, g, bl;
            if (d.Format == DXGI_FORMAT_R11G11B10_FLOAT) { r = DecodeF11(v & 0x7FF, 6); g = DecodeF11((v >> 11) & 0x7FF, 6); bl = DecodeF11(v >> 22, 5); }
            else { r = (v & 255) / 255.0f; g = ((v >> 8) & 255) / 255.0f; bl = ((v >> 16) & 255) / 255.0f; }
            sum += 0.2126 * r + 0.7152 * g + 0.0722 * bl; } }
    st->Unmap(0);
    return (float)(sum / 256.0);
}
// v232: the monocular window copies the scene kept before the UI. With the game's HDR post-processing that scene is
// R11G11B10_FLOAT, which cannot be copied into the 8-bit screen texture (the copy is dropped: a black window).
// A small shader pass converts it to the back buffer's format first.
static ID3D10Texture2D* g_convTex = nullptr; static ID3D10RenderTargetView* g_convRtv = nullptr; static ID3D10ShaderResourceView* g_convSrv = nullptr; static ID3D10Texture2D* g_convSrc = nullptr;
static ID3D10VertexShader* g_convVs = nullptr; static ID3D10PixelShader* g_convPs = nullptr; static ID3D10StateBlock* g_convSb = nullptr;
static ID3D10DepthStencilState* g_convDss = nullptr; static ID3D10RasterizerState* g_convRs = nullptr; static ID3D10BlendState* g_convBs = nullptr; static bool g_convBad = false;
static ID3D10Buffer* g_convConstants = nullptr;
struct SceneGrade {
    arms::EnvironmentColourGrade environment;
    float saturation = 1, enabled = 0, unused[2]{};
};
static_assert(sizeof(SceneGrade) == 32);
static ID3D10Texture2D* ConvertScene(ID3D10Texture2D* src, DXGI_FORMAT outFmt, const SceneGrade& grade = {}) {
    if (!src || g_convBad || !g_dev10) return nullptr;
    D3D10_TEXTURE2D_DESC sd; src->GetDesc(&sd);
    if (!g_convVs) {
        g_convBad = true;
        static const char k[] = "Texture2D t : register(t0);\n"
            "void vs(uint id : SV_VertexID, out float4 p : SV_Position) { float2 u = float2((id << 1) & 2, id & 2); p = float4(u * float2(2, -2) + float2(-1, 1), 0, 1); }\n"
            "cbuffer Params : register(b0) { float4 remapContrast; float4 saturationMode; };\n"
            "float4 ps(float4 p : SV_Position) : SV_Target {\n"
            "  float4 c = t.Load(int3(p.xy, 0));\n"
            "  if (saturationMode.y == 0) return float4(saturate(c.rgb), 1);\n"
            "  float3 rgb = c.rgb * (1 + remapContrast.rgb);\n"
            "  rgb = (rgb - 0.5) * (1 + remapContrast.a) + 0.5;\n"
            "  float grey = dot(rgb, float3(0.2126, 0.7152, 0.0722));\n"
            "  return float4(saturate(lerp(grey.xxx, rgb, saturationMode.x)), c.a);\n"
            "}\n";
        HMODULE dc = LoadLibraryW(L"d3dcompiler_47.dll");
        typedef HRESULT (WINAPI* Comp_t)(const void*, SIZE_T, const char*, const void*, void*, const char*, const char*, UINT, UINT, ID3D10Blob**, ID3D10Blob**);
        Comp_t comp = dc ? (Comp_t)GetProcAddress(dc, "D3DCompile") : nullptr;
        ID3D10Blob *bv = nullptr, *bp = nullptr, *er = nullptr;
        if (!comp || FAILED(comp(k, sizeof k - 1, "fc2vr_conv", nullptr, nullptr, "vs", "vs_4_0", 0, 0, &bv, &er)) || FAILED(comp(k, sizeof k - 1, "fc2vr_conv", nullptr, nullptr, "ps", "ps_4_0", 0, 0, &bp, &er))) {
            LOG("monocular: scene conversion shader failed (%s)", er ? (const char*)er->GetBufferPointer() : "no d3dcompiler_47"); if (er) er->Release(); if (bv) bv->Release(); return nullptr; }
        bool ok = SUCCEEDED(g_dev10->CreateVertexShader(bv->GetBufferPointer(), bv->GetBufferSize(), &g_convVs)) && SUCCEEDED(g_dev10->CreatePixelShader(bp->GetBufferPointer(), bp->GetBufferSize(), &g_convPs));
        bv->Release(); bp->Release();
        D3D10_DEPTH_STENCIL_DESC dd = {}; ok = ok && SUCCEEDED(g_dev10->CreateDepthStencilState(&dd, &g_convDss));
        D3D10_RASTERIZER_DESC rd = {}; rd.FillMode = D3D10_FILL_SOLID; rd.CullMode = D3D10_CULL_NONE; rd.DepthClipEnable = TRUE; ok = ok && SUCCEEDED(g_dev10->CreateRasterizerState(&rd, &g_convRs));
        D3D10_BLEND_DESC bl = {}; for (int i = 0; i < 8; ++i) bl.RenderTargetWriteMask[i] = D3D10_COLOR_WRITE_ENABLE_ALL; ok = ok && SUCCEEDED(g_dev10->CreateBlendState(&bl, &g_convBs));
        D3D10_BUFFER_DESC constants{};
        constants.ByteWidth = sizeof(SceneGrade);
        constants.Usage = D3D10_USAGE_DEFAULT;
        constants.BindFlags = D3D10_BIND_CONSTANT_BUFFER;
        ok = ok && SUCCEEDED(g_dev10->CreateBuffer(&constants, nullptr, &g_convConstants));
        typedef HRESULT (WINAPI* CreateSB_t)(ID3D10Device*, D3D10_STATE_BLOCK_MASK*, ID3D10StateBlock**); typedef HRESULT (WINAPI* MaskAll_t)(D3D10_STATE_BLOCK_MASK*);
        HMODULE d10 = GetModuleHandleW(L"d3d10.dll"); if (!d10) d10 = LoadLibraryW(L"d3d10.dll");
        CreateSB_t csb = d10 ? (CreateSB_t)GetProcAddress(d10, "D3D10CreateStateBlock") : nullptr; MaskAll_t mall = d10 ? (MaskAll_t)GetProcAddress(d10, "D3D10StateBlockMaskEnableAll") : nullptr;
        if (ok && csb && mall) { D3D10_STATE_BLOCK_MASK mk; mall(&mk); ok = SUCCEEDED(csb(g_dev10, &mk, &g_convSb)); } else ok = false;
        if (!ok) { LOG("monocular: scene conversion setup failed"); return nullptr; }
        g_convBad = false; LOG("monocular: scene conversion ready (%d -> %d)", (int)sd.Format, (int)outFmt);
    }
    if (g_convTex) { D3D10_TEXTURE2D_DESC cd; g_convTex->GetDesc(&cd); if (cd.Width != sd.Width || cd.Height != sd.Height || cd.Format != outFmt) { g_convRtv->Release(); g_convTex->Release(); g_convRtv = nullptr; g_convTex = nullptr; } }
    if (!g_convTex) {
        D3D10_TEXTURE2D_DESC cd = sd; cd.Format = outFmt; cd.MipLevels = 1; cd.ArraySize = 1; cd.SampleDesc.Count = 1; cd.SampleDesc.Quality = 0; cd.Usage = D3D10_USAGE_DEFAULT; cd.BindFlags = D3D10_BIND_RENDER_TARGET | D3D10_BIND_SHADER_RESOURCE; cd.CPUAccessFlags = 0; cd.MiscFlags = 0;
        if (FAILED(g_dev10->CreateTexture2D(&cd, nullptr, &g_convTex)) || FAILED(g_dev10->CreateRenderTargetView(g_convTex, nullptr, &g_convRtv))) { if (g_convTex) g_convTex->Release(); g_convTex = nullptr; g_convBad = true; LOG("monocular: conversion target failed"); return nullptr; }
    }
    if (g_convSrc != src) { if (g_convSrv) g_convSrv->Release(); g_convSrv = nullptr; g_convSrc = nullptr;
        if (FAILED(g_dev10->CreateShaderResourceView(src, nullptr, &g_convSrv))) { g_convSrv = nullptr; return nullptr; } g_convSrc = src; }
    if (FAILED(g_convSb->Capture())) return nullptr;
    g_dev10->OMSetRenderTargets(1, &g_convRtv, nullptr);
    D3D10_VIEWPORT vp = { 0, 0, sd.Width, sd.Height, 0, 1 }; g_dev10->RSSetViewports(1, &vp);
    g_dev10->IASetInputLayout(nullptr); g_dev10->IASetPrimitiveTopology(D3D10_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_dev10->VSSetShader(g_convVs); g_dev10->GSSetShader(nullptr); g_dev10->PSSetShader(g_convPs);
    g_dev10->PSSetShaderResources(0, 1, &g_convSrv);
    g_dev10->UpdateSubresource(g_convConstants, 0, nullptr, &grade, 0, 0);
    g_dev10->PSSetConstantBuffers(0, 1, &g_convConstants);
    g_dev10->OMSetDepthStencilState(g_convDss, 0); g_dev10->RSSetState(g_convRs); float bf[4] = {}; g_dev10->OMSetBlendState(g_convBs, bf, 0xFFFFFFFF);
    o_Draw ? o_Draw(g_dev10, 3, 0) : g_dev10->Draw(3, 0);
    ID3D10ShaderResourceView* nul = nullptr; g_dev10->PSSetShaderResources(0, 1, &nul);
    g_convSb->Apply();
    return g_convTex;
}
static void ApplyEyeColourFallback() {
    if (!g_trackEyeColour || g_nativeEyeColour || g_fallbackEyeColour || !g_eyeTex || !g_jackalSaturation) return;
    g_fallbackEyeColour = true;
    SceneGrade grade{};
    grade.enabled = 1;
    if (!arms::BrownColourFilterRemovalActive()) {
        grade.environment = arms::ReadEnvironmentColourGrade();
        const float saved = g_jackalSaturation();
        grade.saturation = std::isfinite(saved) ? std::clamp(saved, 0.0f, 1.0f) : 1.0f;
    }
    const auto& env = grade.environment;
    if (grade.saturation == 1 && !env.red && !env.green && !env.blue && !env.contrast) return;
    D3D10_TEXTURE2D_DESC scene{};
    g_eyeTex->GetDesc(&scene);
    if (scene.SampleDesc.Count != 1) return;
    if (auto* graded = ConvertScene(g_eyeTex, scene.Format, grade)) {
        g_dev10->CopyResource(g_eyeTex, graded);
        static unsigned traces = 0;
        if (traces < 4) {
            ++traces;
            LOG("colour grade: eye scene fallback saturation %.3f", grade.saturation);
        }
    }
}
static ID3D10Texture2D* g_scopePre = nullptr; static bool g_scopePreValid = false; static ID3D10Texture2D* g_scopeComp = nullptr; static ID3D10Texture2D* g_scopeBbTmp = nullptr;
static bool ScopeUiBegin() {
    if (!g_scopeBBres || !g_cfg.scopeAmmoMask || !g_dev10) return false;
    ID3D10RenderTargetView* rtv = nullptr; ID3D10DepthStencilView* dsv = nullptr;
    g_dev10->OMGetRenderTargets(1, &rtv, &dsv); if (dsv) dsv->Release();
    if (!rtv) return false;
    ID3D10Resource* r = nullptr; rtv->GetResource(&r); ID3D10Texture2D* t = nullptr;
    if (r) { r->QueryInterface(__uuidof(ID3D10Texture2D), (void**)&t); r->Release(); }
    D3D10_TEXTURE2D_DESC d{}; if (t) t->GetDesc(&d);
    static int logged = 0;
    bool ok = t && d.Width == g_scrW && d.Height == g_scrH;
    if (logged < 6) { ++logged; LOG("scope UI begin: target %ux%u fmt=%d samples=%u %s", d.Width, d.Height, (int)d.Format, d.SampleDesc.Count, ok ? "-> scene kept" : "-> left alone"); }
    if (ok) {
        if (g_scopePre) { D3D10_TEXTURE2D_DESC pd; g_scopePre->GetDesc(&pd); if (pd.Width != d.Width || pd.Height != d.Height || pd.Format != d.Format) { g_scopePre->Release(); g_scopePre = nullptr; if (g_scopeComp) { g_scopeComp->Release(); g_scopeComp = nullptr; } } }
        if (!g_scopePre) { D3D10_TEXTURE2D_DESC pd = d; pd.SampleDesc.Count = 1; pd.SampleDesc.Quality = 0; pd.MipLevels = 1; pd.ArraySize = 1; pd.Usage = D3D10_USAGE_DEFAULT; pd.BindFlags = D3D10_BIND_SHADER_RESOURCE; pd.CPUAccessFlags = 0; pd.MiscFlags = 0;
            if (FAILED(g_dev10->CreateTexture2D(&pd, nullptr, &g_scopePre))) g_scopePre = nullptr;
            else if (FAILED(g_dev10->CreateTexture2D(&pd, nullptr, &g_scopeComp))) g_scopeComp = nullptr; }
        if (g_scopePre && g_scopeComp) {
            if (d.SampleDesc.Count > 1) g_dev10->ResolveSubresource(g_scopePre, 0, t, 0, d.Format); else g_dev10->CopyResource(g_scopePre, t);
            g_scopePreValid = true;
        } else ok = false;
    }
    if (t) t->Release(); rtv->Release();
    return ok;
}
// The ammo counter alone: pixels of the finished frame that differ from the kept scene are the HUD, the rest becomes
// black. Done on the CPU over the small counter area, one frame late (two staging copies in turn, so nothing waits).
static ID3D10Texture2D* g_akSt[2][2] = {}; static ID3D10Texture2D* g_akOut = nullptr; static UINT g_akW = 0, g_akH = 0; static int g_akIdx = 0; static bool g_akHave[2] = {};
static std::vector<uint32_t> g_akBuf;
static void ScopeAmmoKey(ID3D10Texture2D* frame, const D3D10_BOX& box) {
    UINT w = box.right - box.left, h = box.bottom - box.top;
    D3D10_TEXTURE2D_DESC pd; g_scopePre->GetDesc(&pd);
    if (w != g_akW || h != g_akH) {
        for (auto& a : g_akSt) for (auto& t : a) if (t) { t->Release(); t = nullptr; }
        if (g_akOut) { g_akOut->Release(); g_akOut = nullptr; }
        g_akHave[0] = g_akHave[1] = false; g_akW = w; g_akH = h;
        D3D10_TEXTURE2D_DESC sd = pd; sd.Width = w; sd.Height = h; sd.Usage = D3D10_USAGE_STAGING; sd.BindFlags = 0; sd.CPUAccessFlags = D3D10_CPU_ACCESS_READ;
        for (auto& a : g_akSt) for (auto& t : a) if (FAILED(g_dev10->CreateTexture2D(&sd, nullptr, &t))) t = nullptr;
        D3D10_TEXTURE2D_DESC od = pd; od.Width = w; od.Height = h; od.BindFlags = D3D10_BIND_SHADER_RESOURCE;
        if (FAILED(g_dev10->CreateTexture2D(&od, nullptr, &g_akOut))) g_akOut = nullptr;
        g_akBuf.assign((size_t)w * h, 0xFF000000u);
        if (g_akOut) g_dev10->UpdateSubresource(g_akOut, 0, nullptr, g_akBuf.data(), w * 4, 0);
    }
    if (!g_akOut || !g_akSt[0][0] || !g_akSt[0][1] || !g_akSt[1][0] || !g_akSt[1][1]) return;
    int cur = g_akIdx, prev = g_akIdx ^ 1; g_akIdx ^= 1;
    g_dev10->CopySubresourceRegion(g_akSt[cur][0], 0, 0, 0, 0, frame, 0, &box);
    g_dev10->CopySubresourceRegion(g_akSt[cur][1], 0, 0, 0, 0, g_scopePre, 0, &box);
    if (g_akHave[prev]) {
        D3D10_MAPPED_TEXTURE2D mf, mp;
        if (SUCCEEDED(g_akSt[prev][0]->Map(0, D3D10_MAP_READ, 0, &mf))) {
            if (SUCCEEDED(g_akSt[prev][1]->Map(0, D3D10_MAP_READ, 0, &mp))) {
                const int th = g_cfg.scopeAmmoKey;
                for (UINT y = 0; y < h; ++y) {
                    const uint32_t* f = (const uint32_t*)((const uint8_t*)mf.pData + (size_t)y * mf.RowPitch);
                    const uint32_t* q = (const uint32_t*)((const uint8_t*)mp.pData + (size_t)y * mp.RowPitch);
                    uint32_t* o = &g_akBuf[(size_t)y * w];
                    for (UINT x = 0; x < w; ++x) {
                        uint32_t a = f[x], b = q[x]; int d = 0;
                        for (int c = 0; c < 24; c += 8) { int e = abs((int)((a >> c) & 255) - (int)((b >> c) & 255)); if (e > d) d = e; }
                        // HUD glyphs are light and nearly grey/cream; the world behind them (and the counter's
                        // see-through brown bar) is darker or more coloured. Keep only light, low-colour pixels that
                        // also differ from the world picture.
                        int r0 = a & 255, g0 = (a >> 8) & 255, b0 = (a >> 16) & 255;
                        int mn = r0 < g0 ? (r0 < b0 ? r0 : b0) : (g0 < b0 ? g0 : b0), mx = r0 > g0 ? (r0 > b0 ? r0 : b0) : (g0 > b0 ? g0 : b0);
                        int kb = (mn - g_cfg.scopeAmmoLight) * 256 / 40; kb = kb < 0 ? 0 : kb > 256 ? 256 : kb;
                        int ks = (110 - (mx - mn)) * 256 / 40; ks = ks < 0 ? 0 : ks > 256 ? 256 : ks;
                        int kd = d >= th ? 256 : d * 256 / th;
                        int k = (kb * ks >> 8) * kd >> 8;
                        uint32_t rr = 0xFF000000u;
                        for (int c = 0; c < 24; c += 8) rr |= (uint32_t)((((a >> c) & 255) * k) >> 8) << c;
                        o[x] = rr;
                    }
                }
                g_akSt[prev][1]->Unmap(0);
                g_dev10->UpdateSubresource(g_akOut, 0, nullptr, g_akBuf.data(), w * 4, 0);
            }
            g_akSt[prev][0]->Unmap(0);
        }
    }
    g_akHave[cur] = true;
    g_dev10->CopySubresourceRegion(g_scopeComp, 0, box.left, box.top, 0, g_akOut, 0, nullptr);
}
extern "C" void __cdecl OnUiBegin() {
    if (g_trackEyeColour && !g_nativeEyeColour && !g_fallbackEyeColour && g_dev10 && g_eyeTex && g_jackalSaturation) {
        Microsoft::WRL::ComPtr<ID3D10RenderTargetView> target;
        g_dev10->OMGetRenderTargets(1, target.GetAddressOf(), nullptr);
        Microsoft::WRL::ComPtr<ID3D10Resource> resource;
        if (target) target->GetResource(resource.GetAddressOf());
        if (resource.Get() == g_eyeTex) ApplyEyeColourFallback();
    }
    if(g_uiEye>=0 && g_uiEye==g_uiPrimary) notebook::UpdateDealerAdvert(g_cfg.uiMode==2 && controls::MenuControls());
    HudVisibilityBegin(g_uiEye>=0);
    if (g_capState == 2) TraceMark("UI tail begin (after 2DPostFx)");
    if(g_physicalScopePass) {
        // Keep only the completed optical scene. The native HUD and its scope
        // overlay are never baked into the physical lens or copied to an eye.
        if(!g_physicalScopeStored && g_dev10 && g_eyeTex) {
            ID3D10RenderTargetView* target=nullptr;
            g_dev10->OMGetRenderTargets(1,&target,nullptr);
            ID3D10Resource* resource=nullptr;ID3D10Texture2D* scene=nullptr;
            if(target){target->GetResource(&resource);target->Release();}
            if(resource){resource->QueryInterface(__uuidof(ID3D10Texture2D),reinterpret_cast<void**>(&scene));resource->Release();}
            if(scene) {
                D3D10_TEXTURE2D_DESC desc{};scene->GetDesc(&desc);
                if(desc.Width==unsigned(g_eyeSize[0]) && desc.Height==unsigned(g_eyeSize[1]))
                    g_physicalScopeStored=physical_scope_draw::StoreScene(g_dev10,scene,g_physicalScopeToken);
                scene->Release();
            }
        }
        return;
    }
    if (g_scopeBBres && ScopeUiBegin()) return;   // scope view: the UI stays in the flat frame; the scene without it is kept
    if (g_cfg.uiMode == 2 && g_uiEye >= 0 && g_dev10 && g_uiLayerRTV && t_OMSetRT) {
        ID3D10RenderTargetView* rtv = nullptr; ID3D10DepthStencilView* dsv = nullptr;
        g_dev10->OMGetRenderTargets(1, &rtv, &dsv);
        bool isEye = false;
        if (rtv) { ID3D10Resource* r = nullptr; rtv->GetResource(&r); isEye = r && ((void*)r == (void*)g_eyeTex || ScopeUiTarget(r)); if (r) r->Release(); rtv->Release(); }
        if (dsv) dsv->Release();
        g_uiShift = true; g_uiOnEye = isEye; g_uiRedirect = false; g_uiCurEye = g_uiEye; g_uiDrawOrd = 0;
        if (g_uiEye == g_uiPrimary) {
            // The shop list and dialogue share font atlases and vertical bounds
            // with interaction prompts. Only a real gameplay icon owns that row.
            // Some of its companions are drawn before the icon in a given pass.
            const bool gameplay=controls::InteractionControls() && !controls::MenuControls()
                && !controls::MapControls() && !controls::MapOpen() && !controls::PhoneOut()
                && !controls::CinematicControls() && !notebook::MenuVisibleForCapture()
                && !notebook::MissionPromptOwnsInput() && !freecam::BlocksGameplay();
            const bool hidden=g_cfg.hidePrompts || g_cleanHud;
            g_promptLastPass=gameplay && !hidden && g_promptPass.native;
            g_promptPass={gameplay,hidden,false};
        }
        if (g_uiEye == g_uiPrimary) { const float z[4] = { 0, 0, 0, 0 }; g_dev10->ClearRenderTargetView(g_uiLayerRTV, z); if (g_uiRetRTV) g_dev10->ClearRenderTargetView(g_uiRetRTV, z); g_uiRetFresh = false;g_loadingPresentation.BeginUiPass(); }
        g_uiBoundLayer = nullptr; g_blendSetFixed = nullptr;
        InterlockedIncrement(&g_uiBegins);
        return;
    }
    if (g_cfg.uiMode && g_uiEye >= 0 && g_dev10 && t_RSSetVP && t_OMSetRT) {
        // Where the aim point lands in this eye's image.
        g_uiCx = 0.5f; g_uiCy = 0.5f;
        if (g_eyeCam && g_uiAimValid) {
            const float* M = &F<float>(g_eyeCam, cam::ViewProj);
            V3 q = g_uiAim; float c[4];
            for (int j = 0; j < 4; ++j) c[j] = q.x * M[j] + q.y * M[4 + j] + q.z * M[8 + j] + M[12 + j];
            if (c[3] > 1e-4f) {
                float nx = c[0] / c[3], ny = c[1] / c[3];
                if (nx > -1.5f && nx < 1.5f && ny > -1.5f && ny < 1.5f) { g_uiCx = 0.5f + 0.5f * nx; g_uiCy = 0.5f - 0.5f * ny; }
            }
        }
        ID3D10RenderTargetView* rtv = nullptr; ID3D10DepthStencilView* dsv = nullptr;
        g_dev10->OMGetRenderTargets(1, &rtv, &dsv);
        bool rtvIsEye = false;
        if (rtv) { ID3D10Resource* r = nullptr; rtv->GetResource(&r); rtvIsEye = r && (void*)r == (void*)g_eyeTex; if (r) r->Release(); }
        g_uiShiftRTV = (uintptr_t)rtv; if (rtv) rtv->Release(); if (dsv) dsv->Release();
        UINT nv = 1; D3D10_VIEWPORT v{}; g_dev10->RSGetViewports(&nv, &v);
        g_uiVpOrig = v; g_uiVpValid = nv >= 1;
        bool onNow = g_cfg.uiScope != 2 && g_cfg.uiScope != 3;
        if (g_cfg.uiScope == 2 && rtvIsEye) onNow = true;
        g_uiOnEye = rtvIsEye; g_uiVpShifted = false;
        g_uiShift = true; g_uiShiftRT = onNow; InterlockedIncrement(&g_uiBegins);
        if (g_uiVpValid && onNow) { D3D10_VIEWPORT t = UiXform(v); t_RSSetVP(g_dev10, 1, &t); }
        static int logged = 0;
        if (logged < 4 || g_capState == 2) { ++logged; LOG("UI shift begin (eye %d): centre %.3f,%.3f vp %d,%d %ux%u rtv %08x", g_uiEye, g_uiCx, g_uiCy, v.TopLeftX, v.TopLeftY, v.Width, v.Height, (unsigned)g_uiShiftRTV); }
        return;
    }
    if (g_uiEye < 0 || !g_cfg.hudLayer || !g_dev10 || !g_eyeTex || !g_preUi) return;
    InterlockedIncrement(&g_uiBegins);
    ID3D10RenderTargetView* rtv = nullptr; ID3D10DepthStencilView* dsv = nullptr;
    g_dev10->OMGetRenderTargets(1, &rtv, &dsv);
    if (dsv) dsv->Release();
    if (!rtv) return;
    ID3D10Resource* r = nullptr; rtv->GetResource(&r);
    ID3D10Texture2D* t = nullptr;
    if (r) { r->QueryInterface(__uuidof(ID3D10Texture2D), (void**)&t); r->Release(); }
    D3D10_TEXTURE2D_DESC ed, d{}; g_eyeTex->GetDesc(&ed);
    if (t) t->GetDesc(&d);
    static int logged = 0;
    bool ok = t && d.Width == ed.Width && d.Height == ed.Height && TypelessFamily10(d.Format) == TypelessFamily10(ed.Format);
    if (logged < 4 || g_capState == 2) { ++logged; LOG("UI begin (eye %d): target %ux%u fmt=%d samples=%u %s", g_uiEye, d.Width, d.Height, (int)d.Format, d.SampleDesc.Count, ok ? "-> isolating" : "-> left alone"); }
    if (!ok) { if (t) t->Release(); rtv->Release(); return; }
    // Clean 3D image aside, then a transparent background for the UI.
    if (d.SampleDesc.Count > 1) g_dev10->ResolveSubresource(g_preUi, 0, t, 0, ed.Format);
    else if (t != g_eyeTex) g_dev10->CopyResource(g_preUi, t);
    else g_dev10->CopyResource(g_preUi, g_eyeTex);
    const float clear[4] = { 0, 0, 0, 0 };
    g_dev10->ClearRenderTargetView(rtv, clear);
    rtv->Release();
    if (g_uiTarget) g_uiTarget->Release();
    g_uiTarget = t; g_uiSamples = d.SampleDesc.Count; g_uiFmt = ed.Format;
    g_uiActive = true;
}
extern "C" void __cdecl OnUiEnd() {
    HudVisibilityEnd();
    if (g_capState == 2) TraceMark("UI tail end (before 0x1037F860)");
    if (g_uiShift && g_cfg.uiMode == 2) {
        if (g_pIconRestore || g_pIconMeasure == 1) PromptIconAfter();
        if (g_bbPend) BoxProbeAfter();
        if (g_uiRedirect && g_uiSavedEyeRTV) t_OMSetRT(g_dev10, 1, &g_uiSavedEyeRTV, g_uiSavedEyeDSV);
        if (g_blendSetFixed) {
            ID3D10BlendState* bs = nullptr; FLOAT bf[4]; UINT sm = 0; g_dev10->OMGetBlendState(&bs, bf, &sm);
            if (bs == g_blendSetFixed && g_blendSetOrig) g_dev10->OMSetBlendState(g_blendSetOrig, bf, sm);
            if (bs) bs->Release();
            g_blendSetFixed = nullptr;
        }
        if (g_uiSavedEyeRTV) { g_uiSavedEyeRTV->Release(); g_uiSavedEyeRTV = nullptr; }
        if (g_uiSavedEyeDSV) { g_uiSavedEyeDSV->Release(); g_uiSavedEyeDSV = nullptr; }
        if (g_uiCurEye == g_uiPrimary && (g_uiDrawOrd > 0 || (g_promptPass.NeedsOffer()
            && arms::InteractionOffered(fc2vr::prompt::FallbackDelayMs))))
            g_uiLayerFresh = true;
        if (g_uiCurEye == g_uiPrimary) VbFrame();
        if (g_capState == 2 && g_uiCurEye == g_uiPrimary && g_uiDrawOrd > 0) UiProbe(g_uiDrawOrd - 1);
        if (g_capState == 2) LOG("UI layer: eye %d, %d UI draws", g_uiCurEye, g_uiDrawOrd);
        g_uiShift = false; g_uiOnEye = false; g_uiRedirect = false; g_uiCurEye = -1;
        return;
    }
    if (g_uiShift) {
        g_uiShift = false; g_uiShiftRT = false; g_uiOnEye = false; g_uiVpShifted = false;
        if (g_uiVpValid && t_RSSetVP) t_RSSetVP(g_dev10, 1, &g_uiVpOrig);
        g_uiVpValid = false;
        return;
    }
    if (!g_uiActive) return;
    if (g_capState == 2) {
        ID3D10RenderTargetView* rtv = nullptr; ID3D10DepthStencilView* dsv = nullptr; g_dev10->OMGetRenderTargets(1, &rtv, &dsv);
        D3D10_TEXTURE2D_DESC d{}; ID3D10Texture2D* t = nullptr;
        if (rtv) { ID3D10Resource* r = nullptr; rtv->GetResource(&r); if (r) { r->QueryInterface(__uuidof(ID3D10Texture2D), (void**)&t); r->Release(); } rtv->Release(); }
        if (t) { t->GetDesc(&d); }
        LOG("UI end (eye %d): bound target %p %ux%u samples=%u (begin target %p, eye %p)", g_uiEye, (void*)t, d.Width, d.Height, d.SampleDesc.Count, (void*)g_uiTarget, (void*)g_eyeTex);
        if (t) t->Release(); if (dsv) dsv->Release();
    }
    g_uiActive = false;
    if (g_uiEye == g_uiPrimary && xr::HudTexture() && g_uiTarget) {
        if (g_uiSamples > 1) g_dev10->ResolveSubresource(xr::HudTexture(), 0, g_uiTarget, 0, g_uiFmt);
        else g_dev10->CopyResource(xr::HudTexture(), g_uiTarget);
        g_hudFresh = true;
    }
    if (g_uiEye >= 0 && g_uiEye < 2) g_uiIsolated[g_uiEye] = true;   // eye image is restored after the dispatch
}
// stub: pushad; pushfd; call fn; popfd; popad; <relocated bytes>; jmp back
static bool PatchMidCall(uintptr_t site, const uint8_t* expect, size_t n, void (*fn)(), const uint8_t* reloc, size_t rn, uintptr_t relCallTarget, size_t relCallAt) {
    // bytes must match; a relocated call's displacement is checked by its target instead (it differs per build)
    bool same = site && (relCallTarget ? memcmp((void*)site, expect, relCallAt + 1) == 0 && memcmp((uint8_t*)site + relCallAt + 5, expect + relCallAt + 5, n - relCallAt - 5) == 0
                                         && site + relCallAt + 5 + *(int32_t*)(site + relCallAt + 1) == relCallTarget
                                       : memcmp((void*)site, expect, n) == 0);
    if (!same) { LOG("mid patch %08x: unexpected bytes", (unsigned)site); return false; }
    uint8_t* st = (uint8_t*)VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    size_t k = 0;
    st[k++] = 0x60; st[k++] = 0x9C;
    st[k++] = 0xE8; *(int32_t*)(st + k) = (int32_t)((uintptr_t)fn - ((uintptr_t)st + k + 4)); k += 4;
    st[k++] = 0x9D; st[k++] = 0x61;
    size_t relocAt = k; memcpy(st + k, reloc, rn); k += rn;
    if (relCallTarget) *(int32_t*)(st + relocAt + relCallAt + 1) = (int32_t)(relCallTarget - ((uintptr_t)st + relocAt + relCallAt + 5));
    st[k++] = 0xE9; *(int32_t*)(st + k) = (int32_t)((site + n) - ((uintptr_t)st + k + 4)); k += 4;
    FlushInstructionCache(GetCurrentProcess(), st, 64);
    DWORD old; VirtualProtect((void*)site, n, PAGE_EXECUTE_READWRITE, &old);
    uint8_t j[16]; memset(j, 0x90, sizeof j); j[0] = 0xE9; *(int32_t*)(j + 1) = (int32_t)((uintptr_t)st - (site + 5));
    memcpy((void*)site, j, n);
    VirtualProtect((void*)site, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)site, n);
    return true;
}
static void InstallUiPatches() {
    // Begin after the 2DPostFx pass (it redraws the whole 3D image), i.e. before the two UI renderers + Text.
    static const uint8_t a[8] = { 0x8B, 0x7C, 0x24, 0x30, 0x8B, 0x5C, 0x24, 0x34 };     // mov edi,[esp+30h]; mov ebx,[esp+34h]
    static const uint8_t b[8] = { 0x8B, 0x4E, 0x38, 0xE8, 0x00, 0x00, 0x00, 0x00 };     // mov ecx,[esi+38h]; call 1037F860 (displacement set in the stub)
    bool ok1 = PatchMidCall(A(0x10356B5B), a, 8, (void(*)())&OnUiBegin, a, 8, 0, 0);
    bool ok2 = PatchMidCall(A(0x10356BAE), b, 8, (void(*)())&OnUiEnd, b, 8, A(0x1037F860), 3);
    g_notebookUiMaskReady.store(ok1 && ok2);
    LOG("UI layer patches: begin=%d end=%d", ok1, ok2);
}
// Quaternion from an orthonormal basis (columns x, y, z).
static XrQuaternionf QuatFromBasis(V3 x, V3 y, V3 z) {
    float m00 = x.x, m11 = y.y, m22 = z.z, tr = m00 + m11 + m22; XrQuaternionf q;
    if (tr > 0) { float s = sqrtf(tr + 1.0f) * 2; q.w = 0.25f * s; q.x = (y.z - z.y) / s; q.y = (z.x - x.z) / s; q.z = (x.y - y.x) / s; }
    else if (m00 > m11 && m00 > m22) { float s = sqrtf(1.0f + m00 - m11 - m22) * 2; q.w = (y.z - z.y) / s; q.x = 0.25f * s; q.y = (y.x + x.y) / s; q.z = (z.x + x.z) / s; }
    else if (m11 > m22) { float s = sqrtf(1.0f + m11 - m00 - m22) * 2; q.w = (z.x - x.z) / s; q.x = (y.x + x.y) / s; q.y = 0.25f * s; q.z = (z.y + y.z) / s; }
    else { float s = sqrtf(1.0f + m22 - m00 - m11) * 2; q.w = (x.y - y.x) / s; q.x = (z.x + x.z) / s; q.y = (z.y + y.z) / s; q.z = 0.25f * s; }
    return q;
}
static V3 Cross(V3 a, V3 b) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
// Our own ammo counter for the scope view: "Round" with the rounds in the clip, then the spare rounds, in the
// game's HUD colours on a transparent background.
static void DrawAmmo(int clip, int pouch) {
    static HDC dc = nullptr; static HBITMAP bmp = nullptr; static uint32_t* bits = nullptr; static HFONT fBig = nullptr, fSmall = nullptr;
    const int W = xr::AmmoW, H = xr::AmmoH;
    if (!dc) {
        dc = CreateCompatibleDC(nullptr);
        BITMAPINFO bi{}; bi.bmiHeader.biSize = sizeof bi.bmiHeader; bi.bmiHeader.biWidth = W; bi.bmiHeader.biHeight = -H; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
        bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, (void**)&bits, nullptr, 0); SelectObject(dc, bmp);
        fBig = CreateFontA(64, 0, 0, 0, FW_BOLD, 0, 0, 0, ANSI_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, "Arial");
        fSmall = CreateFontA(38, 0, 0, 0, FW_BOLD, 0, 0, 0, ANSI_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, "Arial");
        SetBkMode(dc, TRANSPARENT);
    }
    if (!bits) return;
    RECT all{ 0, 0, W, H }; FillRect(dc, &all, (HBRUSH)GetStockObject(BLACK_BRUSH));
    // three runs drawn in white (luminance = coverage), coloured below: label grey, clip cream, pouch dimmer cream
    char cl[16], po[16]; snprintf(cl, sizeof cl, "%d", clip < 0 ? 0 : clip); snprintf(po, sizeof po, "/ %d", pouch < 0 ? 0 : pouch);
    SetTextColor(dc, RGB(255, 255, 255));
    SIZE s1, s2, s3; SelectObject(dc, fSmall); GetTextExtentPoint32A(dc, "Round", 5, &s1); GetTextExtentPoint32A(dc, po, (int)strlen(po), &s3);
    SelectObject(dc, fBig); GetTextExtentPoint32A(dc, cl, (int)strlen(cl), &s2);
    int gap = 16, total = s1.cx + gap + s2.cx + gap + s3.cx, x = (W - total) / 2; if (x < 4) x = 4;
    int base = H / 2 + 22;   // common baseline
    int xLabel = x, xClip = x + s1.cx + gap, xPouch = xClip + s2.cx + gap;
    SetTextAlign(dc, TA_BASELINE | TA_LEFT);
    SelectObject(dc, fSmall); TextOutA(dc, xLabel, base, "Round", 5);
    SelectObject(dc, fBig); TextOutA(dc, xClip, base, cl, (int)strlen(cl));
    SelectObject(dc, fSmall); TextOutA(dc, xPouch, base, po, (int)strlen(po));
    GdiFlush();
    static uint32_t out[xr::AmmoW * xr::AmmoH];
    for (int y = 0; y < H; ++y) for (int xx = 0; xx < W; ++xx) {
        uint32_t p = bits[y * W + xx]; int a = (int)((p & 0xFF) + ((p >> 8) & 0xFF) + ((p >> 16) & 0xFF)) / 3;
        int r, g, b; if (xx < xClip - gap / 2) { r = 200; g = 200; b = 190; } else if (xx < xPouch - gap / 2) { r = 238; g = 224; b = 176; } else { r = 205; g = 192; b = 150; }
        out[y * W + xx] = ((uint32_t)a << 24) | ((uint32_t)(b * a / 255) << 16) | ((uint32_t)(g * a / 255) << 8) | (uint32_t)(r * a / 255);
    }
    xr::SetAmmoImage(out);
}
// v234: the ammo panel beside the weapon: rounds in the clip (large) over the spare rounds, in framed light orange boxes.
static void DrawWeaponAmmo(int clip, int pouch) {
    static HDC dc = nullptr; static HBITMAP bmp = nullptr; static uint32_t* bits = nullptr; static HFONT fBig = nullptr, fSmall = nullptr;
    const int W = xr::WAmmoW, H = xr::WAmmoH;
    if (!dc) {
        dc = CreateCompatibleDC(nullptr);
        BITMAPINFO bi{}; bi.bmiHeader.biSize = sizeof bi.bmiHeader; bi.bmiHeader.biWidth = W; bi.bmiHeader.biHeight = -H; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
        bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, (void**)&bits, nullptr, 0); SelectObject(dc, bmp);
        fBig = CreateFontA(104, 0, 0, 0, FW_BOLD, 0, 0, 0, ANSI_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, "Arial");
        fSmall = CreateFontA(62, 0, 0, 0, FW_BOLD, 0, 0, 0, ANSI_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, "Arial");
        SetBkMode(dc, TRANSPARENT);
    }
    if (!bits) return;
    RECT all{ 0, 0, W, H }; FillRect(dc, &all, (HBRUSH)GetStockObject(BLACK_BRUSH));
    // coverage drawn in white: frames (thin) and digits; boxes: clip on top, spare rounds below (narrower)
    const RECT top{ 8, 6, W - 8, 136 }, bot{ 48, 146, W - 48, H - 6 };
    HPEN pen = CreatePen(PS_SOLID, 6, RGB(255, 255, 255)); HGDIOBJ op = SelectObject(dc, pen); HGDIOBJ ob = SelectObject(dc, GetStockObject(NULL_BRUSH));
    RoundRect(dc, top.left, top.top, top.right, top.bottom, 34, 34); RoundRect(dc, bot.left, bot.top, bot.right, bot.bottom, 28, 28);
    SelectObject(dc, op); SelectObject(dc, ob); DeleteObject(pen);
    char cl[16], po[16]; snprintf(cl, sizeof cl, "%d", clip < 0 ? 0 : clip); snprintf(po, sizeof po, "%d", pouch < 0 ? 0 : pouch);
    SetTextColor(dc, RGB(255, 255, 255));
    RECT t1 = top, t2 = bot;
    SelectObject(dc, fBig); DrawTextA(dc, cl, -1, &t1, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(dc, fSmall); DrawTextA(dc, po, -1, &t2, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    GdiFlush();
    static uint32_t out[xr::WAmmoW * xr::WAmmoH];
    for (int i = 0; i < W * H; ++i) {
        uint32_t p = bits[i]; int a = (int)((p & 0xFF) + ((p >> 8) & 0xFF) + ((p >> 16) & 0xFF)) / 3;
        const int r = 0xFD, g = 0xAA, b = 0x48;   // light orange #FDAA48
        int inside = (i / W >= top.top && i / W < top.bottom) || (i / W >= bot.top && i / W < bot.bottom && i % W >= bot.left && i % W < bot.right);
        int bg = inside ? 70 : 0; int aa = a > bg ? a : bg;   // a faint dark backing inside the frames keeps the digits readable
        int cr = r * a / 255, cg = g * a / 255, cb = b * a / 255;
        out[i] = ((uint32_t)aa << 24) | ((uint32_t)cb << 16) | ((uint32_t)cg << 8) | (uint32_t)cr;
    }
    wrist_ammo::firearm.Update(out);
}
// The squares are 47 pixels tall. A 63-pixel pitch leaves a 16-pixel gap.
static constexpr int RadioButtonY(int button) { return 128+(button-1)*63; }
static void DrawRadioButtons(bool powered) {
    static int previous=-1;
    if(previous==int(powered))return;
    previous=int(powered);
    auto& art=wrist_ammo::radioButtons;
    constexpr uint32_t amber=0xff007fc3,green=0xff32c944,red=0xff3944e5;
    for(int y=0;y<256;++y)for(int x=0;x<64;++x){
        const int row=std::clamp((y-RadioButtonY(0)+31)/63,0,2);
        const int dx=x-32,dy=y-RadioButtonY(row);
        const int arrowX=row==0?-dx:dx;
        uint32_t color=0;
        if(abs(dx)<=23 && abs(dy)<=23) {
            color=(abs(dx)>=22 || abs(dy)>=22)?0xffcccccc:0xff000000;
            if(row==1) {
                if(abs(dx)<=13 && abs(dy)<=13)color=powered?green:red;
            } else if(arrowX>=-12 && arrowX<=15 && abs(dy)<=((15-arrowX)*15)/27)color=amber;
        }
        art.pixels[y*64+x]=color;
    }
    art.dirty=true;
}
static void DrawRadioDisplayToggle() {
    static bool drawn=false;
    if(drawn)return;
    auto& art=wrist_ammo::radioToggle;
    constexpr unsigned rows[]={30,17,17,30,20,18,17};
    for(int y=0;y<48;++y)for(int x=0;x<48;++x) {
        const int dx=x-24,dy=y-24;
        const int glyphX=x-14,glyphY=y-14;
        const bool letter=glyphX>=0 && glyphX<20 && glyphY>=0 && glyphY<21
            && (rows[glyphY/3] & (1u<<(4-glyphX/4)));
        art.pixels[y*48+x]=dx*dx+dy*dy<=19*19 ? (letter?0xffffffff:0xff007fc3) : 0;
    }
    art.dirty=true;
    drawn=true;
}
static bool DrawRadioTitle() {
    const auto title=radio::CurrentTrackTitle();
    if(title.empty())return false;
    static std::wstring previous;
    if(title==previous)return true;
    constexpr int width=wrist_ammo::RadioTitleWidth,height=wrist_ammo::RadioTitleHeight,radius=16;
    static HDC dc=nullptr;
    static uint32_t* pixels=nullptr;
    if(!dc) {
        HDC target=CreateCompatibleDC(nullptr);
        BITMAPINFO info{};
        info.bmiHeader.biSize=sizeof info.bmiHeader;
        info.bmiHeader.biWidth=width;
        info.bmiHeader.biHeight=-height;
        info.bmiHeader.biPlanes=1;
        info.bmiHeader.biBitCount=32;
        HBITMAP bitmap=target?CreateDIBSection(target,&info,DIB_RGB_COLORS,
            reinterpret_cast<void**>(&pixels),nullptr,0):nullptr;
        if(!bitmap) {
            if(target)DeleteDC(target);
            return false;
        }
        dc=target;
        SelectObject(dc,bitmap);
        const HFONT font=CreateFontW(-43,0,0,0,FW_SEMIBOLD,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
            0,0,ANTIALIASED_QUALITY,0,L"Segoe UI");
        if(font)SelectObject(dc,font);
        SetBkMode(dc,TRANSPARENT);
        SetTextColor(dc,RGB(255,255,255));
    }
    const RECT bounds{0,0,width,height};
    FillRect(dc,&bounds,(HBRUSH)GetStockObject(BLACK_BRUSH));
    RECT text{22,0,width-22,height};
    DrawTextW(dc,title.c_str(),int(title.size()),&text,
        DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS|DT_NOPREFIX);
    GdiFlush();
    auto& art=wrist_ammo::radioTitle;
    for(int y=0;y<height;++y)for(int x=0;x<width;++x) {
        const int dx=x-std::clamp(x,radius,width-1-radius);
        const int dy=y-std::clamp(y,radius,height-1-radius);
        const unsigned coverage=pixels[y*width+x]&255;
        const unsigned red=0x20+(0xaf-0x20)*coverage/255;
        const unsigned green=0x26+(0xf5-0x26)*coverage/255;
        const unsigned blue=0x30+(0xd2-0x30)*coverage/255;
        art.pixels[y*width+x]=dx*dx+dy*dy<=radius*radius ?
            0xff000000u|(blue<<16)|(green<<8)|red : 0;
    }
    art.dirty=true;
    previous=title;
    return true;
}
static wrist_ammo::Panel RadioVolumePanel(const PoseFrame& frame,bool active,
                                          wrist_ammo::Panel& buttonPanel,wrist_ammo::Panel& togglePanel,wrist_ammo::Panel& titlePanel) {
    static bool expanded=true;
    constexpr int displayButton=3;
    static int owner=-1, sliderTip=0;
    static float startY,startVolume;
    static int heldButton[2]={-1,-1};
    float m[16];
    if(!active || controls::VehicleMode()!=1 || controls::MenuControls() || controls::LoadingControls()
       || radio::TrackCount()<=0) {
        owner=-1;
        heldButton[0]=heldButton[1]=-1;
        return {};
    }
    const auto poses=arms::ReadBodyPoses();
    auto seat=poses.MatchCamera(frame.nativeOrigin,NowMs());
    if(!seat.valid)seat=poses.Select(g_cfg.vehicleViewPrev!=0);
    if(!seat.valid || NowMs()-seat.timeMs>150 || !arms::DashboardGpsMatrix(seat,m)){
        owner=-1;
        heldButton[0]=heldButton[1]=-1;
        return {};
    }
    for(float v:m)if(!std::isfinite(v)){owner=-1;heldButton[0]=heldButton[1]=-1;return {};}
    V3 x{m[0],m[1],m[2]},y{m[4],m[5],m[6]},z{m[8],m[9],m[10]};
    float scale=sqrtf(Dot(y,y));
    if(scale<.01f || scale>10.f || Dot(x,x)<.0001f || Dot(z,z)<.0001f){owner=-1;heldButton[0]=heldButton[1]=-1;return {};}
    // Keep the casing height. Align the panel center with the antenna centerline.
    V3 right=Norm(x),up=Norm(y),normal=Norm(z);
    float height=.142766f*scale,width=height*.25f;
    // Account for transparent texture margins when halving the visible gaps.
    const float antennaGap=.005f*frame.worldScale-width/64.f;
    const float buttonGap=.009f*frame.worldScale-5.f*width/64.f;
    const V3 panelOrigin=V3{m[12],m[13],m[14]}+z*.017288f-normal*(.02f*frame.worldScale);
    const V3 center=panelOrigin+x*.127645f+y*.027953f+right*(antennaGap+width*.5f)
                    +up*(.02f*frame.worldScale);
    const V3 buttonsCenter=center+right*(width+buttonGap);
    const V3 toggleCenter=panelOrigin+x*.123f-y*.052f;
    xr::HandState hands[2];
    XrPosef head{};
    bool headValid=false;
    xr::InputStamp stamp{};
    if(!xr::InputSnapshot(hands,head,headValid,&stamp)) {
        owner=-1;
        heldButton[0]=heldButton[1]=-1;
    }
    else for(int h=0;h<2;++h){
        if(owner>=0 && owner!=h)continue;
        const auto& hand=hands[h];
        if(!hand.gripValid || !xr::InputCurrent(stamp,h) || (controls::WheelHands()&(1u<<h)) || (h==1 && controls::DrivingSidearm())){
            if(owner==h)owner=-1;
            heldButton[h]=-1;
            continue;
        }
        V3 tips[2]{};
        const unsigned valid=arms::DashboardFingertips(seat,h,tips);
        if(!valid){
            if(owner==h)owner=-1;
            heldButton[h]=-1;
            continue;
        }
        if(g_cfg.controllerDiagnostics) {
            static uint64_t last[2]{};
            const auto now=GetTickCount64();
            if(now-last[h]>=900) {
                last[h]=now;
                const auto position=[&](V3 v) {return frame.LocalPosition(frame.game.ReferencePosition(v));};
                const auto thumb=position(tips[0]),index=position(tips[1]);
                const auto power=position(buttonsCenter+up*(height*(.5f-RadioButtonY(1)/256.f)));
                const auto toggle=position(toggleCenter);
                const auto slider=position(center+up*(height*(.5f-(209.f-189.f*radio::Volume())/256.f)));
                LOG("radio dashboard: role=%d tips=%u thumb %.4f %.4f %.4f index %.4f %.4f %.4f power %.4f %.4f %.4f slider %.4f %.4f %.4f toggle %.4f %.4f %.4f",
                    h,valid,thumb.x,thumb.y,thumb.z,index.x,index.y,index.z,
                    power.x,power.y,power.z,slider.x,slider.y,slider.z,toggle.x,toggle.y,toggle.z);
            }
        }
        const float contact=fc2vr::radio::DashboardContact*frame.worldScale;
        const float release=fc2vr::radio::DashboardRelease*frame.worldScale;
        const auto closestTip=[&](V3 target,float& distance) {
            const V3 thumb=tips[0]-target,index=tips[1]-target;
            const float squared[]={Dot(thumb,thumb),Dot(index,index)};
            const int tip=fc2vr::radio::NearestDashboardTip(valid,squared);
            distance=tip>=0 ? squared[tip] : INFINITY;
            return tip;
        };
        if(owner!=h) {
            const auto distanceToButton=[&](int button) {
                const V3 target=button==displayButton ? toggleCenter :
                    buttonsCenter+up*(height*(.5f-RadioButtonY(button)/256.f));
                float distance=0;
                closestTip(target,distance);
                return distance;
            };
            const int held=heldButton[h];
            if(held>=0 && distanceToButton(held)<=release*release)continue;
            heldButton[h]=-1;
            static constexpr radio::Action actions[]={radio::Action::Previous,radio::Action::Power,radio::Action::Next};
            float nearest=contact*contact;
            for(int button=expanded?0:displayButton;button<=displayButton;++button) {
                const float distance=distanceToButton(button);
                if(distance>=nearest)continue;
                nearest=distance;
                heldButton[h]=button;
            }
            if(heldButton[h]==displayButton) {
                expanded=!expanded;
                if(g_cfg.controllerDiagnostics)LOG("radio dashboard: %s via role %d",expanded?"expanded":"folded",h);
                heldButton[1-h]=-1;
                xr::Haptic(h,.35f,.04f);
                break;
            }
            if(heldButton[h]>=0 && radio::Activate(actions[heldButton[h]])) {
                if(g_cfg.controllerDiagnostics)LOG("radio dashboard: button %d via role %d",heldButton[h],h);
                xr::Haptic(h,.35f,.04f);
            }
            if(heldButton[h]>=0)continue;
        }
        if(!expanded)continue;
        if(owner==h) {
            // Keep the finger that grabbed the slider until it leaves the rail.
            const V3 delta=tips[sliderTip]-center;
            const float vertical=Dot(delta,up),side=Dot(delta,right),depth=Dot(delta,normal);
            if(!(valid&(1u<<sliderTip)) || side*side+depth*depth>release*release
               || fabsf(vertical)>height*.5f+release) {
                owner=-1;
                continue;
            }
        } else {
            const float buttonY=height*(.5f-(209.f-189.f*radio::Volume())/256.f);
            float distance=0;
            const int tip=closestTip(center+up*buttonY,distance);
            if(tip<0 || distance>contact*contact)continue;
            owner=h;
            sliderTip=tip;
            startY=Dot(tips[tip]-center,up);
            startVolume=radio::Volume();
            DLOG("radio slider: %s contact hand=%d volume=%.2f",tip?"index":"thumb",h,startVolume);
        }
        const float vertical=Dot(tips[sliderTip]-center,up);
        radio::SetVolume(startVolume+(vertical-startY)/(height*.74f));
        break;
    }
    togglePanel={toggleCenter,right,up,width*.75f};
    DrawRadioDisplayToggle();
    if(!expanded)return {};
    if(DrawRadioTitle()) {
        constexpr float titleAspect=wrist_ammo::RadioTitleAspect;
        const float titleWidth=.137f*scale+.03f*frame.worldScale;
        // The tallest knob vertex on the GPS casing sits at local Y = .082749.
        const V3 titleCenter=panelOrigin+x*.023f+y*.082749f
            +up*(.005f*frame.worldScale+titleWidth*titleAspect*.5f)-right*(.01f*frame.worldScale);
        titlePanel={titleCenter,right,up,titleWidth};
    }
    buttonPanel={buttonsCenter,right,up,width};
    DrawRadioButtons(radio::Powered());
    int percent=int(radio::Volume()*100+.5f);
    static int previous=-1;
    if(previous!=percent) {
        previous=percent;
        auto& art=wrist_ammo::slider;
        const int thumb=209-int(percent*1.89f+.5f);
        const unsigned glyphs[]={31599,11415,29671,29647,23497,31183,31215,29257,31727,31695};
        for(int j=0;j<256;++j)for(int i=0;i<64;++i){
            int dx=i-32,dy=j-std::clamp(j,30,201);
            int r=dx*dx+dy*dy;
            uint32_t color=r<=900?0xffcccccc:0;
            if(r<625)color=0xff000000;
            if(dx*dx+(j-thumb)*(j-thumb)<=19*19)color=0xff007fc3;
            int digits=percent==100?3:percent>=10?2:1;
            int gx=i-(32-(digits*8-2)/2),gy=j-thumb+5;
            if(gx>=0 && gx<digits*8 && gx%8<6 && gy>=0 && gy<10){
                int divisor=digits-1-gx/8;
                int digit=(percent/(divisor==2?100:divisor==1?10:1))%10;
                if(glyphs[digit] & (1u<<(14-gy/2*3-gx%8/2)))color=0xffffffff;
            }
            if((i>=22 && i<=28 && j>=242 && j<=248) ||
               (i>=28 && i<=38 && abs(j-245)<=2+(i-28)/2))color=0xffffffff;
            art.pixels[j*64+i]=color;
        }
        art.dirty=true;
    }
    return {center,right,up,width};
}
static wrist_ammo::Panel WristAmmoPanel(const PoseFrame& frame) {
    if (g_cfg.hideStatusHud && g_cfg.ammoPanel && arms::WeaponVisibleForHud() && controls::Active() && !controls::MacheteSelected() && !controls::MapOpen()
        && !controls::MountedWeapon() && !frame.mountHandoff && !controls::MenuControls() && g_hudClip >= 0) {
        const xr::HandState& rh = xr::Hand(1);
        if (rh.gripValid && rh.poseAuthority) {
            V3 anchor,fw,up;
            const auto source=controls::MortarControls()?arms::ReadMortarHudAnchor(anchor,fw,up):arms::MortarHudAnchor::Controller;
            if (source==arms::MortarHudAnchor::Unavailable) return {};
            if (source==arms::MortarHudAnchor::PlantedWrist) {
                anchor=frame.LocalPosition(frame.game.ReferencePosition(anchor));
                fw=frame.LocalDirection(frame.game.ReferenceDirection(fw));
                up=frame.LocalDirection(frame.game.ReferenceDirection(up));
            } else {
                anchor=ToV3(rh.grip.position);
                float so[3], sd[3], su[3];
                fw=QRot(rh.grip.orientation,{0,0,-1}); up=QRot(rh.grip.orientation,{0,1,0});
                // In a cease-fire area and during a draw the gun may have no current sight ray.
                if (arms::SightFrame(so, sd, su)) {
                    fw=frame.LocalDirection({sd[0],sd[1],sd[2]});
                    up=frame.LocalDirection({su[0],su[1],su[2]});
                }
            }
            fw = Norm(fw); up = Norm(up - fw * Dot(up, fw));
            V3 rt = Norm(Cross(fw, up));
            static LONG drawn = -1; if (drawn != g_hudAmmoSeq) { drawn = g_hudAmmoSeq; DrawWeaponAmmo(g_hudClip, g_hudPouch); }
            // secondary weapons (hip slot, or held one-handed) sit closer to the hand: their own gap
            // (decided once per weapon drawn, so a rifle's support hand leaving the gun for a moment can't move it)
            static void* latchW = nullptr; static bool latchSecond = false; static double latchAt = 0;
            void* cw = arms::CurrentWeapon();
            if (cw != latchW) { latchW = cw; latchAt = NowMs(); latchSecond = controls::SecondarySelected(); }
            else if (NowMs() - latchAt < 2000.0) { float fgx[3]; bool oneH = false; if (arms::Foregrip(cw,fgx,oneH) && oneH && NowMs() - latchAt > 1000.0) latchSecond = true; }   // held one-handed once the draw animation settled
            const bool second = latchSecond;
            const float handSide=xr::LeftHanded()?-1.f:1.f;
            V3 p = anchor + rt * (handSide*(second ? g_cfg.ammoPanelRight2 : g_cfg.ammoPanelRight)) + up * g_cfg.ammoPanelUp + fw * g_cfg.ammoPanelFwd;
            const float yw = handSide*g_cfg.ammoPanelYaw * 0.0174533f, tl = g_cfg.ammoPanelTilt * 0.0174533f;
            V3 back = fw * -1.0f;
            V3 zq = Norm(back * cosf(yw) - rt * sinf(yw));           // the panel's face: back toward you, turned inward
            zq = Norm(zq * cosf(tl) + up * sinf(tl));                 // and tilted up
            const V3 xq=Norm(Cross(up,zq)), yq=Cross(zq,xq);
            const V3 wristOut=source==arms::MortarHudAnchor::PlantedWrist
                ?rt:QRot(rh.grip.orientation,{1,0,0});
            const V3 wristUp=source==arms::MortarHudAnchor::PlantedWrist
                ?up:QRot(rh.grip.orientation,{0,1,0});
            // Clear the wrist and rifle stock with the whole quad, including
            // the lower reserve count. Keep larger configured offsets.
            const auto clear=[&](V3 axis,float gap) {
                const float extent=.5f*g_cfg.ammoPanelWidth
                    *(fabsf(Dot(xq,axis))+wrist_ammo::FirearmAspect*fabsf(Dot(yq,axis)));
                p=p+axis*fmaxf(0,gap+extent-Dot(p-anchor,axis));
            };
            clear(wristOut*handSide,.06f);
            clear(wristUp,.05f);
            return {frame.WorldPosition(p),frame.WorldDirection(xq),frame.WorldDirection(yq),
                    g_cfg.ammoPanelWidth*frame.worldScale};
        }
    }
    return {};
}
static wrist_ammo::Watch WatchPanel(const PoseFrame& frame,const XrPosef& head) {
    if(!wristwatch::Enabled() || controls::LoadingControls() || controls::MenuControls() ||
       controls::CinematicControls() || controls::WatchActive() || controls::ItemControls() ||
       arms::LoadingTransition() || g_handFitActive || g_liveAlignment ||
       notebook::MenuVisibleForCapture() || notebook::MissionPromptOwnsInput()) return {};
    wristwatch::Display display;
    if(!wristwatch::Read(xr::CurrentInputStamp(),frame.bodyOwner.skeleton,display)) {
        return {};
    }
    const auto& watch=display.mount;
    const auto toHead=ToV3(head.position)-watch.center;
    if(Dot(toHead,toHead)>2.25f)return {};
    return {{frame.WorldPosition(watch.center),frame.WorldDirection(watch.right),frame.WorldDirection(watch.up),
        2.f*wristwatch::CaseRadius},frame.WorldDirection(watch.normal),
        display.seconds,display.turn,display.gripping};
}
// v234: grenade / molotov counter (one framed box, same colours as the ammo panel)
static void DrawGrenades(int count) {
    static HDC dc = nullptr; static HBITMAP bmp = nullptr; static uint32_t* bits = nullptr; static HFONT fBig = nullptr;
    const int W = xr::GrenW, H = xr::GrenH;
    if (!dc) {
        dc = CreateCompatibleDC(nullptr);
        BITMAPINFO bi{}; bi.bmiHeader.biSize = sizeof bi.bmiHeader; bi.bmiHeader.biWidth = W; bi.bmiHeader.biHeight = -H; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
        bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, (void**)&bits, nullptr, 0); SelectObject(dc, bmp);
        fBig = CreateFontA(104, 0, 0, 0, FW_BOLD, 0, 0, 0, ANSI_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, "Arial");
        SetBkMode(dc, TRANSPARENT);
    }
    if (!bits) return;
    RECT all{ 0, 0, W, H }; FillRect(dc, &all, (HBRUSH)GetStockObject(BLACK_BRUSH));
    const RECT box{ 8, 6, W - 8, H - 6 };
    HPEN pen = CreatePen(PS_SOLID, 6, RGB(255, 255, 255)); HGDIOBJ op = SelectObject(dc, pen); HGDIOBJ ob = SelectObject(dc, GetStockObject(NULL_BRUSH));
    RoundRect(dc, box.left, box.top, box.right, box.bottom, 34, 34); SelectObject(dc, op); SelectObject(dc, ob); DeleteObject(pen);
    char t[16]; snprintf(t, sizeof t, "%d", count < 0 ? 0 : count);
    SetTextColor(dc, RGB(255, 255, 255)); SelectObject(dc, fBig); RECT tr = box; DrawTextA(dc, t, -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    GdiFlush();
    static uint32_t out[xr::GrenW * xr::GrenH];
    for (int i = 0; i < W * H; ++i) {
        uint32_t p = bits[i]; int a = (int)((p & 0xFF) + ((p >> 8) & 0xFF) + ((p >> 16) & 0xFF)) / 3;
        int inside = i / W >= box.top && i / W < box.bottom; int aa = a > (inside ? 70 : 0) ? a : (inside ? 70 : 0);
        out[i] = ((uint32_t)aa << 24) | ((uint32_t)(0x48 * a / 255) << 16) | ((uint32_t)(0xAA * a / 255) << 8) | (uint32_t)(0xFD * a / 255);
    }
    wrist_ammo::grenade.Update(out);
}
// Physical grabs and timed arc aim share the native inventory count and wrist artwork.
static wrist_ammo::Panel GrenadePanel(const PoseFrame& frame) {
    static double arcUntil=0;
    static int arcHand=-1,drawnCount=-1;
    const bool enabled=g_cfg.hideStatusHud && g_cfg.grenPanel && controls::Active() && controls::NormalControls()
        && !controls::MapOpen() && !controls::MenuControls() && !controls::PhoneOut()
        && !controls::VehicleMode() && !controls::PassiveRide() && xr::InputCurrent();
    int hand=-1,count=-1;
    if(!enabled) {
        arcUntil=0;arcHand=-1;
    } else if(controls::ReadHeldThrowableHud(hand,count)) {
        arcUntil=0;arcHand=-1;
    } else {
        const double now=NowMs();
        const int aiming=controls::ThrowAimHand();
        if(aiming>=0) {arcHand=aiming;arcUntil=now+g_cfg.grenPanelSecs*1000.0;}
        const auto hud=g_hudObj;
        if(arcHand>=0 && (aiming>=0 || now<arcUntil) && hud && !IsBadReadPtr(hud+0x10C,4)) {
            hand=arcHand;
            count=*reinterpret_cast<const int*>(hud+0x10C);
        }
    }
    const auto& wrist=xr::Hand(hand>=0?hand:0);
    if(hand>=0 && count>=0 && wrist.active && wrist.gripValid && wrist.poseAuthority) {
        if(drawnCount!=count) {drawnCount=count;DrawGrenades(count);}
        const XrPosef& ap0=wrist.grip;
        V3 fw = QRot(ap0.orientation, { 0, 0, -1 }), up = QRot(ap0.orientation, { 0, 1, 0 }), rt = QRot(ap0.orientation, { 1, 0, 0 });
        const float side=xr::PhysicalSide(hand)==0?-1.0f:1.0f;
        V3 p=ToV3(wrist.grip.position)+rt*(side*g_cfg.grenPanelLeft)+up*g_cfg.grenPanelUp+fw*g_cfg.grenPanelFwd;
        const float yw = g_cfg.ammoPanelYaw * 0.0174533f, tl = g_cfg.grenPanelTilt * 0.0174533f;   // more = top edge leans further away
        V3 zq=Norm(fw*-cosf(yw)-rt*(side*sinf(yw)));
        zq = Norm(zq * cosf(tl) + up * sinf(tl));
        V3 xq = Norm(Cross(up, zq)), yq = Cross(zq, xq);
        return {frame.WorldPosition(p),frame.WorldDirection(xq),frame.WorldDirection(yq),
                g_cfg.grenPanelWidth*frame.worldScale};
    }
    return {};
}

// v234: the clock under the map: h:mm AM/PM (or HH:MM with MapClock24h=1) in one wide framed light orange box
static void DrawClock(int hh, int mm) {
    static HDC dc = nullptr; static HBITMAP bmp = nullptr; static uint32_t* bits = nullptr; static HFONT fBig = nullptr, fSmall = nullptr;
    const int W = xr::ClockW, H = xr::ClockH;
    if (!dc) {
        dc = CreateCompatibleDC(nullptr);
        BITMAPINFO bi{}; bi.bmiHeader.biSize = sizeof bi.bmiHeader; bi.bmiHeader.biWidth = W; bi.bmiHeader.biHeight = -H; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
        bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, (void**)&bits, nullptr, 0); SelectObject(dc, bmp);
        fBig = CreateFontA(84, 0, 0, 0, FW_BOLD, 0, 0, 0, ANSI_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, "Arial");
        fSmall = CreateFontA(46, 0, 0, 0, FW_BOLD, 0, 0, 0, ANSI_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, "Arial");
        SetBkMode(dc, TRANSPARENT);
    }
    if (!bits) return;
    RECT all{ 0, 0, W, H }; FillRect(dc, &all, (HBRUSH)GetStockObject(BLACK_BRUSH));
    const RECT box{ 6, 6, W - 6, H - 6 };
    HPEN pen = CreatePen(PS_SOLID, 6, RGB(255, 255, 255)); HGDIOBJ op = SelectObject(dc, pen); HGDIOBJ ob = SelectObject(dc, GetStockObject(NULL_BRUSH));
    RoundRect(dc, box.left, box.top, box.right, box.bottom, 30, 30); SelectObject(dc, op); SelectObject(dc, ob); DeleteObject(pen);
    SetTextColor(dc, RGB(255, 255, 255));
    if (g_cfg.mapClock24) { char t[16]; snprintf(t, sizeof t, "%02d:%02d", hh, mm); SelectObject(dc, fBig); RECT tr = box; DrawTextA(dc, t, -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE); }
    else {   // 12 hour: "5:42" large with a smaller AM / PM, centred together on a common baseline
        char t[16], ap[4]; int h12 = hh % 12 == 0 ? 12 : hh % 12; snprintf(t, sizeof t, "%d:%02d", h12, mm); snprintf(ap, sizeof ap, "%s", hh < 12 ? "AM" : "PM");
        SIZE s1, s2; SelectObject(dc, fBig); GetTextExtentPoint32A(dc, t, (int)strlen(t), &s1); SelectObject(dc, fSmall); GetTextExtentPoint32A(dc, ap, 2, &s2);
        int gap = 10, x = (W - (s1.cx + gap + s2.cx)) / 2, base = H / 2 + 28;
        SetTextAlign(dc, TA_BASELINE | TA_LEFT);
        SelectObject(dc, fBig); TextOutA(dc, x, base, t, (int)strlen(t));
        SelectObject(dc, fSmall); TextOutA(dc, x + s1.cx + gap, base, ap, 2);
        SetTextAlign(dc, TA_TOP | TA_LEFT);
    }
    GdiFlush();
    static uint32_t out[xr::ClockW * xr::ClockH];
    for (int i = 0; i < W * H; ++i) {
        uint32_t p = bits[i]; int a = (int)((p & 0xFF) + ((p >> 8) & 0xFF) + ((p >> 16) & 0xFF)) / 3;
        int inside = i / W >= box.top && i / W < box.bottom && i % W >= box.left && i % W < box.right; int bg = inside ? 150 : 0; int aa = a > bg ? a : bg;
        out[i] = ((uint32_t)aa << 24) | ((uint32_t)(0x48 * a / 255) << 16) | ((uint32_t)(0xAA * a / 255) << 8) | (uint32_t)(0xFD * a / 255);
    }
    wrist_ammo::mapClock.Update(out);
    xr::SetClockImage(out);
}
// v234 test 48: the view follows the DRAWN body update (CameraOnBodyClock=2, one game step behind the newest); a world
// matrix read from the game (held map, GPS) is from the newest one - move it with the body from the newest update to the drawn one
static void DrawnBodyFix(float Mc[16]) {
    float cl[3], Wl[16], cd[3], Wd[16];
    if (g_cfg.sceneViewMatchNative || g_camBodyClock != 2 || !arms::CamBoneRoot(cl, Wl, false) || !arms::CamBoneRoot(cd, Wd, true)) return;
    auto mul = [](const float* a, const float* b, float* o) { for (int r = 0; r < 4; ++r) for (int c = 0; c < 4; ++c) { float v = 0; for (int k = 0; k < 4; ++k) v += a[r * 4 + k] * b[k * 4 + c]; o[r * 4 + c] = v; } };
    float iW[16] = { Wl[0], Wl[4], Wl[8], 0, Wl[1], Wl[5], Wl[9], 0, Wl[2], Wl[6], Wl[10], 0, 0, 0, 0, 1 };
    float sx = Wl[0] * Wl[0] + Wl[1] * Wl[1] + Wl[2] * Wl[2];
    if (!(sx > 1e-6f && fabsf(sx - 1.0f) < 0.05f)) return;
    for (int c = 0; c < 3; ++c) iW[12 + c] = -(Wl[12] * iW[c] + Wl[13] * iW[4 + c] + Wl[14] * iW[8 + c]);
    float D[16], T[16]; mul(iW, Wd, D); mul(Mc, D, T);
    float dd = (T[12] - Mc[12]) * (T[12] - Mc[12]) + (T[13] - Mc[13]) * (T[13] - Mc[13]) + (T[14] - Mc[14]) * (T[14] - Mc[14]);
    if (dd < 0.5f * 0.5f) memcpy(Mc, T, 64);
}
// v234: health + syrettes beside the map clock, in the game's style: syrette icons (white) over a segmented red health bar
static void DrawHealth(float ratio, int segs, int syr) {
    const int W = xr::HealthW, H = xr::HealthH; static uint32_t out[xr::HealthW * xr::HealthH];
    auto put = [&](int x, int y, int r, int g, int b, int a) { if (x < 0 || y < 0 || x >= W || y >= H) return; out[y * W + x] = ((uint32_t)a << 24) | ((uint32_t)(b * a / 255) << 16) | ((uint32_t)(g * a / 255) << 8) | (uint32_t)(r * a / 255); };
    auto rect = [&](int x0, int y0, int x1, int y1, int r, int g, int b, int a) { for (int y = y0; y < y1; ++y) for (int x = x0; x < x1; ++x) put(x, y, r, g, b, a); };
    memset(out, 0, sizeof out);
    // backing: dark, rounded corners
    for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x) { int dx = x < 14 ? 14 - x : x > W - 15 ? x - (W - 15) : 0, dy = y < 14 ? 14 - y : y > H - 15 ? y - (H - 15) : 0; if (dx * dx + dy * dy <= 196) put(x, y, 0, 0, 0, 120); }
    // syrettes: up to 8 icons, left to right
    if (syr < 0) syr = 0; if (syr > 8) syr = 8;
    for (int i = 0; i < syr; ++i) {
        int x = 16 + i * 37, y = 22;
        rect(x + 6, y + 8, x + 26, y + 22, 235, 235, 235, 255);     // barrel
        rect(x + 9, y + 11, x + 23, y + 19, 200, 40, 30, 255);       // red liquid
        rect(x + 26, y + 13, x + 33, y + 17, 235, 235, 235, 255);    // needle base
        rect(x + 33, y + 14, x + 35, y + 16, 235, 235, 235, 255);    // needle
        rect(x + 1, y + 13, x + 6, y + 17, 235, 235, 235, 255);      // plunger rod
        rect(x + 0, y + 9, x + 2, y + 21, 235, 235, 235, 255);       // plunger head
    }
    // health bar: segments, filled red by the health fraction
    if (segs < 1 || segs > 10) segs = 5;
    if (!(ratio >= 0.0f)) ratio = 0.0f; if (ratio > 1.0f) ratio = 1.0f;
    const int bx0 = 16, bx1 = W - 16, by0 = 70, by1 = 104, gap = 6;
    const float sw = (float)(bx1 - bx0 - gap * (segs - 1)) / segs;
    for (int k = 0; k < segs; ++k) {
        int x0 = bx0 + (int)(k * (sw + gap)), x1 = (int)(x0 + sw);
        float f = ratio * segs - k; if (f < 0) f = 0; if (f > 1) f = 1;
        rect(x0, by0, x1, by1, 60, 10, 8, 200);                        // empty segment
        rect(x0, by0, x0 + (int)((x1 - x0) * f), by1, 215, 35, 25, 255);   // health
        for (int x = x0; x < x1; ++x) { put(x, by0, 255, 255, 255, 140); put(x, by1 - 1, 255, 255, 255, 140); }
        for (int y = by0; y < by1; ++y) { put(x0, y, 255, 255, 255, 140); put(x1 - 1, y, 255, 255, 255, 140); }
    }
    wrist_ammo::mapHealth.Update(out);
    xr::SetHealthImage(out);
}
// Reuse the map attachment and artwork for both eyes. The normal route
// puts these panels into the eye color buffer with the native scene depth.
static wrist_ammo::MapPanels MapStatusPanels(const PoseFrame& frame,const xr::FrameViews& fv,bool compositor=false) {
    wrist_ammo::MapPanels panels;
    float cp[3], cw[3], ch[3]; int hh=0, mm=0;
    if (arms::MapClock(cp, cw, ch)) {
        const bool clockOn=g_cfg.mapClock && arms::GameTimeOfDay(hh,mm);
        const int clockKey=hh*60+mm+(g_cfg.mapClock24?1440:0);
        static int drawn=-1;if(clockOn && drawn!=clockKey) { drawn=clockKey;DrawClock(hh,mm); }
        V3 p0 = frame.LocalPosition({ cp[0], cp[1], cp[2] });
        V3 xw = frame.LocalPosition({ cp[0] + cw[0], cp[1] + cw[1], cp[2] + cw[2] }) - p0;
        V3 yh = frame.LocalPosition({ cp[0] + ch[0], cp[1] + ch[1], cp[2] + ch[2] }) - p0;
        // v234 test 47: the map's world matrix as it is drawn now, converted with this frame (the same one the eye
        // cameras are posed with) - the game-thread conversion drifted while walking with the stick
        uint8_t* mg = nullptr; float mp[4][3];
        if (arms::MapClockModel(mg, mp) && mg && !IsBadReadPtr(mg + 0x170, 64)) {
            float Mc[16]; memcpy(Mc, mg + 0x170, 64); const float* M = Mc;
            if (!arms::PresentationMapWorld(mg,Mc)) DrawnBodyFix(Mc);
            auto loc = [&](const float* m) { V3 w{ m[0] * M[0] + m[1] * M[4] + m[2] * M[8] + M[12], m[0] * M[1] + m[1] * M[5] + m[2] * M[9] + M[13], m[0] * M[2] + m[1] * M[6] + m[2] * M[10] + M[14] };
                return frame.LocalPosition(frame.game.ReferencePosition(w)); };
            p0 = loc(mp[0]); xw = loc(mp[3]) - loc(mp[2]); yh = loc(mp[1]) - p0;
        }
        V3 xq = Norm(xw), yq = Norm(yh - xq * Dot(yh, xq)), zq = Cross(xq, yq);
        V3 mid = (ToV3(fv.views[0].pose.position) + ToV3(fv.views[1].pose.position)) * 0.5f;
        if (Dot(zq, mid - p0) < 0) { xq = xq * -1.0f; zq = zq * -1.0f; }   // the face toward you (text not mirrored)
        // the clock on the left and the health + syrettes panel on the right, side by side, centred under the map,
        // their top edges on the map's bottom edge
        const bool hpOn = g_cfg.mapHealth && g_hudObj && !IsBadReadPtr(g_hudObj + 0x288, 0x24);
        const float cwid = clockOn ? g_cfg.mapClockWidth : 0.0f, hwid = hpOn ? g_cfg.mapHealthWidth : 0.0f, gap = hpOn && clockOn ? g_cfg.mapPanelGap : 0.0f;
        const float total = cwid + gap + hwid;
        const float hgt = cwid * (float)xr::ClockH / (float)xr::ClockW;
        V3 p = p0 + xq * (-total * 0.5f + cwid * 0.5f) - yq * (hgt * 0.5f - g_cfg.mapClockUp) + zq * 0.002f;
        XrPosef kp; kp.orientation = QuatFromBasis(xq, yq, zq); kp.position = { p.x, p.y, p.z };
        if(clockOn) {
            panels.clock={frame.WorldPosition(p),frame.WorldDirection(xq),frame.WorldDirection(yq),cwid*frame.worldScale};
            if(compositor) xr::SetClockLayer(kp,cwid);
        }
        if (hpOn) {
            float raw = *(float*)(g_hudObj + 0x288); int segs = *(int*)(g_hudObj + 0x290), syr = *(int*)(g_hudObj + 0x2A8);
            static float maxHp = 1500.0f; if (raw > maxHp) maxHp = raw;   // the player's health runs 0-1500 (5 segments of 300)
            static float dRaw = -1; static int dSyr = -1, dSegs = -1;
            if (raw != dRaw || syr != dSyr || segs != dSegs) {
                static int nl = 0; if (nl++ < 12) LOG("HUD: health %.0f (%d segments), syrettes %d", raw, segs, syr);
                dRaw = raw; dSyr = syr; dSegs = segs; DrawHealth(raw / maxHp, segs, syr);
            }
            const float hh = hwid * (float)xr::HealthH / (float)xr::HealthW;
            V3 q = p0 + xq * (total * 0.5f - hwid * 0.5f) - yq * (hh * 0.5f - g_cfg.mapClockUp) + zq * 0.002f;
            XrPosef hp; hp.orientation = kp.orientation; hp.position = { q.x, q.y, q.z };
            panels.health={frame.WorldPosition(q),frame.WorldDirection(xq),frame.WorldDirection(yq),hwid*frame.worldScale};
            if(compositor) xr::SetHealthLayer(hp,hwid);
        }
    }
    return panels;
}
// short on-screen notes (DLSS mode), shown on the menu layer for a moment
static char g_toast[128] = ""; static double g_toastUntil = 0; static bool g_toastNew = false; static XrPosef g_toastPose{};
static void ShowToast(const char* t) { snprintf(g_toast, sizeof g_toast, "%s", t); g_toastUntil = NowMs() + 2500.0; g_toastNew = true; }
static void DrawToast() {
    static HDC dc = nullptr; static HBITMAP bmp = nullptr; static uint32_t* bits = nullptr; static HFONT big = nullptr;
    const int W = xr::MenuW, H = xr::MenuH;
    if (!dc) {
        dc = CreateCompatibleDC(nullptr);
        BITMAPINFO bi{}; bi.bmiHeader.biSize = sizeof bi.bmiHeader; bi.bmiHeader.biWidth = W; bi.bmiHeader.biHeight = -H; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
        bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, (void**)&bits, nullptr, 0); SelectObject(dc, bmp);
        big = CreateFontA(30, 0, 0, 0, FW_BOLD, 0, 0, 0, ANSI_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, "Arial");
        SetBkMode(dc, TRANSPARENT);
    }
    if (!bits) return;
    RECT all{ 0, 0, W, H }; HBRUSH bg = CreateSolidBrush(RGB(0, 0, 0)); FillRect(dc, &all, bg); DeleteObject(bg);
    RECT box{ 0, H / 2 - 40, W, H / 2 + 40 }; HBRUSH bb = CreateSolidBrush(RGB(24, 24, 24)); FillRect(dc, &box, bb); DeleteObject(bb);
    SelectObject(dc, big); SetTextColor(dc, RGB(255, 240, 200));
    RECT tr{ 10, H / 2 - 40, W - 10, H / 2 + 40 }; DrawTextA(dc, g_toast, -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    GdiFlush();
    static uint32_t out[xr::MenuW * xr::MenuH];
    for (int i = 0; i < W * H; ++i) { uint32_t p = bits[i]; bool in = i / W >= H / 2 - 40 && i / W < H / 2 + 40;
        out[i] = in ? (0xF0000000u | ((p & 0xFF) << 16) | (p & 0xFF00) | ((p >> 16) & 0xFF)) : 0u; }
    xr::SetMenu(out, g_toastPose, 0.6f);
}
static void ToastTick(const xr::FrameViews& fv) {
    char weaponTestMessage[160];
    if(arms::PollWeaponTestMessage(weaponTestMessage,sizeof weaponTestMessage))ShowToast(weaponTestMessage);
    if(g_cleanHud) { g_toast[0]=0; g_toastNew=false; g_toastUntil=0; return; }
    if (!g_toast[0] || NowMs() > g_toastUntil) return;
    if (g_toastNew) {
        g_toastNew = false;
        const XrPosef& h = fv.views[0].pose;
        V3 mid = (ToV3(fv.views[0].pose.position) + ToV3(fv.views[1].pose.position)) * 0.5f;
        V3 fwd = QRot(h.orientation, { 0, 0, -1 }); fwd.y = 0; fwd = Norm(fwd);
        V3 zq = fwd * -1.0f, xq = Norm(Cross(V3{ 0, 1, 0 }, zq)), yq = Cross(zq, xq);
        g_toastPose.orientation = QuatFromBasis(xq, yq, zq);
        V3 p = mid + fwd * 0.75f + V3{ 0, -0.15f, 0 }; g_toastPose.position = { p.x, p.y, p.z };
        DrawToast();
    } else xr::SetMenu(nullptr, g_toastPose, 0.6f);
}
// v224 Home: smooth turning speed. Left arrow slower, right arrow faster (10% steps); Home again closes and saves.
static bool g_turnMenuOpen = false;
static void TurnMenu() {
    static bool prevH = false, prevL = false, prevR = false;
    bool h = (GetAsyncKeyState(VK_HOME) & 0x8000) != 0, kl = (GetAsyncKeyState(VK_LEFT) & 0x8000) != 0, kr = (GetAsyncKeyState(VK_RIGHT) & 0x8000) != 0;
    auto show = [](bool saved) { char t[96]; int pct = (int)lroundf(controls::TurnSpeed() * 100.0f);
        if (saved) snprintf(t, sizeof t, "Smooth turning speed %d%% - saved", pct);
        else snprintf(t, sizeof t, "<  Smooth turning speed %d%%  >", pct);
        ShowToast(t); if (!saved) g_toastUntil = NowMs() + 600000.0; };
    if (h && !prevH) {
        g_turnMenuOpen = !g_turnMenuOpen;
        if (g_turnMenuOpen) { show(false); LOG("turn speed menu open (%.0f%%)", controls::TurnSpeed() * 100.0f); }
        else { char path[MAX_PATH], b[32]; snprintf(path, MAX_PATH, "%sfc2vr.ini", g_dir); snprintf(b, sizeof b, "%.2f", controls::TurnSpeed());
            WritePrivateProfileStringA("VR", "SmoothTurnSpeed", b, path); show(true); LOG("turn speed %.0f%% saved", controls::TurnSpeed() * 100.0f); }
    }
    if (g_turnMenuOpen) {
        float k = controls::TurnSpeed();
        if (kl && !prevL) { controls::SetTurnSpeed(lroundf(k * 10.0f - 1.0f) / 10.0f); show(false); }
        if (kr && !prevR) { controls::SetTurnSpeed(lroundf(k * 10.0f + 1.0f) / 10.0f); show(false); }
    }
    prevH = h; prevL = kl; prevR = kr;
}
// v234 test 83: F1 weapon alignment menu - a tick box that hands the right stick to turning the held gun onto the dot
static int g_alignKeyVk = VK_F1;
static std::atomic<bool> g_notebookAlignPending{false};
static bool QueueNotebookAlignment() {
    const bool next=!g_notebookAlignPending.load();
    g_notebookAlignPending=next;
    LOG("notebook: live alignment %s",next?"queued":"canceled");
    return next;
}
static void DrawAlignMenu(int mode, int sel, int st, uint32_t key, const float adj[4]) {
    static HDC dc = nullptr; static HBITMAP bmp = nullptr; static uint32_t* bits = nullptr; static HFONT big = nullptr, mid = nullptr, small_ = nullptr;
    const int W = xr::MenuW, H = xr::MenuH;
    if (!dc) {
        dc = CreateCompatibleDC(nullptr);
        BITMAPINFO bi{}; bi.bmiHeader.biSize = sizeof bi.bmiHeader; bi.bmiHeader.biWidth = W; bi.bmiHeader.biHeight = -H; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
        bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, (void**)&bits, nullptr, 0); SelectObject(dc, bmp);
        big = CreateFontA(27, 0, 0, 0, FW_BOLD, 0, 0, 0, ANSI_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, "Arial");
        mid = CreateFontA(21, 0, 0, 0, FW_BOLD, 0, 0, 0, ANSI_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, "Arial");
        small_ = CreateFontA(17, 0, 0, 0, FW_NORMAL, 0, 0, 0, ANSI_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, "Arial");
        SetBkMode(dc, TRANSPARENT);
    }
    if (!bits) return;
    RECT all{ 0, 0, W, H }; HBRUSH bg = CreateSolidBrush(RGB(24, 24, 24)); FillRect(dc, &all, bg); DeleteObject(bg);
    SelectObject(dc, big); SetTextColor(dc, RGB(235, 225, 190));
    { RECT r{ 16, 10, W - 16, 42 }; DrawTextA(dc, "Weapon alignment", -1, &r, DT_CENTER | DT_SINGLELINE); }
    static const char* rows[2] = { "Turn the gun with the right stick", "Move the dot with the right stick" };
    for (int i = 0; i < 2; ++i) {   // the two tick boxes (one at a time)
        const int y = 48 + i * 38; const bool on = mode == i + 1;
        if (sel == i) { RECT hl{ 10, y, W - 10, y + 34 }; HBRUSH br = CreateSolidBrush(RGB(60, 52, 36)); FillRect(dc, &hl, br); DeleteObject(br);
                        HBRUSH fb = CreateSolidBrush(RGB(240, 200, 90)); FrameRect(dc, &hl, fb); DeleteObject(fb); }
        RECT bx{ 22, y + 5, 46, y + 29 }; HBRUSH wb = CreateSolidBrush(RGB(220, 220, 220)); FrameRect(dc, &bx, wb); RECT bx2{ 23, y + 6, 45, y + 28 }; FrameRect(dc, &bx2, wb); DeleteObject(wb);
        if (on) { RECT in{ 27, y + 10, 41, y + 24 }; HBRUSH tb = CreateSolidBrush(RGB(240, 200, 90)); FillRect(dc, &in, tb); DeleteObject(tb); }
        SelectObject(dc, mid); SetTextColor(dc, on ? RGB(140, 230, 140) : sel == i ? RGB(255, 240, 200) : RGB(200, 200, 200));
        RECT r{ 58, y + 6, W - 16, y + 32 }; DrawTextA(dc, rows[i], -1, &r, DT_LEFT | DT_SINGLELINE);
    }
    {   // status
        char t[160];
        if (st == 0) snprintf(t, sizeof t, mode ? "Draw a gun to align it" : "No gun in hand");
        else if (st == 1) snprintf(t, sizeof t, "Hold still - reading your aiming eye...");
        else snprintf(t, sizeof t, "Gun %.1f\xB0 %s %.1f\xB0 %s   Dot %.1f\xB0 %s %.1f\xB0 %s%s",
                      fabsf(adj[0]), adj[0] >= 0 ? "R" : "L", fabsf(adj[1]), adj[1] >= 0 ? "up" : "down",
                      fabsf(adj[2]), adj[2] >= 0 ? "R" : "L", fabsf(adj[3]), adj[3] >= 0 ? "up" : "down", st == 2 ? "" : "  (saved)");
        SelectObject(dc, small_); SetTextColor(dc, st == 2 ? RGB(140, 230, 140) : st == 1 ? RGB(240, 200, 90) : RGB(200, 200, 200));
        RECT r{ 22, 128, W - 16, 150 }; DrawTextA(dc, t, -1, &r, DT_LEFT | DT_SINGLELINE);
        (void)key;
    }
    SelectObject(dc, small_); SetTextColor(dc, RGB(185, 185, 185));
    RECT r{ 22, 156, W - 18, H - 6 };
    DrawTextA(dc,
        "Up/down or left stick to choose. Enter or A to edit and save. Right stick to adjust. F1 to close. B to cancel.\n"
        "Turn gun: look along the sights and hold still for one second. Move dot: steer it onto the sights.",
        -1, &r, DT_LEFT | DT_WORDBREAK);
    GdiFlush();
    static uint32_t out[xr::MenuW * xr::MenuH];
    for (int i = 0; i < W * H; ++i) { uint32_t p = bits[i]; out[i] = 0xF0000000u | ((p & 0xFF) << 16) | (p & 0xFF00) | ((p >> 16) & 0xFF); }
    xr::SetMenu(out, g_menuPoseX, 0.50f);
}
static bool AlignMenu(const xr::FrameViews& fv) {   // true while the menu is up
    static bool open = false, prevKey = false, prevUp = false, prevDn = false, prevEnter = false, prevClick = false; static double lastDraw = 0;
    static int lastSt = -1, mode = 0, lastMode = -1, sel = 0, lastSel = -1; static float lastAdj[4] = { 99, 99, 99, 99 };
    static bool keyRead = false; if (!keyRead) { keyRead = true; int vk = (int)IniF("WeaponAlignKey", (float)VK_F1); if (vk >= 0 && vk < 256) g_alignKeyVk = vk; LOG("weapon alignment menu key 0x%02X (WeaponAlignKey)", g_alignKeyVk); }
    // Sample every tracked frame, including short remote keyboard taps between frames.
    const SHORT state=g_alignKeyVk?GetAsyncKeyState(g_alignKeyVk):0;
    const bool k=(state&0x8000)!=0;
    const bool press=!prevKey && (k || (state&1)) && !(GetAsyncKeyState(VK_CONTROL)&0x8000);
    bool redraw = false;
    const bool play=controls::NormalControls() && !controls::MenuControls() && !controls::LoadingControls()
        && !controls::MapOpen() && !controls::MountedWeapon() && !controls::CinematicControls()
        && !freecam::FlightOwnsInput() && !arms::LoadingTransition() && controls::VehicleMode()==0;
    if(press && !play)LOG("weapon alignment: unavailable outside on-foot gameplay, vehicle=%d map=%d",controls::VehicleMode(),int(controls::MapOpen()));
    if(controls::LoadingControls()) g_notebookAlignPending=false;
    const bool requested=play && g_notebookAlignPending.exchange(false);
    const auto left=xr::Hand(0),right=xr::Hand(1);
    static bool prevBack=false,controllerReady=false;
    const bool back=right.active && right.btn2;
    const bool cancel=open && (!play || (controllerReady && back && !prevBack));
    prevBack=back;
    if ((press && (play || open)) || requested || cancel) {
        open=!open && !cancel;
        if (open) {
            const XrPosef& h = fv.views[0].pose;
            V3 mid = (ToV3(fv.views[0].pose.position) + ToV3(fv.views[1].pose.position)) * 0.5f;
            V3 fwd = QRot(h.orientation, { 0, 0, -1 }); fwd.y = 0; fwd = Norm(fwd);
            V3 zq = fwd * -1.0f, xq = Norm(Cross(V3{ 0, 1, 0 }, zq)), yq = Cross(zq, xq);
            g_menuPoseX.orientation = QuatFromBasis(xq, yq, zq);
            V3 p = mid + fwd * 0.82f + xq * (xr::LeftHanded() ? 0.34f : -0.34f) + V3{ 0, 0.13f, 0 }; g_menuPoseX.position = { p.x, p.y, p.z };   // leave the gun and centre aim line visible
            g_liveAlignment=true;controls::CaptureAlignmentInput(true);controllerReady=false;sel=0;mode=0;
            lastDraw=0;redraw=true;LOG("weapon alignment menu open");
        } else {
            if(mode) {mode=0;if(cancel) arms::CancelAlignMode();else arms::SetAlignMode(0);}
            g_liveAlignment=false;controls::CaptureAlignmentInput(false); LOG("weapon alignment menu closed");
        }
    }
    prevKey = k;
    if (!open) return false;
    const bool enter = (GetAsyncKeyState(VK_RETURN) & 0x8000) != 0;
    if(!controllerReady && right.active && left.active && !back && !right.btn1 && !right.stickClick
        && fabsf(left.stick.y)<.25f && fabsf(right.stick.x)<.25f && fabsf(right.stick.y)<.25f) controllerReady=true;
    const bool click=controllerReady && right.active && (right.btn1 || right.stickClick);
    const bool up=(GetAsyncKeyState(VK_UP)&0x8000) || (controllerReady && left.active && left.stick.y>.65f);
    const bool dn=(GetAsyncKeyState(VK_DOWN)&0x8000) || (controllerReady && left.active && left.stick.y<-.65f);
    if (!mode && ((up && !prevUp) || (dn && !prevDn))) { const int ns = up ? 0 : 1; if (ns != sel) { sel = ns; redraw = true; } }   // v234 test 86: Up / Down choose the row
    prevUp = up; prevDn = dn;
    if ((enter && !prevEnter) || (click && !prevClick)) {   // Enter ticks the chosen row, again unticks (saves)
        if(mode || arms::AlignStatus(nullptr,nullptr)>0) {
            mode=mode?0:sel+1; arms::SetAlignMode(mode);
            xr::Haptic(1,.25f,.03f); redraw=true;
        }
    }
    prevEnter = enter; prevClick = click;
    uint32_t key = 0; float adj[4] = { 0, 0, 0, 0 }; const int st = arms::AlignStatus(&key, adj);
    if (st != lastSt || mode != lastMode || sel != lastSel) redraw = true; for (int i = 0; i < 4; ++i) if (fabsf(adj[i] - lastAdj[i]) > 0.05f) redraw = true;
    const double now = NowMs();
    if (redraw && now - lastDraw > 50) { DrawAlignMenu(mode, sel, st, key, adj); lastDraw = now; lastSt = st; lastMode = mode; lastSel = sel; memcpy(lastAdj, adj, 16); }
    else xr::SetMenu(nullptr, g_menuPoseX, 0.50f);
    return true;
}
// v232 micro-stabilisation: a One Euro filter on the controller poses the arms and the weapon are built from.
// Extra smoothing lowers the resting cutoff for small motions. Speed still opens the filter for deliberate movements.
static float g_handCut = 8.0f, g_handBeta = 4.0f, g_handRotBeta = 0.06f;
struct EuroPose { bool have = false; V3 p{}, dp{}; XrQuaternionf q{ 0, 0, 0, 1 }; float w = 0; };
static float EuroAlpha(float fc, float dt) { float tau = 1.0f / (6.2831853f * fc); return 1.0f / (1.0f + tau / dt); }
static void EuroUpdate(EuroPose& e, XrPosef& pose, float dt, bool valid, float restCutoff) {
    V3 x = ToV3(pose.position); XrQuaternionf q = pose.orientation;
    if (!valid || !e.have || dt <= 0 || dt > 0.1f) { e.have = valid; e.p = x; e.q = q; e.dp = { 0, 0, 0 }; e.w = 0; return; }
    // position
    V3 v = (x - e.p) * (1.0f / dt);
    float ad = EuroAlpha(1.0f, dt); e.dp = e.dp + (v - e.dp) * ad;
    float sp = sqrtf(Dot(e.dp, e.dp));
    float a = EuroAlpha(restCutoff + g_handBeta * sp, dt); e.p = e.p + (x - e.p) * a;
    // orientation (nlerp, cutoff opened by the angular speed in deg/s)
    float d = e.q.x * q.x + e.q.y * q.y + e.q.z * q.z + e.q.w * q.w; if (d < 0) { q.x = -q.x; q.y = -q.y; q.z = -q.z; q.w = -q.w; d = -d; }
    float ang = 2.0f * acosf(fminf(1.0f, d)) * 57.29578f / dt;
    e.w += (ang - e.w) * ad;
    float b = EuroAlpha(restCutoff + g_handRotBeta * e.w, dt);
    XrQuaternionf r{ e.q.x + (q.x - e.q.x) * b, e.q.y + (q.y - e.q.y) * b, e.q.z + (q.z - e.q.z) * b, e.q.w + (q.w - e.q.w) * b };
    float n = sqrtf(r.x * r.x + r.y * r.y + r.z * r.z + r.w * r.w); if (n > 1e-6f) { r.x /= n; r.y /= n; r.z /= n; r.w /= n; }
    e.q = r;
    pose.position = { e.p.x, e.p.y, e.p.z }; pose.orientation = e.q;
}
#include "live_hand_fit.inl"

static xr::HandState SmoothHand(int side, XrTime t,bool palmAnchor,const xr::InputStamp& stamp,
                                const XrPosef* trackedHead,fc2vr::controllers::FitUse fitUse) {
    static EuroPose eg[2], ea[2]; static XrTime last[2] = { 0, 0 };
    static uint64_t generation[2]{},handGeneration[2]{};
    static XrPosef oldHead[2]{};
    static bool hadHead[2]{};
    const auto current=stamp.generation;
    if (generation[side]!=current || handGeneration[side]!=stamp.handGeneration[side]) {
        // A new controller/reference frame must not interpolate from old hardware.
        eg[side].have=ea[side].have=hadHead[side]=false; last[side]=0;
        generation[side]=current;handGeneration[side]=stamp.handGeneration[side];
    }
    xr::HandState h = xr::Hand(side);
    float dt = last[side] ? (float)((double)(t - last[side]) * 1e-9) : 0; last[side] = t;
    if(trackedHead && hadHead[side] && eg[side].have && dt>0 && dt<=.1f)
        fc2vr::controllers::CarryHandMotion(eg[side].p,eg[side].q,oldHead[side],*trackedHead,h.grip);
    hadHead[side]=trackedHead!=nullptr;
    if(trackedHead)oldHead[side]=*trackedHead;
    // the aim pose is rigid with the grip: filter the grip, carry the same correction to the aim
    const float restCutoff = g_handCut * (100.0f / g_handSmoothingPercent.load());
    XrPosef g0 = h.grip;
    EuroUpdate(eg[side], h.grip, dt, h.gripValid, restCutoff);
    if (h.gripValid && h.aimValid) {
        // aim = grip * offset: offset in the grip frame from the raw poses, re-applied to the filtered grip
        const auto gi=fc2vr::controllers::Conjugate(g0.orientation);
        const auto ro=fc2vr::controllers::Compose(gi,h.aim.orientation);
        V3 po = QRot(gi, ToV3(h.aim.position) - ToV3(g0.position));
        h.aim.orientation = fc2vr::controllers::Compose(h.grip.orientation,ro);
        V3 p = ToV3(h.grip.position) + QRot(h.grip.orientation, po); h.aim.position = { p.x, p.y, p.z };
        ea[side].have = false;
    } else EuroUpdate(ea[side], h.aim, dt, h.aimValid, restCutoff);
    if (g_handFitActive) {
        h=xr::Hand(side);
        eg[side].have=ea[side].have=false;
    }
    const auto rawGrip=h.grip,rawAim=h.aim;
    const int controller=xr::PhysicalSide(side);
    RefreshHandFit(controller);
    // Raw action poses and their authority stay in xr. Apply the runtime's
    // static calibration to the filtered hand contact point, in metres, before
    // reference/world scaling. Saved weapon rotations and aim axes are intact.
    fc2vr::tracking::Vec3 palm{};
    const bool indexHandle=g_otherControllerPalms && !h.questTouch && xr::UseIndexHandle(controller)
        && !g_controllerFit[controller].adjusted && h.gripValid && h.aimValid;
    h.usingRuntimePalm=!indexHandle && !g_controllerFit[controller].adjusted && palmAnchor && h.palmOffsetValid && h.gripValid
        && fc2vr::controllers::PalmPosition(h.grip,h.palmOffset,palm);
    if (indexHandle) {
        const auto offset=fc2vr::controllers::IndexHandleOffset(controller);
        ControllerFit contact;
        contact.adjusted=true;
        contact.offset={offset.x,offset.y,offset.z};
        contact.Apply(h.grip,h.aim,fitUse);
    } else if (h.usingRuntimePalm) h.grip.position={palm.x,palm.y,palm.z};
    else if (h.gripValid && h.aimValid) g_controllerFit[controller].Apply(h.grip,h.aim,fitUse);
    h.fittedPalm=h.gripValid && h.aimValid
        && (indexHandle || g_controllerFit[controller].adjusted);
    if (g_handFitActive) UpdateHandFit(side,stamp,h,rawGrip,rawAim,trackedHead!=nullptr);
    static int lastAnchor[2]={-1,-1};static uint64_t anchorGeneration[2]{};
    const int source=g_controllerFit[controller].adjusted?3:indexHandle?2:int(h.usingRuntimePalm);
    if(h.gripValid && (lastAnchor[side]!=source || anchorGeneration[side]!=current)) {
        lastAnchor[side]=source;anchorGeneration[side]=current;
        const char* sources[]={"grip","runtime palm","Valve Index handgrip","saved fit"};
        const auto saved=g_controllerFit[controller].offset;
        const V3 offset=source==3 ? V3{saved.x,saved.y,saved.z} : source==2
            ? fc2vr::controllers::IndexHandleOffset(controller) : source==1 ? h.palmOffset : V3{};
        LOG("alignment-16: %s contact anchor=%s requested=%d quest=%d runtimeOffset=%d offset %.1f %.1f %.1f mm",
            controller?"right":"left",sources[source],palmAnchor,h.questTouch,h.palmOffsetValid,
            offset.x*1000,offset.y*1000,offset.z*1000);
    }
    return h;
}
// Opt-in observation at viewport/eye boundaries. The sample IDs here describe
// CPU state; the paired short CB capture is needed to identify actual GPU data.
static double g_armedDiagnosticMs=0;
static bool g_autoTraceComplete=false;
// Bounded observation only: no synchronous GPU capture and no physics queries.
// Starts on movement after half a second of normal gameplay, including empty
// hands. Retain missing body matches rather than hiding them from the trace.
static void OnFootTrace(const PoseFrame& frame, const xr::FrameViews& views, bool stereo) {
    if (!g_cfg.onFootTrace) return;
    const bool shotTrace=g_cfg.onFootTrace==2;
    static bool active=false,done=false,haveHead=false,gpuCaptured=false;
    static bool mapGpuCaptured=false;static unsigned mapStable=0,mapMotion=0;
    static unsigned physicalFrames=0;static V3 previousForward{};
    static unsigned stable=0,frames=0;
    static V3 previousHead{};
    static std::string rows;
    const bool playable=stereo && controls::NormalControls() && !controls::MenuControls()
        && !controls::LoadingControls() && !controls::MountedWeapon() && controls::VehicleMode()==0 && !g_riding;
    const V3 head=(ToV3(views.views[0].pose.position)+ToV3(views.views[1].pose.position))*.5f;
    const V3 headStep=head-previousHead;
    const V3 headForward=QRot(views.views[0].pose.orientation,{0,0,-1});
    const bool physical=haveHead && (Dot(headStep,headStep)>.000016f || Dot(headForward,previousForward)<.99995f);
    previousForward=headForward;
    const auto& left=xr::Hand(0);
    const bool moving=fabsf(left.stick.x)>.2f || fabsf(left.stick.y)>.2f
        || (haveHead && Dot(headStep,headStep)>.000004f);
    previousHead=head;haveHead=true;
    // The ordinary movement sample can finish before the map is opened. Keep
    // one additional six-frame sample tied to the actual display mode, even
    // after the bounded CPU trace ends. It replaces the earlier GPU sample.
    const bool mapSample=stereo && controls::MapOpen() && controls::MapControls() && !controls::PhoneOut()
        && !controls::MenuControls() && !controls::LoadingControls() && controls::VehicleMode()==0 && !g_riding;
    mapStable=mapSample ? mapStable+1 : 0;
    mapMotion=mapSample && (physical || fabsf(xr::Hand(1).stick.x)>.2f) ? mapMotion+1 : 0;
    if(!shotTrace && !mapGpuCaptured && mapStable>=90 && mapMotion>=8 && cbcap::state==0) {
        cbcap::Arm(false);mapGpuCaptured=true;gpuCaptured=true;
        LOG("overlay-18 trace: map-motion GPU sample armed at frame %llu",(unsigned long long)frame.sequence);
    }
    if(done) return;
    if(!active) {
        stable=playable ? stable+1 : 0;
        if(stable<45 || !(shotTrace ? xr::Hand(1).trigger>.35f : moving)) return;
        rows.reserve(8u<<20);
        rows="frame,time_ms,anchor_seq,anchor_root,latest_seq,applied_frame,applied_body_seq,applied_anchor_seq,kick_seq,kick_time_ms,kick_component,kick_weapon,kick_sighted,native_x,native_y,native_z,view_x,view_y,view_z,anchor_x,anchor_y,anchor_z,live_x,live_y,live_z,latest_root_x,latest_root_y,latest_root_z,head_x,head_y,head_z,ref_x,ref_y,ref_z,room_taken_x,room_taken_y,room_taken_z,room_applied_x,room_applied_y,room_applied_z,hand_correction_x,hand_correction_y,hand_correction_z,stick_x,stick_y,right_trigger,raw_forward_x,raw_forward_y,view_forward_x,view_forward_y,passive_ride,normal_controls,kick_base_x,kick_base_y,kick_base_z,kick_x,kick_y,kick_z,root_axis_xx,root_axis_xy,root_axis_yx,root_axis_yy,head_forward_x,head_forward_y,head_forward_z,turn_stick,room_total_x,room_total_y,room_total_z,room_ack_x,room_ack_y,room_ack_z,applied_forward_x,applied_forward_y,applied_forward_z,applied_target_x,applied_target_y,applied_target_z,applied_palm_x,applied_palm_y,applied_palm_z,ref_right_x,ref_right_z,ref_forward_x,ref_forward_z,right_grip_x,right_grip_y,right_grip_z,matched_native_valid,matched_shot_seq,matched_shot_time_ms,matched_native_read_ms,matched_pawn_data,desired_stance_raw,effective_stance_raw,desired_look_x,desired_look_y,desired_look_z,desired_aim_x,desired_aim_y,desired_aim_z,effective_look_x,effective_look_y,effective_look_z,effective_aim_x,effective_aim_y,effective_aim_z,comfort_active,matched_weapon,matched_body_ms,gameplay_x,gameplay_y,gameplay_z,gameplay_forward_x,gameplay_forward_y,gameplay_forward_z,previous_draw_frame,requested_wrist_pitch,observed_draw_lanes\n";
        active=true;LOG("onfoot-15 trace: started at %s",shotTrace?"trigger (CPU only)":"movement");
    }
    const bool sticksQuiet=fabsf(left.stick.x)<.2f && fabsf(left.stick.y)<.2f && fabsf(xr::Hand(1).stick.x)<.2f;
    physicalFrames=playable && physical && sticksQuiet ? physicalFrames+1 : 0;
    if(!shotTrace && !gpuCaptured && frames>=900 && physicalFrames>=8) {
        cbcap::Arm(false);gpuCaptured=true;
        LOG("onfoot-15 trace: physical-motion GPU sample armed at frame %llu",(unsigned long long)frame.sequence);
    }
    const bool leaving=!stereo || controls::MenuControls() || controls::LoadingControls() || controls::VehicleMode()!=0;
    if((leaving && frames>=90) || frames>=(shotTrace?900u:5400u) || rows.size()>(8u<<20)-4096) {
        char path[MAX_PATH];snprintf(path,sizeof path,"%s%s",g_dir,shotTrace?"fc2vr_recoil_trace.csv":"fc2vr_onfoot_trace.csv");
        FILE* fp=fopen(path,"wb");
        if(fp) { const size_t written=fwrite(rows.data(),1,rows.size(),fp);fclose(fp);LOG("onfoot-15 trace: saved %u frames, %u/%u bytes to %s",frames,(unsigned)written,(unsigned)rows.size(),path); }
        else LOG("onfoot-15 trace: could not open %s",path);
        rows.clear();rows.shrink_to_fit();active=false;done=true;arms::SetCameraKickTrace(false);return;
    }
    const auto body=arms::ReadBodyPoses();arms::FrameUsage use{};arms::ReadFrameUsage(use);
    const auto kick=arms::ReadCameraKickTrace();
    float live[3]={NAN,NAN,NAN},heading=0;arms::PlayerState(live,&heading);
    const auto native=frame.bodyAnchor.nativeView; // exact prepared scene sample; never re-match during tracing
    const auto& grip=xr::Hand(1).grip.position;
    char row[4096];int used=snprintf(row,sizeof row,"%llu,%.3f,%llu,%d,%llu,%llu,%llu,%llu,%llu,%.3f,%08x,%08x,%d",
        (unsigned long long)frame.sequence,NowMs(),(unsigned long long)frame.bodyAnchor.sequence,frame.bodyAnchor.root,
        (unsigned long long)body.latest.sequence,(unsigned long long)use.appliedSequence,
        (unsigned long long)use.appliedBodySequence,(unsigned long long)use.anchorSequence,
        (unsigned long long)kick.sequence,kick.timeMs,(unsigned)kick.component,(unsigned)kick.weapon,kick.sighted);
    const float values[]={frame.nativeOrigin.x,frame.nativeOrigin.y,frame.nativeOrigin.z,
        frame.game.P.x,frame.game.P.y,frame.game.P.z,
        frame.bodyAnchor.position.x,frame.bodyAnchor.position.y,frame.bodyAnchor.position.z,
        live[0],live[1],live[2],body.latest.root[12],body.latest.root[13],body.latest.root[14],
        head.x,head.y,head.z,frame.reference.origin.x,frame.reference.origin.y,frame.reference.origin.z,
        g_rsTraceTaken.x,g_rsTraceTaken.y,g_rsTraceTaken.z,g_rsTraceApplied.x,g_rsTraceApplied.y,g_rsTraceApplied.z,
        use.bodyCorrection.x,use.bodyCorrection.y,use.bodyCorrection.z,left.stick.x,left.stick.y,xr::Hand(1).trigger,
        frame.raw.F.x,frame.raw.F.y,frame.game.F.x,frame.game.F.y,g_riding?1.0f:0.0f,controls::NormalControls()?1.0f:0.0f,
        kick.base[0],kick.base[1],kick.base[2],kick.kick[0],kick.kick[1],kick.kick[2],
        frame.bodyAnchor.transform[0],frame.bodyAnchor.transform[1],frame.bodyAnchor.transform[4],frame.bodyAnchor.transform[5],
        headForward.x,headForward.y,headForward.z,xr::Hand(1).stick.x,
        use.roomTotal.x,use.roomTotal.y,use.roomTotal.z,g_rsApplied.x,g_rsApplied.y,g_rsApplied.z,
        use.appliedForward.x,use.appliedForward.y,use.appliedForward.z,
        use.appliedTarget.x,use.appliedTarget.y,use.appliedTarget.z,use.appliedPalm.x,use.appliedPalm.y,use.appliedPalm.z,
        frame.reference.right.x,frame.reference.right.z,frame.reference.forward.x,frame.reference.forward.z,
        grip.x,grip.y,grip.z};
    for(float v:values) {
        if(used<0 || used>=(int)sizeof row) return;
        const int n=snprintf(row+used,sizeof row-used,",%.6f",v);
        if(n<0 || n>=(int)sizeof row-used) return;
        used+=n;
    }
    if(used<0 || used>=(int)sizeof row) return;
    const int n=snprintf(row+used,sizeof row-used,",%d,%llu,%.3f,%.3f,%08x,%u,%u",native.valid,
        (unsigned long long)native.shotSequence,native.shotTimeMs,native.timeMs,(unsigned)native.pawnData,
        native.desiredStance,native.effectiveStance);
    if(n<0 || n>=(int)sizeof row-used) return;used+=n;
    for(float angle:native.angles) {
        const int count=snprintf(row+used,sizeof row-used,",%.8f",angle);
        if(count<0 || count>=(int)sizeof row-used) return;used+=count;
    }
    const auto draw=arms::LastRecoilDraw();
    const int extra=snprintf(row+used,sizeof row-used,",%d,%08x,%.3f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%llu,%.4f,%u",frame.comfortActive,
        (unsigned)native.weapon,frame.bodyAnchor.timeMs,frame.gameplay.P.x,frame.gameplay.P.y,frame.gameplay.P.z,
        frame.gameplay.F.x,frame.gameplay.F.y,frame.gameplay.F.z,(unsigned long long)draw.frame,draw.pitch,draw.lanes);
    if(extra<0 || extra>=(int)sizeof row-used) return;used+=extra;
    if(used+1<(int)sizeof row) { row[used++]='\n';rows.append(row,(size_t)used);++frames; }
}
static void VehicleTrace(const PoseFrame& frame, int phase) {
    if (!g_cfg.autoVehicleTrace) return;
    static bool active = false, done = false;
    static unsigned stable = 0, frames = 0;
    static std::string rows;
    if (done) return;
    if (!active) {
        if (phase != 0) return;
        const bool ready=g_cfg.autoVehicleTrace>=3
            ? (g_armedDiagnosticMs>=1500)
            : (g_riding || controls::VehicleMode()!=0);
        stable = ready && frame.bodyAnchor.valid && (g_cfg.autoVehicleTrace>=3 || frame.bodyAnchor.sequence) ? stable+1 : 0;
        if (stable < 45) return;
        active = true; rows.reserve(1u<<20);
        rows = "frame,phase,time_ms,anchor_seq,anchor_root,native_x,native_y,native_z,view_x,view_y,view_z,anchor_x,anchor_y,anchor_z,latest_seq,previous_seq,body_time_ms,latest_root_x,latest_root_y,latest_root_z,previous_root_x,previous_root_y,previous_root_z,latest_camera_x,latest_camera_y,latest_camera_z,applied_frame,applied_body_seq,applied_anchor_seq,correction_x,correction_y,correction_z,hand_x,hand_y,hand_z,target_x,target_y,target_z,palm_x,palm_y,palm_z,palm_anchor\n";
        LOG("panel-trace-7 trace: started, 360 frames; %s",(g_cfg.autoVehicleTrace==1 || g_cfg.autoVehicleTrace==4) ? "short GPU capture at frame 90" : "CPU only, no GPU capture");
    }
    if (phase == 0) {
        if (++frames > 360) {
            char path[MAX_PATH]; snprintf(path,sizeof path,"%sfc2vr_vehicle_trace.csv",g_dir);
            FILE* fp = fopen(path,"wb");
            if (fp) { const size_t wrote = fwrite(rows.data(),1,rows.size(),fp); fclose(fp); LOG("panel-trace-7 trace: saved %u/%u bytes to %s",(unsigned)wrote,(unsigned)rows.size(),path); }
            else LOG("panel-trace-7 trace: could not open %s",path);
            rows.clear(); rows.shrink_to_fit(); active=false; done=true; g_autoTraceComplete=true; return;
        }
        if (frames == 90 && (g_cfg.autoVehicleTrace==1 || g_cfg.autoVehicleTrace==4)) cbcap::Arm(false);
    }
    const auto body = arms::ReadBodyPoses();
    arms::FrameUsage use{}; arms::ReadFrameUsage(use);
    char row[1536];
    const int n = snprintf(row,sizeof row,
        "%llu,%d,%.3f,%llu,%d,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%llu,%llu,%.3f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%llu,%llu,%llu,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%d\n",
        (unsigned long long)frame.sequence,phase,NowMs(),(unsigned long long)frame.bodyAnchor.sequence,frame.bodyAnchor.root,
        frame.nativeOrigin.x,frame.nativeOrigin.y,frame.nativeOrigin.z,frame.game.P.x,frame.game.P.y,frame.game.P.z,
        frame.bodyAnchor.position.x,frame.bodyAnchor.position.y,frame.bodyAnchor.position.z,
        (unsigned long long)body.latest.sequence,(unsigned long long)body.previous.sequence,body.latest.timeMs,
        body.latest.root[12],body.latest.root[13],body.latest.root[14],body.previous.root[12],body.previous.root[13],body.previous.root[14],
        body.latest.camera.x,body.latest.camera.y,body.latest.camera.z,
        (unsigned long long)use.appliedSequence,(unsigned long long)use.appliedBodySequence,(unsigned long long)use.anchorSequence,
        use.bodyCorrection.x,use.bodyCorrection.y,use.bodyCorrection.z,use.appliedHand.x,use.appliedHand.y,use.appliedHand.z,
        use.appliedTarget.x,use.appliedTarget.y,use.appliedTarget.z,
        use.appliedPalm.x,use.appliedPalm.y,use.appliedPalm.z,use.palmAnchorUsed);
    if (n > 0 && n < (int)sizeof row && rows.size()+(size_t)n <= (2u<<20)) rows.append(row,(size_t)n);
}

#include "weapon_test_menu.inl"
#include "vr_tutorial.inl"
#include "dealer_legend.inl"
#include "common/map_hand_pose.h"
static bool SafehouseNativeArms(const PoseFrame& frame) {
    static fc2vr::presentation::SafehouseSleep sleep;
    const bool watch=controls::WatchActive();
    if(!watch && !sleep.detached && NowMs()>sleep.armedUntil) return false;
    const auto body=arms::ReadBodyPoses().latest;
    const double now=NowMs();
    const V3 delta=frame.nativeOrigin-V3{body.camera.x,body.camera.y,body.camera.z};
    const float gapSq=fc2vr::tracking::OwnerFor(body,now).skeleton ? Dot(delta,delta) : -1.f;
    const bool reset=controls::LoadingControls() || controls::VehicleMode()!=0 || freecam::Active();
    const bool detached=sleep.Update(now,watch,reset,gapSq);
    return detached;
}

static void SubmitArmsFrame(const xr::FrameViews& fv, uint8_t* rc, const PoseFrame& frame) {
    const float s = frame.worldScale;
    if (!g_handFitActive) TurnMenu();
    if (!g_handFitActive && !DrawWeaponTestMenu(fv) && !g_liveAlignment) {
        ToastTick(fv);
        TutorialTick(fv);
    } else SuspendTutorials();
    // v234 test 75: the End-key hand angle menu is gone (fixed hand angles; weapons follow the controller)
    {   // controller pose for the arms/weapon and shots (game thread reads it)
        arms::Frame af;
        af.leftHanded=xr::LeftHanded();
        af.questAlignmentEnabled=g_handAlignment.automatic;
        af.otherControllerPalms=g_otherControllerPalms;
        const auto equipped=arms::EquippedWeapon();
        const bool driverSidearm=controls::DrivingSidearm();
        const bool palmEligible=controls::HandPresentationControls()
            && (controls::VehicleMode()==0 || driverSidearm) && !controls::MapOpen() && !controls::PhoneOut();
        const auto usePalm=[&](int side,bool questPalm) {
            return palmEligible && (xr::Hand(side).questTouch
                ? g_runtimePalmAnchor && g_handAlignment.automatic && questPalm : g_otherControllerPalms);
        };
        xr::HandState physical[2]; XrPosef inputHead; bool inputHeadValid = false;
        const bool inputCurrent = xr::InputSnapshot(physical,inputHead,inputHeadValid,&af.source);
        af.handAuthority = inputCurrent && physical[1].gripValid && physical[1].aimValid;
        af.leftAuthority = inputCurrent && physical[0].gripValid && physical[0].aimValid;
        af.headAuthority = inputCurrent && inputHeadValid;
        const bool onFootHands=(controls::HandPresentationControls() || controls::MapControls())
            && (!controls::VehicleMode() || driverSidearm) && !controls::MountedWeapon() && (!g_riding || driverSidearm)
            && !controls::LoadingControls() && !controls::MenuControls();
        const XrPosef* trackedHead=onFootHands && af.headAuthority ? &inputHead : nullptr;
        using fc2vr::controllers::FitUse;
        const bool aimingGun=equipped.kind==fc2vr::weapons::Kind::Other && onFootHands && palmEligible
            && !g_handFitActive && !controls::ItemControls() && !controls::MortarControls();
        xr::HandState rh=SmoothHand(1,fv.displayTime,usePalm(1,equipped.owner?g_handAlignment.weaponPalm:g_handAlignment.freePalm),
                                    af.source,af.handAuthority?trackedHead:nullptr,aimingGun?FitUse::Firearm:FitUse::Hand);
        af.weapon = (void*)equipped.owner;
        af.boatDriver = controls::BoatDriver();
        af.tillerPinned=af.boatDriver && (controls::WheelHands(true)&1u);
        af.machete = equipped.MeleeFor(equipped.owner);
        af.valid = true; af.handValid = rh.aimValid && rh.gripValid;
        af.questTouch[1] = rh.questTouch;
        af.runtimePalm[1]=rh.usingRuntimePalm;
        af.fittedPalm[1]=rh.fittedPalm;
        auto put = [](float* d, V3 v) { d[0] = v.x; d[1] = v.y; d[2] = v.z; };
        af.game = frame.game; af.frameSequence = frame.sequence;
        af.worldScale=frame.worldScale;
        af.fittingHands=g_handFitActive;
        af.gameplay=frame.gameplay;
        af.repairReach=frame.repairReach;
        af.inputReference=frame.reference;
        // Carry the camera's actual captured anchor. A second live read here
        // can advance a skeleton update while keeping the older camera origin.
        put(af.bonePub, frame.bodyAnchor.position);
        af.bonePubValid = frame.bodyAnchor.valid; af.bonePubRoot = frame.bodyAnchor.root;
        af.bonePubSeat = frame.bodyAnchor.followSeat;
        af.driverSeatEye=frame.bodyAnchor.driverSeatEye;
        af.nativeView=frame.bodyAnchor.nativeView;af.comfortActive=frame.comfortActive;
        af.preserveShotHeading=frame.preserveShotHeading;
        af.gameplayCameraTransport=frame.gameplayCameraTransport;
        af.gameplayCameraAnchor=frame.gameplayCameraAnchor;
        af.roomApplied=g_rsApplied;af.roomEpoch=g_rsEpoch;
        af.bonePubSequence = frame.bodyAnchor.sequence;
        af.bonePubTransform = frame.bodyAnchor.transform;
        af.bonePubSkeleton = frame.bodyAnchor.skeleton; af.bonePubGraphics = frame.bodyAnchor.graphics;
        af.bodyOwner=frame.bodyOwner;
        if (g_motionDiag) {   // v231 diagnostic (MotionDiag=1): does the skeleton (as the renderer will read it) still hold the hand the mod wrote?
            static int frames = 0, differ = 0; static float worst = 0; static double lastL = 0;
            float aw[3], lw[3], hd3[3], tg[3], lh[3]; long ds = 0;
            if (arms::DiagHand(aw, lw, hd3, tg, &ds) && arms::DiagLiveHand(lh)) {
                float dx = lh[0] - hd3[0], dy = lh[1] - hd3[1], dz = lh[2] - hd3[2], d = sqrtf(dx * dx + dy * dy + dz * dz);
                ++frames; if (d > 0.005f) { ++differ; if (d > worst) worst = d; }
            }
            double tn = NowMs();
            {   static int af = 0, adf = 0, hist[512] = {}; static float aw = 0; int dn = 0, wb = -1; float wm = 0;
                if (arms::DiagArmLive(&dn, &wb, &wm)) { ++af; if (dn) { ++adf; if (wb >= 0 && wb < 512) ++hist[wb]; if (wm > aw) aw = wm; } }
                if (tn - lastL > 10000.0 && af) {
                    char top[256] = ""; int o = 0;
                    for (int r = 0; r < 6; ++r) { int bi = -1, bv = 0; for (int i = 0; i < 512; ++i) if (hist[i] > bv) { bv = hist[i]; bi = i; } if (bi < 0) break; o += snprintf(top + o, sizeof top - o, " bone %d x%d", bi, bv); hist[bi] = 0; }
                    LOG("arm bone check: in %d of %d frames some arm bones differed from what the mod wrote (worst %.0f mm); most often:%s", adf, af, aw, top);
                    af = adf = 0; aw = 0; for (auto& h : hist) h = 0; } }
            if (tn - lastL > 10000.0 && frames) { LOG("skeleton check: in %d of %d frames the skeleton held a different right hand than the mod wrote (up to %.0f mm)", differ, frames, worst * 1000.0f); lastL = tn; frames = differ = 0; worst = 0; }
        }
        if (g_motionTrace > 0) {   // v231 motion trace: one line per frame
            static double t0 = 0; static long lastSeq = 0; static V3 lastRaw{}, lastBone{}, lastPl{};
            double tn = NowMs(); if (g_motionTrace == 270) { t0 = tn; lastSeq = arms::CamBoneSeq(); lastRaw = { frame.raw.P.x, frame.raw.P.y, frame.raw.P.z }; }
            float pl[3] = {}, hd = 0; bool plOk = arms::PlayerState(pl, &hd);
            long seq = arms::CamBoneSeq();
            V3 raw{ frame.raw.P.x, frame.raw.P.y, frame.raw.P.z }, bone{ af.bonePub[0], af.bonePub[1], af.bonePub[2] }, pp{ pl[0], pl[1], pl[2] };
            V3 dr = raw - lastRaw, db = bone - lastBone, dp = pp - lastPl;
            LOG("mt %6.1f ms | raw %.3f %.3f %.3f d %+6.1f mm | eff-raw %+6.1f %+6.1f %+6.1f mm | bone-raw %+6.1f %+6.1f %+6.1f mm (bone d %+6.1f mm, %ld upd) | player-raw %+6.1f %+6.1f %+6.1f mm (d %+6.1f mm)%s veh %d",
                tn - t0, raw.x, raw.y, raw.z, sqrtf(dr.x * dr.x + dr.y * dr.y + dr.z * dr.z) * 1000.0f,
                (frame.game.P.x - raw.x) * 1000.0f, (frame.game.P.y - raw.y) * 1000.0f, (frame.game.P.z - raw.z) * 1000.0f,
                (bone.x - raw.x) * 1000.0f, (bone.y - raw.y) * 1000.0f, (bone.z - raw.z) * 1000.0f, sqrtf(db.x * db.x + db.y * db.y + db.z * db.z) * 1000.0f, seq - lastSeq,
                (pp.x - raw.x) * 1000.0f, (pp.y - raw.y) * 1000.0f, (pp.z - raw.z) * 1000.0f, sqrtf(dp.x * dp.x + dp.y * dp.y + dp.z * dp.z) * 1000.0f, plOk ? "" : " (no player)", controls::VehicleMode());
            {   float aw[3], lw[3], hd3[3], tg[3]; long ds = 0;
                if (arms::DiagHand(aw, lw, hd3, tg, &ds)) {
                    V3 eye{ frame.game.P.x, frame.game.P.y, frame.game.P.z };
                    float lh[3] = { NAN, NAN, NAN }; arms::DiagLiveHand(lh);
                    { float ap[10], ar[10]; arms::DiagArm(ap, ar);
                      LOG("mt3 written bones vs camera, change since last frame: R fore %.1f mm %.2f deg | L fore %.1f mm %.2f deg | R upper %.1f mm %.2f deg | L upper %.1f mm %.2f deg | R twist %.1f mm %.2f deg | L twist %.1f mm %.2f deg | helper105 %.1f mm %.2f deg | helper104 %.1f mm %.2f deg | R hand %.1f mm %.2f deg | L hand %.1f mm %.2f deg",
                          ap[0], ar[0], ap[1], ar[1], ap[2], ar[2], ap[3], ar[3], ap[4], ar[4], ap[5], ar[5], ap[6], ar[6], ap[7], ar[7], ap[8], ar[8], ap[9], ar[9]); }
                    LOG("mt2 W(apply)-W(now) %+6.1f %+6.1f %+6.1f mm | hand-eye %+7.1f %+7.1f %+7.1f mm | hand-target %+6.1f %+6.1f %+6.1f mm | apply #%ld",
                        (aw[0] - lw[0]) * 1000.0f, (aw[1] - lw[1]) * 1000.0f, (aw[2] - lw[2]) * 1000.0f,
                        (hd3[0] - eye.x) * 1000.0f, (hd3[1] - eye.y) * 1000.0f, (hd3[2] - eye.z) * 1000.0f,
                        (hd3[0] - tg[0]) * 1000.0f, (hd3[1] - tg[1]) * 1000.0f, (hd3[2] - tg[2]) * 1000.0f, ds);
                }
            }
            lastSeq = seq; lastRaw = raw; lastBone = bone; lastPl = pp;
            if (--g_motionTrace == 0) { LOG("motion trace: done"); }
        }
        xr::HandState lh=SmoothHand(0,fv.displayTime,usePalm(0,g_handAlignment.freePalm),
                                    af.source,af.leftAuthority?trackedHead:nullptr,FitUse::Hand);
        {   // v234 two-handed grip through tracking dropouts. Holding the rifle puts the controllers right next to each
            // other, where the headset's cameras often lose one or both (tracked bit off, the pose only estimated) -
            // most of all while the hands are still. That revoked the hand's authority and the grip let go. While both
            // hands are tracked, each hand's grip / aim pose is kept relative to the other's grip; while the grip is held
            // and one hand is lost, it is put back there, on the weapon. With both lost, the right controller's own
            // (estimated) pose carries the weapon and the left hand stays on it.
            static bool haveRel = false; static int nLostL = 0, nLostR = 0, nLostB = 0;
            static XrVector3f relLP, relLAimP, relRP, relRAimP; static XrQuaternionf relLQg, relLQa, relRQg, relRQa;
            auto qmul = [](const XrQuaternionf& a, const XrQuaternionf& b) { return XrQuaternionf{
                a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
                a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z }; };
            auto qcon = [](const XrQuaternionf& q) { return XrQuaternionf{ -q.x, -q.y, -q.z, q.w }; };
            auto v3 = [](V3 v) { return XrVector3f{ v.x, v.y, v.z }; };
            // hand pose (grip + aim) stored in the frame of another grip, and put back from it
            auto store = [&](const xr::HandState& h, const XrPosef& base, XrVector3f& rp, XrVector3f& rap, XrQuaternionf& rqg, XrQuaternionf& rqa) {
                XrQuaternionf ic = qcon(base.orientation);
                rp = v3(QRot(ic, ToV3(h.grip.position) - ToV3(base.position)));
                rap = v3(QRot(ic, ToV3(h.aim.position) - ToV3(base.position)));
                rqg = qmul(ic, h.grip.orientation); rqa = qmul(ic, h.aim.orientation); };
            auto place = [&](xr::HandState& h, const XrPosef& base, const XrVector3f& rp, const XrVector3f& rap, const XrQuaternionf& rqg, const XrQuaternionf& rqa) {
                h.grip.position = v3(ToV3(base.position) + QRot(base.orientation, ToV3(rp)));
                h.aim.position = v3(ToV3(base.position) + QRot(base.orientation, ToV3(rap)));
                h.grip.orientation = qmul(base.orientation, rqg); h.aim.orientation = qmul(base.orientation, rqa);
                h.gripValid = h.aimValid = true; };
            const bool held = af.headAuthority && g_twoHandGrip && haveRel && lh.squeeze > 0.35f;
            if (af.handAuthority && af.leftAuthority && rh.gripValid && rh.aimValid && lh.gripValid && lh.aimValid) {
                store(lh, rh.grip, relLP, relLAimP, relLQg, relLQa);
                store(rh, lh.grip, relRP, relRAimP, relRQg, relRQa); haveRel = true;
            } else if (held && af.handAuthority && rh.gripValid) {   // left lost: left hand on the weapon
                place(lh, rh.grip, relLP, relLAimP, relLQg, relLQa); af.leftSynth = true;
                if (nLostL++ % 300 == 0) LOG("arms: left controller untracked - its hand held on the weapon (%d frames)", nLostL);
            } else if (held && af.leftAuthority && lh.gripValid) {   // right lost: right hand (and the weapon) follows the left
                place(rh, lh.grip, relRP, relRAimP, relRQg, relRQa); af.handSynth = true;
                if (nLostR++ % 300 == 0) LOG("arms: right controller untracked - its hand held on the weapon by the left (%d frames)", nLostR);
            } else if (held && rh.gripValid && rh.aimValid) {   // both lost: the runtime's estimated right pose, left on the weapon
                af.handSynth = true; place(lh, rh.grip, relLP, relLAimP, relLQg, relLQa); af.leftSynth = true;
                if (nLostB++ % 300 == 0) LOG("arms: both controllers untracked - weapon on the right controller's estimated pose (%d frames)", nLostB);
            }
            if (af.handSynth) af.handValid = true;
        }
        af.map=controls::MapPresentation();
        const bool handheldMap=af.map && onFootHands && !controls::VehicleMode()
            && !controls::MonocularOut() && !controls::CinematicControls() && !g_handFitActive;
        static fc2vr::presentation::MapHandPoseHold<XrPosef> mapPose[2];
        const fc2vr::presentation::MapHandContext mapContext{
            fv.spaceGeneration,af.roomEpoch,af.bodyOwner.skeleton,af.bodyOwner.graphics,af.leftHanded};
        const auto holdMapPose=[&](int side,xr::HandState& hand,bool tracked) {
            const auto* cached=mapPose[side].Update(handheldMap,mapContext,
                tracked && af.headAuthority && hand.gripValid && hand.aimValid
                    && fc2vr::authority::FinitePosition(hand.grip) && fc2vr::authority::FiniteOrientation(hand.grip)
                    && fc2vr::authority::FinitePosition(hand.aim) && fc2vr::authority::FiniteOrientation(hand.aim),
                {hand.grip,hand.aim,hand.questTouch,hand.usingRuntimePalm,hand.fittedPalm});
            if(!cached || !fv.HasTrackedHead() || !af.source.focused) return false;
            hand.grip=cached->grip;
            hand.aim=cached->aim;
            hand.questTouch=cached->questTouch;
            hand.usingRuntimePalm=cached->runtimePalm;
            hand.fittedPalm=cached->fittedPalm;
            return true;
        };
        af.mapRightHeld=holdMapPose(1,rh,af.handAuthority && !af.handSynth);
        af.mapLeftHeld=holdMapPose(0,lh,af.leftAuthority && !af.leftSynth);
        if(af.mapRightHeld) {
            af.questTouch[1]=rh.questTouch;
            af.runtimePalm[1]=rh.usingRuntimePalm;
            af.fittedPalm[1]=rh.fittedPalm;
            af.handValid=false;
        }
        static bool mapRightHeldLast=false;
        if(af.mapRightHeld!=mapRightHeldLast) {
            LOG("map right hand: %s",af.mapRightHeld ? "holding the last tracked GPS pose" : "visual pose hold ended");
            mapRightHeldLast=af.mapRightHeld;
        }
        const float* Wr = &F<float>(rc, cam::World);
        put(af.camRows[0], Norm({ Wr[0], Wr[1], Wr[2] })); put(af.camRows[1], Norm({ Wr[4], Wr[5], Wr[6] })); put(af.camRows[2], Norm({ Wr[8], Wr[9], Wr[10] }));
        if (af.handValid || af.mapRightHeld) {
            put(af.aimO, frame.ReferencePosition(ToV3(rh.aim.position)));
            put(af.aimR, frame.ReferenceDirection(QRot(rh.aim.orientation, { 1, 0, 0 })));
            put(af.aimU, frame.ReferenceDirection(QRot(rh.aim.orientation, { 0, 1, 0 })));
            put(af.aimB, frame.ReferenceDirection(QRot(rh.aim.orientation, { 0, 0, 1 })));
            put(af.gripO, frame.ReferencePosition(ToV3(rh.grip.position)));
        }
        af.questTouch[0] = lh.questTouch;
        af.runtimePalm[0]=lh.usingRuntimePalm;
        af.fittedPalm[0]=lh.fittedPalm;
        af.leftValid = lh.aimValid && lh.gripValid && !af.mapLeftHeld;
        af.pumpTracked[0]=lh.poseAuthority && lh.gripEvidence.Tracked() && lh.aimEvidence.Tracked() && !af.leftSynth;
        af.pumpTracked[1]=rh.poseAuthority && rh.gripEvidence.Tracked() && rh.aimEvidence.Tracked() && !af.handSynth;
        af.lSqueeze = (af.leftAuthority || af.leftSynth) ? lh.squeeze : 0; af.rSqueeze = (af.handAuthority || af.handSynth) ? rh.squeeze : 0;
        af.lTrigger = af.leftAuthority ? lh.trigger : 0;
        af.rTrigger = af.handAuthority ? rh.trigger : 0;
        af.phone = controls::PhoneOut() && !af.map && !af.weapon;
        if (af.leftValid || af.mapLeftHeld) {
            put(af.laimO, frame.ReferencePosition(ToV3(lh.aim.position)));
            put(af.laimR, frame.ReferenceDirection(QRot(lh.aim.orientation, { 1, 0, 0 })));
            put(af.laimU, frame.ReferenceDirection(QRot(lh.aim.orientation, { 0, 1, 0 })));
            put(af.laimB, frame.ReferenceDirection(QRot(lh.aim.orientation, { 0, 0, 1 })));
            put(af.lgripO, frame.ReferencePosition(ToV3(lh.grip.position)));
        }
        {
            const XrPosef hv=fv.HeadPose();
            put(af.headO, frame.ReferencePosition(ToV3(hv.position))); put(af.eyeL, frame.ReferencePosition(ToV3(fv.views[0].pose.position))); put(af.eyeR, frame.ReferencePosition(ToV3(fv.views[1].pose.position))); put(af.headF, frame.ReferenceDirection(QRot(hv.orientation, { 0, 0, -1 }))); af.headValid = true;
            put(af.headU, frame.ReferenceDirection(QRot(hv.orientation, { 0, 1, 0 })));
            float headYaw=0,corrected=0,transferred=0;uint64_t reference=0;
            arms::BodyYawBasis(atan2f(frame.raw.F.y,frame.raw.F.x),false,corrected,transferred,reference,&af.bodyHeadingValid);
            af.transferredBodyYaw=transferred;
            af.bodyYaw={arms::BodyYawOwner(),reference,af.source.sequence,af.source.receivedMs,headYaw,false,false};
            af.bodyYaw.tracked=af.headAuthority && fc2vr::body_yaw::HeadYaw(af.headF[0],af.headF[2],af.bodyYaw.headYaw);
            af.bodyYaw.headUp=af.headF[1];
            af.bodyYaw.onFoot=controls::LocomotionControls() && controls::VehicleMode()==0 && !controls::MountedWeapon() && !g_riding;
            af.bodyHeadingValid=af.bodyHeadingValid && af.bodyYaw.onFoot;
            // One raw input publication for all three physical turn witnesses.
            // Smoothed, synthesized or held controller poses cannot steer a body.
            if(af.headAuthority && af.leftAuthority && af.handAuthority && s>0) {
                const auto h=frame.ReferencePosition(ToV3(inputHead.position))*(1.f/s);
                const auto l=frame.ReferencePosition(ToV3(physical[0].grip.position))*(1.f/s);
                const auto r=frame.ReferencePosition(ToV3(physical[1].grip.position))*(1.f/s);
                af.bodyYaw.handsRelaxed=fc2vr::body_yaw::RelaxedHands(h,xr::LeftHanded()?r:l,xr::LeftHanded()?l:r,af.bodyYaw.handsYaw,af.bodyYaw.leftYaw,af.bodyYaw.rightYaw);
            }
            if(af.headAuthority) {
                const auto forward=frame.ReferenceDirection(QRot(inputHead.orientation,{0,0,-1}));
                af.bodyYaw.tracked=fc2vr::body_yaw::HeadYaw(forward.x,forward.z,af.bodyYaw.headYaw);
                af.bodyYaw.headUp=forward.y;
            }
#if defined(FC2VR_BODY_YAW_TESTING)
            if(body_yaw_fixture::current.configured){
                const auto& test=body_yaw_fixture::current;
                af.bodyYawFixture=true;af.bodyYaw.sequence=test.sequence;af.bodyYaw.receivedMs=test.received;
                af.bodyYaw.tracked=test.tracked && fc2vr::body_yaw::HeadYaw(af.headF[0],af.headF[2],af.bodyYaw.headYaw);
                af.bodyYaw.onFoot=af.bodyYaw.onFoot && test.allowed;
            }
#endif
        }
        // F2 (then 3 s) with the machete in hand: the right controller's tilt (up from level) and turn (inward from where the head
        // faces) at this moment is added to MacheteAngle / MacheteYaw and saved, so the pose you hold becomes the default
        if (g_macheteCalAt > 0) {   // countdown: a tick on the right controller each second
            static int lastTick = -1; double left = g_macheteCalAt - NowMs(); int tick = (int)ceil(left / 1000.0);
            if (left > 0 && tick != lastTick) { lastTick = tick; xr::Haptic(1, 0.3f, 0.05f); }
        }
        if (g_macheteCalAt > 0 && NowMs() >= g_macheteCalAt) {
            g_macheteCalAt = 0;
            if (af.machete && af.handAuthority) {
                V3 d = frame.ReferenceDirection(QRot(rh.aim.orientation, { 0, 0, -1 })), h = frame.ReferenceDirection(QRot(fv.views[0].pose.orientation, { 0, 0, -1 }));
                float pitch = asinf(fmaxf(-1.0f, fminf(1.0f, d.y / fmaxf(1e-4f, sqrtf(d.x * d.x + d.y * d.y + d.z * d.z))))) * 57.29578f;
                float yaw = atan2f(h.z * d.x - h.x * d.z, h.x * d.x + h.z * d.z) * 57.29578f;   // + = turned left (inward for the right hand)
                float a0, y0, r0; arms::GetMachete(a0, y0, r0);
                float a1 = a0 + pitch, y1 = y0 + yaw;
                arms::SetMachete(a1, y1, r0);
                char path[MAX_PATH], v[32]; snprintf(path, MAX_PATH, "%sfc2vr.ini", g_dir);
                snprintf(v, sizeof v, "%.0f", a1); WritePrivateProfileStringA("VR", "MacheteAngle", v, path);
                snprintf(v, sizeof v, "%.0f", y1); WritePrivateProfileStringA("VR", "MacheteYaw", v, path);
                LOG("machete pose set: controller tilt %.1f up, %.1f inward -> MacheteAngle %.0f (was %.0f), MacheteYaw %.0f (was %.0f), saved", pitch, yaw, a1, a0, y1, y0);
                xr::Haptic(1, 0.7f, 0.15f);
            } else LOG("machete pose: ignored (machete not in the right hand)");
        }
        // two-handed grip: left grip pressed with the left hand near the weapon's foregrip (or the pistol grip)
        {
            static bool gripDown = false, grabbing = false;
            static void* gripWeapon = nullptr; static xr::InputStamp gripSource;
            static fc2vr::presentation::SupportGripIntent gripIntent;
            static V3 supportSpan{};
            bool g = lh.squeeze > (gripDown ? 0.35f : 0.6f);
            if (gripWeapon != af.weapon || gripSource.generation != af.source.generation
                || (gripSource.handGeneration[0] != af.source.handGeneration[0] && !(grabbing && af.leftSynth))
                || (gripSource.handGeneration[1] != af.source.handGeneration[1] && !(grabbing && af.handSynth))) {
                if (grabbing) LOG("arms: two-handed grip ended (%s)", gripWeapon != af.weapon ? "weapon changed" : gripSource.generation != af.source.generation ? "input reset" : gripSource.handGeneration[1] != af.source.handGeneration[1] ? "right controller lost tracking" : "left controller lost tracking");
                grabbing = false; gripDown = g; gripWeapon = af.weapon; gripSource = af.source;
                gripIntent.Clear();
            }
            if (grabbing && af.leftSynth) gripSource.handGeneration[0] = af.source.handGeneration[0];   // v234: a held hand keeps the grip
            if (grabbing && af.handSynth) gripSource.handGeneration[1] = af.source.handGeneration[1];
            const bool rOk = af.handAuthority || af.handSynth, lOk = af.leftAuthority || af.leftSynth;
            const bool gripBlocked=driverSidearm || !af.weapon || controls::PhysicalThrowClaimed(0)
                || arms::ManualAmmoHandBusy(true) || controls::AmmoPouchAdjusting()
                || (controls::MortarControls() && arms::MortarPhysicalMode())
                || !controls::HandPresentationControls() || controls::CinematicControls();
            const bool gripPaused=grabbing && !gripBlocked && xr::InputPublicationPaused();
            if (gripPaused) g=true;
            if (grabbing && !gripPaused && (!rOk || !lOk)) LOG("arms: two-handed grip ended (%s controller not tracked)", !rOk ? "right" : "left");
            if ((!gripPaused && (!rOk || !lOk)) || gripBlocked) grabbing=false;
            const auto now=GetTickCount64();
            if (!g || gripBlocked || !af.handAuthority || !af.leftAuthority)
                gripIntent.Clear();
            else if (!gripDown)
                gripIntent.Press(now);
            if (!grabbing && gripIntent.Pending(now)) {
                float fg[3];bool oneH=true;
                if(arms::SpecialPumpGripReach(af)) {
                    grabbing=true;gripIntent.Clear(); // The reload gesture supplies the pickup haptic.
                } else if(arms::ManualReloadClaimsLeftGrip(af)) {
                    gripIntent.Clear();
                } else if(arms::Foregrip(af.weapon,fg,oneH,&af)) {
                    const V3 offset{af.lgripO[0]-fg[0],af.lgripO[1]-fg[1],af.lgripO[2]-fg[2]};
                    if(fc2vr::presentation::SupportGripReach(offset,g_cfg.grabDistance,s,oneH)) {
                        grabbing=true;gripIntent.Clear();
                        xr::Haptic(0,.5f,.05f);
                        LOG("arms: two-handed grip (%s, %.2f m, hand span %.2f)",
                            oneH?"sidearm":"rifle",sqrtf(Dot(offset,offset))/s,arms::LastHandSpan());
                    }
                }
                if(grabbing) {
                    const V3 separation=V3{af.lgripO[0],af.lgripO[1],af.lgripO[2]}
                        -V3{af.gripO[0],af.gripO[1],af.gripO[2]};
                    supportSpan={Dot(separation,{af.aimR[0],af.aimR[1],af.aimR[2]}),
                        Dot(separation,{af.aimU[0],af.aimU[1],af.aimU[2]}),
                        Dot(separation,{af.aimB[0],af.aimB[1],af.aimB[2]})};
                }
            }
            if (!g && grabbing) LOG("arms: two-handed grip released (grip button)");
            if (!g) grabbing = false;
            gripDown = g;
            af.twoHand = grabbing;
            af.supportSpan=supportSpan;
            af.supportSpanValid=grabbing;
            controls::SetLeftGripClaimed(grabbing || arms::ManualAmmoHandBusy() || arms::ManualPistolLeftBusy()
                || controls::AmmoPouchAdjusting() || arms::PhysicalUnjamActive(),grabbing?af.weapon:nullptr);
            g_twoHandGrip = grabbing;
        }
        // Scripted sequences keep their native arm animation in stereo too.
        // Panel anchoring must not decide who owns the character's pose.
        // Safehouse sleep keeps the ordinary action map during the camera cut.
        // Invalidate both the worker solve and the late stereo hand correction.
        const bool nativeSleep=SafehouseNativeArms(frame);
        if (nativeSleep) {
            af.mapRightHeld=af.mapLeftHeld=false;
            af.bodyYaw.onFoot=false;
            af.handAuthority=af.leftAuthority=af.headAuthority=false;
        }
        if (nativeSleep || controls::CinematicControls()) {
            af.handValid=af.leftValid=af.headValid=false; af.twoHand=false;
            controls::SetLeftGripClaimed(false); g_twoHandGrip=false;
        }
        if(af.headValid && af.handValid && !af.twoHand) {
            const V3 distance{af.gripO[0]-af.headO[0],af.gripO[1]-af.headO[1],af.gripO[2]-af.headO[2]};
            af.scopeReleased=g_scopeRelease.PresentFor(af.weapon,std::sqrt(Dot(distance,distance))/s);
        }
        if (g_handFitActive) {
            af.handAuthority=af.leftAuthority=false; // visual IK still has both hand poses
            af.bodyYaw.onFoot=false;
            DrawHandFitCard();
        }
        arms::SubmitFrame(af);
    }

}

// Drain once before either eye, or on menu-only frames. No half-frame changes.
static void ApplyNotebookRenderSettings() {
    using notebook::Id;
    AcquireSRWLockExclusive(&g_notebookLock);
    const auto value=g_notebookValues;const notebook::Mask changed=g_notebookRenderChanged;
    g_notebookRenderChanged=0;
    ReleaseSRWLockExclusive(&g_notebookLock);
    if (g_handFitActive && (controls::MenuControls() || controls::LoadingControls())) EndHandFit("native menu");
    if (controls::LoadingControls() && !controls::MenuControls() && g_handFitDeadline.exchange(0))
        arms::SetFitHolster(false);
    if(!changed) return;
    auto has=[&](Id id){return (changed&notebook::Bit(id))!=0;};
    auto native=[&](Id id){return notebook::NativeValue(id,value[id]);};
    if (has(Id::NoColorFilter) || has(Id::NoRimLight))
        arms::ApplyNotebookLighting(value[Id::NoColorFilter] != 0, value[Id::NoRimLight] != 0);
    if(has(Id::DriverSidearm)) controls::SetDriverSidearmEnabled(value[Id::DriverSidearm]!=0);
    if(has(Id::ScopeNeedsGrip)) g_cfg.scopeNeedsGrip=value[Id::ScopeNeedsGrip];
    if(has(Id::PhysicalScopes)) optic_trials::SetPhysicalScopes(value[Id::PhysicalScopes]!=0);
    if(has(Id::WeaponHand)) xr::SetLeftHanded(value[Id::WeaponHand]!=0);
    if(has(Id::HandSmoothing)) g_handSmoothingPercent=value[Id::HandSmoothing];
    if(has(Id::SniperVirtualGunstock)) arms::SetSniperGunstockEnabled(value[Id::SniperVirtualGunstock]!=0);
    if(has(Id::ManualCrossbowReload)) crossbow_reload::SetEnabled(value[Id::ManualCrossbowReload]!=0);
    if(has(Id::OutpostCooldown)) outposts::SetEnabled(value[Id::OutpostCooldown]!=0);
    if(has(Id::GpsAlerts)) arms::SetGpsPursuitEnabled(value[Id::GpsAlerts]!=0);
    if(has(Id::NitroSoundVolume)) controls::SetNitroSoundVolume(value[Id::NitroSoundVolume]);
    const bool nitroChanged=bool(changed&(notebook::PageMask(notebook::Page::Nitro)&~notebook::Bit(Id::NitroSoundVolume)));
    if(nitroChanged) ApplyNitroSettings(value);
    if(has(Id::VehicleSpeedBoost) || has(Id::VehicleDamageReduction) || nitroChanged)
        ApplyPlayerVehicleSettings(value);
    if(has(Id::DesktopMirror)) g_cfg.desktopMirror=value[Id::DesktopMirror];
    if(has(Id::CullMode)) {g_cfg.cullMode=g_cullMode=value[Id::CullMode];g_reflWide=false;}
    if(has(Id::QuestAlignment)) {
        g_handAlignment.automatic=value[Id::QuestAlignment]!=0;
        xr::SetForceQuestTouch(value[Id::QuestAlignment]==2);
        xr::InvalidateForRecenter(); // invalidate cached poses, without changing calibration or recenter position
    }
    if(has(Id::RoomScale)) {
        g_rsOn=value[Id::RoomScale]!=0;
        // Cancel requests, not committed movement. The renderer still drains
        // the movement ledger/delay queue after disabling, preserving the view.
        arms::SetRoomScaleOffset(nullptr,{},g_rsApplied,g_rsEpoch,false);
    }
    if(has(Id::MalariaAttacks)) s_noMalaria.store(value[Id::MalariaAttacks]==0);
    if(has(Id::UnlimitedPills)) s_pillsUnlimited.store(value[Id::UnlimitedPills]!=0);
    if(has(Id::ProtectBuggy)) s_protBuggy.store(value[Id::ProtectBuggy]!=0);
    if(has(Id::ProtectGlider)) s_protGlider.store(value[Id::ProtectGlider]!=0);
    if(has(Id::ProtectATV)) s_protAtv.store(value[Id::ProtectATV]!=0);
    if(has(Id::Height)) g_cfg.heightOffset=native(Id::Height);
    if(has(Id::RadioDisplay))g_cfg.radioDisplay=value[Id::RadioDisplay]!=0;
    if(has(Id::RadioControls))radio::SetControlsEnabled(value[Id::RadioControls]!=0);
    if(has(Id::RadioAfterExit))radio::SetAfterExit(value[Id::RadioAfterExit]!=0);
    if(has(Id::Cinematic)) g_cfg.cinematicPanels=value[Id::Cinematic];
    if(has(Id::HideBody)) fc2vr::prone::hideBody=value[Id::HideBody]!=0;
    if(has(Id::GoingProne)) {
        fc2vr::prone::enabled=value[Id::GoingProne]!=0;
        if(!fc2vr::prone::enabled) fc2vr::prone::Observe(0);
    }
    if(has(Id::SteadyCamera)) g_cfg.steadyCam=value[Id::SteadyCamera];
    if(has(Id::HudScale)) g_cfg.hudScale=native(Id::HudScale);
    if(has(Id::MenuDistance)) g_cfg.menuDistance=native(Id::MenuDistance);
    if(has(Id::MenuWidth)) g_cfg.menuWidth=native(Id::MenuWidth);
    if(has(Id::HidePrompts)) g_cfg.hidePrompts=value[Id::HidePrompts];
    if(has(Id::RemoveRescueFilter)) {
        rescue_filter::SetEnabled(value[Id::RemoveRescueFilter]!=0);
        LOG("Buddy rescue filter removal %s",value[Id::RemoveRescueFilter]?"on":"off");
    }
    if(has(Id::CleanHud)) {
        g_cleanHud=value[Id::CleanHud]!=0;
        afw::Invalidate();
        LOG("HUD: clean capture %s",g_cleanHud.load()?"on":"off");
    }
    if(has(Id::HideStatusHud)) g_cfg.hideStatusHud=value[Id::HideStatusHud];
    if(has(Id::TutorialCards)) g_cfg.vrTutorials=value[Id::TutorialCards];
    if(has(Id::HideHurt)) g_cfg.hideHurt=value[Id::HideHurt];
    if(has(Id::AmmoPanel)) g_cfg.ammoPanel=value[Id::AmmoPanel];
    if(has(Id::GrenadePanel)) g_cfg.grenPanel=value[Id::GrenadePanel];
    if(has(Id::MapClock)) g_cfg.mapClock=value[Id::MapClock];
    if(has(Id::Clock24)) g_cfg.mapClock24=value[Id::Clock24];
    if(has(Id::MapHealth)) g_cfg.mapHealth=value[Id::MapHealth];
    if(has(Id::ReticleDot)) g_cfg.reticleDot=value[Id::ReticleDot];
    if(has(Id::ShadowExpanded)) g_cfg.shadowExpanded=value[Id::ShadowExpanded];
    if(has(Id::ShadowReach)) g_cfg.shadowRadial=native(Id::ShadowReach);
    if(has(Id::ShareShadows)) g_cfg.shareShadows=value[Id::ShareShadows];
    if(has(Id::ShadowExpanded)) g_shadowFarOn=g_cfg.shadowExpanded!=0;
    if(has(Id::ShadowExpanded)||has(Id::ShadowReach)||has(Id::ShareShadows)) {
        g_shLeftDone=false;g_shLeftN=0;g_shAtlas=nullptr;g_shSkipCull=false;
    }
    if(has(Id::MenuDistance)||has(Id::MenuWidth)) xr::ResetPanelAnchor();
    if(has(Id::ScopeCrosshair)) xr::SetScopeCrosshair(value[Id::ScopeCrosshair]);
    LOG("notebook: render settings applied mask=%016llx:%016llx",static_cast<unsigned long long>(changed.high),static_cast<unsigned long long>(changed.low));
}
static fc2vr::freecam_entry::Pending g_freecamEntry;
static uint64_t g_freecamSpace=0;
static xr::InputStamp g_freecamSource{};
static V3 g_freecamEntryHead{};
static bool g_freecamCameraCut=false;

static void StopFreecam(const char* reason,const XrPosef* head=nullptr) {
    const bool flying=freecam::Active();
    if(!flying && !freecam::Pending() && !g_freecamEntry.Active()) return;
    g_freecamEntry.Cancel();
    freecam::SetInputCaptured(true);
    freecam::desktop::RequireRelease();
    freecam_safety::Leave();
    freecam::Leave();
    freecam::FinishToggle();
    if(flying) {
        arms::SubmitFrame({});
        g_scopeOn=false;
        g_scopeRelease.Reset();
        arms::ClearScopeRay();
        // Flight changes the eye camera only. Discard physical walking done
        // during the shot while retaining the player's calibrated yaw/height.
        if(head && g_ref.valid) {
            g_ref.pos.x+=head->position.x-g_freecamEntryHead.x;
            g_ref.pos.z+=head->position.z-g_freecamEntryHead.z;
        } else {
            g_ref.valid=false;
            g_viewRef={};
        }
        g_rsEpoch=arms::ResetRoomScale();
        g_rsApplied={};
        for(auto& delta:g_rsPending) delta={};
        g_rsPendingCount=0;
        g_freecamCameraCut=true;
        afw::Invalidate();
    }
    LOG("freecam: returned to gameplay (%s)",reason);
}

static bool FreecamSceneAllowed() {
    return controls::FreecamControls() && !controls::MenuControls() && !controls::LoadingControls()
        && !controls::VehicleMode() && !controls::MountedWeapon() && !g_riding
        && !controls::MapOpen() && !controls::PhoneOut() && !controls::MonocularOut()
        && !arms::LoadingTransition() && !g_liveAlignment && !g_handFitActive
        && !g_handFitDeadline.load() && g_fitWorld.load()==FitWorld::Idle
        && !notebook::MenuVisibleForCapture() && !notebook::MissionPromptOwnsInput();
}

static bool FreecamTrackingCurrent() {
    const auto stamp=xr::CurrentInputStamp();
    if((freecam::Active() || g_freecamEntry.Active())
       && (!fc2vr::authority::SameContext(g_freecamSource,stamp)
           || g_freecamSource.handGeneration[0]!=stamp.handGeneration[0]
           || g_freecamSource.handGeneration[1]!=stamp.handGeneration[1]
           || g_freecamSource.publicationGaps!=stamp.publicationGaps)) return false;
    return xr::InputCurrent(stamp,0) && xr::InputCurrent(stamp,1);
}

static void UpdateFreecamRequest(bool playable,const XrPosef* head,uint64_t space) {
    if(!freecam::FlightOwnsInput()) return;
    if(!playable || !FreecamSceneAllowed() || !FreecamTrackingCurrent() || !freecam::desktop::Ready()) {
        StopFreecam("scene or input changed",head);
        return;
    }
    const auto pawn=arms::FreecamPawnIdentity();
    if(freecam::Active() && (space!=g_freecamSpace || !freecam_safety::Maintain(pawn))) {
        StopFreecam("player or tracking space changed",space==g_freecamSpace?head:nullptr);
        return;
    }
    if(freecam::TakeToggleRequest()) {
        if(freecam::Active() || g_freecamEntry.Active()) StopFreecam("stick clicks",head);
        else {
            g_freecamSource=xr::CurrentInputStamp();
            g_freecamEntry.Begin(GetTickCount64(),pawn,space);
        }
    }
}

static void FinishFreecamEntry(const PoseFrame& frame,const XrPosef& head,uint64_t space,bool stereo) {
    if(!g_freecamEntry.Active()) return;
    const auto pawn=arms::FreecamPawnIdentity();
    const auto status=arms::ReadFreecamReadiness(pawn);
    const auto now=GetTickCount64();
    const bool playable=stereo && FreecamSceneAllowed() && FreecamTrackingCurrent() && freecam::desktop::Ready();
    const auto decision=g_freecamEntry.Step(now,playable,status,pawn,space);
    if(decision==fc2vr::freecam_entry::Decision::Wait) return;
    if(decision==fc2vr::freecam_entry::Decision::Enter && freecam_safety::Enter(pawn)) {
        freecam::desktop::RequireRelease();
        freecam::Enter(frame,ToV3(head.position),now);
        if(freecam::Active()) {
            g_freecamSpace=space;
            g_freecamEntryHead=ToV3(head.position);
            g_freecamCameraCut=true;
            afw::Invalidate();
            LOG("freecam: detached");
        } else freecam_safety::Leave();
    }
    if(!freecam::Active()) {
        ShowToast("Freecam needs idle on-foot controls");
        LOG("freecam: entry declined, blockers=%08x",unsigned(status.blockers));
    }
    freecam::FinishToggle();
}

#include "physical_scope_scene.inl"
static void __fastcall Hook_RenderViewport(void* self, void* edx, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4,
        uint32_t a5, uint32_t a6, uint32_t a7, uint32_t a8, uint32_t a9, uint32_t a10, uint32_t a11, uint32_t a12, uint32_t a13) {
    static bool inside = false;
    void* ra = __builtin_return_address(0);
    if (g_capState == 2) { char r[96]; ModOff((uintptr_t)ra, r, sizeof r); LogWrite("capture: RenderViewport ra=%s inside=%d vp=%08x size=%08x a10(rt)=%08x a11(depth)=%08x a12=%u a13=%u", r, inside, a4 - 4, a5, a10, a11, a12, a13); }
    if (g_cfg.enable == 2) FlatDiagEnsureDevice();
    // While loading or saving the game renders two main viewports per frame (two cameras, FOV 90 and 75). Only the
    // first one of each presented frame drives the headset; a second XR frame per game frame made the view flash
    // between the two scenes.
    if (!inside && g_vpThisPresent && ra == (void*)A(eng::RenderViewportRA) && a10 == 0) {
        static int n = 0; if (n++ < 5) LOG("extra main viewport in one frame: rendered flat only");
        o_RenderViewport(self, edx, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13);
        return;
    }
    if (!inside && ra == (void*)A(eng::RenderViewportRA) && a10 == 0) g_vpThisPresent = true;
    if (inside || ra != (void*)A(eng::RenderViewportRA) || g_cfg.enable != 1 || a10 != 0 || !EnsureXr()) {
        if(!inside && ra==(void*)A(eng::RenderViewportRA) && a10==0) {
            if(freecam::FlightOwnsInput()) StopFreecam("VR unavailable");
            optic_trials::observeLens.store(false,std::memory_order_relaxed);
            arms::EnablePhysicalScopes(false);
            if(optic_trials::Stabilization())arms::ClearPhysicalScopeStabilization();
            if(outposts::Enabled()) outposts::PublishPlayContext(false,GetTickCount64(),0,0);
        }
        o_RenderViewport(self, edx, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13);
        return;
    }
    inside = true;
    // Save reloads keep the pause action map and use a different picture than
    // startup. Observe the actual loading object, then render its native flat
    // viewport once. Its completed UI is only available at Present; stereo,
    // late hands and the desktop eye copy must not replace that image first.
    const bool nativeLoading=NativeLoadingOwner()!=0;
    const bool loadingReference=nativeLoading || g_loadingPresentation.FilterScene(controls::LoadingControls());
    ObserveLoadingReference(loadingReference);
    if(loadingReference && outposts::Enabled()) outposts::PublishPlayContext(false,GetTickCount64(),0,0);
    if(nativeLoading) {
        optic_trials::observeLens.store(false,std::memory_order_relaxed);
        arms::EnablePhysicalScopes(false);
        if(optic_trials::Stabilization())arms::ClearPhysicalScopeStabilization();
        if(freecam::FlightOwnsInput()) StopFreecam("loading");
        xr::PollEvents();xr::FrameViews fv{};
        const bool begun=xr::BeginFrame(fv);
        o_RenderViewport(self,edx,a1,a2,a3,a4,a5,a6,a7,a8,a9,a10,a11,a12,a13);
        if(begun) { g_screenFrame=true;g_screenNativeLoading=true;g_screenFv=fv; }
        g_eyesThisFrame=begun;g_vpEyes=false;
        inside=false;return;
    }
    ApplyNotebookRenderSettings();
    perf::SetPhase(perf::P_WAIT);
    Trace("VP>");
    double tStart = NowMs();
    g_tHookStart = tStart;
    if (g_lastFrameStart > 0) g_prof.frame += tStart - g_lastFrameStart;
    {   // adaptive detail: main-thread work of the last frame = its period minus the time spent waiting for the runtime
        static double lastWait = 0, ema = 0; static double lastLog = 0;
        if (g_lastFrameStart > 0) {
            double period = tStart - g_lastFrameStart, work = period - lastWait;
            if (period < 100.0) {
                ema = ema > 0 ? ema * 0.9 + work * 0.1 : work;
                float t = g_detailT, tgt = g_cfg.adaptiveTarget;
                if (!g_cfg.adaptiveDetail || g_cullMode == 0 || g_cullMode == 2) t = 0;
                else if (ema > tgt) t += 0.01f + 0.02f * (float)fmin(1.0, (ema - tgt) / 2.0);   // over budget: shed detail quickly
                else if (ema < tgt - 1.5) t -= 0.004f;                                           // headroom: bring it back slowly
                t = fmaxf(0.0f, fminf(g_cfg.adaptiveMax, t));
                if ((t > 0) != (g_detailT > 0) || (t > 0 && tStart - lastLog > 5000.0)) { lastLog = tStart; LOG("adaptive detail: %.2f (work %.2f ms, target %.1f)", t, ema, tgt); }
                g_detailT = t;
            }
        }
        g_detailLastWaitPtr = &lastWait;
    }
    g_lastFrameStart = tStart;
    xr::PollEvents();
    xr::FrameViews fv;
    hang::Mark("xrWaitFrame/BeginFrame");
    bool begun = xr::BeginFrame(fv);
#if defined(FC2VR_BODY_YAW_TESTING)
    body_yaw_fixture::Update(fv,begun);
    cbcap::FixtureCapture();
    if(body_yaw_fixture::current.configured){
        static uint64_t reset=~0ull;
        if(reset!=body_yaw_fixture::current.reset){reset=body_yaw_fixture::current.reset;g_ref.valid=false;}
    }
#endif
    hang::Mark("VP: after BeginFrame");
    double tBegun = NowMs(); g_prof.wait += tBegun - tStart; if (g_detailLastWaitPtr) *g_detailLastWaitPtr = tBegun - tStart;
    perf::SetPhase(perf::P_HOOKMISC);
    perf::GpuMark(perf::G_HOOK);
    bool eyes = false; g_reflWide = false;
    physical_scope_draw::InvalidateScene();
    g_physicalScopeStored=false;
    static bool previousOpticalSetting=false;
    if(g_opticalDeviceReset.exchange(false) || (previousOpticalSetting && !optic_trials::PhysicalScopes())) {
        physical_scope_draw::Release();
        g_physicalScopeFault=false;g_opticalFailures=0;
    }
    previousOpticalSetting=optic_trials::PhysicalScopes();
    const auto* physicalProfile=g_cfg.scopeMode && optic_trials::PhysicalScopes() && !afw::Wanted()
        && !g_physicalScopeFault && g_eyeTex && g_dev10 && arms::PhysicalScopesReady()
        ? fc2vr::physical_scope::Find(arms::PhysicalScopeWeaponKey(arms::CurrentWeapon())) : nullptr;
    if(physicalProfile && !physical_scope_draw::Init(g_dev10)) {
        g_physicalScopeFault=true;physicalProfile=nullptr;
        LOG("physical scopes: optical renderer unavailable, using regular sights");
    }
    optic_trials::observeLens.store(physicalProfile!=nullptr,std::memory_order_relaxed);
    if (begun) {
        static uint64_t lastSpaceGeneration = 0;
        if (lastSpaceGeneration != fv.spaceGeneration) {
            if(freecam::FlightOwnsInput()) StopFreecam("tracking space changed");
            lastSpaceGeneration = fv.spaceGeneration; g_ref.valid = false; g_viewRef={}; g_scopeOn = false; g_scopeRelease.Reset();
            LOG("tracking: LOCAL generation %llu; auto-recenter before using new space", (unsigned long long)fv.spaceGeneration);
        }
    }
    if(g_ref.valid && fc2vr::tracking::RoomScaleReferenceChanged(g_rsEpoch,arms::CurrentRoomScaleEpoch())) {
        // A loading pulse or pawn replacement can reach the game owner after
        // DoRecenter. Adopt its newer ledger only with fresh scene/tracking data.
        g_ref.valid=false;g_viewRef={};arms::SubmitFrame({});
        controls::SetBodyForward(0,-1,false,false);
    }
    const bool trackedHeadReady=begun && fv.HasTrackedHead();
    const XrPosef playerHead=fv.HeadPose();
    if (trackedHeadReady) {
        const XrPosef& head=playerHead;
        const double referenceNow=NowMs();
        const auto referenceBody=arms::ReadBodyPoses();
        const auto* referenceCamera=(uint8_t*)(uintptr_t)(a4-4)+vp::RenderCam;
        const bool referenceReady=g_loadingReference.Ready(loadingReference,trackedHeadReady,
            !controls::MenuControls()&&!controls::LoadingControls(),referenceBody.latest,
            GetV3((uint8_t*)referenceCamera,cam::Pos),referenceNow);
        if ((!g_ref.valid || g_loadingReference.Pending()) && referenceReady) {
            DoRecenter(head);g_refYTime=referenceNow;
            if(g_loadingReference.Pending())LOG("tracking-162: new loaded scene rebased from tracked head %.3f %.3f %.3f",head.position.x,head.position.y,head.position.z);
            g_loadingReference.Rebased();arms::SetLoadingTransition(false);
        }
        static fc2vr::SeatCenter seatCenter;
        const bool onFoot=controls::NormalControls() && !controls::VehicleMode() && !controls::MountedWeapon()
            && !controls::CinematicControls() && !controls::MenuControls();
        const bool canCenter=!loadingReference && !g_loadingReference.Pending() && !arms::LoadingTransition()
            && !controls::MenuControls() && !controls::CinematicControls() && !freecam::Active()
            && (controls::RadioSeat() || controls::MountedWeapon());
        const auto seatKey=controls::OccupiedSeatKey();
        if(seatCenter.Update(seatKey,referenceNow,canCenter,onFoot || controls::LoadingControls())){
            DoRecenter(head);g_refYTime=referenceNow;
            LOG("seat: automatic recenter slot=%u",unsigned(seatKey&255));
        }
        if(!freecam::Active()) Hotkeys(&head);
        if (controls::TakeShadowTestToggle() && controls::NormalControls() && !controls::MenuControls()) {
            if (dlssfc2::SnapshotEnabled()) dlssfc2::ArmSnapshot();
            else ToggleShadowCoverage("left Y hold");
        }
        {   // v222: recenter from the controllers - "Recentering 3, 2, 1" in front of the player, then the recenter
            static double rcAt = 0; static int rcShown = 0;
            const bool ordinary=controls::TakeRecenterRequest();
            if(controls::TakeBodyResetRequest() && !loadingReference && !g_loadingReference.Pending() &&
               !controls::MenuControls() && !controls::LoadingControls() && !controls::CinematicControls() &&
               !freecam::Active() && !arms::LoadingTransition()) {
                rcAt=0;
                DoRecenter(head);
                g_refYTime=referenceNow;
                g_bodyView={};g_riding=false;
                arms::ResetBodyPose();
                g_scopeOn=false;g_scopeRelease.Reset();arms::ClearScopeRay();
                ShowToast("Body recentered");
                LOG("comfort: full body reset, tracking and seat history cleared");
            } else if (ordinary && rcAt == 0) { rcAt = NowMs(); rcShown = 0; }
            if (rcAt > 0) {
                int left = 3 - (int)((NowMs() - rcAt) / 1000.0);
                if (left > 0) { if (left != rcShown) { rcShown = left; char t[48]; snprintf(t, sizeof t, "Recentering   %d", left); ShowToast(t); } }
                else { DoRecenter(head); g_refYTime = NowMs(); rcAt = 0; g_toastUntil = 0; }
            }
        }
        if(!freecam::Active()&&!loadingReference&&!g_loadingReference.Pending())UpdateHeightRef(head.position.y, NowMs());
        float corrected=0,transferred=0;uint64_t reference=0;
        bool anatomical=false;
        arms::BodyYawBasis(0,false,corrected,transferred,reference,&anatomical);
        anatomical=anatomical && controls::LocomotionControls() && !controls::VehicleMode() && !controls::MountedWeapon() && !g_riding;
        controls::SetBodyForward(g_ref.fwdH.x,g_ref.fwdH.z,
            g_ref.valid&&!loadingReference&&!g_loadingReference.Pending(),anatomical);
        if ((g_frame % 900) == 0) LOG("head: y=%.3f refY=%.3f -> view offset %+.3f m", head.position.y, g_ref.pos.y, head.position.y - g_ref.pos.y + g_cfg.heightOffset);
    }
    D3D10_TEXTURE2D_DESC bbd{};
    ID3D10Texture2D* bb = begun ? AcquireBackbuffer(&bbd) : nullptr;
    bool sizeOk = g_eyeTex ? (bb != nullptr) : (bb && bbd.Width == g_xrW && bbd.Height == g_xrH);
    if (bb && !sizeOk) { static UINT warned = 0; if (warned++ % 900 == 0) LOG("backbuffer %ux%u != XR %ux%u: eye copies skipped", bbd.Width, bbd.Height, g_xrW, g_xrH); }
    if (bb) { bb->Release(); }  // the texture object stays valid for this frame; no reference is held past it
    // Scripted camera zooms are not weapon scopes. In particular, an entry/exit
    // animation must not open a scope panel or teach the held gun a false scope.
    // Zoom detection from the game camera's horizontal FOV (radians).
    bool trackedWeaponScope=false;
    if(freecam::FlightOwnsInput()) { g_scopeOn=false; g_scopeRelease.Reset(); arms::ClearScopeRay(); }
    if (!freecam::FlightOwnsInput() && begun && fv.valid && fv.positionValid && g_cfg.scopeMode && sizeOk && !controls::CinematicControls() && !controls::LoadingControls()) {
        float fov = F<float>((uint8_t*)(uintptr_t)(a4 - 4) + vp::RenderCam, cam::Fov);
        if (fov > 0.05f && fov < 3.0f) {
            const bool mono = controls::MonocularOut();   // v212: the game zooms all the time the monocular is out
            // v218: right after the monocular (the game still zoomed, its message box after a tag, the map back up):
            // no gun scope view
            static double monoLast = -1e9; if (mono || arms::MonoEquipped()) monoLast = NowMs();
            const bool afterMono = !mono && (arms::MonoEquipped() || controls::MapControls() || (NowMs() - monoLast < 30000.0 && !controls::NormalControls()));
            void* wpn = arms::CurrentWeapon();
            trackedWeaponScope=!mono && !afterMono && g_cfg.scopeFromWeapon && controls::Active()
                && controls::HandPresentationControls() && arms::ScopedWeaponPose(wpn);
            if (!g_scopeOn && !mono && !afterMono && (!trackedWeaponScope || !controls::SightsUp())) {
                if (fov > g_fovBase) g_fovBase = fov;
                else g_fovBase += (fov - g_fovBase) * 0.0005f;
            }
            static void* previousScopeWeapon=nullptr;
            const bool was=g_scopeOn && (mono || previousScopeWeapon==wpn);
            previousScopeWeapon=wpn;
            // Weapons seen zooming past the scope ratio are remembered as scoped: next time the scope view opens as soon
            // as the weapon reaches the face (no raise animation) and closes as soon as it leaves.
            static void* scoped[64]; static int nScoped = 0;
            bool known = false; for (int i = 0; i < nScoped; ++i) if (scoped[i] == wpn) known = true;
            bool sights = controls::SightsUp() && (g_twoHandGrip || !g_cfg.scopeNeedsGrip);
            if (!mono && !afterMono && wpn && !known && fov < g_fovBase * g_cfg.scopeFovRatio && nScoped < 64) { scoped[nScoped++] = wpn; known = true; LOG("scope: weapon %p has a scope", wpn); }
            // Weapons without a scope: the game's iron-sight pose would pull the gun to the camera (it seems to lock to
            // the body), and in VR you aim down the real sights anyway. A weapon held at the face for ScopeTestMs without
            // zooming past the scope ratio is remembered as unscoped and never gets the sight button again.
            {
                static void* plain[64]; static int nPlain = 0; static void* testW = nullptr; static double testT = 0;
                bool isPlain = false; for (int i = 0; i < nPlain; ++i) if (plain[i] == wpn) isPlain = true;
                double tn = NowMs();
                if (controls::SightsUp() && wpn && !known && !isPlain) {
                    if (testW != wpn) { testW = wpn; testT = tn; }
                    else if (tn - testT > g_cfg.scopeTestMs && nPlain < 64) { plain[nPlain++] = wpn; isPlain = true; LOG("scope: weapon %p has no scope (iron sights off for it)", wpn); }
                } else testW = nullptr;
                controls::SetSightsAllowed(trackedWeaponScope || !(g_cfg.ironSights == 0 && isPlain));
            }
            const bool wasReleased=g_scopeRelease.Released();
            const bool aimIntent=sights && (!g_cfg.scopeNeedsGrip || xr::Hand(0).squeeze>.35f);
            const float ratio=fov/g_fovBase;
            g_scopeRelease.Update(trackedWeaponScope?wpn:nullptr,fv.spaceGeneration,GetTickCount64(),
                was,aimIntent,ratio);
            if(!wasReleased && g_scopeRelease.Released()) LOG("scope: tracked exit during zoom (weapon %p)",wpn);
            if (mono) g_scopeOn = controls::MonocularAtFace() && arms::MonoEquipped();   // the monocular: scope view only at the eye
            else if (afterMono) g_scopeOn = false;
            else if (trackedWeaponScope) g_scopeOn=fc2vr::presentation::ShowTrackedScope(was,aimIntent,ratio,g_cfg.scopeFovRatio,g_scopeRelease);
            else if (g_cfg.scopeInstant && controls::Active() && known) g_scopeOn = sights;
            else if (!g_scopeOn && g_fovBase > 0 && fov < g_fovBase * g_cfg.scopeFovRatio) g_scopeOn = true;
            else if (g_scopeOn && fov > g_fovBase * (g_cfg.scopeFovRatio + 0.05f)) g_scopeOn = false;
            static float lastLogged = 0;
            if (fabsf(fov - lastLogged) > 0.02f) { lastLogged = fov; LOG("camera fov %.1f deg (normal %.1f, ratio %.2f)%s", fov * 57.2958f, g_fovBase * 57.2958f, fov / g_fovBase, g_scopeOn ? " [scope view]" : ""); }
            if (g_scopeOn && !was) {
                // Place the screen ahead of where the head looks now (yaw and pitch), fixed in the room.
                const XrPosef& h0 = fv.views[0].pose;
                V3 mid = (ToV3(fv.views[0].pose.position) + ToV3(fv.views[1].pose.position)) * 0.5f;
                V3 fwd = QRot(h0.orientation, { 0, 0, -1 });
                V3 zq = fwd * -1.0f, xq = Norm(Cross(V3{ 0, 1, 0 }, zq)), yq = Cross(zq, xq);
                g_scopePose.orientation = QuatFromBasis(xq, yq, zq);
                V3 p = mid + fwd * g_cfg.scopeDistance;
                g_scopePose.position = { p.x, p.y, p.z };
            }
        } else g_scopeRelease.Reset();
    } else {
        g_scopeRelease.Reset();
        if (!g_cfg.scopeMode || controls::CinematicControls() || controls::LoadingControls()) g_scopeOn = false;
    }
    if (begun && fv.valid && fv.positionValid && g_scopeOn && g_cfg.scopeFollowHead) {
        const XrPosef& h0 = fv.views[0].pose;
        V3 mid = (ToV3(fv.views[0].pose.position) + ToV3(fv.views[1].pose.position)) * 0.5f;
        V3 fwd = QRot(h0.orientation, { 0, 0, -1 });
        V3 zq = fwd * -1.0f, xq = Norm(Cross(V3{ 0, 1, 0 }, zq)), yq = Cross(zq, xq);
        g_scopePose.orientation = QuatFromBasis(xq, yq, zq);
        V3 p = mid + fwd * g_cfg.scopeDistance; g_scopePose.position = { p.x, p.y, p.z };
    }
    UpdateFreecamRequest(trackedHeadReady && g_ref.valid && !loadingReference && !g_loadingReference.Pending()
        && sizeOk && g_stereoOn,trackedHeadReady?&playerHead:nullptr,fv.spaceGeneration);
    // Snapshot the unposed native camera and recenter state BEFORE publishing arms
    // or posing scope/cull/eye cameras. Stateful smoothing advances once per frame.
    const bool poseReady = trackedHeadReady && g_ref.valid
        && !loadingReference && !g_loadingReference.Pending();
    if (controls::MountedWeapon()) {   // v234 test 88: the mounted gun's heading for motion aiming (the unposed game camera)
        auto* nat = (uint8_t*)(uintptr_t)(a4 - 4) + vp::RenderCam;
        const float fx = F<float>(nat, cam::World + 16), fy = F<float>(nat, cam::World + 20), fz = F<float>(nat, cam::World + 24);
        const V3 nativeForward{fx,fy,fz};
        if (std::isfinite(fx) && std::isfinite(fy) && std::isfinite(fz) && fx * fx + fy * fy > 1e-6f)
            controls::SetMountedCamera(atan2f(fy, fx), atan2f(fz, sqrtf(fx * fx + fy * fy)));
        if(poseReady && (g_cfg.reticleDot) && !controls::MenuControls()
            && !controls::LoadingControls())
            arms::SetMountedSightRay(GetV3(nat,cam::Pos),Norm(nativeForward));
    }
    {   // Read-only save-load observation, also available with an unworn HMD.
        static bool announced=false;float position[3]{},heading=0;
        if(!announced && controls::NormalControls() && controls::VehicleMode()==0 && arms::PlayerState(position,&heading)){
            auto* native=(uint8_t*)(uintptr_t)(a4-4)+vp::RenderCam;
            const float yaw=atan2f(F<float>(native,cam::World+20),F<float>(native,cam::World+16));
            if(std::isfinite(yaw) && fabsf(fc2vr::body_yaw::Wrap(yaw-heading-fc2vr::body_yaw::Pi/2))<0.05f){
                announced=true;LOG("native-save-ready: on-foot player and unposed camera aligned native=%.6f camera=%.6f position=%.3f,%.3f,%.3f",
                    heading,yaw,position[0],position[1],position[2]);
            }
        }
    }
    float scopeO[3]{}, scopeD[3]{};
    arms::RayContext scopeContext;
    static float lastScopeOrigin[3]{},lastScopeDirection[3]{};
    static arms::RayContext lastWeaponScope;
    static uint64_t lastScopeTime=0,lastScopeSpace=0;
    const bool scopeClosing=g_scopeRelease.Closing();
    const bool monoScope = poseReady && g_scopeOn && controls::MonocularAtFace();
    arms::PhysicalScopeLens observedLens{};
    const bool physicalWeapon=physicalProfile && poseReady && begun && g_stereoOn && sizeOk
        && fv.CanRenderWorld(loadingReference,controls::MenuControls(),poseReady)
        && !g_handFitActive && !g_handFitDeadline.load() && g_fitWorld.load()==FitWorld::Idle && xr::InputCurrent()
        && (controls::NormalControls() || controls::WalkingBriefing())
        && arms::GetPhysicalScopeLens(observedLens,false) && observedLens.key==physicalProfile->key
        && !controls::MenuControls() && !controls::MonocularOut() && !controls::MapOpen()
        && !controls::PhoneOut() && !controls::LoadingControls() && !controls::CinematicControls()
        && !freecam::Active() && !freecam::Pending() && !g_riding && !controls::VehicleMode();
    const bool wantWeaponScope=!physicalWeapon && poseReady && g_scopeOn && !monoScope && g_cfg.scopeFromWeapon && controls::Active();
    const uint64_t scopeNow=GetTickCount64();
    const bool liveWeaponScope=wantWeaponScope && !scopeClosing && arms::SightRay(scopeO, scopeD, &scopeContext,true);
    const bool heldWeaponScope=wantWeaponScope && !liveWeaponScope && trackedWeaponScope && lastWeaponScope.weapon
        && lastWeaponScope.weapon==arms::CurrentWeapon() && lastScopeSpace==fv.spaceGeneration
        && (scopeClosing || (scopeNow>=lastScopeTime && scopeNow-lastScopeTime<=100));
    const bool weaponScope=liveWeaponScope||heldWeaponScope;
    if(heldWeaponScope) {
        std::memcpy(scopeO,lastScopeOrigin,sizeof scopeO);std::memcpy(scopeD,lastScopeDirection,sizeof scopeD);
        scopeContext=lastWeaponScope;
    } else if(liveWeaponScope) {
        lastWeaponScope=scopeContext;lastScopeTime=scopeContext.source.receivedMs;lastScopeSpace=fv.spaceGeneration;
    } else lastWeaponScope={};
    if (monoScope) scopeContext = {xr::CurrentInputStamp(),arms::CurrentWeapon()};
    if (liveWeaponScope && g_cfg.scopeForward > 0) {   // v234 test 87: the sight line starts at the aiming eye (calibration), well behind the
        // gun - the scope camera starts past the weapon so its own model (the crossbow's limbs and bolt) can't fill the view
        float l = sqrtf(scopeD[0] * scopeD[0] + scopeD[1] * scopeD[1] + scopeD[2] * scopeD[2]);
        if (l > 1e-4f) for (int k = 0; k < 3; ++k) scopeO[k] += scopeD[k] / l * g_cfg.scopeForward;
    }
    const bool renderScope = monoScope || weaponScope;
    const bool showScopePanel=!physicalWeapon && g_scopeOn && (!trackedWeaponScope || renderScope);
    static bool scopeRayRendered=false, previousScopeMono=false;
    const bool scopeEntry=renderScope && (!scopeRayRendered || monoScope!=previousScopeMono);
    if ((!renderScope || heldWeaponScope) && scopeRayRendered) arms::ClearScopeRay();
    scopeRayRendered=renderScope;
    previousScopeMono=monoScope;
    const bool turretHandoff=controls::TurretMountViewPending() || arms::TurretExitTransition()
        || arms::VisualMountTransfer()!=fc2vr::tracking::MountTransfer::None;
    const bool renderStereo = begun && fv.CanRenderWorld(loadingReference,controls::MenuControls(),poseReady)
        && !showScopePanel && g_stereoOn && sizeOk
        && !(g_cfg.cinematicPanels && controls::CinematicControls() && !turretHandoff);
    arms::EnablePhysicalScopes(physicalWeapon && renderStereo);
    if(!g_rsOn || !poseReady || !renderStereo)
        arms::SetRoomScaleOffset(nullptr,{},g_rsApplied,g_rsEpoch,false);
    // A native flat fallback still uses its native camera: keep its hands raw too.
    g_rsTraceTaken={};g_rsTraceApplied={};
    if (poseReady) {   // Drain acknowledgements even after room-scale is disabled: the body was moved after the head - move the recenter point along
        float mv[3]; V3 m{ 0, 0, 0 };
        if (arms::TakeRoomScaleMoved(mv,g_rsEpoch)) m = { mv[0], mv[1], mv[2] };
        int dl = g_rsDelay < 0 ? 0 : g_rsDelay > 3 ? 3 : g_rsDelay;
        for (int i = g_rsPendingCount; i < dl; ++i) g_rsPending[i] = { 0, 0, 0 };
        g_rsPendingCount = dl;
        V3 apply = m;
        if (dl > 0) { apply = g_rsPending[0]; for (int i = 0; i + 1 < dl; ++i) g_rsPending[i] = g_rsPending[i + 1]; g_rsPending[dl - 1] = m; }
        g_rsTraceTaken=m;g_rsTraceApplied=apply;
        g_rsApplied=g_rsApplied+apply;
        if (apply.x != 0 || apply.z != 0) {
            float ws = g_cfg.worldScale > 0 ? g_cfg.worldScale : 1.0f;
            // The movement was converted with the basis which requested it.
            // Applying a delayed world delta through today's yaw made turning
            // change the amount/direction acknowledged in tracking space.
            g_ref.pos.x += (g_ref.rightH.x*apply.x-g_ref.fwdH.x*apply.z)/ws;
            g_ref.pos.z += (g_ref.rightH.z*apply.x-g_ref.fwdH.z*apply.z)/ws;
        }
    }
    uint8_t* renderCamera=(uint8_t*)(uintptr_t)(a4-4)+vp::RenderCam;
    PoseFrame frame = poseReady
        ? PreparePoseFrame(g_frame, renderCamera,
            renderScope || renderStereo,playerHead.position.y) : PoseFrame{};
    static fc2vr::tracking::MountedHeadTravel mountedHead;
    const bool mountLoading=controls::LoadingControls() || arms::LoadingTransition();
    if(mountLoading) mountedHead={};
    else if(poseReady && mountedHead.Update(frame.reference,ToV3(playerHead.position),g_rsEpoch,
        controls::MountedWeapon(),controls::MenuControls() || frame.mountHandoff)) {
        g_ref.pos.x=frame.reference.origin.x;
        g_ref.pos.z=frame.reference.origin.z;
    }
    if(outposts::Enabled()) {
        const bool playing=poseReady && (renderStereo || renderScope) && controls::Active() && xr::InputCurrent()
            && !controls::LoadingControls() && !controls::MenuControls() && !controls::CinematicControls()
            && !arms::LoadingTransition() && !freecam::FlightOwnsInput() && !g_liveAlignment
            && !g_handFitActive && !g_handFitDeadline.load() && g_fitWorld.load()==FitWorld::Idle
            && !notebook::MenuVisibleForCapture() && !notebook::MissionPromptOwnsInput();
        outposts::PublishPlayContext(playing,GetTickCount64(),frame.bodyOwner.skeleton,fv.spaceGeneration);
    }
    const bool fitScene=poseReady && renderStereo && !freecam::FlightOwnsInput() && controls::HandPresentationControls()
        && !controls::VehicleMode() && !controls::MountedWeapon() && !g_riding && !controls::MapOpen()
        && !controls::PhoneOut() && !controls::CinematicControls() && !controls::ItemControls()
        && !controls::WeaponTestMenuActive() && frame.bodyOwner.skeleton && frame.bodyOwner.graphics;
    if(g_fitWorld.load()==FitWorld::Loading && arms::FitRoomSpawnReady() && fitScene && !controls::MenuControls() && !arms::EquippedWeapon().owner) {
        FitWorld expected=FitWorld::Loading;
        if(g_fitWorld.compare_exchange_strong(expected,FitWorld::Ready)) {
            g_fitRoomCenter=fv.HeadPose().position;g_fitRoomSpace=fv.spaceGeneration;
            xr::CoverFitRoom(true);
            BeginHandFit(frame.bodyOwner,fv);
            LOG("controller calibration: native player ready skeleton=%p gfx=%p",frame.bodyOwner.skeleton,frame.bodyOwner.graphics);
        }
    }
    if (g_fitWorld.load()==FitWorld::Ready && fv.HasTrackedHead()) {
        const auto head=fv.HeadPose().position;
        const V3 delta=ToV3(head)-ToV3(g_fitRoomCenter);
        // Keep both eyes and an arm's reach inside the decorative room. LOCAL
        // can settle to a different origin without a space-generation event.
        if (g_fitRoomSpace!=fv.spaceGeneration || fabsf(delta.x)>1.0f || fabsf(delta.z)>1.0f
            || delta.y>.65f || delta.y<-.95f) {
            g_fitRoomCenter=head;
            g_fitRoomSpace=fv.spaceGeneration;
            g_fitCardPose=xr::HeadFacingHudPose(fv,.95f,.23f);
            LOG("controller calibration: room recentered on tracked head");
        }
    }
    if (g_handFitActive) {
        const bool back=xr::Hand(1).btn2 || xr::Hand(0).menu || (GetAsyncKeyState(VK_ESCAPE)&0x8000);
        if(!back) g_fitBackArmed=true;
        else if(g_fitBackArmed) EndHandFit("back");
    }
    if (g_handFitActive && (!fitScene || !g_fitBody.Matches(frame.bodyOwner.skeleton,frame.bodyOwner.graphics)
        || arms::EquippedWeapon().owner)) EndHandFit("player or control context changed");
    if(const auto deadline=g_handFitDeadline.load()) {
        if(GetTickCount64()>=deadline) {
            g_handFitDeadline=0;
            arms::SetFitHolster(false);
            ShowToast("Calibrate on foot with both hands available");
        } else if(fitScene && !controls::MenuControls() && !controls::LoadingControls()) {
            if(arms::EquippedWeapon().owner) arms::SetFitHolster(true);
            else {
                g_handFitDeadline=0;
                BeginHandFit(frame.bodyOwner,fv);
                LOG("controller calibration: resumed on foot");
            }
        }
    }
    // The keyboard editor must remain available even when arm submission skips a frame.
    if(trackedHeadReady && !g_handFitActive && !controls::WeaponTestMenuActive()) AlignMenu(fv);
    bool visualHands=false;
    FinishFreecamEntry(frame,playerHead,fv.spaceGeneration,poseReady && renderStereo);
    const bool flying=freecam::Active();
    if(renderStereo && !poseReady) {
        frame=PrepareViewOnlyFrame(g_frame,renderCamera,fv);
        // A runtime can infer both head locations while the hands still move.
        // Animate only in the current player's scene; the input publication
        // has no spatial authority until a tracked head returns.
        if(!trackedHeadReady && xr::InputCurrent() && !controls::LoadingControls() && !controls::MenuControls()) {
            const auto& left=xr::Hand(0); const auto& right=xr::Hand(1);
            const bool live=(left.gripEvidence.Valid() && left.aimEvidence.Valid())
                || (right.gripEvidence.Valid() && right.aimEvidence.Valid());
            const auto body=arms::ReadBodyPoses();
            visualHands=live && g_loadingReference.HasCurrentPlayer(loadingReference,controls::HandPresentationControls() || controls::MapControls(),
                body.latest,frame.nativeOrigin,NowMs());
        }
    }
    if(visualHands) SubmitArmsFrame(fv,renderCamera,frame);
    else if(!poseReady) arms::SubmitFrame({});
    damage_hud::Prepare(frame,fv,!flying && poseReady && (renderStereo || renderScope));
    {   // Keep the loading-time inventory placeholder out of both diagnostics.
        static fc2vr::diagnostics::ArmedGate gate;
        const auto weapon=arms::ReadDiagnosticWeapon(); const double now=NowMs();
        const bool playable=poseReady && renderStereo && controls::NormalControls() && !controls::MenuControls()
            && controls::VehicleMode()==0 && !g_riding && !controls::ItemControls()
            && weapon.timeMs<=now && now-weapon.timeMs<250;
        g_armedDiagnosticMs=gate.Update(now,playable,weapon.owner,weapon.modelKey);
    }
    if(!poseReady)grass_facing::Pose(0,0,false);
    if (poseReady) {   // arms/weapon/shots follow the controllers on every frame, scoped or not
        // Profile after the brief GPU capture has finished, so its synchronous
        // diagnostic copies do not masquerade as normal rendering cost.
        if (g_cfg.profile==2 && g_armedDiagnosticMs>=7000 && (g_cfg.autoVehicleTrace!=4 || g_autoTraceComplete))
            perf::StartSampler(GetCurrentThreadId(),20000);
        float yaw=0,basis=0,transfer=0;uint64_t reference=0;
        const V3 head=QRot(playerHead.orientation,{0,0,-1});
        const bool supported=arms::BodyYawBasis(0,false,basis,transfer,reference);
        const V3 worldHead=frame.WorldDirection(head);
        const bool facingValid=renderStereo && supported && fc2vr::body_yaw::HeadYaw(head.x,head.z,yaw);
        grass_facing::Pose(yaw,atan2f(worldHead.y,worldHead.x),facingValid);
        uint8_t* rc0 = (uint8_t*)(uintptr_t)(a4 - 4) + vp::RenderCam;
        SubmitArmsFrame(fv, rc0, frame);
        OnFootTrace(frame,fv,renderStereo);
        VehicleTrace(frame,0);
        {   // v232 mocap 'X' record: this frame's poses (eyes are added in the eye loop)
            float* x = cbcap::mx; memset(x, 0, sizeof cbcap::mx);
            double t = NowMs(); memcpy(x, &t, 8); uint32_t sq = (uint32_t)frame.sequence; memcpy(x + 2, &sq, 4); uint32_t fl = (uint32_t)controls::VehicleMode() | (g_riding ? 0x100u : 0u); memcpy(x + 3, &fl, 4);
            auto p3 = [](float* d, fc2vr::tracking::Vec3 v) { d[0] = v.x; d[1] = v.y; d[2] = v.z; };
            p3(x + 4, frame.raw.P); p3(x + 7, frame.raw.F); p3(x + 10, frame.game.P); p3(x + 13, frame.game.F);
            float pl[3] = {}, hd = 0; arms::PlayerState(pl, &hd); memcpy(x + 16, pl, 12); x[19] = hd;
            float bp[3] = {}; arms::CamBonePos(bp); memcpy(x + 20, bp, 12); x[23] = frame.worldScale;
            auto pose = [](float* d, const XrPosef& p) { d[0] = p.position.x; d[1] = p.position.y; d[2] = p.position.z; d[3] = p.orientation.x; d[4] = p.orientation.y; d[5] = p.orientation.z; d[6] = p.orientation.w; };
            pose(x + 50, fv.views[0].pose); pose(x + 57, fv.views[1].pose);
            pose(x + 64, xr::Hand(1).grip); pose(x + 71, xr::Hand(1).aim); pose(x + 78, xr::Hand(0).grip);
            uint64_t ds = (uint64_t)fv.displayTime; memcpy(x + 86, &ds, 8);
            cbcap::mxValid = true;
        }
        if (g_rsOn && !freecam::BlocksGameplay()) {   // Neck translation drives native room movement; eye rotation remains in the view.
            V3 mid=ToV3(playerHead.position);
            const V3 forward=QRot(playerHead.orientation,{0,0,-1}),up=QRot(playerHead.orientation,{0,1,0});
            fc2vr::tracking::Vec3 movement{};
            const bool pivotValid=g_roomPivot.MovementPoint({mid.x,mid.y,mid.z},{forward.x,forward.y,forward.z},{up.x,up.y,up.z},movement);
            fc2vr::tracking::Vec3 t = frame.reference.Position(movement);
            fc2vr::tracking::Vec3 g = frame.gameplay.Direction({ t.x, 0, t.z });
            float ws = frame.worldScale; float o3[3] = { g.x * ws, g.y * ws, 0 };
            arms::SetRoomScaleOffset(o3,frame.gameplay,g_rsApplied,g_rsEpoch,
                pivotValid && renderStereo && !g_riding && !frame.mountHandoff && !controls::MountedWeapon() && !arms::Swimming());
        }
        if(!flying && trackedHeadReady && radio::TrackVehicle()) {
            const V3 h=frame.WorldPosition(ToV3(playerHead.position));
            const V3 r=Norm(frame.WorldDirection(QRot(playerHead.orientation,{1,0,0})));
            const V3 f=Norm(frame.WorldDirection(QRot(playerHead.orientation,{0,0,-1})));
            const float head[]={h.x,h.y,h.z},right[]={r.x,r.y,r.z},forward[]={f.x,f.y,f.z};
            radio::UpdateListener(head,right,forward);
        }
        if (!flying && controls::FlashlightOn()) {   // v220: the head in game space for the flashlight (placed by the game thread)
            const XrPosef& h0 = fv.views[0].pose;
            V3 mid = (ToV3(fv.views[0].pose.position) + ToV3(fv.views[1].pose.position)) * 0.5f;
            V3 f = QRot(h0.orientation, { 0, 0, -1 }), u = QRot(h0.orientation, { 0, 1, 0 });
            V3 p = frame.WorldPosition(mid + f * g_cfg.flashForward);
            V3 d = Norm(frame.WorldDirection(f));
            V3 up = Norm(frame.WorldDirection(u));
            float p3[3] = { p.x, p.y, p.z }, d3[3] = { d.x, d.y, d.z }, u3[3] = { up.x, up.y, up.z };
            arms::SetHeadWorld(p3, d3, u3);
        }
    }
    // All native body, hands, weapon and room-scale publication above used the
    // player frame. Only the camera used for drawing below may be detached.
    if(flying) {
        arms::SetRoomScaleOffset(nullptr,{},g_rsApplied,g_rsEpoch,false);
        freecam::Apply(frame,ToV3(playerHead.position),QRot(playerHead.orientation,{0,0,-1}),GetTickCount64(),trackedHeadReady);
    }
    const int vehicleMode = controls::VehicleMode();
    const bool localMapWorld = poseReady && controls::LocalMapControls() && !controls::MenuControls()
        && vehicleMode == 0 && !g_riding;
    const bool heldMonocular = controls::MonocularOut();
    static fc2vr::presentation::MonocularCullLens monocularCull;
    fc2vr::presentation::CullLens stereoLens{};
    if (localMapWorld) {
        auto* nativeCull=(uint8_t*)(uintptr_t)(a4 - 4)+vp::CullCam;
        const auto aspect=F<float>(nativeCull,cam::Aspect);
        stereoLens=monocularCull.Update(true,heldMonocular || arms::MonoEquipped(),fv.spaceGeneration,
            GetTickCount64(),{F<float>(nativeCull,cam::Fov),aspect},{g_fovBase,aspect});
    } else monocularCull={};
    // The native renderer shares visibility and tree LOD state across viewport passes.
    // Give the optical image the same world visibility camera as both player eyes.
    const auto deck=renderStereo ? arms::ReadBargePose().view : fc2vr::deck::Pose{};
    const double eyesBefore=g_prof.eye0+g_prof.eye1;
    const auto poseWorldCull=[&](uint8_t* cc) {
        // Culling camera: head pose, symmetric frustum enclosing both eyes plus margin.
        float th = 0, tv = 0;
        for (int e = 0; e < 2; ++e) {
            const XrFovf& fv2 = fv.views[e].fov;
            th = fmaxf(th, fmaxf(fabsf(tanf(fv2.angleLeft)), fabsf(tanf(fv2.angleRight))));
            tv = fmaxf(tv, fmaxf(fabsf(tanf(fv2.angleDown)), fabsf(tanf(fv2.angleUp))));
        }
        const fc2vr::barge_render::Bounds visible{th,tv};
        th *= g_cfg.cullMargin; tv *= g_cfg.cullMargin;
        if (g_fovMode == 2) { th *= 1.0f + g_cfg.overscanH; tv *= 1.0f + g_cfg.overscanV; }
        {
            const XrPosef& h = fv.views[0].pose;
            V3 mid = (ToV3(fv.views[0].pose.position) + ToV3(fv.views[1].pose.position)) * 0.5f;
            V3 pos = frame.WorldPosition(mid);
            V3 dir = frame.WorldDirection(QRot(h.orientation, { 0, 0, -1 }));
            V3 up  = frame.WorldDirection(QRot(h.orientation, { 0, 1, 0 }));
            g_reflWide = false;
            if (g_cullMode != 2 || flying || physicalWeapon) {
                g_reflFov = 2.0f * atanf(th); g_reflAsp = th / tv; g_reflWide = (g_cullMode == 1 || g_cullMode == 3);
                // Keep the original shadow caster extent and cascade fit. Only trim
                // surplus world and reflection coverage for the stock parallel view.
                g_waterFov=g_reflFov; g_waterAsp=g_reflAsp;
                if (deck.Visible() && !flying && !physicalWeapon && g_cullMode==1 && g_fovMode==2 && g_cfg.cullMargin==1.25f) {
                    const auto& q=h.orientation;
                    const auto& r=fv.views[1].pose.orientation;
                    const V3 offset=frame.WorldPosition(ToV3(h.position))-pos;
                    const auto bounds=fc2vr::barge_render::Cull({th,tv},visible,F<float>(cc,cam::Near),
                        sqrtf(Dot(offset,offset)),fabsf(q.x*r.x+q.y*r.y+q.z*r.z+q.w*r.w),Dot(offset,dir),Dot(offset,up));
                    th=bounds.h; tv=bounds.v;
                    g_waterFov=2.f*atanf(th); g_waterAsp=th/tv;
                    static bool logged=false;
                    if(!logged) { logged=true; LOG("barge: cull tangents %.3f %.3f, water and shadow FOV %.3f %.3f",th,tv,g_waterFov,g_reflFov); }
                }
                float fov0 = F<float>(cc, cam::Fov), asp0 = F<float>(cc, cam::Aspect);
                if (stereoLens.Valid()) { fov0=stereoLens.fov; asp0=stereoLens.aspect; }
                if(physicalWeapon && g_fovBase>.05f) fov0=g_fovBase;
                PoseCamera(cc, pos, dir, up, -th, th, -tv, tv, false);
                if (g_cullMode == 1 || g_cullMode == 3) {
                    // Keep the wide VR frustum planes, but give everything that reads the camera's FOV/projection
                    // (LOD / screen-size culling) the game's own flat values.
                    // Mode 3 keeps only the scalar FOV/aspect flat: the matrices stay wide, because the water's planar
                    // reflection is rendered through this camera's projection and a flat one leaves the edges of
                    // the VR view without reflections (streaks at the sides, reflections vanishing up/down).
                    uint8_t planes[cam::InDir - cam::Frustum]; memcpy(planes, cc + cam::Frustum, sizeof planes);
                    uint8_t mats[cam::Pos - cam::View]; memcpy(mats, cc + cam::View, sizeof mats);
                    if (g_detailT > 0) {   // adaptive detail: part of the way from the flat FOV toward the VR one
                        float tf = tanf(fov0 * 0.5f), tw = th, t = g_detailT;
                        float tb = tf + (tw - tf) * t; fov0 = 2.0f * atanf(tb);
                        asp0 = asp0 + (th / tv - asp0) * t;
                    }
                    F<float>(cc, cam::Fov) = fov0; F<float>(cc, cam::Aspect) = asp0;
                    ((UpdateMatrices_t)A(eng::UpdateMatrices))(cc);
                    memcpy(cc + cam::Frustum, planes, sizeof planes);
                    if (g_cullMode == 3) memcpy(cc + cam::View, mats, sizeof mats);
                }
            }
        }
    };
    bool physicalPresentation=false;
    bool physicalCaptureAttempt=false;
    unsigned physicalDrawn=0;
    unsigned alignedEyes=0;
    float physicalMagnification=0,physicalSourceTan=0;
    arms::PhysicalScopeLens physicalLens{};
    if(physicalWeapon && renderStereo) {
        physicalMagnification=fc2vr::physical_scope::Magnification(g_fovBase,physicalProfile->nativeZoomFov);
        // Cache the same late rigid transform used by both following eye draws.
        arms::PreparePresentation(true);physicalPresentation=true;
        arms::BeginPresentationEye();
        arms::StabilizeAdsWeapon();
        bool haveLens=arms::GetPhysicalScopeLens(physicalLens,true);
        if(haveLens && physicalLens.key==physicalProfile->key) {
            const V3 center=physical_scope_scene::Surface(physicalLens,*physicalProfile);
            if(g_cfg.controllerDiagnostics) {
                static uint64_t last=0;const auto now=GetTickCount64();
                if(now-last>700) {
                    last=now;
                    const auto pos=frame.LocalPosition(frame.game.ReferencePosition(center));
                    const auto dir=frame.LocalDirection(frame.game.ReferenceDirection(physicalLens.forward));
                    LOG("scope geometry: local center %.4f %.4f %.4f forward %.4f %.4f %.4f",
                        pos.x,pos.y,pos.z,dir.x,dir.y,dir.z);
                }
            }
            for(int e=0;e<2;++e) {
                fc2vr::physical_scope::Eye eye{};
                const V3 gaze=Norm(frame.WorldDirection(QRot(fv.views[e].pose.orientation,{0,0,-1})));
                if(physicalMagnification>=1 && Dot(gaze,physicalLens.forward)>.9063f
                    && fc2vr::physical_scope::EyeAt(frame.WorldPosition(ToV3(fv.views[e].pose.position)),
                        center,physicalLens.right,physicalLens.up,physicalLens.forward,eye)
                    && fc2vr::physical_scope::EyeVisibility(eye,frame.worldScale)>.05f)alignedEyes|=1u<<e;
            }
        }
        arms::EndPresentationEye();
        if(haveLens && physicalLens.key==physicalProfile->key && physicalMagnification>=1) {
            const V3 center=physical_scope_scene::Surface(physicalLens,*physicalProfile);
            for(int e=0;e<2;++e) {
                fc2vr::physical_scope::Eye eye{};float required=0;
                if(fc2vr::physical_scope::EyeAt(frame.WorldPosition(ToV3(fv.views[e].pose.position)),
                    center,physicalLens.right,physicalLens.up,physicalLens.forward,eye)
                    && fc2vr::physical_scope::EyeVisibility(eye,frame.worldScale)>0
                    && fc2vr::physical_scope::RequiredSourceTan(physicalProfile->halfSize,eye,physicalMagnification,required))
                    physicalSourceTan=fmaxf(physicalSourceTan,required*1.05f);
            }
            if(physicalSourceTan>0 && physicalSourceTan<2 && arms::BeginPhysicalScopeCapture()) {
                physicalCaptureAttempt=true;
                auto* view=(uint8_t*)(uintptr_t)(a4-4);
                auto* rc=view+vp::RenderCam;auto* cc=view+vp::CullCam;
                const CamSave rsave=SaveCam(rc),csave=SaveCam(cc);
                const float nearR=F<float>(rc,cam::Near),nearC=F<float>(cc,cam::Near);
                F<float>(rc,cam::Near)=.01f*frame.worldScale;
                const float t=physicalSourceTan;
                PoseCamera(rc,center,physicalLens.forward,physicalLens.up,-t,t,-t,t,true);
                poseWorldCull(cc);
                // Preserve the optical projection matrices for rasterization. Scene clients
                // reading the scalar FOV for world detail see the player view.
                F<float>(rc,cam::Fov)=F<float>(cc,cam::Fov);
                F<float>(rc,cam::Aspect)=F<float>(cc,cam::Aspect);
                g_physicalScopeToken={uint64_t(g_frame)+1,reinterpret_cast<uintptr_t>(physicalLens.context.weapon),physicalLens.key};
                g_physicalScopePass=true;g_freecamNearPass=false;
                g_inEye=true;g_renderEye=-1;g_uiEye=-1;g_capEye=-1;
                arms::BeginPresentationEye();
                o_RenderViewport(self,edx,a1,a2,a3,(uint32_t)(uintptr_t)g_eyePos,(uint32_t)(uintptr_t)g_eyeSize,
                    a6,a7,a8,a9,(uint32_t)(uintptr_t)g_eyeRT,(uint32_t)(uintptr_t)g_eyeDepth,a12,a13);
                arms::EndPresentationEye();
                arms::EndPhysicalScopeCapture();
                g_physicalScopePass=false;g_freecamNearPass=false;g_inEye=false;g_eyeCam=nullptr;
                g_uiEye=-1;g_renderEye=-1;g_capEye=-1;
                F<float>(rc,cam::Near)=nearR;F<float>(cc,cam::Near)=nearC;
                RestoreCam(rc,rsave);RestoreCam(cc,csave);
            }
        }
    } else if(optic_trials::Stabilization() && (renderStereo || liveWeaponScope) && !afw::Wanted() && poseReady && controls::SightsUp()
            && !g_handFitActive && !freecam::FlightOwnsInput() && !arms::LoadingTransition()
            && !controls::VehicleMode() && !controls::MenuControls() && !controls::CinematicControls()
            && g_fitWorld.load()==FitWorld::Idle && xr::InputCurrent() && arms::PhysicalScopeWeaponKey(arms::CurrentWeapon())) {
        arms::PreparePresentation(true);physicalPresentation=true;
        arms::BeginPresentationEye();
        if(arms::StabilizeAdsWeapon() && liveWeaponScope)
            arms::AdjustScopeReference(scopeO,scopeD,scopeContext);
        arms::EndPresentationEye();
    } else if(optic_trials::Stabilization()) arms::ClearPhysicalScopeStabilization();
    if (poseReady && showScopePanel) {
        hang::Mark("scope view render");
        // the scope looks along the weapon's sight line (smoothed, like CrysisVR's zoomed weapon)
        uint8_t* view = (uint8_t*)(uintptr_t)(a4 - 4);
        uint8_t* rc = view + vp::RenderCam; uint8_t* cc = view + vp::CullCam;
        CamSave rsave = SaveCam(rc), csave = SaveCam(cc);
        float* ro = scopeO; float* rd = scopeD; bool posed = false;
        const bool monoRay = monoScope;
        if (monoRay) {   // v213: through the monocular the view goes where the head looks
            const XrPosef& h0 = fv.views[0].pose;
            V3 mid = (ToV3(fv.views[0].pose.position) + ToV3(fv.views[1].pose.position)) * 0.5f;
            V3 f = QRot(h0.orientation, { 0, 0, -1 });
            V3 o = frame.ReferencePosition(mid + f * g_cfg.monoForward);   // v215: from in front of the hand holding it
            V3 d = frame.ReferenceDirection(f);
            ro[0] = o.x; ro[1] = o.y; ro[2] = o.z; rd[0] = d.x; rd[1] = d.y; rd[2] = d.z;
        }
        if (renderScope) {
            V3 pos = frame.game.Position({ ro[0], ro[1], ro[2] }), dir = Norm(frame.game.Direction({ rd[0], rd[1], rd[2] }));
            const V3 gameplayPos=frame.gameplay.Position({ro[0],ro[1],ro[2]}),gameplayDir=Norm(frame.gameplay.Direction({rd[0],rd[1],rd[2]}));
            static V3 sm{ 0, 0, 0 },smGameplay{}; static double tPrev = 0;
            static arms::RayContext previousScope;
            const bool scopeReset = scopeEntry || previousScope.weapon != scopeContext.weapon
                || !fc2vr::authority::SameContext(previousScope.source,scopeContext.source,0)
                || !fc2vr::authority::SameContext(previousScope.source,scopeContext.source,1);
            previousScope = scopeContext;
            double tNow = NowMs(); float dt = tPrev > 0 ? (float)((tNow - tPrev) * 0.001) : 1.0f; tPrev = tNow;
            float k = scopeReset || (sm.x == 0 && sm.y == 0 && sm.z == 0) || dt > 0.5f ? 1.0f : 1.0f - expf(-dt / fmaxf(0.001f, g_cfg.scopeSmoothing));
            sm = Norm(sm * (1 - k) + dir * k);
            smGameplay=Norm(smGameplay*(1-k)+gameplayDir*k);
            // the crossbow's bolt reload zooms the game's camera out and back in (to ~73 deg): the scope keeps its zoom
            static float heldFov = 0; static bool holding = false; static double holdT = 0;
            float sfov = rsave.fov;
            if(scopeReset || scopeClosing) { heldFov=0;holding=false; }
            else if (arms::ProjectileReloadActive() && heldFov > 0.01f) { if (!holding) holdT = NowMs(); holding = true; }
            else if (holding && (rsave.fov <= heldFov * 1.08f || NowMs() - holdT > 6000.0)) holding = false;   // zoomed back in (or given up)
            if (holding) sfov = heldFov; else heldFov = rsave.fov;
            float th = tanf(sfov * 0.5f), tv = th / fmaxf(0.1f, rsave.aspect);
            float gameW[16]; memcpy(gameW, &F<float>(rc, cam::World), 64);
            PoseCamera(rc, pos, sm, { 0, 0, 1 }, -th, th, -tv, tv, false);
            if (monoRay) arms::SetMonoCams(gameW, &F<float>(rc, cam::World));   // v217: the model is hidden at the eye (the mod draws the ring)
            if(!heldWeaponScope) {
                float o3[3] = { gameplayPos.x,gameplayPos.y,gameplayPos.z }, d3[3] = { smGameplay.x,smGameplay.y,smGameplay.z };
                arms::SetScopeRay(o3, d3, scopeContext,{pos.x,pos.y,pos.z},{sm.x,sm.y,sm.z});
                if(weaponScope) {
                    const auto direction=frame.game.ReferenceDirection(sm);
                    lastScopeDirection[0]=direction.x;lastScopeDirection[1]=direction.y;lastScopeDirection[2]=direction.z;
                    std::memcpy(lastScopeOrigin,scopeO,sizeof scopeO);
                }
            }
            PoseCamera(cc, pos, sm, { 0, 0, 1 }, -th * 1.2f, th * 1.2f, -tv * 1.2f, tv * 1.2f, false);
            posed = true;
        }
        ID3D10Texture2D* sbb = (g_cfg.scopeRound && g_cfg.uiMode == 2) ? AcquireBackbuffer() : nullptr;
        if (sbb) { g_scopeBBres = sbb; g_uiEye = 0; }
        g_scopeHudPass=true;
        o_RenderViewport(self, edx, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13);   // flat zoomed view (its UI goes to the HUD layer)
        g_scopeHudPass=false;
        if (sbb) { g_uiEye = -1; g_scopeBBres = nullptr; sbb->Release(); }
        if (g_capState == 2 && xr::HudTexture()) { SaveTexBmp(xr::HudTexture(), "cap_scopehud.bmp", 4); SaveTexBmp(xr::HudTexture(), "cap_scopehudalpha.bmp", 4); }
        if (posed) { RestoreCam(rc, rsave); RestoreCam(cc, csave); }
        g_scopeFrame = true; g_scopeFv = fv;
    } else if (renderStereo) {
        uint8_t* view = (uint8_t*)(uintptr_t)(a4 - 4);           // arg4 = &viewport.x
        uint8_t* rc = view + vp::RenderCam;
        uint8_t* cc = view + vp::CullCam;
        const GameBasis& gb = frame.game;
        const auto& ref = frame.reference;
        V3 aimGame{ F<float>(rc, cam::World + 16), F<float>(rc, cam::World + 20), F<float>(rc, cam::World + 24) };   // forward row, incl. pitch
        CamSave rsave = SaveCam(rc), csave = SaveCam(cc);
        const float s = frame.worldScale;
        { V3 ag = Norm(aimGame); g_uiAim = gb.P + ag * (g_cfg.uiDepth * s); g_uiAimValid = true; }
        poseWorldCull(cc);
        double tCams = NowMs(); g_prof.cams += tCams - tBegun;
        if (g_capState == 2) {
            const float* P = &F<float>(cc, cam::Proj);
            LOG("capture: cull cam fov=%.4f aspect=%.4f proj %.3f %.3f %.3f %.3f | render cam fov=%.4f aspect=%.4f | cullMode %d fovMode %d",
                F<float>(cc, cam::Fov), F<float>(cc, cam::Aspect), P[0], P[5], P[8], P[9], F<float>(rc, cam::Fov), F<float>(rc, cam::Aspect), g_cullMode, g_fovMode);
        }
        // Symmetric eye frustums: the game's screen-space effects (water reflections) assume the projection is centred
        // on the screen. Each eye renders the symmetric frustum enclosing its real one, and the compositor is told so.
        // Eye frustums. The game's screen-space water reflections assume a projection centred on the screen and can only
        // reflect what is inside the rendered image. Mode 1 renders the symmetric frustum enclosing each eye's real one;
        // mode 2 also adds a hidden border (overscan). Only the part covering the eye's real FOV is shown in the headset
        // (sub-image rect), so the border stays invisible but the reflections near the edges have something to sample.
        const XrFovf realFov0 = fv.views[0].fov;
        float rtan[2][4];   // render tangents L R D U
        for (int e = 0; e < 2; ++e) {
            const XrFovf& f = fv.views[e].fov;
            float tl = tanf(f.angleLeft), tr = tanf(f.angleRight), td = tanf(f.angleDown), tu = tanf(f.angleUp);
            if (g_fovMode == 0 || !g_eyeTex) { rtan[e][0] = tl; rtan[e][1] = tr; rtan[e][2] = td; rtan[e][3] = tu; continue; }
            float H = fmaxf(fabsf(tl), fabsf(tr)), V = fmaxf(fabsf(td), fabsf(tu));
            if (g_fovMode == 2) { H *= 1.0f + g_cfg.overscanH; V *= 1.0f + g_cfg.overscanV; }
            rtan[e][0] = -H; rtan[e][1] = H; rtan[e][2] = -V; rtan[e][3] = V;
            // pixel rect of the real FOV inside the rendered image (y down = tangent up first)
            const float W = (float)(g_upscale ? g_outSize[0] : g_eyeSize[0]), Hp = (float)(g_upscale ? g_outSize[1] : g_eyeSize[1]);   // swapchain pixels
            int x0 = (int)floorf((tl + H) / (2 * H) * W), x1 = (int)ceilf((tr + H) / (2 * H) * W);
            int y0 = (int)floorf((V - tu) / (2 * V) * Hp), y1 = (int)ceilf((V - td) / (2 * V) * Hp);
            x0 = x0 < 0 ? 0 : x0; y0 = y0 < 0 ? 0 : y0; x1 = x1 > (int)W ? (int)W : x1; y1 = y1 > (int)Hp ? (int)Hp : y1;
            xr::SetEyeRect(e, x0, y0, x1 - x0, y1 - y0);
            // the FOV submitted is exactly what that whole-pixel rect covers
            XrFovf& o = fv.views[e].fov;
            o.angleLeft = atanf(x0 / W * 2 * H - H); o.angleRight = atanf(x1 / W * 2 * H - H);
            o.angleUp = atanf(V - y0 / Hp * 2 * V); o.angleDown = atanf(V - y1 / Hp * 2 * V);
            static int logged = 0;
            if (logged < 2 && g_fovMode == 2) { ++logged; LOG("eye %d: real tan L%.3f R%.3f D%.3f U%.3f, render +-%.3f/+-%.3f, shown rect %d,%d %dx%d of %dx%d",
                e, tl, tr, td, tu, H, V, x0, y0, x1 - x0, y1 - y0, (int)W, (int)Hp); }
        }
        // DLSS: this frame's sub-pixel jitter (render pixels; 0 when DLSS is off), and each eye's unjittered
        // view-projection of this and the previous frame for the motion vectors.
        float jx = 0, jy = 0;
        static double s_vpPrev[2][16]; static V3 s_posPrev[2]; static uint32_t s_prevFrame[2] = { 0xFFFFFFFF, 0xFFFFFFFF };
        if(g_freecamCameraCut) {
            s_prevFrame[0]=s_prevFrame[1]=0xFFFFFFFFu;
            g_freecamCameraCut=false;
        }
        {   // a sudden turn of the view (snap turn, a cut): no history for DLSS, no AFW rebuild from the old view
            static V3 lastF{}; static bool haveF = false;
            V3 fN = Norm(gb.F);
            if (haveF && Dot(fN, lastF) < 0.94f) {   // more than ~20 degrees in one frame
                s_prevFrame[0] = s_prevFrame[1] = 0xFFFFFFFFu; afw::Invalidate();
                static int nl = 0; if (nl++ < 5) LOG("view turned %.0f deg in one frame - DLSS history and AFW sources reset", acosf(fmaxf(-1.0f, fminf(1.0f, Dot(fN, lastF)))) * 57.2958f);
            }
            lastF = fN; haveF = true;
        }
        // AFW (experimental): one eye rendered per frame, alternating; the other rebuilt from its last image
        const bool drawTrackedGear=poseReady && !g_scopeFrame && !flying;
        const bool drawWristHud=drawTrackedGear && !g_cleanHud;
        const auto wristPanel=drawWristHud ? WristAmmoPanel(frame) : wrist_ammo::Panel{};
        const auto grenadePanel=drawWristHud ? GrenadePanel(frame) : wrist_ammo::Panel{};
        const auto watchPanel=drawTrackedGear ? WatchPanel(frame,playerHead) : wrist_ammo::Watch{};
        arms::ReloadRoundVisual reloadProps[8];
        int reloadPropCount=0;
        bool findBoltDepth=false;
        if(drawTrackedGear) {
            findBoltDepth=reload_round_draw::PrepareCrossbowModel();
            reloadPropCount=arms::ReadSpecialReloadProps(reloadProps,5);
            reloadPropCount+=reload_round_draw::ReadRepairProps(reloadProps+reloadPropCount,!g_cleanHud);
        }
        wrist_ammo::Panel volumePanel{},radioButtonsPanel{},radioTogglePanel{},radioTitlePanel{};
        const bool volumeActive=drawTrackedGear && !g_cleanHud && g_cfg.radioDisplay && radio::ControlsEnabled() && radio::TrackCount()>0 && controls::VehicleMode()==1;
        if(!volumeActive)RadioVolumePanel(frame,false,radioButtonsPanel,radioTogglePanel,radioTitlePanel);
        const bool wristVisible=wristPanel.width>0 || grenadePanel.width>0 || watchPanel.face.width>0;
        const bool fitRoom=g_fitWorld.load()==FitWorld::Ready;
        arms::GpsPursuitMarker gpsMarkers[16];
        unsigned gpsCount=0;
        const bool gpsActive=drawWristHud && arms::GpsPursuitDepthNeeded();
        static bool gpsCaptureKeyDown=false;
        const bool gpsCaptureKey=(GetAsyncKeyState(VK_F7)&0x8000)
            && (GetAsyncKeyState(VK_CONTROL)&0x8000) && (GetAsyncKeyState(VK_MENU)&0x8000);
        bool gpsCapturePressed=false;
        if(gpsCaptureKey && !gpsCaptureKeyDown) {
            DWORD foregroundPid=0;
            GetWindowThreadProcessId(GetForegroundWindow(),&foregroundPid);
            gpsCapturePressed=foregroundPid==GetCurrentProcessId();
        }
        gpsCaptureKeyDown=gpsCaptureKey;
        const bool gpsCapture=(gpsCapturePressed || g_capState==2)
            && (controls::MapPresentation() || controls::VehicleMode()==1);
        const bool mapStatusActive=drawWristHud && g_cfg.hideStatusHud && (g_cfg.mapClock || g_cfg.mapHealth)
            && controls::MapOpen() && !controls::MonocularOut();
        const bool needsGearDepth=mapStatusActive || findBoltDepth || reloadPropCount>0 || wristVisible || volumeActive || fitRoom || physicalWeapon || gpsActive;
        if(needsGearDepth && afw::Wanted())afw::Invalidate();
        bool afwOn = afw::Wanted() && g_eyeTex && g_eyeLinTex && !g_scopeFrame && !g_upscale && !needsGearDepth && !gpsCapture && !flying;
        bool afwSkip[2] = { false, false }; double afwTarget[2][16];
        if (afwOn) {
            static V3 lastCam{}; static bool haveCam = false;
            V3 dc = gb.P - lastCam;
            if (haveCam && Dot(dc, dc) > 9.0f * s * s) { afw::Invalidate(); LOG("afw: camera jump of %.1f m - both eyes rendered", sqrtf(Dot(dc, dc)) / s); }
            lastCam = gb.P; haveCam = true;
            int fresh = (int)(g_frame & 1), held = 1 - fresh;
            if (afw::HasSource(held, g_frame)) afwSkip[held] = true;
        }
        g_uiPrimary = afwSkip[0] ? 1 : 0;   // the UI is drawn with the first eye rendered this frame
        bool dlssOn = dlssfc2::Wanted() && g_eyeTex && g_eyeDepthTex && !g_scopeFrame;
        xr::SetCopyBack(afwOn && dlssOn);
        if (dlssOn) dlssfc2::BeginFrame(&jx, &jy);
        if(!physicalPresentation) arms::PreparePresentation(!g_scopeFrame && !afwOn && !flying);
        const bool primaryStereo = !flying && poseReady && g_eyeTex && !g_scopeFrame && !g_dxvkOn
            && !afw::Wanted() && !controls::MenuControls();
        const auto worldPasses = fc2vr::render_visibility::PrimaryWorldPasses(primaryStereo,
            vehicleMode, g_riding, controls::NormalControls(),
            localMapWorld && !controls::MonocularAtFace(), controls::MountedWeapon(),controls::QuadTransition());
        const bool binocularWorld = g_stereoOcclusionInstalled && worldPasses.binocular;
        const int mapView = worldPasses.localMap ? (heldMonocular ? 2 : 1) : 0;
        static int lastMapView = 0;
        if (mapView != lastMapView) {
            lastMapView = mapView;
            LOG("map stereo: paper map=%d, lowered monocular=%d, primary-world occlusion=%d, cull FOV %.1f (native %.1f)",
                int(mapView==1), int(mapView==2), int(binocularWorld),
                F<float>(cc,cam::Fov)*57.2958f, csave.fov*57.2958f);
        }
        V3 eyeOrigins[2]{};
        if (binocularWorld) {
            for (int e=0;e<2;++e)
                eyeOrigins[e]=frame.WorldPosition(ToV3(fv.views[e].pose.position));
        }
        const bool reuseVisibility = worldPasses.normalOnFoot && !physicalWeapon && !freecam::Active() && !dlssOn && !g_upscale && g_cfg.visibilityReuse
            && g_geometryJobsInstalled && g_cfg.fixBouncingNpcs
            && g_cfg.npcFixJobThreads && g_sceneJobWorkers.load(std::memory_order_relaxed)==1;
        if (reuseVisibility) {
            if (g_frame % 360 == 0) visibility_reuse::Report();
            visibility_reuse::BeginFrame(g_frame % 120 == 0, g_frame);
        }
        for (int e = 0; e < 2; ++e) {
            double tE0 = NowMs();
            const XrView& v = fv.views[e];
            V3 pos = frame.WorldPosition(ToV3(v.pose.position));
            V3 dir = frame.WorldDirection(QRot(v.pose.orientation, { 0, 0, -1 }));
            V3 up  = frame.WorldDirection(QRot(v.pose.orientation, { 0, 1, 0 }));
            PoseCamera(rc, pos, dir, up, rtan[e][0], rtan[e][1], rtan[e][2], rtan[e][3], true);
            { float* x = cbcap::mx + 32 + e * 9; x[0] = pos.x; x[1] = pos.y; x[2] = pos.z; x[3] = dir.x; x[4] = dir.y; x[5] = dir.z; x[6] = up.x; x[7] = up.y; x[8] = up.z; }
            double vpCur[16]; bool havePrev = false;
            { const float* VP = &F<float>(rc, cam::ViewProj); for (int i = 0; i < 16; ++i) vpCur[i] = VP[i]; }
            if (afwSkip[e]) { memcpy(afwTarget[e], vpCur, sizeof vpCur); continue; }   // rebuilt after the loop
            if (dlssOn) {
                V3 dp = pos - s_posPrev[e];
                // the eye's previous image: last frame, or two frames ago under AFW (each eye renders every other frame)
                havePrev = dlss_skin::PreviousEyeFrame(g_frame, s_prevFrame[e], afwOn) && Dot(dp, dp) < 4.0f * s * s;
                if (jx != 0 || jy != 0) {   // the same frustum shifted by the jitter: pixel (x, y) samples (x + 0.5 + jx, y + 0.5 + jy)
                    const float W = (float)g_eyeSize[0], H = (float)g_eyeSize[1];
                    float dx = jx * (rtan[e][1] - rtan[e][0]) / W, dy = -jy * (rtan[e][3] - rtan[e][2]) / H;
                    PoseCamera(rc, pos, dir, up, rtan[e][0] + dx, rtan[e][1] + dx, rtan[e][2] + dy, rtan[e][3] + dy, true);
                }
            }
            perf::SetPhase(e ? perf::P_EYE1 : perf::P_EYE0);
            static bool s_census = true;
            static uint32_t nextDepthScan=0;
            const bool findPipelineDepth=e==0 && (dlssOn || afw::Wanted()) && s_census;
            const bool findReloadDepth=e==0 && g_frame>=nextDepthScan && needsGearDepth && !g_eyeLinTex && g_eyeTex;
            if(findPipelineDepth || findReloadDepth)g_eyeBindsOn=true;
            g_freecamNearPass=false; g_inEye = true; g_uiEye = e; g_renderEye = e; g_capEye = e; hang::Mark(e ? "eye1 render" : "eye0 render");
            VehicleTrace(frame,e ? 3 : 1);
            if (g_capState == 2) TraceMark(e ? "eye1 dispatch begin" : "eye0 dispatch begin");
            arms::BeginPresentationEye();
            arms::ReloadRoundVisual eyeProps[7];
            if(reloadPropCount)std::copy_n(reloadProps,reloadPropCount,eyeProps);
            arms::PhysicalScopeLens eyeScopeLens{};bool haveEyeScope=false;
            if (g_eyeTex) {
                g_trackEyeColour = g_jackalSaturation != nullptr;
                g_nativeEyeColour = g_fallbackEyeColour = false;
                if (dlssOn) dlss_skin::BeginEye(g_dev10, e, g_frame, g_eyeSize[0], g_eyeSize[1],
                                                havePrev ? s_prevFrame[e] : dlss_skin::NoPreviousFrame);
                // Off-screen at headset resolution, exactly like the engine's tiled-screenshot path:
                // position {0,0}, explicit size, our colour + depth targets.
                {
                    visibility_reuse::EyeScope visibilityScope(reuseVisibility, e);
                    binocular_occlusion::EyeScope occlusionScope(cc,eyeOrigins[0],eyeOrigins[1],e,binocularWorld);
#if defined(FC2VR_TREE_FRAME_CAPTURE)
                    tree_frame_capture::Eye treeCapture(e,g_dev10,g_eyeTan,g_eyeSize[0],g_eyeSize[1]);
#endif
                    o_RenderViewport(self, edx, a1, a2, a3, (uint32_t)(uintptr_t)g_eyePos, (uint32_t)(uintptr_t)g_eyeSize,
                                     a6, a7, a8, a9, (uint32_t)(uintptr_t)g_eyeRT, (uint32_t)(uintptr_t)g_eyeDepth, a12, a13);
                }
                dlss_skin::EndEye();
                {
                    static unsigned prior[2]{};
                    static ULONGLONG due[2]{};
                    unsigned state=0;
                    const auto ms=GetTickCount64();
                    const int side=g_renderEye==1;
                    for(int i=0;i<reloadPropCount;++i){
                        auto& prop=eyeProps[i];
                        const bool attached=prop.seatedBolt && arms::CrossbowBoltForEye(prop.matrix);
                        state|=1u|(prop.seatedBolt?2u:0u)|(attached?4u:0u);
                        if(ms>=due[side] || state!=prior[side])
                            DLOG("prop t=%llu eye=%d kind=%d bolt=%d attached=%d xyz=%.3f,%.3f,%.3f",ms,side,prop.kind,int(prop.seatedBolt),int(attached),prop.matrix[12],prop.matrix[13],prop.matrix[14]);
                    }
                    if(state!=prior[side] || ms>=due[side]){
                        if(!state && prior[side])DLOG("props cleared t=%llu eye=%d",ms,side);
                        prior[side]=state;due[side]=ms+250;
                    }
                }
                if(physicalWeapon && g_physicalScopeStored) haveEyeScope=arms::GetPhysicalScopeLens(eyeScopeLens,true);
                arms::EndPresentationEye();
                g_inEye = false; g_uiEye = -1; g_renderEye = -1;
#if defined(FC2VR_BODY_YAW_TESTING)
                if(body_yaw_fixture::current.configured){
                    const auto& test=body_yaw_fixture::current;float position[3]{},heading=0,base=0,transfer=0;uint64_t reference=0;
                    const bool have=arms::PlayerState(position,&heading);
                    arms::BodyYawBasis(0,false,base,transfer,reference);
                    const float* world=&F<float>(rc,cam::World);
                    LOG("body-yaw-eye frame=%u sample=%llu yaw=%.3f pitch=%.3f roll=%.3f tracked=%d allowed=%d foot=%d eye=%d owner=%p native=%.6f transferred=%.6f expected=%.6f observed=%.6f have=%d reference=%llu",g_frame,test.sequence,test.yaw,test.pitch,test.roll,test.tracked,test.allowed,controls::NormalControls() && !g_riding,e,(void*)arms::BodyYawOwner(),heading,transfer,atan2f(dir.y,dir.x),atan2f(world[5],world[4]),have,(unsigned long long)reference);
                }
#endif
                if (g_capState == 2 && e == 0) SaveTexBmp(g_eyeTex, "cap_eyeraw.bmp", 4);
                const bool uiIsolated = g_uiIsolated[e];
                if (uiIsolated) { g_dev10->CopyResource(g_eyeTex, g_preUi); g_uiIsolated[e] = false; }   // UI-free eye image
                if (uiIsolated || g_cfg.uiMode == 2) ApplyEyeColourFallback();
                g_trackEyeColour = false;
                if (g_eyeBindsOn) {
                    g_eyeBindsOn = false;
                    if(findPipelineDepth)s_census=false;
                    if(findReloadDepth)nextDepthScan=g_frame+30;
                    ID3D10Texture2D* best = nullptr; int bestN = 0;
                    for (int i = 0; i < g_nEyeBinds; ++i) {
                        D3D10_TEXTURE2D_DESC td; g_eyeBinds[i].t->GetDesc(&td);
                        LOG("dlss census: eye render binds %s %p fmt %d bind 0x%x %d times%s", g_eyeBinds[i].depth ? "depth" : "colour", (void*)g_eyeBinds[i].t,
                            (int)td.Format, td.BindFlags, g_eyeBinds[i].n, g_eyeBinds[i].t == g_eyeDepthTex ? " (the eye depth target)" : g_eyeBinds[i].t == g_eyeTex ? " (the eye colour target)" : "");
                        if (g_eyeBinds[i].depth && g_eyeBinds[i].n > bestN) { bestN = g_eyeBinds[i].n; best = g_eyeBinds[i].t; }
                    }
                    {   // the engine's linear depth (R32F colour target, "Linear depth" pass): the depth buffer itself ends up cleared
                        ID3D10Texture2D* lin = nullptr; int ln = 0;
                        for (int i = 0; i < g_nEyeBinds; ++i) if (!g_eyeBinds[i].depth) { D3D10_TEXTURE2D_DESC td; g_eyeBinds[i].t->GetDesc(&td);
                            if ((td.Format == DXGI_FORMAT_R32_FLOAT || td.Format == DXGI_FORMAT_R16_FLOAT) && (td.BindFlags & D3D10_BIND_SHADER_RESOURCE) && g_eyeBinds[i].n > ln) { ln = g_eyeBinds[i].n; lin = g_eyeBinds[i].t; } }
                        if (lin) { LOG("dlss: linear depth candidate %p", (void*)lin); dlssfc2::SetLinearDepth(lin); lin->AddRef(); if (g_eyeLinTex) g_eyeLinTex->Release(); g_eyeLinTex = lin; }
                    }
                    if (findPipelineDepth && best && best != g_eyeDepthTex) { LOG("dlss: using the depth buffer the eye render binds most (%p) instead of %p", (void*)best, (void*)g_eyeDepthTex); best->AddRef(); if (g_eyeDepthTex) g_eyeDepthTex->Release(); g_eyeDepthTex = best; }
                    for (int i = 0; i < g_nEyeBinds; ++i) g_eyeBinds[i].t->Release();
                    g_nEyeBinds = 0;
                }
                if(haveEyeScope && physical_scope_scene::Draw(eyeScopeLens,*physicalProfile,g_physicalScopeToken,
                    physicalMagnification,physicalSourceTan,rc,pos,dir,frame.worldScale)) physicalDrawn|=1u<<e;
                if(fitRoom && arms::FitBodyHasWorldDepth(frame.bodyOwner.graphics)
                    && fit_room_walls::Draw(v,rtan[e],g_fitRoomCenter,frame,F<float>(rc,cam::Far)))
                    xr::FitRoomEyeReady(fv.displayTime,e);
                if(e==0 && volumeActive)volumePanel=RadioVolumePanel(frame,true,radioButtonsPanel,radioTogglePanel,radioTitlePanel);
                if(gpsActive) {
                    fc2vr::tracking::BodyPose seat{};
                    if(controls::VehicleMode()==1) {
                        const auto poses=arms::ReadBodyPoses();
                        seat=poses.MatchCamera(frame.nativeOrigin,NowMs());
                        if(!seat.valid) seat=poses.Select(g_cfg.vehicleViewPrev!=0);
                    }
                    gpsCount=arms::GpsPursuitMarkers(seat,gpsMarkers,16,e==g_uiPrimary,gpsCapture ? e : -1);
                }
                const auto captureGpsEye=[&](const char* stage) {
                    char name[64];
                    snprintf(name,sizeof name,"cap_gps_f%u_%c_%s.bmp",g_frame,e ? 'R' : 'L',stage);
                    SaveTexBmp(g_eyeTex,name,1);
                };
                if(gpsCapture) {
                    captureGpsEye("before");
                    LOG("GPS pursuit: capture frame=%u eye=%d tracking=%d markers=%u",g_frame,e,gpsActive,gpsCount);
                }
                const auto mapStatus=mapStatusActive && g_eyeLinTex ? MapStatusPanels(frame,fv) : wrist_ammo::MapPanels{};
                if(wristVisible || radioTogglePanel.width>0 || gpsCount || mapStatus.Visible())
                    wrist_ammo::Draw(wristPanel,grenadePanel,volumePanel,radioButtonsPanel,radioTogglePanel,radioTitlePanel,
                        watchPanel,mapStatus,gpsMarkers,gpsCount,&F<float>(rc,cam::ViewProj),pos,dir,F<float>(rc,cam::Far),e);
                if(gpsCapture) captureGpsEye("after");
                if(reloadPropCount)reload_round_draw::Draw(eyeProps,reloadPropCount,&F<float>(rc,cam::ViewProj),
                    pos,dir,F<float>(rc,cam::Far),g_reloadSun,g_frame);
                if (afwOn) { float gr[2][6]; GripsGame(frame, gr); afw::Store(g_dev10, e, g_eyeTex, g_eyeLinTex, vpCur, F<float>(rc, cam::Near), F<float>(rc, cam::Far), g_frame, gr); }
                bool colorWritten=false;
                if (dlssOn) {
                    colorWritten=dlssfc2::PrepareEye10(g_dev10, e, g_eyeDepthTex, g_eyeTex, vpCur, havePrev ? s_vpPrev[e] : nullptr, g_nearMaxDepth, jx, jy, F<float>(rc, cam::Near), F<float>(rc, cam::Far), rtan[e],deck);
                    memcpy(s_vpPrev[e], vpCur, sizeof vpCur); s_posPrev[e] = pos; s_prevFrame[e] = g_frame;
                }
                if (g_capState == 2) TraceMark(e ? "eye1 dispatch end" : "eye0 dispatch end");
                if (g_capState == 2 && e == 0) { SaveTexBmp(g_eyeTex, "cap_eye0.bmp", 4); if (xr::HudTexture()) { SaveTexBmp(xr::HudTexture(), "cap_hud.bmp", 4); SaveTexBmp(xr::HudTexture(), "cap_hudalpha.bmp", 4); } if (xr::ReticleTexture()) { SaveTexBmp(xr::ReticleTexture(), "cap_ret.bmp", 4); SaveTexBmp(xr::ReticleTexture(), "cap_retalpha.bmp", 4); }
                }
                if (e == 0 && g_snapAt > 0 && NowMs() >= g_snapAt) {   // v228 test: where the game's messages are drawn
                    g_snapAt = 0; g_snapLast = NowMs(); ++g_snaps;
                    char nm[48]; snprintf(nm, 48, "snap%d_eye0.bmp", g_snaps); SaveTexBmp(g_eyeTex, nm, 5);
                    if (xr::HudTexture()) { snprintf(nm, 48, "snap%d_hud.bmp", g_snaps); SaveTexBmp(xr::HudTexture(), nm, 5); snprintf(nm, 48, "snap%d_hudalpha.bmp", g_snaps); SaveTexBmp(xr::HudTexture(), nm, 5); }
                    LOG("HUD snapshot %d (action map %s)", g_snaps, controls::NormalControls() ? "default" : controls::LoadingControls() ? "locked" : "other");
                }
                perf::GpuMark(e ? perf::G_EYE1 : perf::G_EYE0);
                perf::SetPhase(perf::P_HOOKMISC);
                double tR = NowMs(); (e ? g_prof.eye1 : g_prof.eye0) += tR - tE0;
                if (!colorWritten) xr::CopyEye(e, g_eyeTex, !dlssOn && !afwOn && !g_scopeFrame);
                g_prof.copies += NowMs() - tR;
            } else {
                o_RenderViewport(self, edx, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13);
                arms::EndPresentationEye();
                ID3D10Texture2D* cur = AcquireBackbuffer();
                if (cur) { xr::CopyEye(e, cur); cur->Release(); }
            }
            VehicleTrace(frame,e ? 4 : 2);
        }
        // PrepareEye10 can choose plain guide textures during this very frame.
        if(physicalWeapon) {
            if((physicalDrawn & alignedEyes) && controls::NormalControls()) {
                const V3 direction=Norm(frame.gameplay.Direction(frame.game.ReferenceDirection(physicalLens.forward)));
                const float d[3]={direction.x,direction.y,direction.z};
                const V3 scopeOrigin=frame.gameplay.Position(frame.game.ReferencePosition(physical_scope_scene::Surface(physicalLens,*physicalProfile)));
                arms::SetPhysicalScopeRay(d,physicalLens.context,scopeOrigin);
            } else arms::ClearPhysicalScopeRay();
            if(physicalCaptureAttempt) {
                if(physicalDrawn) g_opticalFailures=0;
                else ++g_opticalFailures;
                if(g_opticalFailures>=3) {
                    g_physicalScopeFault=true;arms::EnablePhysicalScopes(false);arms::ClearScopeRay();
                    LOG("physical scopes: persistent capture/depth resource failure; restored native scope path for this session");
                }
            }
            static uint32_t loggedKey=0;static unsigned loggedStatus=~0u,logs=0;static uint64_t loggedAt=0;
            const unsigned status=(physicalLens.key?1u:0u)|(g_physicalScopeStored?2u:0u)|(physicalDrawn<<2);
            const uint64_t now=GetTickCount64();
            if(logs<80 && (loggedKey!=physicalProfile->key || (status!=loggedStatus && now-loggedAt>1000))) {
                LOG("physical scopes: key=%08x lens=%d scene=%d eyes=%u magnification=%.3f captureTan=%.5f depth=%d",
                    physicalProfile->key,physicalLens.key!=0,g_physicalScopeStored,physicalDrawn,physicalMagnification,
                    physicalSourceTan,g_eyeLinTex!=nullptr);
                loggedKey=physicalProfile->key;loggedStatus=status;loggedAt=now;++logs;
            }
        }
        xr::SetPlainSharing((dlssOn && !dlssfc2::GuidesHandover()) || afwOn);
        for (int e = 0; e < 2; ++e) if (afwSkip[e]) {   // the held eye: rebuilt from its own last image and the fresh eye's
            double tA = NowMs();
            ID3D10Texture2D* heldColor = nullptr;
            if (dlssOn && dlssfc2::Active()) { xr::WaitEyeCopies(); heldColor = xr::EyeTexture10(e); }   // its last DLSS result
            float gr[2][6]; GripsGame(frame, gr);
            ID3D10Texture2D* t = afw::Rebuild(g_dev10, e, 1 - e, afwTarget[e], heldColor, gr);
            if (t) xr::CopyEye(e, t);   // else the eye keeps its last image
            (e ? g_prof.eye1 : g_prof.eye0) += NowMs() - tA;
        }
        g_eyeCam = nullptr; g_uiPrimary = 0;
        {   // v228: the lowered top strip only in gameplay - not the main menu, loading screens or the pause menu
            static bool inGame = false; static double normSince = -1; float pp[3], hd = 0; const double tn = NowMs();
            const bool loadPic = tn - g_loadPicMs < 3000.0;
            if (!controls::NormalControls()) normSince = -1; else if (normSince < 0) normSince = tn;
            // quitting to the main menu passes the pause menu; a loading screen shows its picture and the default controls
            // come up ~1 s before it fades - so gameplay only after 2.5 s of default controls
            if (!arms::PlayerState(pp, &hd) || controls::MenuControls() || loadPic) inGame = false;
            else if (normSince >= 0 && tn - normSince > 2500.0) inGame = true;
            g_snapGame = inGame && !controls::MenuControls();
            xr::SetHudTopBandOn(g_snapGame && !g_cfg.worldPanels);
        }
        if (g_cfg.uiMode == 2 && g_uiLayerFresh) {
            g_uiLayerFresh = false;
            const XrFovf& f0 = realFov0;
            const bool loading=g_loadingPresentation.Active(controls::LoadingControls());
            const bool menu=loading || controls::MenuControls() || notebook::MenuVisibleForCapture();
            const float D=native_notice::GameplayDistance(g_cfg.hudDistance,menu);
            float w = D * (tanf(f0.angleRight) - tanf(f0.angleLeft)) * g_cfg.uiScale * g_cfg.hudScale;
            if (controls::MenuControls()) w *= g_cfg.pauseMenuScale;   // the in-game pause menu panel
            XrPosef hp; hp.orientation = { 0, 0, 0, 1 }; hp.position = { 0, g_cfg.uiHeadY, -D };
            if (g_cfg.worldPanels || loading) {
                hp=loading ? xr::LoadingPanelPose(fv,g_cfg.menuDistance) : menu ? xr::FixedPanelPose(fv,2,g_cfg.menuDistance,g_cfg.uiHeadY)
                        : xr::HeadFacingHudPose(fv,D,g_cfg.uiHeadY);
                w=menu ? g_cfg.menuWidth : 2.0f*D*tanf(g_cfg.hudFov*.5f*3.14159265f/180.0f);
            }
            const bool fallback=!menu && g_promptPass.NeedsOffer()
                && arms::InteractionOffered(fc2vr::prompt::FallbackDelayMs) && !arms::VehicleRepairOwnsHands();
            static bool wasFallback=false;
            if(fallback!=wasFallback) {
                DLOG("HUD: interaction fallback %s",fallback?"shown":"withdrawn");
                wasFallback=fallback;
            }
            const bool nativePrompt=g_promptPass.separated && g_promptPass.native;
            if(!menu && (nativePrompt || fallback)) xr::SetInteractionPrompt(D,nativePrompt);
            if(menu || !HideGameplayHud()) xr::SetHudLayer(hp, w, !g_cfg.worldPanels && !loading, (g_cfg.worldPanels || loading) && g_scrH>0 ? (float)g_scrW/g_scrH : 0, menu);
            DealerLegendTick(menu,loading);
        }
        HudTick();
        // The 2D crosshair widget can be absent for a visibly drawn firearm.
        // Use the same equipped owner and fresh shot ray as the VR weapon.
        const bool mortarMode=controls::MortarControls() && arms::MortarPhysicalMode();
        const bool mounted=controls::MountedWeapon();
        const auto drawn=arms::EquippedWeapon();
        const bool firearm=drawn.kind==fc2vr::weapons::Kind::Other && arms::WeaponVisibleForHud()
            && controls::HandPresentationControls() && controls::PhysicalThrowHand()!=1 && !arms::VehicleRepairOwnsHands();
        const bool lookingThroughScope=physicalDrawn && (alignedEyes || controls::SightsUp());
        const bool wantDot=!lookingThroughScope && !flying && poseReady && !frame.mountHandoff && ((g_cfg.reticleDot && !g_cleanHud) || g_liveAlignment)
            && controls::Active() && !controls::MapOpen() && !controls::PhoneOut()
            && !controls::MenuControls() && !controls::LoadingControls();
        if(wantDot) {
            V3 point{};
            bool havePoint=false;
            if(mortarMode || mounted) {
                havePoint=mortarMode ? (g_cfg.reticleDot && arms::MortarAimPoint(point)) : arms::MountedAimPoint(point);
                if(havePoint) point=frame.game.ReferencePosition(point);
            } else if(firearm) {
                float ro[3],rd[3];arms::RayContext ray{};
                havePoint=arms::SightRay(ro,rd,&ray) && uintptr_t(ray.weapon)==drawn.owner;
                if(havePoint) {
                    const float ad=arms::AimDistance();
                    const float distance=ad>0 ? ad : g_cfg.reticleDistance*s;
                    point={ro[0]+rd[0]*distance,ro[1]+rd[1]*distance,ro[2]+rd[2]*distance};
                }
            }
            if(havePoint) {
                const auto mid=(ToV3(fv.views[0].pose.position)+ToV3(fv.views[1].pose.position))*.5f;
                const auto p=frame.LocalPosition(point);
                const auto facing=mid-p;
                const float distance=sqrtf(Dot(facing,facing));
                if(distance>.01f && std::isfinite(distance)) {
                    const auto zq=facing*(1.f/distance);
                    const auto xq=Norm(Cross(fabsf(zq.y)<.99f ? V3{0,1,0} : V3{1,0,0},zq));
                    const XrPosef dot{QuatFromBasis(xq,Cross(zq,xq),zq),{p.x,p.y,p.z}};
                    xr::SetDotLayer(dot,g_cfg.reticleSize*distance/fmaxf(.01f,g_cfg.reticleDistance));
                }
            }
        }
        if (!g_eyeLinTex && !g_cleanHud && poseReady && g_cfg.hideStatusHud
            && (g_cfg.mapClock || g_cfg.mapHealth) && controls::MapOpen() && !controls::MonocularOut())
            MapStatusPanels(frame,fv,true);
        {   // throwing arc (grip + trigger): drawn into both eyes
            static float ap[64][3]; bool land = false, aok = false; float an[3];
            int n = !flying && poseReady ? arms::GetThrowArc(ap, 64, land, an, aok) : 0;
            if (!g_cleanHud && n >= 2) {
                XrVector3f lp[64];
                for (int i = 0; i < n; ++i) {
                    V3 v = frame.LocalPosition({ ap[i][0], ap[i][1], ap[i][2] });
                    lp[i] = { v.x, v.y, v.z };
                }
                V3 nn = frame.LocalDirection({ an[0], an[1], an[2] });
                xr::SetArc(lp, n, land, XrVector3f{ nn.x, nn.y, nn.z }, aok);
            }
        }
        if (g_cfg.uiMode == 2 && g_uiRetFresh) {
            g_uiRetFresh = false;
            const XrFovf& f0 = realFov0;
            V3 ag = Norm(aimGame);
            V3 r{ Dot(ag, gb.R), Dot(ag, gb.U), -Dot(ag, gb.F) };
            V3 aim = Norm(frame.LocalDirection(r));
            V3 zq = aim * -1.0f;
            V3 xq = Norm(Cross(V3{ 0, 1, 0 }, zq)), yq = Cross(zq, xq);
            XrPosef rp; rp.orientation = QuatFromBasis(xq, yq, zq);
            float D = g_cfg.uiDepth;
            rp.position = { ref.origin.x + aim.x * D, ref.origin.y - ref.heightOffset + aim.y * D, ref.origin.z + aim.z * D };
            float frac = 0.3f;
            if(!g_cleanHud && !lookingThroughScope) xr::SetReticleLayer(rp, D * (tanf(f0.angleRight) - tanf(f0.angleLeft)) * g_cfg.uiScale * frac, frac);
        }
        // Gameplay HUD follows physical facing; only menus keep a world anchor.
        if (g_cfg.hudLayer && g_hudRTV && g_hudFresh) {
            g_hudFresh = false;
            V3 ag = Norm(aimGame);
            V3 r{ Dot(ag, gb.R), Dot(ag, gb.U), -Dot(ag, gb.F) };                     // game -> reference frame
            V3 aim = Norm(frame.LocalDirection(r)); // reference -> LOCAL
            V3 zq = aim * -1.0f;                                                           // quad normal faces the viewer
            V3 xq = Norm(Cross(V3{ 0, 1, 0 }, zq)), yq = Cross(zq, xq);
            XrPosef hp; hp.orientation = QuatFromBasis(xq, yq, zq);
            const bool loading=g_loadingPresentation.Active(controls::LoadingControls());
            const bool menu=loading || controls::MenuControls() || notebook::MenuVisibleForCapture();
            const float D=native_notice::GameplayDistance(g_cfg.hudDistance,menu);
            hp.position = { ref.origin.x + aim.x * D, ref.origin.y + aim.y * D, ref.origin.z + aim.z * D };
            if(g_cfg.worldPanels || loading) hp=loading ? xr::LoadingPanelPose(fv,g_cfg.menuDistance) : menu ? xr::FixedPanelPose(fv,2,g_cfg.menuDistance,g_cfg.uiHeadY)
                : xr::HeadFacingHudPose(fv,D,g_cfg.uiHeadY);
            if(menu || !HideGameplayHud()) xr::SetHudLayer(hp, (g_cfg.worldPanels || loading) && menu ? g_cfg.menuWidth : 2.0f * D * tanf(g_cfg.hudFov * 0.5f * 3.14159265f / 180.0f), false, (g_cfg.worldPanels || loading) && g_scrH>0 ? (float)g_scrW/g_scrH : 0, menu);
            DealerLegendTick(menu,loading);
        }
        RestoreCam(rc, rsave);
        RestoreCam(cc, csave);
        if (g_eyeTex && !HideDesktopMirror()) {   // desktop mirror: centred crop of the right eye (the HUD is drawn on top afterwards)
            D3D10_TEXTURE2D_DESC ed, bd; g_eyeTex->GetDesc(&ed);
            ID3D10Texture2D* cur = AcquireBackbuffer(&bd);
            if (cur) {
                UINT cw = ed.Width < bd.Width ? ed.Width : bd.Width, ch = ed.Height < bd.Height ? ed.Height : bd.Height;
                D3D10_BOX box{ (ed.Width - cw) / 2, (ed.Height - ch) / 2, 0, (ed.Width - cw) / 2 + cw, (ed.Height - ch) / 2 + ch, 1 };
                if (bd.SampleDesc.Count == 1) g_dev10->CopySubresourceRegion(cur, 0, (bd.Width - cw) / 2, (bd.Height - ch) / 2, 0, g_eyeTex, 0, &box);
                cur->Release();
            }
        }
        eyes = true;
    } else {
        o_RenderViewport(self, edx, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13);
    }
    if ((poseReady || visualHands) && g_frame % 90 == 0) {
        arms::FrameUsage use;
        if (arms::ReadFrameUsage(use)) DLOG("pose use shared-camera-1 published=%llu eyes=%d scope=%d renderThread=%lu appliedValid=%d applied=%llu appliedCalls=%u applyThread=%u interactionValid=%d interaction=%llu interactionCalls=%u interactionThread=%u",
            (unsigned long long)frame.sequence, eyes, g_scopeFrame, GetCurrentThreadId(), use.haveApplied,
            (unsigned long long)use.appliedSequence, use.appliedCalls, use.appliedThread, use.haveInteraction,
            (unsigned long long)use.interactionSequence, use.interactionCalls, use.interactionThread);
    }
    double tEnd0 = NowMs();
    // A VP frame without eyes (loading, save thumbnails, ...) would otherwise be an empty (black) frame: show the flat
    // screen instead, ended at Present once the backbuffer is complete.
    if (begun && !eyes && !g_scopeFrame) { g_screenFrame = true; g_screenNativeLoading=false; g_screenFv = fv; }
    hang::Mark("xrEndFrame"); if (begun && !g_scopeFrame && !g_screenFrame) xr::EndFrame(fv, eyes,g_loadingPresentation.Active(controls::LoadingControls()),frame.mountCover); hang::Mark("VP: after EndFrame");   // scope/screen frames end at Present
    g_vpEyes = eyes;
    const double endTime=NowMs();
    g_prof.end += endTime - tEnd0;
    if(g_diagLog) diag::BargePace(eyes && deck.Visible(),deck.epoch,endTime,g_prof.eye0+g_prof.eye1-eyesBefore);
    if (eyes) { g_profArmed = true; if (++g_prof.n >= 90) ProfReport(); }
    g_eyesThisFrame = begun;
    g_tHookEnd = NowMs();
    perf::SetPhase(perf::P_RFPOST);
    Trace("VP<");
    if(g_frame==900 && road_vertex::enabled && !road_vertex::applied.load())
        LOG("road vertex fix: no matched road shader yet");
    if ((++g_frame % 900) == 1) {
        LOG("frame %u: xr running=%d eyes=%d valid=%d position=%d tracked=%d localHeadTracked=%d visualHands=%d reference=%d pending=%d loading=%d menu=%d sizeOk=%d shouldRender=%d stereo=%d scope=%d",
            g_frame,xr::SessionRunning(),eyes,fv.valid,fv.positionValid,fv.poseTracked,fv.localHeadTracked,visualHands,g_ref.valid,g_loadingReference.Pending(),
            loadingReference,controls::MenuControls(),sizeOk,fv.shouldRender,g_stereoOn,showScopePanel);
        // Walking the full 32-bit address space can consume an entire VR frame.
        if (g_diagLog) LogVA("frame");
    }
    inside = false;
}

static XrPosef MenuPose() {
    XrPosef qp{}; qp.orientation.w = 1.0f;
    qp.position = { 0.0f, 0.0f, -g_cfg.menuDistance };
    if (g_ref.valid) {
        V3 f = g_ref.fwdH; float dist = g_cfg.menuDistance;
        qp.position = { g_ref.pos.x + f.x * dist, g_ref.pos.y, g_ref.pos.z + f.z * dist };
        float a = atan2f(-f.x, -f.z);
        qp.orientation = { 0.0f, sinf(a * 0.5f), 0.0f, cosf(a * 0.5f) };
    }
    return qp;
}
static void __fastcall Hook_Present(void* self, void* edx, int a1) {
    dxdiag_startup::Finish();
    if (xr::SessionRunning()) vr_startup::Started();
    else if (xr::Ready()) vr_startup::Waiting(12000);   // the runtime is there, but the headset isn't worn or connected
    if(g_diagLog) fc2vr::audio_diag::Tick();
    hang::Beat(); hang::Mark("present");
    if(freecam::Enabled()) {
        freecam_safety::RetryRestore();
        if(freecam::FlightOwnsInput()) {
            DWORD foregroundPid=0;
            GetWindowThreadProcessId(GetForegroundWindow(),&foregroundPid);
            if(!g_vpThisPresent || !xr::SessionRunning() || !FreecamTrackingCurrent() ||
               !FreecamSceneAllowed() || foregroundPid!=GetCurrentProcessId())
                StopFreecam("lost gameplay, focus or tracking");
        }
    }
    if(!g_vpThisPresent) ApplyNotebookRenderSettings();
    cbcap::Present(g_dir);
    {
        static int logged = 0; static uintptr_t lastSc = 0; static int changes = 0;
        uint8_t* drv = (uint8_t*)self;
        uintptr_t sc = *(uintptr_t*)(drv + 0x40), cur = *(uintptr_t*)(drv + 0x78);
        if (sc != lastSc) ++changes;
        if (logged < 12 || (sc != lastSc && changes % 50 == 0)) {
            ++logged;
            char cls[64] = "", cls2[64] = "", title[64] = "";
            if (a1) { GetClassNameA((HWND)(uintptr_t)a1, cls, 64); GetWindowTextA((HWND)(uintptr_t)a1, title, 64); }
            if (cur) GetClassNameA((HWND)cur, cls2, 64);
            RECT rc{}; if (a1) GetClientRect((HWND)(uintptr_t)a1, &rc);
            LogWrite("PRESENT target=%08x(%s '%s' client %ldx%ld) stored=%08x(%s) swapchain=%08x changes=%d",
                     (unsigned)a1, cls, title, rc.right, rc.bottom, (unsigned)cur, cls2, (unsigned)sc, changes);
        }
        lastSc = sc;
        // v226: the game's window must keep the client size it asked for (the backbuffer). Maximized or stretched, the
        // game's size check fails every frame and fires its window-resized event: every tree's render data is rebuilt
        // each frame (~6 ms) and the quality settings are applied again (shadow map size reset). Put the window back.
        static int bad = 0, fixes = 0; static ULONGLONG nextChk = 0; ULONGLONG nowT = GetTickCount64();
        if (a1 && nowT >= nextChk) {
            nextChk = nowT + 1000;
            HWND hw = (HWND)(uintptr_t)a1;
            if(xr::Ready())WatchGameMouse(hw);
            RECT rc{}; GetClientRect(hw, &rc);
            int bw = *(int*)(drv + 0x4C), bh = *(int*)(drv + 0x50);
            bool sane = bw >= 320 && bh >= 200 && bw <= 16384 && bh <= 16384;
            if (sane && (rc.right != bw || rc.bottom != bh) && !IsIconic(hw)) {
                if (++bad >= 3 && fixes < 10) {
                    ++fixes; bad = 0;
                    if (IsZoomed(hw)) ShowWindowAsync(hw, SW_RESTORE);
                    RECT w{ 0, 0, bw, bh }; DWORD st = (DWORD)GetWindowLongA(hw, GWL_STYLE), ex = (DWORD)GetWindowLongA(hw, GWL_EXSTYLE);
                    AdjustWindowRectEx(&w, st, FALSE, ex);
                    SetWindowPos(hw, nullptr, 0, 0, w.right - w.left, w.bottom - w.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
                    LOG("window: client %ldx%ld but the game renders %dx%d (%s) - window put back to the game's size", rc.right, rc.bottom, bw, bh, IsZoomed(hw) ? "maximized" : "resized");
                }
            } else bad = 0;
        }
    }
    // Frames without a 3D gameplay view (menus, loading, map screens) are shown as a virtual screen.
    if (g_scopeFrame) {
        g_scopeFrame = false;
        ID3D10Texture2D* bb = AcquireBackbuffer();
        if (g_cfg.scopeRound && g_cfg.uiMode == 2) {
            // round window over a square centre crop; the game's own scope reticle (its UI, centre crop) on top;
            // the ammo counter (lower right of the game screen) inside the window, lower right
            float side = (float)(g_scrW < g_scrH ? g_scrW : g_scrH);
            float rc[4] = { (g_scrW - side) * 0.5f, (g_scrH - side) * 0.5f, side, side };
            float ra[4] = { g_scrW * g_cfg.scopeHudX, g_scrH * g_cfg.scopeHudY, g_scrW * (1.0f - g_cfg.scopeHudX), g_scrH * (1.0f - g_cfg.scopeHudY) };
            float W = g_cfg.scopeWidth * g_cfg.scopeRoundSize;
            V3 xr_ = QRot(g_scopePose.orientation, { 1, 0, 0 }), yr_ = QRot(g_scopePose.orientation, { 0, 1, 0 }), zr_ = QRot(g_scopePose.orientation, { 0, 0, 1 });
            float hw = (g_cleanHud || g_cfg.hideStatusHud) ? 0.0f : W * g_cfg.scopeAmmoSize;
            V3 c = ToV3(g_scopePose.position) + xr_ * (W * g_cfg.scopeAmmoX) + yr_ * (W * g_cfg.scopeAmmoY) + zr_ * 0.002f;
            XrPosef hp = g_scopePose; hp.position = { c.x, c.y, c.z };
            ID3D10Texture2D* src = bb; bool resolved = false;
            bool own = hw>0 && g_cfg.scopeAmmoOwn && g_hudAmmoSeq > 0;
            if (own) { static LONG drawn = -1; if (drawn != g_hudAmmoSeq) { drawn = g_hudAmmoSeq; DrawAmmo(g_hudClip, g_hudPouch); } }
            if (!own && g_scopePreValid && bb && g_scopePre && g_scopeComp) {
                D3D10_TEXTURE2D_DESC bd, pd; bb->GetDesc(&bd); g_scopePre->GetDesc(&pd);
                ID3D10Texture2D* from = bb;
                if (bd.SampleDesc.Count > 1) {
                    if (!g_scopeBbTmp) { D3D10_TEXTURE2D_DESC td = bd; td.SampleDesc.Count = 1; td.SampleDesc.Quality = 0; td.BindFlags = D3D10_BIND_SHADER_RESOURCE; td.MiscFlags = 0; td.CPUAccessFlags = 0; td.Usage = D3D10_USAGE_DEFAULT;
                        if (FAILED(g_dev10->CreateTexture2D(&td, nullptr, &g_scopeBbTmp))) g_scopeBbTmp = nullptr; }
                    if (g_scopeBbTmp) g_dev10->ResolveSubresource(g_scopeBbTmp, 0, bb, 0, bd.Format);
                    from = g_scopeBbTmp;
                }
                if (from && bd.Width == pd.Width && bd.Height == pd.Height && TypelessFamily10(bd.Format) == TypelessFamily10(pd.Format)) {
                    g_dev10->CopyResource(g_scopeComp, g_scopePre);
                    D3D10_BOX box{ (UINT)ra[0], (UINT)ra[1], 0, (UINT)(ra[0] + ra[2]), (UINT)(ra[1] + ra[3]), 1 };
                    if (box.right > bd.Width) box.right = bd.Width; if (box.bottom > bd.Height) box.bottom = bd.Height;
                    if (box.right > box.left && box.bottom > box.top) ScopeAmmoKey(from, box);
                    src = g_scopeComp; resolved = true;
                } else { static bool warned = false; if (!warned) { warned = true; LOG("scope: kept scene not usable (bb %ux%u fmt %d, scene fmt %d)", bd.Width, bd.Height, (int)bd.Format, (int)pd.Format); } }
            }
            g_scopePreValid = false;
            const bool monoView = controls::MonocularOut();   // v214: the monocular's own window (its targeting ring, no crosshair / ammo)
            if (monoView && g_scopePre) { src = g_scopePre; resolved = true;
                D3D10_TEXTURE2D_DESC bd2{}, pd2{}; if (bb) bb->GetDesc(&bd2); g_scopePre->GetDesc(&pd2);
                if (bb && TypelessFamily10(bd2.Format) != TypelessFamily10(pd2.Format)) {
                    ID3D10Texture2D* c = ConvertScene(g_scopePre, bd2.Format);
                    if (c) src = c; else src = bb;   // no conversion: at least the finished frame, not a black window
                }
            }   // v215: the scene before the UI (no tutorial / button prompts); the ring is the monocular's own lens
            xr::SetMonoTarget(monoView && arms::MonoTarget());
            {   static double nextDiag = 0; static int nDiag = 0;   // v231: is the kept scene black before it reaches the scope layer?
                if (monoView && nDiag < 8 && NowMs() > nextDiag) { nextDiag = NowMs() + 3000.0; ++nDiag;
                    D3D10_TEXTURE2D_DESC sd{}; if (src) src->GetDesc(&sd);
                    LOG("monocular view: scene %p %ux%u fmt %d, centre brightness %.4f (backbuffer %.4f), dlss upscale %d", (void*)src, sd.Width, sd.Height, (int)sd.Format, CentreLuma(src), CentreLuma(bb), g_upscale ? 1 : 0); } }
            xr::EndFrameScope(g_scopeFv, src, g_scopePose, W, (g_cfg.scopeGameReticle && !monoView) ? rc : nullptr, ra, hp, hw, resolved, own && !monoView, monoView);
        } else xr::EndFrameScreen(g_scopeFv, bb, g_scopePose, g_cfg.scopeWidth);
        if (bb) bb->Release();
        PathNote('Z');
    } else if (g_screenFrame) {
        g_screenFrame = false;
        D3D10_TEXTURE2D_DESC d{};
        ID3D10Texture2D* bb = AcquireBackbuffer(&d);
        // Preserve the decision made for this begun frame even if native Hide
        // ran while its commands were rendering. The next frame is gameplay.
        const bool loading=g_screenNativeLoading || NativeLoadingOwner() || g_loadingPresentation.Active(controls::LoadingControls());
        g_screenNativeLoading=false;
        XrPosef qp = loading ? xr::LoadingPanelPose(g_screenFv,g_cfg.menuDistance) : g_cfg.worldPanels ? xr::FixedPanelPose(g_screenFv,0,g_cfg.menuDistance) : MenuPose();
        xr::EndFrameScreen(g_screenFv, (bb && d.Width == g_scrW && d.Height == g_scrH) ? bb : nullptr, qp, g_cfg.menuWidth,loading,true);
        if (bb) bb->Release();
        PathNote('Q');
    } else if (g_eyesThisFrame && g_vpEyes) {
        PathNote('E');
    } else if (g_cfg.enable && xr::Ready()) {
        xr::PollEvents();
        if (!g_eyesThisFrame) {
            D3D10_TEXTURE2D_DESC d;
            ID3D10Texture2D* bb = AcquireBackbuffer(&d);
            if (bb) {
                if (d.Width == g_scrW && d.Height == g_scrH) {
                    // Menus/loading: a flat screen MenuDistance ahead of the recentered facing direction, at head height.
                    XrPosef qp{}; qp.orientation.w = 1.0f;
                    const XrPosef* pp = &qp;
                    qp.position = { 0.0f, 0.0f, -g_cfg.menuDistance };   // before the first recenter: ahead of the runtime origin
                    if (g_ref.valid) {
                        V3 f = g_ref.fwdH; float dist = g_cfg.menuDistance;
                        qp.position = { g_ref.pos.x + f.x * dist, g_ref.pos.y, g_ref.pos.z + f.z * dist };
                        float a = atan2f(-f.x, -f.z);
                        qp.orientation = { 0.0f, sinf(a * 0.5f), 0.0f, cosf(a * 0.5f) };
                    }
                    const bool loading=NativeLoadingOwner() || g_loadingPresentation.Active(controls::LoadingControls());
                    xr::SubmitScreen(bb, g_cfg.worldPanels || loading ? nullptr : pp, g_cfg.menuWidth,g_cfg.menuDistance,loading);
                    PathNote('S');
                } else PathNote('x');
                bb->Release();
            } else PathNote('-');
        }
    }
    ObserveLoadingReference(NativeLoadingOwner()!=0 || g_loadingPresentation.Active(controls::LoadingControls()));
    g_eyesThisFrame = false; g_vpThisPresent = false; g_loadingPresentation.Presented();
    TreeParkAge();
    if (g_cfg.enable == 2 && g_haveDevice) {
        static double last = 0; static int n = 0; double now = NowMs();
        if (last > 0 && ++n >= 300) {
            {   // v234 test 59: CPU-busy time of the render thread in RenderFrame (thread cycles; TSC rate measured against QPC),
                // and the whole process's CPU time per frame (all threads, e.g. DXVK's worker threads), to tell CPU work from waiting
                static uint64_t tsc0 = 0; static double q0 = 0; static ULONGLONG proc0 = 0;
                uint64_t tsc = __rdtsc(); FILETIME c, e, k, u; GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u);
                ULONGLONG proc = ((ULONGLONG)k.dwHighDateTime << 32 | k.dwLowDateTime) + ((ULONGLONG)u.dwHighDateTime << 32 | u.dwLowDateTime);
                if (tsc0 && now > q0) {
                    const double tscPerMs = (double)(tsc - tsc0) / (now - q0);
                    DLOG("FLAT CPU avg %d frames: render thread busy in RenderFrame %.2f ms (of %.2f ms) | whole process CPU %.2f ms per frame (%.1f cores busy) | %s",
                        n, g_rfCycles / tscPerMs / n, g_rfMs / n, (proc - proc0) / 10000.0 / n, (proc - proc0) / 10000.0 / (now - last), g_dxvkOn ? "DXVK" : "native D3D10");
                }
                tsc0 = tsc; q0 = now; proc0 = proc; g_rfCycles = 0;
            }
            LOG("FLAT avg %d frames: frame=%.2f ms renderFrame=%.2f ms | bufCreates=%ld (%.1f MB) treeMakes=%ld (%.2f ms/frame) cacheHits=%ld parked=%ld freed=%ld resets=%ld", n, (now - last) / n, g_rfMs / n, g_bufCreates, g_bufBytes / 1048576.0, g_treeMakes, g_treeMakeMs / n, g_treeCacheHits, g_treeParked, g_treeFreed);
            g_treeMakeMs = 0; g_rfMs = 0;
            g_treeParked = g_treeFreed = 0;
            InterlockedExchange(&g_bufCreates, 0); g_bufBytes = 0; g_treeMakes = 0; g_treeCacheHits = 0; n = 0; last = now;
        } else if (last == 0) last = now;
    }
    double tp = NowMs();
    if (g_tRFEnd > 0) g_sec.mid += tp - g_tRFEnd;
    bool capEnding = false;
    if (g_capState == 2) {
        TraceMark("present begin"); capEnding = true;
        ID3D10Texture2D* bb = AcquireBackbuffer();
        if (bb) { SaveTexBmp(bb, "cap_backbuffer.bmp", 2); bb->Release(); }
        g_capCollect = false;
        for (int i = 0; i < g_nCapRTs; ++i) {   // every render target drawn into during the captured frame
            D3D10_TEXTURE2D_DESC td; g_capRTs[i]->GetDesc(&td);
            char nm[64]; snprintf(nm, sizeof nm, "cap_rt%02d_%ux%u_f%d.bmp", i, td.Width, td.Height, (int)td.Format);
            LOG("capture: rt%02d = tex %p %ux%u fmt=%d", i, (void*)g_capRTs[i], td.Width, td.Height, (int)td.Format);
            if (td.Format == DXGI_FORMAT_R16G16B16A16_FLOAT || td.Format == DXGI_FORMAT_R32G32B32A32_FLOAT || td.Format == DXGI_FORMAT_R8G8B8A8_UNORM || td.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || td.Format == DXGI_FORMAT_B8G8R8A8_UNORM || td.Format == DXGI_FORMAT_R8G8B8A8_TYPELESS)
                SaveTexBmp(g_capRTs[i], nm, (int)((td.Width + 767) / 768));
            g_capRTs[i]->Release();
        }
        g_nCapRTs = 0;
        LOG("capture: done (eyes this frame=%d)", g_eyesThisFrame);
        g_capState = 0;
    }
    if (g_capState == 1) { g_capState = 2; g_traceDraws = true; g_drawSeq = 0; g_curRT = 0; g_nSeenSrv = 0; g_nCapRTs = 0; g_capCollect = true; LogWrite("capture: whole-frame draw trace begins after this present"); }
    perf::GpuMark(perf::G_PRESENT);
    perf::SetPhase(perf::P_PRESENT);
    Trace("PRES>");
    // v234: the desktop window never waits for the monitor (the game's VSync / a driver override would pace the VR loop
    // against the monitor's refresh): the graphics object's sync interval (+0x8C, passed to IDXGISwapChain::Present)
    if (g_cfg.noDesktopVsync && self && !IsBadWritePtr((uint8_t*)self + 0x8C, 4)) {
        uint32_t& si = *(uint32_t*)((uint8_t*)self + 0x8C);
        if (si != 0) { static int nl = 0; if (nl++ < 2) LOG("present: desktop VSync was %u - turned off (the headset sets the pace)", si); si = 0; }
    }
    if (HideDesktopMirror() && g_dev10) {
        // All XR screen/scope copies and diagnostic snapshots above must finish
        // consuming this image first. Keep the native Present wrapper: its tail
        // retires engine resources and its error path handles device recovery.
        ID3D10Texture2D* bb = AcquireBackbuffer();
        if (bb) {
            HRESULT hr = desktop_mirror::Clear(g_dev10, bb);
            bb->Release();
            static bool warned = false;
            if (FAILED(hr) && !warned) {
                warned = true;
                LOG("desktop mirror: could not blank desktop (0x%08X)", (unsigned)hr);
            }
        }
    }
    o_Present(self, edx, a1);
    if (capEnding) { TraceMark("present end"); g_traceDraws = false; }
    Trace("PRES<");
    if (g_traceLeft > 0) --g_traceLeft;
    { static int armedFrames = 0; if (g_profArmed && ++armedFrames == 900) g_traceLeft = 4; }
    perf::SetPhase(perf::P_SIM);
    perf::GpuMark(perf::G_FRAME);
    g_tPresentEnd = NowMs();
    g_prof.present += g_tPresentEnd - tp;
    g_sec.present += g_tPresentEnd - tp;
    if (g_profArmed && ++g_sec.n >= 90) { SecReport(); if (g_cfg.profile) perf::Report(); }
}


// ---- driver Reset/resize (0x104204A0, __thiscall 7 args, ret 0x1c). A window "resized" event fires it; it then
// unconditionally calls ResizeTarget + ResizeBuffers + rebuilds the backbuffer RTV (GPU flush). When the window
// cannot take the requested size (clamped by the desktop), ResizeTarget re-fires the event every frame -> stall loop.
// Skip calls that would not change anything.
typedef void (__fastcall *DrvReset_t)(void*, void*, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
static DrvReset_t o_DrvReset = nullptr;
static void __fastcall Hook_DrvReset(void* self, void* edx, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4,
                                     uint32_t a5, uint32_t a6, uint32_t a7) {
    uint8_t* d = (uint8_t*)self;
    uint32_t sc = *(uint32_t*)(d + 0x40), cw = *(uint32_t*)(d + 0x4c), ch = *(uint32_t*)(d + 0x50);
    uint32_t f68 = *(uint32_t*)(d + 0x68), f6c = *(uint32_t*)(d + 0x6c);
    uint32_t a6e = a6 ? a6 : 1;
    bool same = sc && a1 == cw && a2 == ch && a7 == f6c && a6e == f68;
    static int logged = 0;
    LONG n = InterlockedIncrement(same ? &g_resetSkips : &g_resetCalls);
    if (logged < 20 || (n % 300) == 0) {
        ++logged;
        LogWrite("DrvReset(%u x %u, a3=%u a4=%u a6=%u a7=%u) cur=%ux%u f68=%u f6c=%u -> %s (skips=%ld calls=%ld)",
                 a1, a2, a3, a4, a6, a7, cw, ch, f68, f6c, same ? "SKIP" : "pass", g_resetSkips, g_resetCalls);
    }
    if (same && g_cfg.skipRedundantReset) return;
    g_opticalDeviceReset.store(true);
    o_DrvReset(self, edx, a1, a2, a3, a4, a5, a6, a7);
}

// ---- tree (vegetation) LOD parameter check 0x10399C90 (__thiscall, no args). When either of two
// config floats (cfg+0x6A4, cfg+0x7D8; cfg = *(this+0x18)) differs from the cached copy (this+0x420/+0x424)
// it rebuilds the render data of EVERY tree type (~400 D3D10 buffers). Diagnose and optionally suppress.
typedef void (__fastcall *TreeLod_t)(void*);
static TreeLod_t o_TreeLod = nullptr;
static void __fastcall Hook_TreeLod(void* self) {
    uint8_t* t = (uint8_t*)self;
    uint8_t* cfg = *(uint8_t**)(t + 0x18);
    float c0 = *(float*)(t + 0x420), c1 = *(float*)(t + 0x424);
    float n0 = cfg ? *(float*)(cfg + 0x6A4) : 0, n1 = cfg ? *(float*)(cfg + 0x7D8) : 0;
    InterlockedIncrement(&g_treeCalls);
    bool diff = (c0 != n0) || (c1 != n1);
    if (diff) {
        static int logged = 0;
        if (logged < 40) { ++logged; LogWrite("TreeLod this=%p cfg=%p cached=(%.6g, %.6g) new=(%.6g, %.6g) phase=%s suppress=%d",
                                              self, cfg, c0, c1, n0, n1, g_inEye ? "eye" : "other", g_treeSuppress); }
        if (g_treeSuppress) {
            // Rebuild only for a real change (>2% relative); otherwise keep the existing tree data.
            auto rel = [](float a, float b) { float m = fabsf(a) > fabsf(b) ? fabsf(a) : fabsf(b); return m > 0 ? fabsf(a - b) / m : 0.f; };
            if (rel(c0, n0) < 0.02f && rel(c1, n1) < 0.02f) { InterlockedIncrement(&g_treeSkipped); return; }
        }
        InterlockedIncrement(&g_treeRebuilds);
    }
    o_TreeLod(self);
}

// ---- tree type render-data factory 0x103970E0 (__thiscall(this, int* key, int data), ret 8) - count per frame
typedef void (__fastcall *TreeMake_t)(void*, void*, int*, int);
static TreeMake_t o_TreeMake = nullptr;
// The engine rebuilds every tree type's render data on every frame: the slot object is destroyed (dtor
// 0x10396CB0 releases ~16 D3D10 buffers), a fresh slot is constructed, and the factory 0x103970E0 rebuilds the
// same geometry from unchanged inputs. Cache: on destruction, park the slot's GPU objects (keyed by the factory
// inputs); when the factory runs with identical inputs, hand them back instead of rebuilding. Parked objects
// that are not reused within a few frames are destroyed normally.
struct TreeSig { uint32_t key0, key1, model, type, flag, cfgA, cfgB, set[8]; };
struct TreeRec { uintptr_t slot; TreeSig sig; uint32_t obj[4]; uint8_t tail[0x6C]; };     // built slots
struct TreePark { bool used; TreeSig sig; uint32_t obj[4]; uint8_t tail[0x6C]; uint32_t frame; };
static TreeRec g_treeRecs[1024];
static TreePark g_treePark[512];
static uint32_t g_presentCount = 0;
typedef void* (__fastcall *RegFind_t)(void*, void*, int*);
typedef void (__fastcall *SlotRelease_t)(void*);
typedef void (__thiscall *VDtor_t)(void*, int);
static bool TreeSignature(void* self, int* key, TreeSig& s) {
    if (!key) return false;
    void* e = ((RegFind_t)A(0x10449550))((void*)A(0x10F97A40), nullptr, key);
    if (!e) return false;
    uint8_t* ent = *(uint8_t**)((uint8_t*)e + 4);
    if (!ent) return false;
    uint8_t* t = (uint8_t*)self; uint8_t* cfg = *(uint8_t**)(t + 0x18);
    uint8_t* flagObj = *(uint8_t**)A(0x1160C2EC);
    memset(&s, 0, sizeof s);
    s.key0 = (uint32_t)key[0]; s.key1 = (uint32_t)key[1];
    s.model = *(uint32_t*)(ent + 0x108); s.type = *(uint32_t*)(ent + 0x100);
    s.flag = flagObj ? flagObj[0x30F] : 0;
    if (cfg) { s.cfgA = *(uint32_t*)(cfg + 0x6A4); s.cfgB = *(uint32_t*)(cfg + 0x7D8); }
    memcpy(s.set, t + 0x38, sizeof s.set);
    return true;
}
static TreeRec* RecFind(uintptr_t slot, bool create) {
    size_t h = (slot >> 3) % 1024;
    for (int i = 0; i < 1024; ++i) {
        TreeRec& r = g_treeRecs[(h + i) % 1024];
        if (r.slot == slot) return &r;
        if (!r.slot) { if (!create) return nullptr; r.slot = slot; return &r; }
    }
    return nullptr;
}
static void RecErase(TreeRec* r) {   // backward-shift delete keeps the probe chains intact
    size_t i = r - g_treeRecs;
    r->slot = 0;
    for (size_t j = (i + 1) % 1024; g_treeRecs[j].slot; j = (j + 1) % 1024) {
        size_t home = (g_treeRecs[j].slot >> 3) % 1024;
        bool between = (i <= j) ? (i < home && home <= j) : (i < home || home <= j);
        if (!between) { g_treeRecs[i] = g_treeRecs[j]; g_treeRecs[j].slot = 0; i = j; }
    }
}
static void DestroyObjs(uint32_t* obj) {
    for (int k = 0; k < 4; ++k) if (obj[k]) { void* o = (void*)(uintptr_t)obj[k]; (*(VDtor_t*)(*(uintptr_t*)o))(o, 1); obj[k] = 0; }
}
static void TreeParkAge() {   // once per frame
    ++g_presentCount;
    for (auto& p : g_treePark) if (p.used && g_presentCount - p.frame > 4) { DestroyObjs(p.obj); p.used = false; InterlockedIncrement(&g_treeFreed); }
}
typedef void* (__fastcall *SlotDtor_t)(void*, void*, int);
static SlotDtor_t o_SlotDtor = nullptr;
static volatile LONG g_slotDtors = 0;
static void* __fastcall Hook_SlotDtor(void* self, void* edx, int flags) {
    uint32_t* d = (uint32_t*)self;
    { LONG n = InterlockedIncrement(&g_slotDtors); if (n <= 10 || n % 5000 == 0) LogWrite("SlotDtor #%ld self=%p flags=%d obj=%08x %08x %08x %08x rec=%d", n, self, flags, d[1], d[3], d[4], d[5], RecFind((uintptr_t)self, false) != nullptr); }
    if (TreeRec* r = RecFind((uintptr_t)self, false)) {
        if (g_treeCache && d[1] == r->obj[0] && d[3] == r->obj[1] && d[4] == r->obj[2] && d[5] == r->obj[3] && d[1]) {
            for (auto& p : g_treePark) if (!p.used) {
                p.used = true; p.sig = r->sig; memcpy(p.obj, r->obj, sizeof p.obj); memcpy(p.tail, (uint8_t*)self + 0x18, 0x6C);
                p.frame = g_presentCount; d[1] = d[3] = d[4] = d[5] = 0;   // the original dtor will not destroy them now
                InterlockedIncrement(&g_treeParked);
                break;
            }
        }
        RecErase(r);
    }
    return o_SlotDtor(self, edx, flags);
}
static void __fastcall Hook_TreeMake(void* self, void* edx, int* key, int data) {
    InterlockedIncrement(&g_treeMakes);
    if (g_inEye) InterlockedIncrement(&g_treeMakesEye);
    uint32_t* d = (uint32_t*)(uintptr_t)data;
    { static int n = 0; if (++n <= 120 && (n <= 10 || n > 100)) LogWrite("TreeMake #%d data=%p pre obj=%08x %08x %08x %08x +8=%08x vt=%08x", n, (void*)d, d ? d[1] : 0, d ? d[3] : 0, d ? d[4] : 0, d ? d[5] : 0, d ? d[2] : 0, d ? d[0] : 0); }
    TreeSig sig; bool haveSig = data && TreeSignature(self, key, sig);
    if (haveSig && g_treeCache) {
        for (auto& p : g_treePark) if (p.used && memcmp(&p.sig, &sig, sizeof sig) == 0) {
            ((SlotRelease_t)A(0x10395E40))((void*)d);       // same first step as the factory (slot is fresh: no-op)
            d[1] = p.obj[0]; d[3] = p.obj[1]; d[4] = p.obj[2]; d[5] = p.obj[3];
            memcpy((uint8_t*)d + 0x18, p.tail, 0x6C);
            p.used = false;
            if (TreeRec* r = RecFind((uintptr_t)data, true)) { r->sig = sig; memcpy(r->obj, p.obj, sizeof r->obj); }
            InterlockedIncrement(&g_treeCacheHits);
            return;
        }
    }
    double t0 = NowMs();
    o_TreeMake(self, edx, key, data);
    g_treeMakeMs += NowMs() - t0;
    if (haveSig) if (TreeRec* r = RecFind((uintptr_t)data, true)) { r->sig = sig; r->obj[0] = d[1]; r->obj[1] = d[3]; r->obj[2] = d[4]; r->obj[3] = d[5]; }
}

// ---- near-pass projection 0x10367270 (cdecl(float* out, cam, near, far)). The first-person arms/weapon
// (NearZ passes) get a projection rebuilt from the camera's scalar FOV/aspect with NearPassZMin/Max, which is
// symmetric and therefore wrong for an off-axis eye: the weapon lands in a different place in each eye and
// shows double. For the posed eye camera, build the eye's exact off-axis projection with the near-pass range.
typedef float* (__cdecl *NearProj_t)(float*, uint8_t*, float, float);
typedef void (__cdecl *ProjPost_t)(float*, float);
static NearProj_t o_NearProj = nullptr;
static float* __cdecl Hook_NearProj(float* out, uint8_t* cam, float n, float f) {
    if (!g_eyeCam || cam != g_eyeCam || !g_cfg.fixNearPass) return o_NearProj(out, cam, n, f);
    float tl = g_eyeTan[0], tr = g_eyeTan[1], td = g_eyeTan[2], tu = g_eyeTan[3];
    memset(out, 0, 64);
    out[0] = 2.0f / (tr - tl);
    out[5] = 2.0f / (tu - td);
    out[8] = (tr + tl) / (tr - tl);
    out[9] = (tu + td) / (tu - td);
    out[10] = f / (n - f);
    out[11] = -1.0f;
    out[14] = n * f / (n - f);
    ((ProjPost_t)A(0x1040D790))(out, *(float*)(cam + 0x224));   // same depth post-step as the original
    InterlockedIncrement(&g_nearProjEye);
    { static int logged = 0; if (logged++ < 2) LOG("near pass projection: near %.3f far %.3f", n, f); }
    return out;
}

// ============================================================ diagnostics (active even when Enable=0)
static void ModOff(uintptr_t a, char* out, size_t n) {
    HMODULE m = nullptr; char name[MAX_PATH] = "?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)a, &m) && m) {
        GetModuleFileNameA(m, name, MAX_PATH);
        const char* b = strrchr(name, '\\'); b = b ? b + 1 : name;
        uintptr_t va = (_stricmp(b, "Dunia.dll") == 0) ? (a - (uintptr_t)m + 0x10000000) : (a - (uintptr_t)m);
        snprintf(out, n, "%s+%x%s", b, (unsigned)va, _stricmp(b, "Dunia.dll") == 0 ? "(VA)" : "");
    } else snprintf(out, n, "%08x", (unsigned)a);
}
static void LogDuniaStack(const uintptr_t* sp, int words) {
    int found = 0;
    uintptr_t stack[128];
    for(int first=0;first<words && found<12;) {
        const size_t requested=(std::min)(size_t(words-first),sizeof stack/sizeof stack[0]);
        const size_t copied=fc2vr::diagnostics::CopyReadable(reinterpret_cast<uintptr_t>(sp)+size_t(first)*sizeof(*sp),
            stack,requested*sizeof stack[0])/sizeof stack[0];
        for(size_t i=0;i<copied && found<12;++i) {
            const uintptr_t v=stack[i];
            if(g_base && v>g_base+0x1000 && v<g_base+0xE00000) {
                char s[96];ModOff(v,s,sizeof s);LogWrite("   stack[%d] %s",first+int(i),s);++found;
            }
        }
        if(copied!=requested) break;
        first+=int(copied);
    }
}
static LONG CALLBACK Veh(EXCEPTION_POINTERS* ep) {
    DWORD code = ep->ExceptionRecord->ExceptionCode;
    if (code == 0x406D1388 /*thread name*/ || code == DBG_PRINTEXCEPTION_C || code == 0x4001000A) return EXCEPTION_CONTINUE_SEARCH;
    if (code == 0xE06D7363) return EXCEPTION_CONTINUE_SEARCH;            // C++ throw (handled by the game)
    char where[96]; ModOff((uintptr_t)ep->ExceptionRecord->ExceptionAddress, where, sizeof where);
    xrlayers::fault(where);
    if (strstr(where, "SPFILEQ") || strstr(where, "SETUPAPI")) return EXCEPTION_CONTINUE_SEARCH; // device enumeration noise
    static LONG count = 0;
    if (InterlockedIncrement(&count) > 40) return EXCEPTION_CONTINUE_SEARCH;
    LogWrite("EXCEPTION %08lx at %s thread=%lu info=%08lx %08lx", code, where, GetCurrentThreadId(),
             ep->ExceptionRecord->NumberParameters > 0 ? (unsigned long)ep->ExceptionRecord->ExceptionInformation[0] : 0ul,
             ep->ExceptionRecord->NumberParameters > 1 ? (unsigned long)ep->ExceptionRecord->ExceptionInformation[1] : 0ul);
    LogDuniaStack((const uintptr_t*)ep->ContextRecord->Esp, 512);
    return EXCEPTION_CONTINUE_SEARCH;
}


typedef BOOL (WINAPI *TerminateProcess_t)(HANDLE, UINT);
typedef VOID (WINAPI *ExitProcess_t)(UINT);
static TerminateProcess_t o_TerminateProcess = nullptr;
static ExitProcess_t o_ExitProcess = nullptr;
static BOOL WINAPI Hook_TerminateProcess(HANDLE h, UINT code) {
    if (h == GetCurrentProcess() || GetProcessId(h) == GetCurrentProcessId()) {
        LogWrite("TerminateProcess(self, code=%u) thread=%lu; Dunia frames:", code, GetCurrentThreadId());
        uintptr_t esp; __asm__ volatile("movl %%esp, %0" : "=r"(esp));
        LogDuniaStack((const uintptr_t*)esp, 4096);
    }
    return o_TerminateProcess(h, code);
}
static VOID WINAPI Hook_ExitProcess(UINT code) {
    LogWrite("ExitProcess(code=%u) thread=%lu; Dunia frames:", code, GetCurrentThreadId());
    uintptr_t esp; __asm__ volatile("movl %%esp, %0" : "=r"(esp));
    LogDuniaStack((const uintptr_t*)esp, 4096);
    o_ExitProcess(code);
}
static void HookExport(const char* mod, const char* fn, void* hook, void** orig) {
    uint8_t* p = (uint8_t*)GetProcAddress(GetModuleHandleA(mod), fn);
    static const uint8_t hot[5] = { 0x8B, 0xFF, 0x55, 0x8B, 0xEC };   // mov edi,edi; push ebp; mov ebp,esp
    if (!p) { LogWrite("hook %s!%s: not found", mod, fn); return; }
    if (memcmp(p, hot, 5) != 0) { LogWrite("hook %s!%s: prologue %02x %02x %02x %02x %02x, skipped", mod, fn, p[0], p[1], p[2], p[3], p[4]); return; }
    bool ok = PatchJmp((uintptr_t)p, hot, hook, orig);
    LogWrite("hook %s!%s: %d", mod, fn, ok);
}

// ============================================================ install / proxy
#include "geometry_classify.inl"
#include "geometry_jobs.inl"
static bool g_installed = false;
static void Install() {
    if (g_installed) return;
    g_installed = true;
    HMODULE dunia = GetModuleHandleA("Dunia.dll");
    if (!dunia) { LOG("Dunia.dll not loaded"); g_installed = false; return; }
    g_base = (uintptr_t)dunia;
    LOG("Dunia.dll base %08x", (unsigned)g_base);
    if (gameaddr::Detect() == gameaddr::GOG) LOG("GOG build: engine addresses translated from the Steam map");
    if (!g_cfg.enable) {
        const bool ready = gameaddr::Verified() && jackalfix_vr::HookStartup(dunia);
        LOG("VR disabled by config; Jackal Fix flat loader %s", ready ? "ready" : "unavailable");
        return;
    }
    if (gameaddr::Verified() && IniF("DxDiagStartupCache", 1) != 0)
        dxdiag_startup::Install();
    freecam::Configure({});
    InitNativeLoading();
    const bool load120=g_nativeLoadingGlobal && gameaddr::Verified() &&
        load_limiter::Install(dunia,gameaddr::Detect()==gameaddr::Steam);
    LOG("Load limiter: 30 -> 120 FPS applied=%d",int(load120));
    g_rescueFilterReady=gameaddr::Verified() && rescue_filter::Install(g_base,static_cast<gameaddr::Build>(gameaddr::Detect()));
    LOG("Buddy rescue filter toggle available=%d",int(g_rescueFilterReady.load()));
    if(g_diagLog) fc2vr::audio_diag::Install(dunia);
    InstallFramePacing();
    if (o_TimerUpdate) radio_music_mix::Install(g_base,&PatchJmpN);
    const auto quickSave=gameaddr::LocalAddress(g_base,0x10728a50);
    const uint8_t quickSaveEntry[]={0x81,0xec,0xcc,0x00,0x00,0x00};
    g_fitWorldAvailable=o_TimerUpdate && quickSave && PatchJmpN(quickSave,quickSaveEntry,sizeof quickSaveEntry,
        (void*)&Hook_QuickSave,(void**)&o_QuickSave);
    LOG("controller calibration: title scene available=%d",g_fitWorldAvailable);
    InstallGeometryClassify();
    InstallGeometryJobs();
    g_geometryJobsInstalled=g_geometryJobNative.classifier!=nullptr;
    LOG("panel-trace-7: VehicleViewMatchNative=%d AutoVehicleTrace=%d",g_cfg.vehicleViewMatchNative,g_cfg.autoVehicleTrace);
    LOG("onfoot-14: on-foot yaw transport and single room-scale accounting; SceneViewMatchNative=%d; OnFootTrace=%d",g_cfg.sceneViewMatchNative,g_cfg.onFootTrace);
    g_cfg.gpuHandover = IniF("EndFrameWait", 0) == 0; g_cfg.dxvk = (int)IniF("Dxvk", 0);   // read before the device patches below
    g_dxvkWanted = g_cfg.dxvk != 0;
    if (IniF("FastMapCheck", 1) != 0) PatchMapCheck();
    if (g_cfg.gpuHandover || g_dxvkWanted) LOG("DXGI 1.1 factory patch: %d", PatchFactoryCall());
    bool ok1 = PatchJmp(A(eng::RenderViewport), eng::RenderViewportPrologue, (void*)&Hook_RenderViewport, (void**)&o_RenderViewport);
    bool ok2 = PatchJmp(A(eng::PresentWrapper), eng::PresentPrologue, (void*)&Hook_Present, (void**)&o_Present);
    static const uint8_t rfPrologue[6] = { 0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF0 };   // push ebp; mov ebp,esp; and esp,-16
    bool ok3 = PatchJmpN(A(0x10345C70), rfPrologue, 6, (void*)&Hook_RenderFrame, (void**)&o_RenderFrame);
    if (g_cfg.stereoOcclusion) {
        g_stereoOcclusionInstalled=binocular_occlusion::Install();
        LOG("stereo occlusion: %s primary-world hooks installed=%d",gameaddr::Name(),int(g_stereoOcclusionInstalled));
    }
    const bool startupHook=gameaddr::Verified() && jackalfix_vr::HookStartup(dunia);   // always: the start options for VR go in there
    jackalfix_vr::deferredNpc=jackalfix_vr::requested && startupHook;
    if (jackalfix_vr::requested) LOG("Jackal Fix VR: pre-RunGame loader %s",
        jackalfix_vr::deferredNpc ? "ready" : "unavailable");
    InstallNpcFix(); InstallReflFix(); InstallShadowShare(); InstallAmmoHook(); InstallHudHook(); InstallTutorialTextHook();
    {
        controls::Config cc;
        cc.enable = (int)IniF("MotionControls", 1); cc.rumble = IniF("ControllerRumble", 1.0f);
        // Missing keys select the owner's new preset. Explicit invalid or
        // duplicate assignments reject the whole map; input order never wins.
        bool validBindings=true;
        for(size_t i=0;i<fc2vr::gameplay_bindings::kActionCount;++i) {
            const auto id=notebook::kBindingIds[i];
            const float value=IniF(notebook::Def(id).key,float(int(cc.bindings.values[i])));
            if(!std::isfinite(value) || value<0 || value>=int(fc2vr::gameplay_bindings::Input::Count) || value!=std::floor(value)) {
                validBindings=false;break;
            }
            cc.bindings.values[i]=fc2vr::gameplay_bindings::Input(int(value));
        }
        if(!validBindings || !fc2vr::gameplay_bindings::Valid(cc.bindings)) {
            cc.bindings=fc2vr::gameplay_bindings::Defaults();
            LOG("controls: invalid Bind* configuration; using the complete default button map");
        }
        cc.motionSteering = (int)IniF("MotionSteering", 1);
        cc.steeringLock = IniF("SteeringFullLockDegrees", 45.0f);
        cc.armSwingSprint = (int)IniF("ArmSwingSprint", 1);
        cc.handbrakeA = (int)IniF("DrivingHandbrakeOnA", 1);
        cc.motionInputTrace = (int)IniF("MotionInputTrace", 0);
        const int arcHands=notebook::ConfiguredArcHands(IniF);
        cc.throwArc=arcHands!=0;
        cc.throwArcRight=arcHands==2;
        cc.physicalGrenades=(int)IniF("PhysicalGrenades",1);
        cc.stickPitch = (int)IniF("TurnStickPitch", 0); cc.holdMs = (int)IniF("ButtonHoldMs", 400); cc.turnFull = (int)IniF("TurnFullSpeed", 1); cc.snapTurn = IniF("SnapTurn", 0); cc.macheteTrigger = (int)IniF("MacheteTriggerAttack", 0); cc.monocular = (int)IniF("Monocular", 1); g_monocularHelp=cc.monocular!=0; cc.flashlight = (int)IniF("Flashlight", 0); cc.moveDir = (int)IniF("MovementDirection", 1); cc.turretInvertY = (int)IniF("TurretInvertY", 0); cc.turretMotion = (int)IniF("TurretMotionAim", 1); cc.turretMotionInvY = (int)IniF("TurretMotionInvertY", 1); cc.recenterHoldMs = (int)IniF("RecenterHoldMs", 2000); controls::SetTurnSpeed(IniF("SmoothTurnSpeed", 1.0f)); cc.flashRadius = IniF("FlashlightGestureRadius", 0.13f);
        cc.shoulderFwd = IniF("ShoulderZoneFwd", -0.02f); cc.shoulderUp = IniF("ShoulderZoneUp", -0.20f);
        cc.hipUp = IniF("HipZoneUp", -0.45f); cc.chestUpMin = IniF("ChestZoneUpMin", -0.55f); cc.chestUpMax = IniF("ChestZoneUpMax", -0.10f);
        cc.logZones = (int)IniF("LogHolsterZones", 0);
        cc.weaponGrip=IniF("WeaponGripMode",1)!=0;
        cc.holsterLayout=IniF("HolsterLayout",1)!=0;
        cc.weaponTesting=IniF("WeaponTesting",0)!=0;
        cc.holsterReach=notebook::NativeValue(notebook::Id::HolsterReach,notebook::DisplayValue(notebook::Id::HolsterReach,IniF("HolsterReachScale",1)));
        cc.holsterHipDepth=notebook::NativeValue(notebook::Id::HolsterHipDepth,notebook::DisplayValue(notebook::Id::HolsterHipDepth,IniF("HolsterHipDepth",.70f)));
        cc.holsterHaptics=IniF("HolsterHaptics",1)!=0;
        cc.shadowTestController = dlssfc2::SnapshotEnabled() ? 1 : (int)IniF("ShadowTestController", 0);
        cc.sightNeedsGrip = (int)IniF("ScopeNeedsGrip", 1);
        cc.sightOn = IniF("SightOnDistance", 0.25f); cc.sightOff = IniF("SightOffDistance", 0.35f);
        controls::Install(dunia, cc,&PatchJmpN);
        if (cc.enable && g_cfg.enable==1)
            LOG("controls: VR sprint stick turn available=%d",int(sprint_stick_turn::Install(dunia,controls::OwnsSprintStickTurn)));
        { radio::Settings rs; rs.enabled=IniF("Radio",1)!=0; rs.volume=IniF("RadioVolume",.6f);
          const float hold=IniF("RadioHoldMs",1000); rs.holdMs=uint32_t(hold>=300 && hold<=5000 ? hold : 1000);
          const float every=IniF("RadioAnnounceEvery",2);
          rs.announceEvery=IniF("RadioAnnouncements",1)==0 ? 0 :
              every>=0 && double(every)<=UINT32_MAX ? uint32_t(every) : 2;
          radio::Init(g_dir,rs); }
        arms::Config ac;
        ac.weaponTestingReserve=cc.weaponTesting&&IniF("WeaponTestingUnlimitedReserve",0)!=0;
        ac.manualShotgunPump=notebook::DisplayValue(notebook::Id::ManualPump,IniF("ManualShotgunPump",1));
        const float spasPump=IniF("ManualSpasPump",-1);
        ac.manualSpasPump=(spasPump<0?ac.manualShotgunPump:notebook::DisplayValue(notebook::Id::SpasPump,spasPump))!=0;
        ac.manualPistolReload=(int)IniF("ManualPistolReload",1);
        ac.manualRifleReload=(int)IniF("ManualRifleReload",1);
        ac.chargingWithTrigger=notebook::DisplayValue(notebook::Id::ChargingInput,IniF("ChargingInput",0));
        ac.manualShotgunReload=(int)IniF("ManualShotgunReload",1);
        ac.physicalUnjam=(int)IniF("PhysicalUnjam",1);
        ac.bodyYawDiagnostics=(int)IniF("BodyYawDiagnostics",0);
        ac.headsetBodyYaw=(int)IniF("HeadsetBodyYaw",1);
        ac.weaponInHand = (int)IniF("WeaponInHand", 1); ac.aimFromController = (int)IniF("AimFromController", 1);
        ac.dump = (int)IniF("DumpSkeleton", 0);
        ac.roomBackLeash = IniF("RoomScaleBackLeash", 0.02f);
        ac.roomSideLeash = IniF("RoomScaleSideLeash", 0.01f);
        ac.motionSwimming=IniF("MotionSwimming",1)!=0;
        ac.ik = (int)IniF("ArmIK", 1); ac.freeLeftHand = (int)IniF("FreeLeftHand", 1);
        ac.shoulderSide = IniF("ShoulderSide", 0.17f); ac.shoulderDown = IniF("ShoulderDown", 0.22f); ac.shoulderBack = IniF("ShoulderBack", 0.06f);
        ac.twoHandMaxSpan = IniF("TwoHandMaxSpan", 0.65f);
        xr::SetGpuHandover(g_cfg.gpuHandover != 0); xr::SetFrameAheadLimit(IniF("FrameAheadLimit", 1) != 0);
        g_cfg.grabDistance = IniF("GrabDistance", 0.15f);
        g_cfg.scopeInstant = (int)IniF("ScopeInstant", 1); g_cfg.scopeNeedsGrip = (int)IniF("ScopeNeedsGrip", 1);
        g_cfg.scopeGameReticle = (int)IniF("ScopeGameReticle", 1); g_cfg.scopeAmmoSize = IniF("ScopeAmmoSize", 0.28f);
        g_cfg.scopeAmmoX = IniF("ScopeAmmoX", 0.59f); g_cfg.scopeAmmoMask = (int)IniF("ScopeAmmoMask", 1); g_cfg.scopeAmmoKey = (int)IniF("ScopeAmmoKey", 12); if (g_cfg.scopeAmmoKey < 1) g_cfg.scopeAmmoKey = 1; g_cfg.scopeAmmoLight = (int)IniF("ScopeAmmoLight", 90); g_cfg.scopeAmmoOwn = (int)IniF("ScopeAmmoOwn", 1); g_cfg.hidePrompts = (int)IniF("HideInteractionPrompts", 0); g_cfg.hideStatusHud=(int)IniF("HideStatusHud",1); g_cfg.hideHurt = (int)IniF("HideHurtOverlay", 0); g_cfg.ironSights = (int)IniF("IronSights", 0); g_cfg.scopeTestMs = IniF("ScopeTestMs", 500.0f); g_cfg.scopeAmmoY = IniF("ScopeAmmoY", -0.30f);
        g_cfg.scopeRound = (int)IniF("ScopeRound", 1); g_cfg.scopeRoundSize = IniF("ScopeRoundSize", 0.8f);
        g_cfg.scopeHudX = IniF("ScopeHudX", 0.83f); g_cfg.scopeHudY = IniF("ScopeHudY", 0.925f);
        xr::SetScopeCrosshair((int)IniF("ScopeCrosshair", 2));
        g_cfg.scopeFromWeapon = (int)IniF("ScopeFromWeapon", 1); g_cfg.scopeForward = IniF("ScopeViewForward", 1.0f); g_cfg.scopeSmoothing = IniF("ScopeSmoothing", 0.06f);
        { char ip[MAX_PATH]; snprintf(ip, MAX_PATH, "%sfc2vr.ini", g_dir); arms::SetIniPath(ip); } g_cfg.reticleDot = (int)IniF("ReticleDot", 1); g_cfg.reticleDistance = IniF("ReticleDistance", 10.0f); g_cfg.reticleSize = IniF("ReticleSize", 0.06f);
        g_cfg.vrTutorials=(int)IniF("VRTutorials",1); g_cfg.ammoPanel = (int)IniF("AmmoPanel", 1); g_cfg.ammoPanelWidth = IniF("AmmoPanelWidth", 0.055f); g_cfg.ammoPanelRight = IniF("AmmoPanelRight", 0.05f); g_cfg.ammoPanelRight2 = IniF("AmmoPanelRightSecondary", 0.06f); g_cfg.ammoPanelUp = IniF("AmmoPanelUp", 0.04f); g_cfg.ammoPanelFwd = IniF("AmmoPanelForward", 0.06f); g_cfg.grenPanel = (int)IniF("GrenadePanel", 1); g_cfg.grenPanelWidth = IniF("GrenadePanelWidth", 0.045f); g_cfg.grenPanelLeft = IniF("GrenadePanelLeft", 0.06f); g_cfg.grenPanelUp = IniF("GrenadePanelUp", 0.02f); g_cfg.grenPanelFwd = IniF("GrenadePanelForward", 0.0f); g_cfg.grenPanelSecs = IniF("GrenadePanelSeconds", 3.0f); g_cfg.grenPanelTilt = IniF("GrenadePanelTilt", 30.0f); g_cfg.mapClock = (int)IniF("MapClock", 1); g_cfg.mapClockWidth = IniF("MapClockWidth", 0.07f); g_cfg.mapClockUp = IniF("MapClockUp", 0.0f); g_cfg.mapClock24 = (int)IniF("MapClock24h", 0); g_cfg.mapHealth = (int)IniF("MapHealth", 1); g_cfg.noDesktopVsync = IniF("DesktopVsync", 0) == 0; g_cfg.mapHealthWidth = IniF("MapHealthWidth", 0.06f); g_cfg.mapPanelGap = IniF("MapPanelGap", 0.004f);
        g_cfg.desktopMirror = IniF("DesktopMirror", 0) != 0;
        LOG("desktop mirror: %s (native presentation retained)", g_cfg.desktopMirror ? "ON" : "OFF during active VR");
        g_cfg.ammoPanelYaw = IniF("AmmoPanelYaw", 20.0f); g_cfg.ammoPanelTilt = IniF("AmmoPanelTilt", 15.0f);
        ac.nativePistolSupport = (int)IniF("NativePistolSupport", 1);
        ac.handOfs[0] = IniF("HandOffsetX", 0); ac.handOfs[1] = IniF("HandOffsetY", 0); ac.handOfs[2] = IniF("HandOffsetZ", 0);
        ac.leftHandRoll = IniF("LeftHandRoll", 45.0f); ac.macheteAngle = IniF("MacheteAngle", 60.0f);
        ac.leftHandYaw = IniF("LeftHandYaw", 30.0f); ac.leftForearmTwist = IniF("LeftForearmTwist", 1.0f); ac.armsIndependent = (int)IniF("ArmsIndependent", 1); ac.grabBoxShrink = IniF("GrabBoxShrink", 0.25f); ac.upperArmTwist = IniF("UpperArmTwist", 0.5f); ac.macheteYaw = IniF("MacheteYaw", 15.0f); ac.macheteRoll = IniF("MacheteRoll", 0.0f); ac.mapAngle = IniF("MapPitch", 0.0f); ac.mapYaw = IniF("MapYaw", 0.0f); ac.mapRoll = IniF("MapRoll", 0.0f); ac.freePitch = IniF("FreeHandPitch", 0.0f); ac.freeYaw = IniF("FreeHandYaw", 0.0f); ac.freeRoll = IniF("FreeHandRoll", 0.0f); ac.phoneDiag = (int)IniF("PhoneDiag", 0);
        ac.headInteraction = (int)IniF("HeadInteraction", 1);
        ac.worldBodyOcclusion = (int)IniF("WorldBodyOcclusion", 1);
        ac.legMotionTrace = (int)IniF("LegMotionTrace", 0);
        ac.cameraKickTrace=g_cfg.onFootTrace;
        const float cutoff=IniF("HandSmoothCutoff",8.0f);
        g_handCut=std::isfinite(cutoff) && cutoff>0 ? std::min(cutoff,8.0f) : 8.0f;
        const float positionBeta=IniF("HandSmoothBeta",4.0f),rotationBeta=IniF("HandSmoothRotBeta",0.06f);
        g_handBeta=std::isfinite(positionBeta) && positionBeta>=0 ? positionBeta : 4.0f;
        g_handRotBeta=std::isfinite(rotationBeta) && rotationBeta>=0 ? rotationBeta : 0.06f;
        ac.handGrab = (int)IniF("HandGrab", 1); ac.grabRadius = IniF("GrabRadius", 0.35f); ac.grabReach = IniF("GrabReach", 0.06f); ac.pickupReach = IniF("PickupReach", 0.20f); ac.grabPhysics = (int)IniF("GrabPhysics", 1); ac.grabMaxMass = IniF("GrabMaxMass", 25.0f); ac.grabMaxSize = IniF("GrabMaxSize", 0.8f); ac.throwScale = IniF("ThrowScale", 1.3f); ac.bodyRadius = IniF("BodyRadius", 0.30f); ac.climbing = (int)IniF("Climbing", 1); ac.climbReach = IniF("ClimbReach", 0.10f); ac.climbMode = (int)IniF("ClimbMode", 1); ac.mantleBelowHead = IniF("MantleBelowHead", 0.55f); ac.climbTurnSpeed = IniF("ClimbTurnSpeed", 120.0f); ac.watchStickSign = IniF("WatchStickSign", 1.0f); ac.throwSpeed = IniF("ThrowSpeed", 0.0f); ac.throwRange = IniF("ThrowRange", 1.5f); ac.npcGrab = (int)IniF("NpcGrab", 1); ac.bodyClock = (int)IniF("HandsOnBodyClock", 1); ac.armSmooth = IniF("ArmSmoothing", 0.0f); ac.clavSmooth = IniF("ClavicleSmoothing", 0.5f); ac.localFrame = (int)IniF("ArmLocalFrame", 1); g_framePacing = (int)IniF("FramePacing", 1); ac.foregripSmooth = IniF("ForegripSmoothing", 0.3f); ac.twistFadeFrom = IniF("UpperArmTwistFadeFrom", -1.0f); ac.twistFadeTo = IniF("UpperArmTwistFadeTo", 0.0f); ac.twistSmooth = IniF("UpperArmTwistSmoothing", 0.0f); ac.softIk = IniF("SoftIkStart", 0.0f); ac.softIkMaxPull = IniF("SoftIkMaxShoulderPull", 0.12f); ac.elbowSmooth = IniF("ElbowSmoothing", 0.0f); g_camBodyClock = (int)IniF("CameraOnBodyClock", 2); g_motionDiag = (int)IniF("MotionDiag", 0); ac.roomScale = (int)IniF("RoomScale", 1); ac.roomLeash = IniF("RoomScaleLeash", 0.10f); ac.roomMaxSpeed = IniF("RoomScaleMaxSpeed", 4.0f); ac.roomRadius = IniF("RoomScaleWallDistance", 0.30f); g_rsDelay = (int)IniF("RoomScaleViewDelay", 1); g_rsOn = ac.roomScale != 0; ac.contactPush = (int)IniF("ContactPush", 1); ac.macheteHits = (int)IniF("MacheteHits", 1); ac.macheteSpeed = IniF("MacheteSwingSpeed", 2.5f); ac.macheteCooldown = IniF("MacheteCooldown", 0.5f); ac.macheteSound = (int)IniF("MacheteSwingSound", 1); ac.seatWeapon = (int)IniF("SeatWeapon", 1); ac.macheteSoundSpeed = IniF("MacheteSoundSpeed", 6.0f); ac.flashRange = IniF("FlashlightRange", 30.0f); ac.flashInner = IniF("FlashlightInnerAngle", 18.0f); ac.flashOuter = IniF("FlashlightOuterAngle", 32.0f); ac.flashBright = IniF("FlashlightBrightness", 1.0f); ac.noColorFilter = (int)IniF("NoColorFilter", 0); ac.noRimLight = (int)IniF("NoRimLight", 0);
        ac.gameAimAssist = (int)IniF("GameAimAssist", 0);
        { char b[64], ip[MAX_PATH]; snprintf(ip, MAX_PATH, "%sfc2vr.ini", g_dir); GetPrivateProfileStringA("VR", "MacheteSoundIds", "", b, sizeof b, ip); unsigned a1 = 0, a2 = 0; int n = b[0] ? sscanf(b, "%x,%x", &a1, &a2) : 0;
          if (n >= 1) { ac.macheteSnd[0] = a1; ac.macheteSnd[1] = n >= 2 ? a2 : 0; } } ac.bladeLen = IniF("MacheteBladeLength", 0.55f); ac.pushMinSpeed = IniF("PushMinSpeed", 0.3f); ac.pushRadius = IniF("PushRadius", 0.06f); ac.pushScale = IniF("PushScale", 1.0f); ac.pushMass = IniF("PushMass", 40.0f); ac.pushWeaponLen = IniF("PushWeaponLen", 0.7f); ac.npcReach = IniF("NpcReach", 0.25f); ac.npcGain = IniF("NpcPullGain", 0.6f); ac.npcMaxSpeed = IniF("NpcMaxSpeed", 10.0f); ac.npcRagdollTime = IniF("NpcRagdollTime", 2.5f); ac.npcActive = (int)IniF("NpcActive", 1); ac.npcActiveWeight = IniF("NpcActiveWeight", 1.0f); ac.npcStiffness = IniF("NpcStiffness", 1.0f); ac.npcKnockPull = IniF("NpcKnockPull", 1.12f); ac.npcKnockDown = IniF("NpcKnockDown", 0.35f); ac.npcLeadGain = IniF("NpcLeadGain", 8.0f); ac.npcLeadSpeed = IniF("NpcLeadSpeed", 4.5f); ac.npcKnockSpeed = IniF("NpcKnockSpeed", 2.1f); ac.weaponRollFix = (int)IniF("WeaponRollFix", 0); ac.climbHolster = (int)IniF("ClimbHolster", 1); ac.gripInteract = (int)IniF("GripInteract", 1); ac.throwMaxSpeed = IniF("ThrowMaxSpeed", 25.0f); ac.useReach = IniF("UseReach", 0.9f); ac.mouthReach = IniF("MouthReach", 0.18f); ac.useFromHead = (int)IniF("UseFromHead", 1); ac.useDiag = (int)IniF("UseDiag", 0); ac.useCone = IniF("UseCone", 30.0f); ac.useCenter = IniF("UseCenter", 10.0f);
        ac.backpackFwd = IniF("BackpackZoneFwd", 0.0f); ac.backpackUp = IniF("BackpackZoneUp", -0.25f);
        ac.vehicleHandsFollowSeat = (int)IniF("VehicleHandsFollowSeat", 1);
        ac.freeHandPalmAnchor = (int)IniF("FreeHandPalmAnchor", 0);
        ac.weaponPalmAnchor = (int)IniF("WeaponPalmAnchor", 0);
        const int questAlignment=std::clamp((int)IniF("QuestControllerAlignment",1),0,2);
        ac.questAlignment.automatic=questAlignment!=0;
        xr::SetForceQuestTouch(questAlignment==2);
        ac.questAlignment.freePalm = IniF("QuestFreeHandPalmAnchor", 1)!=0;
        ac.questAlignment.weaponPalm = IniF("QuestWeaponPalmAnchor", 1)!=0;
        ac.questAlignment.macheteRollOffset = IniF("QuestMacheteRollOffset", 30);
        g_handAlignment=ac.questAlignment;g_runtimePalmAnchor=IniF("QuestRuntimePalmAnchor",1)!=0;
        // Negotiate once so enabling palm alignment in the notebook works live.
        xr::SetRuntimePalmPose(true);
        ac.walkingLegs = (int)IniF("WalkingLegs", 1);
        ac.bodyFollowHead = (int)IniF("BodyFollowHead", 1);
        LOG("panel-trace-7: VehicleHandsFollowSeat=%d FreeHandPalmAnchor=%d BodyFollowHead=%d WorldPanels=%d SceneViewMatchNative=%d RoomScale=%d",ac.vehicleHandsFollowSeat,ac.freeHandPalmAnchor,int(ac.bodyFollowHead),g_cfg.worldPanels,g_cfg.sceneViewMatchNative,int(ac.roomScale));
        // Keep the v234 defaults, but preserve explicit calibration from prior builds.
        // WeaponFollow supplies its own weapon orientation; legacy angles are used
        // only when that solve is disabled or unavailable.
        ac.weaponFollow = (int)IniF("WeaponFollow", 1);
        ac.mapAngle = IniF("MapPitch", -30.0f); ac.mapYaw = IniF("MapYaw", -20.0f); ac.mapRoll = IniF("MapRoll", 15.0f);
        ac.freePitch = IniF("FreeHandPitch", -15.0f); ac.freeYaw = IniF("FreeHandYaw", -15.0f); ac.freeRoll = IniF("FreeHandRoll", 10.0f);
        ac.phonePitch = IniF("PhonePitch", ac.freePitch);
        ac.phoneYaw = IniF("PhoneYaw", ac.freeYaw);
        ac.phoneRoll = IniF("PhoneRoll", ac.freeRoll);
        // Former releases shipped these offsets to counter the animated wrist.
        // Use the player's neutral grip on upgrades, preserving other calibrations.
        if(ac.phonePitch==35.f && ac.phoneYaw==-90.f && ac.phoneRoll==95.f) {
            ac.phonePitch=ac.freePitch; ac.phoneYaw=ac.freeYaw; ac.phoneRoll=ac.freeRoll;
        }
        // Install selects native yaw versus visual follow only after the exact
        // image gate succeeds, preserving the fallback on unknown binaries.
        ac.manualVehicleRepair = IniF("ManualVehicleRepair", 1) == 1;
        if (cc.enable) { arms::Install(g_base, ac, &PatchJmpN); arms::SetUseCallback(&controls::PulseUse); }
    }
    g_otherControllerPalms=IniF("ControllerPalmAlignment",1)!=0;
    if(o_TimerUpdate && controls::PlayerVehicleTrackingAvailable() && vehicle_player::Initialize(dunia)) {
        vehicle_speed::Install(dunia,PatchJmpN);
        vehicle_durability::Install(dunia,PatchJmpN);
    }
    if(g_cfg.enable==1) crossbow_reload::Install(dunia,PatchJmpN);
    if(g_cfg.enable==1 && gameaddr::Verified()) {
        wristwatch::Install(g_base,gameaddr::Detect()==gameaddr::GOG,PatchJmpN);
    }
    if(o_TimerUpdate && g_cfg.enable==1) outposts::Install(dunia,g_dir,PatchJmpN);
    if (vehicle_speed::Ready() && g_cfg.enable==1) g_pendingDriverGraph.store(dunia,std::memory_order_release);
    InstallNotebookSettings();
    LOG("notebook: native settings hook %d",notebook::Install(g_base,&PatchJmpN,{&ReadNotebookSettings,&ApplyNotebookSettings,&NotebookSettingAvailable,
        &arms::ReadNotebookAlignment,&arms::SaveNotebookAlignment,&QueueNotebookAlignment,&PlaySetupVersion,&SavePlaySetup,&QueueHandFit,&TakeFitNotice,&controls::LoadingControls}));
    InstallDevConsole();
    InstallGameFixes();
    static const uint8_t rsPrologue[8] = { 0x51, 0x56, 0x8B, 0xF1, 0x83, 0x7E, 0x40, 0x00 };  // push ecx; push esi; mov esi,ecx; cmp [esi+40],0
    bool ok4 = PatchJmpN(A(0x104204A0), rsPrologue, 8, (void*)&Hook_DrvReset, (void**)&o_DrvReset);
    static const uint8_t tlPrologue[6] = { 0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF8 };   // push ebp; mov ebp,esp; and esp,-8
    bool ok5 = PatchJmpN(A(0x10399C90), tlPrologue, 6, (void*)&Hook_TreeLod, (void**)&o_TreeLod);
    static const uint8_t tmPrologue[7] = { 0x8B, 0x44, 0x24, 0x04, 0x83, 0xEC, 0x30 };   // mov eax,[esp+4]; sub esp,30h
    bool ok6 = PatchJmpN(A(0x103970E0), tmPrologue, 7, (void*)&Hook_TreeMake, (void**)&o_TreeMake);
    static uint8_t sdPrologue[9] = { 0x56, 0x8B, 0xF1, 0xC7, 0x06, 0, 0, 0, 0 };   // push esi; mov esi,ecx; mov [esi],vtable 10E48C8C
    *(uint32_t*)(sdPrologue + 5) = (uint32_t)A(0x10E48C8C);
    bool ok7 = PatchJmpN(A(0x10396CB0), sdPrologue, 9, (void*)&Hook_SlotDtor, (void**)&o_SlotDtor);
    LOG("hook TreeLod=%d TreeMake=%d SlotDtor=%d", ok5, ok6, ok7);
    static const uint8_t npPrologue[6] = { 0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF0 };   // push ebp; mov ebp,esp; and esp,-16
    bool ok8 = PatchJmpN(A(0x10367270), npPrologue, 6, (void*)&Hook_NearProj, (void**)&o_NearProj);
    LOG("hook NearProj=%d", ok8);
    static const uint8_t r2Prologue[6] = { 0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF0 };
    bool ok9 = PatchJmpN(A(0x10341BB0), r2Prologue, 6, (void*)&Hook_Render2DView, (void**)&o_Render2DView);
    LOG("hook Render2DView=%d", ok9);
    LOG("hooks: RenderViewport=%d Present=%d RenderFrame=%d DrvReset=%d", ok1, ok2, ok3, ok4);
}

extern "C" __declspec(dllexport) HRESULT WINAPI DirectInput8Create(HINSTANCE,DWORD,REFIID,LPVOID*,LPUNKNOWN);
#include "motion_mouse.h"
typedef HRESULT (WINAPI *DirectInput8Create_t)(HINSTANCE, DWORD, REFIID, LPVOID*, LPUNKNOWN);
static DirectInput8Create_t o_DI8Create = nullptr;

extern "C" __declspec(dllexport) HRESULT WINAPI DirectInput8Create(HINSTANCE h, DWORD v, REFIID r, LPVOID* o, LPUNKNOWN u) {
    if (!o_DI8Create) {
        char path[MAX_PATH]; GetSystemDirectoryA(path, MAX_PATH); strcat(path, "\\dinput8.dll");
        HMODULE real = LoadLibraryA(path);
        o_DI8Create = real ? (DirectInput8Create_t)GetProcAddress(real, "DirectInput8Create") : nullptr;
        LOG("real dinput8: %s %p", path, (void*)o_DI8Create);
        Install();
    }
    const HRESULT result=o_DI8Create ? o_DI8Create(h,v,r,o,u) : E_FAIL;
    LOG("VR mouse: create version=%lu iid=%08lx hr=%08lx",v,r.Data1,result);
    if(SUCCEEDED(result) && o && *o && !u) {
        if(freecam::Enabled() && (IsEqualGUID(r,IID_IDirectInput8A) || IsEqualGUID(r,IID_IDirectInput8W)))
            freecam::desktop::ObserveDirectInput(*o,&TrackedLookOwnsMouse);
        else motion_mouse::Attach(r,*o,&TrackedLookOwnsMouse);
    }
    return result;
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(inst);
        GetModuleFileNameA(inst, g_dir, MAX_PATH);
        char modulePath[MAX_PATH]; memcpy(modulePath, g_dir, sizeof(modulePath)); modulePath[MAX_PATH - 1] = 0;
        char* s = strrchr(g_dir, '\\'); if (s) s[1] = 0;
        InitializeCriticalSection(&g_logCs);
        char ip[MAX_PATH]; snprintf(ip, MAX_PATH, "%sfc2vr.ini", g_dir);
        g_diagLog = GetPrivateProfileIntA("VR", "DiagLog", 0, ip) != 0;
        jackalfix_vr::LoadOptions(ip);
        // Include disabled-plugin reports even without verbose diagnostics.
        bool sessionLog = g_diagLog || GetPrivateProfileIntA("VR", "Enable", 1, ip) != 0;
        for (const char* key : {"Profile", "DevKeys", "UseDiag", "BodyYawDiagnostics", "LegMotionTrace",
                                "LogHolsterZones", "DumpSkeleton", "PhoneDiag", "AutoVehicleTrace", "ShadowTestController", "AfwDebug"}) {
            if (GetPrivateProfileIntA("VR", key, 0, ip) != 0) { sessionLog = true; break; }
        }
        if (sessionLog || jackalfix_vr::requested) {
            char lp[MAX_PATH], pp[MAX_PATH];
            snprintf(lp, MAX_PATH, "%sfc2vr.log", g_dir);
            snprintf(pp, MAX_PATH, "%sfc2vr_prev.log", g_dir);
            // The start-up check can go on in a second process: that one adds to the same log.
            const bool goesOn = GetEnvironmentVariableA("FC2VR_CONTINUES", nullptr, 0) != 0;
            SetEnvironmentVariableA("FC2VR_CONTINUES", nullptr);
            if (!goesOn) MoveFileExA(lp, pp, MOVEFILE_REPLACE_EXISTING);
            g_log = fopen(lp, goesOn ? "a" : "w");
            LOG("FC2VR loaded (" FC2VR_VERSION "; build " FC2VR_BUILD_ID ", module=%s)", modulePath);
            if (!jackalfix_vr::requested) LOG("Jackal Fix VR: disabled by [JackalFix] Enabled=0");
            LogVA("startup");
        }
        // Record the address space of the process that loaded the VR mod.
        // A store handoff can start a different executable from the one we requested.
        {
            char path[MAX_PATH]{}, status[MAX_PATH]{};
            MEMORYSTATUSEX ms{ sizeof(ms) };
            const auto base = reinterpret_cast<const BYTE*>(GetModuleHandleW(nullptr));
            const auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
            const auto pe = reinterpret_cast<const IMAGE_NT_HEADERS32*>(base + dos->e_lfanew);
            const bool large = (pe->FileHeader.Characteristics & IMAGE_FILE_LARGE_ADDRESS_AWARE) != 0;
            const DWORD n = GetModuleFileNameA(nullptr, path, MAX_PATH);
            if (n && n < MAX_PATH && GlobalMemoryStatusEx(&ms)) {
                const char* slash = strrchr(path, '\\');
                const char* name = slash ? slash+1 : path;
                const unsigned total = unsigned(ms.ullTotalVirtual >> 20);
                LogWrite("startup: exe=%s pid=%lu LAA=%d address=%u MiB", name, GetCurrentProcessId(), int(large), total);
                // Only Ubisoft Connect installs request an Overview readout.
                bool report=false;
                const int length=snprintf(status, MAX_PATH, "%sfc2vr_install.txt", g_dir);
                if (length>0 && length<MAX_PATH) {
                    if (FILE* receipt=fopen(status,"r")) {
                        char line[96];
                        while(fgets(line,sizeof(line),receipt)) if(!strcmp(line,"ubisoft-startup=1\n")) {report=true;break;}
                        fclose(receipt);
                    }
                }
                if (report && snprintf(status, MAX_PATH, "%sfc2vr_4gb.txt", g_dir) < MAX_PATH) {
                    if (FILE* f = fopen(status, "w")) {
                        fprintf(f, "%s %d %u\n", name, int(large), total);
                        fclose(f);
                    }
                }
            }
        }
        {   // Apply the game's processor limit before Dunia starts.
            int lim = (int)GetPrivateProfileIntA("VR", "CoreLimit", 16, ip);
            DWORD_PTR pm = 0, sm = 0;
            // v234 test 71: CpuPlacement=1 - keep the game on the best cores before the limit picks the first ones:
            // Intel hybrid CPUs -> the performance cores (highest efficiency class), AMD X3D with two CCDs -> the cores
            // that share the largest L3 (the 3D V-Cache). Background work keeps the other cores.
            if (GetPrivateProfileIntA("VR", "CpuPlacement", 1, ip) && GetProcessAffinityMask(GetCurrentProcess(), &pm, &sm)) {
                DWORD len = 0; GetLogicalProcessorInformationEx(RelationAll, nullptr, &len);
                std::vector<uint8_t> buf(len);
                if (len && GetLogicalProcessorInformationEx(RelationAll, (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)buf.data(), &len)) {
                    DWORD_PTR best = 0; int bestClass = -1, classes = 0; bool seen[256] = {};
                    DWORD l3Size[16] = {}; DWORD_PTR l3Mask[16] = {}; int nl3 = 0;
                    for (DWORD o = 0; o < len; ) {
                        auto* e = (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)(buf.data() + o);
                        if (e->Relationship == RelationProcessorCore && e->Processor.GroupCount && e->Processor.GroupMask[0].Group == 0) {
                            int c = e->Processor.EfficiencyClass; if (!seen[c]) { seen[c] = true; ++classes; }
                            if (c > bestClass) { bestClass = c; best = 0; }
                            if (c == bestClass) best |= (DWORD_PTR)e->Processor.GroupMask[0].Mask;
                        } else if (e->Relationship == RelationCache && e->Cache.Level == 3 && e->Cache.GroupMask.Group == 0 && nl3 < 16) {
                            l3Size[nl3] = e->Cache.CacheSize; l3Mask[nl3] = (DWORD_PTR)e->Cache.GroupMask.Mask; ++nl3;
                        }
                        o += e->Size; if (!e->Size) break;
                    }
                    DWORD_PTR want = 0; const char* why = nullptr;
                    if (classes > 1 && (best & pm)) { want = best & pm; why = "performance cores"; }
                    else if (nl3 > 1) {
                        int b = 0; for (int i = 1; i < nl3; ++i) if (l3Size[i] > l3Size[b]) b = i;
                        bool differ = false; for (int i = 0; i < nl3; ++i) if (l3Size[i] != l3Size[b]) differ = true;
                        if (differ && (l3Mask[b] & pm)) { want = l3Mask[b] & pm; char t[64]; snprintf(t, sizeof t, "the cores with the %lu MB L3 cache", (unsigned long)(l3Size[b] >> 20)); static char tb[64]; memcpy(tb, t, sizeof tb); why = tb; }
                    }
                    if (want && want != pm) {
                        int n = 0; for (int b = 0; b < (int)(sizeof(DWORD_PTR) * 8); ++b) if (want & ((DWORD_PTR)1 << b)) ++n;
                        LOG("cpu placement: %s - %d logical processors, mask %08lx (%s)", why, n, (unsigned long)want, SetProcessAffinityMask(GetCurrentProcess(), want) ? "set" : "failed");
                    } else if (want) LOG("cpu placement: already on %s (mask %08lx)", why, (unsigned long)want);
                    else LOG("cpu placement: all cores are alike (%d efficiency class%s, %d L3 cache%s) - no change", classes, classes == 1 ? "" : "es", nl3, nl3 == 1 ? "" : "s");
                }
            }
            if (GetPrivateProfileIntA("VR", "CpuPriority", 0, ip))   // v234 test 71: above normal - background programs can't delay the game
                LOG("cpu priority: above normal (%s)", SetPriorityClass(GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS) ? "set" : "failed");
            if (lim > 0 && GetProcessAffinityMask(GetCurrentProcess(), &pm, &sm)) {
                DWORD_PTR m = 0; int n = 0, all = 0;
                for (int b = 0; b < (int)(sizeof(DWORD_PTR) * 8); ++b) if (pm & ((DWORD_PTR)1 << b)) { ++all; if (n < lim) { m |= (DWORD_PTR)1 << b; ++n; } }
                if (m && m != pm) LOG("core limit: %d of %d logical processors (%s)", n, all, SetProcessAffinityMask(GetCurrentProcess(), m) ? "set" : "failed");
                else LOG("core limit: %d logical processors in use (limit %d)", all, lim);
            }
        }
        { LARGE_INTEGER f; QueryPerformanceFrequency(&f); g_qpcToMs = 1000.0 / (double)f.QuadPart; }
        diag::Startup(ip);
        LoadConfig(); g_cullMode = g_cfg.cullMode; g_fovMode = g_cfg.symmetricFov ? ((g_cfg.overscanH > 0 || g_cfg.overscanV > 0) ? 2 : 1) : 0;
        LOG("tracking frame height-direction-1: HeightOffset=%.4f (positions only; directions untranslated)", g_cfg.heightOffset);
        // Windows display scaling makes this DPI-unaware game see a small virtual desktop. Its 1920x1080 window
        // then cannot fit, the size check fails every frame and fires the window-resized event each frame, which
        // (among other things) rebuilds all tree render data (~6 ms/frame). Declaring DPI awareness fixes the cause.
        if (g_cfg.enable && g_cfg.dpiAware) {
            typedef BOOL (WINAPI *SetCtx_t)(HANDLE);
            HMODULE u32 = LoadLibraryA("user32.dll");
            SetCtx_t setCtx = u32 ? (SetCtx_t)GetProcAddress(u32, "SetProcessDpiAwarenessContext") : nullptr;
            BOOL ok = setCtx ? setCtx((HANDLE)-4 /* PER_MONITOR_AWARE_V2 */) : FALSE;
            if (!ok) ok = SetProcessDPIAware();
            LOG("DPI awareness: %s", ok ? "on" : "failed");
        }
        // First-chance faults can be handled native pointer probes. Avoid
        // process-exit detours and noisy fault tracing in ordinary gameplay.
        // Actual unhandled-fault/watchdog reports remain available below.
        if(g_diagLog) {
            AddVectoredExceptionHandler(1, Veh);
            HookExport("kernelbase.dll", "TerminateProcess", (void*)&Hook_TerminateProcess, (void**)&o_TerminateProcess);
            HookExport("kernel32.dll", "ExitProcess", (void*)&Hook_ExitProcess, (void**)&o_ExitProcess);
        }
        if (g_diagLog && g_cfg.hangWatch) hang::Start(g_dir, true);
        Install();   // Dunia.dll is mapped and relocated when its import (us) initialises
        if(GetModuleHandleW(L"Dunia.dll") && !gameaddr::Verified())vr_startup::Schedule(6);
        else if(!jackalfix_vr::originalRunGame){LOG("startup check: the game's start function wasn't found");vr_startup::Schedule(0);}
    } else if (reason == DLL_PROCESS_DETACH) {
        radio::Shutdown();
        if (reserved) dlssfc2::OnProcessExit();
        if (!g_diagLog) return TRUE;
        LOG("process exiting (thread %lu); Dunia frames on this stack:", GetCurrentThreadId());
        uintptr_t esp; __asm__ volatile("movl %%esp, %0" : "=r"(esp));
        LogDuniaStack((const uintptr_t*)esp, 4096);
    }
    return TRUE;
}

static SHORT DevKey(int vk) { return g_cfg.devKeys ? GetAsyncKeyState(vk) : 0; }
