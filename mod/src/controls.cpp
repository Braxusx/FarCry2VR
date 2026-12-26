// controls.cpp - Quest/Touch motion controllers -> the game's own Xbox gamepad input.
// Dunia reads the pad through XInputGetState (xinput1_3 ordinal 2) and rumbles it through XInputSetState
// (ordinal 3). Both imports are redirected here: while VR controllers are active, pad 0 is synthesised from them,
// so the game's gamepad bindings, hints and menus all work unchanged.
#include "controls.h"
#include "radio.h"
#include "notebook.h"
#include "dealer_controls.h"
#include "arms.h"
#include "wristwatch.h"
#include "common/optic_trials.h"
#include "xr.h"
#include "log.h"
#include "gameaddr.h"
#include "vehicle_player.h"
#include "vehicle_speed.h"
#include "freecam.h"
#include "freecam_desktop_input.h"
#include "common/freecam_input.h"
#include "common/diagnostic_hold.h"
#include "common/action_context.h"
#include "common/walk_resume.h"
#include "common/arm_swing.h"
#include "common/motion_steering.h"
#include "common/turret_motion.h"
#include "common/turret_grab.h"
#include "common/native_axis_gate.h"
#include "common/native_sprint_gate.h"
#include "common/native_steering_response.h"
#include "common/native_gog_address.h"
#include "common/driving_controls.h"
#include "common/driving_sidearm.h"
#include "common/vehicle_grip_use.h"
#include "common/notebook_controls.h"
#include "common/gameplay_input.h"
#include "common/binding_capture.h"
#include "common/manual_pistol.h"
#include "common/weapon_holsters.h"
#include "common/shoulder_frame.h"
#include "common/physical_crouch.h"
#include "common/prone.h"
#include "common/headset_body_yaw.h"
#include "common/ammo_pouch.h"
#include <atomic>
#include <xinput.h>
#include <mmsystem.h>
#include <mutex>
#include <cmath>
#include <cstring>
#include <cstdio>

namespace controls {
static std::atomic<int> g_nitroSoundVolume{fc2vr::nitro_audio::DefaultVolume};

void SetNitroSoundVolume(int percent) {
    g_nitroSoundVolume.store(std::clamp(percent,0,fc2vr::nitro_audio::MaxVolume),std::memory_order_relaxed);
}

static std::vector<uint8_t> LoadNitroCue() {
    constexpr wchar_t filename[]=L"fc2vr_nitro_start.wav";
    wchar_t path[MAX_PATH]{};
    const DWORD length=GetModuleFileNameW(nullptr,path,MAX_PATH);
    wchar_t* slash=length && length<MAX_PATH ? wcsrchr(path,L'\\') : nullptr;
    if(!slash || size_t(slash+1-path)+std::size(filename)>MAX_PATH) return {};
    std::memcpy(slash+1,filename,sizeof(filename));
    FILE* file=_wfopen(path,L"rb");
    if(!file) return {};
    std::vector<uint8_t> wave(fc2vr::nitro_audio::MaxWaveSize+1);
    const size_t bytes=fread(wave.data(),1,wave.size(),file);
    fclose(file);
    wave.resize(bytes);
    if(!fc2vr::nitro_audio::ValidWave(wave)) return {};
    return wave;
}

static void PlayNitroCue() {
    const int volume=g_nitroSoundVolume.load(std::memory_order_relaxed);
    if(!volume) return;
    static const auto source=LoadNitroCue();
    // WinMM may still be reading the buffer after playback is submitted.
    // Cache each used gain once and keep submitted audio immutable.
    static std::array<std::vector<uint8_t>,fc2vr::nitro_audio::MaxVolume+1> waves;
    static std::mutex waveLock;
    std::lock_guard<std::mutex> guard(waveLock);
    auto& wave=waves[volume];
    if(wave.empty() && !source.empty())
        wave=fc2vr::nitro_audio::WithVolume(source,volume);
    if(wave.empty() || !PlaySoundA(reinterpret_cast<const char*>(wave.data()),nullptr,
                                  SND_MEMORY|SND_ASYNC|SND_NODEFAULT)) {
        static bool reported=false;
        if(!reported) LOG("vehicle nitro: start cue unavailable");
        reported=true;
    }
}
static volatile float g_rtValue = 0;
static volatile bool g_mono = false, g_monoFace = false;   // v212 monocular: out (the aim button held for the game), at the face (scope view, trigger tags)
bool MonocularOut() { return g_mono; }
bool MonocularAtFace() { return g_mono && g_monoFace; }
static volatile bool g_flash = false;
static volatile LONG g_recenterReq = 0;   // v222
static std::atomic<ULONGLONG> g_bodyResetAt{0};
bool TakeBodyResetRequest() {
    const auto at=g_bodyResetAt.exchange(0);
    return at && GetTickCount64()-at<250;
}
static volatile LONG g_shadowTestReq = 0;
static fc2vr::diagnostics::HoldButton g_shadowTestHold;
bool TakeShadowTestToggle() {
    const DWORD requested = (DWORD)InterlockedExchange(&g_shadowTestReq, 0);
    return requested && GetTickCount() - requested < 250 && xr::InputCurrent();
}
bool TakeRecenterRequest() { return InterlockedExchange(&g_recenterReq, 0) != 0; }   // v220 flashlight switched on
bool FlashlightOn() { return g_flash; }
float RightTriggerValue() { return g_rtValue; }

static Config g_c;
namespace bindings = fc2vr::gameplay_bindings;
static uint32_t g_bindingDown=0;
static fc2vr::pistol::ChargingTriggerRoute g_chargingRoute;
static std::atomic<void*> g_chargingTriggerOwner{nullptr};
bool ChargingTriggerClaimed(void* weapon) { return weapon && g_chargingTriggerOwner.load()==weapon; }
static bool g_bindingContext=false,g_bindingContextKnown=false,g_reloadDown=false;
static bool g_mortarReloadClaimed=false;
// Both retail IED bindings act on a press. A still-squeezed trigger must never
// become a new command after a weapon, mode, focus or tracked-hand change.
struct IedTrigger {
    fc2vr::authority::RearmGate gate;
    uint64_t handGeneration=0;
    bool down=false;
    bool Update(float value,bool tracked,uint64_t generation) {
        if(handGeneration!=generation) {gate.Clear();down=false;handGeneration=generation;}
        if(!gate.Update(tracked && std::isfinite(value),value<=.15f)) {
            down=false;
            return false;
        }
        down=value>(down?.35f:.6f);
        return down;
    }
};
static struct {
    IedTrigger changeMode,use;
    uintptr_t owner=0;
    int mode=-1;
    bool reserved=false;
} g_iedInput;
struct IedPlacementGrip {
    uintptr_t owner=0;
    uint64_t handGeneration=0,pressed=0;
    bool animating=false;
};
static IedPlacementGrip g_iedPlacement;
static std::atomic<bool> g_iedHeld{false};
bool IedControls() { return g_iedHeld.load() && xr::InputCurrent(); }
static bindings::TapHold g_cycleButton,g_healButton,g_utilityButton;
static bool g_utilityChord=false,g_utilityClickDown=false,g_utilityCancelled=false;
typedef DWORD (WINAPI *XGetState_t)(DWORD, XINPUT_STATE*);
typedef DWORD (WINAPI *XSetState_t)(DWORD, XINPUT_VIBRATION*);
static XGetState_t o_GetState = nullptr;
static XSetState_t o_SetState = nullptr;
static volatile LONG g_active = 0;     // VR controllers are driving pad 0

// ---------------------------------------------------------------- IAT patch
static bool PatchIat(HMODULE mod, const char* dll, WORD ordinal, void* hook, void** orig) {
    uint8_t* base = (uint8_t*)mod;
    auto* dos = (IMAGE_DOS_HEADER*)base; auto* nt = (IMAGE_NT_HEADERS*)(base + dos->e_lfanew);
    auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return false;
    bool done = false;
    for (auto* imp = (IMAGE_IMPORT_DESCRIPTOR*)(base + dir.VirtualAddress); imp->Name; ++imp) {
        if (_stricmp((const char*)(base + imp->Name), dll) != 0) continue;
        auto* names = (IMAGE_THUNK_DATA*)(base + (imp->OriginalFirstThunk ? imp->OriginalFirstThunk : imp->FirstThunk));
        auto* iat = (IMAGE_THUNK_DATA*)(base + imp->FirstThunk);
        for (; names->u1.AddressOfData; ++names, ++iat) {
            if (!IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal) || IMAGE_ORDINAL(names->u1.Ordinal) != ordinal) continue;
            DWORD old; VirtualProtect(&iat->u1.Function, sizeof(void*), PAGE_READWRITE, &old);
            if (!*orig) *orig = (void*)iat->u1.Function;
            iat->u1.Function = (ULONG_PTR)hook;
            VirtualProtect(&iat->u1.Function, sizeof(void*), old, &old);
            done = true;
        }
    }
    return done;
}

// ---------------------------------------------------------------- small math (OpenXR LOCAL: +Y up, -Z forward)
struct V { float x, y, z; };
static V Rot(const XrQuaternionf& q, V v) {
    V u{ q.x, q.y, q.z }; float s = q.w;
    float d = u.x * v.x + u.y * v.y + u.z * v.z, uu = u.x * u.x + u.y * u.y + u.z * u.z;
    V c{ u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x };
    return { 2 * d * u.x + (s * s - uu) * v.x + 2 * s * c.x, 2 * d * u.y + (s * s - uu) * v.y + 2 * s * c.y, 2 * d * u.z + (s * s - uu) * v.z + 2 * s * c.z };
}

// ---------------------------------------------------------------- mapping state (game thread)
namespace holsters=fc2vr::holsters;
using Zone=holsters::Zone;
constexpr Zone Z_NONE=holsters::None,Z_SHOULDER=holsters::RightShoulder,Z_HIP=holsters::Hip,Z_CHEST=holsters::Chest;
static Zone g_hoverZone=Z_NONE;
static holsters::Hold g_weaponHold;
static holsters::ThrowAccess g_throwAccess;
static std::atomic<uint64_t> g_throwAccessUntil{0};
static volatile LONG g_throwComputed=0;
static fc2vr::throwing::State g_physicalThrow;
static SRWLOCK g_physicalLock=SRWLOCK_INIT;
static fc2vr::throwing::Release g_physicalRelease{};
static bool g_physicalPending=false;
static fc2vr::authority::Stamp g_throwVisualSource{};
static float g_throwVisual[7]{};static int g_throwVisualKind=0;static bool g_throwVisualHeld=false;static uint64_t g_throwVisualTick=0;
static std::atomic<int> g_physicalHand{-1};
static std::atomic<unsigned> g_physicalClaim{0};
static std::atomic<uint64_t> g_physicalUntil{0};
static volatile bool g_rightFree = false;
static uint8_t g_titleConsumed[2]{};
static fc2vr::notebook_controls::HandRearm g_notebookRearm[2],g_alignmentRearm[2];
static fc2vr::input::WalkResume g_walkResume;
static fc2vr::dealer::Navigation g_dealer;
static std::atomic<uint64_t> g_holdPublication{0}; // packed tick and intent: one coherent read
static bool g_holsterArmed=false;
static int g_pendingSlot=-1;
static ULONGLONG g_pendingSlotUntil=0;
static const char* ZoneName(int z) { static const char* n[] = { "none", "right shoulder", "right hip", "left hip", "left shoulder", "chest" }; return n[z]; }
struct Pulse { WORD btn = 0; ULONGLONG until = 0; };
static Pulse g_pulse[4];
static void PulseBtn(WORD b, ULONGLONG now, int ms = 90) { for (auto& p : g_pulse) if (p.until <= now) { p.btn = b; p.until = now + ms; return; } }

static bool g_crouchDown = false, g_sightOn = false; static volatile ULONGLONG g_usePulse = 0;
static bool g_lGripDown = false, g_lGripNoUse = false; static volatile bool g_leftClaimed = false;
static bool g_rGripDown = false, g_rGripAim = false;        // right grip held; started outside a holster zone (= iron sight)
static bool g_lTrigDown = false, g_lTrigGrenade = false;
static volatile int g_aimHand = -1; static volatile LONG g_throwRelease = 0, g_throwFire = 0;
static bool g_bDown = false, g_bHoldFired = false; static ULONGLONG g_bTime = 0;
static int g_shoulderNext = 0;                               // 0 = primary next, 1 = special next
static volatile bool g_sightsAllowed = true;
static std::atomic<void*> g_supportedWeapon{nullptr};
static int g_cycle = 0; static volatile bool g_mapOpen = false; static volatile bool g_zoneNow = false;
static const WORD kSlots[4] = { XINPUT_GAMEPAD_DPAD_LEFT /*primary*/, XINPUT_GAMEPAD_DPAD_RIGHT /*secondary*/,
                                XINPUT_GAMEPAD_DPAD_DOWN /*special*/, XINPUT_GAMEPAD_DPAD_UP /*machete*/ };
static XINPUT_GAMEPAD g_last{},g_lastEmitted{}; static DWORD g_packet = 1;
static bool g_haveEmitted=false,g_lastHeadMove=false;
static int g_lastZoneLogged = -1;

struct BodyForward {
    fc2vr::tracking::Vec3 direction{0,0,-1};
    bool valid=false,anatomical=false;
};
static SRWLOCK g_bodyForwardLock=SRWLOCK_INIT;
static BodyForward g_bodyReference;
static volatile float g_moveMag=0;
static BodyForward ReadBodyForward() {
    AcquireSRWLockShared(&g_bodyForwardLock);
    auto body=g_bodyReference;
    ReleaseSRWLockShared(&g_bodyForwardLock);
    body.direction=fc2vr::body_yaw::RotateForward(body.direction,arms::AppliedBodyYaw());
    return body;
}
static V HolsterForward(const XrPosef& head,const BodyForward& body) {
    return g_c.holsterLayout && body.valid ? V{body.direction.x,0,body.direction.z} : Rot(head.orientation,{0,0,-1});
}
static bool BodyPoint(const xr::HandState& r,const XrPosef& head,holsters::Point& point) {
    if (!r.gripValid) return false;
    const auto body=ReadBodyForward();
    V hf=HolsterForward(head,body);
    float hl = sqrtf(hf.x * hf.x + hf.z * hf.z); if (hl < 1e-4f) return false;
    V fwd{ hf.x / hl, 0, hf.z / hl }, right{ -fwd.z, 0, fwd.x };
    fc2vr::tracking::Vec3 anchor{head.position.x,head.position.y,head.position.z};
    if(g_c.holsterLayout && body.valid && body.anatomical) {
        const V forward=Rot(head.orientation,{0,0,-1}),up=Rot(head.orientation,{0,1,0});
        if(!fc2vr::shoulder::Anchor(anchor,{forward.x,forward.y,forward.z},{up.x,up.y,up.z},
            {fwd.x,0,fwd.z},1,anchor)) return false;
    }
    V d{ r.grip.position.x-anchor.x,r.grip.position.y-anchor.y,r.grip.position.z-anchor.z };
    float f = d.x * fwd.x + d.z * fwd.z, rt = d.x * right.x + d.z * right.z, up = d.y;
    point={xr::LeftHanded()?-rt:rt,up,f};return true;
}
static Zone RightHandZone(const xr::HandState& r, const XrPosef& head) {
    holsters::Point p{};if(!BodyPoint(r,head,p))return Z_NONE;
    const float rt=p.right,up=p.up,f=p.forward;
    if(g_c.holsterLayout) return holsters::Reach({rt,up,f},g_c.holsterReach,g_c.holsterHipDepth,g_hoverZone);
    if (f < g_c.shoulderFwd && up > g_c.shoulderUp && rt > 0.0f) return Z_SHOULDER;          // reach over the right shoulder
    if (up < g_c.hipUp && up > -1.15f && rt > .05f && rt < .55f && f > -.30f && f < .35f) return Z_HIP;                                // reachable hip; no controller-angle requirement
    if (up < g_c.chestUpMax && up > g_c.chestUpMin && f > -0.05f && f < 0.35f && fabsf(rt) < 0.2f) return Z_CHEST;
    return Z_NONE;
}

static inline SHORT Axis(float v) { v = v > 1 ? 1 : v < -1 ? -1 : v; return (SHORT)lroundf(v * 32767.0f); }

// ---------------------------------------------------------------- vehicles: the game's active action map
// The player's input object keeps a stack of action maps (Config\InputActionMap*.xml); the top one says what the
// controls do now: "driving" (driver seat), "passenger", "using_mounted_weapon" (turrets), ... Its name id (the
// engine's CRC32 of the name, 0x10229400) sits at +0x68 of the map. Path, as the game's SetPlayerActionMap
// (0x1058F930): [0x11645578] -> +4 -> [0] -> +4 -> +0xE4 = stack; 0x104F0720(stack, -1) = top map.
static uintptr_t g_base = 0;
static inline uintptr_t GA(uintptr_t va) { uint32_t v = gameaddr::Xlate((uint32_t)va); return v ? g_base + (v - 0x10000000) : 0; }
static inline uintptr_t NGA(uintptr_t va) { return gameaddr::LocalAddress(g_base,uint32_t(va)); }
struct MapName { const char* name; int mode; uint32_t id; };
static MapName g_maps[] = {
    { "driving", 1, 0 }, { "map_driving", 1, 0 },
    { "passenger", 2, 0 }, { "in_vehicle", 2, 0 }, { "ied_in_vehicle", 2, 0 }, { "vehicle_transitions", 2, 0 },
    { "using_mounted_weapon", 2, 0 }, { "paragliderdriving", 2, 0 },
    { "gameplay", 0, 0 }, { "default", 0, 0 }, { "mortar", 0, 0 }, { "ied", 0, 0 },
    { "buddydown", 0, 0 }, { "buddydown_cradle", 0, 0 }, { "buddydown_execute", 0, 0 }, { "ladder", 0, 0 }, { "watch", 0, 0 }, { "menus", 0, 0 }, { "pausemenu", 0, 0 },
    { "cinematic", 0, 0 }, { "mapcompass", 0, 0 }, { "lyingdown", 0, 0 }, { "machete_finish", 0, 0 }, { "healPlayer", 0, 0 },
    { "briefing", 0, 0 }, { "briefinginteraction", 0, 0 }, { "briefing_no_map", 0, 0 }, { "map_briefing", 0, 0 },
};
static volatile bool g_interactionMap=false, g_locomotionMap=false;
static volatile bool g_handPresentation=false,g_walkingBriefing=false;
static std::atomic<uint64_t> g_briefingCrouchAt{0};
static bool g_briefingCrouchArmed=false;
static std::atomic<bool> g_freecamMap{false};
static volatile bool g_mortarMap=false,g_iedMap=false,g_buddyMap=false;
static constexpr uint32_t kLoadingActionMap=0x405707AEu;
static volatile uint32_t g_actionMapId=0;
static std::atomic<bool> bedWatchMap{false};
bool BedWatchControls() { return bedWatchMap.load(); }
static uint32_t g_iedMapId=0,g_cinematicMapId=0;
static volatile int g_vehMode = 0; static volatile bool g_mounted = false; static volatile bool g_normalMap = true; static volatile bool g_menuMap = false; static volatile int g_mapCompass = -1; static volatile bool g_itemMap = false; static volatile bool g_loadingMap = false;   // -1 unknown, else the game's map action map is (1) / is not (0) up
static uint32_t TopActionMap() {
    if (!g_base) return 0;
    auto ok = [](const void* p, size_t n) { return p && !IsBadReadPtr(p, n); };
    uint8_t** pD = (uint8_t**)GA(0x11645578); if (!ok(pD, 4)) return 0;
    uint8_t* D = *pD; if (!ok(D, 12) || *(int*)(D + 8) == 0) return 0;
    uint8_t** arr = *(uint8_t***)(D + 4); if (!ok(arr, 4)) return 0;
    uint8_t* p0 = arr[0]; if (!ok(p0, 8)) return 0;
    uint8_t* inner = *(uint8_t**)(p0 + 4); if (!ok(inner, 0x120)) return 0;
    uint8_t* st = inner + 0xE4;
    if (*(uint32_t*)(st + 0x30) == 0 || *(uint32_t*)(st + 0x30) > 64 || !ok(*(void**)(st + 0x2C), *(uint32_t*)(st + 0x30) * 16)) return 0;
    typedef uint8_t* (__fastcall *Top_t)(void* stack, void* edx, int prio);
    uint8_t* m = ((Top_t)GA(0x104F0720))(st, nullptr, -1);
    return ok(m, 0x6C) ? *(uint32_t*)(m + 0x68) : 0;
}
static volatile bool g_cinematicMap = false;
static volatile bool g_vehicleSeatMap = false;   // driver or passenger seat (the vehicle radio plays there)
bool RadioSeat() { return g_vehicleSeatMap; }
static void UpdateVehicleMode() {
    static bool ids = false;
    if (!ids && g_base) {
        typedef uint32_t (__cdecl *Crc_t)(const char*);
        for (auto& m : g_maps) {
            m.id = ((Crc_t)GA(0x10229400))(m.name);
            if(fc2vr::input::IedMap(m.name)) g_iedMapId=m.id;
            if(!std::strcmp(m.name,"cinematic")) g_cinematicMapId=m.id;
        }
        ids = true;
    }
    uint32_t id = TopActionMap();
    g_actionMapId=id;
    static uint32_t last = 1;
    int mode = 0; const char* nm = nullptr;
    for (auto& m : g_maps) if (m.id == id) { mode = m.mode; nm = m.name; break; }
    g_loadingMap = id == 0 || id == kLoadingActionMap;
    g_vehicleSeatMap = nm && (mode == 1 || !strcmp(nm, "passenger") || !strcmp(nm, "in_vehicle") || !strcmp(nm, "ied_in_vehicle"));
    if (id != last) { last = id; if (nm) LOG("controls: action map %s (%s)", nm, mode == 1 ? "driving" : mode == 2 ? "vehicle seat / mounted" : "on foot"); else LOG("controls: action map %08x", id); }
    if (mode != g_vehMode) { g_vehMode = mode; }
    g_mortarMap=fc2vr::input::MortarMap(nm);
    g_iedMap=fc2vr::input::IedMap(nm);
    g_buddyMap=nm && (!strcmp(nm,"buddydown") || !strcmp(nm,"buddydown_cradle") || !strcmp(nm,"buddydown_execute"));
    g_normalMap = id == 0 || (nm && (!strcmp(nm, "default") || !strcmp(nm, "gameplay"))) || g_mortarMap || g_iedMap;
    const auto context=fc2vr::input::OnFootContext(nm);
    g_interactionMap=context.interaction; g_locomotionMap=context.locomotion;
    g_handPresentation=fc2vr::input::HandPresentation(nm);
    g_walkingBriefing=fc2vr::input::WalkingBriefing(nm);
    bedWatchMap=nm && !strcmp(nm,"watch");
    if (freecam::Enabled()) g_freecamMap=fc2vr::input::FreecamWorld(nm);
    g_menuMap = nm && (!strcmp(nm, "pausemenu") || !strcmp(nm, "menus"));
    g_cinematicMap = nm && (!strcmp(nm,"cinematic") || !strcmp(nm,"lyingdown") || !strcmp(nm,"vehicle_transitions"));
    g_mounted = nm && !strcmp(nm, "using_mounted_weapon");
    g_itemMap = nm && (!strcmp(nm, "watch") || !strcmp(nm, "mapcompass") || !strcmp(nm, "map_driving") || !strcmp(nm, "pausemenu") || !strcmp(nm, "menus") || !strcmp(nm, "cinematic") || !strcmp(nm, "healPlayer"));
    if(nm && !strcmp(nm,"map_briefing")) g_itemMap=true;
    g_mapCompass = id == 0 ? -1 : (nm && (!strcmp(nm, "mapcompass") || !strcmp(nm, "map_driving") || !strcmp(nm,"map_briefing"))) ? 1 : 0;
}
int VehicleMode() { return g_vehMode; }
static bool CachedIedPressIsCurrent() {
    // Dunia may switch maps or finish a mode animation between two polls of
    // the same XR sample. Only a confirmed device may deliver a cached press.
    if(!g_iedMapId || TopActionMap()!=g_iedMapId) return !g_iedInput.reserved;
    if(!g_iedHeld.load()) return false;
    uintptr_t owner=0;
    const int mode=arms::IedMode(owner);
    return mode>=0 && owner==g_iedInput.owner && mode==g_iedInput.mode;
}
static volatile LONG g_passiveRide = 0;
void SetPassiveRide(bool riding) { InterlockedExchange(&g_passiveRide,riding ? 1 : 0); }
bool PassiveRide() { return g_vehMode == 0 && g_normalMap && !g_loadingMap && InterlockedCompareExchange(&g_passiveRide,0,0) != 0; }
int ThrowAimHand() { return g_aimHand; }
int TakeThrowRelease() { return (int)InterlockedExchange(&g_throwRelease, 0); }
void FireThrow() { InterlockedExchange(&g_throwFire, 1); }
bool ThrowNeedsInventory() {return xr::InputCurrent() && GetTickCount64()<g_throwAccessUntil.load();}
void ThrowComputed() {InterlockedExchange(&g_throwComputed,1);if(g_physicalUntil.load())g_physicalUntil=GetTickCount64()+350;}
// The display pairs the same inventory identity with the hand that acquired it.
static fc2vr::throwing::Inventory g_throwInventory;
static struct {
    uintptr_t heldItem=0;
    uint64_t heldTick=0;
    int hand=-1;
} g_throwHud;
void PublishThrowable(uintptr_t item,int kind,unsigned busyHands,int count) {
    AcquireSRWLockExclusive(&g_physicalLock);
    g_throwInventory={kind?item:0,kind,count,busyHands,GetTickCount64()};
    ReleaseSRWLockExclusive(&g_physicalLock);
}
unsigned WorldGripHands() {
    AcquireSRWLockShared(&g_physicalLock);
    const auto hands=g_throwInventory.Current(GetTickCount64())?g_throwInventory.busyHands:0u;
    ReleaseSRWLockShared(&g_physicalLock);
    return hands;
}
int PhysicalThrowHand() {return xr::InputCurrent()?g_physicalHand.load():-1;}
int PhysicalThrowKind() {
    if(!xr::InputCurrent()) return 0;
    AcquireSRWLockShared(&g_physicalLock);
    const int kind=g_throwHud.hand>=0 && g_throwInventory.item==g_throwHud.heldItem?g_throwInventory.kind:0;
    ReleaseSRWLockShared(&g_physicalLock);
    return kind;
}
bool ReadHeldThrowableHud(int& hand,int& count) {
    if(!xr::InputCurrent())return false;
    AcquireSRWLockShared(&g_physicalLock);
    const auto now=GetTickCount64();
    const bool valid=g_throwHud.hand>=0 && g_throwInventory.item && g_throwInventory.item==g_throwHud.heldItem
        && g_throwInventory.count>=0 && g_throwInventory.Current(now) && now-g_throwHud.heldTick<100;
    if(valid){hand=g_throwHud.hand;count=g_throwInventory.count;}
    ReleaseSRWLockShared(&g_physicalLock);
    return valid;
}
bool PhysicalThrowClaimed(int hand) {return hand>=0 && hand<2 && (g_physicalClaim.load()&(1u<<hand));}
bool TakePhysicalThrow(fc2vr::throwing::Release& release) {
    AcquireSRWLockExclusive(&g_physicalLock);const bool have=g_physicalPending;
    if(have)release=g_physicalRelease;g_physicalPending=false;ReleaseSRWLockExclusive(&g_physicalLock);return have;
}
bool PhysicalThrowVisual(float pose[7],int& kind,bool& held,const fc2vr::authority::Stamp* frame) {
    if(!xr::InputCurrent())return false;
    AcquireSRWLockShared(&g_physicalLock);
    const auto now=GetTickCount64();
    // Both the native attachment and the fallback mesh use this presentation query.
    // Leave pouch hit testing, held items and pending throws alone.
    const bool valid=g_throwVisualKind && (g_throwVisualHeld || !fc2vr::prone::Active()) && now>=g_throwVisualTick && now-g_throwVisualTick<100
        && (!frame || (frame->generation==g_throwVisualSource.generation
            && frame->focused && frame->synced && g_throwVisualSource.focused && g_throwVisualSource.synced
            && now>=frame->receivedMs && now-frame->receivedMs<=fc2vr::authority::MaxAgeMs));
    if(valid){memcpy(pose,g_throwVisual,sizeof g_throwVisual);kind=g_throwVisualKind;held=g_throwVisualHeld;}
    ReleaseSRWLockShared(&g_physicalLock);return valid;
}
static holsters::Point g_magazineCenter{};
static fc2vr::tracking::BodyOwner g_magazineOwner{};
static xr::InputStamp g_magazineSource{};
static bool g_magazineNear=false;
static uintptr_t g_magazineSeat=0;
static uint64_t g_magazineTick=0,g_magazineEpoch=0;
static fc2vr::ammo_pouch::State g_ammoPouch;
static std::atomic<bool> g_ammoPouchClaim{false};
static char g_ammoPouchIni[MAX_PATH]{};
bool AmmoPouchAdjusting() {return g_ammoPouchClaim.load();}
static void ReadAmmoPouch() {
    char text[128]{};
    if(g_ammoPouchIni[0])GetPrivateProfileStringA("VR","AmmoPouchPosition","",text,sizeof text,g_ammoPouchIni);
    g_ammoPouch.Load(fc2vr::ammo_pouch::Parse(text));g_ammoPouchClaim=false;
}
static void LoadAmmoPouch() {
    HMODULE module=nullptr;g_ammoPouchIni[0]=0;
    if(GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCSTR>(&Install),&module)) {
        const DWORD count=GetModuleFileNameA(module,g_ammoPouchIni,MAX_PATH);
        char* slash=count&&count<MAX_PATH?strrchr(g_ammoPouchIni,'\\'):nullptr;
        if(slash&&size_t(slash+1-g_ammoPouchIni)+sizeof("fc2vr.ini")<=MAX_PATH)strcpy(slash+1,"fc2vr.ini");
        else g_ammoPouchIni[0]=0;
    }
    ReadAmmoPouch();
}
static bool SaveAmmoPouch(fc2vr::holsters::Point position) {
    if(!g_ammoPouchIni[0])return false;
    char text[96],readback[96]{};fc2vr::ammo_pouch::Format(position,text,sizeof text);
    if(!WritePrivateProfileStringA("VR","AmmoPouchPosition",text,g_ammoPouchIni))return false;
    GetPrivateProfileStringA("VR","AmmoPouchPosition","",readback,sizeof readback,g_ammoPouchIni);
    return strcmp(text,readback)==0;
}
bool PistolMagazinePouch(fc2vr::body_gear::Pouch& pose,bool& isNear) {
    AcquireSRWLockShared(&g_physicalLock);
    const bool valid=g_magazineTick && GetTickCount64()-g_magazineTick<150;
    const auto center=g_magazineCenter;
    const auto source=g_magazineSource;
    const auto owner=g_magazineOwner;
    const auto epoch=g_magazineEpoch;
    const auto seat=g_magazineSeat;
    const bool handNearPouch=g_magazineNear;
    ReleaseSRWLockShared(&g_physicalLock);
    fc2vr::body_gear::Space chest;
    if(!valid || !xr::InputCurrent(source) || !arms::ReadBodyGearSpace(xr::CurrentInputStamp(),chest,seat)
        || !chest.owner.Matches(owner.skeleton,owner.graphics) || chest.roomEpoch!=epoch) return false;
    pose=chest.Place(center);isNear=handNearPouch;return true;
}
static void HolsterCue(int hand,float strength,float seconds) {
    if(g_c.holsterHaptics && g_c.rumble>0) xr::Haptic(hand,strength*g_c.rumble,seconds);
}
static void UpdatePhysicalThrow(const xr::HandState* hands,bool allowed,const xr::InputStamp& stamp,uint64_t now) {
    fc2vr::throwing::Input in;in.source=stamp;
    fc2vr::body_gear::Space gear;
    const auto seat=arms::ManualPistolReloadActive() && DrivingSidearm() ? DriverSidearmSeat() : 0;
    const bool haveChest=(allowed || seat) && arms::ReadBodyGearSpace(stamp,gear,seat);
    auto contact=[&](const xr::HandState& h,holsters::Point& p) {
        const auto& pos=h.grip.position;
        return haveChest && h.gripValid && gear.Point({pos.x,pos.y,pos.z},p);
    };
    holsters::Point left{};
    const bool leftValid=hands[0].active && hands[0].poseAuthority && xr::InputCurrent(stamp,0)
        && !g_notebookRearm[0].squeeze.waiting && contact(hands[0],left);
    fc2vr::ammo_pouch::Input pouchInput;
    pouchInput.source=stamp;pouchInput.now=now;pouchInput.owner=arms::EquippedWeapon().owner;
    // A pistol reload reserves the support input while its magazine is still
    // sitting in the pouch. That broad reservation is not a held-object claim.
    const bool heldAmmo=arms::ManualAmmoHandBusy();
    const bool pistolPouchClaim=arms::ManualPistolLeftBusy()&&!heldAmmo&&!arms::PhysicalUnjamActive();
    // Grip and trigger need not cross their thresholds on the same sample.
    // A grip-first pickup still belongs to the ammo pouch until the hand
    // leaves it. Claiming the chord returns that unspent ammo through the
    // reload owner's normal cancellation path, without an inventory transfer.
    pouchInput.allowed=allowed&&haveChest&&(arms::ManualAmmoPouchAvailable()||heldAmmo)
        &&(!g_leftClaimed||g_ammoPouch.Claimed()||pistolPouchClaim||(heldAmmo&&!arms::PhysicalUnjamActive()))
        &&g_aimHand<0&&!PhysicalThrowClaimed(0);
    pouchInput.tracked=leftValid;pouchInput.hand=left;pouchInput.grip=hands[0].squeeze;pouchInput.trigger=hands[0].trigger;
    const auto pouchEvent=g_ammoPouch.Step(pouchInput);g_ammoPouchClaim=pouchEvent.claimed;
    if(pouchEvent.unlock) {xr::Haptic(0,.65f,.075f);LOG("ammo-pouch-160: unlocked for support-hand repositioning");}
    if(pouchEvent.save) {
        const bool saved=SaveAmmoPouch(pouchEvent.position);
        xr::Haptic(0,saved?.45f:.15f,saved?.045f:.12f);
        LOG("ammo-pouch-160: released position %.4f %.4f %.4f saved=%d",pouchEvent.position.right,pouchEvent.position.up,pouchEvent.position.forward,saved);
    }
    const auto center=pouchEvent.position;
    AcquireSRWLockExclusive(&g_physicalLock);
    g_magazineSeat=seat;g_magazineCenter=center;g_magazineOwner=gear.owner;g_magazineEpoch=gear.roomEpoch;g_magazineSource=stamp;
    g_magazineNear=leftValid && !pouchEvent.claimed && fc2vr::ammo_pouch::Near(left,center);
    g_magazineTick=haveChest?now:0;
    // The native thread can refresh the same item after this input poll starts.
    // Read one inventory publication before sampling the clock used to age it.
    const auto inventory=g_throwInventory;
    ReleaseSRWLockExclusive(&g_physicalLock);
    const auto observedMs=GetTickCount64();
    in.allowed=allowed && g_c.physicalGrenades && g_c.holsterLayout && inventory.Current(observedMs);
    in.item=inventory.item;
    const int was=g_physicalThrow.hand;const unsigned busy=inventory.busyHands;
    const auto previousItem=g_physicalThrow.item;
    unsigned claimed=g_physicalClaim.load();
    bool oldHover[2]={g_physicalThrow.hover[0],g_physicalThrow.hover[1]};
    for(int h=0;h<2;++h) {
        const auto& raw=hands[h];in.position[h]={raw.grip.position.x,raw.grip.position.y,raw.grip.position.z};
        in.tracked[h]=raw.poseAuthority && raw.gripValid && xr::InputCurrent(stamp,h) && !g_notebookRearm[h].squeeze.waiting;
        if(!contact(raw,in.body[h])) in.body[h]={0,0,0};
        // Resolve the same-frame pickup overlap before arms publishes its
        // held-ammo claim. The visible ammo pouch wins at its own location.
        const bool ammoReach=h==0&&was!=h&&arms::ManualAmmoPouchAvailable()&&leftValid&&fc2vr::ammo_pouch::Near(left,center);
        in.free[h]=!ammoReach && !(h==0 && (arms::ManualAmmoHandBusy()||arms::ManualPistolLeftBusy()||arms::ManualShotgunLeftBusy()||AmmoPouchAdjusting())) && !(busy&(1u<<h)) && (h?g_rightFree:!g_leftClaimed) && g_aimHand<0 && (was==h || now>=g_physicalUntil);
        in.rotation[h]={raw.grip.orientation.x,raw.grip.orientation.y,raw.grip.orientation.z,raw.grip.orientation.w};
        in.squeeze[h]=raw.squeeze;
        if(in.tracked[h] && raw.squeeze<.35f && was!=h)claimed&=~(1u<<h);
    }
    const bool sameGeneration=was>=0 && g_physicalThrow.generation==stamp.generation
        && g_physicalThrow.handGeneration[was]==stamp.handGeneration[was];
    const auto result=g_physicalThrow.Step(in);
    if(was>=0 && g_physicalThrow.hand<0 && in.squeeze[was]>.35f) {
        DLOG("throw: held grip cancelled hand=%d allowed=%d tracked=%d free=%d sameItem=%d sameGeneration=%d",was,
            int(in.allowed),int(in.tracked[was]),int(in.free[was]),int(in.item==previousItem),int(sameGeneration));
    }
    if(result.acquired>=0){claimed|=1u<<result.acquired;HolsterCue(result.acquired,.55f,.055f);LOG("throw-149: chest grab hand=%d item=%llx",result.acquired,(unsigned long long)in.item);}
    if(result.returned>=0)HolsterCue(result.returned,.35f,.045f);
    if(result.rejected>=0)xr::Haptic(result.rejected,.15f,.09f);
    if(result.released) {
        AcquireSRWLockExclusive(&g_physicalLock);g_physicalRelease=result.launch;g_physicalPending=true;ReleaseSRWLockExclusive(&g_physicalLock);
        g_physicalUntil=now+3500;xr::Haptic(result.launch.hand,.6f,.06f);
    }
    for(int h=0;h<2;++h)if(in.allowed && in.tracked[h] && in.squeeze[h]<.35f && oldHover[h]!=g_physicalThrow.hover[h])
        HolsterCue(h,g_physicalThrow.hover[h]?.22f:.12f,.025f);
    g_physicalClaim=claimed;g_physicalHand=g_physicalThrow.hand;
    XrPosef visual{{0,0,0,1},{0,0,0}};
    // Available inventory stays visible on the chest; proximity only controls
    // hover feedback and acquisition, never whether the item can be seen.
    bool visible=in.allowed && in.item && now>=g_physicalUntil;
    const int held=g_physicalThrow.hand;
    if(held>=0){visual=hands[held].grip;visible=in.allowed;}
    else if(visible) {
        visible=haveChest;
        if(visible) {
            const auto socket=gear.Place(fc2vr::throwing::PouchCenter);
            const auto p=gear.Local({socket.world[12],socket.world[13],socket.world[14]});
            visual.position={p.x,p.y,p.z};
        }
    }
    AcquireSRWLockExclusive(&g_physicalLock);
    g_throwVisualSource=stamp;g_throwVisualKind=visible?inventory.kind:0;g_throwVisualHeld=held>=0;g_throwVisualTick=observedMs;
    g_throwHud.hand=held;g_throwHud.heldItem=held>=0?in.item:0;g_throwHud.heldTick=observedMs;
    g_throwVisual[0]=visual.position.x;g_throwVisual[1]=visual.position.y;g_throwVisual[2]=visual.position.z;
    g_throwVisual[3]=visual.orientation.x;g_throwVisual[4]=visual.orientation.y;g_throwVisual[5]=visual.orientation.z;g_throwVisual[6]=visual.orientation.w;
    ReleaseSRWLockExclusive(&g_physicalLock);
}
bool NormalControls() { return g_normalMap; }
bool MortarControls() { return g_mortarMap; }
bool FreecamControls() { return g_freecamMap && !g_loadingMap; }
bool WalkingBriefing() { return g_walkingBriefing && !g_loadingMap; }
bool HandPresentationControls() { return (g_handPresentation || DrivingSidearm()) && !g_loadingMap; }
bool InteractionControls() { return g_interactionMap && !g_loadingMap; }
bool LocomotionControls() { return g_locomotionMap && !g_loadingMap; }
uint32_t ActionMapId() { return g_actionMapId; }
bool MapControls() { return g_mapCompass == 1; }
bool LoadingControls() { return g_loadingMap; }
bool MenuControls() { return g_menuMap; }
bool CinematicControls() { return g_cinematicMap; }
bool MountedWeapon() { return g_mounted; }

static volatile LONG g_holsterReq = 0, g_selectReq = 0;   // utility chord: put away/back; native weapon selection requested
static volatile bool g_mapReal = false;   // v219: the map controls are up for the map itself (not a phone call)
// The equipped gadget belongs to the game thread. Input and rendering only
// consume its published state. Older layouts can still infer a phone from input.
static std::atomic<int> g_nativePhone{-1};
static std::atomic<bool> g_phoneOut{false}; // handset observed by the current pad poll, or inferred on older layouts
static ULONGLONG g_inferredPhoneSince=0; // only the pad thread writes it; a call survives a tracking gap
void SetNativePhone(bool equipped) { g_nativePhone.store(equipped,std::memory_order_relaxed); }
bool PhoneOut() {
    const int native=g_nativePhone.load(std::memory_order_relaxed);
    return native>=0 ? native!=0 : g_phoneOut.load(std::memory_order_relaxed);
}
bool ItemControls() { return g_itemMap || PhoneOut(); }
static volatile LONG g_recapReq = 0;
int TakeRecapture() { return (int)InterlockedExchange(&g_recapReq, 0); }
int TakeHolsterToggle() { return (int)InterlockedExchange(&g_holsterReq, 0); }
bool WeaponSelectionPending() {
    return InterlockedCompareExchange(&g_selectReq,0,0)!=0 || InterlockedCompareExchange(&g_holsterReq,0,0)!=0;
}
int TakeWeaponSelect() { return (int)InterlockedExchange(&g_selectReq, 0); }
int WeaponHoldIntent() {
    if(DrivingSidearm()) return int(holsters::Intent::Held);
    const uint64_t state=g_holdPublication.load();
    return int(holsters::Current(holsters::Intent(int(state&7)-2),state>>3,GetTickCount64(),xr::InputCurrent()));
}
bool WeaponGripAllowsAttack() {
    const auto intent=holsters::Intent(WeaponHoldIntent());
    return intent==holsters::Intent::Disabled || intent==holsters::Intent::Held;
}
static void PublishWeaponHold(ULONGLONG now) {
    g_holdPublication=(uint64_t(now)<<3)|uint64_t(int(g_weaponHold.intent)+2);
    xr::SetWeaponHoldForInputGap(g_weaponHold.holding&&g_pendingSlot<0&&!g_rightFree);
}
static void ClearWeaponPulses() {
    for(auto& p:g_pulse) if(p.btn&(kSlots[0]|kSlots[1]|kSlots[2]|kSlots[3])) p={};
    g_pendingSlot=-1;
}
static void SelectWeapon(int slot,ULONGLONG now) {
    if(g_c.weaponGrip && !g_weaponHold.Select()) return;
    ClearWeaponPulses();g_pendingSlot=slot;g_pendingSlotUntil=now+1200;
    g_cycle=slot;InterlockedExchange(&g_selectReq,slot+1);PublishWeaponHold(now);
}

// While the weapon is put away, the game's holster lock also keeps the map / GPS (diamond tracker) and the
// phone from coming out, so a press of that button first asks arms to lift the lock, and reaches the game a moment later
static volatile LONG g_reloadPress = 0;   // the mapped reload button was pressed
int TakeReloadPress() { return (int)InterlockedExchange(&g_reloadPress, 0); }
void SetRightHandFree(bool f) { g_rightFree = f; }
static volatile bool g_handsAway = false; static volatile LONG g_mapLiftReq = 0;
void SetHandsAway(bool a) { g_handsAway = a; }
int TakeMapLift() { return (int)InterlockedExchange(&g_mapLiftReq, 0); }
// The render thread can close alignment on B before the gameplay thread polls
// that press. Keep its XR sample number so even a queued older neutral sample
// cannot give the closing button back to reload.
static constexpr uint64_t AlignmentOpen=UINT64_MAX;
static std::atomic<uint64_t> g_alignmentCapture{0};
void CaptureAlignmentInput(bool on) {
    g_alignmentCapture.store(on ? AlignmentOpen : xr::CurrentInputStamp().sequence);
}
static volatile bool g_menuMode = false;
static bool RadioTransition() {
    return g_cinematicMap && !g_menuMode && !g_menuMap && !g_loadingMap;
}
static SRWLOCK g_weaponTestLock=SRWLOCK_INIT;
static fc2vr::weapon_test::Menu g_weaponTestMenu;
static std::atomic<bool> g_weaponTestBlocked{false};
bool WeaponTestMenuActive(){return g_weaponTestBlocked.load();}
fc2vr::weapon_test::Menu WeaponTestMenuState() {
    AcquireSRWLockShared(&g_weaponTestLock);auto copy=g_weaponTestMenu;ReleaseSRWLockShared(&g_weaponTestLock);return copy;
}
static volatile LONG g_snapReq = 0; static volatile float g_snapStick = 0; static volatile DWORD g_watchTick = 0;
int TakeSnap() { return (int)InterlockedExchange(&g_snapReq, 0); }
void SetSnapStick(float x) { g_snapStick = x; }
static std::atomic<float> g_liveSnap{45.f};
float SnapDegrees() { return g_liveSnap.load(); }
// v224 smooth turning speed (Home menu): 1.0 = the game's full-stick rate (~150 deg/s). Below: a smaller stick push
// (the game's dead zone ends near 0.4); above: full stick plus the mod's own extra turn (arms, as the snap turn does)
static std::atomic<float> g_turnSpeed{1.0f}; static volatile float g_turnExtra = 0.0f;
void SetTurnSpeed(float k) { if(std::isfinite(k)) g_turnSpeed = k < 0.2f ? 0.2f : k > 3.0f ? 3.0f : k; }
float TurnSpeed() { return g_turnSpeed; }
static SRWLOCK g_notebookControlsLock=SRWLOCK_INIT;
static notebook::Values g_notebookControlsPending;
static notebook::Mask g_notebookControlsChanged=0;
static std::atomic<float> g_liveRumble{1.f};
static std::atomic<bool> g_notebookInputReady{false},g_notebookRumbleReady{false};
static std::atomic<bool> g_notebookAxisReady{false},g_notebookSprintReady{false};
bool NotebookSettingAvailable(notebook::Id id) {
    using notebook::Id;
    if(id==Id::ArmSwingSprint && !(g_notebookAxisReady && g_notebookSprintReady)) return false;
    if((id==Id::MotionSteering || id==Id::SteeringLock) && !g_notebookAxisReady) return false;
    if(!(fc2vr::notebook_controls::kMask&notebook::Bit(id))) return true;
    return g_notebookInputReady.load() && (id!=notebook::Id::Rumble || g_notebookRumbleReady.load());
}
void QueueNotebookControls(const notebook::Values& values,notebook::Mask changed) {
    changed &= fc2vr::notebook_controls::kMask;
    if(!changed || !notebook::Valid(values,changed)) return;
    AcquireSRWLockExclusive(&g_notebookControlsLock);
    if(changed&notebook::PageMask(notebook::Page::Bindings)) {
        auto candidate=notebook::Defaults();notebook::WriteBindings(candidate,g_c.bindings);
        notebook::Merge(candidate,g_notebookControlsPending,g_notebookControlsChanged);
        notebook::Merge(candidate,values,changed);
        if(!bindings::Valid(notebook::ReadBindings(candidate))) {
            ReleaseSRWLockExclusive(&g_notebookControlsLock);return;
        }
    }
    notebook::Merge(g_notebookControlsPending,values,changed);
    g_notebookControlsChanged |= changed;
    ReleaseSRWLockExclusive(&g_notebookControlsLock);
}
void ReadNotebookControls(notebook::Values& values) {
    using notebook::Id;
    AcquireSRWLockShared(&g_notebookControlsLock);
    values[Id::Turning]=notebook::DisplayValue(Id::Turning,g_liveSnap.load());
    values[Id::SmoothSpeed]=notebook::DisplayValue(Id::SmoothSpeed,g_turnSpeed.load());
    values[Id::MovementDirection]=notebook::DisplayValue(Id::MovementDirection,float(g_c.moveDir));
    values[Id::FullTurn]=g_c.turnFull!=0;
    values[Id::StickPitch]=g_c.stickPitch!=0;
    values[Id::ScopeNeedsGrip]=g_c.sightNeedsGrip!=0;
    values[Id::WeaponGrip]=g_c.weaponGrip;
    values[Id::HolsterLayout]=g_c.holsterLayout;
    values[Id::HolsterReach]=notebook::DisplayValue(Id::HolsterReach,g_c.holsterReach);
    values[Id::HolsterHipDepth]=notebook::DisplayValue(Id::HolsterHipDepth,g_c.holsterHipDepth);
    values[Id::HolsterHaptics]=g_c.holsterHaptics;
    values[Id::ThrowArc]=notebook::ArcThrowHands(g_c.throwArc!=0,g_c.throwArcRight!=0);
    values[Id::MacheteTrigger]=g_c.macheteTrigger!=0;
    values[Id::PhysicalGrenades]=g_c.physicalGrenades!=0;
    values[Id::Flashlight]=g_c.flashlight!=0;
    values[Id::Rumble]=notebook::DisplayValue(Id::Rumble,g_liveRumble.load());
    values[Id::MotionSteering]=notebook::DisplayValue(Id::MotionSteering,float(g_c.motionSteering));
    values[Id::SteeringLock]=notebook::DisplayValue(Id::SteeringLock,float(g_c.steeringLock));
    values[Id::ArmSwingSprint]=notebook::DisplayValue(Id::ArmSwingSprint,float(g_c.armSwingSprint));
    values[Id::HandbrakeA]=notebook::DisplayValue(Id::HandbrakeA,float(g_c.handbrakeA));
    values[Id::TurretMotion]=notebook::DisplayValue(Id::TurretMotion,float(g_c.turretMotion));
    values[Id::TurretInvert]=notebook::DisplayValue(Id::TurretInvert,float(g_c.turretMotionInvY));
    notebook::WriteBindings(values,g_c.bindings);
    notebook::Merge(values,g_notebookControlsPending,g_notebookControlsChanged);
    ReleaseSRWLockShared(&g_notebookControlsLock);
}
float TurnExtra() { return g_turnExtra; }
void SetWatchActive() { g_watchTick = GetTickCount(); }
bool WatchActive() { return GetTickCount() - g_watchTick < 250; }
void SetMenuMode(bool on) { g_menuMode = on; }
static SRWLOCK g_mountedCameraLock=SRWLOCK_INIT;
static float g_mcYaw=0,g_mcPitch=0;
static DWORD g_mcTick=0;
static volatile bool g_turretGrip=false;
bool TurretGripped() { return g_mounted && g_turretGrip; }
static fc2vr::turret::Grab g_turretGrab;
static SRWLOCK g_turretTargetLock=SRWLOCK_INIT;
static uint64_t g_turretTarget=0,g_turretTargetTick=0;
static bool g_turretNear=false;
static std::atomic<bool> g_turretClaim{false};
static uint64_t g_turretUsePulse=0;
static std::atomic<uint64_t> g_turretMountViewUntil{0};
static std::atomic<uint64_t> g_turretMountGripUntil{0};
static std::atomic<uint64_t> g_turretGripUseUntil{0};
bool TurretMountViewPending() {return GetTickCount64()<g_turretMountViewUntil.load();}
bool TurretMountGripPending() {
    const auto now=GetTickCount64();
    return g_c.turretMotion && (now<g_turretMountGripUntil.load() || now<g_turretGripUseUntil.load());
}
void PublishTurretTarget(uint64_t target,bool handsNear) {
    AcquireSRWLockExclusive(&g_turretTargetLock);
    g_turretTarget=target;g_turretNear=handsNear;g_turretTargetTick=GetTickCount64();
    ReleaseSRWLockExclusive(&g_turretTargetLock);
}
bool TurretGripClaimed() {
    if(g_turretClaim.load())return true;
    AcquireSRWLockShared(&g_turretTargetLock);
    // Reserve grip edges as soon as the native target is a turret. Otherwise
    // the first hand's generic Use can mount before the second hand arrives.
    const bool selected=g_turretTarget && g_turretNear && GetTickCount64()-g_turretTargetTick<150;
    ReleaseSRWLockShared(&g_turretTargetLock);
    return g_c.turretMotion && selected;
}
void SetMountedCamera(float yaw,float pitch) {
    AcquireSRWLockExclusive(&g_mountedCameraLock);
    g_mcYaw=yaw;g_mcPitch=pitch;g_mcTick=GetTickCount();
    ReleaseSRWLockExclusive(&g_mountedCameraLock);
}
struct MappingHistory {
    bindings::BodyResetChord bodyReset{};
    bindings::RecenterChord recenterChord{};
    xr::InputStamp recenterStamp{};
    ULONGLONG gadgetAt = 0, mapPress = 0, notMapSince = 0;
    ULONGLONG sprintReleaseUntil=0;
    bool driverMap = false, gadgetHeld = false, gadgetDelayed = false, mapPrev = false;
    bool mapZoomHeld = false, mapReloadClaimed = false;
    bool mapDown = false, mortarMapClaimed = false;
    uint32_t mortarPitchClaim=0;
    unsigned wheelGripMask=0;
    bool driverB = false, driverMapZoom = false;
    bool repairUseClaimed=false;
    int lastMap = -1, turnDir = 0, snapDir = 0;
    bool aPrev = false, aCombo = false, rThrow = false, lThrow = false, trigFlash = false, bCombo = false, usePrev = false;
};
static MappingHistory g_history;
static struct TurretAimHistory {
    unsigned mask=0;
    bool rail=false,rebase=false;
    uint64_t mountGeneration=0;
    uint32_t rigRoot=0;
    double lastSample=0;
    float c0y=0,c0p=0,g0y=0,g0p=0;
    V center{},right{},forward{};
    fc2vr::turret::GripAim yaw{},pitch{true};
    DWORD log=0;
    unsigned reports=0;
} g_turretAim;
// A Use tap can select the indicated pickup. The weapon-cycle hold owns its
// longer exchange independently.
static std::atomic<bool> g_swapAiming{false};
static std::atomic<uint64_t> g_pointUseTarget{0};
static fc2vr::weapon_swap::UsePress g_pointUse;
static bool g_swapClickReserved=false;
bool WeaponSwapAiming() {return g_swapAiming.load(std::memory_order_relaxed);}
bool PointUseAt(uint64_t pickup) {
    return pickup && (WeaponSwapAiming() || g_pointUseTarget.load(std::memory_order_relaxed)==pickup);
}
static fc2vr::weapon_swap::Offer g_emittedSwap;
static SRWLOCK g_swapLock=SRWLOCK_INIT;
static fc2vr::weapon_swap::Offer g_swapOffer;
static uint64_t g_swapTick=0;
static fc2vr::weapon_swap::Hold g_swapHold;
static std::atomic<bool> g_swapDemonstrated{false};
void PublishWeaponSwap(fc2vr::weapon_swap::Offer offer) {
    AcquireSRWLockExclusive(&g_swapLock);g_swapOffer=offer;g_swapTick=GetTickCount64();ReleaseSRWLockExclusive(&g_swapLock);
}
fc2vr::weapon_swap::Offer ReadWeaponSwap() {
    AcquireSRWLockShared(&g_swapLock);
    const auto offer=GetTickCount64()-g_swapTick<180?g_swapOffer:fc2vr::weapon_swap::Offer{};
    ReleaseSRWLockShared(&g_swapLock);
    if(offer.target && offer.weapon!=arms::EquippedWeapon().owner) return {};
    return offer;
}
bool WeaponSwapLessonPending() {return !g_swapDemonstrated.load(std::memory_order_relaxed);}
static unsigned g_usePressLogs=0; // bounded diagnostic count, not input state
static fc2vr::authority::SampleCursor g_inputCursor;
static uint64_t g_mappingGeneration = 0;
static uint64_t g_mappingPublicationGaps=0;
static bool g_inputGapPaused=false;
static bindings::PauseChord g_steamPause;
static fc2vr::motion::ArmSwingSprint g_armSprint;
static fc2vr::wheel::Steering g_wheel;
static fc2vr::wheel::BoatLever g_boatLever;
static fc2vr::wheel::LeftTiller g_leftTiller;
static std::atomic<uintptr_t> g_boatDriver{0};
static uintptr_t g_boatLeverVehicle=0;
static xr::InputStamp g_boatLeverSource{};
static bool g_boatLeverNear=false;
static fc2vr::input::VehicleGripUse g_vehicleGripUse;
static bool g_swingSprintOn=false,g_wheelOn=false;
static uint8_t g_motionAxes=0,g_lastMotionAxes=0;
static SRWLOCK g_wheelHoldLock=SRWLOCK_INIT;
static xr::InputStamp g_wheelHoldSource;
static std::atomic<uintptr_t> g_wheelDriver{0};
static std::atomic<uintptr_t> g_quadDriver{0};
static std::atomic<bool> g_quadTransition{false};
struct WheelRimSample {
    uintptr_t vehicle=0;
    xr::InputStamp source;
    fc2vr::wheel::Rim rim;
};
static WheelRimSample g_wheelRim,g_previousWheelRim;
static uintptr_t g_wheelContactVehicle=0;
static float g_wheelContactOffset[2]{};
static xr::InputStamp g_sprintSource;
static bool g_sprintRequest=false;
static uint64_t g_sprintReleaseUntil=0;
static uint8_t g_wheelHoldMask=0;
struct NativeSteeringOwner { uintptr_t pawn=0,vehicle=0,physics=0,havok=0,component=0,analog=0; };
#include "controls_vehicle_owner.inl"
#include "controls_driver_sidearm.inl"

bool PlayerVehicleTrackingAvailable() {
    // NotebookWeaponGripAvailable reports the installed local camera hook.
    return g_nativeSteeringOwnerReady && arms::NotebookWeaponGripAvailable();
}
bool QuadTransition() {
    return g_cinematicMap && !g_vehMode && !g_loadingMap && !g_mounted && g_quadTransition.load();
}
// Only the native thread reads the seat array. Publish an opaque identity.
static std::atomic<uint64_t> g_seatKey{0};
uint64_t OccupiedSeatKey(){return g_seatKey.load();}
static uint64_t LocalSeatKey(void* pawn,bool allowed){
    if(!allowed || !pawn || (!RadioSeat() && !MountedWeapon()) || LoadingControls() || CinematicControls())return 0;
    if(!g_nativeSteeringOwnerReady)return RadioSeat()?uint64_t(VehicleMode()):0;
    const auto occupied=ResolvePawnVehicle(pawn,false);
    if(!occupied.vehicle)return 0; // excludes stationary emplacements
    // ResolvePawnVehicle validated the pawn handle, count and full array.
    auto data=*reinterpret_cast<uint8_t**>(occupied.vehicle+0x10);
    auto seats=*reinterpret_cast<uint8_t**>(data+0xc);
    auto id=*reinterpret_cast<void**>((uintptr_t)pawn+8);
    for(unsigned i=0;i<*reinterpret_cast<unsigned*>(data+0x10);++i){
        auto seat=seats+i*0x50;
        if(*reinterpret_cast<unsigned*>(seat+0x30)==4 && !memcmp(seat+0x28,id,8))
            return (uint64_t(occupied.vehicle)<<8)|(i+1);
    }
    return 0;
}
void PublishPlayerVehicle(void* pawn,bool allowed) {
    g_seatKey.store(LocalSeatKey(pawn,allowed));
    // During both authored clips the driver map is gone, but the native
    // pawn is still attached to the quad. Keep this query on the game
    // thread, independent of the optional player vehicle modifiers.
    const bool clip=allowed && pawn && g_cinematicMap && !g_vehMode && !g_loadingMap && !g_mounted;
    g_quadTransition.store(clip && ResolvePawnVehicle(pawn,false).quad);
    const bool tracking=vehicle_player::Tracking();
    const bool fan=arms::FanNitroRequested();
    if(!tracking && !fan)return;
    const uint64_t generation=vehicle_player::Generation();
    if(!allowed || !pawn || !g_nativeSteeringOwnerReady || VehicleMode()!=1 || g_menuMode || MenuControls()
        || LoadingControls() || CinematicControls()) {
        if(fan)arms::FanNitroTick(0,0);
        vehicle_player::Clear();
        return;
    }
    const auto driver=ResolveDriver(pawn);
    if(fan)arms::FanNitroTick(driver.boat?driver.vehicle:0,driver.entity);
    if(!tracking)return;
    const auto owner=ResolveSteeringOwner(pawn,driver);
    if(vehicle_player::PublishCandidate({reinterpret_cast<uintptr_t>(pawn),driver.vehicle,driver.entity,
        owner.physics,owner.havok},GetTickCount64(),generation)) {
        const auto started=vehicle_speed::LiftStart(owner.havok,driver.entity);
        if(started)arms::LandNitroLift(owner.havok,driver.entity,started);
    }
}
static bool g_steeringResponseEnabled=false;
static NativeSteeringOwner g_wheelOwner;
static bool g_wheelMotionOwned=false;
static float g_wheelDegrees=0,g_wheelEmittedAxis=0;
static fc2vr::motion::RecentSteeringAxes g_wheelRecentAxes;
static uint64_t g_wheelHoldGeneration=0;
uintptr_t BoatDriver() {return g_vehMode==1 && !g_loadingMap?g_boatDriver.load():0;}
uintptr_t WheelDriver() {
    return g_vehMode==1 && !g_loadingMap && g_c.motionSteering?g_wheelDriver.load():0;
}
uintptr_t QuadDriverSeat() {
    return g_vehMode==1 && !g_loadingMap ? g_quadDriver.load() : 0;
}
bool DriverHasHandlebars(uintptr_t vehicle) {
    return vehicle && vehicle==QuadDriverSeat();
}
void PublishWheelRim(uintptr_t vehicle,const xr::InputStamp& source,const fc2vr::wheel::Rim& rim) {
    AcquireSRWLockExclusive(&g_wheelHoldLock);
    if(vehicle && vehicle==g_wheelDriver.load()) {
        if(g_wheelRim.vehicle!=vehicle || g_wheelRim.source.sequence!=source.sequence)
            g_previousWheelRim=g_wheelRim;
        g_wheelRim={vehicle,source,rim};
    }
    ReleaseSRWLockExclusive(&g_wheelHoldLock);
}
static fc2vr::wheel::Rim ReadWheelRim(uintptr_t vehicle,const xr::InputStamp& current,uint64_t now) {
    AcquireSRWLockShared(&g_wheelHoldLock);
    auto sample=g_wheelRim;
    if(sample.source.sequence>current.sequence)sample=g_previousWheelRim;
    ReleaseSRWLockShared(&g_wheelHoldLock);
    return sample.vehicle==vehicle && fc2vr::authority::Fresh(sample.source,current,now)?sample.rim:fc2vr::wheel::Rim{};
}
void PublishBoatLeverReach(uintptr_t vehicle,const xr::InputStamp& source,bool withinReach) {
    AcquireSRWLockExclusive(&g_wheelHoldLock);
    g_boatLeverVehicle=vehicle;g_boatLeverSource=source;g_boatLeverNear=withinReach;
    ReleaseSRWLockExclusive(&g_wheelHoldLock);
}
static bool BoatLeverNear(uintptr_t driver,const xr::InputStamp& current,uint64_t now) {
    AcquireSRWLockShared(&g_wheelHoldLock);
    const auto source=g_boatLeverSource;
    const bool withinReach=g_boatLeverNear && driver==g_boatLeverVehicle;
    ReleaseSRWLockShared(&g_wheelHoldLock);
    return withinReach && fc2vr::authority::Fresh(source,current,now,1);
}
static void TraceWheelOwner(const NativeSteeringOwner& owner) {
    static ULONGLONG last=0;static unsigned reports=0;
    const auto now=GetTickCount64();
    if(!g_c.motionInputTrace || reports>=30 || (reports && now-last<2000)) return;
    last=now;++reports;
    LOG("motion-28 wheel owner: resolved=%d pawn=%p vehicle=%p physics=%p havok=%p component=%p analog=%p",
        owner.component!=0,(void*)owner.pawn,(void*)owner.vehicle,(void*)owner.physics,
        (void*)owner.havok,(void*)owner.component,(void*)owner.analog);
}
static void PublishWheelHands(const xr::InputStamp& source,uint8_t mask,float degrees=0,float axis=0,
    bool motionOwned=false,const NativeSteeringOwner& owner={},uintptr_t contactVehicle=0,
    const fc2vr::wheel::Output& contact={}) {
    AcquireSRWLockExclusive(&g_wheelHoldLock);
    xr::SetBarGripTime(mask && contactVehicle && contactVehicle==g_quadDriver.load()?source.receivedMs:0);
    const bool sameMotion=motionOwned && owner.component && g_wheelMotionOwned && (mask&g_wheelHoldMask)
        && source.generation==g_wheelHoldSource.generation
        && source.publicationGaps==g_wheelHoldSource.publicationGaps
        && fc2vr::authority::Fresh(g_wheelHoldSource,source,GetTickCount64())
        && source.handGeneration[0]==g_wheelHoldSource.handGeneration[0]
        && source.handGeneration[1]==g_wheelHoldSource.handGeneration[1]
        && owner.component==g_wheelOwner.component && owner.analog==g_wheelOwner.analog
        && owner.havok==g_wheelOwner.havok && owner.physics==g_wheelOwner.physics
        && owner.pawn==g_wheelOwner.pawn && owner.vehicle==g_wheelOwner.vehicle;
    if(!sameMotion) g_wheelRecentAxes={};
    else if(axis!=g_wheelEmittedAxis) g_wheelRecentAxes.Remember(g_wheelEmittedAxis,GetTickCount64());
    const unsigned common=mask&g_wheelHoldMask;
    const bool sameHand=((common&1) && source.handGeneration[0]==g_wheelHoldSource.handGeneration[0])
        || ((common&2) && source.handGeneration[1]==g_wheelHoldSource.handGeneration[1]);
    if(mask && (!sameHand || source.generation!=g_wheelHoldSource.generation ||
        contactVehicle!=g_wheelContactVehicle || (motionOwned && !g_wheelMotionOwned))) ++g_wheelHoldGeneration;
    g_wheelHoldSource=source;g_wheelHoldMask=mask;
    g_wheelContactVehicle=contactVehicle;
    g_wheelContactOffset[0]=contact.contactOffset[0];g_wheelContactOffset[1]=contact.contactOffset[1];
    g_wheelDegrees=degrees;g_wheelEmittedAxis=axis;
    g_wheelMotionOwned=motionOwned;g_wheelOwner=owner;
    ReleaseSRWLockExclusive(&g_wheelHoldLock);
}
static void PublishSprintRequest(const xr::InputStamp& source,bool requested,uint64_t releaseUntil=0) {
    AcquireSRWLockExclusive(&g_wheelHoldLock);
    g_sprintSource=source;g_sprintRequest=requested;g_sprintReleaseUntil=releaseUntil;
    ReleaseSRWLockExclusive(&g_wheelHoldLock);
}
static bool MotionSprintContext() {
    return g_c.armSwingSprint && g_active && g_normalMap && !g_vehMode && !g_mounted
        && !g_menuMode && !g_loadingMap && !g_menuMap && !PassiveRide() && !ItemControls() && !g_mapOpen
        && !arms::Swimming();
}
static bool MotionSprintReleaseCurrent() {
    AcquireSRWLockShared(&g_wheelHoldLock);
    const auto source=g_sprintSource;
    const auto until=g_sprintReleaseUntil;
    ReleaseSRWLockShared(&g_wheelHoldLock);
    const auto now=GetTickCount64();
    if(now>=until || !MotionSprintContext()) return false;
    xr::HandState hands[2];XrPosef head;bool headValid=false;xr::InputStamp current;
    return xr::InputSnapshot(hands,head,headValid,&current) && headValid && !hands[0].stickClick
        && fc2vr::authority::Fresh(source,current,now,0) && fc2vr::authority::Fresh(source,current,now,1);
}
bool MotionSprintCurrent() {
    if(g_c.moveDir!=1 || !MotionSprintContext()) return false;
    AcquireSRWLockShared(&g_wheelHoldLock);
    const auto source=g_sprintSource;const bool requested=g_sprintRequest;
    ReleaseSRWLockShared(&g_wheelHoldLock);
    if(!requested) return false;
    xr::HandState hands[2];XrPosef head;bool headValid=false;xr::InputStamp current;
    if(!xr::InputSnapshot(hands,head,headValid,&current) || !headValid
        || hands[0].stick.y<=.65f || fabsf(hands[0].stick.x)>=.65f) return false;
    for(int side=0;side<2;++side) if(!hands[side].poseAuthority || !hands[side].gripValid
        || hands[side].squeeze>=.35f || hands[side].trigger>=.15f
        || !fc2vr::authority::Fresh(source,current,GetTickCount64(),side)) return false;
    return true;
}
static uint8_t CurrentWheelMask(const xr::InputStamp& source,uint8_t mask,bool requireMotion=false) {
    if(!g_c.motionSteering || !g_active || g_vehMode!=1 || g_menuMode || MapControls() || g_loadingMap || g_menuMap) return 0;
    if(!mask) return 0;
    xr::HandState hands[2];XrPosef head;bool headValid=false;xr::InputStamp current;
    if(!xr::InputSnapshot(hands,head,headValid,&current) || !headValid) return 0;
    if(requireMotion && (g_cinematicMap || freecam::BlocksGameplay() ||
        !(fabsf(hands[0].stick.x)<.2f && (fabsf(hands[1].stick.x)<.2f || DrivingSidearm())))) return 0;
    for(int side=0;side<2;++side) if(!hands[side].poseAuthority || !hands[side].gripValid || hands[side].squeeze<.35f
        || !fc2vr::authority::Fresh(source,current,GetTickCount64(),side)) mask&=uint8_t(~(1u<<side));
    return mask;
}
static uint8_t PresentedWheelMask(const xr::InputStamp& source,uint8_t mask) {
    if(mask && g_c.motionSteering && g_vehMode==1 && !g_menuMode && !g_loadingMap && !ItemControls()) {
        const auto current=xr::CurrentInputStamp();
        const auto now=GetTickCount64();
        if(xr::ResumablePublicationGap(current,now)) {
            uint8_t held=mask;
            for(int side=0;side<2;++side)
                if(!fc2vr::authority::Fresh(source,current,current.receivedMs,side)) held&=uint8_t(~(1u<<side));
            return held;
        }
    }
    return CurrentWheelMask(source,mask);
}
uint8_t WheelHands(bool presentation) {
    AcquireSRWLockShared(&g_wheelHoldLock);
    const auto source=g_wheelHoldSource;const uint8_t mask=g_wheelHoldMask;
    ReleaseSRWLockShared(&g_wheelHoldLock);
    return presentation?PresentedWheelMask(source,mask):CurrentWheelMask(source,mask);
}
uint8_t WheelContacts(uintptr_t vehicle,float (&offset)[2]) {
    if(!vehicle) return 0;
    AcquireSRWLockShared(&g_wheelHoldLock);
    const auto source=g_wheelHoldSource;
    const uint8_t mask=vehicle==g_wheelContactVehicle?g_wheelHoldMask:0;
    if(mask) {offset[0]=g_wheelContactOffset[0];offset[1]=g_wheelContactOffset[1];}
    ReleaseSRWLockShared(&g_wheelHoldLock);
    return PresentedWheelMask(source,mask);
}
bool ReadDirectWheel(DirectWheelPose& pose) {
    AcquireSRWLockShared(&g_wheelHoldLock);
    const auto source=g_wheelHoldSource;
    const bool boat=g_wheelContactVehicle && g_wheelContactVehicle==BoatDriver() && g_wheelHoldMask==1;
    const bool land=g_steeringResponseEnabled && g_wheelOwner.component && g_wheelOwner.pawn &&
        g_wheelOwner.vehicle==g_wheelContactVehicle;
    const auto mask=g_wheelMotionOwned && (boat || land) ? g_wheelHoldMask : 0;
    pose={g_wheelContactVehicle,g_wheelHoldGeneration,g_wheelDegrees,boat};
    ReleaseSRWLockShared(&g_wheelHoldLock);
    return pose.vehicle && pose.hold &&
        std::isfinite(pose.degrees) && CurrentWheelMask(source,mask,true);
}
bool WheelTraceInput(float& degrees,float& axis,uint64_t& holdGeneration) {
    degrees=axis=0;holdGeneration=0;
    if(!g_c.motionInputTrace) return false;
    AcquireSRWLockShared(&g_wheelHoldLock);
    const auto source=g_wheelHoldSource;const uint8_t mask=g_wheelHoldMask;
    const float angle=g_wheelDegrees,emitted=g_wheelEmittedAxis;
    const uint64_t hold=g_wheelHoldGeneration;
    ReleaseSRWLockShared(&g_wheelHoldLock);
    if(!CurrentWheelMask(source,mask) || !std::isfinite(angle) || !std::isfinite(emitted)) return false;
    degrees=angle;axis=emitted;holdGeneration=hold;return true;
}
static unsigned g_swingReports=0,g_wheelReports=0; // bounded diagnostics, not mapping state
struct MotionTraceWindow {
    ULONGLONG start=0;unsigned samples=0,eligible=0,active=0,zeroHost=0,blocked=0;
    float grip[2]{},trigger[2]{},request=0,sent=0;
};
static MotionTraceWindow g_motionTrace[2];
static unsigned g_motionTraceReports[2]{};
static ULONGLONG g_motionHost=0;
static uint64_t g_motionSequence=0;
struct SprintTraceWindow {
    ULONGLONG start=0;
    unsigned reason[static_cast<unsigned>(fc2vr::motion::ArmSwingReason::Count)]{},busy=0;
    float seconds=0,left=0,right=0,span=0,rawSpeed[2]{};
};
static SprintTraceWindow g_sprintTrace;
static unsigned g_sprintTraceReports=0;
struct WheelTraceWindow {
    ULONGLONG start=0;
    unsigned reason[static_cast<unsigned>(fc2vr::wheel::SteeringReason::Count)]{};
    float delta=0,gripMin[2]{1,1};
};
static WheelTraceWindow g_wheelTrace;
static unsigned g_wheelTraceReports=0;
static void TraceWheelDecision(ULONGLONG now,const fc2vr::wheel::SteeringDiagnostics& d,const xr::HandState* h,
    const fc2vr::wheel::Output& steering) {
    if(!g_c.motionInputTrace || g_wheelTraceReports>=60) return;
    auto& w=g_wheelTrace;
    if(!w.start || now-w.start>5000) { w={};w.start=now; }
    const auto reason=static_cast<unsigned>(d.reason);
    if(reason<static_cast<unsigned>(fc2vr::wheel::SteeringReason::Count)) ++w.reason[reason];
    w.delta=fmaxf(w.delta,fabsf(d.deltaDegrees));
    for(int side=0;side<2;++side) w.gripMin[side]=fminf(w.gripMin[side],h[side].squeeze);
    if(now-w.start<2000) return;
    char reasons[384]{};size_t used=0;
    for(unsigned i=0;i<static_cast<unsigned>(fc2vr::wheel::SteeringReason::Count);++i) if(w.reason[i]) {
        const int count=std::snprintf(reasons+used,sizeof reasons-used,"%s%s:%u",used?",":"",
            fc2vr::wheel::SteeringReasonName(static_cast<fc2vr::wheel::SteeringReason>(i)),w.reason[i]);
        if(count<0 || size_t(count)>=sizeof reasons-used) break;
        used+=size_t(count);
    }
    LOG("motion-28 wheel hold: reasons=%s maxDelta=%.2fdeg gripMin=%.2f/%.2f held=%u angle=%.2f axis=%.3f",
        reasons,w.delta,w.gripMin[0],w.gripMin[1],(steering.held[0]?1u:0u)|(steering.held[1]?2u:0u),
        steering.degrees,steering.axis);
    ++g_wheelTraceReports;w={};
}
static void TraceSprintDecision(ULONGLONG now,const fc2vr::motion::ArmSwingDiagnostics& d,unsigned busy) {
    if(!g_c.motionInputTrace || g_sprintTraceReports>=60) return;
    auto& w=g_sprintTrace;
    if(!w.start || now-w.start>5000) { w={};w.start=now; }
    const auto reason=static_cast<unsigned>(d.reason);
    if(reason<static_cast<unsigned>(fc2vr::motion::ArmSwingReason::Count)) ++w.reason[reason];
    w.busy|=busy;w.seconds=fmaxf(w.seconds,d.strokeSeconds);
    w.left=fmaxf(w.left,d.leftTravel);w.right=fmaxf(w.right,d.rightTravel);w.span=fmaxf(w.span,d.spanVariation);
    w.rawSpeed[0]=fmaxf(w.rawSpeed[0],d.rawLeftSpeed);w.rawSpeed[1]=fmaxf(w.rawSpeed[1],d.rawRightSpeed);
    if(now-w.start<2000) return;
    char reasons[512]{};size_t used=0;
    for(unsigned i=0;i<static_cast<unsigned>(fc2vr::motion::ArmSwingReason::Count);++i) if(w.reason[i]) {
        const int count=std::snprintf(reasons+used,sizeof(reasons)-used,"%s%s:%u",used?",":"",
            fc2vr::motion::ArmSwingReasonName(static_cast<fc2vr::motion::ArmSwingReason>(i)),w.reason[i]);
        if(count<0 || size_t(count)>=sizeof(reasons)-used) break;
        used+=size_t(count);
    }
    LOG("motion-28 sprint detector: reasons=%s busy=0x%02x maxStroke=%.3fs maxTravel=%.3f/%.3fm maxSpanChange=%.3fm rawSpeedMax=%.2f/%.2fmps",
        reasons,w.busy,w.seconds,w.left,w.right,w.span,w.rawSpeed[0],w.rawSpeed[1]);
    ++g_sprintTraceReports;w={};
}
static void TraceMotionInput(bool driving,ULONGLONG now,const xr::HandState* h,unsigned blocked,
    bool active,float request,float sent,bool zeroHost) {
    if(!g_c.motionInputTrace) return;
    const int side=driving?1:0;
    if(g_motionTraceReports[side]>=60) return;
    auto& w=g_motionTrace[side];
    if(!w.start || now-w.start>5000) { w={};w.start=now; }
    ++w.samples;if(!blocked) ++w.eligible;if(active) ++w.active;if(zeroHost) ++w.zeroHost;w.blocked|=blocked;
    for(int i=0;i<2;++i) { w.grip[i]=fmaxf(w.grip[i],h[i].squeeze);w.trigger[i]=fmaxf(w.trigger[i],h[i].trigger); }
    w.request=fmaxf(w.request,fabsf(request));w.sent=fmaxf(w.sent,fabsf(sent));
    if(now-w.start<2000) return;
    ++g_motionTraceReports[side];
    LOG("motion-28 %s input: samples=%u eligible=%u active=%u blocked=0x%03x hostClockZero=%u gripMax=%.2f/%.2f triggerMax=%.2f/%.2f requestMax=%.3f sentMax=%.3f",
        driving?"wheel":"sprint",w.samples,w.eligible,w.active,w.blocked,w.zeroHost,w.grip[0],w.grip[1],w.trigger[0],w.trigger[1],w.request,w.sent);
    w={};
}
// The game integrates look on its simulation thread. Only a right-stick turn
// actually emitted by the VR mapper may use the walking turn rate in sprint.
static SRWLOCK g_sprintTurnLock=SRWLOCK_INIT;
static xr::InputStamp g_sprintTurnSource{};
static std::atomic<bool> g_sprintTurnPublished{false};

static bool SprintStickContext() {
    return g_active && g_normalMap && !g_loadingMap && !g_menuMode && !g_menuMap && !g_cinematicMap
        && !g_vehMode && !g_mounted && !g_mortarMap && !g_iedMap && !g_mapOpen && !PhoneOut()
        && !PassiveRide() && !WatchActive() && !WeaponTestMenuActive() && !freecam::BlocksGameplay()
        && SnapDegrees()<.5f;
}
static void PublishSprintStickTurn(const xr::InputStamp& source,bool turning) {
    if (!turning && !g_sprintTurnPublished.load()) return;
    AcquireSRWLockExclusive(&g_sprintTurnLock);
    g_sprintTurnSource=turning ? source : xr::InputStamp{};
    g_sprintTurnPublished.store(turning);
    ReleaseSRWLockExclusive(&g_sprintTurnLock);
}
bool OwnsSprintStickTurn(const void* pawn,float) {
    if (!g_sprintTurnPublished.load() || !SprintStickContext() || !arms::IsLocalPawn(pawn)) return false;
    AcquireSRWLockShared(&g_sprintTurnLock);
    const auto source=g_sprintTurnSource;
    ReleaseSRWLockShared(&g_sprintTurnLock);
    return xr::InputCurrent(source,1);
}
static void ClearPendingInput(bool suspendHeldWeapon,bool keepTurretGesture,bool preserveGrips) {
    if(!preserveGrips) g_titleConsumed[0]=g_titleConsumed[1]=0;
    PublishSprintStickTurn({},false);
    // Camera and focus callbacks can also cancel input. Retire the publication
    // immediately; the next pad sample resets its own gesture state.
    if(g_driverRequested.load() || g_driverHasGun.load()) ++g_driverOptionGeneration;
    g_ammoPouch.Cancel();g_ammoPouchClaim=g_ammoPouch.Claimed();
    AcquireSRWLockExclusive(&g_physicalLock);g_magazineTick=0;g_magazineNear=false;ReleaseSRWLockExclusive(&g_physicalLock);
    g_physicalThrow.Reset();g_physicalHand=-1;g_physicalClaim=0;g_physicalUntil=0;
    AcquireSRWLockExclusive(&g_physicalLock);g_physicalPending=false;g_throwVisualKind=0;g_throwHud.hand=-1;ReleaseSRWLockExclusive(&g_physicalLock);
    const bool establishedWeapon=g_weaponHold.holding && g_pendingSlot<0 && !g_rightFree;
    if(!preserveGrips || !establishedWeapon) {
        if(suspendHeldWeapon&&establishedWeapon)g_weaponHold.Suspend();
        else g_weaponHold.Cancel();
    }
    if(!g_c.enable || !g_c.weaponGrip) g_weaponHold.intent=holsters::Intent::Disabled;
    PublishWeaponHold(0);g_holsterArmed=false;g_hoverZone=Z_NONE;ClearWeaponPulses();
    g_throwAccess.Reset();g_throwAccessUntil=0;InterlockedExchange(&g_throwComputed,0);
    if(!keepTurretGesture) {
        g_turretGrab.Reset();g_turretGrip=false;g_turretClaim=false;g_turretUsePulse=0;PublishTurretTarget(0,false);
        g_turretMountViewUntil=0;
        g_turretMountGripUntil=0;
        g_turretGripUseUntil=0;
    }
    if(preserveGrips) {
        g_turretGrab.Pause();g_turretUsePulse=0;
        if(g_turretAim.mask)g_turretAim.rebase=true;
        g_wheel.Pause();g_boatLever.Pause();g_leftTiller.Reset();
    } else {
        PublishWheelHands({},0);
        g_leftTiller.Reset();g_boatLever.Reset();g_boatDriver=0;PublishBoatLeverReach(0,{},false);
        if(g_vehMode!=1 || g_loadingMap){g_wheelDriver=0;g_quadDriver=0;}
        g_wheel.Reset();g_wheelOn=false;g_turretAim={};
        g_inputCursor.Clear();g_mappingGeneration=0;g_inputGapPaused=false;
    }
    PublishSprintRequest({},false);g_motionAxes=0;
    g_history = {};
    g_bodyResetAt=0;
    g_armSprint.Reset();g_vehicleGripUse.Reset();g_swingSprintOn=false;
    g_shadowTestHold.Reset(); InterlockedExchange(&g_shadowTestReq, 0);
    g_walkResume={};
    g_bindingDown=0;g_bindingContextKnown=false;g_reloadDown=false;g_mortarReloadClaimed=false;
    g_chargingRoute={};g_chargingTriggerOwner.store(nullptr);
    if(g_iedInput.reserved) for(auto& hand:g_notebookRearm) hand.trigger.Changed();
    g_iedInput={};g_iedPlacement={};g_iedHeld=false;
    g_cycleButton.Reset();g_healButton.Reset();g_utilityButton.Reset();
    g_utilityChord=g_utilityClickDown=g_utilityCancelled=false;
    g_briefingCrouchAt=0;g_briefingCrouchArmed=false;
    g_crouchDown = g_sightOn = g_lGripNoUse = g_rGripAim = false;
    if(!preserveGrips) g_lGripDown=false;
    if(!preserveGrips || !establishedWeapon) g_rGripDown=false;
    g_lTrigDown = g_lTrigGrenade = g_bDown = g_bHoldFired = false;
    g_bTime = 0; g_rtValue = g_turnExtra = 0; g_snapStick = 0;
    PublishWeaponSwap({});g_swapHold={};g_swapAiming=false;g_emittedSwap={};
    g_pointUse={};g_pointUseTarget=0;
    g_aimHand = -1; g_monoFace = g_zoneNow = g_leftClaimed = false; g_usePulse = 0;
    g_supportedWeapon=nullptr;
    for (auto& p : g_pulse) p = {};
    InterlockedExchange(&g_throwRelease,0); InterlockedExchange(&g_throwFire,0);
    InterlockedExchange(&g_snapReq,0); InterlockedExchange(&g_reloadPress,0);
    InterlockedExchange(&g_holsterReq,0); InterlockedExchange(&g_selectReq,0);
    InterlockedExchange(&g_recapReq,0); InterlockedExchange(&g_mapLiftReq,0); InterlockedExchange(&g_recenterReq,0);
}
void CancelPendingInput(bool suspendHeldWeapon,bool keepTurretGesture) {
    ClearPendingInput(suspendHeldWeapon,keepTurretGesture,false);
}
void CancelPendingUse() { g_usePulse=0; }
static void ConsumeNotebookControls() {
    using notebook::Id;
    using notebook::Bit;
    AcquireSRWLockExclusive(&g_notebookControlsLock);
    const notebook::Mask changed=g_notebookControlsChanged;
    if(changed) {
        const auto& v=g_notebookControlsPending;
        if(changed&Bit(Id::Turning)) { g_c.snapTurn=notebook::NativeValue(Id::Turning,v[Id::Turning]);g_liveSnap.store(g_c.snapTurn); }
        if(changed&Bit(Id::SmoothSpeed)) SetTurnSpeed(notebook::NativeValue(Id::SmoothSpeed,v[Id::SmoothSpeed]));
        if(changed&Bit(Id::MovementDirection)) g_c.moveDir=v[Id::MovementDirection];
        if(changed&Bit(Id::FullTurn)) g_c.turnFull=v[Id::FullTurn];
        if(changed&Bit(Id::StickPitch)) g_c.stickPitch=v[Id::StickPitch];
        if(changed&Bit(Id::ScopeNeedsGrip)) g_c.sightNeedsGrip=v[Id::ScopeNeedsGrip];
        if(changed&Bit(Id::WeaponGrip)) g_c.weaponGrip=v[Id::WeaponGrip];
        if(changed&Bit(Id::HolsterLayout)) g_c.holsterLayout=v[Id::HolsterLayout];
        if(changed&Bit(Id::HolsterReach)) g_c.holsterReach=notebook::NativeValue(Id::HolsterReach,v[Id::HolsterReach]);
        if(changed&Bit(Id::HolsterHipDepth)) g_c.holsterHipDepth=notebook::NativeValue(Id::HolsterHipDepth,v[Id::HolsterHipDepth]);
        if(changed&Bit(Id::HolsterHaptics)) g_c.holsterHaptics=v[Id::HolsterHaptics];
        if(changed&Bit(Id::ThrowArc)) {
            g_c.throwArc=v[Id::ThrowArc]!=0;
            g_c.throwArcRight=v[Id::ThrowArc]==2;
        }
        if(changed&Bit(Id::MacheteTrigger)) g_c.macheteTrigger=v[Id::MacheteTrigger];
        if(changed&Bit(Id::PhysicalGrenades)) g_c.physicalGrenades=v[Id::PhysicalGrenades];
        if(changed&Bit(Id::Flashlight)) { g_c.flashlight=v[Id::Flashlight];if(!g_c.flashlight) g_flash=false; }
        if(changed&Bit(Id::Rumble)) { g_c.rumble=notebook::NativeValue(Id::Rumble,v[Id::Rumble]);g_liveRumble.store(g_c.rumble); }
        if(changed&Bit(Id::MotionSteering)) g_c.motionSteering=notebook::NativeValue(Id::MotionSteering,v[Id::MotionSteering]);
        if(changed&Bit(Id::SteeringLock)) g_c.steeringLock=notebook::NativeValue(Id::SteeringLock,v[Id::SteeringLock]);
        if(changed&Bit(Id::ArmSwingSprint)) g_c.armSwingSprint=notebook::NativeValue(Id::ArmSwingSprint,v[Id::ArmSwingSprint]);
        if(changed&Bit(Id::HandbrakeA)) g_c.handbrakeA=notebook::NativeValue(Id::HandbrakeA,v[Id::HandbrakeA]);
        if(changed&Bit(Id::TurretMotion)) g_c.turretMotion=notebook::NativeValue(Id::TurretMotion,v[Id::TurretMotion]);
        if(changed&Bit(Id::TurretInvert)) g_c.turretMotionInvY=notebook::NativeValue(Id::TurretInvert,v[Id::TurretInvert]);
        auto bindingValues=notebook::Defaults();notebook::WriteBindings(bindingValues,g_c.bindings);
        notebook::Merge(bindingValues,v,changed&notebook::PageMask(notebook::Page::Bindings));
        const auto nextBindings=notebook::ReadBindings(bindingValues);
        if(bindings::Valid(nextBindings)) g_c.bindings=nextBindings;
        g_notebookControlsChanged=0;
    }
    ReleaseSRWLockExclusive(&g_notebookControlsLock);
    if(!changed) return;
    // Apply on the XInput owner, never from the UI callback. Clearing a pending
    // throw is cancellation, not a synthetic release/throw. Physical object
    // ownership stays in arms and is not touched here.
    CancelPendingInput();
    for(auto& gate:g_notebookRearm) gate.Changed();
    if(changed&Bit(Id::Rumble)) xr::SetRumble(0,0); // clear any prior scaled motor request
    LOG("notebook controls: applied changed mask %016llx:%016llx with neutral rearm",static_cast<unsigned long long>(changed.high),static_cast<unsigned long long>(changed.low));
}
void SetBodyForward(float x,float z,bool valid,bool anatomical) {
    AcquireSRWLockExclusive(&g_bodyForwardLock);
    g_bodyReference={{x,0,z},valid,anatomical};
    ReleaseSRWLockExclusive(&g_bodyForwardLock);
}
float LastMoveStick() { return g_moveMag; }
static void MapHeadMovement(XINPUT_GAMEPAD& pad,const XrPosef& head) {
    const auto body=ReadBodyForward();
    if(!body.valid) return;
    const V forward=Rot(head.orientation,{0,0,-1});
    float x=pad.sThumbLX/32767.f,y=pad.sThumbLY/32767.f;
    if(fc2vr::body_yaw::StickToHead(x,y,{forward.x,forward.y,forward.z},body.direction)) {
        pad.sThumbLX=Axis(x);
        pad.sThumbLY=Axis(y);
    }
}
static fc2vr::freecam_input::Gate g_freecamInput;
static xr::InputStamp g_freecamSource;
static uint32_t g_freecamActionMap=0;
static unsigned g_freecamHandRearm=0;
static bool FreecamHandNeutral(const xr::HandState& hand) {
    return std::isfinite(hand.squeeze) && hand.squeeze<.15f
        && std::isfinite(hand.trigger) && hand.trigger<.15f
        && std::isfinite(hand.stick.x) && std::fabs(hand.stick.x)<.2f
        && std::isfinite(hand.stick.y) && std::fabs(hand.stick.y)<.2f
        && !hand.stickClick && !hand.btn1 && !hand.btn2 && !hand.menu && !hand.extraButtons;
}
static void RearmReturningHands(xr::HandState (&hands)[2],const xr::InputStamp& stamp) {
    // Losing one controller ends the flight. The other hand can play again
    // after its own release, even if the missing controller stays disconnected.
    for(unsigned side=0;side<2;++side) if(g_freecamHandRearm&(1u<<side)) {
        auto& hand=hands[side];
        if(hand.active && hand.poseAuthority && hand.gripEvidence.Tracked() && xr::InputCurrent(stamp,side)
            && FreecamHandNeutral(hand)) g_freecamHandRearm &= ~(1u<<side);
        hand={};
    }
}
static void ClearFreecamGameplay() {
    // Preserve an established held weapon; cancel commands, not physical
    // ownership. Native interaction readiness is checked before mode entry.
    ClearPendingInput(true,false,true);
    g_last={};g_moveMag=0;g_lastHeadMove=false;g_motionAxes=0;
}
static bool MapFreecamInput(xr::HandState (&hands)[2],bool headValid,const xr::InputStamp& stamp,bool lowerFaceHeld) {
    const auto now=GetTickCount64();
    const bool current=headValid && hands[0].active && hands[1].active
        && hands[0].poseAuthority && hands[1].poseAuthority
        && hands[0].gripEvidence.Tracked() && hands[1].gripEvidence.Tracked()
        && xr::HeadCurrent(stamp) && xr::InputCurrent(stamp,0) && xr::InputCurrent(stamp,1);
    const bool eligible=g_actionMapId && FreecamControls() && !g_menuMode && !g_menuMap && !g_loadingMap
        && !g_cinematicMap && !g_vehMode && !g_mounted && !PassiveRide()
        && !g_mortarMap && !g_iedMap && !g_mapOpen && !MapControls() && !PhoneOut()
        && !g_alignmentCapture.load() && !g_weaponTestMenu.open
        && !notebook::MenuOwnsInput() && !notebook::MissionPromptOwnsInput() && freecam::desktop::Ready();
    const bool neutral=current && !lowerFaceHeld && FreecamHandNeutral(hands[0]) && FreecamHandNeutral(hands[1]);
    const bool changed=!fc2vr::authority::SameContext(g_freecamSource,stamp)
        || g_freecamSource.handGeneration[0]!=stamp.handGeneration[0]
        || g_freecamSource.handGeneration[1]!=stamp.handGeneration[1]
        || g_freecamSource.publicationGaps!=stamp.publicationGaps || g_freecamActionMap!=g_actionMapId;
    g_freecamSource=stamp;g_freecamActionMap=g_actionMapId;
    const unsigned clicks=unsigned(hands[0].stickClick)|(unsigned(hands[1].stickClick)<<1);
    const auto state=g_freecamInput.Step(now,clicks,freecam::Active(),eligible,current,neutral,changed,freecam::Pending());
    if(state.captured && !current && !freecam::FlightOwnsInput()) {
        g_freecamHandRearm=3;
        g_freecamInput={};
        freecam::SetInputCaptured(false);
        ClearFreecamGameplay();
        return true;
    }
    freecam::SetInputCaptured(state.captured);
    if(state.changed)ClearFreecamGameplay();
    if(state.toggle) {
        freecam::RequestToggle();
        LOG("freecam: both stick clicks requested toggle; gameplay controls captured");
    }
    freecam::Input input{};input.tick=stamp.receivedMs;input.valid=state.flight;
    if(input.valid) {
        auto stick=[](float v){return std::isfinite(v)?std::clamp(v,-1.f,1.f):0.f;};
        auto press=[](float v){return std::isfinite(v)?std::clamp(v,0.f,1.f):0.f;};
        input.moveX=stick(hands[0].stick.x);input.moveY=stick(hands[0].stick.y);
        input.turnX=stick(hands[1].stick.x);input.turnY=stick(hands[1].stick.y);
        input.up=press(hands[1].squeeze);input.down=press(hands[0].squeeze);
        input.faster=press(hands[1].trigger);input.slower=press(hands[0].trigger);
    }
    freecam::SubmitInput(input);
    hands[0].stickClick=(state.clicks&1)!=0;hands[1].stickClick=(state.clicks&2)!=0;
    if(!freecam::BlocksGameplay())return false;
    g_rtValue=g_moveMag=g_turnExtra=0;g_motionAxes=0;g_lastHeadMove=false;
    return true;
}
// The real pad has its own neutral release after losing VR during a shot.
static bool g_freecamNativeRearm=false;
static bool FreecamInputLost() {
    const auto state=g_freecamInput.Step(GetTickCount64(),0,freecam::Active(),false,false,false,true,freecam::Pending());
    const bool detached=freecam::FlightOwnsInput();
    if (detached || freecam::BlocksGameplay()) g_freecamNativeRearm=true;
    if(!detached && state.captured) {g_freecamHandRearm=3;g_freecamInput={};}
    freecam::SetInputCaptured(detached);
    if(state.changed)ClearFreecamGameplay();
    if(!detached)return false;
    freecam::SubmitInput({});
    g_rtValue=g_moveMag=g_turnExtra=0;g_motionAxes=0;g_lastHeadMove=false;
    return true;
}
struct NativePadLease { XINPUT_STATE* pointer=nullptr;XINPUT_STATE value{};xr::InputStamp source{};uint8_t axes=0; };
static thread_local NativePadLease g_nativePad;
static bool NativeMenuPacketExpired(const XINPUT_GAMEPAD& pad) {
    if(!pad.wButtons && !pad.sThumbLX && !pad.sThumbLY) return false;
    const bool dealer=g_dealer.page!=fc2vr::dealer::Page::None;
    // World Use is native Y. The same native Y opens Checkout, then buys.
    if((dealer || (pad.wButtons && (g_menuMap || (pad.wButtons&XINPUT_GAMEPAD_Y))))
        && notebook::DealerPage()!=g_dealer.page) return true;
    // A mission can put a Yes/No question over a previously cached A or B.
    return (g_dealer.prompt || (pad.wButtons&(XINPUT_GAMEPAD_A|XINPUT_GAMEPAD_B)))
        && notebook::MissionPromptOwnsInput()!=g_dealer.prompt;
}

static void Build(XINPUT_GAMEPAD& g, const xr::HandState* h, const XrPosef& head, bool headValid, const xr::InputStamp& stamp, bool lowerFaceHeld=false) {
    memset(&g, 0, sizeof g);
    g_lastHeadMove=false;
    g_emittedSwap={};
    g_motionAxes=0;
    UpdateVehicleMode();
    xr::HandState gameplayHands[2]={h[0],h[1]};
    // The stock splash has one action. Do not require a tracked pose, a centered
    // thumbstick, or an open grip to pass a deliberate face-button/trigger press.
    if(g_loadingMap && notebook::SplashOwnsInput()) {
        g_titleConsumed[0]=h[0].titleButtons;g_titleConsumed[1]=h[1].titleButtons;
        if(g_titleConsumed[0] || g_titleConsumed[1])g.wButtons=XINPUT_GAMEPAD_A;
        return;
    }
    for(int role=0;role<2;++role) {
        g_titleConsumed[role]&=h[role].titleButtons;
        // Face button layout stays physical when the weapon hand is swapped.
        auto& face=gameplayHands[xr::PhysicalSide(role)];
        if(g_titleConsumed[role]&1)face.btn1=false;
        if(g_titleConsumed[role]&2)face.btn2=false;
        if(g_titleConsumed[role]&4)gameplayHands[role].trigger=0;
    }
    if(freecam::Enabled() && MapFreecamInput(gameplayHands,headValid,stamp,lowerFaceHeld)) {
        radio::Update(0,false,true,false,0,0,GetTickCount64());
        return;
    }
    auto capture=g_alignmentCapture.load();
    const bool align=capture==AlignmentOpen && !g_menuMap && !g_loadingMap;
    const bool resume=capture && capture!=AlignmentOpen;
    if(resume && stamp.sequence>capture) g_alignmentCapture.compare_exchange_strong(capture,0);
    for(int side=0;side<2;++side) {
        auto& gate=g_alignmentRearm[side];
        if(align || resume) {
            gate.stick.Changed();gate.stickClick.Changed();gate.button1.Changed();
            gate.button2.Changed();gate.trigger.Changed();
        }
        gate.Filter(gameplayHands[side]);
    }
    // ForRole keeps the left stick physical in both handedness layouts.
    auto& reset=g_history.bodyReset;
    const auto& previous=g_history.recenterStamp;
    const bool resetAllowed=!align && !resume && !g_menuMode && !g_menuMap && !g_loadingMap &&
        !g_cinematicMap && !g_weaponTestMenu.open && !notebook::MenuOwnsInput() &&
        !notebook::MissionPromptOwnsInput() && !arms::LoadingTransition() && !freecam::BlocksGameplay() &&
        headValid && h[0].active && h[1].active && xr::InputCurrent(stamp,0) && xr::InputCurrent(stamp,1) &&
        fc2vr::authority::SameContext(previous,stamp) && previous.publicationGaps==stamp.publicationGaps &&
        previous.handGeneration[0]==stamp.handGeneration[0] && previous.handGeneration[1]==stamp.handGeneration[1];
    const auto resetNow=GetTickCount64();
    if(reset.Update(gameplayHands[0].stickClick,h[0].squeeze>=.6f && h[1].squeeze>=.6f,resetAllowed,resetNow))
        g_bodyResetAt=resetNow;
    if(reset.phase!=bindings::BodyResetChord::Idle) gameplayHands[0].stickClick=false;
    if(wristwatch::Enabled() || wristwatch::OwnsGrip()) {
        const int right=xr::PhysicalSide(1), left=xr::PhysicalSide(0);
        auto& hand=gameplayHands[right];
        const auto tracked=[&](int role) {
            return headValid && gameplayHands[role].poseAuthority && gameplayHands[role].gripEvidence.Tracked()
                && xr::InputCurrent(stamp,role);
        };
        const bool allowed=g_normalMap && !g_menuMode && !g_menuMap && !g_loadingMap && !g_cinematicMap
            && !g_vehMode && !PassiveRide() && !g_mounted && !g_mapOpen && !PhoneOut() && !MonocularOut()
            && !g_mortarMap && !g_iedMap && !WatchActive() && !arms::Swimming()
            && !arms::MotionGestureBusy() && !align && !resume && !WeaponTestMenuActive()
            && !(WorldGripHands()&(1u<<right)) && !PhysicalThrowClaimed(right)
            && (xr::LeftHanded() || !arms::EquippedWeapon().owner)
            && !notebook::MenuOwnsInput() && !notebook::MissionPromptOwnsInput();
        const auto advance=Rot(hand.grip.orientation,{0,0,-.035f});
        const auto x=Rot(hand.grip.orientation,{1,0,0}), y=Rot(hand.grip.orientation,{0,1,0});
        const auto at=hand.grip.position;
        if(wristwatch::Capture(stamp,allowed,tracked(right),tracked(left),hand.squeeze,hand.trigger,
            {at.x+advance.x,at.y+advance.y,at.z+advance.z},{x.x,x.y,x.z},{y.x,y.y,y.z})) hand.squeeze=0;
        // Face buttons retain their physical layout in left-handed play.
        if(wristwatch::Confirm(stamp,gameplayHands[1].btn1,allowed && tracked(left) && tracked(right)))
            gameplayHands[1].btn1=false;
    }
    h=gameplayHands;
    const auto now=GetTickCount64();
    {   // Vehicle radio, driver seat: right stick (unused there) held straight up / down = next / previous track, two quick downs = on/off.
        const bool radioPaused=g_menuMode || g_menuMap || g_loadingMap || g_cinematicMap;
        const int stickHand=xr::PhysicalSide(1); // Right stick stays physical in both layouts.
        const bool radioStick=g_vehMode==1 && !radioPaused && !g_driverGunHeld && !WeaponTestMenuActive()
            && !h[1].stickClick && h[stickHand].active && xr::InputCurrent(stamp,stickHand);
        const int tick=radio::Update(g_vehMode,g_vehicleSeatMap,radioPaused,radioStick,h[1].stick.x,h[1].stick.y,now,RadioTransition());
        if(tick) xr::Haptic(stickHand,tick>=2?.45f:.3f,tick>=2?.12f:.05f);   // on/off: a longer pulse
    }
    const int nativePhone=g_nativePhone.load(std::memory_order_relaxed);
    if(nativePhone>=0) g_phoneOut.store(nativePhone!=0,std::memory_order_relaxed);
    auto& recenterChord=g_history.recenterChord;
    auto& recenterStamp=g_history.recenterStamp;
    const bool chordContext=!align && !resume && !g_menuMode && !g_menuMap && !g_loadingMap && !g_cinematicMap
        && !g_weaponTestMenu.open && !PassiveRide() && headValid && g_c.recenterHoldMs>0
        && h[0].active && h[1].active && !h[0].systemRecenter && !h[1].systemRecenter
        && xr::InputCurrent(stamp,0) && xr::InputCurrent(stamp,1);
    if(!chordContext || !fc2vr::authority::SameContext(recenterStamp,stamp)
        || recenterStamp.handGeneration[0]!=stamp.handGeneration[0] || recenterStamp.handGeneration[1]!=stamp.handGeneration[1]) {
        recenterChord={};
        if(h[0].btn2 || h[1].btn2) recenterChord.phase=bindings::RecenterChord::Release;
    }
    recenterStamp=stamp;
    if(chordContext) {
        const unsigned down=unsigned(h[0].btn2)|(unsigned(h[1].btn2)<<1);
        const auto chord=recenterChord.Update(down,now,std::max(2000,g_c.recenterHoldMs));
        gameplayHands[0].btn2=(chord.buttons&1)!=0;
        gameplayHands[1].btn2=(chord.buttons&2)!=0;
        if(chord.recenter) {
            InterlockedExchange(&g_recenterReq,1);
            xr::Haptic(0,.5f,.08f);xr::Haptic(1,.5f,.08f);
            LOG("controls: both upper face buttons held - recenter");
        }
    }
    if(!WalkingBriefing() || g_menuMode) {g_briefingCrouchAt=0;g_briefingCrouchArmed=false;}
    if(g_menuMode || g_menuMap || g_loadingMap || g_cinematicMap || g_vehMode || PassiveRide())
        g_mono=g_monoFace=false;
    const bool repairing=g_normalMap && !g_vehMode && arms::VehicleRepairOwnsHands();
    fc2vr::weapon_test::MenuInput testInput;
    if(!h[1].stickClick) g_swapClickReserved=false;
    else if(!g_utilityClickDown && !g_weaponTestMenu.open && g_c.bindings[bindings::Action::WeaponCycle]==bindings::Input::RightStickClick
        && ReadWeaponSwap().target) g_swapClickReserved=true;
    testInput.enabled=g_c.weaponTesting&&g_c.holsterLayout && !g_swapClickReserved;
    testInput.allowed=!repairing&&g_normalMap&&!g_menuMode&&!g_menuMap&&!g_loadingMap&&!g_cinematicMap
        &&!g_vehMode&&!g_mounted&&!PassiveRide()&&!g_mapOpen&&!g_phoneOut
        &&!AmmoPouchAdjusting()&&!arms::ManualAmmoHandBusy()&&!PhysicalThrowClaimed(0)&&!PhysicalThrowClaimed(1)
        &&!(h[0].squeeze>.35f&&!g_leftClaimed); // do not compete with the existing left-grip utility chord
    testInput.current=h[0].active&&h[1].active&&headValid&&xr::InputCurrent(stamp,0)&&xr::InputCurrent(stamp,1);
    testInput.click=h[1].stickClick;testInput.give=h[1].btn1;testInput.wear=h[0].btn1;testInput.close=h[1].btn2;
    testInput.x=h[1].stick.x;testInput.y=h[1].stick.y;testInput.trigger=h[1].trigger;testInput.leftTrigger=h[0].trigger;
    testInput.now=GetTickCount64();testInput.generation=stamp.generation;
    AcquireSRWLockExclusive(&g_weaponTestLock);
    const auto testEvent=g_weaponTestMenu.Step(testInput);const auto testMenu=g_weaponTestMenu;
    ReleaseSRWLockExclusive(&g_weaponTestLock);
    g_weaponTestBlocked=testEvent.blocked;
    if(testEvent.opened)xr::Haptic(1,.7f,.09f);
    else if(testEvent.changed)xr::Haptic(1,.25f,.025f);
    if(testEvent.action==1)arms::RequestTestWeapon(testMenu.weapon);
    if(testEvent.action==3)arms::RequestTestVehicle(testMenu.vehicle);
    if(testEvent.action==2) {
        char command[48],reply[160];snprintf(command,sizeof command,"fc2vr_condition %d",fc2vr::weapon_test::Conditions[testMenu.condition]);
        arms::WeaponTestCommand(command,true,reply,sizeof reply);
    }
    if(testEvent.blocked) {
        g_walkResume={};
        ResetDriverSidearmInput();
        // Preserve the held-gun grip intent; only menu buttons/sticks are consumed.
        // No trigger, jump, native use, recenter or throw edge reaches gameplay.
        g_turnExtra=0;g_moveMag=0;g_aimHand=-1;g_usePulse=0;
        g_iedInput.changeMode={};g_iedInput.use={};g_iedHeld=false;
        g_swapHold={};g_swapAiming=false;g_cycleButton.Reset();
        PublishWeaponHold(testInput.now);
        return;
    }
    const bool gameplayBindings=!g_menuMode && !g_menuMap && !g_loadingMap && !g_cinematicMap
        && !g_vehMode && !g_mounted && !PassiveRide()
        && (g_normalMap || g_interactionMap || g_locomotionMap || MapControls());
    const bool placementMap=g_cinematicMapId && g_actionMapId==g_cinematicMapId;
    uintptr_t iedOwner=0;
    const int iedMode=((gameplayBindings && g_normalMap) || (placementMap && g_iedPlacement.owner))
        ? arms::IedMode(iedOwner) : -1;
    // Dunia briefly uses the cinematic action map to attach a charge. Carry
    // only the established squeeze across that animation. Triggers still rearm.
    auto placement=g_iedPlacement;
    const bool sameGrip=placement.owner && placement.owner==iedOwner && g_weaponHold.holding
        && g_c.weaponGrip && placement.handGeneration==stamp.handGeneration[1]
        && headValid && h[1].active && h[1].poseAuthority && h[1].gripEvidence.Tracked()
        && xr::InputCurrent(stamp,1) && std::isfinite(h[1].squeeze) && h[1].squeeze>.35f
        && !g_menuMode && !g_menuMap && !g_loadingMap && !g_vehMode && !g_mounted && !g_phoneOut;
    const bool recentPress=now-placement.pressed<=500;
    const bool placing=sameGrip && placementMap && (placement.animating || recentPress);
    const bool returning=sameGrip && gameplayBindings && g_iedMap && placement.animating;
    if(placing) placement.animating=true;
    else if(!sameGrip || !g_iedMap || iedMode!=0 || !recentPress || returning) placement={};
    // Remember the origin across the binding reset, but never replay stored axes.
    using Walk=fc2vr::input::WalkContext;
    const bool walkContextValid=headValid && !g_menuMode && !g_menuMap && !g_loadingMap && !g_mounted && !g_mapOpen && !g_phoneOut
        && !MapControls() && !align && !resume && !g_alignmentRearm[0].stick.waiting;
    const bool walkCurrent=walkContextValid && h[0].active && xr::InputCurrent(stamp,0);
    const bool outside=g_normalMap && g_actionMapId && !g_mortarMap && !g_iedMap;
    const Walk context=(placementMap || (g_vehMode && g_cinematicMap) || (outside && PassiveRide())) ? Walk::Animation
        : g_vehMode ? Walk::Seat
        : gameplayBindings && WalkingBriefing() ? Walk::Inside
        : gameplayBindings && outside ? Walk::Outside : Walk::Other;
    auto walk=g_walkResume;
    const bool resumeWalk=walk.Update(context,stamp.handGeneration[0],walkCurrent,g_notebookRearm[0].stick.waiting);
    if(g_bindingContextKnown && gameplayBindings!=g_bindingContext) {
        CancelPendingInput(placing || returning,true);g_mappingGeneration=stamp.generation;
        for(auto& gate:g_notebookRearm) gate.Changed();
        if(returning) g_notebookRearm[1].squeeze.waiting=false;
        if(resumeWalk) {
            g_notebookRearm[0].stick.waiting=false;
        }
    }
    g_walkResume=walk;
    g_iedPlacement=placement;
    g_bindingContext=gameplayBindings;g_bindingContextKnown=true;
    // The map and the visible weapon can arrive on different native ticks.
    // Reserve the triggers during that handoff, then route only on agreement.
    const bool reserveIed=g_iedMap || iedMode>=0;
    if(g_iedInput.reserved!=reserveIed) {
        for(auto& hand:g_notebookRearm) hand.trigger.Changed();
        g_iedInput.reserved=reserveIed;
    }
    if(g_iedInput.owner!=iedOwner || g_iedInput.mode!=iedMode) {
        g_iedInput.changeMode={};g_iedInput.use={};
        g_iedInput.owner=iedOwner;g_iedInput.mode=iedMode;
    }
    const xr::HandState rawRight=h[1];
    const float turretSqueeze[]={h[0].squeeze,h[1].squeeze};
    const auto dealerPage=g_menuMap?notebook::DealerPage():fc2vr::dealer::Page::None;
    const bool missionPrompt=g_actionMapId==kLoadingActionMap && notebook::MissionPromptOwnsInput();
    // Use opens the shop and Checkout changes what A means. Carry only
    // physical inputs released since the new native page took ownership.
    g_dealer.Update(dealerPage,missionPrompt,stamp.handGeneration,g_notebookRearm);
    xr::HandState hm[2] = {h[0], h[1]};
    for(int side=0;side<2;++side) {
        auto& gate=g_notebookRearm[side];
        gate.Filter(hm[side]);
        hm[side].extraButtons=gate.FilterExtras(hm[side].extraButtons,hm[side].active);
    }
    if (g_menuMode) { for (auto& x : hm) { x.stick.x = x.stick.y = 0; x.stickClick = false; } }   // the sticks drive the mod's menu
    const bool physicalThrowMode=g_c.physicalGrenades&&g_c.holsterLayout;
    UpdatePhysicalThrow(h,!repairing && headValid && gameplayBindings && g_normalMap && !g_mapOpen && !g_phoneOut && !g_menuMode,stamp,now);
    // Consume the whole pouch chord through neutral rearm. Gameplay bindings,
    // generic grip-use and legacy grenade arcs never see either release edge.
    if(AmmoPouchAdjusting()) {hm[0].trigger=0;hm[0].squeeze=0;g_lGripNoUse=true;g_usePulse=0;}
    const bool holdContext=!g_menuMode && !g_menuMap && !g_loadingMap && !g_cinematicMap
        && !g_vehMode && !g_mounted && !PassiveRide() && !g_phoneOut
        && (((g_normalMap || WalkingBriefing()) && !g_mapOpen) || (MapControls() && g_mapReal));
    const bool holsterCurrent=rawRight.active && rawRight.gripValid && rawRight.poseAuthority
        && headValid && xr::InputCurrent(stamp,1) && !g_notebookRearm[1].squeeze.waiting;
    const bool resumingGrip=g_weaponHold.holding&&g_weaponHold.intent==holsters::Intent::Suspended;
    if(placing) g_weaponHold.Suspend();
    const bool returned=!placing && g_weaponHold.Update(g_c.weaponGrip!=0,holdContext,holsterCurrent,rawRight.squeeze,xr::WeaponHoldInputGap());
    if(resumingGrip&&g_weaponHold.intent==holsters::Intent::Held)g_rGripDown=true;
    PublishWeaponHold(now);
    const bool rightTracked=holsterCurrent && rawRight.aimValid
        && rawRight.gripEvidence.Tracked() && rawRight.aimEvidence.Tracked();
    const bool iedHeld=g_iedMap && iedMode>=0 && holdContext && !g_mono && !repairing
        && !g_rightFree && !g_handsAway && g_pendingSlot<0 && !PhysicalThrowClaimed(1)
        && rightTracked && (!g_c.weaponGrip || g_weaponHold.intent==holsters::Intent::Held);
    g_iedHeld=iedHeld;
    bool iedSwitch=false,iedUse=false;
    if(reserveIed) {
        if(stamp.handGeneration[1]!=g_iedInput.use.handGeneration) g_iedInput.changeMode={};
        const bool leftFree=h[0].active && h[0].poseAuthority && h[0].gripEvidence.Tracked()
            && xr::InputCurrent(stamp,0) && !AmmoPouchAdjusting() && !PhysicalThrowClaimed(0)
            && !arms::ManualAmmoHandBusy() && !g_notebookRearm[0].trigger.waiting;
        iedSwitch=g_iedInput.changeMode.Update(h[0].trigger,iedHeld && leftFree,stamp.handGeneration[0]);
        const bool wasUsing=g_iedInput.use.down;
        iedUse=g_iedInput.use.Update(rawRight.trigger,iedHeld && !iedSwitch
            && !g_notebookRearm[1].trigger.waiting,stamp.handGeneration[1]);
        if(iedUse && !wasUsing && iedMode==0 && g_c.weaponGrip)
            g_iedPlacement={iedOwner,stamp.handGeneration[1],now,false};
        // Consume both physical triggers before remappable actions and gestures.
        // All other mapped inputs keep their existing owners.
        hm[0].trigger=hm[1].trigger=0;
    }
    if(returned) { ClearWeaponPulses();InterlockedExchange(&g_selectReq,0);HolsterCue(1,.45f,.055f); }
    if(g_c.weaponGrip && g_weaponHold.intent!=holsters::Intent::Held) ClearWeaponPulses();
    if(!holdContext && !MapControls()) {g_holsterArmed=false;g_hoverZone=Z_NONE;}
    if(!holsterCurrent) g_holsterArmed=false;
    else if(rawRight.squeeze<.35f) g_holsterArmed=true;
    if(!g_mounted) {g_turretAim.mask=0;g_turretGrip=false;}
    const bool shadowTest = g_c.shadowTestController && !g_menuMode && g_normalMap
        && !g_menuMap && !g_cinematicMap && !g_loadingMap && g_vehMode == 0 && !PassiveRide();
    if (g_shadowTestHold.Update(now, shadowTest && hm[0].active, hm[0].btn2)) {
        const DWORD tick = GetTickCount();
        InterlockedExchange(&g_shadowTestReq, (LONG)(tick ? tick : 1u));
        LOG("controls: shadow-test-8 left Y held - coverage toggle requested");
    }
    if (shadowTest) hm[0].btn2 = false; // consume both edges; never open the map during this test
    h = hm;
    const xr::HandState& L = h[0]; const xr::HandState& R = h[1];
    // Native notebook navigation always uses physical A/B and unrotated axes.
    // It never reaches gameplay tap/hold, grips, throws or weapon selection.
    // The title notebook shares its action map with loading screens. Check
    // which UI owns input before mapping its physical Back and Accept buttons.
    if(g_menuMap || missionPrompt || (g_actionMapId==kLoadingActionMap && notebook::MenuOwnsInput())) {
        g_chargingRoute.Retire();g_chargingTriggerOwner.store(nullptr);
        if(dealerPage!=fc2vr::dealer::Page::None || missionPrompt) {
            notebook::ResetOptionsFooter();
            g=fc2vr::dealer::Pad(g_dealer,L,R);
            return;
        }
        static bool guideReady=false;
        if(notebook::GuidePage()>=0) {
            const float x=L.stick.x;
            if(!R.btn1 && std::abs(x)<.35f) guideReady=true;
            else if(guideReady && (R.btn1 || std::abs(x)>.65f)) {
                notebook::GuideStep(R.btn1 || x>0 ? 1 : -1);
                guideReady=false;
            }
            if(R.btn2) {g.wButtons|=XINPUT_GAMEPAD_B;guideReady=false;}
            return;
        }
        guideReady=false;
        if (!g_menuMode && notebook::RouteOptionsFooter(std::max(L.squeeze,R.squeeze),L.stick.x,L.stick.y,R.btn1,R.btn2)) return;
        g.sThumbLX=Axis(L.stick.x);g.sThumbLY=Axis(L.stick.y);
        g.sThumbRX=Axis(R.stick.x);g.sThumbRY=Axis(R.stick.y);
        if(R.btn1) g.wButtons|=XINPUT_GAMEPAD_A;
        if(R.btn2) g.wButtons|=XINPUT_GAMEPAD_B;
        if(L.btn1) g.wButtons|=XINPUT_GAMEPAD_X;
        if(L.btn2) g.wButtons|=XINPUT_GAMEPAD_Y;
        if(L.menu) g.wButtons|=XINPUT_GAMEPAD_START;
        return;
    }
    notebook::ResetOptionsFooter();
    const bool driverCharge=DrivingSidearm() && arms::ManualPistolReloadActive() && !(WheelHands()&1u);
    const bool chargingContext=((holdContext && g_normalMap && !g_rightFree) || driverCharge) && !g_mapOpen && !g_mortarMap && !g_mono
        && !repairing && g_aimHand<0 && !AmmoPouchAdjusting()
        && !PhysicalThrowClaimed(0) && L.poseAuthority && L.gripValid && xr::InputCurrent(stamp,0);
    void* chargingTarget=nullptr;
    if(chargingContext && g_chargingRoute.WantsTarget(L.trigger))
        chargingTarget=arms::ManualChargingTriggerTarget({L.grip.position.x,L.grip.position.y,L.grip.position.z},stamp);
    const bool chargingTrigger=g_chargingRoute.Update(L.trigger,chargingTarget);
    if(!chargingContext || (g_chargingRoute.Owner() && g_chargingRoute.Owner()!=arms::CurrentWeapon()))
        g_chargingRoute.Retire();
    g_chargingTriggerOwner.store(g_chargingRoute.Owner());
    const auto previousButtons=g_bindingDown;
    g_bindingDown=gameplayBindings?bindings::Buttons(L,R,g_bindingDown):0;
    if(chargingTrigger)g_bindingDown&=~bindings::Bit(bindings::Input::LeftTrigger);
    // Decide the advanced chord only on a fresh click. A support hand may
    // never steal weapon cycle, and releasing the modifier cannot turn a chord
    // into an ordinary click half way through the same press.
    if(gameplayBindings && R.stickClick && !g_utilityClickDown) {
        g_utilityChord=!g_swapClickReserved && L.squeeze>.6f && !g_leftClaimed && !PhysicalThrowClaimed(0) && !g_mapOpen && !MapControls()
            && !arms::MotionGestureBusy() && !TurretGripClaimed() && g_normalMap;
        g_utilityCancelled=false;
    }
    const bool utilityWasChord=g_utilityChord;
    if(gameplayBindings && g_utilityChord) {
        if(g_leftClaimed || PhysicalThrowClaimed(0) || arms::MotionGestureBusy() || TurretGripClaimed() || g_mapOpen || !g_normalMap)
            g_utilityCancelled=true;
        const auto event=g_utilityCancelled ? bindings::TapHold::Events{} : g_utilityButton.Update(now,R.stickClick,1000);
        if(event.hold) { InterlockedExchange(&g_recapReq,1);xr::Haptic(1,.4f,.05f); }
        if(event.tap) { InterlockedExchange(&g_holsterReq,1);xr::Haptic(1,.5f,.05f); }
        g_bindingDown&=~bindings::Bit(bindings::Input::RightStickClick);
    }
    if(!R.stickClick) { g_utilityChord=g_utilityCancelled=false;g_utilityButton.Reset(); }
    g_utilityClickDown=gameplayBindings && R.stickClick;
    const auto mapped=[&](bindings::Action action) {
        return gameplayBindings && bindings::Down(g_bindingDown,g_c.bindings[action]);
    };
    const auto pressed=g_bindingDown & ~previousButtons;
    const auto justPressed=[&](bindings::Action action) {return bindings::Down(pressed,g_c.bindings[action]);};
    const bool shortcutContext=gameplayBindings && g_normalMap && !g_mapOpen && !MapControls()
        && !g_phoneOut && !repairing && !reserveIed && !g_mortarMap && PhysicalThrowHand()<0
        && now>=g_physicalUntil.load() && !g_physicalClaim.load() && !arms::ClimbingActive();
    if(shortcutContext && justPressed(bindings::Action::Flashlight)) g_flash=!g_flash;
    const bool swapContext=gameplayBindings && (g_normalMap || WalkingBriefing()) && !repairing
        && !g_mapOpen && !MapControls() && !g_phoneOut && !g_mortarMap && !reserveIed
        && PhysicalThrowHand()<0;
    const bool swapButton=swapContext && mapped(bindings::Action::WeaponCycle);
    g_swapAiming=swapButton;
    const bool useHeld=gameplayBindings?mapped(bindings::Action::Use):L.btn1;
    if(!useHeld) g_history.repairUseClaimed=false;
    if(useHeld && !g_history.usePrev && !g_history.repairUseClaimed && gameplayBindings && g_normalMap
        && !swapButton && !repairing && !g_menuMode && !g_mapOpen && !g_phoneOut && !g_mounted
        && !g_vehMode && !g_turretGrab.EnteringMount() && !g_menuMap && !g_cinematicMap && !g_loadingMap
        && headValid && R.poseAuthority && xr::InputCurrent(stamp,1))
        g_history.repairUseClaimed=arms::RequestSelectedRepair();
    const bool useButton=!swapButton && !repairing && !g_history.repairUseClaimed && useHeld;
    const bool physicalMortar=g_mortarMap && arms::MortarPhysicalMode();
    const bool mortarAiming=physicalMortar && gameplayBindings && !g_rightFree && arms::MortarPlantRequested();
    const bool rawMap=gameplayBindings?mapped(bindings::Action::Map):L.btn2;
    const bool mortarMapPress=rawMap && !g_history.mapDown && mortarAiming && !MapControls() && !g_mapOpen;
    // Keep the whole press with its original owner, even if the player releases the planted grip first.
    g_history.mortarMapClaimed=rawMap && (mortarMapPress || g_history.mortarMapClaimed);
    g_history.mapDown=rawMap;
    const bool mapButton=rawMap && !g_history.mortarMapClaimed;
    fc2vr::turret::GrabInput grab;
    grab.now=now;grab.enabled=g_c.turretMotion!=0;grab.mounted=g_mounted;
    grab.generation=stamp.generation;grab.handGeneration[0]=stamp.handGeneration[0];grab.handGeneration[1]=stamp.handGeneration[1];
    grab.transitioning=g_cinematicMap;
    grab.blocked=g_menuMode || g_menuMap || g_loadingMap || (g_vehMode && !g_mounted && !grab.transitioning)
        || (!InteractionControls() && !g_mounted && !grab.transitioning);
    grab.valid=L.poseAuthority && R.poseAuthority && L.gripValid && R.gripValid &&
        xr::InputCurrent(stamp,0) && xr::InputCurrent(stamp,1);
    // The turret rearms its own grips. Momentarily zeroed gameplay bindings
    // during a native mount would otherwise look like a physical release.
    grab.left=turretSqueeze[0];grab.right=turretSqueeze[1];
    AcquireSRWLockShared(&g_turretTargetLock);
    if(now-g_turretTargetTick<150) { grab.target=g_turretTarget;grab.handsNear=g_turretNear; }
    ReleaseSRWLockShared(&g_turretTargetLock);
    const bool entryWasPending=g_turretGrab.EnteringMount();
    const bool gripUsePulse=!repairing && g_usePulse>now;
    const bool explicitTurretUse=useButton && !g_history.usePrev && grab.target;
    grab.nativeGripUse=InteractionControls() && (gripUsePulse || explicitTurretUse)
        && (grab.left>.6f || grab.right>.6f);
    grab.manualUse=useButton && !grab.nativeGripUse && !entryWasPending;
    const auto grabbed=g_turretGrab.Update(grab);g_turretClaim=grabbed.claim;
    g_turretMountViewUntil=g_turretGrab.SteadyEntry()?now+200:0;
    const bool mountGrip=g_turretGrab.EnteringMount() && (grab.left>=.35f || grab.right>=.35f);
    g_turretMountGripUntil=mountGrip?now+150:0;
    if(entryWasPending && grab.mounted && !g_turretGrab.EnteringMount()) {
        g_usePulse=g_turretUsePulse=0;
        LOG("turret: mount confirmed, entry Use cleared");
    }
    if(grabbed.cancel)g_turretUsePulse=0;
    if(grabbed.use) {
        g_turretUsePulse=now+120;xr::Haptic(0,.45f,.04f);xr::Haptic(1,.45f,.04f);
        LOG("motion-113 turret grab: native %s requested, target %016llx",g_mounted?"exit":"enter",(unsigned long long)grab.target);
    }
    const V forward=Rot(head.orientation,{0,0,-1});
    // The tracked poses are sampled at XR predictedTime. GetTickCount64 is a
    // freshness/timeout clock and can repeat on adjacent 90 Hz input samples.
    const bool poseClock=stamp.predictedTime>0;
    const double sampleSeconds=double(stamp.predictedTime)*1e-9;
    const bool zeroHost=g_motionSequence && stamp.sequence!=g_motionSequence && now==g_motionHost;
    g_motionHost=now;g_motionSequence=stamp.sequence;
    fc2vr::wheel::Input wheel;
    const bool gripUse=arms::ReadNotebookGripInteract();
    const auto gunOption=g_driverOptionGeneration.load();
    if(g_driverSampledGeneration!=gunOption) ResetDriverSidearmInput();
    const bool gunContext=DriverSidearmEnabled() && g_vehMode==1 && !g_mounted && !g_menuMode && !MapControls()
        && !g_menuMap && !g_loadingMap && !g_cinematicMap && !g_mapOpen && !PhoneOut() && !L.btn1 && !L.btn2
        && !L.menu && !R.stickClick && !freecam::BlocksGameplay() && !arms::LoadingTransition();
    // Seat height belongs to the driver, including while steering by stick,
    // braking, or drawing a pistol. Resolve the seat once for all three users.
    void* seatPawn=g_vehMode==1 && !g_loadingMap ? arms::LocalPawnIdentity() : nullptr;
    const auto seat=seatPawn?ResolveDriver(seatPawn):NativeDriver{};
    g_quadDriver=seat.quad?seat.vehicle:0;
    void* gunPawn=gunContext?seatPawn:nullptr;
    const auto gunDriver=gunPawn?seat:NativeDriver{};
    g_sidearmSeat.store(gunDriver.boat ? 0 : gunDriver.vehicle);
    const bool hipGrip=gunPawn && gunDriver.vehicle && !gunDriver.boat && rightTracked
        && R.squeeze>=.6f && RightHandZone(R,head)==Z_HIP;
    const auto gunOwner=gunContext && !gunDriver.boat && (g_driverGunHeld || hipGrip)
        ?ResolveSteeringOwner(gunPawn,gunDriver):NativeSteeringOwner{};
    const bool gunHip=hipGrip && gunOwner.pawn;
    if(R.squeeze<.35f) g_driverReservedGrip=false;
    if(gunHip && R.squeeze>.60f) g_driverReservedGrip=true;
    const auto drivingButtons=fc2vr::input::DrivingLayout(g_c.motionSteering!=0,g_c.handbrakeA!=0,
        L.stickClick,R.btn1,L.squeeze,g_driverReservedGrip?0.f:R.squeeze,gripUse);
    wheel.allowed=g_c.motionSteering && g_vehMode==1 && !g_menuMode && !MapControls()
        && !g_loadingMap && !g_menuMap && !L.btn2 && !L.menu && !L.btn1 && !drivingButtons.changeSeat && poseClock;
    wheel.headTracked=headValid;wheel.seconds=sampleSeconds;wheel.sequence=stamp.sequence;wheel.generation=stamp.generation;
    wheel.head={head.position.x,head.position.y,head.position.z};wheel.forward={forward.x,forward.y,forward.z};
    wheel.fullLockDegrees=g_c.steeringLock;
    for(int side=0;side<2;++side) {
        wheel.tracked[side]=h[side].gripValid && h[side].poseAuthority;
        wheel.hand[side]={h[side].grip.position.x,h[side].grip.position.y,h[side].grip.position.z};
        wheel.squeeze[side]=h[side].squeeze;wheel.handGeneration[side]=stamp.handGeneration[side];
    }
    auto pawn=wheel.allowed?seatPawn:nullptr;
    const auto driver=pawn?seat:NativeDriver{};
    const uintptr_t boat=driver.boat?driver.vehicle:0;
    fc2vr::driving_sidearm::Sample gunSample{};
    gunSample.vehicle=gunDriver.vehicle;
    gunSample.seconds=sampleSeconds;
    gunSample.grip=R.squeeze;gunSample.trigger=R.trigger;gunSample.brake=chargingTrigger?0.f:L.trigger;
    gunSample.allowed=gunContext && !gunDriver.boat && !drivingButtons.changeSeat && (!g_driverGunHeld || gunOwner.pawn);
    gunSample.tracked=rightTracked && L.active && xr::InputCurrent(stamp,0) && poseClock;
    gunSample.hip=gunHip;
    gunSample.reload=R.btn2;gunSample.handbrake=drivingButtons.handbrake;
    if(gunOwner.pawn) gunSample.speedValid=ReadDriverRoadSpeed(gunOwner,gunDriver.entity,gunSample.speed);
    auto driverGun=g_driverGun.Update(gunSample);
    g_driverGunHeld=(driverGun.actions&fc2vr::driving_sidearm::Held)!=0;
    if(g_driverGunHeld) wheel.squeeze[1]=0;
    const bool handlingAmmo=g_driverGunHeld && arms::ManualPistolGrasp();
    g_driverReloadGrip=g_driverGunHeld && L.squeeze>.35f && (handlingAmmo || g_driverReloadGrip);
    if(handlingAmmo || g_driverReloadGrip) wheel.squeeze[0]=0;
    g_boatDriver=boat;
    fc2vr::wheel::Output tiller{};
    if(boat && L.active && xr::InputCurrent(stamp,0)){
        AcquireSRWLockShared(&g_bodyForwardLock);
        const auto ref=g_bodyReference;
        ReleaseSRWLockShared(&g_bodyForwardLock);
        tiller=g_leftTiller.Update(boat,wheel,ref.valid?fc2vr::tracking::Vec3{ref.direction.x,0,ref.direction.z}:wheel.forward,now);
    }else g_leftTiller.Reset();
    const auto lever=g_boatLever.Update(tiller.engaged?0:boat,wheel,boat && BoatLeverNear(boat,stamp,now),now);
    static bool wasTiller=false;static uint64_t nextTiller=0;
    if(tiller.engaged!=wasTiller || (tiller.engaged && now>=nextTiller)){
        DLOG("tiller held=%d axis=%.3f seat=%d",int(tiller.engaged),tiller.axis,int(seat.boat));
        wasTiller=tiller.engaged;nextTiller=now+350;
    }
    if(boat) wheel.allowed=false;
    const auto land=boat?0:driver.vehicle;
    if(g_wheelDriver.exchange(land)!=land)g_wheel.Reset();
    wheel.useRim=land!=0;
    if(land)wheel.rim=ReadWheelRim(land,stamp,now);
    wheel.expectBars=land && driver.quad;
    wheel.receivedMs=stamp.receivedMs;
    if(land && !driver.quad && wheel.rim.handlebars) wheel.allowed=false;
    const bool wheelWasOn=g_wheelOn;
    const auto wheelOutput=g_wheel.Update(wheel);
    const auto steering=tiller.engaged?tiller:boat?lever:wheelOutput;
    if(g_vehMode==1) TraceWheelDecision(now,g_wheel.Diagnostics(),h,steering);
    if(steering.engaged!=g_wheelOn) {
        if(g_wheelReports++<40) LOG("steering: %s %s",boat?"boat lever":driver.quad?"ATV handlebars":"wheel",
            steering.engaged?"acquired":"released");
        g_wheelOn=steering.engaged;
    }
    const unsigned gripMask=(steering.held[0]?1u:0u)|(steering.held[1]?2u:0u);
    for(int side=0;side<2;++side)
        if((gripMask&~g_history.wheelGripMask)&(1u<<side))xr::Haptic(side,.25f,.04f);
    g_history.wheelGripMask=gripMask;
    fc2vr::input::VehicleGripInput vehicleUse;
    vehicleUse.now=now;vehicleUse.seat=g_vehMode;vehicleUse.generation=stamp.generation;
    vehicleUse.handGeneration[0]=stamp.handGeneration[0];vehicleUse.handGeneration[1]=stamp.handGeneration[1];
    // Use the verified seat even while the map, stick or tracking gates
    // suspend steering. The normal left face button remains native Use.
    vehicleUse.allowed=gripUse && !(seat.boat && g_c.motionSteering) && !g_mounted && !g_menuMode && !g_menuMap && !g_loadingMap && !g_cinematicMap
        && !MapControls() && !L.btn1 && !L.btn2 && !L.menu && !drivingButtons.changeSeat;
    vehicleUse.current=L.active && R.active && xr::InputCurrent(stamp,0) && xr::InputCurrent(stamp,1);
    vehicleUse.wheelClaimed=wheelWasOn || steering.engaged;
    vehicleUse.left=L.squeeze;vehicleUse.right=R.squeeze;
    const auto vehicleExit=g_vehicleGripUse.Update(vehicleUse);
    if(vehicleExit.use && g_driverGunHeld) {
        ResetDriverSidearmInput();
        driverGun={0,0,true,false};
    }
    PublishDriverGun(stamp,gunPawn,gunDriver.vehicle,driverGun.actions,gunOption);
    if(vehicleExit.pressed) {
        xr::Haptic(0,.35f,.04f);
        LOG("gps-use-119: left grip released -> native vehicle exit (seat %d)",g_vehMode);
    }
    const bool nitroDriver=g_vehMode==1 && !g_mounted && !g_mapOpen && !MapControls() && !PhoneOut()
        && !g_menuMode && !g_menuMap && !g_loadingMap && !g_cinematicMap && !arms::LoadingTransition()
        && !L.btn1 && !L.btn2 && !L.menu && !vehicleExit.use && !drivingButtons.changeSeat
        && !g_driverGunHeld && !freecam::BlocksGameplay()
        && L.active && R.active && xr::InputCurrent(stamp,0) && xr::InputCurrent(stamp,1);
    const auto nitro=vehicle_speed::NitroInput(nitroDriver,drivingButtons.handbrake || L.trigger>=.12f,L.stick.y);
    const bool fanStarted=arms::FanNitroInput(nitroDriver && seat.boat && !drivingButtons.handbrake
        && L.trigger<.12f ? seat.vehicle : 0,L.stick.y);
    if(nitro.started || fanStarted) {
        xr::Haptic(0,.65f,.14f);
        PlayNitroCue();
    }
    WORD b = 0;
    const bool poseFire = g_vehMode != 0 || g_mounted || g_menuMap || (R.gripValid && R.aimValid);
    g_rtValue = reserveIed ? float(iedUse) : poseFire ? R.trigger : 0;
    if (g_vehMode == 1 && !g_menuMode) {   // driver seat (VEHICLE_CONTROLS): the game's pad driving map, Config\InputActionMap.xml
        // Native driving actions: RT gas, LT brake/reverse, pad B handbrake,
        // pad A change seat, pad Y exit, pad LB heal, pad RB headlights.
        const float rsx = radio::StickClaimed() ? 0.f : R.stick.x;   // a radio hold never nudges the steering
        float sx = !g_driverGunHeld && fabsf(rsx) >= fabsf(L.stick.x) ? rsx : L.stick.x;
        if(steering.engaged && fabsf(sx)<.2f) { sx=steering.axis;g_motionAxes=1; } // deliberate stick input overrides motion
        g_armSprint.Reset();g_swingSprintOn=false;g_history.sprintReleaseUntil=0;
        PublishSprintRequest({},false);
        g.sThumbLX = Axis(sx); g.sThumbLY = Axis(L.stick.y);
        NativeSteeringOwner owner;
        if(g_steeringResponseEnabled && g_motionAxes==1 && !boat) {
            owner=gunOwner.vehicle && gunOwner.vehicle==driver.vehicle ? gunOwner : ResolveSteeringOwner(pawn,driver);TraceWheelOwner(owner);
        }
        PublishWheelHands(stamp,steering.engaged?uint8_t((steering.held[0]?1u:0u)|(steering.held[1]?2u:0u)):0,
            steering.degrees,g.sThumbLX/32767.f,g_motionAxes==1,owner,
            tiller.engaged?boat:steering.rimGrip?land:0,steering);
        // A gesture at idle may precede any vehicle step. Wake the vehicle
        // gently until the physics hook confirms or rejects the request.
        const float pedal=driverGun.overridePedal ? driverGun.pedal : fminf(1.f,R.trigger);
        g.bRightTrigger = (BYTE)lroundf((nitro.wake ? fmaxf(pedal,.18f) : pedal)*255.f);
        g.bLeftTrigger = chargingTrigger ? 0 : (BYTE)lroundf(fminf(1.0f, L.trigger) * 255.0f);
        // Only a seat-change request cancels the wheel; either handbrake
        // layout retains the grip. Other driving actions are unchanged.
        if (drivingButtons.handbrake) b |= XINPUT_GAMEPAD_B;
        if (drivingButtons.changeSeat) b |= XINPUT_GAMEPAD_A;
        if (L.btn1 || vehicleExit.use) b |= XINPUT_GAMEPAD_Y;       // exit / bail out
        if (R.stickClick) b |= XINPUT_GAMEPAD_LEFT_SHOULDER;       // heal
        if (L.btn2) b |= XINPUT_GAMEPAD_BACK;                      // map
        { auto& prev = g_history.driverMap; if (L.btn2 && !prev) g_mapOpen = !g_mapOpen; prev = L.btn2; }
        if (L.menu) b |= XINPUT_GAMEPAD_START;
        const bool driverB = R.active && R.btn2;
        if(!driverB) g_driverReloadConsumed=false;
        if(driverB && g_driverGunHeld) g_driverReloadConsumed=true;
        if (driverB && !g_history.driverB) g_history.driverMapZoom = MapControls() && !L.btn2;
        if (driverB && g_history.driverMapZoom && MapControls() && !L.btn2) b |= XINPUT_GAMEPAD_X;
        if (driverB && !g_history.driverMapZoom && !MapControls() && !g_driverGunHeld && !g_driverReloadConsumed) b |= XINPUT_GAMEPAD_RIGHT_SHOULDER;
        g_history.driverB = driverB;
        g_sightOn = false; g_zoneNow = false; g_rGripDown = R.squeeze > 0.6f; g_lGripDown = L.squeeze > 0.5f;
        for (auto& p : g_pulse) if (p.until > now) b |= p.btn;
        g.wButtons = b;
        const unsigned blocked=(!wheel.allowed?1u:0u) | (!headValid || !wheel.tracked[0] || !wheel.tracked[1]?2u:0u)
            | (!steering.engaged?4u:0u);
        TraceMotionInput(true,now,h,blocked,steering.engaged,steering.axis,g.sThumbLX/32767.f,zeroHost);
        return;
    }
    g_history.driverB = false;
    PublishWheelHands({},0);
    // left hand
    {   // Keep recovered movement private to on-foot translation. Menus,
        // sprint, clicks, driving and mapped actions see the normal gated stick.
        // The XR producer already requires this physical stick and hand
        // tracked. Checking the pose rearm gate here would also require
        // releasing the grip, or the opposite controller in left-handed mode.
        const bool resumeAxis=(L.walkOnly.x!=0 || L.walkOnly.y!=0) && walkContextValid
            && gameplayBindings && LocomotionControls() && !g_notebookRearm[0].stick.waiting
            && !g_freecamHandRearm && (context==Walk::Outside || context==Walk::Inside)
            && xr::InputCurrent(stamp);
        const auto axis=resumeAxis ? L.walkOnly : L.stick;
        const float sx=axis.x, sy=axis.y;
        g_lastHeadMove=g_c.moveDir==1 && LocomotionControls() && !g_menuMap && !g_loadingMap && !g_vehMode && !g_mounted;
        g.sThumbLX = Axis(sx); g.sThumbLY = Axis(sy); g_moveMag = sqrtf(sx * sx + sy * sy); }
    const bool buttonSprint=!fc2vr::prone::Active() && (gameplayBindings?mapped(bindings::Action::Sprint):L.stickClick);
    if(buttonSprint) b|=XINPUT_GAMEPAD_LEFT_THUMB;
    auto swap=ReadWeaponSwap();
    if(!swapContext || swap.generation!=stamp.generation || swap.hand!=stamp.handGeneration[1]
        || !xr::InputCurrent(stamp,1)) swap={};
    const bool exchange=g_swapHold.Use(swapButton,swap,now,uint64_t(g_c.holdMs));
    const bool use=useButton && !g_menuMode && !entryWasPending;
    const bool pointedUse=g_pointUse.Update(use,use && !g_history.usePrev,
        swapContext && !swapButton && !g_menuMode && !entryWasPending && !grab.target
        && !g_vehMode && !g_mounted && R.poseAuthority && xr::InputCurrent(stamp,1),swap,now);
    g_pointUseTarget.store(g_pointUse.wanted.target,std::memory_order_relaxed);
    if(use && !g_pointUse.claimed) b|=XINPUT_GAMEPAD_Y;
    if (use && !g_history.usePrev && !g_menuMode) {
        if(g_usePressLogs++<80) LOG("interaction: use binding -> %s (map %08x)",g_pointUse.claimed?"pointed pickup":"native pad Y",g_actionMapId);
    }
    g_history.usePrev=use;
    { auto& held = g_history.gadgetHeld; auto& delayed = g_history.gadgetDelayed; auto& at = g_history.gadgetAt;   // map / gadget
      if (mapButton && !held) { delayed = g_handsAway; if (delayed) { InterlockedExchange(&g_mapLiftReq, 1); at = now + 150; LOG("controls: map button with the weapon away - lifting the holster lock first"); } }
      held = mapButton;
      if (!mapButton) delayed = false;
      if (mapButton && !delayed) b |= XINPUT_GAMEPAD_BACK;
      if (at && now >= at) { PulseBtn(XINPUT_GAMEPAD_BACK, now, 150); at = 0; } }
    // the map / GPS is out while the game's map controls are up ("mapcompass"). The same button answers the phone,
    // so counting presses would leave the hands in map mode after a call (the rifle turned by the map angles).
    // The button press still counts until the game's controls catch up (~0.5 s), and as a fallback.
    // Only use action-map timing for a phone when the native gadget is unavailable.
    { auto& prev = g_history.mapPrev; auto& pressT = g_history.mapPress; auto& lastMc = g_history.lastMap;
      if (mapButton && !prev && g_mono) { g_mono = false; LOG("controls: monocular away (map button)"); }
      if (mapButton && !prev) { g_mapOpen = !g_mapOpen; pressT = now; if(nativePhone<0) g_phoneOut=false; LOG("controls: map button (%s)", g_mapOpen ? "out" : "away"); }
      prev = mapButton;
      if (nativePhone<0 && pressT && lastMc == 1 && g_mapCompass == 0 && !g_mapReal && g_normalMap && now - pressT > 600) { g_inferredPhoneSince=now; g_phoneOut=true; LOG("controls: the game closed its map controls by itself - phone out"); }
      // v219: the map's controls also come up for a phone call (answered with the same button). A map opened with the
      // button shows them within ~0.2 s; a call takes ~2 s (the phone animation). Only the real map offers the monocular.
      if (lastMc != 1 && g_mapCompass == 1) { g_mapReal = pressT ? now - pressT < 1000 : g_mapOpen && !g_phoneOut; LOG("controls: map controls up %llu ms after the button - %s", now - pressT, g_mapReal ? "the map" : "a phone call (no monocular)"); }
      if (g_mapCompass != 1) g_mapReal = false;
      lastMc = g_mapCompass;
      if (nativePhone<0 && g_phoneOut && ((!g_rightFree && now-g_inferredPhoneSince>2500) || now-g_inferredPhoneSince>180000 || g_vehMode!=0)) g_phoneOut=false;
      if (nativePhone==1) { g_mapOpen=false; g_mapReal=false; }
      else if (g_mapCompass >= 0 && now - pressT > 1500) {
          bool m = g_mapCompass == 1;
          if (m != g_mapOpen) { g_mapOpen = m; LOG("controls: map %s (game controls)", m ? "out" : "away"); }
      } }
    if (L.menu) b |= XINPUT_GAMEPAD_START;                 // pause menu
    if(g_buddyMap && R.active && R.btn1) b|=XINPUT_GAMEPAD_DPAD_LEFT;
    // left grip: use / pick up / enter-exit vehicle, unless it is gripping the weapon (two-handed)
    {
        bool lg = L.squeeze > (g_lGripDown ? 0.35f : 0.6f);
        if (lg && !g_lGripDown) g_lGripNoUse = false;
        g_lGripDown = lg;
        if (lg && g_leftClaimed) g_lGripNoUse = true;          // no 'use' for the rest of this press
    }
    // right hand
    // right stick: left/right turns; pulled down = crouch (pad B; looking up/down is done with the head)
    bool down = !mortarAiming && (gameplayBindings ? mapped(bindings::Action::Crouch) :
        !g_mounted && R.stick.y < (g_crouchDown ? -0.45f : -0.7f) && fabsf(R.stick.x) < fabsf(R.stick.y));
    static fc2vr::prone::Cycle stanceCycle;
    const bool wasProne=fc2vr::prone::Active();
    const bool nativeDown=stanceCycle.Route(down,down && !g_crouchDown,
        gameplayBindings && !WalkingBriefing() && !arms::Swimming());
    if(wasProne!=fc2vr::prone::Active())
        LOG("comfort: %s",wasProne ? "prone to crouch" : "crouch to prone");
    g_crouchDown = down;
    const bool verticalAction=gameplayBindings &&
        ((bindings::Assigned(g_c.bindings,bindings::Input::RightStickUp) && bindings::Down(g_bindingDown,bindings::Input::RightStickUp)) ||
         (bindings::Assigned(g_c.bindings,bindings::Input::RightStickDown) && bindings::Down(g_bindingDown,bindings::Input::RightStickDown)));
    const bool turnBlocked=down || verticalAction || mortarAiming;
    // turning: any clear left/right push turns at full speed, even on a diagonal (a diagonal only gives ~70% of x)
    {
        auto& turnDir = g_history.turnDir;
        float x = R.stick.x;
        if (turnDir == 0) { if (x > 0.35f) turnDir = 1; else if (x < -0.35f) turnDir = -1; }
        else if (turnDir * x < 0.25f) turnDir = 0;
        g.sThumbRX = turnBlocked ? 0 : g_c.turnFull ? (SHORT)(turnDir * 32767) : Axis(x);
        {   // v224 turn speed
            float k = g_turnSpeed, mag = k >= 1.0f ? 1.0f : 0.42f + 0.58f * k;
            if (k != 1.0f && g.sThumbRX != 0) g.sThumbRX = (SHORT)lroundf((float)g.sThumbRX * mag);
            float push = g_c.turnFull ? (float)turnDir : (fabsf(x) > 0.25f ? x : 0.0f);
            g_turnExtra = (k > 1.0f && !turnBlocked && g_c.snapTurn < 0.5f && g_vehMode == 0 && !g_mounted) ? push * (k - 1.0f) : 0.0f;
        }
        bool watch = GetTickCount() - g_watchTick < 250;   // the watch is up (safehouse sleep): the stick sets the time instead
        if (watch) g.sThumbRX = 0;
        if (g_c.snapTurn > 0.5f && g_vehMode == 0) {   // snap turning: one push = one turn of SnapTurn degrees (done by the mod, see arms)
            auto& snapDir = g_history.snapDir;
            if (snapDir == 0) { if (x > 0.6f) snapDir = 1; else if (x < -0.6f) snapDir = -1; if (snapDir && !turnBlocked && !watch) InterlockedExchangeAdd(&g_snapReq, snapDir); }
            else if (snapDir * x < 0.3f) snapDir = 0;
            float sb = g_snapStick;   // a turn the game has to do itself (fallback): the mod steers the stick
            g.sThumbRX = sb != 0.0f ? Axis(sb) : 0;
        }
    }
    g.sThumbRY = g_c.stickPitch && !turnBlocked ? Axis(R.stick.y) : 0;
    // v221 mounted guns (turrets): either stick aims - left/right turns the gun, up/down raises and lowers it (the
    // game's pad aiming, right stick); the left stick doesn't walk there
    if (g_mounted) {
        float ax = fabsf(R.stick.x) >= fabsf(L.stick.x) ? R.stick.x : L.stick.x;
        float ay = fabsf(R.stick.y) >= fabsf(L.stick.y) ? R.stick.y : L.stick.y;
        g.sThumbRX = Axis(ax); g.sThumbRY = Axis(g_c.turretInvertY ? -ay : ay);
        g.sThumbLX = g.sThumbLY = 0;
        AcquireSRWLockShared(&g_mountedCameraLock);
        const auto cameraTick=g_mcTick;
        const float cameraYaw=g_mcYaw,cameraPitch=g_mcPitch;
        ReleaseSRWLockShared(&g_mountedCameraLock);
        const auto cameraAge=GetTickCount()-cameraTick;
        const bool camOk=cameraTick && cameraAge<100 && poseClock;
        unsigned mask=0;
        for(unsigned side=0;side<2;++side) {
            const auto& hand=side?R:L;
            const bool valid=hand.poseAuthority && hand.gripValid && hand.aimValid && xr::InputCurrent(stamp,int(side));
            const float acquire=(g_turretAim.mask&(1u<<side))?.4f:.6f;
            const float squeeze=g_turretGrab.MountedGrip()?turretSqueeze[side]:hand.squeeze;
            if(fc2vr::turret::KeepGrip(g_c.turretMotion!=0,valid,squeeze) && squeeze>=acquire)
                mask|=1u<<side;
        }
        auto ang = [](const xr::HandState& h, float& yaw, float& pitch) {
            const XrQuaternionf q = h.aim.orientation;   // forward = q * (0, 0, -1) in the room (Y up)
            const float fx = -(2 * (q.x * q.z + q.w * q.y)), fy = -(2 * (q.y * q.z - q.w * q.x)), fz = -(1 - 2 * (q.x * q.x + q.y * q.y));
            yaw = atan2f(fx, -fz); pitch = asinf(fmaxf(-1.0f, fminf(1.0f, fy)));
        };
        using fc2vr::turret::Wrap;
        if (mask && camOk) {
            float cy,cp;ang(mask&2?R:L,cy,cp);
            const auto& palm=(mask&2?R:L).grip.position;
            V center{palm.x,palm.y,palm.z};
            if(mask==3) {
                center={(L.grip.position.x+R.grip.position.x)*.5f,
                    (L.grip.position.y+R.grip.position.y)*.5f,(L.grip.position.z+R.grip.position.z)*.5f};
                float ly,lp;ang(L,ly,lp);cy+=Wrap(ly-cy)*.5f;cp=(cp+lp)*.5f;
            }
            const auto support=arms::MountedSupport();
            const bool resumed=g_turretAim.rebase || fc2vr::turret::AimSampleInterrupted(g_turretAim.lastSample,sampleSeconds);
            if(mask!=g_turretAim.mask || support.rail!=g_turretAim.rail || support.generation!=g_turretAim.mountGeneration
                || support.rigRoot!=g_turretAim.rigRoot || resumed) {
                g_turretAim.rail=support.rail;
                g_turretAim.mountGeneration=support.generation;
                g_turretAim.rigRoot=support.rigRoot;
                g_turretAim.rebase=false;
                g_turretAim.c0y=cy;g_turretAim.c0p=cp;
                g_turretAim.g0y=cameraYaw;g_turretAim.g0p=cameraPitch;
                g_turretAim.center=center;
                g_turretAim.yaw.Reset();g_turretAim.pitch.Reset();
                const auto& rightGrip=h[xr::PhysicalSide(1)].grip.position;
                const auto& leftGrip=h[xr::PhysicalSide(0)].grip.position;
                const float spanX=rightGrip.x-leftGrip.x,spanZ=rightGrip.z-leftGrip.z;
                const float span=mask==3?std::hypot(spanX,spanZ):0;
                const float horizontal=std::hypot(forward.x,forward.z);
                g_turretAim.right=span>.12f?V{spanX/span,0,spanZ/span}
                    :horizontal>.1f?V{-forward.z/horizontal,0,forward.x/horizontal}:V{1,0,0};
                g_turretAim.forward={g_turretAim.right.z,0,-g_turretAim.right.x};
                LOG("turret: motion aim grips=%u%s",mask,resumed?" (rebased after input interruption)":"");
            }
            g_turretAim.lastSample=sampleSeconds;
            const auto origin=g_turretAim.center, right=g_turretAim.right;
            const float lateral=(center.x-origin.x)*right.x+(center.z-origin.z)*right.z;
            const auto mountForward=g_turretAim.forward;
            const float forwardTravel=(center.x-origin.x)*mountForward.x+(center.z-origin.z)*mountForward.z;
            const float yawMotion=fc2vr::turret::HandleYaw(cy-g_turretAim.c0y,lateral,forwardTravel,mask==3,support.rail);
            const bool rover=support.RoverRail(),invertPitch=g_c.turretMotionInvY!=0;
            const float lift=center.y-origin.y,wristPitch=cp-g_turretAim.c0p;
            const float pitchMotion=rover?fc2vr::turret::RoverHandlePitch(wristPitch,lift,mask==3,invertPitch)
                :fc2vr::turret::HandlePitch(wristPitch,lift,mask==3,support.rail,invertPitch);
            const float stickPitch=g_c.turretInvertY?-ay:ay;
            g.sThumbRX=Axis(g_turretAim.yaw.Axis(ax,yawMotion,cameraYaw,sampleSeconds,g_turretAim.g0y));
            g.sThumbRY=Axis(g_turretAim.pitch.Axis(stickPitch,pitchMotion,cameraPitch,sampleSeconds,g_turretAim.g0p,rover));
            const float wp=g_turretAim.g0p+pitchMotion;
            const float ey=Wrap(g_turretAim.g0y-yawMotion-cameraYaw)*57.2958f, ep=(wp-cameraPitch)*57.2958f;
            auto& reports=g_turretAim.reports;
            auto& lastLog=g_turretAim.log;
            if (reports<120 && GetTickCount() - lastLog > 1000) {
                ++reports;lastLog=GetTickCount();
                LOG("turret: grips=%u errorYaw=%.2f errorPitch=%.2f axis=%.3f,%.3f cameraAge=%lu ms",
                    mask,ey,ep,g.sThumbRX/32767.f,g.sThumbRY/32767.f,(unsigned long)cameraAge);
            }
        } else if(mask) {
            g_turretAim.rebase=true;
            g.sThumbRX=Axis(g_turretAim.yaw.WithoutCamera(ax));
            g.sThumbRY=Axis(g_turretAim.pitch.WithoutCamera(g_c.turretInvertY?-ay:ay));
        }
        if(camOk || !mask) g_turretAim.mask=mask;
        if(!mask) {g_turretAim.lastSample=0;g_turretAim.rebase=false;}
        g_turretGrip=mask!=0 || (grab.valid && g_turretGrab.MountedGrip() && (grab.left>=.4f || grab.right>=.4f));
    }
    if(WalkingBriefing() && gameplayBindings) {
        // Only these native walking maps omit crouch. Queue one fresh press
        // for the game's local movement controller; it decides the new stance.
        if(!down) g_briefingCrouchArmed=true;
        else if(g_briefingCrouchArmed) {g_briefingCrouchArmed=false;g_briefingCrouchAt=now;}
    } else if(nativeDown) b|=XINPUT_GAMEPAD_B;
    if (gameplayBindings) {
        if(mapped(bindings::Action::Jump)) b|=XINPUT_GAMEPAD_A;
        const bool throwBusy=PhysicalThrowHand()>=0 || now<g_physicalUntil.load();
        if(throwBusy)g_healButton.Reset();
        const auto heal=g_healButton.Update(now,!throwBusy && mapped(bindings::Action::Heal),uint64_t(g_c.holdMs));
        if(heal.tap) PulseBtn(XINPUT_GAMEPAD_LEFT_SHOULDER,now);
        if(heal.hold || (shortcutContext && justPressed(bindings::Action::Throwable))) PulseBtn(XINPUT_GAMEPAD_RIGHT_THUMB,now);
    } else {
        // Vehicle and native item contexts keep their established controls.
        if(R.btn1 && !g_buddyMap) b|=XINPUT_GAMEPAD_A;
        if(R.stickClick) b|=XINPUT_GAMEPAD_LEFT_SHOULDER;
    }
    g.bRightTrigger = poseFire ? (BYTE)lroundf(fminf(1.0f, R.trigger) * 255.0f) : 0;   // pose-guided fire needs tracked input; native vehicle/turret controls do not
    if(poseFire && !arms::WeaponShotPresentationReady()) g.bRightTrigger=0;
    if (!g_c.macheteTrigger && MacheteEquipped()) g.bRightTrigger = 0;   // machete: hits come from swinging it; the game's attack animation sways the camera
    // right grip: holster grab (weapon select) in a body zone, iron sight / reverse elsewhere
    // no holster grabs in a vehicle seat, nor in menus / loading screens (v234 test 36: a chest grab in the pause menu left
    // the mod thinking the machete was out - the gun in the hand then got the machete's hand angles, twisted)
    const bool inMenu = g_menuMap || g_loadingMap;
    const bool passiveRide = PassiveRide();
    const bool holsterContext=!arms::ClimbingActive() && !repairing && !g_menuMode && !inMenu && !g_cinematicMap && g_vehMode==0 && !passiveRide
        && (g_normalMap || (WalkingBriefing() && !g_mapOpen && !g_phoneOut) || (MapControls() && g_mapReal && !g_phoneOut));
    Zone z = holsterCurrent && holsterContext ? RightHandZone(R, head) : Z_NONE;
    g_zoneNow = z != Z_NONE;
    bool grip = R.squeeze > (g_rGripDown ? 0.35f : 0.6f);
    const bool fresh=grip && !g_rGripDown && g_holsterArmed && holsterCurrent && !PhysicalThrowClaimed(1);
    if(z!=g_hoverZone && holsterCurrent && holsterContext && !grip && !returned) {
        if(z!=Z_NONE) HolsterCue(1,.22f,.025f);else if(g_hoverZone!=Z_NONE) HolsterCue(1,.12f,.018f);
    }
    g_hoverZone=z;
    // The monocular belongs to the map strategy. Hold mode returns it to the
    // map/GPS on release; sticky mode retains the established toggle.
    bool monoToggle = fresh && z==Z_NONE && g_c.monocular && holsterContext
        && (g_mono || (g_mapCompass==1 && g_mapReal && !g_phoneOut));
    if(g_c.weaponGrip && g_mono && !grip && holsterCurrent) {
        g_mono=false;g_monoFace=false;HolsterCue(1,.45f,.055f);
    }
    if (monoToggle) {
        g_mono = !g_mono; g_monoFace = false; g_rGripAim = false; HolsterCue(1,.6f,.06f);
        LOG("controls: monocular %s (right grip)", g_mono ? "out" : "away - map and GPS back");
    } else if (fresh) {
        if (z != Z_NONE && (!g_c.weaponGrip || holdContext)) {
            g_mapOpen=false;g_mono=false;
            int slot=holsters::Slot(z);
            if(z==Z_SHOULDER && !g_c.holsterLayout) {slot=g_shoulderNext?2:0;g_shoulderNext^=1;}
            SelectWeapon(slot,now);g_rGripAim=false;HolsterCue(1,.6f,.06f);
            LOG("controls: holster draw requested at %s, native slot %d",ZoneName(z),slot);
        } else g_rGripAim = !passiveRide;
    }
    g_rGripDown = grip; if (!grip || passiveRide) g_rGripAim = false;
    if (g_vehMode == 2 && grip && !(g_mounted && g_c.turretMotion)) { b |= XINPUT_GAMEPAD_A; g_rGripAim = false; }   // passenger seat: right grip changes seat (v234 test 89: not on a mounted gun with motion aim - the grip aims it there; A still changes seat)
    // iron sight / scope: hold the weapon up to your face (CrysisVR: on within 0.25 m of the head, off beyond 0.35 m)
    if (!reserveIed && !g_mortarMap && !MapControls() && !g_mapOpen && !g_mono
        && headValid && R.gripValid && !g_rightFree && !passiveRide && !AmmoPouchAdjusting()) {
        float dx = R.grip.position.x - head.position.x, dy = R.grip.position.y - head.position.y, dz = R.grip.position.z - head.position.z;
        float d = sqrtf(dx * dx + dy * dy + dz * dz);
        bool was = g_sightOn;
        g_sightOn = !g_mounted && d < (was ? g_c.sightOff : g_c.sightOn);
        if(g_sightOn) {
            const auto weapon=arms::CurrentWeapon();
            const bool scoped=arms::ScopedWeaponPose(weapon);
            const bool supporting=scoped ? g_supportedWeapon==weapon && L.squeeze>.35f : g_leftClaimed;
            // Every tracked gun needs a resting hand anchor before native ADS
            // can reparent it to Camera. The foregrip table only describes
            // support-hand placement; it omits the crossbow and ordinary guns.
            g_sightOn=(supporting || !g_c.sightNeedsGrip)
                && (!scoped || arms::ScopedAttachmentReady(weapon));
        }
        if (g_sightOn != was) { xr::Haptic(1, 0.3f, 0.03f); LOG("controls: sights %s (hand %.2f m from head)", g_sightOn ? "up" : "down", d); }
    } else g_sightOn = false;
    // Retail LT reparents the weapon to the camera and zooms world detail.
    // Physical optics already magnify the image inside the lens.
    if (g_sightOn && g_sightsAllowed && !arms::PhysicalScopeOwnsZoom(arms::CurrentWeapon())) g.bLeftTrigger = 255;
    // The stock map binds LT press/release to its plant/unplant signals.
    if(g_mortarMap && gameplayBindings && !g_rightFree) {
        if(physicalMortar)g.bLeftTrigger=mortarAiming?255:0;
        else if(L.active && xr::InputCurrent(stamp,0) && !AmmoPouchAdjusting() && !PhysicalThrowClaimed(0))
            g.bLeftTrigger=L.trigger>.6f?255:0;
    }
    if(physicalMortar) {
        if(mortarAiming) {
            // Preserve both axes of the stock look input for the planted mortar.
            g.sThumbLX=g.sThumbLY=0;g_moveMag=0;
            const bool tracked=R.active && xr::InputCurrent(stamp,1) && arms::MortarPlantReady();
            if(tracked && arms::MortarDropPress(stamp)) g.bRightTrigger=255;
            g.sThumbRX=tracked?Axis(R.stick.x):0;
            g.sThumbRY=tracked?Axis(R.stick.y):0;
        }
        else g.bRightTrigger=0;
    }
    if (g_mono) {
        if (!holsterCurrent) g_monoFace = false;
        else {
            float dx = R.grip.position.x - head.position.x, dy = R.grip.position.y - head.position.y, dz = R.grip.position.z - head.position.z;
            float d = sqrtf(dx * dx + dy * dy + dz * dz); bool was = g_monoFace;
            g_monoFace = d < (g_monoFace ? g_c.sightOff : g_c.sightOn);
            if (g_monoFace != was) { xr::Haptic(1, 0.3f, 0.03f); LOG("controls: monocular %s (hand %.2f m from head)", g_monoFace ? "at the eye" : "lowered", d); }
        }
        g.bLeftTrigger = 255;                                    // the game keeps the monocular raised
        // Before native equip, RT in mapcompass still toggles map icons.
        if(!g_monoFace || !arms::MonoEquipped()) g.bRightTrigger=0;
        // the game left the map / monocular (a cut scene, a vehicle, the map closed by the game): monocular off
        auto& notMapSince = g_history.notMapSince;
        if (g_mapCompass == 1) notMapSince = 0; else if (!notMapSince) notMapSince = now;
        if (notMapSince && now - notMapSince > 4000 && (g_itemMap || g_vehMode != 0)) { g_mono = false; g_monoFace = false; notMapSince = 0; LOG("controls: monocular off (the game left the map controls)"); }
        // v217: any other controls taking over (a game message box after tagging, a cut scene): monocular off at once so the
        // message shows (the UI is hidden while the monocular is lowered) and its buttons work - the aim button is let go
        else if (notMapSince && now - notMapSince > 300 && g_mapCompass == 0) { g_mono = false; g_monoFace = false; notMapSince = 0; LOG("controls: monocular off (the game switched to other controls)"); }
    } else g_monoFace = false;
    const bool arcThrowEnabled=!physicalThrowMode && g_c.throwArc;
    // throwing arc: hold a hand's grip, then pull its trigger (left hand: not while it holds the weapon); the mod draws
    // the arc and lands the throw where it ends; letting go of either throws (see arms)
    {
        auto& rPrev = g_history.rThrow; auto& lPrev = g_history.lThrow;
        bool rT = R.trigger > 0.6f, lT = L.trigger > 0.6f && !chargingTrigger;
        bool allowed = !repairing && !g_mortarMap && arcThrowEnabled && g_vehMode == 0 && !passiveRide && g_normalMap && !g_mapOpen && PhysicalThrowHand()<0 && now>=g_physicalUntil.load();
        bool lostPose = g_aimHand >= 0 && !(h[g_aimHand].gripValid && h[g_aimHand].aimValid);
        if (!allowed || lostPose) { g_aimHand = -1; InterlockedExchange(&g_throwRelease,0); }
        else if (g_aimHand < 0) {
            // only a free hand aims a throw: the right one with no weapon in it, the left one when it isn't on the weapon
            if (g_c.throwArcRight && !PhysicalThrowClaimed(1) && g_rightFree && rT && !rPrev && g_rGripAim && R.gripValid && R.aimValid) g_aimHand = 1;
            else if (!PhysicalThrowClaimed(0) && lT && !lPrev && g_lGripDown && !g_leftClaimed && L.gripValid && L.aimValid
                && (!gameplayBindings || g_c.bindings[bindings::Action::Grenade]==bindings::Input::LeftTrigger)) g_aimHand = 0;
            if (g_aimHand >= 0) { xr::Haptic(g_aimHand, 0.35f, 0.05f); LOG("controls: %s grip + trigger - aiming a throw", g_aimHand ? "right" : "left"); }
        } else {
            const xr::HandState& H = g_aimHand ? R : L;
            if (!(H.trigger > 0.35f && H.squeeze > 0.35f)) { InterlockedExchange(&g_throwRelease, 1); g_aimHand = -1; }
        }
        rPrev = rT; lPrev = lT;
        if (arcThrowEnabled && g_c.throwArcRight && ((g_rGripAim && g_rightFree) || g_aimHand == 1) && g_vehMode == 0) g.bRightTrigger = 0;   // right grip held: the trigger aims a throw, it doesn't fire
        if (InterlockedExchange(&g_throwFire, 0)) PulseBtn(XINPUT_GAMEPAD_RIGHT_SHOULDER, now, 120);
    }
    // The physical throwing/flashlight gestures may claim the grenade trigger.
    // They never reinterpret a separately mapped reload/unjam button.
    bool lt = !chargingTrigger && L.trigger > (g_lTrigDown ? 0.35f : 0.6f) && g_aimHand != 0 && !(arcThrowEnabled && g_lGripDown && !g_leftClaimed);
    // v220 flashlight: the left hand raised to the left temple + the left trigger switches it (no reload / throw then)
    auto& g_lTrigFlash = g_history.trigFlash;
    if (lt && !g_lTrigDown && g_c.flashlight && headValid && L.gripValid
        && (!gameplayBindings || g_c.bindings[bindings::Action::Grenade]==bindings::Input::LeftTrigger)) {
        const XrQuaternionf& q = head.orientation;   // the head's right axis (+X rotated)
        float rx = 1 - 2 * (q.y * q.y + q.z * q.z), ry = 2 * (q.x * q.y + q.w * q.z), rz = 2 * (q.x * q.z - q.w * q.y);
        const float temple=xr::LeftHanded()?.08f:-.08f;
        float tx=head.position.x+rx*temple, ty=head.position.y+ry*temple, tz=head.position.z+rz*temple;
        float dx = L.grip.position.x - tx, dy = L.grip.position.y - ty, dz = L.grip.position.z - tz;
        float d = sqrtf(dx * dx + dy * dy + dz * dz);
        if (d < g_c.flashRadius) { g_flash = !g_flash; g_lTrigFlash = true; xr::Haptic(0, 0.5f, 0.06f); LOG("controls: flashlight %s (left hand %.2f m from the temple)", g_flash ? "on" : "off", d); }
    }
    if (!lt) g_lTrigFlash = false;
    if (gameplayBindings) {
        const bool reload=mapped(bindings::Action::Reload);
        // Dunia binds both keyboard R and pad X to flipside in the map.
        // Claim the entire press so closing the map cannot carry X into reload.
        const bool mapOwnsReload = MapControls() || g_mapOpen;
        const bool canZoom = MapControls() && g_mapReal && !g_phoneOut && !g_mono && !mapButton;
        g_history.mapZoomHeld = reload && canZoom && (g_history.mapZoomHeld || !g_reloadDown);
        g_history.mapReloadClaimed = reload && (mapOwnsReload || g_history.mapReloadClaimed);
        if(g_history.mapZoomHeld) b|=XINPUT_GAMEPAD_X;
        const bool weaponReload = reload && !g_history.mapReloadClaimed && (!arms::UnlimitedLoadedAmmo() || arms::PhysicalUnjamInput());
        const bool reloadPress=weaponReload && !g_reloadDown;
        const bool mortarCycle=(mortarMapPress || (mortarAiming && reloadPress)) && arms::QueueMortarAmmoCycle();
        // A deliberate stick binding owns its direction only when it selects a held round.
        // Before pickup that direction remains native pitch for the entire press.
        g_history.mortarPitchClaim=bindings::MortarPitchClaim(g_history.mortarPitchClaim,g_bindingDown,
            mortarCycle && mortarMapPress?g_c.bindings[bindings::Action::Map]:bindings::Input::Off,
            mortarCycle && reloadPress?g_c.bindings[bindings::Action::Reload]:bindings::Input::Off);
        if(mortarAiming && g_history.mortarPitchClaim)g.sThumbRY=0;
        if(reloadPress) {
            g_mortarReloadClaimed=mortarCycle || (mortarAiming && bindings::PitchDirection(g_c.bindings[bindings::Action::Reload]));
            if(!g_mortarReloadClaimed) {
                InterlockedExchange(&g_reloadPress,1);
                if(WeaponGripAllowsAttack() && !g_handsAway)arms::RequestSpecialNativeReload();
            }
        }
        g_reloadDown=reload;
        if(!reload)g_mortarReloadClaimed=false;
        if(weaponReload && !g_mortarReloadClaimed && (g_mortarMap || (!arms::ManualPistolReloadInput() && !arms::ManualShotgunReloadInput()
            && !arms::ManualLauncherReloadInput())) && !arms::PhysicalUnjamInput())b|=XINPUT_GAMEPAD_X;
        const bool gestureTrigger=g_c.bindings[bindings::Action::Grenade]==bindings::Input::LeftTrigger;
        // In physical holster mode only FireThrow's validated release may ask
        // native code to launch. The old mapped trigger bypasses chest reach
        // and steals support-hand pouch chords, including while holding ammo.
        if(!g_mortarMap && !physicalThrowMode && PhysicalThrowHand()<0 && now>=g_physicalUntil.load() && !g_physicalClaim.load() && mapped(bindings::Action::Grenade) && (!gestureTrigger || (lt && !g_lTrigFlash)))
            b|=XINPUT_GAMEPAD_RIGHT_SHOULDER;
    } else {
        g_reloadDown=false;
        g_mortarReloadClaimed=false;
        g_history.mortarPitchClaim=0;
        g_history.mapZoomHeld=g_history.mapReloadClaimed=false;
        if (lt && !g_lTrigDown && !g_lTrigFlash) { g_lTrigGrenade = g_rGripAim; if (!g_lTrigGrenade) InterlockedExchange(&g_reloadPress, 1); }
        if (lt && !g_lTrigFlash) {
            if(g_lTrigGrenade){if(!physicalThrowMode)b|=XINPUT_GAMEPAD_RIGHT_SHOULDER;}
            else if(!arms::UnlimitedLoadedAmmo()&&!arms::ManualPistolReloadInput()&&!arms::ManualShotgunReloadInput()&&!arms::ManualLauncherReloadInput()&&!arms::PhysicalUnjamInput())b|=XINPUT_GAMEPAD_X;
        }
    }
    g_lTrigDown = lt;
    bool cycle=false;
    if(gameplayBindings) {
        // Measure the entire press even if the pickup is lost or native Use changes inventory.
        // A short release can cycle; reaching the shared hold threshold consumes the tap.
        if(utilityWasChord) g_cycleButton.Reset();
        else cycle=g_cycleButton.Update(now,mapped(bindings::Action::WeaponCycle),uint64_t(g_c.holdMs)).tap;
    } else {
        // Preserve non-gameplay vehicle/item bindings; no A/B grip chords.
        if (R.btn2 && !g_bDown) { g_bTime = now; g_bHoldFired = false; }
        if (R.btn2 && !g_bHoldFired && now-g_bTime>=ULONGLONG(g_c.holdMs) && !inMenu && !g_menuMode) {
            PulseBtn(XINPUT_GAMEPAD_RIGHT_THUMB,now);g_bHoldFired=true;
        }
        cycle=!R.btn2 && g_bDown && !g_bHoldFired && !inMenu && !g_menuMode;
        g_bDown=R.btn2;
    }
    // Hotkeys use the same native selection and hold-to-grab authority as
    // holster draws. Do not queue a second selection during a handoff.
    const int direct=shortcutContext && holsterContext && g_pendingSlot<0 && !utilityWasChord
        && !swapButton && !g_leftClaimed && !g_mono && !arms::MotionGestureBusy()
        ?bindings::DirectSlot(g_c.bindings,pressed):-1;
    if(direct>=0) SelectWeapon(direct,now);
    else if(cycle && PhysicalThrowHand()<0 && holsterContext
        && (!g_c.holsterLayout || (gameplayBindings && !g_c.weaponGrip && !g_handsAway && !g_rightFree && arms::EquippedWeapon().owner))
        && (!g_c.weaponGrip || (holdContext && g_weaponHold.armed && g_weaponHold.down))) {
        if(g_mono) { g_mono=false;LOG("controls: monocular away (weapon change)"); }
        g_mapOpen=false;SelectWeapon((g_cycle+1)&3,now);
    }
    if(!holsterContext) {ClearWeaponPulses();InterlockedExchange(&g_selectReq,0);}
    if(g_pendingSlot>=0) {
        if(!holsterContext || now>g_pendingSlotUntil) ClearWeaponPulses();
        else if(!g_handsAway) {
            const int slot=g_pendingSlot;g_pendingSlot=-1;
            if(!WalkingBriefing()) PulseBtn(kSlots[slot],now,120);
        }
    }
    if(reserveIed) {
        // common_ied binds pad LT to switch_ied_mode and RT to tryuseied.
        g.bLeftTrigger=iedSwitch?255:0;
        g.bRightTrigger=iedUse?255:0;
    }
    if(g_c.weaponGrip && g_normalMap && !g_vehMode && !passiveRide && (g_weaponHold.intent!=holsters::Intent::Held || g_pendingSlot>=0 || g_handsAway)) {
        g.bRightTrigger=0;g.bLeftTrigger=0;b&=~XINPUT_GAMEPAD_X;g_sightOn=false;
    }
    for (auto& p : g_pulse) if (p.until > now) b |= p.btn;
    if (repairing) {
        b&=~XINPUT_GAMEPAD_Y;
        g_usePulse=0;
    } else if (g_usePulse > now) b |= XINPUT_GAMEPAD_Y;    // a hand touched the interaction target
    if(PhysicalThrowClaimed(1))g.bRightTrigger=0;
    if (vehicleExit.use) b |= XINPUT_GAMEPAD_Y;           // passenger: fresh, unclaimed left grip release
    if (g_turretUsePulse > now) b |= XINPUT_GAMEPAD_Y;     // native mount/exit, never a direct state write
    if(g_pointUse.claimed || g_pointUse.wanted.target) {
        b&=~XINPUT_GAMEPAD_Y;
        if(pointedUse) {b|=XINPUT_GAMEPAD_Y;g_emittedSwap=swap;}
    }
    if(g_history.repairUseClaimed) b&=~XINPUT_GAMEPAD_Y;
    if(swapButton) {
        // Grip interactions, turret pulses and a stale Use press must never
        // operate a neighbouring door during a weapon exchange.
        b&=~XINPUT_GAMEPAD_Y;
        g_usePulse=0;g_turretUsePulse=0;
        if(exchange && !entryWasPending) {
            b|=XINPUT_GAMEPAD_Y;
            g_emittedSwap=swap;
            g_swapDemonstrated.store(true,std::memory_order_relaxed);
        }
    }
    fc2vr::motion::ArmSwingInput swing;
    const unsigned sprintBusy=(g_sightOn?1u:0u) | (g_crouchDown?2u:0u) | (g_leftClaimed?4u:0u)
        | (g_aimHand>=0 || PhysicalThrowHand()>=0?8u:0u) | (arms::MotionGestureBusy()?16u:0u) | (MacheteEquipped()?32u:0u);
    // Grouped gate reasons are logged only during forward-stick intent. They
    // distinguish a rejected gesture from a correctly emitted native button.
    const unsigned sprintBlocked=
        ((!g_c.armSwingSprint || !g_normalMap || g_loadingMap || g_menuMode || g_menuMap || g_vehMode!=0 || g_mounted || PassiveRide() || arms::Swimming())?1u:0u)
        | (!(L.stick.y>.65f && fabsf(L.stick.x)<.65f)?2u:0u)
        | ((!headValid || !wheel.tracked[0] || !wheel.tracked[1])?4u:0u)
        | ((ItemControls() || g_mapOpen || g_mono || WatchActive())?8u:0u)
        | (sprintBusy?16u:0u)
        | ((L.trigger>=.15f || R.trigger>=.15f)?32u:0u)
        | ((L.squeeze>=.35f || R.squeeze>=.35f)?64u:0u)
        | ((L.btn1 || L.btn2 || L.menu || R.btn1 || R.btn2)?128u:0u) | (!poseClock?256u:0u);
    swing.allowed=sprintBlocked==0 && !fc2vr::prone::Active();
    swing.tracked=headValid && wheel.tracked[0] && wheel.tracked[1];
    swing.seconds=wheel.seconds;swing.sequence=stamp.sequence;swing.generation=stamp.generation;
    swing.head=wheel.head;swing.forward=wheel.forward;
    for(int side=0;side<2;++side) { swing.hand[side]=wheel.hand[side];swing.handGeneration[side]=stamp.handGeneration[side]; }
    const bool sprint=g_armSprint.Update(swing);
    if(L.stick.y>.4f) TraceSprintDecision(now,g_armSprint.Diagnostics(),sprintBusy);
    auto& releaseUntil=g_history.sprintReleaseUntil;
    if(sprint || buttonSprint || !MotionSprintContext()) releaseUntil=0;
    else if(g_swingSprintOn) releaseUntil=now+150;
    PublishSprintRequest(stamp,sprint,releaseUntil);
    if(sprint && g_c.moveDir==1) g_motionAxes=3;
    if(sprint) b|=XINPUT_GAMEPAD_LEFT_THUMB;
    if(sprint!=g_swingSprintOn) {
        if(g_swingReports++<60) {
            const auto d=g_armSprint.Diagnostics();
            LOG("motion-28 arm sprint: %s reason=%s busy=0x%02x stroke=%.3fs travel=%.3f/%.3fm span=%.3fm rawSpeed=%.2f/%.2fmps",
                sprint?"requested":"released",fc2vr::motion::ArmSwingReasonName(d.reason),sprintBusy,
                d.strokeSeconds,d.leftTravel,d.rightTravel,d.spanVariation,d.rawLeftSpeed,d.rawRightSpeed);
        }
        g_swingSprintOn=sprint;
    }
    // A native inventory lock rejects grenades as well as weapons. Publish a
    // bounded request first, then send the native button after arms acknowledges
    // the unlocked inventory. Keep ammo, projectile spawning and cooldown native.
    const bool throwAllowed=gameplayBindings && g_normalMap && !g_mapOpen && !g_phoneOut
        && headValid && xr::InputCurrent(stamp);
    const bool requested=(b&XINPUT_GAMEPAD_RIGHT_SHOULDER)!=0;
    const bool sent=g_throwAccess.Step(now,requested,g_handsAway,throwAllowed,
        InterlockedExchange(&g_throwComputed,0)!=0);
    g_throwAccessUntil=g_throwAccess.Until();
    if(gameplayBindings) {
        b&=~XINPUT_GAMEPAD_RIGHT_SHOULDER;
        if(sent)b|=XINPUT_GAMEPAD_RIGHT_SHOULDER;
    }
    g.wButtons = b;
    if(L.stick.y>.4f) TraceMotionInput(false,now,h,sprintBlocked,sprint,sprint?1.f:0.f,
        (b&XINPUT_GAMEPAD_LEFT_THUMB)?1.f:0.f,zeroHost);
    if (g_c.logZones && z != g_lastZoneLogged) { g_lastZoneLogged = z; LOG("controls: right hand zone %s", ZoneName(z)); }
}

static DWORD WINAPI Hook_GetState(DWORD idx, XINPUT_STATE* st) {
    g_nativePad={};
    if (!st) return ERROR_BAD_ARGUMENTS;
    if (idx != 0) return (g_active || freecam::BlocksGameplay()) ? ERROR_DEVICE_NOT_CONNECTED : o_GetState ? o_GetState(idx,st) : ERROR_DEVICE_NOT_CONNECTED;
    ConsumeNotebookControls();
    // The native notebook reads raw XR samples while listening. Suppress
    // cached packets as well as newly sampled A, B, sticks and pause chords.
    if(bindings::Capturing(GetTickCount64())) {
        g_steamPause.Reset();
        if(g_haveEmitted) ++g_packet;
        g_haveEmitted=false;g_last={};
        st->dwPacketNumber=g_packet;st->Gamepad={};
        return ERROR_SUCCESS;
    }
    xr::HandState h[2]; XrPosef head; bool headValid = false;
    xr::InputStamp stamp;
    const bool inputPublished = g_c.enable && xr::InputSnapshot(h, head, headValid, &stamp);
    const bool have = inputPublished && (h[0].active || h[1].active);
    static int inputState=-1;
    int state=int(inputPublished)+2*have;
    if(state!=inputState){
        inputState=state;
        DLOG("input t=%llu published=%d active=%d",GetTickCount64(),int(inputPublished),int(have));
    }
    if (inputPublished && !have) {
        // Native pad polling and vehicle state are still live with no XR controllers.
        // Keep the radio playing while the headset is focused, without stick gestures.
        UpdateVehicleMode();
        radio::Update(g_vehMode, g_vehicleSeatMap,
            g_menuMode || g_menuMap || g_loadingMap || g_cinematicMap,
            false, 0, 0, GetTickCount64(),RadioTransition());
    }
    if(!have || g_mappingGeneration!=stamp.generation || g_mappingPublicationGaps!=stamp.publicationGaps) {
        g_dealer.LostInput(g_notebookRearm);
    }
    if (!have) {
        if(wristwatch::Enabled() || wristwatch::OwnsGrip()) wristwatch::CancelInput();
        vehicle_speed::NitroInput(false,false,0);
        arms::FanNitroInput(0,0);
        PublishSprintStickTurn({},false);
        notebook::ResetOptionsFooter();
        g_steamPause.Reset();
        if(freecam::Enabled() && FreecamInputLost()) {
            if(g_haveEmitted) ++g_packet;
            g_last={};g_haveEmitted=false;
            st->Gamepad={};st->dwPacketNumber=g_packet;
            return ERROR_SUCCESS;
        }
        if(g_c.enable && g_active && g_mappingGeneration==stamp.generation
            && xr::ResumablePublicationGap(stamp,GetTickCount64())) {
            if(!g_inputGapPaused) {
                ClearPendingInput(true,true,true);
                g_inputGapPaused=true;++g_packet;
            }
            g_haveEmitted=false;
            st->Gamepad={};st->dwPacketNumber=g_packet;
            return ERROR_SUCCESS;
        }
        g_haveEmitted=false;
        const bool wasActive = InterlockedExchange(&g_active,0) != 0;
        if (wasActive || g_mappingGeneration) {
            g_mono=false;
            CancelPendingInput(true);
        }
        if (wasActive) LOG("controls: VR input revoked; neutral release then real gamepad fallback");
        const DWORD native = o_GetState ? o_GetState(idx,st) : ERROR_DEVICE_NOT_CONNECTED;
        if (g_freecamNativeRearm && native==ERROR_SUCCESS) {
            const auto& pad=st->Gamepad;
            const bool neutral=!pad.wButtons && pad.bLeftTrigger<=XINPUT_GAMEPAD_TRIGGER_THRESHOLD
                && pad.bRightTrigger<=XINPUT_GAMEPAD_TRIGGER_THRESHOLD
                && std::abs(int(pad.sThumbLX))<=XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE
                && std::abs(int(pad.sThumbLY))<=XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE
                && std::abs(int(pad.sThumbRX))<=XINPUT_GAMEPAD_RIGHT_THUMB_DEADZONE
                && std::abs(int(pad.sThumbRY))<=XINPUT_GAMEPAD_RIGHT_THUMB_DEADZONE;
            if(neutral) g_freecamNativeRearm=false;
            st->Gamepad={};st->dwPacketNumber=++g_packet;
            return ERROR_SUCCESS;
        }
        if (native == ERROR_SUCCESS || !wasActive) return native;
        g_last = {}; st->Gamepad = {}; st->dwPacketNumber = ++g_packet; return ERROR_SUCCESS;
    }
    if (!InterlockedExchange(&g_active, 1)) LOG("controls: VR controllers drive gamepad 0");
    if(g_mappingGeneration!=stamp.generation || stamp.publicationGaps!=g_mappingPublicationGaps)
        g_steamPause.Reset();
    if (g_mappingGeneration != stamp.generation) {
        g_mono=false;
        CancelPendingInput(xr::WeaponHoldInputGap());g_mappingGeneration=stamp.generation;
    } else if(stamp.publicationGaps!=g_mappingPublicationGaps && !g_inputGapPaused) {
        ClearPendingInput(true,true,true);
    }
    g_mappingPublicationGaps=stamp.publicationGaps;g_inputGapPaused=false;
    const bool freshSample=g_inputCursor.Take(stamp);
    if (freshSample) {
        if(g_freecamHandRearm) RearmReturningHands(h,stamp);
        const bool lowerFaceHeld=h[0].btn1 || h[1].btn1;
        bool steamPause=false;
        if((xr::SteamVrRuntime() && !h[1].frameLayout) || h[0].pauseChord || h[1].pauseChord) {
            const unsigned buttons=(h[0].active && h[0].btn1?1u:0u)|(h[1].active && h[1].btn1?2u:0u);
            const auto chord=g_steamPause.Update(stamp.receivedMs,buttons,h[0].active && h[1].active);
            h[0].btn1=(chord.buttons&1)!=0;h[1].btn1=(chord.buttons&2)!=0;
            steamPause=chord.start;
        }
        XINPUT_GAMEPAD g; Build(g,h,head,headValid,stamp,lowerFaceHeld);
        if(steamPause && !freecam::BlocksGameplay()) g.wButtons|=XINPUT_GAMEPAD_START;
        g_last=g;
    } else if(NativeMenuPacketExpired(g_last)) {
        // A second poll in this XR sample belongs to a different native page.
        g_last={};
    } else if((g_last.bLeftTrigger || g_last.bRightTrigger) && !CachedIedPressIsCurrent()) {
        g_last.bLeftTrigger=g_last.bRightTrigger=0;
        g_iedInput.changeMode={};g_iedInput.use={};g_iedHeld=false;
        for(auto& hand:g_notebookRearm) hand.trigger.Changed();
    }
    // A native shot can arm the pump between polls of the same XR sample.
    // Filter every returned state, preserving the raw mapping for a later
    // reopening. Packet changes describe the state actually sent to Dunia.
    XINPUT_GAMEPAD emitted=g_last;
    if(g_emittedSwap.target && (emitted.wButtons&XINPUT_GAMEPAD_Y)) {
        const auto live=ReadWeaponSwap();
        if(!live.selected || !live.SameExchange(g_emittedSwap))
            emitted.wButtons&=~XINPUT_GAMEPAD_Y;
    }
    // Body yaw can commit between two polls of the same XR input sample.
    // Rotate the cached raw axes against the native heading at emission.
    if(g_lastHeadMove && headValid && (emitted.sThumbLX || emitted.sThumbLY) && LocomotionControls()
        && !g_menuMap && !g_vehMode && !g_mounted && !PassiveRide()) MapHeadMovement(emitted,head);
    // Limit the emitted axes after heading remapping, never the cached XR sample.
    if(fc2vr::prone::Active() && !g_menuMode && !g_menuMap && !g_vehMode && !g_mounted) {
        const float magnitude=std::hypot(float(emitted.sThumbLX),float(emitted.sThumbLY));
        const float scale=15800.f / (std::max)(32767.f,magnitude);
        emitted.sThumbLX=SHORT(emitted.sThumbLX*scale);
        emitted.sThumbLY=SHORT(emitted.sThumbLY*scale);
    }
    const bool trackedRelease=h[1].active && h[1].poseAuthority
        && h[1].gripEvidence.Tracked() && h[1].aimEvidence.Tracked()
        && stamp.focused && stamp.synced && xr::InputCurrent(stamp,1)
        && std::isfinite(h[1].trigger) && h[1].trigger<=.1f;
    const BYTE drivingPedal=emitted.bRightTrigger;
    const bool useCruise=DrivingSidearm();
    g_driverGun.ObserveRelease(trackedRelease);
    emitted.bRightTrigger=arms::FilterManualPumpTrigger(emitted.bRightTrigger,trackedRelease);
    emitted.bRightTrigger=arms::FilterManualPistolTrigger(emitted.bRightTrigger);
    emitted.bRightTrigger=arms::FilterManualShotgunTrigger(emitted.bRightTrigger);
    emitted.bRightTrigger=arms::FilterSpecialReloadTrigger(emitted.bRightTrigger);
    if(useCruise) emitted.bRightTrigger=drivingPedal;
    else if(g_driverGun.WaitingForRelease() && !g_menuMap) emitted.bRightTrigger=0;
    if(g_c.weaponTesting) {
        // Log only the start or a change in an attempted shot. These samples
        // distinguish tracking/mapping loss from the manual chamber filters.
        static unsigned previous=0;
        static unsigned reports=0;
        const unsigned attempt=h[1].trigger>.25f
            ?1u|(g_last.bRightTrigger?2u:0u)|(emitted.bRightTrigger?4u:0u):0u;
        if(attempt&&attempt!=previous&&reports++<160)
            LOG("weapon-test-165: trigger mapped=%u emitted=%u grip=%d aim=%d hold=%d menu=%d",
                unsigned(g_last.bRightTrigger),unsigned(emitted.bRightTrigger),int(h[1].gripValid),
                int(h[1].aimValid),WeaponHoldIntent(),int(WeaponTestMenuActive()));
        previous=attempt;
    }
    if(freecam::BlocksGameplay()){emitted={};g_motionAxes=0;}
    const bool lastUse=g_haveEmitted && (g_lastEmitted.wButtons&XINPUT_GAMEPAD_Y)!=0;
    const bool nativeUse=(emitted.wButtons&XINPUT_GAMEPAD_Y)!=0;
    static unsigned useEdgeReports=0;
    if(nativeUse!=lastUse && useEdgeReports<80 && !g_menuMap && !g_loadingMap) {
        ++useEdgeReports;
        LOG("interaction: XInput Y %s, map=%08x seat=%d mounted=%d",
            nativeUse?"down":"up",g_actionMapId,int(g_vehMode),int(g_mounted));
    }
    if(!g_haveEmitted || memcmp(&emitted,&g_lastEmitted,sizeof emitted)!=0 || g_motionAxes!=g_lastMotionAxes) ++g_packet;
    g_lastEmitted=emitted;g_haveEmitted=true;g_lastMotionAxes=g_motionAxes;
    st->dwPacketNumber = g_packet; st->Gamepad = emitted;
    PublishSprintStickTurn(stamp,emitted.sThumbRX && h[1].active && SprintStickContext());
    static ULONGLONG nextTrace=0,genTrace=0;
    static unsigned lastTrace=0,prevMap=0;
    const auto traceMs=GetTickCount64();
    const unsigned flags=unsigned(g_handsAway)+2*g_rightFree+4*g_weaponHold.holding+8*PassiveRide()+16*LocomotionControls()+32*(emitted.sThumbLX||emitted.sThumbLY);
    if(traceMs>=nextTrace || flags!=lastTrace || stamp.generation!=genTrace || prevMap!=g_actionMapId){
        nextTrace=traceMs+250;lastTrace=flags;genTrace=stamp.generation;prevMap=g_actionMapId;
        DLOG("pad t=%llu seq=%llu gen=%llu gaps=%llu walkOnly=%.2f,%.2f stick=%.2f,%.2f output=%d,%d map=%08x locomotion=%d passenger=%d vehicle=%d menu=%d cinematic=%d loading=%d away=%d free=%d held=%d slot=%d",
            traceMs,stamp.sequence,stamp.generation,stamp.publicationGaps,h[0].walkOnly.x,h[0].walkOnly.y,h[0].stick.x,h[0].stick.y,int(emitted.sThumbLX),int(emitted.sThumbLY),unsigned(g_actionMapId),int(LocomotionControls()),int(PassiveRide()),int(g_vehMode),int(g_menuMap||g_menuMode),int(g_cinematicMap),int(g_loadingMap),int(g_handsAway),int(g_rightFree),int(g_weaponHold.holding),int(g_pendingSlot));
    }
    g_nativePad={st,*st,stamp,g_motionAxes};
    return ERROR_SUCCESS;
}
static int __cdecl MotionAxisThreshold(uint8_t* driver,unsigned axis) {
    const auto& lease=g_nativePad;
    if(!fc2vr::input::MotionAxisOwned(axis,lease.axes,true,true) || !driver
        || driver+0x14!=(uint8_t*)lease.pointer || IsBadReadPtr(driver+0x0c,0x18)) return false;
    const bool matched=*(const uint32_t*)(driver+0x0c)==0 && !memcmp(driver+0x14,&lease.value,sizeof lease.value);
    const bool current=(lease.axes==1 ? WheelHands()!=0 : MotionSprintCurrent())
        && xr::InputCurrent(lease.source,0) && xr::InputCurrent(lease.source,1);
    const bool bypass=fc2vr::input::MotionAxisOwned(axis,lease.axes,matched,current);
    if(bypass) { static unsigned reports=0;if(reports++<12) LOG("motion-28 native axis: dead-zone bypass axis=%u mask=%u packet=%u",axis,(unsigned)lease.axes,(unsigned)lease.value.dwPacketNumber); }
    return bypass;
}
static void InstallMotionAxisGate(PatchFn patch) {
    if(!gameaddr::Verified() || !patch) return;
    const uintptr_t site=NGA(0x102c786d);
    static const uint8_t expected[]={0xf3,0x0f,0x10,0x51,0x08,0x56};
    if(IsBadReadPtr((void*)site,sizeof expected) || memcmp((void*)site,expected,sizeof expected)) {
        LOG("motion-28 native axis: byte guard mismatch; native dead zone retained");return;
    }
    auto stub=(uint8_t*)VirtualAlloc(nullptr,96,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE);
    if(!stub) return;
    const auto code=fc2vr::input::MakeAxisGateStub((uint32_t)(uintptr_t)stub,(uint32_t)(uintptr_t)&MotionAxisThreshold,(uint32_t)(site+sizeof expected));
    memcpy(stub,code.bytes.data(),code.size);DWORD old=0;
    if(!VirtualProtect(stub,96,PAGE_EXECUTE_READ,&old)) { VirtualFree(stub,0,MEM_RELEASE);return; }
    FlushInstructionCache(GetCurrentProcess(),stub,code.size);
    void* trampoline=nullptr;
    const bool installed=patch(site,expected,sizeof expected,stub,&trampoline);
    g_notebookAxisReady.store(installed);
    if(!installed) VirtualFree(stub,0,MEM_RELEASE);
    LOG("motion-28 native axis: scoped motion threshold hook %d (native saturation/events retained)",installed);
}
static DWORD WINAPI Hook_SetState(DWORD idx, XINPUT_VIBRATION* v) {
    if (g_active && idx == 0) {
        if (v) { const float scale=g_liveRumble.load();xr::SetRumble(v->wLeftMotorSpeed / 65535.0f * scale, v->wRightMotorSpeed / 65535.0f * scale); }
        return ERROR_SUCCESS;
    }
    return o_SetState ? o_SetState(idx, v) : ERROR_DEVICE_NOT_CONNECTED;
}

#include "controls_sprint.inl"
// The stock walking briefings accept movement and Use, but omit the crouch binding.
// Run the same crouch method as the normal input map, on the local game thread.
using CrouchFn=void (__fastcall*)(void*,void*);
static CrouchFn g_briefingCrouch=nullptr;
static uintptr_t g_moveVtable=0;
void ApplyBriefingCrouch(void* pawn,uint8_t* pd) {
    if(!g_briefingCrouchAt.load()) return;
    const auto at=g_briefingCrouchAt.exchange(0);
    if(!at || GetTickCount64()-at>200 || !g_briefingCrouch || !pd || !arms::IsLocalPawn(pawn)
        || !WalkingBriefing() || g_menuMode || MapOpen() || PhoneOut() || VehicleMode() || PassiveRide()
        || !xr::InputCurrent() || !g_actionMapId || TopActionMap()!=g_actionMapId) return;
    auto* move=pd+0x4c0;
    if(IsBadReadPtr(move,0x24) || *(uintptr_t*)move!=g_moveVtable || *(void**)(move+0x20)!=pawn) return;
    g_briefingCrouch(move,nullptr);
    LOG("safe house: native crouch requested (stance %u, requested %u)",*(unsigned*)(pd+0x2d0+0xa4),*(unsigned*)(pd+0x140+0xa4));
}
static std::atomic<ULONGLONG> g_standOnce{0};
void RequestStandingReset(){
    fc2vr::prone::request=0;
    g_standOnce.store(GetTickCount64());
}
static fc2vr::tracking::PhysicalCrouch g_physicalCrouch;
static std::atomic<uintptr_t> g_physicalCrouchOwner{0};
bool OwnsPhysicalCrouch(uintptr_t pawnData) {
    return pawnData && g_physicalCrouchOwner.load()==pawnData;
}
void ApplyPhysicalCrouch(void* pawn,uint8_t* pd,bool tracked,float drop) {
    auto* move=pd+0x4c0;
    const bool eligible=tracked && g_briefingCrouch && arms::IsLocalPawn(pawn)
        && !g_menuMode && !MenuControls() && !LoadingControls() && !MapOpen() && !PhoneOut() && !PassiveRide()
        && !VehicleMode() && !MountedWeapon() && (NormalControls() || WalkingBriefing())
        && !IsBadReadPtr(move,0x24) && *(uintptr_t*)move==g_moveVtable && *(void**)(move+0x20)==pawn;
    const auto requested=*(unsigned*)(pd+0x1e4), effective=*(unsigned*)(pd+0x374);
    // A full reset explicitly asks to stand. Let the native controller
    // enforce overhead clearance. Never toggle twice or force a stance field.
    if(const auto at=g_standOnce.load()){
        if(GetTickCount64()-at>1500 || !NormalControls() || VehicleMode() || MountedWeapon() || LoadingControls())
            g_standOnce.store(0);
        else if(xr::InputCurrent() && !g_menuMode && !MenuControls() && !MapOpen() && !PhoneOut()
            && !arms::Swimming() && !arms::ClimbingActive() && !PassiveRide() && arms::IsLocalPawn(pawn)
            && requested==effective && g_standOnce.exchange(0)){
            g_physicalCrouch={};g_physicalCrouchOwner.store(0);
            const bool toggle=requested==1 && g_briefingCrouch && !IsBadReadPtr(move,0x24)
                && *(uintptr_t*)move==g_moveVtable && *(void**)(move+0x20)==pawn;
            if(toggle)g_briefingCrouch(move,nullptr);
            DLOG("reset native stance=%u standRequested=%d",effective,int(toggle));
            return;
        }
    }
    if(g_physicalCrouch.Step(uintptr_t(pd),eligible,drop,requested,effective)) {
        g_briefingCrouch(move,nullptr);
        LOG("room-scale crouch: drop=%.3f stance=%u requested=%u",drop,effective,*(unsigned*)(pd+0x1e4));
    }
    g_physicalCrouchOwner.store(g_physicalCrouch.Owned()?uintptr_t(pd):0);
}
static bool BindBriefingCrouch() {
    constexpr uint8_t prologue[]={0x51,0x56,0x8b,0xf1,0x8b,0x4e,0x20,0x57};
    g_moveVtable=NGA(0x10d9ac30);
    g_briefingCrouch=g_moveVtable && gameaddr::LocalMatch(g_base,0x142c60,prologue,sizeof prologue)
        ? (CrouchFn)NGA(0x10142c60):nullptr;
    return g_briefingCrouch!=nullptr;
}
#include "controls_steering.inl"
void Install(HMODULE dunia, const Config& c,PatchFn patch) {
    LoadAmmoPouch();
    AcquireSRWLockExclusive(&g_notebookControlsLock);
    g_c = c; g_base = (uintptr_t)dunia;
    g_weaponHold.intent=c.enable && c.weaponGrip?holsters::Intent::Away:holsters::Intent::Disabled;
    PublishWeaponHold(GetTickCount64());
    if(!bindings::Valid(g_c.bindings)) g_c.bindings=bindings::Defaults();
    if(g_c.holdMs<150 || g_c.holdMs>2000) g_c.holdMs=400;
    g_liveSnap.store(c.snapTurn);
    g_liveRumble.store(c.rumble);
    g_notebookControlsChanged=0;
    ReleaseSRWLockExclusive(&g_notebookControlsLock);
    LOG("holsters-144: grip=%s layout=%s reach=%.2f hipDepth=%.2f haptics=%d",c.weaponGrip?"hold":"sticky",c.holsterLayout?"separate shoulders":"shoulder cycling",c.holsterReach,c.holsterHipDepth,c.holsterHaptics);
    LOG("motion-28 input: pose-sample clock; MotionSteering=%d SteeringFullLockDegrees=%.1f ArmSwingSprint=%d MotionInputTrace=%d",int(c.motionSteering),c.steeringLock,int(c.armSwingSprint),c.motionInputTrace);
    if (c.shadowTestController) LOG("shadow test: hold left Y for 1 second on foot; map shortcut reserved; startup coverage follows ShadowExpanded");
    if (!c.enable) { LOG("controls: motion controls off"); return; }
    // Prepare guarded, inactive adapters once; toggles never rewrite native code.
    InstallMotionAxisGate(patch);
    LOG("safe house: native crouch available=%d",BindBriefingCrouch());
    g_notebookSprintReady.store(InstallMotionSprintGate(dunia,patch));
    InstallMotionSteeringResponse(patch);
    bool a = PatchIat(dunia, "XINPUT1_3.dll", 2, (void*)&Hook_GetState, (void**)&o_GetState);
    bool b = PatchIat(dunia, "XINPUT1_3.dll", 3, (void*)&Hook_SetState, (void**)&o_SetState);
    g_notebookInputReady.store(a);g_notebookRumbleReady.store(b);
    LOG("controls: XInputGetState hook %d, XInputSetState hook %d", a, b);
}
bool Active() { return g_active != 0; }
void MountedShotHaptics() {
    const float scale=g_liveRumble.load();
    if(!g_mounted || !Active() || scale<=0) return;
    xr::HandState hand[2];XrPosef head;bool headValid;
    if(!xr::InputSnapshot(hand,head,headValid)) return;
    const auto cue=fc2vr::turret::ShotHaptics(scale,hand[0].gripValid && hand[0].squeeze>=.4f,hand[1].active);
    if(cue.right>0) xr::Haptic(1,cue.right,.052f);
    if(cue.left>0) xr::Haptic(0,cue.left,.045f);
}

bool MacheteEquipped() { const auto weapon=arms::EquippedWeapon(); return weapon.MeleeFor(weapon.owner); }
bool MacheteSelected() {   // v234 test 70: the held weapon decides when it is known; the slot guess only before that
    const int m = arms::HeldMelee();
    if (m >= 0) {
        if (m == 1 && g_cycle != 3) g_cycle = 3;
        if (m == 0 && g_cycle == 3) { LOG("controls: slot guess said machete, the held weapon is not - guess corrected"); g_cycle = 0; }
        return m == 1;
    }
    return g_cycle == 3;
}
bool SecondarySelected() { return g_cycle == 1; }   // the hip slot (pistols, SMGs, sawed-off, M-79, flare gun, IED)
bool MapOpen() { return g_mapOpen && !PhoneOut(); }
bool LocalMapControls() { return MapControls() && g_mapReal && !PhoneOut(); }
bool MapPresentation() { return (g_mapOpen || (g_mapReal && g_mapCompass==1)) && !PhoneOut(); }
void SetSightsAllowed(bool a) { g_sightsAllowed = a; }
bool RightHandInHolsterZone() { return g_zoneNow; }
bool SightsUp() { return g_active && g_sightOn; }
void PulseUse() {
    const auto now=GetTickCount64();
    g_usePulse=now+120;
    if(g_c.turretMotion) g_turretGripUseUntil=now+180;
}
void SetLeftGripClaimed(bool c, void* supportingWeapon) {
    g_leftClaimed=c;
    g_supportedWeapon=supportingWeapon;
}
bool SupportingWeapon(void* weapon) {
    return weapon && g_supportedWeapon.load() == weapon;
}

} // namespace controls
