#include "common/stalk.h"
#include "common/foliage_bend.h"
#include "common/blade_contact.h"
#include "common/gps_pursuit_layout.h"
#include "common/gps_heading.h"
#include <atomic>
#include <functional>
#include <bitset>
// arms.cpp - first-person weapon and arms follow the right motion controller; shots follow the controller.
//
// Far Cry 2's first-person arms are the player pawn's own skeleton, animated relative to its "Camera" bone; the
// weapon entity is attached to that skeleton. After the engine computes the skeleton's model-space bone matrices
// (hierarchy pass 0x103322C0, or the job version 0x1064EC50), every bone of both arm chains (clavicles down to the
// fingers) is moved rigidly so that the rig, as animated in front of the Camera bone, is re-posed in front of the
// controller: camera frame -> controller aim frame, with the right hand landing on the controller grip.
// The player's bullet origin/direction (0x10112600, the player branch of the bullet strategy) are replaced by the
// controller's aim ray (keeping the game's spread).
#include "arms.h"
#include "common/fan_nitro.h"
#include "common/land_lift.h"
#include "radio.h"
#include "wristwatch.h"
#include "crossbow_reload.h"
#include "common/crossbow_loading.h"
#include "common/crossbow_attachment.h"
#include "common/crossbow_aim.h"
#include "freecam.h"
#include "physical_scope_native.h"
#include "common/optic_trials.h"
#include <memory>
#include "common/physical_scope.h"
#include "common/physical_scope_capture.h"
#include "common/scope_stabilization.h"
#include "common/physical_scope_skin.h"
#include "common/virtual_gunstock.h"
#include "common/vr_tutorial.h"
#include "common/mission_hatch.h"
#include "common/manual_pistol.h"
#include "common/wheel_trace.h"
#include "common/manual_shotgun.h"
#include "common/launcher_rig.h"
#include "common/manual_launcher.h"
#include "common/special_reload_rig.h"
#include "common/mortar_placement.h"
#include "common/manual_shell_pose.h"
#include "common/rifle_reload_rig.h"
#include "common/native_reload_gate.h"
#include "common/shotgun_reload_audio.h"
#include "common/pistol_feedback.h"
#include "common/pistol_reload_rig.h"
#include "common/model_sights.h"
#include "common/physical_unjam.h"
#include "common/unjam_contact_pose.h"
#include "common/unjam_feedback.h"
#include "log.h"
#include "dlss_skin.h"
#include "gameaddr.h"
#include "xr.h"
#include "controls.h"
#include "common/driving_sidearm.h"
#include "common/vehicle_hands.h"
#include "common/wheel_pose.h"
#include "common/motion_steering.h"
#include "common/tiller_grip.h"
#include "common/body_transport.h"
#include "common/room_scale.h"
#include "common/swimming.h"
#include "common/palm_anchor.h"
#include "common/body_facing.h"
#include "common/interaction_view.h"
#include "common/climb_surface.h"
#include "common/ied_contact.h"
#include "common/walking_legs.h"
#include "common/prone.h"
#include "common/prone_clothing.h"
#include "common/late_pose.h"
#include "common/late_arm_pose.h"
#include "common/torso_recovery.h"
#include "common/standing_reference.h"
#include "common/boat_alignment.h"
#include "common/reset_height.h"
#include "common/support_pose.h"
#include "common/scope_release.h"
#include "common/pistol_grip.h"
#include "common/native_pistol_pose.h"
#include "common/throwable_fit.h"
#include "common/shoulder_frame.h"
#include "common/hand_presentation.h"
#include "common/hold_transition.h"
#include "common/free_fingers.h"
#include "common/notebook_controls.h"
#include "common/weapon_holsters.h"
#include "common/diagnostic_memory.h"
#include "common/weapon_jam.h"
#include "common/weapon_accuracy.h"
#include "common/weapon_test.h"
#include "common/weapon_attachment.h"
#include "common/weapon_model.h"
#include "common/weapon_animation_audio.h"
#include "common/manual_pump.h"
#include "common/pump_audio.h"
#include "common/weapon_fire.h"
#include "common/weapon_recoil.h"
#include "common/weapon_casing.h"
#include "common/weapon_direction.h"
#include "common/setting_lease.h"
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <cstring>
#include <string>
#include <wincrypt.h>
#include <mmsystem.h>
#include <vector>

void VehDescribe(void* ent);   // main.cpp: logs which vehicle an entity is (once per vehicle)
namespace arms {
namespace cockpit_wheel {
static void Tick(void* pawn);
static bool TillerAngle(const controls::DirectWheelPose&,float&);
static float HandCorrection(uintptr_t vehicle,float nativeRightPhase);
}

static uintptr_t g_base = 0;
static inline uintptr_t A(uintptr_t va) { uint32_t v = gameaddr::Xlate((uint32_t)va); return v ? g_base + (v - 0x10000000) : 0; }
static Config g_c;
static volatile LONG g_notebookGripRequest=-1,g_notebookGripValue=0,g_notebookGripReady=0;
bool NotebookWeaponGripAvailable() { return InterlockedCompareExchange(&g_notebookGripReady,0,0)!=0; }
bool NotebookGripInteractAvailable() { return NotebookWeaponGripAvailable() && g_c.handGrab; }
static fc2vr::notebook_controls::ReleaseGate g_notebookGripRearm[2];
void QueueNotebookGripInteract(bool on) {
    InterlockedExchange(&g_notebookGripValue,on?1:0);
    InterlockedExchange(&g_notebookGripRequest,on?1:0);
}
bool ReadNotebookGripInteract() { return NotebookGripInteractAvailable() && InterlockedCompareExchange(&g_notebookGripValue,0,0)!=0; }
static SRWLOCK g_bodyYawLock = SRWLOCK_INIT;
static fc2vr::body_yaw::State g_bodyYaw;
static std::atomic<float> g_appliedBodyYaw{0};
static bool g_bodyYawSupported = false;
static bool g_physicalTurretSupported=false;
static bool g_useRecordSupported=false;
static bool NativeVehicleEntry(uint8_t* entity,std::string_view action);
static bool ReadableUseData(const void* data,size_t size) {return !IsBadReadPtr(data,size);}
static std::string_view NativeUseName(const void* nativeString) {
    return fc2vr::interaction::NativeUseName(nativeString,ReadableUseData);
}
static void ObserveTurretTarget(uint8_t* monitor);
static void BodyYawTick(uint8_t* pawn, uint8_t* pd);
static void PublishFreecamReadiness();
static SRWLOCK g_freecamReadinessLock=SRWLOCK_INIT;
static fc2vr::freecam_entry::Publication g_freecamReadiness;
static std::atomic<unsigned> g_freecamGameTick{0};
static void UpdateStowedWeapons(uint8_t* pd,uint8_t* gfx,uint8_t* skel,bool suppressDraw);
static bool ReconcileTransitionHolster(uint8_t* player,uint64_t shoreUntil);

// Exact Steam and GOG 1.03 images only. The yaw adapter
// below reuses the already-supported character orientation interface and
// pawn headings (+180/+18C/+310); unknown images never gain write authority.
static bool BodyYawImageSupported() { return gameaddr::Verified(); }

// ---------------------------------------------------------------- math (row-vector convention, as the engine)
struct M4 { float m[4][4]; };
static M4 Mul(const M4& a, const M4& b) {
    M4 r; for (int i = 0; i < 4; ++i) for (int j = 0; j < 4; ++j) { float s = 0; for (int k = 0; k < 4; ++k) s += a.m[i][k] * b.m[k][j]; r.m[i][j] = s; } return r;
}
static bool Inv(const M4& a, M4& out) {   // general 4x4 inverse (Gauss-Jordan)
    float t[4][8];
    for (int i = 0; i < 4; ++i) for (int j = 0; j < 4; ++j) { t[i][j] = a.m[i][j]; t[i][j + 4] = i == j ? 1.0f : 0.0f; }
    for (int c = 0; c < 4; ++c) {
        int p = c; for (int r = c + 1; r < 4; ++r) if (fabsf(t[r][c]) > fabsf(t[p][c])) p = r;
        if (fabsf(t[p][c]) < 1e-9f) return false;
        if (p != c) for (int j = 0; j < 8; ++j) { float x = t[c][j]; t[c][j] = t[p][j]; t[p][j] = x; }
        float d = 1.0f / t[c][c]; for (int j = 0; j < 8; ++j) t[c][j] *= d;
        for (int r = 0; r < 4; ++r) if (r != c) { float f = t[r][c]; if (f != 0) for (int j = 0; j < 8; ++j) t[r][j] -= f * t[c][j]; }
    }
    for (int i = 0; i < 4; ++i) for (int j = 0; j < 4; ++j) out.m[i][j] = t[i][j + 4];
    return true;
}
static M4 FromRows(const float* r, const float* u, const float* b, const float* o) {
    M4 m{}; for (int k = 0; k < 3; ++k) { m.m[0][k] = r[k]; m.m[1][k] = u[k]; m.m[2][k] = b[k]; m.m[3][k] = o[k]; }
    m.m[3][3] = 1; return m;
}
static void XformPt(const M4& m, const float* p, float* o) { for (int k = 0; k < 3; ++k) o[k] = p[0] * m.m[0][k] + p[1] * m.m[1][k] + p[2] * m.m[2][k] + m.m[3][k]; }
static void XformDir(const M4& m, const float* p, float* o) { for (int k = 0; k < 3; ++k) o[k] = p[0] * m.m[0][k] + p[1] * m.m[1][k] + p[2] * m.m[2][k]; }
static void Normalize(float* v) { float l = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); if (l > 1e-8f) { v[0] /= l; v[1] /= l; v[2] /= l; } }
static float Dot3(const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
static float Dot3(const float* a, fc2vr::tracking::Vec3 b) { return a[0]*b.x + a[1]*b.y + a[2]*b.z; }
static fc2vr::tracking::Vec3 Read3(const float* a) { return {a[0],a[1],a[2]}; }
static void Put3(float* out, fc2vr::tracking::Vec3 v) { out[0] = v.x; out[1] = v.y; out[2] = v.z; }

// ---------------------------------------------------------------- shared state
static CRITICAL_SECTION g_cs; static bool g_csInit = false;
static Frame g_frame;                               // latest from the render thread
static fc2vr::tracking::RoomScaleLedger g_roomLedger; // protected by g_cs
static FrameUsage g_frameUsage;
static DiagnosticWeapon g_diagnosticWeapon;
static bool (*g_captureActive)()=nullptr;
static void (*g_captureRecord)(char,const void*,uint32_t)=nullptr;
static volatile uint8_t* g_playerSkel = nullptr;    // player's skeleton object (bone array +0x20, count +0x2C)
static void (*g_boneSink)(const float*, const float*, int) = nullptr;
static float g_dbgApplyP[3], g_dbgApplyF[3]; static uint64_t g_dbgApplySeq;   // v232 mocap: the effective frame the hands were placed with
static volatile bool g_rigidTest = false; static volatile long g_rigidGen = 0; static volatile int g_rigidMode = 0;   // v232 F4 A/B
static float g_dgW[3], g_dgHand[3], g_dgTarget[3]; static long g_dgSeq = 0; static float g_dgForeStep = 0; static float g_dgBend[2] = {}; static float g_dgModel[512][16]; static bool g_dgWritten[512]; static int g_dgN = 0; static uint8_t* g_dgSkel = nullptr; static float g_dgArmPos[10], g_dgArmRot[10];   // v231 jitter diagnostic
static volatile uint8_t* g_playerGfx = nullptr;     // its graphic component (world matrix at +0x170)
static int g_slot[21];                              // bone-helper slot -> bone index (Camera 0, R Hand 12, R Clavicle 15, L Clavicle 19)
struct PhoneDiag { volatile LONG calls, player, applied, noFrame, noHand, camUpd; void* other[4]; int otherN[4]; LONG otherCalls[4]; };
static PhoneDiag g_pd = {};
static float g_camBoneRot[3][3]; static float g_camBonePos[3]; static volatile LONG g_camBoneSeq = 0;
static fc2vr::tracking::BodyPoseHistory g_bodyHistory; // protected by g_cs
// Each animation cache restarts on its owning thread, even if that feature
// (walking, mounted guns, support hand) was inactive during the reset.
static std::atomic<unsigned> g_poseRevision{0};
static std::atomic<ULONGLONG> g_uprightRequest{0};
static bool PoseChanged(unsigned& seen) {
    const unsigned current=g_poseRevision.load();
    if(seen==current) return false;
    seen=current;return true;
}
static float g_perm[3][3] = { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } }; static std::atomic<bool> g_permOk{false};   // camera-bone axes -> game camera rows
static bool g_dumped = false;
static uint8_t g_armMask[512]; static int g_maskCount = -1; static uint8_t* g_maskSkel = nullptr;
static volatile LONG g_applied = 0, g_shots = 0;
static float g_scopeO[3], g_scopeD[3]; static DWORD g_scopeTick = 0;
static fc2vr::presentation::ScopeRay g_displayedScope;
static float g_opticRefO[3],g_opticRefD[3];static bool g_opticRay=false,g_trackedOptic=false;
static fc2vr::presentation::ScopeAim g_scopeAim;
static fc2vr::authority::Stamp g_scopeSource; static void* g_scopeWeapon = nullptr;
// Reloads: the weapon reload state (0x10166xxx) starts the "reload" animation at 0x10166501 (edi = state object,
// [state+0xC] = owner, owner -> pawn via 0x100EA6C0, [state+5] set to 1 by the "reload_done" animation event,
// 0x10165800). A detour there notes the player's reloads; while one runs, the arms keep the pose they had before it.
static uint8_t* g_pawn = nullptr;   // the player's pawn (set by the per-frame update)
static std::atomic<uint64_t> g_mountEnterUntil{0},g_mountExitUntil{0};
static std::atomic<bool> g_wasMounted{false};
static uint64_t g_mountExitAt=0;
static uintptr_t g_mountExitWeapon=0;
fc2vr::tracking::MountTransfer VisualMountTransfer() {
    using fc2vr::tracking::MountTransfer;
    if(!xr::SessionRunning() || controls::MountedWeapon() || controls::MenuControls()
        || controls::LoadingControls() || LoadingTransition()) return MountTransfer::None;
    const auto now=GetTickCount64();
    if(now<g_mountEnterUntil.load())return MountTransfer::Enter;
    if(g_wasMounted.load() || now<g_mountExitUntil.load())return MountTransfer::Exit;
    return MountTransfer::None;
}
static uint8_t* volatile g_playerEntR = nullptr;   // current native interaction/reload owner
static volatile ULONGLONG g_diagUntil = 0;
static uint8_t* volatile g_wGfx = nullptr; static uint8_t* volatile g_wSkel = nullptr;   // the held weapon's graphic component (world matrix +0x170) and its skeleton   // weapon attachment diagnostic window (after a projectile shot)
static void* volatile g_reloadState = nullptr; static volatile DWORD g_reloadT = 0;

static float g_lastSpan = 0; static float g_rayRefO[3], g_rayRefD[3], g_rayRefU[3]; static DWORD g_rayTick = 0;
static float g_foregripRef[3];
static fc2vr::tracking::Vec3 g_foregripUpRef,g_foregripBoltRef,g_foregripForwardRef;
static void* g_foregripWeapon=nullptr;
static bool g_foregripValid=false,g_oneHanded=true,g_foregripDragunov=false,g_foregripBoxPistol=false;
static float g_shotO[3], g_shotF[3], g_camFwdNow[3]; static bool g_shotValid = false;
static fc2vr::authority::Stamp g_shotSource; static void* g_shotWeapon = nullptr; static bool g_shotSynth = false;   // v234: aim from a held (synthesized) right hand
static bool g_gustafBoreValid=false;
static bool g_crossbowBoreValid=false,g_crossbowSightValid=false;
static fc2vr::presentation::ScopeRay g_crossbowSight;

static bool g_scopeKeepsShotOrigin=false;
static struct AdsAimCorrection {
    fc2vr::presentation::Matrix rotation{};
    fc2vr::tracking::GameBasis displayed{},gameplay{};
    fc2vr::tracking::Vec3 pivot{};
    fc2vr::tracking::Vec3 shift{};
    bool stock=false;
    fc2vr::authority::Stamp source{};
    void* weapon=nullptr;uint64_t at=0;uint32_t generation=0;
} g_adsAim;


// v231 rotation helpers (row-vector matrices: rows 0..2 are the basis vectors)
static double QpcSec() { static LARGE_INTEGER f{}; if (!f.QuadPart) QueryPerformanceFrequency(&f); LARGE_INTEGER c; QueryPerformanceCounter(&c); return (double)c.QuadPart / (double)f.QuadPart; }
static void MatQuat(const M4& M, float* q) {
    float r[3][3];
    for (int i = 0; i < 3; ++i) { float l = sqrtf(M.m[i][0] * M.m[i][0] + M.m[i][1] * M.m[i][1] + M.m[i][2] * M.m[i][2]); if (l < 1e-8f) l = 1; for (int j = 0; j < 3; ++j) r[i][j] = M.m[i][j] / l; }
    float t = r[0][0] + r[1][1] + r[2][2];
    if (t > 0) { float s = sqrtf(t + 1.0f) * 2; q[3] = 0.25f * s; q[0] = (r[1][2] - r[2][1]) / s; q[1] = (r[2][0] - r[0][2]) / s; q[2] = (r[0][1] - r[1][0]) / s; }
    else if (r[0][0] > r[1][1] && r[0][0] > r[2][2]) { float s = sqrtf(1.0f + r[0][0] - r[1][1] - r[2][2]) * 2; q[3] = (r[1][2] - r[2][1]) / s; q[0] = 0.25f * s; q[1] = (r[1][0] + r[0][1]) / s; q[2] = (r[2][0] + r[0][2]) / s; }
    else if (r[1][1] > r[2][2]) { float s = sqrtf(1.0f + r[1][1] - r[0][0] - r[2][2]) * 2; q[3] = (r[2][0] - r[0][2]) / s; q[0] = (r[1][0] + r[0][1]) / s; q[1] = 0.25f * s; q[2] = (r[2][1] + r[1][2]) / s; }
    else { float s = sqrtf(1.0f + r[2][2] - r[0][0] - r[1][1]) * 2; q[3] = (r[0][1] - r[1][0]) / s; q[0] = (r[2][0] + r[0][2]) / s; q[1] = (r[2][1] + r[1][2]) / s; q[2] = 0.25f * s; }
}
static M4 QuatMat(const float* q) {
    float x = q[0], y = q[1], z = q[2], w = q[3]; M4 M{};
    M.m[0][0] = 1 - 2 * (y * y + z * z); M.m[0][1] = 2 * (x * y + z * w); M.m[0][2] = 2 * (x * z - y * w);
    M.m[1][0] = 2 * (x * y - z * w); M.m[1][1] = 1 - 2 * (x * x + z * z); M.m[1][2] = 2 * (y * z + x * w);
    M.m[2][0] = 2 * (x * z + y * w); M.m[2][1] = 2 * (y * z - x * w); M.m[2][2] = 1 - 2 * (x * x + y * y);
    M.m[3][3] = 1; return M;
}
static void QuatNlerp(const float* a, const float* b, float k, float* o) {
    float d = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3], sg = d < 0 ? -1.0f : 1.0f;
    for (int i = 0; i < 4; ++i) o[i] = a[i] * (1 - k) + b[i] * sg * k;
    float l = sqrtf(o[0] * o[0] + o[1] * o[1] + o[2] * o[2] + o[3] * o[3]); if (l < 1e-8f) l = 1; for (int i = 0; i < 4; ++i) o[i] /= l;
}
struct Bone { uint32_t hash; uint8_t pad0[12]; float local[16]; float model[16]; int parent; uint8_t locked; uint8_t pad1[11]; };
static_assert(sizeof(Bone) == 0xA0, "bone stride");

static void Lock() { EnterCriticalSection(&g_cs); }
static void Unlock() { LeaveCriticalSection(&g_cs); }
static struct {uintptr_t pawn,rig;ULONGLONG tick;float target;} g_recoveryEye{};
float RecoveryEyeHeight(uintptr_t pawn,uintptr_t skeleton){
    Lock();const auto sample=g_recoveryEye;Unlock();
    return sample.pawn==pawn && sample.rig==skeleton && GetTickCount64()-sample.tick<200 ? sample.target : 0.f;
}

bool ReadFrameUsage(FrameUsage& out) {
    if (!g_csInit) return false;
    Lock(); out = g_frameUsage; Unlock(); return true;
}

static void PumpSubmitFrame(const Frame& f);
static bool PumpFrameMode(const Frame& f);
static bool PumpHandTravel(const Frame& f,float* handLocalTranslation);
static void PumpReloaded();
static bool PistolReloadButton();
static void PistolReloadTick(const Frame&);
static void BoltCasingFeedback();
static void ShotgunReloadTick(const Frame&);
static bool ShotgunOwnsReload(void*);
static bool LauncherOwnsReload(void*);
static void LauncherReloadTick(const Frame&);
namespace manual_shotgun {static bool BeforeFire(void*,void*);static void AfterFire(void*,void*,int);}
namespace special_reload {static void AfterFire(uintptr_t,uintptr_t,void*,int);}
static void PhysicalUnjamTick(const Frame&);
namespace manual_pistol {
static bool BeforeFire(void*,void*);
static void BeginBoltCasing(void*,void*,int);
static void AfterFire(void*,void*,int);
}
static void PumpFeedback();
static bool MapHandHoldIsCurrent(const Frame& f) {
    const auto now=GetTickCount64();
    return f.map && !f.twoHand && f.headValid && f.source.focused && f.source.sequence
        && now>=f.source.receivedMs && now-f.source.receivedMs<=fc2vr::authority::MaxAgeMs
        && controls::MapPresentation() && !controls::MonocularOut() && !controls::VehicleMode()
        && !controls::MenuControls() && !controls::LoadingControls() && !controls::CinematicControls();
}
static float PresentationBodyYaw(const Frame& frame);
void SubmitFrame(const Frame& f) {
    if (!g_csInit) return;
    if(freecam::Active()) {
        Lock();g_frame={};g_shotValid=false;g_rayTick=g_scopeTick=0;Unlock();
        return;
    }
    // Fit the shoulders and both wrists from the same tracked sample. The
    // worker can subsequently observe a newer native yaw during body transport.
    const bool visualHeading=f.valid && f.bodyHeadingValid && f.headAuthority && f.bodyYaw.onFoot && !f.bonePubSeat;
    const float heading=visualHeading ? PresentationBodyYaw(f) : f.transferredBodyYaw;
    Lock();
    g_frame=f;g_frame.presentationBodyYaw=heading;g_frame.hasPresentationBodyYaw=visualHeading;
    Unlock();
    if(!freecam::BlocksGameplay()) PumpSubmitFrame(f);
    if (!f.valid || !(f.handAuthority || f.handSynth)) { Lock(); g_shotValid = false; g_rayTick = 0; g_scopeTick = 0; Unlock(); }
    // Learn how the Camera bone's axes map onto the game camera's rows (right, forward, up) once both are known.
    if (!g_permOk && f.valid && g_camBoneSeq > 30) {
        float B[3][3]; Lock(); memcpy(B, g_camBoneRot, sizeof B); Unlock();
        float P[3][3]; bool ok = true;
        for (int i = 0; i < 3; ++i) for (int k = 0; k < 3; ++k) { P[i][k] = Dot3(f.camRows[i], B[k]); }
        for (int i = 0; i < 3; ++i) { int big = 0; for (int k = 0; k < 3; ++k) if (fabsf(P[i][k]) > 0.97f) ++big; if (big != 1) ok = false; }
        static int tries = 0;
        if (ok) {
            for (int i = 0; i < 3; ++i) for (int k = 0; k < 3; ++k) g_perm[i][k] = fabsf(P[i][k]) > 0.97f ? (P[i][k] > 0 ? 1.0f : -1.0f) : 0.0f;
            g_permOk = true;
            LOG("arms: camera bone axes -> camera rows: [%g %g %g] [%g %g %g] [%g %g %g]", g_perm[0][0], g_perm[0][1], g_perm[0][2],
                g_perm[1][0], g_perm[1][1], g_perm[1][2], g_perm[2][0], g_perm[2][1], g_perm[2][2]);
        } else if (++tries % 900 == 1) {
            LOG("arms: camera bone vs camera rows not aligned yet: [%.2f %.2f %.2f] [%.2f %.2f %.2f] [%.2f %.2f %.2f]",
                P[0][0], P[0][1], P[0][2], P[1][0], P[1][1], P[1][2], P[2][0], P[2][1], P[2][2]);
        }
    }
}


static void HandInteract(uint8_t* pawn, uint8_t* pd);
static void DriverSidearmTick(void* localPawn,bool allowed);
static bool WalkingAllowed();
struct LegGroundRequest {
    uintptr_t owner=0; uint64_t generation=0; double seconds=0;
    fc2vr::tracking::Vec3 sole[2]{};
};
struct LegGroundSample {
    uintptr_t owner=0; uint64_t generation=0; double seconds=0;
    fc2vr::walking::Ground ground[2];
};
static LegGroundRequest g_legRequest;
static LegGroundSample g_legGround;
static void UpdateLegGround();
// ---------------------------------------------------------------- player skeleton discovery (camera component update)
typedef void (__fastcall *CamUpdate_t)(void* self, void* edx, uint32_t a1, uint32_t a2);   // thiscall, ret 8
static CamUpdate_t o_CamUpdate = nullptr;
typedef void* (__fastcall *GetPawn_t)(void* comp);
typedef void* (__fastcall *GetSkel_t)(void* gfx, void* edx);

// GOG camera kick observation only. The native getters return their caller's
// output buffer unchanged; never zero their output or the weapon's state.
// Their orientation-update consumer also changes native entity orientation,
// so it is not a proven place to suppress a presentation-only kick.
static thread_local uint8_t* g_cameraKickContext=nullptr;
static volatile LONG g_cameraKickTraceOn=0;
static CameraKickTrace g_cameraKickTrace;
static uint64_t g_shotSequence=0;static double g_shotTimeMs=0; // protected by g_cs
typedef float* (__fastcall *KickGetter_t)(void*,void*,float*);
static KickGetter_t o_KickNormal=nullptr,o_KickSight=nullptr;
void SetCameraKickTrace(bool enabled) { InterlockedExchange(&g_cameraKickTraceOn,enabled?1:0); }
CameraKickTrace ReadCameraKickTrace() {
    if(!g_csInit) return {};
    Lock();const auto result=g_cameraKickTrace;Unlock();return result;
}
static void ObserveCameraKick(uintptr_t caller,void* weapon,const float* result,bool sighted) {
    const uintptr_t expected=gameaddr::LocalAddress(g_base,sighted?0x10686114:0x10686130);
    if(!g_cameraKickContext || caller!=expected || !result) return;
    if(IsBadReadPtr(g_cameraKickContext+0xC4,12) || IsBadReadPtr(result,12)) return;
    CameraKickTrace sample;
    sample.timeMs=QpcSec()*1000;sample.component=(uintptr_t)g_cameraKickContext;sample.weapon=(uintptr_t)weapon;
    sample.sighted=sighted;memcpy(sample.base,g_cameraKickContext+0xC4,12);memcpy(sample.kick,result,12);
    for(int i=0;i<3;++i) if(!std::isfinite(sample.base[i]) || !std::isfinite(sample.kick[i])) return;
    Lock();sample.sequence=g_cameraKickTrace.sequence+1;g_cameraKickTrace=sample;Unlock();
}
static float* __fastcall Hook_KickNormal(void* weapon,void* edx,float* out) {
    const uintptr_t caller=(uintptr_t)__builtin_return_address(0);
    float* result=o_KickNormal(weapon,edx,out);
    ObserveCameraKick(caller,weapon,result,false);return result;
}
static float* __fastcall Hook_KickSight(void* weapon,void* edx,float* out) {
    const uintptr_t caller=(uintptr_t)__builtin_return_address(0);
    float* result=o_KickSight(weapon,edx,out);
    ObserveCameraKick(caller,weapon,result,true);return result;
}
static bool InstallCameraKickTrace(PatchFn patch) {
    if(!g_c.cameraKickTrace || !gameaddr::Verified()) return false;
    auto va=[](uintptr_t address) { return gameaddr::LocalAddress(g_base,uint32_t(address)); };
    static const uint8_t normal[]={0x8b,0x49,0x24,0x8b,0x44,0x24,0x04,0xd9,0x41,0x6c,0x83,0xc1,0x6c,0xd9,0x18,
        0xd9,0x41,0x04,0xd9,0x58,0x04,0xd9,0x41,0x08,0xd9,0x58,0x08,0xc2,0x04,0x00};
    uint8_t sight[sizeof normal];memcpy(sight,normal,sizeof sight);sight[9]=sight[12]=0x78;
    static const uint8_t context[]={0x8b,0xf9,0x8d,0x5f,0xfc,0x8b,0xcb,0xe8,0xc5,0xf7,0xff,0xff};
    static const uint8_t additive[]={0xf3,0x0f,0x10,0x86,0xc4,0,0,0,0xf3,0x0f,0x58,0xc1,
        0xf3,0x0f,0x10,0x8e,0xc8,0,0,0,0xf3,0x0f,0x58,0xca,0xf3,0x0f,0x10,0x96,0xcc,0,0,0};
    auto calls=[&](uintptr_t site,uintptr_t target) {
        const uint8_t* code=(const uint8_t*)va(site);
        return code[0]==0xe8 && va(site)+5+*(const int32_t*)(code+1)==va(target);
    };
    if(!gameaddr::LocalMatch(g_base,0x1012E5E0 - 0x10000000,normal,sizeof normal) || !gameaddr::LocalMatch(g_base,0x1012E620 - 0x10000000,sight,sizeof sight)
        || !gameaddr::LocalMatch(g_base,0x106862DF - 0x10000000,context,sizeof context) || !gameaddr::LocalMatch(g_base,0x10686149 - 0x10000000,additive,sizeof additive)
        || !calls(0x1068612B,0x1012E5E0) || !calls(0x1068610F,0x1012E620) || !calls(0x106862FB,0x106860D0)) return false;
    const bool normalOk=patch(va(0x1012E5E0),normal,7,(void*)&Hook_KickNormal,(void**)&o_KickNormal);
    const bool sightOk=patch(va(0x1012E620),sight,7,(void*)&Hook_KickSight,(void**)&o_KickSight);
    LOG("onfoot-13: camera kick observation normal=%d sighted=%d (native values unchanged)",normalOk,sightOk);
    SetCameraKickTrace(normalOk || sightOk);return normalOk && sightOk;
}
// CGraphicKit::SetRenderInNearZViewPort(mask, enabled). Use the native setter:
// it changes both pass flags and copy-on-write render instances. Merely changing
// projection/depth state in the foreground pass cannot give correct occlusion.
typedef void (__fastcall *NearViewport_t)(void*, void*, uint32_t, uint32_t);
static NearViewport_t g_nearViewport = nullptr;
static uintptr_t g_worldBodyVtable = 0;
static std::atomic<ULONGLONG> g_fitRoomSpawn{0};
static bool InitWorldBodyOcclusion() {
    if (!gameaddr::Verified()) return false;
    auto va=[](uintptr_t address) { return gameaddr::LocalAddress(g_base,uint32_t(address)); };
    static const uint8_t setter[]={0x80,0x7c,0x24,0x08,0x00,0x56,0x8b,0xf1,0x74,0x1e,
        0x8b,0x8e,0x30,0x01,0,0,0x8b,0x44,0x24,0x08,0x09,0x86,0x2c,0x01};
    static const uint8_t getter[]={0x56,0x8b,0xf1,0x8a,0x46,0x3d,0xa8,0x01,0x75,0x09,
        0xa8,0x02,0x74,0x05,0xe8,0xbd,0xeb,0xff,0xff,0x8d,0x46,0x40,0x85,0xc0};
    const uintptr_t vt=va(0x10DE9180);
    if (*(uintptr_t*)(vt+0x78)!=va(0x1050F650) || *(uintptr_t*)(vt+0x98)!=va(0x1050D290)
        || !gameaddr::LocalMatch(g_base,0x1050D290 - 0x10000000,setter,sizeof setter)
        || !gameaddr::LocalMatch(g_base,0x1050F650 - 0x10000000,getter,sizeof getter)
        || memcmp((void*)va(0x1050D2F1),"\xc2\x08\x00",3)) return false;
    g_worldBodyVtable=vt; g_nearViewport=(NearViewport_t)va(0x1050D290); return true;
}
static std::atomic<uintptr_t> g_worldDepthBody{0};
bool FitBodyHasWorldDepth(uintptr_t graphics) {
    return graphics && g_worldDepthBody.load()==graphics;
}
static bool WorldBodyOcclusion(uint8_t* gfx,uint8_t* skel,const char* part) {
    // Called only from the local player's camera/equipment update, never a draw
    // hook or the skeleton worker. Other characters and world models are untouched.
    if ((!g_c.worldBodyOcclusion && !g_fitRoomSpawn.load()) || !g_nearViewport || !gfx || !skel || IsBadReadPtr(gfx,0x134)) return false;
    if (*(uintptr_t*)gfx!=g_worldBodyVtable || skel!=gfx+0xE0) {
        static unsigned skipped=0;
        if (skipped++<4) LOG("world body: unsupported %s gfx=%p vtable=%p skel=%p",part,gfx,*(void**)gfx,skel);
        return false;
    }
    const uint32_t mask=*(uint32_t*)(gfx+0x12C);
    if (!mask) return true;
    g_nearViewport(gfx,nullptr,mask,0);
    static unsigned changed=0;
    if (changed++<12) LOG("world body: %s gfx=%p near mask %08x -> %08x flags=%08x",part,gfx,mask,
        *(uint32_t*)(gfx+0x12C),*(uint32_t*)(gfx+0x130));
    return *(uint32_t*)(gfx+0x12C)==0;
}
#include "arms_gadget_depth.inl"
#include "arms_owner.inl"
#include "arms_swimming.inl"
static void UpdateTurretExitBody(uint8_t* playerHandle);
static void __fastcall Hook_CamUpdate(void* self, void* edx, uint32_t a1, uint32_t a2) {
    // A pending toggle already blocks new ticks. Publish readiness only between
    // complete camera/interaction ticks, never halfway through a native action.
    struct GameTickLease {
        bool enabled=freecam::Enabled();
        bool published=false;
        GameTickLease() {if(enabled) ++g_freecamGameTick;}
        ~GameTickLease() {
            if(!enabled) return;
            if(!published) {
                AcquireSRWLockExclusive(&g_freecamReadinessLock);
                g_freecamReadiness.Retire(g_loadingEpoch.load());
                ReleaseSRWLockExclusive(&g_freecamReadinessLock);
            }
            --g_freecamGameTick;
        }
    } gameTick;
    uint8_t* previousKickContext=g_cameraKickContext;
    g_cameraKickContext=InterlockedCompareExchange(&g_cameraKickTraceOn,0,0) ? (uint8_t*)self-4 : nullptr;
    o_CamUpdate(self, edx, a1, a2);
    g_cameraKickContext=previousKickContext;
    void* pawn = ((GetPawn_t)A(0x106933E0))((uint8_t*)self - 4);
    if (!pawn) {DriverSidearmTick(nullptr,false);controls::PublishPlayerVehicle(nullptr,false);cockpit_wheel::Tick(nullptr);UpdateTurretExitBody(nullptr);return;}
    uint8_t* pd = *(uint8_t**)((uint8_t*)pawn + 0x10);
    if (!pd) {DriverSidearmTick(nullptr,false);controls::PublishPlayerVehicle(nullptr,false);cockpit_wheel::Tick(nullptr);UpdateTurretExitBody(nullptr);return;}
    auto playerHandle=*(uint8_t**)((uint8_t*)pawn+8);
    auto playerEntity=playerHandle && !IsBadReadPtr(playerHandle,16)?*(uint8_t**)(playerHandle+12):nullptr;
    const bool interactionReady=InteractionOwnerTick((uint8_t*)pawn,playerEntity) && !controls::LoadingControls();
    const bool gameplayBlocked=freecam::BlocksGameplay();
    DriverSidearmTick(pawn,interactionReady && !gameplayBlocked && !g_fitRoomSpawn.load());
    controls::PublishPlayerVehicle(pawn,interactionReady && !gameplayBlocked && !g_fitRoomSpawn.load());
    cockpit_wheel::Tick(interactionReady && !gameplayBlocked && !g_fitRoomSpawn.load()?pawn:nullptr);
    bool suppressDraw=!gameplayBlocked && !interactionReady && playerEntity && !LoadingTransition() && !controls::LoadingControls()
        && ReconcileTransitionHolster(playerEntity,0);
    if(interactionReady) {
        using fc2vr::swimming::Mode;
        const auto mode=NativeSwimMode(pd);
        const bool landed=mode==Mode::Land && g_swimMode.load()!=Mode::Land;
        const uint64_t shoreUntil=landed?GetTickCount64()+fc2vr::holsters::DrawGuard::HandoffMs:0;
        if(landed || mode!=Mode::Land) g_swimShoreUntil=shoreUntil;
        PublishSwimMode(mode);
        if(!gameplayBlocked) {
            suppressDraw=ReconcileTransitionHolster(playerEntity,shoreUntil);
            if(!Swimming()) BodyYawTick((uint8_t*)pawn,pd);
            if(mode==Mode::Land) controls::ApplyBriefingCrouch(pawn,pd);
        }
    }
    UpdateTurretExitBody(playerHandle);
    uint8_t* helper = pd + 4;
    uint8_t* gfx = *(uint8_t**)(helper + 8);
    if (!gfx || !*(void**)(helper + 4)) return;
    void** vt = *(void***)gfx;
    uint8_t* skel = (uint8_t*)((GetSkel_t)vt[0x78 / 4])(gfx, nullptr);
    if (!skel) return;
    g_worldDepthBody.store(WorldBodyOcclusion(gfx,skel,"body") ? uintptr_t(gfx) : 0);
    for (int i = 0; i < 21; ++i) g_slot[i] = *(int*)(helper + 0x10 + i * 4);
    InterlockedIncrement(&g_pd.camUpd);
    if(interactionReady) {
        HandInteract((uint8_t*)pawn, pd);
        gameTick.published=true;
    }
    // A queued draw can reach the wrist before the first tracking pose. The
    // camera helper already supplies the native rig and its current owner.
    if(!gameplayBlocked && ((suppressDraw && GadgetEntity(gfx)==playerEntity)
        || (interactionReady && skel==g_playerSkel && gfx==g_playerGfx && g_camBoneSeq>0))) UpdateStowedWeapons(pd,gfx,skel,suppressDraw);
    static fc2vr::SettingLease<float,3> idleTimers;
    if(!IsBadWritePtr(pd+0x4B4,12)) {
        float* timers=(float*)(pd+0x4B4);
        if(std::isfinite(timers[0]) && std::isfinite(timers[1]) && std::isfinite(timers[2]))
            idleTimers.Apply(reinterpret_cast<uintptr_t>(pd),timers,true,{0,0,0});
    }
    if (skel != g_playerSkel) LOG("arms: player skeleton %p (gfx %p), %d bones; Camera=%d RHand=%d RClav=%d LClav=%d LHand=%d",
                                  skel, gfx, *(int*)(skel + 0x2C), g_slot[0], g_slot[12], g_slot[15], g_slot[19], g_slot[20]);
    g_playerGfx = gfx; g_playerSkel = skel;
    UpdateGadgetDepth();
    UpdateLegGround();
}

// ---------------------------------------------------------------- arm re-pose
static int g_follow[512];   // non-arm helper bone -> arm bone it sits on (or -1)
static M4 g_folAnim[512];   // helper bones as animated this frame, in world (held during reloads)
static int g_chestBone=-1,g_headRootBone=-1;
static fc2vr::shoulder::CollarMask g_collar;
struct GearSample {
    fc2vr::presentation::Matrix chest{};
    fc2vr::tracking::BodyOwner owner{};
    fc2vr::authority::Stamp source{};
    uint64_t roomEpoch=0;
    uintptr_t driverSeat=0;
};
static GearSample g_gearSample;
bool ReadBodyGearSpace(const fc2vr::authority::Stamp& input,fc2vr::body_gear::Space& space,uintptr_t driverSeat) {
    if(!g_csInit) return false;
    Lock();
    const auto now=GetTickCount64();
    const auto& s=g_gearSample;
    const auto& f=g_frame;
    const bool sameSeat=driverSeat ? driverSeat==s.driverSeat && driverSeat==controls::DriverSidearmSeat()
        && (!f.nativeView.driverSeat || f.nativeView.driverSeat==driverSeat) : !f.bonePubSeat && !s.driverSeat;
    const bool valid=f.valid && sameSeat && f.roomEpoch==s.roomEpoch && f.worldScale>0
        && f.bodyOwner.Matches(s.owner.skeleton,s.owner.graphics)
        && fc2vr::authority::Fresh(s.source,input,now) && fc2vr::authority::Fresh(f.source,input,now);
    if(valid) space={s.chest,f.game,f.inputReference,f.worldScale,s.owner,s.roomEpoch,f.leftHanded};
    Unlock();
    if(valid && g_c.useDiag) {
        static thread_local uint64_t last=0;
        if(now-last>=500) {
            last=now;
            const auto socket=space.Place(fc2vr::throwing::PouchCenter).world;
            const auto local=space.Local({socket[12],socket[13],socket[14]});
            LOG("vest: grenade LOCAL %.4f %.4f %.4f chest %.4f %.4f %.4f socket %.4f %.4f %.4f",
                local.x,local.y,local.z,space.chest[12],space.chest[13],space.chest[14],socket[12],socket[13],socket[14]);
        }
    }
    return valid;
}
static void BuildMask(uint8_t* skel, Bone* bones, int n) {
    g_chestBone=-1;
    for(int i=0;i<n;++i) if(bones[i].hash==fc2vr::body_gear::ChestKey) {g_chestBone=i;break;}
    g_headRootBone=-1;
    const int camera=g_slot[0], head=camera>=0 && camera<n ? bones[camera].parent : -1;
    if(head>=0 && head<n && bones[head].hash==0x07C159A2) { // Head
        for(int i=0;i<n;++i) if(bones[i].parent==head && bones[i].hash==0xF3AFB70E) { // Head Root
            g_headRootBone=i;break;
        }
    }
    memset(g_armMask, 0, sizeof g_armMask);
    for (int i = 0; i < 512; ++i) g_follow[i] = -1;
    int roots[2] = { g_slot[15], g_slot[19] };
    for (int i = 0; i < n && i < 512; ++i) {
        for (int j = i, guard = 0; j >= 0 && j < n && guard < 64; j = bones[j].parent, ++guard)
            if (j == roots[0] || j == roots[1]) { g_armMask[i] = 1; break; }
    }
    if (g_slot[0] >= 0 && g_slot[0] < 512) g_armMask[g_slot[0]] = 0;   // never move the camera
    g_maskCount = n; g_maskSkel = skel;
    int c = 0; for (int i = 0; i < n && i < 512; ++i) c += g_armMask[i];
    LOG("arms: %d of %d bones belong to the arm chains", c, n);
    // helper bones outside the arm chains that sit on an arm joint (e.g. elbow/sleeve deformers parented to the root)
    for (int i = 0; i < n && i < 512; ++i) {
        if (g_armMask[i] || i == g_slot[0]) continue;
        for (int j = 0; j < n && j < 512; ++j) {
            if (!g_armMask[j]) continue;
            float dx = bones[i].model[12] - bones[j].model[12], dy = bones[i].model[13] - bones[j].model[13], dz = bones[i].model[14] - bones[j].model[14];
            if (dx * dx + dy * dy + dz * dz < 1e-6f) { g_follow[i] = j; LOG("arms: bone %d follows arm bone %d", i, j); break; }
        }
    }
    g_collar.Build(n,g_headRootBone,camera,[&](int i){return bones[i].parent;},
        [](int i){return g_armMask[i] || g_follow[i]>=0;});
}
static void Dump(Bone* bones, int n) {
    LOG("arms: player skeleton bone list (index hash parent model-pos):");
    for (int i = 0; i < n; ++i)
        LOG("  bone %3d %08x parent %3d  %8.3f %8.3f %8.3f%s", i, bones[i].hash, bones[i].parent, bones[i].model[12], bones[i].model[13], bones[i].model[14], g_armMask[i] ? " arm" : "");
}

static float Dist(const float* a, const float* b) { float d[3] = { a[0] - b[0], a[1] - b[1], a[2] - b[2] }; return sqrtf(Dot3(d, d)); }
static M4 Translate(float x, float y, float z) { M4 m{}; m.m[0][0] = m.m[1][1] = m.m[2][2] = m.m[3][3] = 1; m.m[3][0] = x; m.m[3][1] = y; m.m[3][2] = z; return m; }
// rotation by `ang` about unit axis, for row vectors (v' = v * R)
static M4 RotMat(const float* ax, float ang) {
    float c = cosf(ang), s = sinf(ang), t = 1 - c, x = ax[0], y = ax[1], z = ax[2];
    M4 m{}; m.m[3][3] = 1;
    // column-vector matrix R; row-vector form is its transpose
    float R[3][3] = { { t * x * x + c, t * x * y - s * z, t * x * z + s * y },
                      { t * x * y + s * z, t * y * y + c, t * y * z - s * x },
                      { t * x * z - s * y, t * y * z + s * x, t * z * z + c } };
    for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) m.m[i][j] = R[j][i];
    return m;
}
// bone frame `oldM` whose segment ran p0->p1 is turned (shortest arc) to run q0->q1, with its origin moved to q0
static M4 AimSegment(const M4& oldM, const float* p0, const float* p1, const float* q0, const float* q1) {
    float u[3] = { p1[0] - p0[0], p1[1] - p0[1], p1[2] - p0[2] }, v[3] = { q1[0] - q0[0], q1[1] - q0[1], q1[2] - q0[2] };
    Normalize(u); Normalize(v);
    float ax[3] = { u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0] };
    float sn = sqrtf(Dot3(ax, ax)), cs = Dot3(u, v);
    M4 r = oldM;
    if (sn > 1e-6f) {
        for (int k = 0; k < 3; ++k) ax[k] /= sn;
        M4 R = RotMat(ax, atan2f(sn, cs));
        for (int i = 0; i < 3; ++i) { float row[3] = { oldM.m[i][0], oldM.m[i][1], oldM.m[i][2] }, o[3]; XformDir(R, row, o); r.m[i][0] = o[0]; r.m[i][1] = o[1]; r.m[i][2] = o[2]; }
    }
    r.m[3][0] = q0[0]; r.m[3][1] = q0[1]; r.m[3][2] = q0[2];
    return r;
}
// apply D (world, row-vector) to bone `root` and all its descendants
static void SubtreeXform(M4* Bw, Bone* bones, int n, int root, const M4& D) {
    for (int i = 0; i < n && i < 512; ++i) {
        if (!g_armMask[i]) continue;
        for (int j = i, guard = 0; j >= 0 && j < n && guard < 64; j = bones[j].parent, ++guard)
            if (j == root) { Bw[i] = Mul(Bw[i], D); break; }
    }
}

static M4 g_relR, g_relL; static volatile bool g_relHave = false; static bool g_relCached = false;
static volatile ULONGLONG g_onHandSince = 0;   // v234 test 72: the held weapon has hung on the hand by itself since (0 = not now: elsewhere, pinned back by us, none)
static volatile uint32_t g_weaponKey = 0;
static volatile uint32_t g_typeKey = 0;   // v208: the hold key - reticle id + inventory slot + model bone count (the reticle alone is shared by most guns)
static bool g_freeLDirty = false;   // the empty-hands hold was taken again: reload the free left hand pose
static M4 g_prevFinalRh; static bool g_havePrevFinal = false;
// v234 test 75: weapon follows the controller. Per held weapon: its barrel and top axes (weapon entity rows), found from
// the game's own pose of it (the axis nearest the camera's forward / up, never the axis the model is mirrored across -
// the crossbow's limbs), its offset in the hand, and where the game's camera sits relative to it (the sight line).
// Publish only the controller-relative blade line. Reapply to current tracking
// on the simulation thread so a fast swing never uses last frame's world pose.
struct TreeFit { uintptr_t key=0; ULONGLONG tick=0; float local[3]{},dir[3]{}; };
static SRWLOCK treeFitLock=SRWLOCK_INIT;
static TreeFit treeFit;
static bool g_wfActive = false; static M4 g_wfOff; static float g_wfCam[3], g_wfFwd[3], g_wfUp[3], g_wfFwdL[3], g_wfUpL[3];   // ...L: in the gun's frame (test 85)
// v234 test 80: sight calibration (Ctrl+F1) - with the sights lined up on something far away, the eye behind them is on
// the gun's sight line; its place relative to the gun is saved per gun type ([Sights] in fc2vr.ini) and the dot and shots
// start from it
static float g_wfDe[3] = { 1, 0, 0 };
struct SightCal { uint32_t key; float p[3]; bool have; float adj[4]; };   // adj: the gun turned right / up, the dot turned right / up (deg)
static SightCal g_sightCal[32]; static int g_nSightCal = 0;
static char g_ini[MAX_PATH];
static float g_wfAdj[4] = { 0, 0, 0, 0 }; static volatile bool g_calAdjOn = false; static float g_calAdjLive[4] = { 0, 0, 0, 0 };   // v234 test 82: the gun turned right / up (deg)
// The native notebook, pose worker and live alignment panel share the same per-gun cache.
struct SightGuard { SightGuard(){Lock();} ~SightGuard(){Unlock();} };
static fc2vr::alignment::Weapon g_notebookWeapon;
struct SightProfile {uint32_t key;float origin[3],adjust[4];};
static constexpr SightProfile sightProfiles[]={
    {0x3F2A9792u,{-0.5036f,0.1266f,0.0754f},{0.39f,1.61f,0.00f,0.00f}},
    {0x3A634882u,{-0.4006f,-0.0040f,0.4037f},{-5.79f,5.70f,-10.00f,2.22f}},
    {0x70AD3C10u,{-0.5111f,0.2097f,0.1114f},{0.74f,0.51f,0.00f,0.00f}},
    {0x4D786DA0u,{-0.1580f,0.0000f,0.1500f},{0.00f,0.00f,-1.03f,0.35f}},
    {0x1CAEA95Cu,{-0.3259f,0.0000f,0.1500f},{0.00f,0.00f,-0.98f,-0.55f}},
};
static const SightProfile* FindSightProfile(uint32_t key) {
    for(const auto& profile:sightProfiles)if(profile.key==key)return &profile;
    return nullptr;
}
static bool SightCalGet(uint32_t key, float out[3], float adj[4] = nullptr, bool modelSight=false) {
    if (!key || !g_csInit) return false;
    SightGuard guard;
    // Only cache explicit settings. A temporary fallback during a draw
    // must not pin an old factory correction over a valid model sight.
    const auto read=[&](const SightCal& entry) {
        if(entry.have) {
            memcpy(out,entry.p,12);
            if(adj)memcpy(adj,entry.adj,16);
            return true;
        }
        const auto* profile=modelSight ? nullptr : FindSightProfile(key);
        if(profile) {
            memcpy(out,profile->origin,12);
            if(adj)memcpy(adj,profile->adjust,16);
            return true;
        }
        return false;
    };
    for(int i=0;i<g_nSightCal;++i)if(g_sightCal[i].key==key)return read(g_sightCal[i]);
    SightCal c{ key, {}, false, { 0, 0, 0, 0 } };
    char k[16], value[128]{};
    snprintf(k,sizeof k,"S%08X",key);
    if (g_ini[0]) GetPrivateProfileStringA("Sights",k,"",value,sizeof value,g_ini);
    const int fields=sscanf(value,"%f %f %f %f %f %f %f",&c.p[0],&c.p[1],&c.p[2],&c.adj[0],&c.adj[1],&c.adj[2],&c.adj[3]);
    c.have=fields==3 || fields==7;
    for (float v:c.p) c.have=c.have && std::isfinite(v) && fabsf(v)<1;
    for (float v:c.adj) c.have=c.have && std::isfinite(v) && fabsf(v)<=10;
    if (g_nSightCal < 32) g_sightCal[g_nSightCal++]=c;
    if (c.have) { LOG("arms: gun %08x sight line from its calibration %.3f %.3f %.3f, gun turned %.2f right %.2f up, dot %.2f right %.2f up", key, c.p[0], c.p[1], c.p[2], c.adj[0], c.adj[1], c.adj[2], c.adj[3]); }
    return read(c);
}
static bool SightCalPut(uint32_t key, const float p[3], const float adj[4]) {
    if(!key || !g_ini[0] || !g_csInit) return false;
    for(int i=0;i<3;++i) if(!std::isfinite(p[i]) || fabsf(p[i])>=1) return false;
    for(int i=0;i<4;++i) if(!std::isfinite(adj[i]) || fabsf(adj[i])>10) return false;
    SightGuard guard;
    char k[16], value[96];
    snprintf(k,sizeof k,"S%08X",key);
    snprintf(value,sizeof value,"%.4f %.4f %.4f %.2f %.2f %.2f %.2f",p[0],p[1],p[2],adj[0],adj[1],adj[2],adj[3]);
    if(!WritePrivateProfileStringA("Sights",k,value,g_ini)) return false;
    int s = -1; for (int i = 0; i < g_nSightCal; ++i) if (g_sightCal[i].key == key) s = i;
    if (s < 0) s = g_nSightCal < 32 ? g_nSightCal++ : 31;
    g_sightCal[s] = { key, { p[0], p[1], p[2] }, true, { adj[0], adj[1], adj[2], adj[3] } };
    if(g_notebookWeapon.key==key) {
        memcpy(g_notebookWeapon.origin.data(),p,sizeof(float)*3);
        memcpy(g_notebookWeapon.degrees.data(),adj,sizeof(float)*4);
    }
    return true;
}
bool ReadNotebookAlignment(fc2vr::alignment::Weapon& weapon) {
    if(!g_csInit || !g_c.weaponFollow || controls::LoadingControls()) return false;
    SightGuard guard;
    weapon=g_notebookWeapon;
    return weapon.owner && weapon.key;
}
bool SaveNotebookAlignment(const fc2vr::alignment::Weapon& opened,const fc2vr::alignment::Sliders& values) {
    if(!g_csInit || controls::LoadingControls()) return false;
    SightGuard guard;
    auto current=g_notebookWeapon;
    if(!fc2vr::alignment::Apply(opened,values,current)) return false;
    if(current.degrees==g_notebookWeapon.degrees) return true;
    const bool saved=SightCalPut(current.key,current.origin.data(),current.degrees.data());
    if(saved) LOG("notebook: saved weapon alignment %08x",current.key);
    return saved;
}
static std::atomic<bool> g_alignDiscard{false};
static std::atomic<int> g_alignWant{0}, g_alignState{0}; static std::atomic<uint32_t> g_alignKey{0}; static float g_alignAdj[4];   // g_alignWant: 0 off, 1 the gun, 2 the dot
void CancelAlignMode() { g_alignDiscard=true; g_alignWant=0; }
void SetAlignMode(int mode) { if(mode) g_alignDiscard=false; if (!g_alignWant && mode) g_alignState = 0; g_alignWant = mode; static const char* nm[3] = { "off", "turn the gun", "move the dot" }; LOG("arms: weapon alignment: %s", nm[mode < 0 || mode > 2 ? 0 : mode]); }
int AlignStatus(uint32_t* key, float adj[4]) {
    if (!g_csInit) return 0;
    SightGuard guard;
    const int st = g_alignWant ? g_alignState.load() : 0;
    if (key) *key = st ? g_alignKey.load() : uint32_t(g_typeKey);
    if(adj) {
        if(st==2)memcpy(adj,g_alignAdj,16);
        else if(g_notebookWeapon.owner && g_notebookWeapon.owner==EquippedWeapon().owner
            && g_notebookWeapon.key==g_typeKey)memcpy(adj,g_notebookWeapon.degrees.data(),16);
        else { std::fill_n(adj,4,0.f);float c[3];SightCalGet(g_typeKey,c,adj); }
    }
    if (st) return st;
    const auto drawn=EquippedWeapon();
    return (drawn.kind==fc2vr::weapons::Kind::Other && WeaponVisibleForHud() && g_typeKey) ? 3 : 0;
}
static bool g_wfAds = false; static float g_wfAdsDir[3], g_wfAdsUp[3];   // v234 test 78: the sight line measured in the game's aim pose
static int WeaponMirrorAxis(void* sk) {   // the weapon-model axis its bones are mirrored across (-1 = none)
    int nb = (sk && !IsBadReadPtr((uint8_t*)sk + 0x2C, 4)) ? *(int*)((uint8_t*)sk + 0x2C) : 0;
    Bone* bb = (nb > 1 && nb <= 64) ? *(Bone**)((uint8_t*)sk + 0x20) : nullptr;
    if (!bb || IsBadReadPtr(bb, nb * sizeof(Bone))) return -1;
    int votes[3] = { 0, 0, 0 };
    for (int i = 0; i < nb; ++i) for (int j = i + 1; j < nb; ++j) {
        const float* a = bb[i].model + 12; const float* b = bb[j].model + 12;
        for (int ax = 0; ax < 3; ++ax) {
            if (fabsf(a[ax]) < 0.03f || fabsf(a[ax] + b[ax]) > 0.015f) continue;
            bool same = true; for (int k = 0; k < 3; ++k) if (k != ax && fabsf(a[k] - b[k]) > 0.015f) same = false;
            if (same) ++votes[ax];
        }
    }
    int best = 0; for (int ax = 1; ax < 3; ++ax) if (votes[ax] > votes[best]) best = ax;
    return votes[best] >= 2 ? best : -1;
}    // last frame's final right hand (world)
static M4 g_off0; static bool g_haveOff0 = false;               // the weapon's place in the hand when the hold was taken
static M4 g_foreRel[2]; static bool g_haveForeRel[2] = { false, false };   // forearm relative to the hand in a normal hold
static bool g_offBroken = false;                                  // the weapon is not rigid in the hand: correction off
static bool WeaponWorld(void* w, M4& out) {
    if (!w || IsBadReadPtr((uint8_t*)w + 8, 4)) return false;
    uint8_t* wh = *(uint8_t**)((uint8_t*)w + 8); if (!wh || IsBadReadPtr(wh, 16)) return false;
    uint8_t* ent = *(uint8_t**)(wh + 12); if (!ent || IsBadReadPtr(ent + 0x30, 64)) return false;
    memcpy(out.m, ent + 0x30, 64); out.m[0][3] = out.m[1][3] = out.m[2][3] = 0; out.m[3][3] = 1;
    return std::isfinite(out.m[0][0]) && std::isfinite(out.m[3][0]);
}          // current weapon type (HUD reticle name id), from main
static int g_curAxis = -1; static float g_curSign = 1;   // the current weapon type's barrel axis (weapon entity row), -1 = unknown
// g_ini: declared with the sight calibration above
static bool LoadHold(uint32_t key, M4& r, M4& l, int* axis, float* sign) {
    if (!g_ini[0]) return false;
    char k[16], v[1024]; snprintf(k, sizeof k, "H%08X", key);
    GetPrivateProfileStringA("Holds", k, "", v, sizeof v, g_ini);
    float x[32]; int n = 0; const char* p = v;
    while (*p && n < 32) { char* e; float f = strtof(p, &e); if (e == p) break; x[n++] = f; p = e; while (*p == ' ' || *p == ',') ++p; }
    if (n != 32) return false;
    memcpy(r.m, x, 64); memcpy(l.m, x + 16, 64);
    if (axis) { *axis = -1; *sign = 1; snprintf(k, sizeof k, "A%08X", key); char av[8]; GetPrivateProfileStringA("Holds", k, "", av, sizeof av, g_ini);
        if ((av[0] == '+' || av[0] == '-') && av[1] >= 'X' && av[1] <= 'Z') { *sign = av[0] == '+' ? 1.0f : -1.0f; *axis = av[1] - 'X'; } }
    return true;
}
static void SaveHold(uint32_t key, const M4& r, const M4& l, int axis, float sign) {
    if (!g_ini[0]) return;
    char k[16], v[1024]; int o = 0; snprintf(k, sizeof k, "H%08X", key);
    const float* a = &r.m[0][0]; const float* b = &l.m[0][0];
    for (int i = 0; i < 32 && o < (int)sizeof v - 20; ++i) o += snprintf(v + o, sizeof v - o, "%s%.5f", i ? " " : "", i < 16 ? a[i] : b[i - 16]);
    WritePrivateProfileStringA("Holds", k, v, g_ini);
    if (axis >= 0) { char av[8]; snprintf(k, sizeof k, "A%08X", key); snprintf(av, sizeof av, "%c%c", sign > 0 ? '+' : '-', "XYZ"[axis]); WritePrivateProfileStringA("Holds", k, av, g_ini); }
}
#include "arms_map_hand.inl"
static void* volatile g_curWeapon = nullptr;
namespace no_jam {
    static bool Unlimited();
    static void RefillHeld();
    static std::atomic<bool> bypassManual{false};
}
// Publish on the game thread so input and presentation never follow the live profile pointer.
bool UnlimitedLoadedAmmo() { return no_jam::bypassManual.load(std::memory_order_relaxed); }
// Tracking the held model and its attached bolt is independent of the reload and scope preferences.
bool CrossbowPresentationEnabled() { return g_typeKey==0x70ad3c10 && g_c.weaponFollow && g_curWeapon; }
static fc2vr::weapons::Identity g_equippedWeapon;
static std::atomic<uintptr_t> meleeOwner{0};
static struct WeaponRecoil {
    fc2vr::recoil::Pulse pulse;
    uintptr_t weapon=0, pawn=0;
    uint64_t room=0;
    fc2vr::authority::Stamp source;
    uint32_t fuelController=0;
    int fuel=-1;
    double fuelAt=0;
} g_weaponRecoil; // protected by g_cs
namespace ied { static void Depth(uintptr_t owner); }
static uintptr_t g_iedStrategy=0;
static int g_iedMode=-1;
static void ReadEquippedWeapon(uint8_t* pd) {
    typedef void* (__fastcall *CurWeap_t)(void* inv);
    void* weapon=((CurWeap_t)A(0x10127DA0))(pd+0x4F0);
    auto read=[](uintptr_t address,uintptr_t& value) {
        if (!address || IsBadReadPtr((void*)address,sizeof(uintptr_t))) return false;
        value=*(const uintptr_t*)address; return true;
    };
    static const uintptr_t iedVtable=gameaddr::LocalAddress(g_base,0x10d9f810);
    uintptr_t iedStrategy=0;
    auto identity=fc2vr::weapons::Inspect((uintptr_t)weapon,A(0x10E21DE0),iedVtable,read,&iedStrategy);
    uintptr_t mode=0;
    const int iedMode=iedStrategy && read(iedStrategy+0x60,mode) && mode<=1 ? int(mode) : -1;
    Lock();
    const bool changed=g_equippedWeapon.owner!=identity.owner || g_equippedWeapon.kind!=identity.kind;
    const bool modeChanged=iedMode!=g_iedMode;
    g_iedMode=iedMode; g_iedStrategy=iedStrategy;
    if(!controls::MenuControls() && (g_notebookWeapon.owner!=uintptr_t(weapon) || !WeaponVisibleForHud()
        || !controls::HandPresentationControls() || controls::MapOpen() || controls::PhoneOut()
        || identity.kind!=fc2vr::weapons::Kind::Other)) g_notebookWeapon={};
    if(g_curWeapon!=weapon) {
        g_typeKey=0; // never expose the preceding weapon's hold key with a new owner
        g_weaponRecoil={};
    }
    meleeOwner=identity.MeleeFor(uintptr_t(weapon)) ? uintptr_t(weapon) : 0;
    g_equippedWeapon=identity; g_curWeapon=weapon; Unlock();
    if (g_diagLog && iedStrategy) {
        // Count the game's placed entities. A successful use consumes or clears that list.
        static uintptr_t lastPlaced=UINTPTR_MAX;
        uintptr_t placed=0,readyLow=0,readyHigh=0;
        if (read(iedStrategy+0x58,placed) && (changed || modeChanged || placed!=lastPlaced)) {
            const bool ready=read(iedStrategy+0x68,readyLow) && read(iedStrategy+0x6c,readyHigh)
                && (readyLow!=UINT32_MAX || readyHigh!=UINT32_MAX);
            DLOG("IED equipment: weapon=%p mode=%d placed=%u ready=%d",weapon,iedMode,unsigned(placed),int(ready));
            lastPlaced=placed;
        }
    }
    if (changed) LOG("equipped weapon: %p kind=%d (native strategy)",weapon,(int)identity.kind);
}
// Capture-only, explicit binary fields; no native pointers are dereferenced on
// the render thread. N=player before VR posing; W=held model on game thread.
static void CaptureRig(char kind,uint8_t* skel,uint8_t* gfx,uint64_t bodySequence,const Frame* frame=nullptr) {
    if (!g_captureActive || !g_captureActive() || !g_captureRecord || !skel || !gfx) return;
    if (IsBadReadPtr(skel+0x20,16) || IsBadReadPtr(gfx+0x170,64)) return;
    const int n=*(int*)(skel+0x2C); const Bone* bones=*(Bone**)(skel+0x20);
    if (n<=0 || n>512 || !bones || IsBadReadPtr(bones,n*sizeof(Bone))) return;
    const uint32_t header[12]={1,GetCurrentThreadId(),(uint32_t)(uintptr_t)skel,(uint32_t)(uintptr_t)gfx,
        (uint32_t)n,(uint32_t)g_slot[0],(uint32_t)g_slot[12],(uint32_t)g_slot[20],
        (uint32_t)(uintptr_t)g_curWeapon,g_typeKey,(uint32_t)g_curAxis,g_relHave ? 1u : 0u};
    std::string data; data.reserve(512+n*136);
    auto add=[&](const void* p,size_t bytes) { data.append((const char*)p,bytes); };
    const double time=QpcSec()*1000; const uint64_t sequence=frame ? frame->frameSequence : 0, anchor=frame ? frame->bonePubSequence : 0;
    add(header,sizeof header); add(&time,8); add(&bodySequence,8); add(&sequence,8); add(&anchor,8);
    add(gfx+0x170,64); add(g_perm,sizeof g_perm);
    M4 r{},l{}; if (g_relHave) { r=g_relR; l=g_relL; } add(r.m,64); add(l.m,64);
    float pose[40]={};
    if (frame && frame->valid) {
        Put3(pose,frame->game.P); Put3(pose+3,frame->game.R); Put3(pose+6,frame->game.U); Put3(pose+9,frame->game.F);
        if (frame->handValid) { memcpy(pose+12,frame->aimR,12); memcpy(pose+15,frame->aimU,12); memcpy(pose+18,frame->aimB,12); memcpy(pose+21,frame->aimO,12); memcpy(pose+24,frame->gripO,12); }
        if (frame->headValid) { memcpy(pose+27,frame->headO,12); memcpy(pose+30,frame->headF,12); }
        if (frame->leftValid) memcpy(pose+33,frame->lgripO,12);
        if (frame->bonePubValid) memcpy(pose+36,frame->bonePub,12);
        pose[39]=(float)((frame->handValid?1:0)|(frame->headValid?2:0)|(frame->leftValid?4:0)|(frame->bonePubRoot?8:0)
            |(frame->runtimePalm[0]?16:0)|(frame->runtimePalm[1]?32:0));
    }
    add(pose,sizeof pose);
    for (int i=0;i<n;++i) { add(&bones[i].hash,4); add(&bones[i].parent,4); add(bones[i].local,64); add(bones[i].model,64); }
    g_captureRecord(kind,data.data(),(uint32_t)data.size());
    if (kind=='W' && !IsBadReadPtr(gfx+8,4)) {
        uint8_t* handle=*(uint8_t**)(gfx+8);
        uint8_t* ent=handle && !IsBadReadPtr(handle,16) ? *(uint8_t**)(handle+12) : nullptr;
        uint8_t* at=ent && !IsBadReadPtr(ent+0x30,0x4C) ? *(uint8_t**)(ent+0x78) : nullptr;
        if (at && !IsBadReadPtr(at+0x1C,4) && !IsBadReadPtr(at+0x80,64)) {
            const uint32_t ah[6]={1,GetCurrentThreadId(),(uint32_t)(uintptr_t)ent,(uint32_t)*(int*)(at+0x1C),
                (uint32_t)(uintptr_t)g_curWeapon,g_typeKey};
            data.clear(); add(ah,sizeof ah); add(&time,8); add(at+0x80,64); add(ent+0x30,64); add(gfx+0x170,64);
            g_captureRecord('A',data.data(),(uint32_t)data.size());
        }
    }
}
static bool ShotCurrent(const fc2vr::authority::Stamp& source, void* weapon) {
    return fc2vr::authority::SameOwner(weapon,g_curWeapon) && (xr::InputCurrent(source,1) || (g_shotSynth && xr::InputCurrent(source,-1)));
}
static bool ReloadActive();
static bool ApplyAdsAimLocked(float o[3],float d[3]) {
    using namespace fc2vr::tracking;
    if(!optic_trials::Stabilization())return false;
    const auto& a=g_adsAim;const auto now=GetTickCount64();
    const bool sameContext=a.source.sequence>=g_shotSource.sequence
        ?fc2vr::authority::SameContext(g_shotSource,a.source,1):fc2vr::authority::SameContext(a.source,g_shotSource,1);
    if(a.generation!=optic_trials::CorrectionGeneration() || (!a.stock || !optic_trials::Gunstock()) || !controls::SightsUp() || ReloadActive() || !a.at || now<a.at || now-a.at>fc2vr::authority::MaxAgeMs
        || a.weapon!=g_shotWeapon || !sameContext
        || (a.stock && (!g_frame.twoHand || !xr::InputCurrent(a.source,0)))
        || !xr::InputCurrent(a.source,1))return false;
    const auto rotate=[&](Vec3 value) {
        const auto v=a.displayed.Direction(a.gameplay.ReferenceDirection(value));
        const auto& m=a.rotation;
        Vec3 result{v.x*m[0]+v.y*m[4]+v.z*m[8],v.x*m[1]+v.y*m[5]+v.z*m[9],v.x*m[2]+v.y*m[6]+v.z*m[10]};
        return a.gameplay.Direction(a.displayed.ReferenceDirection(result));
    };
    Put3(o,Add(Add(a.pivot,rotate(Subtract(Read3(o),a.pivot))),a.shift));Put3(d,rotate(Read3(d)));
    return true;
}
static bool ReadAim(float o[3], float d[3], float* cameraForward = nullptr,
                    fc2vr::presentation::ScopeRay* opticalRay = nullptr) {
    if(opticalRay)*opticalRay={};
    fc2vr::authority::Stamp shotSource,scopeSource; void* shotWeapon; void* scopeWeapon;
    float scopeO[3],scopeD[3]; bool valid,scope,keepOrigin;
    Lock(); valid = g_shotValid; shotSource = g_shotSource; shotWeapon = g_shotWeapon;
    memcpy(o,g_shotO,12); memcpy(d,g_shotF,12); if (cameraForward) memcpy(cameraForward,g_camFwdNow,12);
    ApplyAdsAimLocked(o,d);
    keepOrigin=g_scopeKeepsShotOrigin;
    scope = g_scopeTick && GetTickCount()-g_scopeTick < (keepOrigin ? fc2vr::authority::MaxAgeMs : 200)
        && (!keepOrigin || physical_scope_native::Enabled());
    scopeSource = g_scopeSource; scopeWeapon = g_scopeWeapon; memcpy(scopeO,g_scopeO,12); memcpy(scopeD,g_scopeD,12); Unlock();
    if (!valid || !ShotCurrent(shotSource,shotWeapon)) return false;
    if (scope && scopeWeapon == shotWeapon && ShotCurrent(scopeSource,scopeWeapon)) {
        if(!keepOrigin)memcpy(o,scopeO,12);
        else if(opticalRay)*opticalRay={Read3(scopeO),Read3(scopeD)};
        memcpy(d,scopeD,12);
    }
    return true;
}
static bool ReadGustafAim(float muzzle[3],float bore[3],bool& trackedBore,
                          fc2vr::presentation::ScopeRay& reticle,bool& scoped) {
    fc2vr::authority::Stamp shotSource,scopeSource;
    void *shotWeapon,*scopeWeapon;
    Lock();
    const auto now=GetTickCount();
    const bool valid=g_shotValid;
    shotSource=g_shotSource;shotWeapon=g_shotWeapon;
    trackedBore=g_gustafBoreValid && g_rayTick && now-g_rayTick<fc2vr::authority::MaxAgeMs;
    if(trackedBore) {memcpy(muzzle,g_shotO,12);memcpy(bore,g_shotF,12);}
    scoped=g_scopeTick && now-g_scopeTick<fc2vr::authority::MaxAgeMs;
    const bool physical=g_scopeKeepsShotOrigin;
    reticle=g_displayedScope;scopeSource=g_scopeSource;scopeWeapon=g_scopeWeapon;
    Unlock();
    scoped=scoped && scopeWeapon==shotWeapon && (physical || controls::SightsUp()) && ShotCurrent(scopeSource,scopeWeapon);
    return valid && ShotCurrent(shotSource,shotWeapon);
}
static bool ReadCrossbowAim(float muzzle[3],float bore[3],fc2vr::presentation::ScopeRay& sight,bool& scoped) {
    Lock();
    const auto source=g_shotSource,scopeSource=g_scopeSource;
    auto* weapon=g_shotWeapon;auto* scopeWeapon=g_scopeWeapon;
    const bool valid=g_shotValid && g_crossbowBoreValid && g_typeKey==0x70ad3c10;
    if(!valid) { Unlock();return false; }
    memcpy(muzzle,g_shotO,12);memcpy(bore,g_shotF,12);
    ApplyAdsAimLocked(muzzle,bore);
    scoped=g_scopeKeepsShotOrigin && g_scopeTick && GetTickCount()-g_scopeTick<fc2vr::authority::MaxAgeMs;
    sight={Read3(g_scopeO),Read3(g_scopeD)};
    const bool authored=g_crossbowSightValid;auto authoredSight=g_crossbowSight;
    float authoredO[3],authoredD[3];Put3(authoredO,authoredSight.origin);Put3(authoredD,authoredSight.direction);
    ApplyAdsAimLocked(authoredO,authoredD);authoredSight={Read3(authoredO),Read3(authoredD)};
    Unlock();
    scoped=scoped && scopeWeapon==weapon && ShotCurrent(scopeSource,scopeWeapon);
    if(!scoped && authored && controls::SightsUp()){sight=authoredSight;scoped=true;}
    return valid && ShotCurrent(source,weapon);
}
// ---- diagnostic (phone calls and other special controls): which skeletons are animated, does the arm code run
// small extra skeletons (phone, map, watch models...): log when one appears or goes away, always (a few lines)
struct SmallSkel { void* p; int n; ULONGLONG seen; bool live; };
static SmallSkel g_small[12];
static void SmallSkelTick(uint8_t* skel) {
    if (!skel || skel == g_playerSkel || IsBadReadPtr(skel + 0x2C, 4)) return;
    int n = *(int*)(skel + 0x2C); if (n <= 0 || n >= 40) return;
    ULONGLONG t = GetTickCount64();
    for (auto& s : g_small) if (s.p == skel) { if (!s.live) { s.live = true; LOG("skeleton %p (%d bones) appeared (weapon %p, phone %d, normal controls %d)", skel, n, g_curWeapon, controls::PhoneOut(), controls::NormalControls()); } s.seen = t; return; }
    for (auto& s : g_small) if (!s.p || (!s.live && t - s.seen > 60000)) { s = { skel, n, t, true }; LOG("skeleton %p (%d bones) appeared (weapon %p, phone %d, normal controls %d)", skel, n, g_curWeapon, controls::PhoneOut(), controls::NormalControls()); return; }
}
static void SmallSkelSweep() {
    static ULONGLONG last = 0; ULONGLONG t = GetTickCount64(); if (t - last < 500) return; last = t;
    for (auto& s : g_small) if (s.p && s.live && t - s.seen > 500) { s.live = false; LOG("skeleton %p (%d bones) gone", s.p, s.n); }
}
static void DiagSkel(uint8_t* skel) {
    SmallSkelTick(skel);
    InterlockedIncrement(&g_pd.calls);
    if (skel == g_playerSkel) { InterlockedIncrement(&g_pd.player); return; }
    for (int i = 0; i < 4; ++i) {
        if (g_pd.other[i] == skel) { InterlockedIncrement(&g_pd.otherCalls[i]); return; }
        if (!g_pd.other[i]) { g_pd.other[i] = skel; g_pd.otherN[i] = skel && !IsBadReadPtr(skel + 0x2C, 4) ? *(int*)(skel + 0x2C) : -1; g_pd.otherCalls[i] = 1; return; }
    }
}
static void PhoneDiagReport() {
    static ULONGLONG last = 0; static bool wasSpecial = false; ULONGLONG t = GetTickCount64();
    bool special = !controls::NormalControls();
    if (special != wasSpecial) { wasSpecial = special; LOG("phone diag: special controls %s", special ? "ON (phone / map / cut scene)" : "off"); g_pd = PhoneDiag{}; last = t; return; }
    if (!special || t - last < 1000) return;
    last = t;
    LOG("phone diag 1s: skeleton updates %ld (player %ld, arms applied %ld, no frame %ld, no hand %ld), camera/hand updates %ld, player skel %p",
        g_pd.calls, g_pd.player, g_pd.applied, g_pd.noFrame, g_pd.noHand, g_pd.camUpd, g_playerSkel);
    for (int i = 0; i < 4; ++i) if (g_pd.other[i]) LOG("phone diag:   other skeleton %p (%d bones) updated %ld times", g_pd.other[i], g_pd.otherN[i], g_pd.otherCalls[i]);
    g_pd = PhoneDiag{};
}
static volatile bool g_reloadOn = false; static volatile LONG g_reloadClip = -1; static volatile DWORD g_reloadEndAt = 0;
static bool g_jamSupported=false;
static bool WeaponPresentationAllowed() {
    const bool driver=controls::DrivingSidearm();
    return !freecam::Active() && !LoadingTransition() && (controls::NormalControls() || driver)
        && !controls::MenuControls() && !controls::LoadingControls() && (!controls::VehicleMode() || driver)
        && !controls::MountedWeapon() && !controls::MapOpen() && !controls::PhoneOut();
}
static bool WeaponAttachmentAllowed() {
    // A genuine release relinquishes presentation immediately. Lost input is
    // not a release; native put-away remains the inventory authority.
    return WeaponPresentationAllowed()
        && !controls::MortarControls()
        && controls::WeaponHoldIntent()!=int(fc2vr::holsters::Intent::Away);
}
static volatile LONG g_jamEpoch=0;
static SRWLOCK g_jamLock=SRWLOCK_INIT;
bool WeaponJammed() {
    // Many visual consumers ask in one game tick. Probe once per owner/tick,
    // with a short age limit if the game thread stops publishing.
    static void* cachedWeapon=nullptr;static LONG cachedEpoch=-1;static ULONGLONG sampled=0;static bool jammed=false;
    void* weapon=g_curWeapon;const LONG epoch=g_jamEpoch;const auto now=GetTickCount64();
    AcquireSRWLockExclusive(&g_jamLock);
    if(!g_jamSupported || !WeaponPresentationAllowed() || !weapon) {cachedWeapon=nullptr;jammed=false;}
    else if(weapon!=cachedWeapon || epoch!=cachedEpoch || now<sampled || now-sampled>32) {
        jammed=fc2vr::weapons::ReadJammed(reinterpret_cast<uintptr_t>(weapon),
            [](uintptr_t address,void* out,size_t size) {return fc2vr::diagnostics::CopyReadable(address,out,size)==size;});
        cachedWeapon=weapon;cachedEpoch=epoch;sampled=now;
    }
    const bool result=jammed && cachedWeapon==weapon && weapon==g_curWeapon;
    ReleaseSRWLockExclusive(&g_jamLock);return result;
}
static SRWLOCK g_jamCueLock=SRWLOCK_INIT;
static fc2vr::weapons::JamCueState g_jamCue;
static void PlayPendingJamClear(void* weapon);
static void ObserveJamCue() {
    // Serialize the fresh read with the audio decision so an old observation
    // cannot re-arm a jam after another callback has observed native clearance.
    AcquireSRWLockExclusive(&g_jamCueLock);
    auto weapon=g_curWeapon;bool jammed=false,playClear=false;
    const bool known=g_jamSupported && WeaponPresentationAllowed()
        && fc2vr::weapons::ReadJamState(reinterpret_cast<uintptr_t>(weapon),
            [](uintptr_t address,void* out,size_t size){return fc2vr::diagnostics::CopyReadable(address,out,size)==size;},jammed);
    if(weapon==g_curWeapon) {
        g_jamCue.Observe(reinterpret_cast<uintptr_t>(weapon),known,jammed);
        playClear=g_jamCue.TakePendingClear(reinterpret_cast<uintptr_t>(weapon));
    }
    else g_jamCue.Reset();
    ReleaseSRWLockExclusive(&g_jamCueLock);
    // This observer runs on the game's HandInteract path. No event/owner handle
    // is kept from the earlier audio callback, and native playback holds no lock.
    if(playClear) PlayPendingJamClear(weapon);
}
static volatile int g_playerAnimId = -1;           // learned: the animation id the player's reloads are sent with
static bool ManualPistolOwnsReload();
static bool ReloadBegin(const char* how) {
    if (ShotgunOwnsReload(nullptr) || LauncherOwnsReload(nullptr) || ManualPistolOwnsReload()) return false;
    g_reloadOn = true; g_reloadT = GetTickCount(); g_reloadEndAt = 0;
    static int n = 0; if (n++ < 30) LOG("arms: reload started (%s, weapon %p) - arms held still", how, g_curWeapon);
    return true;
}
static bool ReloadActive() {
    // Displayed bones only: native animation/script events still clear the jam.
    if(WeaponJammed()) return true;
    if (!g_reloadOn) return false;
    DWORD now = GetTickCount(), dt = now - g_reloadT;
    void* st = g_reloadState;
    if (st && !IsBadReadPtr((uint8_t*)st + 5, 1) && ((uint8_t*)st)[5] != 0 && !g_reloadEndAt) g_reloadEndAt = now + 150;   // reload_done
    if ((g_reloadEndAt && now >= g_reloadEndAt) || dt > 7000) {
        g_reloadOn = false; g_reloadState = nullptr;
        LOG("arms: reload over (%s, %.1f s)", dt > 7000 ? "time out" : "done", dt / 1000.0f);
        return false;
    }
    return true;
}
// The player's reloads, from the HUD's ammo numbers (the reload animation itself isn't sent through the generic
// animation event path for the player): a reload starts with the reload button while the clip isn't full, or when
// the clip runs empty with ammo left (automatic reload); it ends once the clip has been refilled (a moment after the
// last rise - shotguns load shell by shell), on a weapon change, or after 7 s.
static volatile LONG g_clip = -1, g_pouch = -1; static int g_clipMax[64]; static uint32_t g_clipKey[64]; static int g_nClipKey = 0;
static int& ClipMax(uint32_t key) { for (int i = 0; i < g_nClipKey; ++i) if (g_clipKey[i] == key) return g_clipMax[i]; int i = g_nClipKey < 64 ? g_nClipKey++ : 63; g_clipKey[i] = key; g_clipMax[i] = 0; return g_clipMax[i]; }
void NotifyClip(int clip, int pouch) {
    int last = g_clip;
    { static int nl = 0; if (nl++ < 40) LOG("arms: HUD ammo %d / %d (weapon %p)", clip, pouch, g_curWeapon); }
    g_clip = clip; g_pouch = pouch;
    if(last>=0 && clip>last) PumpReloaded();
    if (!g_curWeapon || no_jam::Unlimited() || ManualPistolReloadActive() || ManualShotgunReloadActive() || ShotgunOwnsReload(nullptr) || LauncherOwnsReload(nullptr)) return;
    int& mx = ClipMax(g_weaponKey);
    if (clip > mx) mx = clip;
    if (g_reloadOn && last >= 0 && clip > last) g_reloadEndAt = GetTickCount() + (clip >= mx ? 250 : 700);
    else if (!g_reloadOn && last > 0 && clip == 0 && pouch > 0
        && !crossbow_reload::ManualOnly(g_curWeapon)) ReloadBegin("clip empty");
}
static void ReloadInputTick() {   // game thread, each frame
    static void* lastW = nullptr;
    if (g_curWeapon != lastW) { lastW = g_curWeapon; if (g_reloadOn) { g_reloadOn = false; g_reloadState = nullptr; LOG("arms: reload over (weapon changed)"); } }
    if (controls::TakeReloadPress() && !no_jam::Unlimited() && !PhysicalUnjamInput() && !ManualShotgunReloadInput()
        && !LauncherOwnsReload(nullptr) && !PistolReloadButton() && g_curWeapon && !g_reloadOn) {
        int c = g_clip, p = g_pouch, mx = ClipMax(g_weaponKey);
        if (c >= 0 && p > 0 && c < mx) ReloadBegin("reload button");
    }
}
// Every animation event goes through 0x101FA340 (thiscall anim system, int animId, const uint32_t* eventHash, params;
// ret 0xC). The "reload" event (hash at 0x10FE4DA4) is sent for every reloading character; the player's is told apart
// by its animation id (compared with the ids the player's pawn / entity / weapon carry at +0x150 / +0x158).
typedef void (__fastcall *AnimEvt_t)(void* self, void* edx, int id, const uint32_t* hash, void* params);
static AnimEvt_t o_AnimEvt = nullptr;
static void __fastcall Hook_AnimEvt(void* self, void* edx, int id, const uint32_t* hash, void* params) {
    if (hash == (const uint32_t*)A(0x10FE4DA4) && id != -1) {
        bool player = id == g_playerAnimId;
        const char* how = player ? "learned id" : nullptr;
        uint8_t* objs[4] = { g_pawn, g_pawn && !IsBadReadPtr(g_pawn + 0x10, 4) ? *(uint8_t**)(g_pawn + 0x10) : nullptr, g_playerEntR, (uint8_t*)g_curWeapon };
        static const char* on[4] = { "pawn", "pawn data", "entity", "weapon" };
        char cand[200]; int o = 0; cand[0] = 0;
        for (int i = 0; i < 4 && !player; ++i) {
            uint8_t* q = objs[i]; if (!q || IsBadReadPtr(q + 0x150, 12)) continue;
            for (int k = 0; k < 3; ++k) { int v = *(int*)(q + 0x150 + k * 4); if (v == id) { player = true; how = on[i]; g_playerAnimId = id; } if (o < 180) o += snprintf(cand + o, sizeof cand - o, " %s+%x=%d", on[i], 0x150 + k * 4, v); }
        }
        static int nl = 0; if (nl++ < 12) LOG("arms: reload event id %d -> %s (%s)", id, player ? "player" : "other", player ? how : cand);
        if (player) ReloadBegin("reload event");
    }
    o_AnimEvt(self, edx, id, hash, params);
}
extern "C" void __cdecl ReloadStartHook(uint8_t* state) {
    if (!state || IsBadReadPtr(state + 0xC, 4)) return;
    uint8_t* owner = *(uint8_t**)(state + 0xC);
    if (!owner || IsBadReadPtr(owner, 0x6C)) return;
    typedef uint8_t* (__fastcall *Pawn_t)(void* owner);
    uint8_t* pawn = ((Pawn_t)A(0x100EA6C0))(owner);
    if (!pawn) return;
    uint8_t* pdat = !IsBadReadPtr(pawn + 0x10, 4) ? *(uint8_t**)(pawn + 0x10) : nullptr;
    bool player = pawn == g_pawn || (pdat && !IsBadReadPtr(pdat + 0x499, 1) && pdat[0x499]);
    if (!player) return;
    if(ReloadBegin("reload state"))g_reloadState=state;
}
static bool InstallReloadDetour() {
    uint8_t* site = (uint8_t*)A(0x10166501);
    static const uint8_t orig[9] = { 0x8B, 0x57, 0x0C, 0x8B, 0x82, 0x50, 0x01, 0x00, 0x00 };   // mov edx,[edi+0Ch]; mov eax,[edx+150h]
    if (memcmp(site, orig, 9) != 0) { LOG("arms: reload detour - unexpected code, not installed"); return false; }
    uint8_t* stub = (uint8_t*)VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!stub) return false;
    uint8_t* q = stub;
    *q++ = 0x60;                                   // pushad
    *q++ = 0x9C;                                   // pushfd
    *q++ = 0x57;                                   // push edi
    *q++ = 0xE8; int32_t rel = (int32_t)((uint8_t*)&ReloadStartHook - (q + 4)); memcpy(q, &rel, 4); q += 4;   // call
    *q++ = 0x83; *q++ = 0xC4; *q++ = 0x04;         // add esp,4
    *q++ = 0x9D;                                   // popfd
    *q++ = 0x61;                                   // popad
    memcpy(q, orig, 9); q += 9;                    // the original two instructions
    *q++ = 0xE9; rel = (int32_t)((site + 9) - (q + 4)); memcpy(q, &rel, 4); q += 4;   // jmp back
    DWORD old;
    if (!VirtualProtect(site, 9, PAGE_EXECUTE_READWRITE, &old)) return false;
    site[0] = 0xE9; rel = (int32_t)(stub - (site + 5)); memcpy(site + 1, &rel, 4);
    for (int i = 5; i < 9; ++i) site[i] = 0x90;
    VirtualProtect(site, 9, old, &old);
    FlushInstructionCache(GetCurrentProcess(), site, 9);
    return true;
}
// The weapon models' own small skeletons (the player's first-person weapon and its parts): their root bone carries the
// weapon's reload motion (the crossbow rolled onto its side to load a bolt, magazines pulled out). The root is held at its rest pose (taken once the skeleton has been still for a moment after appearing); the
// other bones keep their motion relative to it.
[[maybe_unused]] static void WeaponSkelLock(uint8_t* skel) {
    if (IsBadReadPtr(skel + 0x2C, 4)) return;
    int si = -1; for (int i = 0; i < 12; ++i) if (g_small[i].p == skel && g_small[i].live) { si = i; break; }
    if (si < 0) return;
    Bone* bones = *(Bone**)(skel + 0x20); int n = *(int*)(skel + 0x2C);
    if (!bones || n <= 0 || n >= 40 || IsBadReadPtr(bones, n * sizeof(Bone))) return;
    struct Rest { void* skel; M4 rest, prev; bool have; ULONGLONG born, still; void* w; M4 b0[40]; float mdeg[40], mcm[40]; bool win; };
    static Rest rs[12];
    Rest& r = rs[si];
    ULONGLONG t = GetTickCount64();
    M4 now; memcpy(now.m, bones[0].model, 64); now.m[0][3] = now.m[1][3] = now.m[2][3] = 0; now.m[3][3] = 1;
    if (r.skel != skel || r.w != g_curWeapon) { r.skel = skel; r.w = g_curWeapon; r.have = false; r.born = t; r.still = t; r.prev = now; }
    if (!r.have) {
        float dp = 0, dr = 0; for (int k = 0; k < 3; ++k) { float d = now.m[3][k] - r.prev.m[3][k]; dp += d * d; dr += Dot3(now.m[k], r.prev.m[k]); }
        if (!(sqrtf(dp) < 0.002f && dr > 2.998f) || !controls::NormalControls() || ReloadActive()) r.still = t;
        r.prev = now;
        if (t - r.born > 1200 && t - r.still > 400) { r.rest = now; r.have = true; LOG("arms: weapon model skeleton %p (%d bones) root held at rest", skel, n); }
        return;
    }
    float dr = 0; for (int k = 0; k < 3; ++k) dr += Dot3(now.m[k], r.rest.m[k]);
    float dp = 0; for (int k = 0; k < 3; ++k) { float d = now.m[3][k] - r.rest.m[3][k]; dp += d * d; }
    {   // diagnostic window (3.5 s after a projectile shot): how far each bone of this model moves from where it was
        bool win = t < g_diagUntil;
        if (win && !r.win) for (int i = 0; i < n; ++i) { memcpy(r.b0[i].m, bones[i].model, 64); r.mdeg[i] = r.mcm[i] = 0; }
        if (win) for (int i = 0; i < n; ++i) {
            const float* m = bones[i].model; float tr = 0, d2 = 0;
            for (int k = 0; k < 3; ++k) { float a[3] = { m[k * 4], m[k * 4 + 1], m[k * 4 + 2] }, b[3] = { r.b0[i].m[k][0], r.b0[i].m[k][1], r.b0[i].m[k][2] };
                float la = sqrtf(Dot3(a, a)), lb = sqrtf(Dot3(b, b)); if (la > 1e-6f && lb > 1e-6f) tr += Dot3(a, b) / (la * lb);
                float d = m[12 + k] - r.b0[i].m[3][k]; d2 += d * d; }
            float ang = acosf(fmaxf(-1.0f, fminf(1.0f, (tr - 1.0f) * 0.5f))) * 57.2958f;
            if (ang > r.mdeg[i]) r.mdeg[i] = ang; if (sqrtf(d2) * 100.0f > r.mcm[i]) r.mcm[i] = sqrtf(d2) * 100.0f;
        }
        if (!win && r.win) {
            char b[400]; int o = snprintf(b, sizeof b, "arms: model skeleton %p (%d bones) moved in the shot window:", skel, n);
            for (int i = 0; i < n && o < 380; ++i) o += snprintf(b + o, sizeof b - o, " %d:%.0fdeg/%.0fcm", i, r.mdeg[i], r.mcm[i]);
            LOG("%s", b);
        }
        r.win = win;
    }
    if (dr > 2.9999f && dp < 1e-8f) return;   // at rest already
    { static ULONGLONG lastL = 0; if (t - lastL > 2000) { lastL = t; LOG("arms: weapon model skeleton %p root moved %.0f deg / %.2f m - held", skel, acosf(fmaxf(-1.0f, fminf(1.0f, (dr - 1.0f) * 0.5f))) * 57.2958f, sqrtf(dp)); } }
    M4 inow; if (!Inv(now, inow)) return;
    M4 corr = Mul(inow, r.rest);
    for (int i = 0; i < n; ++i) {
        M4 b; memcpy(b.m, bones[i].model, 64);
        float w3[4] = { b.m[0][3], b.m[1][3], b.m[2][3], b.m[3][3] };
        b.m[0][3] = b.m[1][3] = b.m[2][3] = 0; b.m[3][3] = 1;
        M4 o = Mul(b, corr);
        o.m[0][3] = w3[0]; o.m[1][3] = w3[1]; o.m[2][3] = w3[2]; o.m[3][3] = w3[3];
        memcpy(bones[i].model, o.m, 64);
    }
}
// The held weapon's model: its graphic component's world matrix (+0x170) relative to the final right hand. It is held where it sat in the hand once settled (the crossbow's bolt reload turned the whole model
// away from the hand); during 3.5 s after a projectile shot its motion is logged.
static void CallerReport();
static void AttachWatch();
static uint8_t* HeldEnt();
// ---- v213 monocular: the map strategy (CGadgetMapStrategy) equips it in 0x106EFB40 (thiscall, no args): hides the map
// and GPS, attaches the monocular entity (handle at +0x10C, entity at handle+0xC) to the player; +0x2D9 = equipped.
// The game hangs it on a bone the mod doesn't move (it floated in front of the camera); it is re-hung on the right
// hand with the offset it had relative to the game's animated right hand (which is shaped around it).
static uint8_t* g_mapStrat = nullptr;
static uint8_t* g_mapStratOwner = nullptr;
static uintptr_t g_mapStrategyType = 0;
static uintptr_t g_phoneStrategyType = 0;
static uint8_t* g_monoEnt = nullptr;
static uint8_t* volatile g_monoAt = nullptr; static volatile int g_monoBone = -1; static float g_monoOff[16];
static volatile ULONGLONG g_monoSince = 0; static M4 g_monoRel, g_monoWrist; static volatile bool g_monoRelValid = false;
static M4 g_monoG, g_monoP; static volatile DWORD g_monoCamTick = 0;
static uint8_t* volatile g_monoGfx = nullptr;
// v216 tagging: the binoculars update (0x1072C260, thiscall) casts its tag ray from the camera bone's position
// (0x1010D780: thiscall(aim, slot, float3* out)) along its rotation (0x1010D850: thiscall(aim, slot, quat* out)) applied to
// +Y. While the monocular is at the eye that ray comes from the head-aimed scope camera instead.
static volatile bool g_inMonoUpd = false;
typedef void (__fastcall *MonoUpd_t)(void* self, void* edx);
static MonoUpd_t o_MonoUpd = nullptr;
// v217: the binoculars strategy keeps the taggable thing under its ray at +0x118 (a handle; entity at +0xC, null when
// nothing taggable is in the ring) - the mod's own targeting ring turns green from it
static volatile bool g_monoTarget = false; static volatile DWORD g_monoTargetTick = 0;
static void __fastcall Hook_MonoUpd(void* self, void* edx) {
    g_inMonoUpd = true; o_MonoUpd(self, edx); g_inMonoUpd = false;
    uint8_t* st = (uint8_t*)self; bool t = false;
    if (st && !IsBadReadPtr(st + 0x118, 4)) { uint8_t* h = *(uint8_t**)(st + 0x118); t = h && !IsBadReadPtr(h + 0xC, 4) && *(void**)(h + 0xC) != nullptr; }
    if (t != g_monoTarget) { g_monoTarget = t; static int nl = 0; if (nl++ < 20) LOG("monocular: %s", t ? "taggable target in the ring" : "no target in the ring"); }
    g_monoTargetTick = GetTickCount();
}
static bool MonoAimRay(float o[3], float d[3]);
// CPawnInteractionMonitor update: only this native selection pass may use the
// headset ray. Never replace global aim queries from AI, weapons, cinematics or
// other threads. Native candidate eligibility, reach and obstruction tests run
// unchanged. The helper pointer proves this is the locally tracked pawn.
static thread_local fc2vr::interaction::Ray g_interactionRay;
static thread_local void* g_interactionHelper=nullptr;
struct SwapAim {fc2vr::weapon_swap::Offer offer{};fc2vr::tracking::Vec3 direction{};bool gunRay=false;};
static SwapAim AimAtWeapon(const Frame& f);
static void ObserveWeaponSwap(const uint8_t* monitor,SwapAim aim);
static thread_local SwapAim g_swapQuery;
typedef void (__fastcall *InteractionUpdate_t)(void*,void*,uint32_t,uint32_t);
static InteractionUpdate_t o_InteractionUpdate=nullptr;
static void __fastcall Hook_InteractionUpdate(void* self,void* edx,uint32_t a,uint32_t b) {
    auto oldRay=g_interactionRay; void* oldHelper=g_interactionHelper;
    SwapAim aim;
    g_interactionRay={}; g_interactionHelper=nullptr;
    Frame f; Lock(); f=g_frame; Unlock();
    const bool local=g_pawn && *(void**)((uint8_t*)self+0xC)==g_pawn;
    if(local && !freecam::BlocksGameplay() && controls::InteractionControls() && !controls::PassiveRide() && !controls::MountedWeapon()
        && f.valid && f.headValid && f.headAuthority && xr::HeadCurrent(f.source)) {
        aim=AimAtWeapon(f);
        const bool pointed=controls::PointUseAt(aim.offer.target);
        uint8_t* data=*(uint8_t**)(g_pawn+0x10);
        if(data && (pointed || g_c.headInteraction)) {
            const auto direction=pointed?aim.direction:f.gameplay.Direction(Read3(f.headF));
            g_interactionRay=fc2vr::interaction::MakeRay(f.gameplay.Position(Read3(f.headO)),direction,true);
            g_interactionHelper=data+4;
        }
    }
    o_InteractionUpdate(self,edx,a,b);
    if(local && !freecam::BlocksGameplay()) {ObserveWeaponSwap((uint8_t*)self,aim);ObserveTurretTarget((uint8_t*)self);}
    if(local && g_interactionRay.valid) {
        // monitor base is self-4; current native record is base+0x18.
        auto current=(const uint32_t*)((const uint8_t*)self+0x14);
        static uint32_t last[2]={}; static DWORD lastLog=0;
        if((current[0]!=last[0] || current[1]!=last[1]) && GetTickCount()-lastLog>250) {
            LOG("interaction: headset target %08x:%08x",current[0],current[1]);
            last[0]=current[0]; last[1]=current[1]; lastLog=GetTickCount();
        }
    }
    g_interactionRay=oldRay;g_interactionHelper=oldHelper;
}
static bool InteractionRay(void* helper,int slot,float o[3],float d[3]) {
    // Slot 0 is the camera for ranking; slot 3 is the native LOS origin. Both
    // must agree with the VR view during this pass, including leaning.
    if(helper!=g_interactionHelper || !g_interactionRay.valid || (slot!=0 && slot!=3)) return false;
    Put3(o,g_interactionRay.origin);Put3(d,g_interactionRay.direction);return true;
}
static bool InstallInteractionUpdate(PatchFn patch) {
    // Both profiles retain the same native monitor ABI and guarded call sites.
    if(!gameaddr::Verified()) return false;
    auto va=[](uintptr_t address) { return gameaddr::LocalAddress(g_base,uint32_t(address)); };
    static const uint8_t prefix[]={0x81,0xEC,0xC4,0,0,0,0x53,0x55,0x56,0x33,0xDB,0x57,0x8B,0xF9};
    if(!gameaddr::LocalMatch(g_base,0x1009D640 - 0x10000000,prefix,sizeof prefix) || *(uintptr_t*)va(0x10D90490)!=va(0x1009D640)) return false;
    const uint32_t positions[]={0x1014CBDB,0x1014D24F,0x1014D93A};
    const uint32_t rotations[]={0x1014D237,0x1014D925};
    auto calls=[&](uint32_t site,uintptr_t expected) {
        const uint8_t* p=(const uint8_t*)va(site);
        int32_t displacement;memcpy(&displacement,p+1,4);
        return p[0]==0xE8 && (uintptr_t)(p+5)+displacement==expected;
    };
    for(auto site:positions) if(!calls(site,A(0x1010D780))) return false;
    for(auto site:rotations) if(!calls(site,A(0x1010D850))) return false;
    return patch(va(0x1009D640),prefix,6,(void*)&Hook_InteractionUpdate,(void**)&o_InteractionUpdate);
}

typedef void (__fastcall *AimPos_t)(void* self, void* edx, int slot, float* out);
// v234 interaction from the head. The game's interaction monitor (CPawnInteractionMonitor update, Steam 0x1009E460,
// thiscall, 2 args, ret 8) gathers usable objects in a box in front of the BODY (body yaw; physics box query 0x1048DCE0
// called at 0x1009CF12) and a 1 m sphere ahead of the chest (0x1048DCB0 at 0x1009D010), asks each one whether it is
// usable, then scores them against the pawn's aim ray (AimPos 0x1010D780 / AimRot 0x1010D850, slot 0) in 0x1014DBB0.
// In VR the body yaw and the game's level aim ignore where the player looks, and crouching in the room does not lower
// it, so low cases (diamonds) in tight spots were hard to get a prompt for. While the player's monitor updates (same
// thread only), the box is turned to the head's heading, the sphere is put just in front of the eyes, and the aim ray
// is the head's. UseFromHead=0 restores the game's behaviour.
static float g_useHeadO[3], g_useHeadD[3], g_useHand[3] = { 1e9f, 1e9f, 1e9f }; static volatile ULONGLONG g_useHeadTick = 0;
static volatile DWORD g_useThread = 0;   // the thread inside the player's interaction update (0 = none)
static int g_useDiagN = 0; static ULONGLONG g_useDiagLast = 0; static char g_useDiagLine[2048]; static int g_useDiagLen = 0;
static uint32_t g_useBoxHits = 0, g_useSphereHits = 0; static float g_useBox[6];
// while one candidate is asked, the aim line points at it (within UseCone of the view): small objects need the line on them
static float g_useCandPt[3]; static bool g_useCandOn = false, g_useInCheck = false; static int g_useAimAsks = 0;
static const float* UseDirection() {
    return g_swapQuery.offer.target?&g_swapQuery.direction.x:g_useHeadD;
}
static bool UseAimRay(float o[3], float d[3]) {
    if (!g_useThread || GetCurrentThreadId() != g_useThread) return false;
    memcpy(o, g_useHeadO, 12);
    if (g_useCandOn) {
        ++g_useAimAsks;
        float v[3] = { g_useCandPt[0] - g_useHeadO[0], g_useCandPt[1] - g_useHeadO[1], g_useCandPt[2] - g_useHeadO[2] };
        float l = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        if (l > 1e-3f) { for (int k = 0; k < 3; ++k) d[k] = v[k] / l; return true; }
    }
    memcpy(d, UseDirection(), 12); return true;
}
// the aim rotation the game uses: a quaternion turning +Y onto d (the game's own rotation decides the convention)
static void AimQuatFromDir(const float* dIn, float* out, const char* who) {
    float d[3] = { dIn[0], dIn[1], dIn[2] }; float l = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]); if (l < 1e-6f) return;
    for (float& x : d) x /= l;
    alignas(16) float q[4] = { d[2], 0.0f, -d[0], 1.0f + d[1] };   // shortest turn from +Y to d
    if (q[3] < 1e-4f) { q[0] = 0; q[1] = 0; q[2] = 1; q[3] = 0; }
    float n = sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]); for (float& x : q) x /= n;
    static int conv = 0;   // 0 unknown, 1 as built, -1 conjugate (checked with the game's own rotation)
    if (!conv) {
        typedef float* (__fastcall *Rot_t)(const float* q, void* edx, float* out, const float* v);
        alignas(16) float v[4] = { 0, 1, 0, 0 }, r[4] = {};
        ((Rot_t)A(0x10032EE0))(q, nullptr, r, v);
        conv = (r[0] * d[0] + r[1] * d[1] + r[2] * d[2]) > 0.9f ? 1 : -1;
        LOG("%s: aim rotation %s (check %.2f)", who, conv > 0 ? "as built" : "conjugated", r[0] * d[0] + r[1] * d[1] + r[2] * d[2]);
    }
    if (conv < 0) { q[0] = -q[0]; q[1] = -q[1]; q[2] = -q[2]; }
    memcpy(out, q, 16);
}
namespace barge_hatch {
struct Look {
    uint8_t* pawn;
    float eye[3];
    // The verified reader tests bit 2 at +4, then reads three floats at +0x38.
    struct View { uint8_t prefix[0x38]{}; float angles[3]; } view;
};
static thread_local Look* current=nullptr;
static uintptr_t originReturn=0;
static bool ready=false;
static std::atomic<bool> manualGraph{false};
static std::atomic<bool> watching{false};
}
static AimPos_t o_AimPos = nullptr;
static void __fastcall Hook_AimPos(void* self, void* edx, int slot, float* out) {
    o_AimPos(self, edx, slot, out);
    if (slot==3 && out && barge_hatch::current &&
        reinterpret_cast<uintptr_t>(__builtin_return_address(0))==barge_hatch::originReturn) {
        memcpy(out,barge_hatch::current->eye,12);
        return;
    }
    float o[3], d[3];
    if (out && InteractionRay(self, slot, o, d)) { memcpy(out, o, 12); return; }
    if (out && slot == 3 && g_useInCheck && UseAimRay(o, d)) { memcpy(out, o, 12); return; }   // v234: pickups measure reach from aim slot 3
    if (slot == 0 && out && (UseAimRay(o, d) || MonoAimRay(o, d))) memcpy(out, o, 12);
}
typedef void (__fastcall *AimRot_t)(void* self, void* edx, int slot, float* out);
static AimRot_t o_AimRot = nullptr;
static void __fastcall Hook_AimRot(void* self, void* edx, int slot, float* out) {
    o_AimRot(self, edx, slot, out);
    float o[3], d[3];
    if (out && InteractionRay(self, slot, o, d)) { AimQuatFromDir(d, out, "interaction fallback"); return; }
    if (slot != 0 || !out) return;
    if (UseAimRay(o, d)) { AimQuatFromDir(d, out, "interaction"); return; }
    if (!MonoAimRay(o, d)) return;
    AimQuatFromDir(d, out, "monocular");
    static int nl = 0; if (nl++ < 3) LOG("monocular: tag ray from the head (dir %.2f %.2f %.2f)", d[0], d[1], d[2]);
}   // v215: the game's render camera and the scope camera posed from the head
typedef void (__fastcall *EquipMono_t)(void* self, void* edx);
static EquipMono_t o_EquipMono = nullptr;
// The strategy's gadget component holds the owning entity at +0x18.
static uint8_t* LocalMonoEntity(uint8_t* strategy) {
    if(!LocalMapGadget(strategy,g_mapStrategyType,g_playerEntR)) return nullptr;
    const auto handle=*reinterpret_cast<uint8_t**>(strategy+0x10C);
    return handle && !IsBadReadPtr(handle+0xC,4)?*reinterpret_cast<uint8_t**>(handle+0xC):nullptr;
}
// CGadgetMapStrategy::SetMapType and UpdateMapTexture share this field.
static std::atomic<int> paperType{-1};
int PaperMapType() { return paperType.load(std::memory_order_relaxed); }
static void RememberLocalMapStrategy(uint8_t* strategy) {
    if(!LocalMapGadget(strategy,g_mapStrategyType,g_playerEntR)) return;
    g_mapStrat=strategy;g_mapStratOwner=g_playerEntR;
    int mode;
    memcpy(&mode,strategy+0x138,sizeof mode);
    paperType.store(unsigned(mode)<=2 ? mode : -1,std::memory_order_relaxed);
}
using MapUpdate_t = void (__fastcall*)(uint8_t*,void*,float);
static MapUpdate_t o_MapUpdate=nullptr;
static void __fastcall Hook_MapUpdate(uint8_t* strategy,void* edx,float seconds) {
    o_MapUpdate(strategy,edx,seconds);
    RememberLocalMapStrategy(strategy);
}
static void __fastcall Hook_EquipMono(void* self, void* edx) {
    o_EquipMono(self, edx);
    RememberLocalMapStrategy(static_cast<uint8_t*>(self));
}
// v218: the map's and GPS's marker icons (player arrow, objective rings, supply icons - new ones too after a tag) are
// drawn with the map and the GPS, which the game only hides (and lowers out of its flat view) while the monocular is out.
// In VR they stayed where the hands hold them. While the monocular is out the map and GPS entities are moved far away
// (their attachment offset, +0x78 -> +0x80, translation +500 m) and put back when it's away. Map: map strategy +0x108
// handle; GPS: [[strategy+0x38]+8]+0xC. (v217 hid entities from the strategy's marker lists - those were world objects.)
struct MovedAt { uint8_t* at; float base[3]; float wrote[3]; };
static MovedAt g_moved[2]; static int g_movedN = 0;
static uint8_t* EntOfHandle(uint8_t* h) { return (h && !IsBadReadPtr(h, 0x10)) ? *(uint8_t**)(h + 0xC) : nullptr; }
static void MonoIconsHide(uint8_t* st, uint8_t* mono) {
    uint8_t* ents[2] = { nullptr, nullptr };
    if (!IsBadReadPtr(st + 0x108, 4)) ents[0] = EntOfHandle(*(uint8_t**)(st + 0x108));
    if (!IsBadReadPtr(st + 0x38, 4)) { uint8_t* o = *(uint8_t**)(st + 0x38); if (o && !IsBadReadPtr(o + 8, 4)) ents[1] = EntOfHandle(*(uint8_t**)(o + 8)); }
    for (int k = 0; k < 2; ++k) {
        uint8_t* e = ents[k];
        if (!e || e == mono || IsBadReadPtr(e + 0x78, 4)) continue;
        uint8_t* at = *(uint8_t**)(e + 0x78);
        if (!at || IsBadWritePtr(at + 0x80, 64)) continue;
        float* t = (float*)(at + 0x80) + 12;
        MovedAt* m = nullptr; for (int i = 0; i < g_movedN; ++i) if (g_moved[i].at == at) m = &g_moved[i];
        if (!m) { if (g_movedN >= 2) continue; m = &g_moved[g_movedN++]; m->at = at; memcpy(m->base, t, 12);
            LOG("monocular: %s moved away (entity %p, attachment %p on bone %d)", k ? "GPS" : "map", e, at, *(int*)(at + 0x1C)); }
        else if (memcmp(t, m->wrote, 12)) memcpy(m->base, t, 12);   // the game placed it again
        for (int j = 0; j < 3; ++j) m->wrote[j] = m->base[j] + 500.0f;
        memcpy(t, m->wrote, 12);
    }
}
static void MonoIconsShow() {
    if (!g_movedN) return;
    for (int i = 0; i < g_movedN; ++i) {
        MovedAt& m = g_moved[i];
        if (IsBadWritePtr(m.at + 0x80, 64)) continue;
        float* t = (float*)(m.at + 0x80) + 12;
        if (!memcmp(t, m.wrote, 12)) memcpy(t, m.base, 12);
    }
    LOG("monocular: map / GPS put back (%d)", g_movedN); g_movedN = 0;
}
typedef void (__fastcall *SetVis_t)(void* ent, void* edx, int on);

// v220 flashlight: a spot light from the game's light manager (as the vehicle headlights: 0x101AE6C0) placed at the
// head and aimed where it looks. Manager object 0x10F96830: Alloc 0x10459440 thiscall(mgr, uint32 handle[2]*, 0),
// Get 0x104596F0 thiscall(mgr, handle*, 1) -> light (0x7C bytes), Free 0x10459550 thiscall(mgr, h0, h1).
// Light: +4 type (3 = spot), +8 on, +0xC position, +0x18 direction, +0x24 up, +0x30 range, +0x34 colour RGB,
// +0x5C outer angle, +0x60 inner angle (radians). Freed in menus / loading screens (re-made after).
static float g_headW[9]; static volatile DWORD g_headWTick = 0;
void SetHeadWorld(const float pos[3], const float dir[3], const float up[3]) {
    if (!g_csInit) return; Lock(); memcpy(g_headW, pos, 12); memcpy(g_headW + 3, dir, 12); memcpy(g_headW + 6, up, 12); g_headWTick = GetTickCount(); Unlock();
}
static uint32_t g_flH[2] = { 0xFFFFFFFFu, 0xFFFFFFFFu };
static void FlashTick() {   // game thread
    typedef void (__fastcall *LAlloc_t)(void* mgr, void* edx, uint32_t* out, int z);
    typedef uint8_t* (__fastcall *LGet_t)(void* mgr, void* edx, uint32_t* h, int w);
    typedef void (__fastcall *LFree_t)(void* mgr, void* edx, uint32_t h0, uint32_t h1);
    void* mgr = (void*)A(0x10F96830);
    if (!mgr || !A(0x10459440) || !A(0x104596F0) || !A(0x10459550)) return;
    bool menu = controls::MenuControls() || controls::LoadingControls();
    bool fresh = g_csInit && GetTickCount() - g_headWTick < 250;
    bool want = controls::FlashlightOn() && !menu && fresh;
    if (g_flH[0] != 0xFFFFFFFFu && (menu || !controls::FlashlightOn())) {   // off: give the light back
        ((LFree_t)A(0x10459550))(mgr, nullptr, g_flH[0], g_flH[1]); g_flH[0] = g_flH[1] = 0xFFFFFFFFu;
        LOG("flashlight: light freed%s", menu ? " (menu / loading)" : ""); return;
    }
    if (!want) return;
    if (g_flH[0] == 0xFFFFFFFFu) { uint32_t h[2] = { 0xFFFFFFFFu, 0xFFFFFFFFu }; ((LAlloc_t)A(0x10459440))(mgr, nullptr, h, 0);
        if (h[0] == 0xFFFFFFFFu) return; g_flH[0] = h[0]; g_flH[1] = h[1]; LOG("flashlight: light %08X %08X made", h[0], h[1]); }
    uint8_t* L = ((LGet_t)A(0x104596F0))(mgr, nullptr, g_flH, 1);
    if (!L || IsBadWritePtr(L, 0x7C)) return;
    float hw[9]; Lock(); memcpy(hw, g_headW, 36); Unlock();
    const float k = 0.0174532924f, b = g_c.flashBright;
    *(int*)(L + 4) = 3; L[8] = 1;
    memcpy(L + 0xC, hw, 12); memcpy(L + 0x18, hw + 3, 12); memcpy(L + 0x24, hw + 6, 12);
    *(float*)(L + 0x30) = g_c.flashRange;
    *(float*)(L + 0x34) = 1.0f * b; *(float*)(L + 0x38) = 0.96f * b; *(float*)(L + 0x3C) = 0.86f * b;
    *(float*)(L + 0x5C) = g_c.flashOuter * k; *(float*)(L + 0x60) = g_c.flashInner * k;
}
static uint8_t* g_monoHidEnt = nullptr;
static void SetMonoVisible(uint8_t* entity,bool visible) {
    if(!entity || IsBadReadPtr(entity+0x70,4)) return;
    const bool currentlyVisible=(*reinterpret_cast<uint32_t*>(entity+0x70)&0x100)!=0;
    if(visible!=currentlyVisible) {
        if(const auto setter=A(0x104DDB20)) ((SetVis_t)setter)(entity,nullptr,visible);
    }
}
static void MonoWatch() {   // game thread, after the local player is resolved
    if(g_mapStratOwner!=g_playerEntR || controls::LoadingControls()) {
        if(g_mapStratOwner==g_playerEntR && g_movedN)MonoIconsShow();
        g_mapStrat=nullptr;g_mapStratOwner=nullptr;
        paperType.store(-1,std::memory_order_relaxed);
        g_movedN=0;
    }
    auto* st=g_mapStrat;
    auto* ent=LocalMonoEntity(st);
    const bool equipped=ent && st[0x2D9];
    const bool vr=controls::Active();
    // Reuse the map/GPS attachment leases. Opening the map intentionally
    // releases the stow mask; never move a mission marker or world entity.
    const bool lowMap=vr && fc2vr::prone::StowedMap(fc2vr::prone::Active(),controls::MapPresentation(),
        controls::MapControls(),controls::VehicleMode()!=0) && LocalMapGadget(st,g_mapStrategyType,g_playerEntR);
    if((equipped && vr) || lowMap) MonoIconsHide(st,ent); else MonoIconsShow();
    static bool wasLowMap=false;
    if(wasLowMap!=lowMap){
        DLOG("prone map/GPS hidden=%d attachments=%d",int(lowMap),g_movedN);
        wasLowMap=lowMap;
    }

    // Native draw makes the model visible again. While stowed, its stock
    // transform can intersect the VR body even when the flat camera missed it.
    if(ent && vr && !equipped) SetMonoVisible(ent,false);
    if(!equipped || g_monoHidEnt!=ent) g_monoHidEnt=nullptr;
    else if(!vr) {
        SetMonoVisible(ent,true);
        g_monoHidEnt=nullptr;
    }
    const int hand=g_slot[12];
    uint8_t* at=equipped && vr && !IsBadReadPtr(ent+0x78,4)
        ?*reinterpret_cast<uint8_t**>(ent+0x78):nullptr;
    if(!at || IsBadWritePtr(at,0xC0) || hand<0
        || EntOfHandle(*reinterpret_cast<uint8_t**>(at+0x18))!=g_playerEntR) {
        if(g_monoAt) LOG("monocular: put away");
        g_monoAt=nullptr;g_monoEnt=nullptr;g_monoGfx=nullptr;
        g_monoBone=-1;g_monoRelValid=false;g_monoSince=0;
        return;
    }
    int idx = *(int*)(at + 0x1C); float* off = (float*)(at + 0x80);
    if (at != g_monoAt || ent != g_monoEnt) {
        g_monoAt=at;g_monoEnt=ent;g_monoSince=GetTickCount64();g_monoRelValid=false;g_monoBone=-1;
        LOG("monocular: entity %p attachment %p on bone %d (right hand %d), offset %.2f %.2f %.2f", ent, at, idx, hand, off[12], off[13], off[14]); }
    if (idx != hand && !g_monoRelValid) { g_monoBone = idx; memcpy(g_monoOff, off, 64); }   // the game's own placement (Apply works out the hand offset)
    // v216: at the eye it hangs where the game puts it (on the camera bone, its lens and red targeting ring centred on the
    // game's view); MonoRenderFix moves the drawn model with the head-aimed scope camera right before that view is drawn
    {   typedef uint8_t* (__fastcall *Comp_t)(void* ent, void* edx, const void* type);
        uint8_t* gfx = *(uint32_t*)A(0x10FDF194) ? ((Comp_t)A(0x104E2CC0))(ent, nullptr, (const void*)A(0x10FDF1AC)) : nullptr;
        g_monoGfx = (gfx && !IsBadReadPtr(gfx + 0x170, 64)) ? gfx : nullptr; }
    if (controls::MonocularAtFace()) {
        if(g_monoBone>=0) {
            *(int*)(at+0x1C)=g_monoBone;
            memcpy(off,g_monoOff,64);
        }
        SetMonoVisible(ent,false);
        g_monoHidEnt=ent;
        return;
    }
    if (g_monoRelValid) {
        float r[16]; memcpy(r, g_monoRel.m, 64); r[3] = r[7] = r[11] = 0; r[15] = 1;
        if (idx != hand || memcmp(off, r, 64)) { *(int*)(at + 0x1C) = hand; memcpy(off, r, 64);
            static int nl = 0; if (nl++ < 3) LOG("monocular: hung on the right hand"); }
    }
    const bool onWrist=g_monoRelValid || idx==hand;
    if(!onWrist) {
        SetMonoVisible(ent,false);
        g_monoHidEnt=ent;
    } else if(g_monoHidEnt==ent) {
        SetMonoVisible(ent,true);
        g_monoHidEnt=nullptr;
    }
}

static void HeldWeaponGfx(uint8_t* skel) {
    uint8_t* gfx = g_wGfx;
    if (!gfx || !g_havePrevFinal || IsBadReadPtr(gfx + 0x170, 64)) return;
    M4 gw; memcpy(gw.m, gfx + 0x170, 64);
    float w3[4] = { gw.m[0][3], gw.m[1][3], gw.m[2][3], gw.m[3][3] };
    gw.m[0][3] = gw.m[1][3] = gw.m[2][3] = 0; gw.m[3][3] = 1;
    M4 ih; if (!Inv(g_prevFinalRh, ih)) return;
    M4 rel = Mul(gw, ih);
    static M4 rest, prev; static bool have = false; static void* restW = nullptr; static ULONGLONG born = 0, still = 0;
    static float restBones[64][16]; static int restN = 0;
    static bool win = false; static float mx = 0, mxRot = 0; static int frames = 0;
    ULONGLONG t = GetTickCount64();
    auto dev = [](const M4& a, const M4& b, float* rot) { float tr = 0; for (int k = 0; k < 3; ++k) tr += Dot3(a.m[k], b.m[k]);
        float ang = acosf(fmaxf(-1.0f, fminf(1.0f, (tr - 1.0f) * 0.5f))) * 57.2958f; float d[3] = { a.m[3][0] - b.m[3][0], a.m[3][1] - b.m[3][1], a.m[3][2] - b.m[3][2] };
        if (rot) *rot = ang; return ang + sqrtf(Dot3(d, d)) * 100.0f; };
    if (restW != g_curWeapon) { restW = g_curWeapon; have = false; born = t; still = t; prev = rel; }
    if (!have) {
        if (dev(rel, prev, nullptr) > 0.5f || !controls::NormalControls() || ReloadActive() || t < g_diagUntil + 800) still = t;   // never inside a reload (the crossbow's runs ~3 s after each shot)
        prev = rel;
        if (t - born > 1500 && t - still > 600) {
            rest = rel; have = true; restN = 0;
            uint8_t* sk = g_wSkel;
            if (sk && !IsBadReadPtr(sk + 0x2C, 4)) { int n = *(int*)(sk + 0x2C); Bone* b = *(Bone**)(sk + 0x20);
                if (b && n > 0 && n <= 64 && !IsBadReadPtr(b, n * sizeof(Bone))) { restN = n; for (int i = 0; i < n; ++i) memcpy(restBones[i], b[i].model, 64); } }
            LOG("arms: held weapon model %p held in the hand (rest taken, %d bones)", gfx, restN);
        }
    }
    bool w = t < g_diagUntil;
    if (w && !win) { mx = mxRot = 0; frames = 0; }
    if (have) { float r; float d = dev(rel, rest, &r); if (w) { if (d > mx) mx = d; if (r > mxRot) mxRot = r; ++frames; } }
    static M4 lastWritten; static bool wrote = false; static int kept = 0, lost = 0, changedN = 0; static M4 lastSeen;
    if (wrote) { if (memcmp(gfx + 0x170, lastWritten.m, 64) == 0) ++kept; else ++lost; }
    if (memcmp(gfx + 0x170, lastSeen.m, 64) != 0) ++changedN; memcpy(lastSeen.m, gfx + 0x170, 64);
    if (w && !win) { kept = lost = changedN = 0; }
    if (!w && win) LOG("arms: held weapon model moved up to %.1f (deg+cm), %.0f deg, from its rest in the hand over %d frames after the shot; matrix changed in %d frames, our hold kept %d / overwritten %d", mx, mxRot, frames, changedN, kept, lost);
    win = w;
    if (have && false && (w || dev(rel, rest, nullptr) > 3.0f)) {   // off: the attachment is pinned at its source instead (AttachWatch)   // after a projectile shot: always (the game writes it only now and then)   // only when the game has moved it out of the hand (normal holding untouched)
        M4 o = Mul(rest, g_prevFinalRh);
        o.m[0][3] = w3[0]; o.m[1][3] = w3[1]; o.m[2][3] = w3[2]; o.m[3][3] = w3[3];
        memcpy(gfx + 0x170, o.m, 64); memcpy(lastWritten.m, o.m, 64); wrote = true;
        // the model's own bones too: during the bolt reload the game moves the model far away and brings the mesh
        // back with its bones - with only the model held in the hand, the bones carried the mesh out of view
        uint8_t* sk = g_wSkel;
        if (w && restN > 0 && sk && !IsBadReadPtr(sk + 0x2C, 4) && *(int*)(sk + 0x2C) == restN) {
            Bone* b = *(Bone**)(sk + 0x20);
            if (b && !IsBadWritePtr(b, restN * sizeof(Bone))) for (int i = 0; i < restN; ++i) memcpy(b[i].model, restBones[i], 64);
        }
    } else wrote = false;
}
#include "arms_pistol_grip.inl"
#include "arms_free_hand.inl"
#include "arms_boat_pose.inl"
#include "arms_wristwatch.inl"
#include "arms_pump_grip.inl"
static fc2vr::presentation::NativePistolPoses g_crossbowHold, g_nativePistolPoses;
#include "arms_shell_pose.inl"
static void LoadNativePistolPoses() {
    g_nativePistolPoses={};
    if(!g_c.nativePistolSupport || !g_ini[0]) return;
    std::string path=g_ini;const auto slash=path.find_last_of("\\/");
    if(slash==std::string::npos) return;
    path.resize(slash+1);path+="fc2vr_native_pistol_pose.bin";
    FILE* file=fopen(path.c_str(),"rb");
    if(!file) { LOG("motion-24 pistol: private native pose file absent; previous support retained");return; }
    uint8_t bytes[fc2vr::presentation::NativePistolPoses::MaxBytes+1];
    const size_t count=fread(bytes,1,sizeof bytes,file);const bool error=ferror(file)!=0;fclose(file);
    const bool valid=!error && fc2vr::presentation::ParseNativePistolPoses(bytes,count,g_nativePistolPoses);
    LOG("motion-24 pistol: native pose file %s (%u weapon records)",valid?"loaded":"rejected",(unsigned)g_nativePistolPoses.count);
}
static uint32_t SupportPoseKey(uint32_t holdKey) {
    using namespace fc2vr::presentation;
    if(SidearmSupport(holdKey) && holdKey!=FlareSupportKey)return holdKey;
    const auto sk=g_wSkel;
    if(!sk || IsBadReadPtr(sk+0x20,16))return holdKey;
    const int count=*(int*)(sk+0x2C);
    const auto* bones=*(Bone**)(sk+0x20);
    // The flare gun keeps its existing per-weapon hold key for saved offsets.
    if(count==7 && bones && !IsBadReadPtr(bones,count*sizeof(Bone))) {
        const auto* rig=fc2vr::special_reload::Match(bones,count);
        if(rig && rig->kind==fc2vr::special_reload::Kind::Flare)return FlareSupportKey;
    }
    return holdKey==FlareSupportKey?0:holdKey;
}
static bool HandPalmOffset(const Bone* bones,int n,int hand,fc2vr::tracking::Vec3& offset) {
    if (hand<0 || hand>=n) return false;
    M4 h; memcpy(h.m,bones[hand].model,64); h.m[0][3]=h.m[1][3]=h.m[2][3]=0; h.m[3][3]=1;
    M4 inv; if (!Inv(h,inv)) return false;
    fc2vr::tracking::Vec3 children[16]; unsigned count=0;
    for (int i=0;i<n;++i) if (bones[i].parent==hand) {
        if (count==16) return false;
        float local[3]; XformPt(inv,bones[i].model+12,local); children[count++]=Read3(local);
    }
    return fc2vr::tracking::PalmOffset(children,count,offset);
}
static bool SwimHandOrientation(const Bone* bones,int n,int wrist,int side,M4& neutral) {
    using namespace fc2vr::tracking;
    // Index and little-finger knuckles identify the palm axes on either rig
    // even when the current swim clip bends or rolls the wrist.
    static constexpr uint32_t indexHash[]={0x708401f6,0x14869815};
    static constexpr uint32_t pinkyHash[]={0x346aedf6,0x50687415};
    const Bone* index=nullptr;
    const Bone* pinky=nullptr;
    for(int i=0;i<n;++i) {
        if(bones[i].parent!=wrist) continue;
        if(bones[i].hash==indexHash[side]) index=&bones[i];
        if(bones[i].hash==pinkyHash[side]) pinky=&bones[i];
    }
    if(!index || !pinky) return false;
    const auto a=Read3(index->local+12),b=Read3(pinky->local+12);
    const auto back=fc2vr::swimming::UnitOrZero(Scale(Add(a,b),-1));
    const auto lateral=Scale(Subtract(b,a),side?1.f:-1.f);
    const auto right=fc2vr::swimming::UnitOrZero(Subtract(lateral,Scale(back,DotProduct(back,lateral))));
    if(DotProduct(back,back)<.5f || DotProduct(right,right)<.5f) return false;
    const float r[]={right.x,right.y,right.z},z[]={back.x,back.y,back.z},origin[]={0,0,0};
    const float up[]={back.y*right.z-back.z*right.y,back.z*right.x-back.x*right.z,back.x*right.y-back.y*right.x};
    return Inv(FromRows(r,up,z,origin),neutral);
}
static void TraceNativeLegMotion(uint8_t* skel,Bone* bones,int n,const M4& world) {
    if (!g_c.legMotionTrace) return;
    // Observe fresh native LOCAL knee/ankle poses before any VR re-pose. Root
    // travel and stick input distinguish walking from stationary screenshots.
    // No file capture, allocation, game mutation or bone-name assumptions by index.
    struct Trace {
        uint8_t* skel=nullptr; ULONGLONG start=0,last=0; uint32_t map=0;
        int ids[4]={-1,-1,-1,-1}; float initial[4][16]={},root[3]={};
        float travel=0,localMm=0,basisDelta=0,stick=0; unsigned samples=0;
    };
    static Trace t; static unsigned reports=0;
    Lock();
    if (reports>=60) { Unlock(); return; }
    const auto now=GetTickCount64(); const auto map=controls::ActionMapId();
    if (!controls::LocomotionControls() || controls::VehicleMode()!=0 || controls::PassiveRide()) {
        t={}; Unlock(); return;
    }
    if (t.skel!=skel || t.map!=map || now-t.last>250) t={};
    if (t.skel==skel && now-t.last<50) { Unlock(); return; }
    if (!t.skel) {
        static const uint32_t hashes[]={0xA5B4F2B2,0x40600D01,0x9C689159,0x79BC6EEA};
        t.skel=skel;t.start=now;t.map=map;
        for(int j=0;j<4;++j) for(int i=0;i<n;++i) if(bones[i].hash==hashes[j]) t.ids[j]=i;
        bool valid=true;
        for(int j=0;j<4;++j) if(t.ids[j]<0) valid=false;
        if(valid) valid=bones[t.ids[1]].parent==t.ids[0] && bones[t.ids[3]].parent==t.ids[2];
        if(!valid) { ++reports; t={}; Unlock(); return; }
        for(int j=0;j<4;++j) memcpy(t.initial[j],bones[t.ids[j]].local,64);
        memcpy(t.root,world.m[3],12);
    }
    for(int j=0;j<4;++j) if(t.ids[j]<0 || t.ids[j]>=n) { Unlock(); return; }
    float travel=0;
    for(int k=0;k<2;++k) { float d=world.m[3][k]-t.root[k]; travel+=d*d; }
    travel=sqrtf(travel); if(std::isfinite(travel) && travel<0.5f) t.travel+=travel;
    memcpy(t.root,world.m[3],12);
    for(int j=0;j<4;++j) {
        const float* pose=bones[t.ids[j]].local; float delta=0;
        for(int k=12;k<15;++k) { float d=pose[k]-t.initial[j][k]; delta+=d*d; }
        delta=sqrtf(delta)*1000; if(delta>t.localMm) t.localMm=delta;
        for(int row=0;row<3;++row) for(int col=0;col<3;++col) {
            float d=fabsf(pose[row*4+col]-t.initial[j][row*4+col]);
            if(d>t.basisDelta) t.basisDelta=d;
        }
    }
    const float stick=controls::LastMoveStick(); if(stick>t.stick) t.stick=stick;
    t.last=now;++t.samples;
    if(now-t.start>=5000) {
        const Trace result=t;t={};++reports; Unlock();
        LOG("native legs: map=%08x samples=%u rootTravel=%.3fm stickPeak=%.2f localChange=%.3fmm basisChange=%.6f",
            result.map,result.samples,result.travel,result.stick,result.localMm,result.basisDelta);
        return;
    }
    Unlock();
}
static bool ApplyWalkingLegs(Bone* bones,int n,M4* world,const M4& root,const float origin[3],
    const Frame& frame,bool allowed,bool* written) {
    using namespace fc2vr::walking;
    static Planner planner;
    static Bone* owner=nullptr;
    static int ids[2][4];
    static float previousLocal[4][16]; static double quietSince=0,lastSample=0;
    static Vec3 previousRoot{};static double previousRootTime=0;
    const double now=QpcSec();
    if(!allowed || !g_c.walkingLegs || !frame.headAuthority || !xr::HeadCurrent(frame.source)) {
        planner.Reset();owner=nullptr;previousRootTime=0;Lock();g_legRequest={};Unlock();return false;
    }
    static unsigned legRevision=0;
    if(PoseChanged(legRevision) || owner!=bones || now-lastSample>.2) {
        owner=bones;planner.Reset();quietSince=now;
        previousRootTime=0;
        static const uint32_t hashes[2][4]={{0x04B99707,0xA5B4F2B2,0x40600D01,0x4F1B89B8},
            {0x33587094,0x9C689159,0x79BC6EEA,0x90CBA05B}};
        for(int side=0;side<2;++side) for(int joint=0;joint<4;++joint) {
            ids[side][joint]=-1;
            for(int i=0;i<n;++i) if(bones[i].hash==hashes[side][joint]) ids[side][joint]=i;
        }
        memset(previousLocal,0,sizeof previousLocal);
    }
    lastSample=now;
    for(int side=0;side<2;++side) for(int joint=0;joint<4;++joint) {
        const int id=ids[side][joint];
        if(id<0 || id>=n || g_armMask[id] || (joint && bones[id].parent!=ids[side][joint-1])) {
            planner.Reset();return false;
        }
    }
    // The captured first-person knees/ankles are static. If a native animation
    // starts changing them (e.g. a scripted transition), yield rather than fight it.
    for(int side=0;side<2;++side) for(int joint=0;joint<2;++joint) {
        const int index=side*2+joint;
        const float* local=bones[ids[side][joint+1]].local;
        for(int k=0;k<16;++k) if(fabsf(local[k]-previousLocal[index][k])>.001f) quietSince=now;
        memcpy(previousLocal[index],local,64);
    }
    if(now-quietSince<.25) { planner.Reset();return false; }
    Input input;input.allowed=true;input.owner=(uintptr_t)bones;input.generation=frame.source.generation;input.seconds=now;
    input.root=Add(Read3(root.m[3]),Read3(origin));
    input.forward=frame.game.Direction(fc2vr::body_yaw::TorsoForward(frame.bodyHeadingValid,frame.transferredBodyYaw,frame.headF));
    const SurfaceFrame floor{ReadBargePose().Walking()};
    const bool onDeck=floor.pose.tick!=0;
    static bool wasOnDeck=false;
    if(onDeck!=wasOnDeck) {planner.Reset();previousRootTime=0;wasOnDeck=onDeck;}
    const auto probeRoot=onDeck?floor.Point(input.root):input.root;
    Vec3 probeLead{};
    if(previousRootTime>0 && now>previousRootTime && now-previousRootTime<.2) {
        probeLead=Scale(Subtract(probeRoot,previousRoot),float(.10/(now-previousRootTime)));probeLead.z=0;
        const float distance=Length(probeLead);if(distance>.35f) probeLead=Scale(probeLead,.35f/distance);
    }
    if(onDeck) probeLead=floor.WorldVector(probeLead);
    previousRoot=probeRoot;previousRootTime=now;
    LegGroundRequest request;request.owner=input.owner;request.generation=input.generation;request.seconds=now;
    for(int side=0;side<2;++side) {
        const auto ankle=Read3(world[ids[side][2]].m[3]);
        const auto toe=Read3(world[ids[side][3]].m[3]);
        input.clearance[side]=std::clamp(ankle.z-toe.z+.015f,.06f,.23f);
        input.ankle[side]=Add(ankle,Read3(origin));
        // The unanimated first-person bind pose has fully straight legs swept
        // backward (~28 cm). Centre the walking stance beneath each hip so a
        // planted foot can remain reachable as the body moves in either direction.
        input.ankle[side].x=world[ids[side][0]].m[3][0]+origin[0];
        input.ankle[side].y=world[ids[side][0]].m[3][1]+origin[1];
        request.sole[side]=input.ankle[side];request.sole[side].z-=input.clearance[side];
        // Probe toward the upcoming landing, reducing plane extrapolation and
        // avoiding stale ground behind the body during fast movement.
        request.sole[side]=Add(request.sole[side],probeLead);
    }
    Lock();g_legRequest=request;const auto sample=g_legGround;Unlock();
    if(sample.owner!=input.owner || sample.generation!=input.generation || now-sample.seconds>.2 || now<sample.seconds) {
        planner.Reset();return false;
    }
    for(int side=0;side<2;++side) input.ground[side]=sample.ground[side];
    const auto output=onDeck?floor.World(planner.Update(floor.Local(input))):planner.Update(input);
    if(!output.valid) return false;
    M4 original[2][3],posed[2][3];
    for(int side=0;side<2;++side) {
        for(int j=0;j<3;++j) original[side][j]=world[ids[side][j]];
        const Vec3 hip=Read3(original[side][0].m[3]),knee=Read3(original[side][1].m[3]),ankle=Read3(original[side][2].m[3]);
        const auto target=Subtract(output.ankle[side],Read3(origin));
        const auto solved=Solve(hip,target,input.forward,Length(Subtract(knee,hip)),Length(Subtract(ankle,knee)));
        if(!solved.valid) { planner.Reset();return false; }
        float h[3],k[3],a[3];Put3(h,hip);Put3(k,solved.knee);Put3(a,solved.ankle);
        posed[side][0]=AimSegment(original[side][0],original[side][0].m[3],original[side][1].m[3],h,k);
        posed[side][1]=AimSegment(original[side][1],original[side][1].m[3],original[side][2].m[3],k,a);
        // Keep the planted foot's heading while the torso turns; swing it to the
        // new heading. Preserve model scale and the original foot/boot shape.
        Vec3 currentForward{},right{};
        if(!fc2vr::tracking::HeadFacing(input.forward,currentForward,right)) return false;
        const float up[3]={0,0,1};
        const float yaw=fc2vr::tracking::BodyYawDelta(currentForward,output.forward[side]);
        M4 foot=Mul(original[side][2],RotMat(up,yaw));Put3(foot.m[3],solved.ankle);
        posed[side][2]=foot;
    }
    // Carry toe/twist/helper descendants with the segment they belong to. Never
    // touch local animation matrices, the camera, arms, root or physics controller.
    for(int side=0;side<2;++side) {
        M4 delta[3];
        for(int j=0;j<3;++j) { M4 inv;if(!Inv(original[side][j],inv)) return false;delta[j]=Mul(inv,posed[side][j]); }
        for(int i=0;i<n;++i) {
            for(int ancestor=i,guard=0;ancestor>=0 && ancestor<n && guard<64;ancestor=bones[ancestor].parent,++guard) {
                int segment=-1;
                for(int j=0;j<3;++j) if(ancestor==ids[side][j]) segment=j;
                if(segment>=0 && !g_armMask[i] && g_follow[i]<0) { world[i]=Mul(world[i],delta[segment]);written[i]=true;break; }
            }
        }
    }
    static double lastLog=0;static unsigned reports=0;
    if(now-lastLog>5 && reports<30) { lastLog=now;++reports;LOG("walking legs: planted, steps=%u swing=%d groundZ=%.3f/%.3f",output.steps,output.swinging,sample.ground[0].point.z,sample.ground[1].point.z); }
    return true;
}
#include "arms_unjam_contact.inl"
static void ApplyRepairHood(Bone* bones);
static bool ApplyRepairWrist(Bone* bones,int n,M4* world,int right,const Frame& f,const float* origin,int (&digits)[15]);
static void ApplyRepairFingers(M4* world,int right,const int (&digits)[15]);
static bool MatchRightFingers(const fc2vr::presentation::NativePistolPose* pose,Bone* bones,int n,int right,int (&digits)[15]);
static void ApplyRightFingers(const fc2vr::presentation::NativePistolPose* pose,M4* world,int right,const int (&digits)[15]);
namespace special_reload { static const fc2vr::presentation::NativePistolPose* PlantedWrist(const Frame& f,const float* origin,M4& wrist,bool* trackHands); }
static bool BoatFreeLeft(const Frame& f);
namespace late { static inline void UpdateHandSkin(Bone*,Bone*,int,const Frame&,const M4&,const M4*,const std::bitset<512>&); }
static void RememberPresentation(uint8_t* skel,uint8_t* gfx,Bone* bones,int n,const M4& root,const float* origin,const Frame& frame,uint64_t bodySequence,const fc2vr::presentation::SupportHold& support,const unjam_contact::Applied& contact,bool rightWristPinned,const fc2vr::tracking::Vec3 (&bendHints)[2],const fc2vr::tracking::NativeViewSample& native);
static void ApplyPaperMapGrip(const uint8_t* skel,Bone* bones,int n,M4* world,const Frame& f);
static void ApplyThrowableFingers(Bone* bones,int n,M4* world,const Frame& frame);
static void ApplyManualReloadFingers(Bone* bones,int n,M4* world,const Frame& frame);
static bool ManualChargingWrist(const Frame& frame,const Bone* bones,int count,int hand,const M4& right,const float* localOrigin,M4& left,float& blend,bool& trigger);
static bool SpecialPumpWrist(const Frame& frame,const M4& right,const float* localOrigin,M4& left);
static bool SightHandOffset(void* weapon, M4& offset);
static M4 MountBone(const Bone& bone) {
    M4 pose;
    memcpy(pose.m,bone.model,64);
    pose.m[0][3]=pose.m[1][3]=pose.m[2][3]=0;
    pose.m[3][3]=1;
    return pose;
}
#include "arms_prone.inl"
static void WriteMountBone(Bone& bone,const M4& pose) {
    for(int row=0;row<4;++row) memcpy(bone.model+4*row,pose.m[row],3*sizeof(float));
}

// Keep the last rendered local rig during the native transfer. Work on
// the model matrices only; the native Camera bone and animation run normally.
struct MountTransferPose {
    const Bone* bones=nullptr;
    uint8_t* graphics=nullptr;
    int count=0;
    uint64_t tick=0;
    bool mounted=false;
    M4 world{},model[512]{};
    fc2vr::tracking::MountSupport carrier{};
};
static MountTransferPose g_transferPose[2];
static SRWLOCK g_transferPoseLock=SRWLOCK_INIT;
static void RememberMountTransferPose(const Bone* bones,int count,uint8_t* gfx,const M4& world,
                                     const float* origin,const fc2vr::tracking::MountSupport& carrier,bool mounted) {
    AcquireSRWLockExclusive(&g_transferPoseLock);
    auto& last=g_transferPose[mounted?1:0];
    last.bones=bones;last.graphics=gfx;last.count=count;last.mounted=mounted;last.tick=GetTickCount64();
    last.carrier=carrier;last.world=world;
    for(int i=0;i<3;++i)last.world.m[3][i]+=origin[i];
    for(int i=0;i<count;++i)last.model[i]=MountBone(bones[i]);
    ReleaseSRWLockExclusive(&g_transferPoseLock);
}
static bool ShowMountTransferPose(Bone* bones,int count,int camera,uint8_t* gfx,const M4& world,const M4& inverse,
                                 fc2vr::tracking::MountTransfer transfer) {
    using namespace fc2vr::tracking;
    const auto support=MountedSupport();
    AcquireSRWLockShared(&g_transferPoseLock);
    const auto& last=g_transferPose[transfer==MountTransfer::Exit?1:0];
    const bool valid=last.bones==bones && last.graphics==gfx && last.count==count
        && last.mounted==(transfer==MountTransfer::Exit) && GetTickCount64()-last.tick<=1800;
    if(valid) {
        const float up[3]={0,0,1};
        const bool carry=SameMountCarrier(last.carrier,support);
        auto position=Read3(last.world.m[3]);
        M4 previous=last.world,rotationInverse=inverse;
        Put3(previous.m[3],{});Put3(rotationInverse.m[3],{});
        if(carry) {
            previous=Mul(previous,RotMat(up,support.yaw-last.carrier.yaw));
            position=MountCarrierPoint(position,last.carrier,support);
        }
        Put3(previous.m[3],Subtract(position,Read3(world.m[3])));
        const auto heldModel=Mul(previous,rotationInverse);
        for(int i=0;i<count;++i)if(i!=camera)WriteMountBone(bones[i],Mul(last.model[i],heldModel));
    }
    ReleaseSRWLockShared(&g_transferPoseLock);
    return valid;
}

// Keep the gunner at the station while the barrel elevates. Fit the arms
// between the braced body and the native wrists on the handles.
static void PoseMountedGunner(Bone* bones,int count,int camera,uint8_t* gfx,const M4& world,const M4& inverse,fc2vr::tracking::Vec3 forward) {
    const auto support=MountedSupport();
    const bool rover=support.RoverRail();
    if(!support.generation || (support.rail && !rover) || controls::LoadingControls() || LoadingTransition())return;
    if(!fc2vr::shoulder::Finite(forward) || std::hypot(forward.x,forward.y)<.05f)return;
    const float heading=atan2f(forward.y,forward.x);
    const auto origin=Read3(world.m[3]);
    if(!fc2vr::shoulder::Finite(origin))return;

    struct PivotPose {
        const Bone* rig=nullptr;
        uint8_t* graphics=nullptr;
        uint64_t generation=0;
        int count=0;
        M4 orientation{},neutral[512]{};
        float heading=0;
        fc2vr::tracking::MountSupport carrier;
        fc2vr::tracking::Vec3 stationOrigin{};
        fc2vr::tracking::MountedSeatView seat;
        ULONGLONG lastReport=0;
        unsigned reports=0;
    };
    static PivotPose pose;
    static SRWLOCK lock=SRWLOCK_INIT;
    AcquireSRWLockExclusive(&lock);
    fc2vr::tracking::GameBasis station;
    station.P=origin;
    static unsigned pivotRevision=0;
    if(PoseChanged(pivotRevision) || pose.generation!=support.generation || pose.rig!=bones || pose.graphics!=gfx || pose.count!=count
        || pose.carrier.id!=support.id || pose.carrier.rigRoot!=support.rigRoot) {
        pose.rig=bones;pose.graphics=gfx;pose.generation=support.generation;pose.count=count;
        pose.heading=heading;pose.orientation=world;Put3(pose.orientation.m[3],{});
        pose.carrier=support;pose.stationOrigin=origin;pose.seat={};pose.lastReport=0;
        for(int i=0;i<count;++i) pose.neutral[i]=MountBone(bones[i]);
    }
    using namespace fc2vr::tracking;
    if(rover) station.P=MountCarrierPoint(pose.stationOrigin,pose.carrier,support);
    else pose.seat.Update(station,support,true,false);
    const float up[3]={0,0,1};
    M4 root=Mul(pose.orientation,RotMat(up,heading-pose.heading));
    Put3(root.m[3],Subtract(station.P,origin));
    M4 modelInverse=inverse;Put3(modelInverse.m[3],{});
    const M4 neutralToModel=Mul(root,modelInverse);

    int joints[2][4]={{g_slot[19],g_slot[18],g_slot[17],g_slot[20]},{g_slot[15],g_slot[14],g_slot[13],g_slot[12]}};
    M4 armChange[2][3]{};
    bool armValid[2]{};
    for(int side=0;side<2;++side) {
        const auto& joint=joints[side];
        if(std::any_of(joint,joint+4,[count](int id){return id<0 || id>=count;}))continue;
        M4 native[4],shown[3],inv[3];
        for(int i=0;i<4;++i) native[i]=MountBone(bones[joint[i]]);
        const auto start=Read3(native[1].m[3]),elbow=Read3(native[2].m[3]),wrist=Read3(native[3].m[3]);
        const auto shoulder=Mul(pose.neutral[joint[1]],neutralToModel);
        const auto solve=fc2vr::walking::Solve(Read3(shoulder.m[3]),wrist,Subtract(elbow,start),
            fc2vr::walking::Length(Subtract(elbow,start)),fc2vr::walking::Length(Subtract(wrist,elbow)));
        if(!solve.valid || !Inv(native[0],inv[0]) || !Inv(native[1],inv[1]) || !Inv(native[2],inv[2]))continue;
        float newElbow[3];Put3(newElbow,solve.knee);
        shown[0]=Mul(pose.neutral[joint[0]],neutralToModel);
        shown[1]=AimSegment(native[1],native[1].m[3],native[2].m[3],shoulder.m[3],newElbow);
        shown[2]=AimSegment(native[2],native[2].m[3],native[3].m[3],newElbow,native[3].m[3]);
        for(int i=0;i<3;++i) armChange[side][i]=Mul(inv[i],shown[i]);
        armValid[side]=true;
    }
    const int chest=g_chestBone;
    const auto now=GetTickCount64();
    const bool report=rover && chest>=0 && chest<count && pose.reports<80 && now-pose.lastReport>=250 && g_diagLog;
    const float nativeChestZ=report?Mul(MountBone(bones[chest]),world).m[3][2]:0;
    for(int i=0;i<count;++i) {
        if(i==camera)continue;
        if(!g_armMask[i] && g_follow[i]<0) {
            WriteMountBone(bones[i],Mul(pose.neutral[i],neutralToModel));
            continue;
        }
        for(int side=0;side<2;++side) {
            if(!armValid[side])continue;
            const auto& joint=joints[side];
            int segment=-1;
            for(int parent=g_follow[i]>=0?g_follow[i]:i,guard=0;parent>=0 && parent<count && guard<64;
                parent=bones[parent].parent,++guard) {
                if(parent==joint[3])break;
                if(parent==joint[0]){segment=0;break;}
                if(parent==joint[1]){segment=1;break;}
                if(parent==joint[2]){segment=2;break;}
            }
            if(segment>=0) {
                WriteMountBone(bones[i],Mul(MountBone(bones[i]),armChange[side][segment]));
                break;
            }
        }
    }
    if(report) {
        pose.lastReport=now;++pose.reports;
        const float presentedChestZ=Mul(MountBone(bones[chest]),world).m[3][2];
        LOG("Rover gunner: chestZ=%.3f nativeChestZ=%.3f pitch=%.1f arms=%d/%d",
            presentedChestZ,nativeChestZ,std::asin(std::clamp(forward.z,-1.f,1.f))*57.2957795f,armValid[0],armValid[1]);
    }
    ReleaseSRWLockExclusive(&lock);
}
#include "arms_driver_wheel.inl"

static bool PlaceWheelArm(const Bone* bones,int count,int camera,const M4& world,M4* shown,
    const fc2vr::wheel::Rim& rim,int side,float angle,const M4& wheelWrist,bool leftHanded,std::bitset<512>* written=nullptr) {
    const int ids[4]={g_slot[side?15:19],g_slot[side?14:18],g_slot[side?13:17],g_slot[side?12:20]};
    if(std::any_of(ids,ids+4,[count](int id){return id<0 || id>=count;})) return false;
    M4 native[4],target[4],change[4];
    for(int i=0;i<4;++i) native[i]=Mul(MountBone(bones[ids[i]]),world);
    const auto turn=Mul(Mul(Translate(-rim.center.x,-rim.center.y,-rim.center.z),RotMat(&rim.normal.x,angle)),
        Translate(rim.center.x,rim.center.y,rim.center.z));
    target[3]=Mul(wheelWrist,turn);
    using namespace fc2vr::tracking;
    const int base=side^int(leftHanded);
    const int bodyIds[]={g_slot[base?15:19],g_slot[base?14:18],g_slot[base?13:17],g_slot[base?12:20]};
    if(std::any_of(bodyIds,bodyIds+4,[count](int id){return id<0 || id>=count;})) return false;
    M4 body[4];
    for(int i=0;i<4;++i) body[i]=leftHanded?Mul(MountBone(bones[bodyIds[i]]),world):native[i];
    const auto shoulder=Read3(body[1].m[3]),elbow=Read3(body[2].m[3]),wrist=Read3(body[3].m[3]);
    const auto upper=Subtract(elbow,shoulder),fore=Subtract(wrist,elbow);
    const auto solved=fc2vr::walking::Solve(shoulder,Read3(target[3].m[3]),upper,
        fc2vr::walking::Length(upper),fc2vr::walking::Length(fore));
    if(!solved.valid) return false;
    // The IK solver limits reach. Carry the shoulder and clavicle with
    // the hand on the far bar, instead of stretching from the solved elbow
    // to an unreachable wrist. Both segments keep their native lengths.
    const auto pull=rim.handlebars?Subtract(Read3(target[3].m[3]),solved.ankle):Vec3{};
    const auto socket=Add(shoulder,pull),hinge=Add(solved.knee,pull);
    target[0]=native[0];Put3(target[0].m[3],Add(Read3(body[0].m[3]),pull));
    target[1]=AimSegment(native[1],native[1].m[3],native[2].m[3],&socket.x,&hinge.x);
    target[2]=AimSegment(native[2],native[2].m[3],native[3].m[3],&hinge.x,target[3].m[3]);
    for(int i=0;i<4;++i) {
        M4 inverse;
        if(!Inv(native[i],inverse)) return false;
        change[i]=Mul(inverse,target[i]);
    }
    for(int i=0;i<count;++i) {
        if(!fc2vr::presentation::NativeWheelBone(bones,count,i,camera,g_follow,g_slot[19],g_slot[15],1u<<side)) continue;
        for(int node=g_follow[i]>=0?g_follow[i]:i,hops=0;node>=0 && node<count && hops<count;node=bones[node].parent,++hops) {
            const auto part=std::find(ids,ids+4,node);
            if(part==ids+4)continue;
            shown[i]=Mul(Mul(MountBone(bones[i]),world),change[part-ids]);
            if(written) written->set(i);
            break;
        }
    }
    return true;
}

static bool RecoilRead(uintptr_t address,void* data,size_t size) {
    return fc2vr::diagnostics::CopyReadable(address,data,size)==size;
}
static void RecordWeaponRecoil(uintptr_t weapon,void* pawn,const char* route,int pellets=1) {
    if(!weapon || !pawn || pawn!=g_pawn || !WeaponAttachmentAllowed()) return;
    Lock();
    const auto& f=g_frame;
    if((uintptr_t)g_curWeapon==weapon && (uintptr_t)f.weapon==weapon && f.valid
        && f.handAuthority && !f.handSynth && xr::InputCurrent(f.source,1)) {
        const auto user=(uintptr_t)pawn;
        if(g_weaponRecoil.weapon!=weapon || g_weaponRecoil.pawn!=user || g_weaponRecoil.room!=f.roomEpoch
            || !fc2vr::authority::SameContext(g_weaponRecoil.source,f.source,1)) g_weaponRecoil={};
        g_weaponRecoil.weapon=weapon;g_weaponRecoil.pawn=user;g_weaponRecoil.room=f.roomEpoch;g_weaponRecoil.source=f.source;
        g_weaponRecoil.pulse.Shot(QpcSec()*1000.0,fc2vr::recoil::ShotMotion(g_typeKey,pellets));
        DLOG("weapon recoil: %s confirmed, key=%08x pellets=%d",route,(uint32_t)g_typeKey,pellets);
    }
    Unlock();
}

// Emptying the clip can start native reload on the very next frame. Let
// the already-fired shot finish on the fresh wrist and attachment while the
// reload progresses. Holstering, a jam or a physical reload take priority.
static bool ReloadBlocksShotPresentation(const Frame& f) {
    if(!ReloadActive()) return false;
    if(!g_reloadOn || !f.weapon || f.weapon!=g_curWeapon || !WeaponAttachmentAllowed()
        || !f.handAuthority || f.handSynth || f.fittingHands || WeaponJammed()
        || PhysicalUnjamActive() || ManualAmmoHandBusy()) return true;
    Lock();
    const bool shot=g_weaponRecoil.weapon==(uintptr_t)f.weapon && g_weaponRecoil.pawn==(uintptr_t)g_pawn
        && g_weaponRecoil.room==f.roomEpoch && fc2vr::authority::SameContext(g_weaponRecoil.source,f.source,1)
        && g_weaponRecoil.pulse.Active(QpcSec()*1000.0);
    Unlock();
    return !shot;
}

struct DrawRecoil {
    float pitch=0;
    fc2vr::tracking::Vec3 forward{},up{};
};
static DrawRecoil SampleDrawRecoil(const Frame& f) {
    using namespace fc2vr;
    namespace rigs=fc2vr::special_reload;
    if(!f.weapon || f.weapon!=g_curWeapon || !f.handAuthority || f.handSynth || f.fittingHands
        || !WeaponAttachmentAllowed() || PhysicalUnjamActive() || !xr::InputCurrent(f.source,1)) return {};
    const auto key=static_cast<uint32_t>(g_typeKey);
    recoil::Pulse pulse;
    auto forward=f.game.Direction({-f.aimB[0],-f.aimB[1],-f.aimB[2]});
    auto up=f.game.Direction(Read3(f.aimU));
    const auto user=reinterpret_cast<uintptr_t>(g_pawn);
    const auto owner=reinterpret_cast<uintptr_t>(f.weapon);
    const double now=QpcSec()*1000.0;
    Lock();
    if(key==rigs::FlameHoldKey && g_curWeapon==f.weapon && g_pawn) {
        // A flame stream consumes fuel in ticks. Observe the live clip so an
        // empty tank, a held trigger during reload, or a tank swap cannot kick.
        uint32_t controller=0;int fuel=-1;
        const bool known=weapons::ReadFireField(owner,0x24,controller,RecoilRead)
            && weapons::ReadFireField(controller,0x20,fuel,RecoilRead) && fuel>=0;
        if(g_weaponRecoil.weapon==owner && g_weaponRecoil.pawn==user && g_weaponRecoil.room==f.roomEpoch
            && authority::SameContext(g_weaponRecoil.source,f.source,1)) {
            if(known && g_weaponRecoil.fuelController==controller && fuel<g_weaponRecoil.fuel && f.rTrigger>.35f
                && now>=g_weaponRecoil.fuelAt && now-g_weaponRecoil.fuelAt<=authority::MaxAgeMs) g_weaponRecoil.pulse.Shot(now,recoil::Motion::LongGun);
        } else g_weaponRecoil={};
        g_weaponRecoil.weapon=owner;g_weaponRecoil.pawn=user;g_weaponRecoil.room=f.roomEpoch;g_weaponRecoil.source=f.source;
        g_weaponRecoil.fuelController=controller;g_weaponRecoil.fuel=known?fuel:-1;g_weaponRecoil.fuelAt=now;
    }
    if(g_weaponRecoil.weapon==owner && g_weaponRecoil.pawn==user && g_weaponRecoil.room==f.roomEpoch
        && g_curWeapon==f.weapon && authority::SameContext(g_weaponRecoil.source,f.source,1)) {
        pulse=g_weaponRecoil.pulse;
        if(g_shotWeapon==f.weapon && g_shotValid && !g_shotSynth && g_rayTick
            && GetTickCount()-g_rayTick<=authority::MaxAgeMs && authority::SameContext(g_shotSource,f.source,1)) {
            forward=f.game.Direction(Read3(g_rayRefD));
            up=f.game.Direction(Read3(g_rayRefU));
        }
    }
    Unlock();
    if(!pulse.Active(now) || !shoulder::Unit(forward)) return {};
    auto kind=rigs::Kind::None;
    if(key==rigs::FlameHoldKey) kind=rigs::Kind::Flame;
    else if(auto* rig=g_wSkel;rig && !IsBadReadPtr(rig+0x20,16)) {
        const auto* model=*reinterpret_cast<Bone**>(rig+0x20);
        const int count=*reinterpret_cast<int*>(rig+0x2C);
        if(model && count>0 && count<=32 && !IsBadReadPtr(model,count*sizeof(Bone))) {
            if(const auto* type=rigs::Match(model,count)) kind=type->kind;
        }
    }
    const float strength=recoil::Profile(key,HeldLauncherRig(),kind,pulse.motion);
    const float gain=pulse.At(now,std::min(1.45f,7.f/strength));
    return {recoil::Pitch(strength,gain,f.twoHand,controls::SightsUp()),forward,up};
}

static void Apply(uint8_t* skel) {
    DiagSkel(skel); if (skel == g_playerSkel) SmallSkelSweep(); if (g_c.phoneDiag) PhoneDiagReport();
    if (skel && skel != g_playerSkel) {
        if (VehicleRepairRequested()) ApplyRepairHood(*reinterpret_cast<Bone**>(skel+0x20));
        if (skel == g_wSkel) {
            static int reports=0;
            if(reports++<3) LOG("arms: held weapon skeleton %p updated through the hierarchy hook",skel);
        }
        return;
    }
    if (!skel) return;
    Bone* bones = *(Bone**)(skel + 0x20); int n = *(int*)(skel + 0x2C);
    if (!bones || n <= 0 || n > 512) return;
    int cam = g_slot[0], rh = g_slot[12];
    if (cam < 0 || cam >= n || rh < 0 || rh >= n) return;
    uint8_t* gfx = (uint8_t*)g_playerGfx; if (!gfx) return;
    if (skel != g_maskSkel || n != g_maskCount) BuildMask(skel, bones, n);
    // A yaw transfer can occur between animation workers and the camera owner.
    // Accept its compensation only if the root/view capture straddles no write.
    AcquireSRWLockShared(&g_bodyYawLock);
    const auto yawReference=g_bodyYaw.reference;
    const auto yawOwner=g_bodyYaw.owner;
    const float yawTransfer=g_bodyYaw.transferred;
    ReleaseSRWLockShared(&g_bodyYawLock);
    // world matrix of the skeleton
    M4 W; memcpy(W.m, gfx + 0x170, 64); W.m[0][3] = W.m[1][3] = W.m[2][3] = 0; W.m[3][3] = 1;
    TraceNativeLegMotion(skel,bones,n,W);
    M4 Winv; if (!Inv(W, Winv)) return;
    // camera bone in world
    M4 camM; memcpy(camM.m, bones[cam].model, 64); camM.m[0][3] = camM.m[1][3] = camM.m[2][3] = 0; camM.m[3][3] = 1;
    M4 camW = Mul(camM, W);
    fc2vr::tracking::Vec3 anatomicalEye{};
    const bool anatomicalEyeValid=g_headRootBone>=0 && g_headRootBone<n
        && (controls::MountedWeapon() || TurretExitTransition());
    if(anatomicalEyeValid) {
        // Head Root carries the face independently of cinematic Camera keys.
        // Use the midpoint above the collar and slightly ahead of the eye
        // sockets so both eyes stay outside the face when looking around.
        M4 headRoot;memcpy(headRoot.m,bones[g_headRootBone].model,64);
        const auto worldHead=Mul(headRoot,W);
        const float localEye[3]={0,.145f,.11f};
        float point[3];XformPt(worldHead,localEye,point);anatomicalEye=Read3(point);
    }
    fc2vr::tracking::NativeViewSample nativeView;
    nativeView.driverSeat=controls::DriverSidearmSeat();
    nativeView.driverSidearmAnimation=DriverSidearmAnimating(nativeView.driverSeat);
    if(nativeView.driverSeat && g_permOk) {
        float forward[3]{};
        for(int row=0;row<3;++row) for(int axis=0;axis<3;++axis)
            forward[axis]+=g_perm[1][row]*camW.m[row][axis];
        nativeView.driverCameraForward=Read3(forward);
    }
    if(gameaddr::Verified()) {
        uint8_t* pawn=g_pawn;
        uint8_t* pd=pawn && !IsBadReadPtr(pawn+0x10,4) ? *(uint8_t**)(pawn+0x10) : nullptr;
        if(pd && !IsBadReadPtr(pd+0x178,24) && !IsBadReadPtr(pd+0x308,24)
            && !IsBadReadPtr(pd+0x1E4,4) && !IsBadReadPtr(pd+0x374,4)) {
            memcpy(nativeView.angles.data(),pd+0x178,24);memcpy(nativeView.angles.data()+6,pd+0x308,24);
            nativeView.desiredStance=*(uint32_t*)(pd+0x1E4);nativeView.effectiveStance=*(uint32_t*)(pd+0x374);
            nativeView.pawnData=(uintptr_t)pd;nativeView.timeMs=QpcSec()*1000;nativeView.valid=true;
            for(float a:nativeView.angles) nativeView.valid=nativeView.valid && std::isfinite(a);
        }
    }
    AcquireSRWLockShared(&g_bodyYawLock);
    if(nativeView.valid && g_bodyYaw.calibrated && g_bodyYaw.owner==reinterpret_cast<uintptr_t>(g_pawn)
        && g_bodyYaw.owner==yawOwner && g_bodyYaw.reference==yawReference && g_bodyYaw.transferred==yawTransfer) {
        nativeView.bodyYawReference=g_bodyYaw.reference;nativeView.transferredBodyYaw=g_bodyYaw.transferred;
    }
    ReleaseSRWLockShared(&g_bodyYawLock);
    uint64_t bodySequence = 0;
    nativeView.shotKickIsolated=IsolatesOnFootShotView();
    {
        Lock();
        nativeView.shotSequence=g_shotSequence;nativeView.shotTimeMs=g_shotTimeMs;
        nativeView.weapon=(uintptr_t)g_curWeapon;
        for (int i = 0; i < 3; ++i) { for (int k = 0; k < 3; ++k) g_camBoneRot[i][k] = camW.m[i][k]; g_camBonePos[i] = camW.m[3][i]; }
        g_bodyHistory.Publish(Read3(g_camBonePos), &W.m[0][0], (uintptr_t)skel, (uintptr_t)gfx, QpcSec()*1000.0,nativeView,anatomicalEye,anatomicalEyeValid);
        bodySequence = g_bodyHistory.Capture().latest.sequence;
        InterlockedIncrement(&g_camBoneSeq);
        Unlock();
    }
    if (!g_dumped && g_c.dump) { g_dumped = true; Dump(bones, n); }
    // Keep publishing the parked body from its native hierarchy during flight.
    if(freecam::Active()) return;
    if (!g_c.weaponInHand || !g_permOk) return;
    Frame f; fc2vr::tracking::Vec3 roomTotal{}; uint64_t roomEpoch=0;
    Lock(); f = g_frame; roomTotal=g_roomLedger.Total();roomEpoch=g_roomLedger.Epoch();Unlock();
    CaptureRig('N',skel,gfx,bodySequence,&f);
    if (!f.valid) { InterlockedIncrement(&g_pd.noFrame); return; }
    const auto transfer=VisualMountTransfer();
    if(transfer!=fc2vr::tracking::MountTransfer::None) {
        if(ShowMountTransferPose(bones,n,cam,gfx,W,Winv,transfer)) {
            Lock();g_shotValid=false;Unlock();
            return;
        }
    }
    if(controls::MountedWeapon()) {
        float forward[3]{};
        for(int row=0;row<3;++row) for(int axis=0;axis<3;++axis)
            forward[axis]+=g_perm[1][row]*camW.m[row][axis];
        PoseMountedGunner(bones,n,cam,gfx,W,Winv,Read3(forward));
    }
    // A controller profile event can reset action authority while both the
    // head and the stored map poses are usable. Keep this local to the solve.
    const bool keepMapHands=(f.mapRightHeld || f.mapLeftHeld) && f.roomEpoch==roomEpoch && MapHandHoldIsCurrent(f);
    f.mapRightHeld=keepMapHands && f.mapRightHeld;
    f.mapLeftHeld=keepMapHands && f.mapLeftHeld;
    f.handValid=f.handValid || f.mapRightHeld;
    f.leftValid=f.leftValid || f.mapLeftHeld;
    if (!f.handValid) { InterlockedIncrement(&g_pd.noHand); return; }
    const bool swimming=Swimming();
    const bool monocularFreeLeft=f.map && controls::MonocularOut() && !f.phone;
    const bool swimHands=swimming && !g_curWeapon && !f.map && !f.phone;
    const bool phoneMode=f.phone && !g_curWeapon;
    // Walking interiors may leave the native weapon on the wrist even though
    // the local inventory presentation has already hidden its model.
    const bool interiorFree=controls::WalkingBriefing() && !f.map && !f.phone
        && !f.twoHand && !controls::LoadingControls() && !controls::MenuControls()
        && !WeaponVisibleForHud() && !ReloadActive();
    const bool emptyRight=!g_curWeapon || interiorFree;
    static thread_local M4 swimNeutral[2]{};
    static thread_local bool haveSwimNeutral[2]{};
    static thread_local const Bone* swimRig=nullptr;
    if(!swimHands && !monocularFreeLeft && !phoneMode && !interiorFree) swimRig=nullptr;
    else if(swimRig!=bones) {
        swimRig=bones;
        const bool saved=LoadHold(0xFFFFFFFFu,swimNeutral[1],swimNeutral[0],nullptr,nullptr);
        const int wrists[]={g_slot[20],rh};
        for(int side=0;side<2;++side) {
            haveSwimNeutral[side]=(saved && fc2vr::shoulder::Unit(Read3(swimNeutral[side].m[0]))
                && fc2vr::shoulder::Unit(Read3(swimNeutral[side].m[1])) && fc2vr::shoulder::Unit(Read3(swimNeutral[side].m[2]))
                && fc2vr::shoulder::Finite(Read3(swimNeutral[side].m[3])))
                || SwimHandOrientation(bones,n,wrists[side],side,swimNeutral[side]);
        }
        DLOG("hands: tracked wrist basis left=%d right=%d saved=%d phone=%d",haveSwimNeutral[0],haveSwimNeutral[1],saved,phoneMode);
    }
    // v232 precision: the world is ~3 km across and floats hold ~0.24 mm there. Every arm matrix product in world
    // coordinates rounded to that grid and the errors added up to 1-2 mm of noise per frame on the free hand and the
    // forearms (seen as the arms "shivering"). The arm work below runs in a local frame centred near the player
    // (moved in 64 m steps); world outputs add the origin back.
    float O[3];
    {   static float o[3]; static bool have = false;
        float t[3] = { W.m[3][0], W.m[3][1], W.m[3][2] };
        if (!have || fabsf(t[0] - o[0]) > 200 || fabsf(t[1] - o[1]) > 200 || fabsf(t[2] - o[2]) > 200) {
            for (int k = 0; k < 3; ++k) o[k] = floorf(t[k] / 64.0f + 0.5f) * 64.0f; have = true; }
        memcpy(O, o, 12);
        if (!g_c.localFrame) O[0] = O[1] = O[2] = 0;
    }
    for (int k = 0; k < 3; ++k) { W.m[3][k] -= O[k]; camW.m[3][k] -= O[k]; }
    if (!Inv(W, Winv)) return;
    camW = Mul(camM, W);
    f.game.P.x -= O[0]; f.game.P.y -= O[1]; f.game.P.z -= O[2];
    f.gameplay.P.x-=O[0];f.gameplay.P.y-=O[1];f.gameplay.P.z-=O[2];
    if (f.bonePubValid) for (int k = 0; k < 3; ++k) f.bonePub[k] -= O[k];
    f.gameplayCameraAnchor=fc2vr::tracking::Subtract(f.gameplayCameraAnchor,Read3(O));
    {   // diagnostic: the hands as animated, relative to the camera bone (which one moves during a phone call)
        static ULONGLONG lastD = 0; ULONGLONG tn = GetTickCount64();
        if (g_c.phoneDiag && !controls::NormalControls() && tn - lastD > 700) {
            lastD = tn;
            int hs[2] = { g_slot[20], g_slot[12] }; M4 ic; float rel[2][3] = {};
            if (Inv(camW, ic)) for (int s = 0; s < 2; ++s) if (hs[s] >= 0 && hs[s] < n) {
                M4 b; memcpy(b.m, bones[hs[s]].model, 64); b.m[0][3] = b.m[1][3] = b.m[2][3] = 0; b.m[3][3] = 1;
                M4 r = Mul(Mul(b, W), ic); for (int k = 0; k < 3; ++k) rel[s][k] = r.m[3][k];
            }
            LOG("phone diag: animated hands rel. camera  L %.2f %.2f %.2f  R %.2f %.2f %.2f  (weapon %p)", rel[0][0], rel[0][1], rel[0][2], rel[1][0], rel[1][1], rel[1][2], g_curWeapon);
        }
    }
    // camera frame (right, up, back) from the bone's axes
    float cr[3], cf[3], cu[3], cb[3], co[3];
    for (int k = 0; k < 3; ++k) {
        cr[k] = g_perm[0][0] * camW.m[0][k] + g_perm[0][1] * camW.m[1][k] + g_perm[0][2] * camW.m[2][k];
        cf[k] = g_perm[1][0] * camW.m[0][k] + g_perm[1][1] * camW.m[1][k] + g_perm[1][2] * camW.m[2][k];
        cu[k] = g_perm[2][0] * camW.m[0][k] + g_perm[2][1] * camW.m[1][k] + g_perm[2][2] * camW.m[2][k];
        cb[k] = -cf[k]; co[k] = camW.m[3][k];
    }
    Normalize(cr); Normalize(cu); Normalize(cb); Normalize(cf);
    // Published effective origin/basis, not the current animated Camera bone.
    // camW still owns animation mapping/calibration, never the tracking origin.
    // The skeleton may advance after the render-thread publication. Transfer
    // the published origin using its matched anchor: the root for stabilized
    // on-foot motion/vehicles, or the Camera bone for the native fallback.
    fc2vr::tracking::Vec3 bodyCorrection{};
    if (g_c.bodyClock && f.bonePubValid && !(controls::MortarControls() && MortarPlantRequested())) {
        const float* now = f.bonePubRoot ? W.m[3] : co;   // matched root: locomotion without reintroducing Camera-bone bob
        float d[3] = { now[0] - f.bonePub[0], now[1] - f.bonePub[1], now[2] - f.bonePub[2] };
        float dl = sqrtf(Dot3(d, d));
        static double sum = 0; static int cnt = 0, nLog = 0; static ULONGLONG lastL = 0;
        if (std::isfinite(dl) && dl < 1.5f) {
            const auto oldOrigin=f.game.P;
            bool transported=false,gameplayTransported=false;
            if (g_c.vehicleHandsFollowSeat && f.bonePubSeat && f.bonePubRoot) {
                if (f.bonePubSkeleton==(uintptr_t)skel && f.bonePubGraphics==(uintptr_t)gfx) {
                    auto from=f.bonePubTransform;
                    for (int k=0;k<3;++k) from[12+k]-=O[k];
                    if(f.driverSeatEye) {
                        transported=fc2vr::tracking::FollowVehicleSeat(f.game,from.data(),&W.m[0][0],f.game.F,0,true);
                        gameplayTransported=fc2vr::tracking::FollowVehicleSeat(f.gameplay,from.data(),&W.m[0][0],f.gameplay.F,0,true);
                    } else {
                        transported=fc2vr::tracking::FollowVehicleSeat(f.game,from.data(),&W.m[0][0],Read3(cf),f.transferredBodyYaw);
                        gameplayTransported=fc2vr::tracking::FollowVehicleSeat(f.gameplay,from.data(),&W.m[0][0],Read3(cf),f.transferredBodyYaw);
                    }
                }
                static unsigned moved=0,fallback=0;
                if (transported) ++moved; else ++fallback;
                if ((moved+fallback)%900==0) LOG("vehicle hand transport: %u applied, %u translation fallbacks",moved,fallback);
            }
            if (!f.bonePubSeat && f.bonePubRoot && f.bonePubSkeleton==(uintptr_t)skel && f.bonePubGraphics==(uintptr_t)gfx) {
                auto from=f.bonePubTransform;
                for(int k=0;k<3;++k) from[12+k]-=O[k];
                const auto physical=(f.roomEpoch==roomEpoch)
                    ? fc2vr::tracking::Subtract(roomTotal,f.roomApplied) : fc2vr::tracking::Vec3{};
                const bool lookMatched=f.comfortActive && !f.preserveShotHeading && nativeView.valid && f.nativeView.valid
                    && nativeView.pawnData==f.nativeView.pawnData && nativeView.weapon==f.nativeView.weapon
                    && nativeView.desiredStance==f.nativeView.desiredStance && nativeView.effectiveStance==f.nativeView.effectiveStance;
                const float lookDelta=nativeView.angles[2]-f.nativeView.angles[2];
                const bool yawMatched=nativeView.valid && f.nativeView.valid && nativeView.pawnData==f.nativeView.pawnData
                    && nativeView.bodyYawReference && nativeView.bodyYawReference==f.nativeView.bodyYawReference;
                const float physicalYaw=yawMatched?fc2vr::body_yaw::Wrap(nativeView.transferredBodyYaw-f.nativeView.transferredBodyYaw):0;
                if(!f.bodyHeadingValid || yawMatched) {
                    if(!f.gameplayCameraTransport)
                        gameplayTransported=fc2vr::tracking::FollowOnFootBody(f.gameplay,from.data(),&W.m[0][0],physical,nullptr,physicalYaw,f.preserveShotHeading);
                    transported=fc2vr::tracking::FollowOnFootBody(f.game,from.data(),&W.m[0][0],physical,
                        lookMatched?&lookDelta:nullptr,physicalYaw,f.preserveShotHeading);
                }
                if(yawMatched) f.transferredBodyYaw=nativeView.transferredBodyYaw;
            }
            if (!transported) { f.game.P.x+=d[0]; f.game.P.y+=d[1]; f.game.P.z+=d[2]; }
            if(f.gameplayCameraTransport) {
                const auto nativeStep=fc2vr::tracking::Subtract(Read3(co),f.gameplayCameraAnchor);
                if(fc2vr::tracking::DotProduct(nativeStep,nativeStep)<1.5f*1.5f)
                    f.gameplay.P=fc2vr::tracking::Add(f.gameplay.P,nativeStep);
            } else if(!gameplayTransported) {
                f.gameplay.P=fc2vr::tracking::Add(f.gameplay.P,Read3(d));
            }
            bodyCorrection=fc2vr::tracking::Subtract(f.game.P,oldOrigin);
            sum+=sqrtf(fc2vr::tracking::DotProduct(bodyCorrection,bodyCorrection)); ++cnt;
        }
        ULONGLONG tn = GetTickCount64();
        if (nLog < 30 && tn - lastL > 10000 && cnt) { ++nLog; lastL = tn; DLOG("body clock: hands moved with the body by %.1f mm per frame on average (%d frames)", sum / cnt * 1000.0, cnt); sum = 0; cnt = 0; }
    }
    g_dbgApplyP[0] = f.game.P.x + O[0]; g_dbgApplyP[1] = f.game.P.y + O[1]; g_dbgApplyP[2] = f.game.P.z + O[2]; g_dbgApplySeq = f.frameSequence;
    g_dbgApplyF[0] = f.game.F.x; g_dbgApplyF[1] = f.game.F.y; g_dbgApplyF[2] = f.game.F.z;
    auto toWorld = [&](const float* ref, float* out, bool point) {
        Put3(out, point ? f.game.Position(Read3(ref)) : f.game.Direction(Read3(ref)));
    };
    auto toRef = [&](const float* w, float* out) {
        Put3(out, f.game.ReferencePosition(Read3(w)));
    };
    if(const auto boat=controls::BoatDriver();boat && f.handAuthority && !f.handSynth && xr::InputCurrent(f.source,1)) {
        M4 wrist;memcpy(wrist.m,bones[rh].model,64);wrist.m[3][3]=1;
        const auto lever=Read3(Mul(wrist,W).m[3]);
        const auto grip=f.gameplay.Position(Read3(f.gripO));
        const auto offset=fc2vr::tracking::Subtract(grip,lever);
        const float reach=.18f*f.worldScale;
        controls::PublishBoatLeverReach(boat,f.source,fc2vr::tracking::DotProduct(offset,offset)<reach*reach);
    }
    if (controls::TurretGripped()) {
        RememberMountTransferPose(bones,n,gfx,W,O,MountedSupport(),true);
        const bool authority = (f.handSynth || (f.handAuthority && xr::InputCurrent(f.source, 1))) && f.weapon && f.weapon == g_curWeapon;
        Lock(); g_shotSource = f.source; g_shotWeapon = f.weapon; g_shotSynth = f.handSynth; g_shotValid = authority;
        g_crossbowBoreValid=g_crossbowSightValid=false;
        g_opticRay=g_trackedOptic=g_gustafBoreValid=false;g_scopeAim={};g_rayTick = GetTickCount(); Unlock();
        return;
    }
    float ar[3], au[3], ab[3], ao[3], grip[3];
    toWorld(f.aimR, ar, false); toWorld(f.aimU, au, false); toWorld(f.aimB, ab, false); toWorld(f.aimO, ao, true); toWorld(f.gripO, grip, true);
    M4 C = FromRows(cr, cu, cb, co), Cinv; if (!Inv(C, Cinv)) return;
    M4 Am = FromRows(ar, au, ab, ao);
    M4 Map = Mul(Cinv, Am);
    bool haveModelSight=false;
    const uint32_t rifleKey=f.weapon && f.weapon==g_curWeapon ? uint32_t(g_typeKey) : 0;
    namespace reloadRig=fc2vr::special_reload;
    const bool flame=rifleKey==reloadRig::FlameHoldKey;
    auto flameOrigin=reloadRig::FlameNozzleOrigin,flameForward=reloadRig::FlameNozzleForward;
    const auto* flameEntity=flame?HeldEnt():nullptr;
    if(flameEntity && GadgetEntity(g_wGfx)==flameEntity) {
        auto* sk=g_wSkel;
        if(sk && !IsBadReadPtr(sk+0x20,16) && *reinterpret_cast<int*>(sk+0x2C)==8) {
            const auto* parts=*reinterpret_cast<Bone**>(sk+0x20);
            if(parts && !IsBadReadPtr(parts,8*sizeof(Bone))) {
                const auto* rig=reloadRig::Match(parts,8);
                if(rig && rig->kind==reloadRig::Kind::Flame) {
                    const auto nozzle=MountBone(parts[reloadRig::FlameNozzleBone]);
                    reloadRig::FlameNozzle(&nozzle.m[0][0],flameOrigin,flameForward);
                }
            }
        }
    }
    Bone* launcherBones=nullptr;
    const auto launcherRig=f.weapon && f.weapon==g_curWeapon?HeldLauncherRig(&launcherBones):fc2vr::launchers::Rig::None;
    const bool gustaf=launcherRig==fc2vr::launchers::Rig::Gustaf;
    const bool bowHeld=!interiorFree && rifleKey && CrossbowPresentationEnabled() && controls::WeaponGripAllowsAttack();
    const auto* bowRight=bowHeld?g_crossbowHold.Find(1):nullptr;
    const auto* bowLeft=bowRight?g_crossbowHold.Find(2):nullptr;
    const auto rifleForegrip=bowLeft?Read3(bowLeft->wrist.data()+12):
        fc2vr::presentation::ScopedWeaponForegrip(rifleKey,launcherRig);
    const bool scopedRifle=rifleForegrip.x>0;
    fc2vr::presentation::Matrix gustafTube{},gustafScope{};
    if(gustaf) {
        memcpy(gustafTube.data(),launcherBones[fc2vr::launchers::GustafTubeBone].model,64);
        memcpy(gustafScope.data(),launcherBones[fc2vr::launchers::GustafScopeBone].model,64);
        for(auto* part:{&gustafTube,&gustafScope}) {
            (*part)[3]=(*part)[7]=(*part)[11]=0;(*part)[15]=1;
        }
    }
    // world matrices of the arm bones as animated
    static M4 Bw[512];
    static M4 Banim[512];
    for (int i = 0; i < n && i < 512; ++i) if (g_armMask[i]) { M4 b; memcpy(b.m, bones[i].model, 64); b.m[0][3] = b.m[1][3] = b.m[2][3] = 0; b.m[3][3] = 1; Bw[i] = Mul(b, W); Banim[i] = Bw[i]; }
    {   // A flat-screen firing clip also animates the clavicles, twist bones and
        // sleeve helpers. Feed the tracked arm solver its pre-shot rig while
        // that clip plays. The solver still follows both live controllers.
        static M4 relArm[512];
        static void* relWeapon=nullptr;
        static const void* relPawn=nullptr;
        static const void* relSkel=nullptr;
        static int relCount=0;
        static uint64_t relRoom=0;
        static bool haveRest=false;
        static ULONGLONG lastSample=0;
        const bool sameRig=relWeapon && relWeapon==g_curWeapon && relPawn==g_pawn && relSkel==skel
            && relCount==n && relRoom==f.roomEpoch;
        if(!sameRig) {
            relWeapon=g_curWeapon;relPawn=g_pawn;relSkel=skel;relCount=n;relRoom=f.roomEpoch;
            haveRest=false;lastSample=0;
        }
        const bool rl=ReloadActive();
        const bool trackedGun=nativeView.shotKickIsolated && f.handAuthority && !f.handSynth
            && WeaponAttachmentAllowed() && f.weapon && f.weapon==g_curWeapon
            && !f.fittingHands && !PhysicalUnjamActive() && !ManualAmmoHandBusy();
        bool firingPose=false;
        if(trackedGun) {
            Lock();
            const double age=QpcSec()*1000.0-g_weaponRecoil.pulse.firedAt;
            // The firing clip can start before the first projectile is emitted.
            // Hold the ready pose at trigger onset and through the native recovery.
            firingPose=f.rTrigger>.05f || (g_weaponRecoil.weapon==(uintptr_t)f.weapon && g_weaponRecoil.pawn==(uintptr_t)g_pawn
                && g_weaponRecoil.room==f.roomEpoch && age>=0 && age<650);
            Unlock();
        }
        for (int i = 0; i < n && i < 512; ++i) if (g_follow[i] >= 0) { M4 b; memcpy(b.m, bones[i].model, 64); b.m[0][3] = b.m[1][3] = b.m[2][3] = 0; b.m[3][3] = 1; g_folAnim[i] = Mul(b, W); }
        M4 icw;
        if (Inv(camW, icw)) {
            const auto now=GetTickCount64();
            if ((rl || firingPose) && haveRest) {
                for (int i=0;i<n && i<512;++i) {
                    if (g_armMask[i]) Bw[i]=Banim[i]=Mul(relArm[i],camW);
                    else if (g_follow[i]>=0) g_folAnim[i]=Mul(relArm[i],camW);
                }
            } else if (!rl && !firingPose && g_curWeapon && controls::NormalControls()
                       && (!haveRest || !trackedGun || now-lastSample>=80)) {
                for (int i=0;i<n && i<512;++i) {
                    if (g_armMask[i]) relArm[i]=Mul(Bw[i],icw);
                    else if (g_follow[i]>=0) relArm[i]=Mul(g_folAnim[i],icw);
                }
                haveRest=true;lastSample=now;
            }
        }
    }
    // v231 arm smoothing: the game's arm animation steps from frame to frame (a lower animation rate), and the solve
    // takes the upper arm / forearm / twist bones' roll from it, so the arms twitched while the hands held still.
    // The animated clavicle, upper arm, forearm and their twist bones are smoothed relative to the camera bone.
    {
        static M4 relS[512]; static bool haveS[512]; static double lastT = 0; static void* lastSkel = nullptr;
        double tn = GetTickCount64() * 1.0; float dt = lastT > 0 ? (float)((tn - lastT) * 0.001) : 0; lastT = tn;
        static unsigned armRevision=0;
        if (PoseChanged(armRevision) || lastSkel != skel) { for (auto& h : haveS) h = false; lastSkel = skel; }
        M4 icw; bool ok = Inv(camW, icw);
        int chain[2][3] = { { g_slot[19], g_slot[18], g_slot[17] }, { g_slot[15], g_slot[14], g_slot[13] } };
        float stepMax = 0;
        if (ok) for (int i = 0; i < n && i < 512; ++i) {
            if (!g_armMask[i]) continue;
            bool arm = false; int par = bones[i].parent;
            for (auto& c : chain) for (int b : c) if (b >= 0 && (i == b || par == b)) arm = true;
            if (!arm || i == g_slot[12] || i == g_slot[20]) continue;
            M4 rel = Mul(Banim[i], icw);
            if (!haveS[i] || dt <= 0 || dt > 0.25f || g_c.armSmooth <= 0.0f) { relS[i] = rel; haveS[i] = true; }
            else {
                float k = 1.0f - expf(-dt / g_c.armSmooth);
                float qa[4], qb[4]; MatQuat(relS[i], qa); MatQuat(rel, qb);
                if (i == g_slot[13] || i == g_slot[17]) { float d = qa[0] * qb[0] + qa[1] * qb[1] + qa[2] * qb[2] + qa[3] * qb[3]; float ang = 2.0f * acosf(fminf(1.0f, fabsf(d))) * 57.2958f; if (ang > stepMax) stepMax = ang; }
                float q[4]; QuatNlerp(qa, qb, k, q);
                M4 r = QuatMat(q);
                for (int c = 0; c < 3; ++c) { float sc = sqrtf(rel.m[c][0] * rel.m[c][0] + rel.m[c][1] * rel.m[c][1] + rel.m[c][2] * rel.m[c][2]); for (int j = 0; j < 3; ++j) r.m[c][j] *= sc; }
                for (int j = 0; j < 3; ++j) r.m[3][j] = relS[i].m[3][j] + (rel.m[3][j] - relS[i].m[3][j]) * k;
                relS[i] = r;
            }
            if (g_c.armSmooth > 0.0f) { Banim[i] = Mul(relS[i], camW); Bw[i] = Banim[i]; }
        }
        g_dgForeStep = stepMax;
    }
    const bool mapArms=KeepMapArmPose(skel,bones,n,f,C,Cinv,Bw,Banim);
    // v213 monocular: its offset relative to the game's animated right hand, once its raise animation has settled
    if (g_monoAt && !g_monoRelValid && g_monoBone >= 0 && g_monoBone < n && g_monoSince && GetTickCount64() - g_monoSince > 700) {
        int b = g_monoBone; M4 O, Bb, ih;
        memcpy(O.m, g_monoOff, 64); O.m[0][3] = O.m[1][3] = O.m[2][3] = 0; O.m[3][3] = 1;
        if (g_armMask[b]) Bb = Banim[b]; else { memcpy(Bb.m, bones[b].model, 64); Bb.m[0][3] = Bb.m[1][3] = Bb.m[2][3] = 0; Bb.m[3][3] = 1; Bb = Mul(Bb, W); }
        if (Inv(Banim[rh], ih)) {
            g_monoRel = Mul(Mul(O, Bb), ih);
            g_monoWrist = Mul(Banim[rh], Cinv);
            g_monoRelValid = true;
            LOG("monocular: place in the right hand %.2f %.2f %.2f (from bone %d)", g_monoRel.m[3][0], g_monoRel.m[3][1], g_monoRel.m[3][2], b);
        }
    }
    // steady hands: the hands keep the pose (relative to the camera) the weapon had shortly after it was drawn, so the
    // game's animations - sprint sway, pulling the gun in near walls - don't turn the hands and the weapon
    {
        static void* wPrev = (void*)1; static ULONGLONG tChange = 0;
        ULONGLONG t = GetTickCount64();
        void* w = g_curWeapon;
        // each weapon's hold is remembered once taken, so it is back the moment the weapon is (after climbing,
        // holstering, a weapon change) - no waiting for a still moment, which never comes while sprinting
        struct HoldCache { void* w; M4 r, l; int axis; float sign; M4 off; bool haveOff; };
        static HoldCache cache[16]; static int nCache = 0;
        if (w != wPrev) {
            wPrev = w; tChange = t; g_relHave = false;
            g_relCached = false; g_curAxis = -1; g_curSign = 1; g_haveOff0 = false;
            for (int i = 0; i < nCache; ++i) if (cache[i].w == w) { g_relR = cache[i].r; g_relL = cache[i].l; g_relHave = true; g_relCached = true; g_curAxis = cache[i].axis; g_curSign = cache[i].sign; g_off0 = cache[i].off; g_haveOff0 = cache[i].haveOff; break; }
        }
        int lhs = g_slot[20];
        // capture only once the hold has settled (drawing / picking up a weapon plays a long animation): the hand's
        // pose relative to the camera must stay still for 0.4 s
        static M4 relPrev; static ULONGLONG tPrevS = 0, stableSince = 0; static bool havePrev = false;
        M4 relNow = Mul(Bw[rh], Cinv);
        bool still = false;
        if (havePrev) {
            float dp[3] = { relNow.m[3][0] - relPrev.m[3][0], relNow.m[3][1] - relPrev.m[3][1], relNow.m[3][2] - relPrev.m[3][2] };
            float dotx = relNow.m[0][0] * relPrev.m[0][0] + relNow.m[0][1] * relPrev.m[0][1] + relNow.m[0][2] * relPrev.m[0][2];
            float doty = relNow.m[1][0] * relPrev.m[1][0] + relNow.m[1][1] * relPrev.m[1][1] + relNow.m[1][2] * relPrev.m[1][2];
            ULONGLONG dtm = t - tPrevS; float lim = 0.004f * (float)(dtm > 0 ? dtm : 1) / 16.0f;
            still = sqrtf(Dot3(dp, dp)) < lim && dotx > 0.9995f && doty > 0.9995f;
        }
        relPrev = relNow; tPrevS = t; havePrev = true;
        if (!still) stableSince = t;
        // When a hold may be taken (or the remembered one renewed):
        //  - only with the game's normal on-foot controls (not the phone, watch, map, menus, cut scenes);
        //  - the weapon's barrel must point roughly where the view points (the relaxed gun in a cease-fire town
        //    points up) - the barrel axis is learned from normal holds and saved (WeaponFwdAxis);
        //  - a renewal must stay within 20 deg of the remembered hold.
        // Taken holds are saved per weapon type (the HUD reticle's name id) in the ini [Holds], so a weapon first
        // drawn in a town or during a phone call still gets its normal hold from an earlier game.
        auto rotAngle = [](const M4& x, const M4& y) {   // angle of the rotation between two frames (rows 0-2)
            float tr = 0; for (int i = 0; i < 3; ++i) { float nx = sqrtf(Dot3(x.m[i], x.m[i])), ny = sqrtf(Dot3(y.m[i], y.m[i]));
                if (nx > 1e-6f && ny > 1e-6f) tr += Dot3(x.m[i], y.m[i]) / (nx * ny); }
            return acosf(fmaxf(-1.0f, fminf(1.0f, (tr - 1.0f) * 0.5f))) * 57.2958f;
        };
        uint32_t key = w ? g_typeKey : 0xFFFFFFFFu;   // 0xFFFFFFFF = empty hands; 0 = weapon type unknown (not worked out yet)
        static uint32_t loadedKey = 0; static void* loadedW = nullptr;
        if (g_relHave && loadedW == w && loadedKey && key && key != loadedKey && t - tChange < 2000) { g_relHave = false; g_curAxis = -1; LOG("arms: weapon %p hold key settled on %08x - its own hold is used", w, key); }   // the key changed while settling
        if (g_c.weaponFollow && w) { g_relHave = false; key = 0; }   // v234 test 75: no learned grips for weapons
        if (!g_relHave && t - tChange > 250 && key) {   // a saved hold for this weapon type
            M4 r, l; int ax; float sg;
            loadedKey = key; loadedW = w;
            if (LoadHold(key, r, l, &ax, &sg)) { g_relR = r; g_relL = l; g_relHave = true; g_relCached = true; if (g_curAxis < 0) { g_curAxis = ax; g_curSign = sg; } LOG("arms: saved hold %08x used for weapon %p", key, w); }
        }
        if (!g_relHave && t - tChange > 150 && !controls::HandPresentationControls()) {   // the phone (or another gadget with its own controls)
            M4 r, l; if (LoadHold(0xFFFFFFFFu, r, l, nullptr, nullptr)) { g_relR = r; g_relL = l; g_relHave = true; g_relCached = true; { static void* lastEH = nullptr; if (w != lastEH) { lastEH = w; LOG("arms: empty-hands hold used for item %p (phone / gadget)", w); } } }
        }
        // A hold is taken once per weapon (type) and then kept: automatic renewals picked up the game's special poses
        // (town, phone, map). Left grip + A takes the current hold again on request (when one looks wrong).
        static ULONGLONG recapUntil = 0;
        if (controls::TakeRecapture()) { recapUntil = t + 3000; LOG("arms: hold for weapon %p will be taken again (free left grip + hold right-stick click)", w); xr::Haptic(1, 0.4f, 0.05f); }
        bool manual = recapUntil > t;
        g_relCached = false;   // no automatic renewals
        bool due = !swimming && !(g_c.weaponFollow && w) && (!g_relHave || manual) && t - tChange > 300 && t - stableSince > (manual ? 200u : 400u) && !f.map && controls::NormalControls();
        // v234 test 72: never while the weapon is not on the hand by itself or a reload runs - the crossbow reloads as
        // soon as it is drawn (the game hangs it on the spine and we pin it back), and a hold taken then was saved turned
        if (due && w && (ReloadActive() || !g_onHandSince || t - g_onHandSince < 1000)) {
            static ULONGLONG lastLog = 0; if (t - lastLog > 3000) { lastLog = t; LOG("arms: hold for weapon %p waits: %s", w, ReloadActive() ? "reload running" : "weapon not settled on the hand yet"); }
            due = false;
        }
        // The weapon's own barrel: the weapon entity axis that points along the view in a normal hold differs per
        // weapon type (rifles +X, the pistol -Z), so it is learned per type and saved with the hold. A hold is taken
        // or renewed only while that axis points along the view (the relaxed gun of a cease-fire town points up);
        // with the barrel along the view any turn of the hand is fine (e.g. a gun brought back rolled in the hand
        // after a phone call). Without a known barrel axis (empty hands, a new type) a renewal must stay within 20 deg.
        float dAx[3] = { 0, 0, 0 }; bool haveAx = false; float wRows[3][3] = {};
        if (due && w) {
            uint8_t* went = nullptr;
            uint8_t* wh = !IsBadReadPtr((uint8_t*)w + 8, 4) ? *(uint8_t**)((uint8_t*)w + 8) : nullptr;   // component -> owner handle {id, id, ref, entity}
            if (wh && !IsBadReadPtr(wh, 16)) went = *(uint8_t**)(wh + 12);
            if (went && !IsBadReadPtr(went + 0x30, 64)) {
                float rows[3][3];
                for (int k = 0; k < 3; ++k) { for (int j = 0; j < 3; ++j) rows[k][j] = *(float*)(went + 0x30 + k * 16 + j * 4); Normalize(rows[k]); dAx[k] = Dot3(rows[k], cf); }
                memcpy(wRows, rows, sizeof wRows);
                haveAx = true;
            }
        }
        bool barrelOk = false;
        if (due && haveAx && g_curAxis >= 0 && !manual) {
            float c = g_curSign * dAx[g_curAxis];
            barrelOk = c > 0.85f;
            if (!barrelOk) {
                static ULONGLONG lastLog = 0;
                if (t - lastLog > 3000) { lastLog = t; LOG("arms: hold for weapon %p not taken: barrel %.0f deg off the view (a special pose, e.g. a cease-fire town)", w, acosf(fmaxf(-1.0f, fminf(1.0f, c))) * 57.2958f); }
                due = false;
            }
        }
        if (due && g_relCached && !barrelOk) {
            float ang = rotAngle(g_relR, relNow);
            if (ang > 20.0f) {
                static ULONGLONG lastLog = 0;
                if (t - lastLog > 3000) { lastLog = t; LOG("arms: hold for weapon %p not renewed: %.1f deg from the remembered one", w, ang); }
                due = false; g_relCached = false;   // keep the remembered hold until the next weapon change
            }
        }
        if (due && haveAx && g_curAxis < 0) {   // learn this weapon type's barrel axis from a normal hold
            int best = 0; for (int k = 1; k < 3; ++k) if (fabsf(dAx[k]) > fabsf(dAx[best])) best = k;
            if (fabsf(dAx[best]) > 0.85f) { g_curAxis = best; g_curSign = dAx[best] > 0 ? 1.0f : -1.0f; LOG("arms: weapon %p (type %08x) barrel axis %c%c", w, key, g_curSign > 0 ? '+' : '-', "XYZ"[best]); }
        }
        // v234 test 73: the weapon's barrel is brought onto the view before the hold is kept, so it points where the
        // controller points. The game holds some weapons canted (the crossbow ~50 deg inward of the view, so no axis
        // was ever learned and the hand held it turned in). The barrel axis is the learned one, or the weapon axis
        // nearest the view when it is within 60 deg (then learned); the hand turns about its own origin.
        M4 barrelR; bool barrelTurn = false;
        if (due && haveAx && w) {
            int ax = g_curAxis; float sg = g_curSign;
            if (ax < 0) { int b = 0; for (int k = 1; k < 3; ++k) if (fabsf(dAx[k]) > fabsf(dAx[b])) b = k;
                          if (fabsf(dAx[b]) > 0.5f) { ax = b; sg = dAx[b] > 0 ? 1.0f : -1.0f; g_curAxis = ax; g_curSign = sg; LOG("arms: weapon %p (type %08x) barrel axis %c%c (%.0f deg off the view in the game's pose)", w, key, sg > 0 ? '+' : '-', "XYZ"[ax], acosf(fminf(1.0f, fabsf(dAx[b]))) * 57.2958f); } }
            if (ax >= 0) {
                float b[3] = { wRows[ax][0] * sg, wRows[ax][1] * sg, wRows[ax][2] * sg }, v[3] = { cf[0], cf[1], cf[2] };
                Normalize(b); Normalize(v);
                float c = fmaxf(-1.0f, fminf(1.0f, Dot3(b, v))), deg = acosf(c) * 57.2958f;
                float axis[3] = { b[1] * v[2] - b[2] * v[1], b[2] * v[0] - b[0] * v[2], b[0] * v[1] - b[1] * v[0] }; float sn = sqrtf(Dot3(axis, axis));
                if (deg > 3.0f && deg < 70.0f && sn > 1e-5f) {
                    for (int k = 0; k < 3; ++k) axis[k] /= sn;
                    M4 R = RotMat(axis, atan2f(sn, c)), hw = Bw[rh];
                    for (int i = 0; i < 3; ++i) { float row[3] = { hw.m[i][0], hw.m[i][1], hw.m[i][2] }, o[3]; XformDir(R, row, o); hw.m[i][0] = o[0]; hw.m[i][1] = o[1]; hw.m[i][2] = o[2]; }
                    relNow = Mul(hw, Cinv); barrelR = R; barrelTurn = true;
                    LOG("arms: weapon %p barrel turned %.0f deg onto the view in its hold", w, deg);
                }
            }
        }
        if (due) {
            if (manual) { recapUntil = 0; g_haveOff0 = false; xr::Haptic(1, 0.6f, 0.08f); LOG("arms: hold for weapon %p taken again on request", w); }
            if (g_relCached) LOG("arms: steady hold renewed for weapon %p (%.1f s after the change, %.1f deg from the remembered one)", w, (t - tChange) / 1000.0, rotAngle(g_relR, relNow));
            else LOG("arms: steady hold taken for weapon %p (type %08x, %.1f s after the change)", w, key, (t - tChange) / 1000.0);
            g_relCached = false;
            g_relR = relNow;
            if (lhs >= 0 && lhs < n && g_armMask[lhs]) {
                M4 lw = Bw[lhs];
                if (barrelTurn) {   // the left hand turns with the weapon, about the right hand
                    for (int i = 0; i < 3; ++i) { float row[3] = { lw.m[i][0], lw.m[i][1], lw.m[i][2] }, o[3]; XformDir(barrelR, row, o); lw.m[i][0] = o[0]; lw.m[i][1] = o[1]; lw.m[i][2] = o[2]; }
                    float d[3] = { lw.m[3][0] - Bw[rh].m[3][0], lw.m[3][1] - Bw[rh].m[3][1], lw.m[3][2] - Bw[rh].m[3][2] }, o[3]; XformDir(barrelR, d, o);
                    for (int k = 0; k < 3; ++k) lw.m[3][k] = Bw[rh].m[3][k] + o[k];
                }
                g_relL = Mul(lw, Cinv);
            }
            g_relHave = true;
            int slot = -1; for (int i = 0; i < nCache; ++i) if (cache[i].w == w) slot = i;
            if (slot < 0) slot = nCache < 16 ? nCache++ : (int)(t % 16);
            // the weapon's place in the hand now, and the forearms relative to the hands (for special poses)
            // (kept from the weapon's first hold: a renewal after a phone call may already see the weapon turned)
            { M4 ww, ih;
              if (!g_haveOff0 && w && g_havePrevFinal && WeaponWorld(w, ww) && Inv(g_prevFinalRh, ih)) { g_off0 = Mul(ww, ih); g_haveOff0 = true; } }
            for (int sd = 0; sd < 2; ++sd) {
                int fo = g_slot[sd ? 13 : 17], ha = g_slot[sd ? 12 : 20]; M4 ih;
                if (fo >= 0 && ha >= 0 && fo < n && ha < n && g_armMask[fo] && g_armMask[ha] && Inv(Banim[ha], ih)) { g_foreRel[sd] = Mul(Banim[fo], ih); g_haveForeRel[sd] = true; }
            }
            cache[slot] = { w, g_relR, g_relL, g_curAxis, g_curSign, g_off0, g_haveOff0 };
            if (key) SaveHold(key, g_relR, g_relL, g_curAxis, g_curSign);
            if (key == 0xFFFFFFFFu) g_freeLDirty = true;
        }
        // the game may leave the weapon turned in the hand (after a phone call): turn the hand so that the weapon sits
        // as it did when the hold was taken (weapon place in the hand = weapon world * inverse of last frame's hand)
        M4 relUse = g_relR;
        if (g_relHave && !f.map && g_haveOff0 && !g_offBroken && g_c.weaponRollFix && w && g_havePrevFinal) {
            M4 ww, ih;
            if (WeaponWorld(w, ww) && Inv(g_prevFinalRh, ih)) {
                M4 offNow = Mul(ww, ih), ion;
                static M4 offPrev; static void* offPrevW = nullptr; static int jumps = 0, frames = 0;
                if (offPrevW == w) { float dj = rotAngle(offPrev, offNow); if (dj > 5.0f) ++jumps; if (++frames >= 90) { if (jumps > 20) { g_offBroken = true; LOG("arms: weapon place in the hand is not steady (%d jumps in %d frames) - correction off", jumps, frames); } jumps = frames = 0; } }
                offPrev = offNow; offPrevW = w;
                float ang = rotAngle(g_off0, offNow);
                if (ang > 3.0f && ang < 120.0f && Inv(offNow, ion)) {
                    M4 D = Mul(ion, g_off0); D.m[3][0] = D.m[3][1] = D.m[3][2] = 0;
                    relUse = Mul(D, g_relR);
                    static ULONGLONG lastLog = 0; if (t - lastLog > 5000) { lastLog = t; LOG("arms: weapon %p turned %.1f deg in the hand - hand turned to match", w, ang); }
                }
            }
        }
        if (g_relHave && !f.map) { M4 inv; if (Inv(Bw[rh], inv)) Map = Mul(Mul(inv, relUse), Am); }
        g_wfActive = false;
        if (!interiorFree && g_c.weaponFollow && w && !f.map && !controls::PhoneOut() && controls::HandPresentationControls()) {
            struct WF { void* w; ULONGLONG drawAt; int mirror, bar, up; float sb, su; int cb, cu; float csb, csu; ULONGLONG since; bool fixed; float cam[3]; float bestB; int kb, ku; float ksb, ksu; float kcam[3]; uint32_t key;
                       bool ads; float adsCam[3], adsDir[3], adsUp[3], prevCam[3], prevDir[3]; int adsStable; ULONGLONG adsSince; bool haveDir; float dir[3], kdir[3]; uint32_t seedKey;
                       bool haveDrawDir; float drawDir[3]; };
            static WF wf{};
            // v234 test 76: per weapon type the axes are remembered once found (a redraw uses them at once); a weapon
            // type not seen yet uses barrel +X / top +Z (the Dunia weapon models) until its own are found
            struct WfKnown { uint32_t key; int bar, up; float sb, su; float cam[3]; bool ads; float adsCam[3], adsDir[3], adsUp[3]; bool haveDir; float dir[3]; };
            static WfKnown known[24]; static int nKnown = 0;
            if (wf.w != w || wf.drawAt != tChange) {
                wf = WF{}; wf.w = w; wf.drawAt=tChange; wf.mirror = WeaponMirrorAxis(g_wSkel); wf.cb = wf.cu = -1; wf.since = t; wf.kb = -1;
                wf.bar = 0; wf.up = 2; wf.sb = 1; wf.su = 1; wf.cam[0] = -0.07f; wf.cam[1] = 0.0f; wf.cam[2] = 0.12f;
            }
            if (HeldMelee() == 1) { wf.bar = 0; wf.up = 1; wf.sb = 1; wf.su = -1; }   // the machete: blade +X, back -Y
            else { wf.bar = 0; wf.up = 2; wf.sb = 1; wf.su = 1; }                      // guns: barrel +X, top +Z
            if (!wf.fixed && g_typeKey && wf.key != g_typeKey) {
                wf.key = g_typeKey;
                for (int i = 0; i < nKnown; ++i) if (known[i].key == g_typeKey) { wf.fixed = true; wf.bar = known[i].bar; wf.up = known[i].up; wf.sb = known[i].sb; wf.su = known[i].su; memcpy(wf.cam, known[i].cam, 12);
                    wf.ads = known[i].ads; memcpy(wf.adsCam, known[i].adsCam, 12); memcpy(wf.adsDir, known[i].adsDir, 12); memcpy(wf.adsUp, known[i].adsUp, 12); wf.haveDir = known[i].haveDir; memcpy(wf.dir, known[i].dir, 12); break; }
            }
            // v234 test 77: the weapon's offset on the hand straight from its attachment node (child world = offset *
            // hand bone * pawn world); test 75/76 derived it from last frame's weapon and our re-posed hand, which mixed
            // our own turn back in and made the axes come out differently on every draw
            M4 Ooff = Translate(0, 0, 0); bool onHand = false;
            {   uint8_t* ent = HeldEnt();
                uint8_t* at = (ent && !IsBadReadPtr(ent + 0x78, 4)) ? *(uint8_t**)(ent + 0x78) : nullptr;
                if (at && !IsBadReadPtr(at, 0xC0) && *(int*)(at + 0x1C) == g_slot[12]) {
                    M4 o; memcpy(o.m, at + 0x80, 64); o.m[0][3] = o.m[1][3] = o.m[2][3] = 0; o.m[3][3] = 1;
                    if (std::isfinite(o.m[0][0]) && Dot3(o.m[3], o.m[3]) < 0.09f && fabsf(Dot3(o.m[0], o.m[0]) - 1.0f) < 0.1f) { Ooff = o; onHand = true; }
                }
            }
            // Use the same hand offset as native attachment publication through ADS.
            const bool sightAttachment=SightHandOffset(w,Ooff);
            if(sightAttachment) onHand=true;
            if(bowRight && onHand)memcpy(Ooff.m,bowRight->wrist.data(),64);
            M4 wAnim = Mul(Ooff, Banim[rh]);
            float rows[3][3]; for (int k = 0; k < 3; ++k) { rows[k][0] = wAnim.m[k][0]; rows[k][1] = wAnim.m[k][1]; rows[k][2] = wAnim.m[k][2]; Normalize(rows[k]); }
            // A first draw has no in-memory WfKnown entry. Reuse the same
            // type's validated saved hand/attachment basis instead of turning
            // the gun along the generic sight direction until its first shot.
            // Do not fix the live learner or rewrite private Holds/Sights.
            if(!flame && !wf.fixed && !wf.haveDir && onHand && HeldMelee()==0 && g_ini[0] &&
                g_typeKey && wf.seedKey!=g_typeKey) {
                const fc2vr::weapons::DirectionOwner savedOwner{reinterpret_cast<uintptr_t>(wf.w),
                    reinterpret_cast<uintptr_t>(HeldEnt()),reinterpret_cast<uintptr_t>(g_wSkel),g_typeKey};
                wf.seedKey=savedOwner.key;
                M4 savedRight,savedLeft,savedOffset;
                if(LoadHold(savedOwner.key,savedRight,savedLeft,nullptr,nullptr)) {
                    char name[16],text[512];snprintf(name,sizeof name,"O%08X",savedOwner.key);
                    GetPrivateProfileStringA("Holds",name,"",text,sizeof text,g_ini);
                    float* offset=&savedOffset.m[0][0];
                    const int count=sscanf(text,"%f %f %f %f %f %f %f %f %f %f %f %f %f %f %f %f",
                        offset,offset+1,offset+2,offset+3,offset+4,offset+5,offset+6,offset+7,
                        offset+8,offset+9,offset+10,offset+11,offset+12,offset+13,offset+14,offset+15);
                    const fc2vr::weapons::DirectionOwner currentOwner{reinterpret_cast<uintptr_t>(g_curWeapon),
                        reinterpret_cast<uintptr_t>(HeldEnt()),reinterpret_cast<uintptr_t>(g_wSkel),g_typeKey};
                    if(count==16 && fc2vr::weapons::SavedWeaponDirection(savedOwner,currentOwner,
                            &savedRight.m[0][0],offset,wf.dir)) {
                        wf.haveDir=true;
                        LOG("arms: weapon %p first-draw direction seeded from saved hold %08x",w,savedOwner.key);
                    }
                }
            }
            const auto holdIntent=fc2vr::holsters::Intent(controls::WeaponHoldIntent());
            const bool physicalHold=holdIntent==fc2vr::holsters::Intent::Held;
            if (!flame && physicalHold && onHand && HeldMelee()==0 && !wf.haveDrawDir) {
                // Keep the initial one-handed direction through the draw. A
                // native animation sample taken later can train a future draw.
                wf.haveDrawDir=true;
                if(wf.haveDir)memcpy(wf.drawDir,wf.dir,12);
                else wf.drawDir[0]=1.f;
            }
            if (!flame && !wf.fixed && onHand && !sightAttachment && controls::NormalControls()) {
                // v234 test 77: fixed axes, one rule per kind - every Far Cry 2 gun model has its barrel along +X and its
                // top along +Z (all of them settled there in test 75); the machete's blade is +X with its back along -Y.
                // Detecting them from the game's pose picked a sideways axis during draw animations (test 76). The game's
                // pose is only used for where the sights sit (once the barrel is within 32 deg of the view).
                const bool melee = HeldMelee() == 1;
                int cb = 0, cu2 = melee ? 1 : 2; float sgb = 1.0f, sgu = melee ? -1.0f : 1.0f;
                float bb = Dot3(rows[0], cf);
                if (cb >= 0 && cu2 >= 0 && bb > 0.3f) {
                    if (cb != wf.cb || cu2 != wf.cu || sgb != wf.csb || sgu != wf.csu) { wf.cb = cb; wf.cu = cu2; wf.csb = sgb; wf.csu = sgu; wf.since = t; }
                    float camNow[3], dirNow[3] = { 1, 0, 0 }; M4 iw; bool haveCam = Inv(wAnim, iw); if (haveCam) { XformPt(iw, co, camNow); XformDir(iw, cf, dirNow); Normalize(dirNow); }
                    if (bb > wf.bestB && haveCam) { wf.bestB = bb; wf.kb = cb; wf.ku = cu2; wf.ksb = sgb; wf.ksu = sgu; memcpy(wf.kcam, camNow, 12); memcpy(wf.kdir, dirNow, 12); }
                    // settled: the draw animation is over (1 s), the choice held for 0.4 s and the barrel within 32 deg of
                    // the view; or after 3 s the best pose seen (the game holds some weapons well off the view)
                    const bool good = bb > 0.85f && t - wf.since > 400 && t - tChange > 1000, late = t - tChange > 3000 && wf.kb >= 0;
                    if (good || late) {
                        if (!good) { cb = wf.kb; cu2 = wf.ku; sgb = wf.ksb; sgu = wf.ksu; memcpy(camNow, wf.kcam, 12); memcpy(dirNow, wf.kdir, 12); bb = wf.bestB; }
                        // v234 test 79: the game points the gun's sight line along its view - that direction, in the gun's own
                        // frame, is the gun's real sight line (each model sits ~18-22 deg off its +X), so the gun is turned to
                        // put it along the controller and the dot follows it
                        if (!melee && dirNow[0] > 0.8f) { wf.haveDir = true; memcpy(wf.dir, dirNow, 12); }
                        // the sight line runs above the barrel: no sideways offset, 3-15 cm over it
                        const int th = 3 - cb - cu2; camNow[th] = 0.0f;
                        float v = camNow[cu2] * sgu; v = fminf(0.15f, fmaxf(0.03f, v)); camNow[cu2] = v * sgu;
                        memcpy(wf.cam, camNow, 12);
                        wf.fixed = true; wf.bar = cb; wf.up = cu2; wf.sb = sgb; wf.su = sgu;
                        if (g_typeKey) { int slot = -1; for (int i = 0; i < nKnown; ++i) if (known[i].key == g_typeKey) slot = i;
                                         if (slot < 0) slot = nKnown < 24 ? nKnown++ : 23;
                                         known[slot] = { g_typeKey, cb, cu2, sgb, sgu, { camNow[0], camNow[1], camNow[2] }, false, {}, {}, {}, wf.haveDir, { wf.dir[0], wf.dir[1], wf.dir[2] } }; }
                        LOG("arms: weapon %p follows the controller - barrel %c%c, top %c%c (mirror axis %c; game pose %.0f deg off the view), sight %.2f %.2f %.2f, sight line %.3f %.3f %.3f",
                            w, sgb > 0 ? '+' : '-', "XYZ"[cb], sgu > 0 ? '+' : '-', "XYZ"[cu2], wf.mirror >= 0 ? "XYZ"[wf.mirror] : '-', acosf(fminf(1.0f, bb)) * 57.2958f, wf.cam[0], wf.cam[1], wf.cam[2], wf.dir[0], wf.dir[1], wf.dir[2]);
                    }
                }
            }
            // v234 test 78: the game's own aim pose puts its camera exactly on the gun's sights, so once the sights are up
            // and the pose has stopped moving (0.6 s in, 20 steady frames) the camera's place and direction relative to
            // the weapon are the gun's real sight line - used for the aiming dot and shots from then on, per weapon type
            if (!flame && !scopedRifle && !sightAttachment && onHand && HeldMelee() == 0 && !wf.ads && controls::SightsUp() && controls::NormalControls()) {
                if (!wf.adsSince) { wf.adsSince = t; wf.adsStable = 0; }
                M4 iw; if (t - wf.adsSince > 600 && Inv(wAnim, iw)) {
                    float pc[3], pd[3], pu[3]; XformPt(iw, co, pc); XformDir(iw, cf, pd); XformDir(iw, cu, pu); Normalize(pd); Normalize(pu);
                    float dd[3] = { pc[0] - wf.prevCam[0], pc[1] - wf.prevCam[1], pc[2] - wf.prevCam[2] };
                    const bool steady = Dot3(dd, dd) < 0.003f * 0.003f && Dot3(pd, wf.prevDir) > 0.99998f;
                    wf.adsStable = steady ? wf.adsStable + 1 : 0; memcpy(wf.prevCam, pc, 12); memcpy(wf.prevDir, pd, 12);
                    if (wf.adsStable >= 20) {
                        const bool sane = pd[0] > 0.8f && fabsf(pc[1]) < 0.10f && pc[2] > -0.05f && pc[2] < 0.30f;
                        LOG("arms: weapon %p sights measured in the game's aim pose - eye %.3f %.3f %.3f, line %.4f %.4f %.4f (%.2f deg off the barrel)%s",
                            w, pc[0], pc[1], pc[2], pd[0], pd[1], pd[2], acosf(fminf(1.0f, pd[0])) * 57.2958f, sane ? "" : " - not plausible, ignored");
                        if (sane) {
                            wf.ads = true; memcpy(wf.adsCam, pc, 12); memcpy(wf.adsDir, pd, 12); memcpy(wf.adsUp, pu, 12);
                            if (g_typeKey) { int slot = -1; for (int i = 0; i < nKnown; ++i) if (known[i].key == g_typeKey) slot = i;
                                if (slot < 0) { slot = nKnown < 24 ? nKnown++ : 23; known[slot] = { g_typeKey, wf.bar, wf.up, wf.sb, wf.su, { wf.cam[0], wf.cam[1], wf.cam[2] }, false, {}, {}, {}, wf.haveDir, { wf.dir[0], wf.dir[1], wf.dir[2] } }; }
                                known[slot].ads = true; memcpy(known[slot].adsCam, pc, 12); memcpy(known[slot].adsDir, pd, 12); memcpy(known[slot].adsUp, pu, 12); }
                        } else wf.ads = true, wf.adsCam[0] = 1e9f;   // implausible: logged once, not used (wf.adsCam[0] marks it)
                    }
                }
            } else if (!controls::SightsUp()) wf.adsSince = 0;
            // Read one coherent model basis for placement and the shared
            // dot/gameplay ray. A camera sampled mid-draw can be several
            // degrees off even with a perfectly stationary OpenXR controller.
            fc2vr::weapons::ModelSight sight{};
            bool modelSight=false;
            auto* sightEntity=onHand && rifleKey && f.weapon==g_curWeapon && !flame && !gustaf && !bowHeld
                && HeldMelee()==0 ? HeldEnt() : nullptr;
            if(sightEntity && GadgetEntity(g_wGfx)==sightEntity) {
                auto* sk=g_wSkel;
                if(sk && !IsBadReadPtr(sk+0x20,16)) {
                    const int count=*reinterpret_cast<int*>(sk+0x2c);
                    const auto* parts=*reinterpret_cast<Bone**>(sk+0x20);
                    if(count>=8 && count<=18 && parts && !IsBadReadPtr(parts,count*sizeof(Bone))) {
                        modelSight=fc2vr::weapons::StockSight(rifleKey,parts,count,sight)
                            && sk==g_wSkel && f.weapon==g_curWeapon && rifleKey==g_typeKey;
                    }
                }
            }
            float gunDirection[3]={.931f,-.138f,.338f};
            const bool useDrawDir=(physicalHold || (wf.haveDrawDir && holdIntent==fc2vr::holsters::Intent::Suspended))
                && (!controls::SightsUp() || scopedRifle);
            const bool sightLine=!useDrawDir && wf.ads && wf.adsCam[0]<1e8f;
            if(useDrawDir && wf.haveDrawDir)memcpy(gunDirection,wf.drawDir,12);
            else if(useDrawDir && !onHand) {gunDirection[0]=1.f;gunDirection[1]=gunDirection[2]=0.f;}
            else if(wf.ads && wf.adsCam[0]<1e8f)memcpy(gunDirection,wf.adsDir,12);
            else if(wf.haveDir)memcpy(gunDirection,wf.dir,12);
            fc2vr::tracking::Vec3 tubeExit,tubeDirection;
            if(modelSight)Put3(gunDirection,sight.forward);
            else if(flame) Put3(gunDirection,flameForward);
            else if(gustaf && fc2vr::launchers::GustafBore(gustafTube,tubeExit,tubeDirection))
                Put3(gunDirection,tubeDirection);
            else if(!sightLine) fc2vr::weapons::LimitHipSightYaw(gunDirection);
            Normalize(gunDirection);
            const int bar = wf.bar, up = wf.up; const float sb = wf.sb, su = wf.su;   // until found: +X / +Z
            if (bar >= 0 && up >= 0 && bar != up) {
                float fw[3] = { -ab[0], -ab[1], -ab[2] }, uc[3] = { au[0], au[1], au[2] }; Normalize(fw);
                float d = Dot3(uc, fw); for (int k = 0; k < 3; ++k) uc[k] -= fw[k] * d; Normalize(uc);
                if(g_typeKey==fc2vr::special_reload::DartHoldKey && !controls::SightsUp()) {
                    // Tilting the complete basis keeps the displayed model and aim publication together.
                    constexpr float c=.9510565f,s=.3090170f; // 18 degrees
                    for(int k=0;k<3;++k) {
                        const float forward=fw[k],up=uc[k];
                        fw[k]=c*forward-s*up;uc[k]=s*forward+c*up;
                    }
                }
                float R[3][3]; const int th = 3 - bar - up;
                for (int k = 0; k < 3; ++k) { R[bar][k] = fw[k] * sb; R[up][k] = uc[k] * su; }
                const int a1 = (th + 1) % 3, a2 = (th + 2) % 3;
                R[th][0] = R[a1][1] * R[a2][2] - R[a1][2] * R[a2][1]; R[th][1] = R[a1][2] * R[a2][0] - R[a1][0] * R[a2][2]; R[th][2] = R[a1][0] * R[a2][1] - R[a1][1] * R[a2][0];
                float o3[3]; const int b1 = (th + 1) % 3, b2 = (th + 2) % 3;   // keep the model's handedness
                o3[0] = rows[b1][1] * rows[b2][2] - rows[b1][2] * rows[b2][1]; o3[1] = rows[b1][2] * rows[b2][0] - rows[b1][0] * rows[b2][2]; o3[2] = rows[b1][0] * rows[b2][1] - rows[b1][1] * rows[b2][0];
                if (Dot3(o3, rows[th]) < 0) for (int k = 0; k < 3; ++k) R[th][k] = -R[th][k];
                if (HeldMelee() == 0) {   // v234 test 79: guns - the gun's own sight line (aim pose, else hip pose, else typical) along the controller, its top up
                    const auto& de=gunDirection;
                    float uw[3] = { -de[0] * de[2], -de[1] * de[2], 1.0f - de[2] * de[2] }; Normalize(uw);
                    if(modelSight)Put3(uw,sight.up);
                    float r01[3] = { rows[0][1] * rows[1][2] - rows[0][2] * rows[1][1], rows[0][2] * rows[1][0] - rows[0][0] * rows[1][2], rows[0][0] * rows[1][1] - rows[0][1] * rows[1][0] };
                    const float hs = Dot3(r01, rows[2]) < 0 ? -1.0f : 1.0f;   // a mirrored model stays mirrored
                    fc2vr::weapons::PlaceSight(R,de,uw,fw,uc,hs);
                    // v234 test 82: the calibrated turn of the gun on the controller (right / up, deg) - the dot stays on the
                    // controller line; the gun's sights are brought onto it
                    float ga[4] = { 0, 0, 0, 0 }; { float cal[3]; if (g_calAdjOn && g_alignKey==g_typeKey) memcpy(ga, g_calAdjLive, 16); else SightCalGet(g_typeKey,cal,ga,modelSight); }
                    if (ga[0] != 0 || ga[1] != 0) {
                        float rt[3] = { fw[1] * uc[2] - fw[2] * uc[1], fw[2] * uc[0] - fw[0] * uc[2], fw[0] * uc[1] - fw[1] * uc[0] }; Normalize(rt);
                        const float ty = tanf(ga[0] * 0.0174533f), tp = tanf(ga[1] * 0.0174533f);
                        float f2[3]; for (int k = 0; k < 3; ++k) f2[k] = fw[k] + rt[k] * ty + uc[k] * tp; Normalize(f2);
                        float ax[3] = { fw[1] * f2[2] - fw[2] * f2[1], fw[2] * f2[0] - fw[0] * f2[2], fw[0] * f2[1] - fw[1] * f2[0] };
                        const float sn = sqrtf(Dot3(ax, ax)), cs = Dot3(fw, f2);
                        if (sn > 1e-6f) { for (int k = 0; k < 3; ++k) ax[k] /= sn;
                            for (int i = 0; i < 3; ++i) { float v[3] = { R[i][0], R[i][1], R[i][2] }, kv = Dot3(ax, v);
                                float c3[3] = { ax[1] * v[2] - ax[2] * v[1], ax[2] * v[0] - ax[0] * v[2], ax[0] * v[1] - ax[1] * v[0] };
                                for (int k = 0; k < 3; ++k) R[i][k] = v[k] * cs + c3[k] * sn + ax[k] * kv * (1.0f - cs); } }
                    }
                }
                if(CrossbowPresentationEnabled()) {
                    // This DLC model uses +Y down its rail and -X through the
                    // top of its lens. Its anchored root is the XBG bind root.
                    // The native draw learner assumes a conventional +X firearm.
                    for(int k=0;k<3;++k){R[0][k]=-uc[k];R[1][k]=fw[k];}
                    R[2][0]=R[0][1]*R[1][2]-R[0][2]*R[1][1];
                    R[2][1]=R[0][2]*R[1][0]-R[0][0]*R[1][2];
                    R[2][2]=R[0][0]*R[1][1]-R[0][1]*R[1][0];
                }
                if (HeldMelee() == 1) {   // Roll the upright blade about the pointing axis, keeping the hand on the grip.
                    M4 Rm = RotMat(fw, 107.5f * 0.0174533f);
                    for (int i = 0; i < 3; ++i) { float o[3]; XformDir(Rm, R[i], o); R[i][0] = o[0]; R[i][1] = o[1]; R[i][2] = o[2]; }
                }
                M4 Wt = Translate(0, 0, 0); for (int i = 0; i < 3; ++i) for (int k = 0; k < 3; ++k) Wt.m[i][k] = R[i][k];
                M4 Orot = Ooff; Orot.m[3][0] = Orot.m[3][1] = Orot.m[3][2] = 0; M4 Oi;
                if (Inv(Orot, Oi)) {
                    M4 H = Mul(Oi, Wt); for (int k = 0; k < 3; ++k) H.m[3][k] = Bw[rh].m[3][k];
                    M4 inv; if (Inv(Bw[rh], inv)) {
                        Map = Mul(inv, H);
                        haveModelSight=modelSight;
                        g_wfActive = true; g_wfOff = Ooff; memcpy(g_wfCam, wf.cam, 12); memcpy(g_wfFwd, fw, 12); memcpy(g_wfUp, uc, 12);
                        if(flame) Put3(g_wfCam,flameOrigin);
                        {   // v234 test 85: the dot's line held in the gun's own frame, so the two-handed grip (which turns the gun
                            // toward the left hand afterwards) carries the dot with the gun
                            M4 one = Mul(Ooff, Mul(Bw[rh], Map)), io;
                            if (Inv(one, io)) { XformDir(io, fw, g_wfFwdL); XformDir(io, uc, g_wfUpL); }
                            else { g_wfFwdL[0] = 1; g_wfFwdL[1] = g_wfFwdL[2] = 0; g_wfUpL[0] = g_wfUpL[1] = 0; g_wfUpL[2] = 1; }
                        }
                        g_wfAds = wf.ads && wf.adsCam[0] < 1e8f && HeldMelee() == 0;
                        if (g_wfAds) { memcpy(g_wfCam, wf.adsCam, 12); memcpy(g_wfAdsDir, wf.adsDir, 12); memcpy(g_wfAdsUp, wf.adsUp, 12); }
                        if (HeldMelee() == 0) {
                            memcpy(g_wfDe,gunDirection,12);
                            float cal[3];g_wfAdj[0]=g_wfAdj[1]=g_wfAdj[2]=g_wfAdj[3]=0;
                            if(modelSight)Put3(g_wfCam,sight.origin);
                            if(SightCalGet(g_typeKey,cal,g_wfAdj,modelSight) && !flame) memcpy(g_wfCam,cal,12);
                            if(g_typeKey && !controls::MenuControls() && controls::HandPresentationControls()
                                && WeaponVisibleForHud()) {
                                SightGuard guard;
                                if(g_equippedWeapon.owner==uintptr_t(f.weapon) && g_equippedWeapon.kind==fc2vr::weapons::Kind::Other) {
                                    g_notebookWeapon.owner=uintptr_t(f.weapon);g_notebookWeapon.key=g_typeKey;
                                    memcpy(g_notebookWeapon.origin.data(),g_wfCam,sizeof g_wfCam);
                                    memcpy(g_notebookWeapon.degrees.data(),g_wfAdj,sizeof g_wfAdj);
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    // The native on-foot run clip rotates the GPS wrist relative to the
    // camera. Keep its standing grip in controller space. Grip translation,
    // map angle settings and the native GPS attachment are applied below.
    if (f.map && (controls::LocalMapControls() || f.mapRightHeld) && !controls::MonocularOut()
        && !controls::VehicleMode() && !controls::LoadingControls() && !controls::MenuControls()
        && ((f.handAuthority && !f.handSynth) || f.mapRightHeld)) {
        static constexpr M4 gpsIdleWrist = {{
            {-0.610528f, 0.497103f, -0.616559f, 0},
            {-0.590003f, 0.233868f, 0.772789f, 0},
            {0.528349f, 0.835580f, 0.150510f, 0},
            {0, 0, 0, 1}
        }};
        M4 inverse;
        if (Inv(Bw[rh],inverse)) {
            Map=Mul(Mul(inverse,gpsIdleWrist),Am);
            static std::atomic<bool> loggedHeldWrist{false};
            if(f.mapRightHeld && !loggedHeldWrist.exchange(true))
                LOG("map right hand: fixed GPS wrist basis applied to held pose");
        }
    }
    // A long offset from the right wrist amplifies even a small native walk
    // animation. Use the wrist from the same sample as the monocular's mount.
    // The existing tracked grip translation and late presentation still apply.
    if(f.map && g_monoRelValid && controls::MonocularOut() && !controls::MonocularAtFace()) {
        M4 inverse;
        if(Inv(Bw[rh],inverse)) Map=Mul(Mul(inverse,g_monoWrist),Am);
    }
    // right hand lands on the controller grip (plus a tunable offset in the controller frame)
    // The handset remains attached to the right hand's animated fingers. Its
    // bring-to-ear clip must not turn the wrist a second time under VR tracking.
    if((swimHands || phoneMode || interiorFree) && haveSwimNeutral[1]) {
        M4 inverse;
        if(Inv(Bw[rh],inverse)) Map=Mul(Mul(inverse,swimNeutral[1]),Am);
    }
    float h0[3] = { Bw[rh].m[3][0], Bw[rh].m[3][1], Bw[rh].m[3][2] }, hm[3]; XformPt(Map, h0, hm);
    const float lateralOffset=f.leftHanded?-g_c.handOfs[0]:g_c.handOfs[0];
    float tgt[3]; for (int k = 0; k < 3; ++k) tgt[k] = grip[k] + ar[k] * lateralOffset + au[k] * g_c.handOfs[1] + ab[k] * g_c.handOfs[2];
    for (int k = 0; k < 3; ++k) Map.m[3][k] += tgt[k] - hm[k];
    if (f.map) {   // map / GPS in the hands: their own angles
        float axf[3] = { -ab[0], -ab[1], -ab[2] }, axr[3] = { ar[0], ar[1], ar[2] }, axu[3] = { au[0], au[1], au[2] };
        Normalize(axf); Normalize(axr); Normalize(axu);
        M4 T1 = Translate(-tgt[0], -tgt[1], -tgt[2]), T2 = Translate(tgt[0], tgt[1], tgt[2]);
        if (fabsf(g_c.mapRoll) > 0.1f) Map = Mul(Mul(Mul(Map, T1), RotMat(axf, g_c.mapRoll * 0.0174533f)), T2);
        if (fabsf(g_c.mapAngle) > 0.1f) Map = Mul(Mul(Mul(Map, T1), RotMat(axr, g_c.mapAngle * 0.0174533f)), T2);
        if (fabsf(g_c.mapYaw) > 0.1f) Map = Mul(Mul(Mul(Map, T1), RotMat(axu, g_c.mapYaw * 0.0174533f)), T2);
    }
    const bool boatLeft = !g_curWeapon && BoatFreeLeft(f);
    const fc2vr::controllers::Alignment baseAlignment{g_c.freeHandPalmAnchor!=0,g_c.weaponPalmAnchor!=0,g_c.macheteRoll};
    const auto rightAlignment=fc2vr::controllers::Resolve(baseAlignment,([&]{auto preset=g_c.questAlignment;preset.automatic=f.questAlignmentEnabled;return preset;}()),f.questTouch[1],f.otherControllerPalms);
    const auto leftAlignment=fc2vr::controllers::Resolve(baseAlignment,([&]{auto preset=g_c.questAlignment;preset.automatic=f.questAlignmentEnabled;return preset;}()),f.questTouch[0],f.otherControllerPalms);
    fc2vr::tracking::Vec3 rightPalm{};
    const bool rightPalmUsed=((rightAlignment.freePalm && emptyRight) || (rightAlignment.weaponPalm && !emptyRight)) && !f.map
        && HandPalmOffset(bones,n,rh,rightPalm);
    const float palmTarget[3]={tgt[0],tgt[1],tgt[2]};
    const float hPitch = phoneMode ? g_c.phonePitch : g_c.freePitch, hYaw = phoneMode ? g_c.phoneYaw : g_c.freeYaw, hRoll = phoneMode ? g_c.phoneRoll : g_c.freeRoll;
    if (!f.map && emptyRight) {   // free-hand calibration applies during strokes too
        float axf[3] = { -ab[0], -ab[1], -ab[2] }, axr[3] = { ar[0], ar[1], ar[2] }, axu[3] = { au[0], au[1], au[2] };
        Normalize(axf); Normalize(axr); Normalize(axu);
        M4 T1 = Translate(-tgt[0], -tgt[1], -tgt[2]), T2 = Translate(tgt[0], tgt[1], tgt[2]);
        if (fabsf(hRoll) > 0.1f) Map = Mul(Mul(Mul(Map, T1), RotMat(axf, hRoll * 0.0174533f)), T2);
        if (fabsf(hPitch) > 0.1f) Map = Mul(Mul(Mul(Map, T1), RotMat(axr, hPitch * 0.0174533f)), T2);
        if (fabsf(hYaw) > 0.1f) Map = Mul(Mul(Mul(Map, T1), RotMat(axu, hYaw * 0.0174533f)), T2);
    }
    f.machete = f.machete && EquippedWeapon().MeleeFor((uintptr_t)f.weapon);
    if (!interiorFree && f.machete && !g_wfActive && fabsf(rightAlignment.macheteRoll) > 0.1f) {   // turned about the controller's pointing axis
        float axf[3] = { -ab[0], -ab[1], -ab[2] }; Normalize(axf);
        Map = Mul(Mul(Mul(Map, Translate(-tgt[0], -tgt[1], -tgt[2])), RotMat(axf, rightAlignment.macheteRoll * 0.0174533f)), Translate(tgt[0], tgt[1], tgt[2]));
    }
    if (!interiorFree && f.machete && !g_wfActive && fabsf(g_c.macheteAngle) > 0.1f) {
        float axr[3] = { ar[0], ar[1], ar[2] }; Normalize(axr);
        Map = Mul(Mul(Mul(Map, Translate(-tgt[0], -tgt[1], -tgt[2])), RotMat(axr, g_c.macheteAngle * 0.0174533f)), Translate(tgt[0], tgt[1], tgt[2]));
    }
    if (!interiorFree && f.machete && !g_wfActive && fabsf(g_c.macheteYaw) > 0.1f) {   // blade angled inward (toward the body's centre line)
        float axu[3] = { au[0], au[1], au[2] }; Normalize(axu);
        Map = Mul(Mul(Mul(Map, Translate(-tgt[0], -tgt[1], -tgt[2])), RotMat(axu, g_c.macheteYaw * 0.0174533f)), Translate(tgt[0], tgt[1], tgt[2]));
    }
    if (rightPalmUsed) {
        float local[3]={rightPalm.x,rightPalm.y,rightPalm.z}, native[3],posed[3];
        XformPt(Bw[rh],local,native); XformPt(Map,native,posed);
        for (int k=0;k<3;++k) { const float d=tgt[k]-posed[k]; Map.m[3][k]+=d; tgt[k]+=d; }
        static uint8_t* logged=nullptr;
        if (logged!=skel) { logged=skel; LOG("hand palm anchor: right wrist-to-palm %.1f mm (weapons enabled %d)",sqrtf(fc2vr::tracking::DotProduct(rightPalm,rightPalm))*1000,rightAlignment.weaponPalm); }
    }
    // foregrip: where the animation puts the left hand on this weapon (rifles); pistols/one-handed: next to the right hand
    int lh = g_slot[20];
    bool lhOk = lh >= 0 && lh < n && g_armMask[lh];
    const bool manualPump=PumpFrameMode(f);
    const bool shotgunSupport=g_c.manualShotgunReload && (rifleKey==fc2vr::weapons::IthacaWeaponKey
        || rifleKey==fc2vr::special_reload::SpasHoldKey);
    // Use the settled fore-end grasp in both pump modes. Apply physical travel
    // after the shared two-hand steering below.
    M4 pumpTarget;
    const bool havePumpTarget=lhOk && (manualPump || shotgunSupport)
        && PrepareManualPumpGrip(bones,n,rh,lh,Bw,f.twoHand && f.leftValid && g_curWeapon,pumpTarget);
    const auto pumpSpan=havePumpTarget
        ? fc2vr::tracking::Subtract(Read3(pumpTarget.m[3]),Read3(h0)):fc2vr::tracking::Vec3{};
    const float pumpDistance=std::sqrt(fc2vr::tracking::DotProduct(pumpSpan,pumpSpan));
    float fg[3] = { tgt[0], tgt[1], tgt[2] };
    bool oneHanded = true;
    const float rifleSpan=std::sqrt(fc2vr::tracking::DotProduct(rifleForegrip,rifleForegrip));
    const bool authoredForegrip=lhOk && g_wfActive && scopedRifle && rifleSpan<=g_c.twoHandMaxSpan;
    const uint32_t supportKey=f.weapon && f.weapon==g_curWeapon?SupportPoseKey(rifleKey):0;
    const bool sidearm=fc2vr::presentation::SidearmSupport(supportKey);
    fc2vr::tracking::Vec3 pistolSupportPalm{};bool pistolPalmAnchor=false;
    PistolGripPose pistolGrip;M4 pistolHand{};
    if(authoredForegrip) {
        const float local[3]={rifleForegrip.x,rifleForegrip.y,rifleForegrip.z};
        XformPt(Mul(Bw[rh],Map),local,fg);
        g_lastSpan=rifleSpan;
        oneHanded=false;
    } else if(havePumpTarget && pumpDistance<=g_c.twoHandMaxSpan) {
        // Use the same settled fore-end for acquisition and for a held grip.
        XformPt(Map,pumpTarget.m[3],fg);
        g_lastSpan=pumpDistance;
        oneHanded=false;
    } else if (lhOk) {
        float l0[3] = { Bw[lh].m[3][0], Bw[lh].m[3][1], Bw[lh].m[3][2] };
        float dd[3] = { l0[0] - h0[0], l0[1] - h0[1], l0[2] - h0[2] };
        float span = sqrtf(Dot3(dd, dd));
        // Sidearms brace the firing hand. Their hip and iron-sight clips
        // place the left wrist differently and cannot define steering mode.
        oneHanded = sidearm || span > g_c.twoHandMaxSpan;
        g_lastSpan = span;
        if (!oneHanded) {
            // v232: the animation's support hand slides on the weapon while running (and pops where the cycle loops):
            // its place relative to the right hand is low-pass filtered (ForegripSmoothing, seconds)
            if (g_c.foregripSmooth > 0.0f) {
                static float sm[3]; static bool have = false; static double lt = 0; static void* lw = nullptr;
                static unsigned gripRevision=0;
                if(PoseChanged(gripRevision)) have=false;
                M4 ih; float loc[3];
                if (Inv(Bw[rh], ih)) {
                    XformPt(ih, l0, loc);
                    double tn = QpcSec(); float dt = lt > 0 ? (float)(tn - lt) : 1.0f; lt = tn;
                    if (!have || lw != g_curWeapon || dt > 0.25f) { memcpy(sm, loc, 12); have = true; lw = g_curWeapon; }
                    else { float k = 1.0f - expf(-dt / g_c.foregripSmooth); for (int q = 0; q < 3; ++q) sm[q] += (loc[q] - sm[q]) * k; }
                    XformPt(Bw[rh], sm, l0);
                }
            }
            XformPt(Map, l0, fg);
        }
        else {
            // Quest alignment moved the main wrist behind its palm, but this
            // support path still treated both targets as wrists. Use matching
            // palm contacts only when both anatomical anchors are available.
            const bool haveAuthoredSupport=g_nativePistolPoses.Find(supportKey)!=nullptr;
            pistolPalmAnchor=!f.map && !phoneMode
                && ((rightPalmUsed && leftAlignment.freePalm) || haveAuthoredSupport)
                && HandPalmOffset(bones,n,lh,pistolSupportPalm);
            Put3(fg,fc2vr::presentation::PistolSupportPoint(Read3(pistolPalmAnchor?palmTarget:tgt),Read3(ar),Read3(au),Read3(ab)));
            if(pistolPalmAnchor && g_c.ik && f.headValid && g_curWeapon && !f.machete && !ReloadActive() && controls::HandPresentationControls()
                && CapturePistolGrip(bones,n,lh,rh,pistolGrip)) {
                const M4 mainHand=Mul(Bw[rh],Map);
                fc2vr::presentation::Matrix main,placed;memcpy(main.data(),mainHand.m,64);
                const auto contact=fc2vr::presentation::PistolGripContact(main,rightPalm);
                if(ApplyNativePistolGrip(g_nativePistolPoses,supportKey,main,pistolGrip,placed)
                    || (rightPalmUsed && leftAlignment.freePalm
                        && fc2vr::presentation::PistolGripHand(main,pistolSupportPalm,contact,placed))) {
                    Put3(fg,fc2vr::presentation::PosePoint(placed,pistolSupportPalm));
                    memcpy(pistolHand.m,placed.data(),64);
                } else pistolGrip.valid=false;
            }
            pistolPalmAnchor=pistolPalmAnchor && (pistolGrip.valid || (rightPalmUsed && leftAlignment.freePalm));
        }
    }
    // two-handed: the weapon turns about the right hand so that it points at the left controller like the animation does
    bool grabbing = f.twoHand && f.leftValid && g_curWeapon;
    bool twoHand = grabbing && !oneHanded;
    {
        float r[3],up[3];toRef(fg,r);
        fc2vr::tracking::Vec3 fromGrip{},forward{};
        const bool dragunov=authoredForegrip && rifleKey==DragunovKey && g_c.manualRifleReload;
        if(dragunov) {
            using fc2vr::tracking::Subtract;
            const auto bolt=fc2vr::presentation::DragunovBoltFromRight;
            float local[3]={bolt.x,bolt.y,bolt.z},world[3];
            XformPt(Mul(Bw[rh],Map),local,world);
            fromGrip=f.game.ReferenceDirection(Subtract(Read3(world),Read3(fg)));
            forward=f.game.ReferenceDirection(Subtract(Read3(fg),Read3(tgt)));
        }
        if(g_wfActive) {
            const auto weapon=Mul(g_wfOff,Mul(Bw[rh],Map));
            memcpy(up,weapon.m[2],sizeof up);
        } else memcpy(up,au,sizeof up);
        Normalize(up);
        const auto refUp=f.game.ReferenceDirection(Read3(up));
        Lock();
        memcpy(g_foregripRef,r,12);g_foregripUpRef=refUp;g_foregripWeapon=f.weapon;
        g_foregripDragunov=dragunov;g_foregripBoltRef=fromGrip;g_foregripForwardRef=forward;
        g_foregripBoxPistol=fc2vr::presentation::BoxMagazinePistol(supportKey);
        g_foregripValid=lhOk && f.weapon && f.weapon==g_curWeapon && !f.map && !f.phone;g_oneHanded=oneHanded;
        Unlock();
    }
    float lgrip[3]; if (f.leftValid) toWorld(f.lgripO, lgrip, true);
    fc2vr::presentation::SupportHold presentationSupport;
    unjam_contact::Applied presentationContact;
    if(grabbing && lhOk) {
        using namespace fc2vr::presentation;
        const M4 controller=FromRows(ar,au,ab,grip);
        Matrix basis;memcpy(basis.data(),controller.m,64);
        fc2vr::presentation::CaptureSupport(basis,Read3(rightPalmUsed?palmTarget:tgt),Read3(fg),
            twoHand?(manualPump?fc2vr::presentation::SupportMode::Pump:fc2vr::presentation::SupportMode::Rifle):pistolGrip.valid?fc2vr::presentation::SupportMode::PistolGrip:fc2vr::presentation::SupportMode::Pistol,presentationSupport);
        presentationSupport.trackedForegrip=f.supportSpan;
        presentationSupport.trackedForegripValid=f.supportSpanValid;
        if(twoHand && presentationSupport.mode!=SupportMode::None) {
            // The authored hold still places the hand on the fore-end. Aim
            // starts from the actual controller span at the squeeze edge.
            auto left=Identity();
            memcpy(left.data()+12,lgrip,12);
            Matrix steered,seated,inverse;
            if(SupportedControllers(basis,left,presentationSupport,steered,seated)) {
                // Both bases share the right palm pivot, so the dominant
                // hand remains planted as the support hand steers.
                std::copy_n(steered.data()+12,3,basis.data()+12);
                if(Inverse(basis,inverse)) {
                    const auto turn=Multiply(inverse,steered);
                    M4 rotation;memcpy(rotation.m,turn.data(),64);
                    Map=Mul(Map,rotation);
                }
            }
        }
    }
    fc2vr::tracking::Vec3 contactPalm;
    if(!grabbing && leftAlignment.freePalm && g_c.ik && lhOk && HandPalmOffset(bones,n,lh,contactPalm)
        && unjam_contact::Prepare(f,presentationContact)) {
        Map.m[3][0]+=presentationContact.push.x;Map.m[3][1]+=presentationContact.push.y;
        Map.m[3][2]+=presentationContact.push.z;
    }
    // shots follow the sight line of the re-posed weapon
    // (steady hands: from the camera as it sat on the hand when the hold was taken, carried by the re-pose - not
    // from the game's camera now, which sways while sprinting and would make the aiming dot and shots sway with it)
    { float so[3], sf[3], su[3]; XformPt(Map, co, so); XformDir(Map, cf, sf); XformDir(Map, cu, su);
      fc2vr::tracking::Vec3 opticRefOrigin{},opticRefDirection{};
      bool opticValid=false,gustafBoreValid=false,crossbowBoreValid=false;
      if (g_wfActive) {   // v234 test 75: along the controller, from where the game's camera sits relative to the weapon
          M4 Wf = Mul(g_wfOff, Mul(Bw[rh], Map));
          if(f.machete && f.weapon && f.weapon==g_curWeapon && !f.handSynth){
              float axis[3],off[3];
              for(int k=0;k<3;k++){axis[k]=Wf.m[0][k];off[k]=Wf.m[3][k]-grip[k];}
              Normalize(axis);
              float along=Dot3(off,axis);
              for(int k=0;k<3;k++)off[k]-=along*axis[k];
              TreeFit fit{uintptr_t(f.weapon),GetTickCount64()};
              const float* basis[]={ar,au,ab};
              for(int k=0;k<3;k++){
                  fit.local[k]=Dot3(off,basis[k]);
                  fit.dir[k]=Dot3(axis,basis[k]);
              }
              if(Dot3(off,off)<.15f*.15f && fit.dir[2]<-.85f){
                  AcquireSRWLockExclusive(&treeFitLock);
                  treeFit=fit;
                  ReleaseSRWLockExclusive(&treeFitLock);
              }
          }
          // The flame effect originates at FX_FIRE. Use the same world ray for
          // the dot after the final grip pose, including any two-hand turn.
          if(flame) {
              XformPt(Wf,&flameOrigin.x,so);
              XformDir(Wf,&flameForward.x,sf);
          } else {
              XformPt(Wf,g_wfCam,so);
              XformDir(Wf,g_wfFwdL,sf);
          }
          XformDir(Wf,g_wfUpL,su);Normalize(sf);Normalize(su);
          if(!haveModelSight && rifleKey==fc2vr::weapons::DesertEagleKey && f.weapon==g_curWeapon
              && g_wSkel && !IsBadReadPtr(g_wSkel+0x20,16)) {
              const auto* model=*(Bone**)(g_wSkel+0x20);
              const int count=*(int*)(g_wSkel+0x2c);
              if(count==9 && model && !IsBadReadPtr(model,count*sizeof(Bone))) {
                  // Game-space conversion, native spread and saved angular trim follow.
                  fc2vr::weapons::DesertEagleSight(model,count,&Wf.m[0][0],so,sf,su);
              }
          }
          {   // v234 test 83: weapon alignment (the F1 menu's tick box). Ticked: 1 s with the sights lined up - the eye behind
              // them becomes the gun's sight line start (test 80) - then the right stick turns the gun onto the dot (test 82).
              // Unticked (or another gun drawn): saved per gun type ([Sights] in fc2vr.ini).
              static bool on = false; static ULONGLONG t0 = 0; static double acc[2][3]; static int n = 0; static uint32_t key = 0;
              static uintptr_t owner = 0;
              static bool adjOn = false; static float adjP[3], adj[4]; static ULONGLONG lastA = 0;
              SightGuard guard;
              const ULONGLONG tn = GetTickCount64();
              const bool gun = g_typeKey && WeaponVisibleForHud() && EquippedWeapon().kind==fc2vr::weapons::Kind::Other;
              const bool sameGun = key == g_typeKey && owner == uintptr_t(f.weapon) && gun;
              if ((on || adjOn) && (!g_alignWant || !sameGun)) {   // untick or another weapon: save
                  if (adjOn && !g_alignDiscard.exchange(false) && sameGun && SightCalPut(key,adjP,adj)) { xr::Haptic(1, 0.5f, 0.06f);
                      LOG("arms: gun %08x alignment saved: sight line %.3f %.3f %.3f, gun turned %.2f deg right %.2f deg up, dot %.2f deg right %.2f deg up", key, adjP[0], adjP[1], adjP[2], adj[0], adj[1], adj[2], adj[3]); }
                  if (!sameGun) CancelAlignMode();
                  on = adjOn = false; g_calAdjOn = false; g_alignState = 0;
              }
              if (g_alignWant == 2 && !on && !adjOn && gun) {   // the dot: no eye reading, straight to the stick
                  owner = uintptr_t(f.weapon); key = g_typeKey; g_alignKey = key; memcpy(adjP, g_wfCam, 12); memcpy(adj, g_wfAdj, 16); memcpy(g_calAdjLive, adj, 16); memcpy(g_alignAdj, adj, 16);
                  g_calAdjOn = true; adjOn = true; lastA = 0; g_alignState = 2; xr::Haptic(1, 0.3f, 0.05f);
              }
              if (g_alignWant && !on && !adjOn) {
                  if (gun && f.headValid) { on = true; t0 = tn; n = 0; owner = uintptr_t(f.weapon); key = g_typeKey; memset(acc, 0, sizeof acc); g_alignKey = key; g_alignState = 1; xr::Haptic(1, 0.3f, 0.05f); }
                  else g_alignState = 0;
              }
              if (adjOn) {   // the right stick turns the gun (up to 3 deg/s; a light push for fine steps)
                  float dt = lastA ? (float)(tn - lastA) * 0.001f : 0; lastA = tn; if (dt > 0.1f) dt = 0.1f;
                  xr::HandState hs[2]; XrPosef hp; bool hv = false;
                  if (xr::InputSnapshot(hs, hp, hv)) for (int a2 = 0; a2 < 2; ++a2) {
                      float v = a2 ? hs[1].stick.y : hs[1].stick.x; if (fabsf(v) < 0.15f) continue;
                      float sg = v > 0 ? 1.0f : -1.0f; v = (fabsf(v) - 0.15f) / 0.85f;
                      const int ix = (g_alignWant == 2 ? 2 : 0) + a2;
                      adj[ix] += sg * v * v * 3.0f * dt; if (adj[ix] > 10) adj[ix] = 10; if (adj[ix] < -10) adj[ix] = -10;
                  }
                  memcpy(g_calAdjLive, adj, 16); memcpy(g_alignAdj, adj, 16);
              }
              M4 iwf;
              if (on && f.headValid && Inv(Wf, iwf)) {
                  for (int e = 0; e < 2; ++e) { float ew[3], el[3]; toWorld(e ? f.eyeR : f.eyeL, ew, true); XformPt(iwf, ew, el); for (int k = 0; k < 3; ++k) acc[e][k] += el[k]; }
                  ++n;
                  if (tn - t0 > 1000 && n > 10) {
                      on = false; float best = 1e9f; int be = -1; float pe[2][3];
                      for (int e = 0; e < 2; ++e) {
                          for (int k = 0; k < 3; ++k) pe[e][k] = (float)(acc[e][k] / n);
                          // the eye nearer the gun's centre plane (the sights sit on it)
                          float uw[3] = { -g_wfDe[0] * g_wfDe[2], -g_wfDe[1] * g_wfDe[2], 1.0f - g_wfDe[2] * g_wfDe[2] }; Normalize(uw);
                          float sw[3] = { g_wfDe[1] * uw[2] - g_wfDe[2] * uw[1], g_wfDe[2] * uw[0] - g_wfDe[0] * uw[2], g_wfDe[0] * uw[1] - g_wfDe[1] * uw[0] };
                          float dl = fabsf(Dot3(pe[e], sw)); if (dl < best) { best = dl; be = e; }
                      }
                      LOG("arms: alignment eye capture for gun %08x - left eye %.3f %.3f %.3f, right eye %.3f %.3f %.3f (gun frame); %s eye %.1f cm beside the gun's centre",
                          key, pe[0][0], pe[0][1], pe[0][2], pe[1][0], pe[1][1], pe[1][2], be ? "right" : "left", best * 100.0f);
                      if (be >= 0 && best < 0.15f && Dot3(pe[be], pe[be]) < 0.8f * 0.8f) { memcpy(adjP, pe[be], 12); memcpy(g_wfCam, pe[be], 12); XformPt(Wf, g_wfCam, so); }
                      else { memcpy(adjP, g_wfCam, 12); LOG("arms: alignment - neither eye was behind the sights, the sight line start is kept"); }
                      memcpy(adj, g_wfAdj, 16); memcpy(g_calAdjLive, adj, 16); memcpy(g_alignAdj, adj, 16); g_calAdjOn = true; adjOn = true; lastA = 0; g_alignState = 2;
                      xr::Haptic(1, 0.5f, 0.06f); LOG("arms: gun %08x alignment - right stick turns the gun onto the dot", key);
                  }
              }
          }
          // v234 test 79: the gun is turned so its own sight line runs along the controller, so the dot follows the controller
          if (HeldMelee() == 0) {   // v234 test 84: the dot's own turn (right / up), set in the alignment menu
              const float* da = g_calAdjOn && g_alignKey==g_typeKey ? g_calAdjLive + 2 : g_wfAdj + 2;
              if (da[0] != 0 || da[1] != 0) {
                  float r[3] = { sf[1] * su[2] - sf[2] * su[1], sf[2] * su[0] - sf[0] * su[2], sf[0] * su[1] - sf[1] * su[0] }; Normalize(r);
                  const float ty = tanf(da[0] * 0.0174533f), tp = tanf(da[1] * 0.0174533f);
                  for (int k = 0; k < 3; ++k) sf[k] += r[k] * ty + su[k] * tp;
                  Normalize(sf);
              }
          }
          if(CrossbowPresentationEnabled() && g_wSkel && !IsBadReadPtr(g_wSkel+0x20,16)) {
              auto model=*(Bone**)(g_wSkel+0x20);const int count=*(int*)(g_wSkel+0x2C);
              if(count==fc2vr::crossbow_attachment::Count && model && !IsBadReadPtr(model,count*sizeof(Bone))
                  && fc2vr::crossbow_attachment::Model(model,count)) {
                  // Use the authored optical axis and actual bolt socket in
                  // the re-posed gun, including one-handed holds.
                  crossbowBoreValid=fc2vr::crossbow_attachment::Bore(model,count,&Wf.m[0][0],so,sf);
                  const auto* profile=fc2vr::physical_scope::Find(g_typeKey);
                  fc2vr::physical_scope::Lens lens;
                  M4 frame;memcpy(frame.m,model[1].model,64);frame=Mul(frame,Wf);
                  opticValid=profile && fc2vr::physical_scope::BuildLens(*profile,&frame.m[0][0],lens);
                  if(opticValid) {
                      const auto surface=fc2vr::tracking::Subtract(lens.center,fc2vr::tracking::Scale(lens.forward,profile->rearSurfaceDepth+.00015f));
                      opticRefOrigin=f.game.ReferencePosition(surface);opticRefDirection=f.game.ReferenceDirection(lens.forward);
                  }
              }
          }
          if(gustaf) {
              fc2vr::presentation::Matrix weapon;
              memcpy(weapon.data(),Wf.m,64);
              const auto scope=fc2vr::presentation::Multiply(gustafScope,weapon);
              fc2vr::tracking::Vec3 lens,axis;
              opticValid=fc2vr::launchers::GustafOptic(scope,lens,axis);
              if(opticValid) {
                  opticRefOrigin=f.game.ReferencePosition(lens);
                  opticRefDirection=f.game.ReferenceDirection(axis);
              }
              const auto tube=fc2vr::presentation::Multiply(gustafTube,weapon);
              gustafBoreValid=fc2vr::launchers::GustafBore(tube,lens,axis);
              if(gustafBoreValid){Put3(so,lens);Put3(sf,axis);}
          }
      } else if (g_alignWant) { g_alignState = 0;
      } else if (g_relHave && !f.map) {
          M4 ir; if (Inv(g_relR, ir)) {
              M4 V = Mul(Mul(ir, Bw[rh]), Map);   // the capture-time camera, re-posed with the weapon
              for (int k = 0; k < 3; ++k) { so[k] = V.m[3][k]; sf[k] = -V.m[2][k]; su[k] = V.m[1][k]; }
          }
      }
      Normalize(sf); Normalize(su);
      float sur[3]; Put3(sur, f.game.ReferenceDirection(Read3(su)));
      float sr[3], sfr[3]; Put3(sfr, f.game.ReferenceDirection(Read3(sf))); toRef(so, sr);
      // The comfort camera is presentation only. Ballistics retain the native
      // camera policy and its recoil; the native deviation below stays intact.
      Put3(so,f.gameplay.Position(Read3(sr)));Put3(sf,f.gameplay.Direction(Read3(sfr)));Normalize(sf);
      const bool authority = f.handAuthority && f.weapon && f.weapon == g_curWeapon && xr::InputCurrent(f.source,1);
      Lock(); if (g_shotWeapon != f.weapon) g_scopeTick = 0;
      g_shotSource = f.source; g_shotWeapon = f.weapon; g_shotSynth = f.handSynth;
      g_gustafBoreValid=gustafBoreValid;
      g_crossbowBoreValid=crossbowBoreValid;
      g_crossbowSightValid=crossbowBoreValid && opticValid && authority;
      if(g_crossbowSightValid) {
          auto origin=f.gameplay.Position(opticRefOrigin);origin.x+=O[0];origin.y+=O[1];origin.z+=O[2];
          g_crossbowSight={origin,f.gameplay.Direction(opticRefDirection)};
      }
      for (int k = 0; k < 3; ++k) so[k] += O[k];
      memcpy(g_shotO, so, 12); memcpy(g_shotF, sf, 12); memcpy(g_camFwdNow, cf, 12); g_shotValid = authority; memcpy(g_rayRefO, sr, 12); memcpy(g_rayRefD, sfr, 12); memcpy(g_rayRefU, sur, 12);
      g_trackedOptic=scopedRifle && g_c.weaponFollow;
      g_opticRay=false;
      if(g_trackedOptic && authority) {
          using fc2vr::presentation::Matrix;
          const auto controller=[](const float* right,const float* up,const float* back,const float* grip) {
              Matrix out;
              const auto pose=FromRows(right,up,back,grip);
              memcpy(out.data(),pose.m,64);
              return out;
          };
          const auto right=controller(f.aimR,f.aimU,f.aimB,f.gripO);
          const auto left=f.leftValid && f.leftAuthority && !f.leftSynth
              ?controller(f.laimR,f.laimU,f.laimB,f.lgripO):Matrix{};
          // Only a fresh unzoomed measurement can set the anchor. Once
          // zooming, use its retained offset and live controller movement.
          fc2vr::presentation::ScopeRay measured{},tracked;
          if(g_wfActive && (!gustaf || opticValid))
              measured={opticValid?opticRefOrigin:Read3(sr),opticValid?opticRefDirection:Read3(sfr)};
          g_opticRay=g_scopeAim.Update(f.weapon,f.source,controls::SightsUp() || f.scopeReleased,
              right,left,presentationSupport,measured,tracked);
          if(g_opticRay) {Put3(g_opticRefO,tracked.origin);Put3(g_opticRefD,tracked.direction);}
      } else g_scopeAim={};
      g_rayTick = GetTickCount(); Unlock(); }
    if(f.scopeReleased && scopedRifle && !twoHand && f.handAuthority && f.headAuthority && f.headValid) {
        const auto eye=f.game.Position(Read3(f.headO));
        const auto forward=f.game.Direction(Read3(f.headF));
        const auto shift=fc2vr::presentation::ScopeEyeClearance(
            fc2vr::tracking::Subtract(Read3(tgt),eye),forward,f.worldScale);
        Map.m[3][0]+=shift.x;Map.m[3][1]+=shift.y;Map.m[3][2]+=shift.z;
    }
    // rigid re-pose of both arm chains
    for (int i = 0; i < n && i < 512; ++i) if (g_armMask[i]) Bw[i] = Mul(Bw[i], Map);
    if(twoHand && authoredForegrip && f.weapon==g_curWeapon && !f.map && !f.phone && !f.fittingHands
        && !ReloadActive() && !ManualAmmoHandBusy() && !PhysicalUnjamActive()
        && !controls::VehicleMode() && !controls::AmmoPouchAdjusting() && controls::HandPresentationControls()) {
        // The gun is anchored to its standing hold, but the stock ADS clip
        // pulls the other wrist back to the camera/magazine. Place that wrist
        // on the same authored foregrip used for steering, before arm IK and
        // late presentation. Carry its finger subtree with the corrected hand.
        fc2vr::presentation::Matrix right,placed;memcpy(right.data(),Bw[rh].m,64);
        M4 inverse,wrist;
        if(fc2vr::presentation::PoseScopedSupport(rifleKey,launcherRig,right,placed) && Inv(Bw[lh],inverse)) {
            memcpy(wrist.m,placed.data(),64);
            SubtreeXform(Bw,bones,n,lh,Mul(inverse,wrist));
        }
    }
    int rightFingers[15]{};
    const bool repairPinned=ApplyRepairWrist(bones,n,Bw,rh,f,O,rightFingers);
    M4 mortarWrist,inverseWrist;
    bool mortarHands=false;
    const auto* mortarGrip=controls::MortarControls()?special_reload::PlantedWrist(f,O,mortarWrist,&mortarHands):nullptr;
    const bool mortarPinned=mortarGrip && Inv(Bw[rh],inverseWrist);
    if(mortarPinned) {
        // Carry the forearm and sleeve with the fixed grip before fitting the elbow.
        // This also keeps the chain together if head tracking drops before the solve.
        const int rightClavicle=g_slot[15];
        SubtreeXform(Bw,bones,n,rightClavicle>=0 && rightClavicle<n?rightClavicle:rh,Mul(inverseWrist,mortarWrist));
        MatchRightFingers(mortarGrip,bones,n,rh,rightFingers);
    }
    if(manualPump && twoHand && lhOk) {
        float localTravel[3],worldTravel[3];
        if(PumpHandTravel(f,localTravel)) {
            XformDir(Bw[rh],localTravel,worldTravel);
            SubtreeXform(Bw,bones,n,lh,Translate(worldTravel[0],worldTravel[1],worldTravel[2]));
        }
    }
    const bool bowSupported=bowLeft && twoHand && lhOk && !ManualAmmoHandBusy();
    if(bowSupported) {
        M4 relative, inverse;
        memcpy(relative.m,bowLeft->wrist.data(),64);
        if(Inv(Bw[lh],inverse))SubtreeXform(Bw,bones,n,lh,Mul(inverse,Mul(relative,Bw[rh])));
    }
    if(twoHand && lhOk && rifleKey==fc2vr::special_reload::SpasHoldKey) {
        M4 wrist,inverse;
        if(SpecialPumpWrist(f,Bw[rh],O,wrist) && Inv(Bw[lh],inverse))
            SubtreeXform(Bw,bones,n,lh,Mul(inverse,wrist));
    }
    // Estimate the neck before fitting shoulders: eye motion from a head nod
    // is not a crouch. Share this anchor with the late torso correction.
    fc2vr::tracking::Vec3 torsoAnchor,bendHints[2]{};
    unsigned itemHands=mortarHands?3u:0u;
    if((!g_c.ik || !g_c.freeLeftHand) && !f.map && !phoneMode && (controls::NormalControls() || controls::DrivingSidearm())) {
        // Physical item contact uses the displayed wrist. Only the occupied
        // hand overrides the player's free-hand and arm animation settings.
        const bool supportItem=f.weapon && f.weapon==g_curWeapon && f.leftAuthority && !f.leftSynth
            && (ManualAmmoHandBusy() || PhysicalUnjamActive());
        itemHands=fc2vr::presentation::ItemHandMask(mortarHands,supportItem,controls::PhysicalThrowHand());
    }
    float boatRoll=0;bool boatHinge=false;
    const unsigned heldControls=controls::WheelHands(true);
    int barIds[15]{};
    fc2vr::presentation::FingerPose barPose{};
    bool lockedBar=false;
    const bool wantsTiller=boatLeft && (heldControls&1u) && !f.fittingHands && !controls::MountedWeapon();
    f.tillerPinned=false;
    const bool boatTorso=f.boatDriver && f.boatDriver==controls::BoatDriver()
        && f.headValid && f.headAuthority && !controls::MountedWeapon()
        && !controls::LoadingControls() && !controls::CinematicControls() && !controls::MenuControls();
    if ((g_c.ik || itemHands) && f.headValid && TorsoAnchor(f,torsoAnchor)) {
        float hp[3], hf[3], hr[3], up[3] = { f.game.U.x, f.game.U.y, f.game.U.z };
        Put3(hp,f.game.Position(torsoAnchor));
        // In the boat the seat defines forward. Looking over the gunwale
        // must not drag the shoulders around under the tracked hand.
        Put3(hf,boatTorso?f.game.F:f.game.Direction(fc2vr::body_yaw::TorsoForward(f.bodyHeadingValid,f.TorsoYaw(),f.headF)));
        const float bodyRight[3]={f.game.R.x,f.game.R.y,f.game.R.z};
        if(!fc2vr::shoulder::Basis(hf,up,hr)){memcpy(hf,&f.game.F.x,12);memcpy(hr,bodyRight,12);}
        for (int side = 0; side < 2; ++side) {
            if(!g_c.ik && !(itemHands&(1u<<side)))continue;
            int clav = g_slot[side ? 15 : 19], upa = g_slot[side ? 14 : 18], fore = g_slot[side ? 13 : 17], hand = g_slot[side ? 12 : 20];
            if (clav < 0 || upa < 0 || fore < 0 || hand < 0 || clav >= n || upa >= n || fore >= n || hand >= n) continue;
            float sg = (side ^ int(f.leftHanded)) ? 1.0f : -1.0f;
            bool leftFree = false,chargingLocked=false; M4 MapLs; float rollAx[3] = { 0, 0, 0 }, rollP[3] = { 0, 0, 0 };
            const bool reloadSupport=!f.map && !phoneMode
                && (g_c.manualPistolReload || g_c.manualShotgunReload || g_c.manualRifleReload)
                && controls::HandPresentationControls();
            // left hand: follows the left controller unless it holds a rifle's foregrip; on a pistol it joins the right hand
            if (!side && !(grabbing && !oneHanded)) {
                if (!f.leftValid || (!swimHands && !g_c.freeLeftHand && !(itemHands&1u) && !grabbing)) continue;
                float lr[3], lu[3], lb[3], lo[3]; toWorld(f.laimR, lr, false); toWorld(f.laimU, lu, false); toWorld(f.laimB, lb, false); toWorld(f.laimO, lo, true);
                M4 AL = FromRows(lr, lu, lb, lo);
                M4 MapL = Mul(Cinv, AL);
                MapLs = MapL;
                M4 handAnim; { M4 b; memcpy(b.m, bones[hand].model, 64); b.m[0][3] = b.m[1][3] = b.m[2][3] = 0; b.m[3][3] = 1; handAnim = Mul(b, W); }
                // the free left hand (not on the weapon) always takes the empty-hands pose: a weapon's hold carries the
                // left hand of that weapon's animation (e.g. shaped for a rifle's foregrip), which looked twisted on a
                // free controller
                static M4 freeL; static bool haveFreeL = false, triedFreeL = false; static ULONGLONG tryT = 0;
                if (!grabbing) {
                    ULONGLONG tn = GetTickCount64();
                    if (g_freeLDirty) { haveFreeL = false; triedFreeL = false; g_freeLDirty = false; }
                    if (!haveFreeL && (!triedFreeL || tn - tryT > 2000)) { triedFreeL = true; tryT = tn; M4 r; if (LoadHold(0xFFFFFFFFu, r, freeL, nullptr, nullptr)) { haveFreeL = true; LOG("arms: free left hand uses the empty-hands pose"); } }
                }
                // A free hand does not change its wrist basis when the native
                // inventory temporarily has no weapon during a draw/map close.
                // The map has a separate settled native hold: reusing freeL
                // removed the transition twist but laid the map almost flat.
                const bool leftHoldsMap=f.map && !monocularFreeLeft;
                M4 mapL;
                const bool haveMapL=MapLeftHold(bones,Mul(handAnim,Cinv),
                    leftHoldsMap && controls::MapControls() && !controls::PhoneOut() && !ReloadActive(),mapL);
                if(mapArms)handAnim=Banim[hand];
                const auto leftHold=fc2vr::presentation::SelectLeftHold(leftHoldsMap,grabbing,
                    g_relHave,haveFreeL,haveMapL);
                const bool freePose=leftHold==fc2vr::presentation::LeftHold::Free;
                const bool mapPose=leftHold==fc2vr::presentation::LeftHold::Map;
                const bool neutralWrist=(swimHands || monocularFreeLeft || phoneMode) && haveSwimNeutral[0];
                bool steadyL=neutralWrist || leftHold!=fc2vr::presentation::LeftHold::Native;
                M4 relLUse = g_relL;
                if (steadyL && freePose) relLUse = freeL;
                if (mapPose) relLUse = mapL;
                if(neutralWrist) relLUse=swimNeutral[0];
                M4 newHand = steadyL ? Mul(relLUse, AL) : Mul(handAnim, MapL);
                const bool pistolLocked=grabbing && oneHanded && pistolGrip.valid;
                if(pistolLocked) newHand=pistolHand;
                M4 chargeWrist=newHand;
                float chargeBlend=1;
                bool chargeTrigger=false;
                chargingLocked=!grabbing && ManualChargingWrist(f,bones,n,hand,Bw[rh],O,chargeWrist,chargeBlend,chargeTrigger);
                if(chargingLocked) {
                    presentationSupport.mode=fc2vr::presentation::SupportMode::Charging;
                    presentationSupport.chargingBlend=chargeBlend;
                    presentationSupport.chargingTrigger=chargeTrigger;
                    presentationContact={};
                    if(chargeBlend>=1)newHand=chargeWrist;
                }
                const bool wristLocked=pistolLocked || (chargingLocked && chargeBlend>=1);
                if (steadyL || wristLocked) { M4 ih; if (Inv(handAnim, ih)) MapLs = Mul(ih, newHand); }
                if(!wristLocked) for (int k = 0; k < 3; ++k) newHand.m[3][k] = grabbing ? fg[k] : lgrip[k] - lr[k] * lateralOffset + lu[k] * g_c.handOfs[1] + lb[k] * g_c.handOfs[2];
                M4 inv; if (!Inv(Bw[hand], inv)) continue;
                M4 D = Mul(inv, newHand);
                if (!wristLocked && fabsf(g_c.leftHandRoll) > 0.1f) {   // turn the free hand about the controller's pointing axis
                    float ax[3] = { -lb[0], -lb[1], -lb[2] }; Normalize(ax);
                    float hp0[3] = { newHand.m[3][0], newHand.m[3][1], newHand.m[3][2] };
                    D = Mul(Mul(Mul(D, Translate(-hp0[0], -hp0[1], -hp0[2])), RotMat(ax, g_c.leftHandRoll * 0.0174533f)), Translate(hp0[0], hp0[1], hp0[2]));
                    memcpy(rollAx, ax, 12); memcpy(rollP, hp0, 12);
                }
                if (!wristLocked && fabsf(g_c.leftHandYaw) > 0.1f) {    // turn the free hand inward about the controller's up axis
                    float ax[3] = { -lu[0], -lu[1], -lu[2] }; Normalize(ax);
                    float hp0[3] = { newHand.m[3][0], newHand.m[3][1], newHand.m[3][2] };
                    D = Mul(Mul(Mul(D, Translate(-hp0[0], -hp0[1], -hp0[2])), RotMat(ax, g_c.leftHandYaw * 0.0174533f)), Translate(hp0[0], hp0[1], hp0[2]));
                }
                if (leftHoldsMap) {   // the map hand: the same angles, mirrored for the left side
                    float axf[3] = { -lb[0], -lb[1], -lb[2] }, axr[3] = { lr[0], lr[1], lr[2] }, axu[3] = { lu[0], lu[1], lu[2] };
                    Normalize(axf); Normalize(axr); Normalize(axu);
                    float hp0[3] = { newHand.m[3][0], newHand.m[3][1], newHand.m[3][2] };
                    M4 T1 = Translate(-hp0[0], -hp0[1], -hp0[2]), T2 = Translate(hp0[0], hp0[1], hp0[2]);
                    if (fabsf(g_c.mapRoll) > 0.1f) D = Mul(Mul(Mul(D, T1), RotMat(axf, -g_c.mapRoll * 0.0174533f)), T2);
                    if (fabsf(g_c.mapAngle) > 0.1f) D = Mul(Mul(Mul(D, T1), RotMat(axr, g_c.mapAngle * 0.0174533f)), T2);
                    if (fabsf(g_c.mapYaw) > 0.1f) D = Mul(Mul(Mul(D, T1), RotMat(axu, -g_c.mapYaw * 0.0174533f)), T2);
                } else if (!grabbing && !wristLocked) {   // controller-owned free wrist
                    float axf[3] = { -lb[0], -lb[1], -lb[2] }, axr[3] = { lr[0], lr[1], lr[2] }, axu[3] = { lu[0], lu[1], lu[2] };
                    Normalize(axf); Normalize(axr); Normalize(axu);
                    float hp0[3] = { newHand.m[3][0], newHand.m[3][1], newHand.m[3][2] };
                    M4 T1 = Translate(-hp0[0], -hp0[1], -hp0[2]), T2 = Translate(hp0[0], hp0[1], hp0[2]);
                    if (fabsf(g_c.freeRoll) > 0.1f) D = Mul(Mul(Mul(D, T1), RotMat(axf, -g_c.freeRoll * 0.0174533f)), T2);
                    if (fabsf(g_c.freePitch) > 0.1f) D = Mul(Mul(Mul(D, T1), RotMat(axr, g_c.freePitch * 0.0174533f)), T2);
                    if (fabsf(g_c.freeYaw) > 0.1f) D = Mul(Mul(Mul(D, T1), RotMat(axu, -g_c.freeYaw * 0.0174533f)), T2);
                }
                fc2vr::tracking::Vec3 leftPalm{};
                if (leftAlignment.freePalm && !grabbing && !wristLocked && !leftHoldsMap && HandPalmOffset(bones,n,hand,leftPalm)) {
                    M4 finalHand=Mul(Bw[hand],D);
                    float local[3]={leftPalm.x,leftPalm.y,leftPalm.z},palm[3]; XformPt(finalHand,local,palm);
                    for (int k=0;k<3;++k) {
                        const float target=lgrip[k]-lr[k]*lateralOffset+lu[k]*g_c.handOfs[1]+lb[k]*g_c.handOfs[2];
                        const float shift=target-palm[k]; D.m[3][k]+=shift; rollP[k]+=shift;
                    }
                    static uint8_t* logged=nullptr;
                    if (logged!=skel) { logged=skel; LOG("free hand palm anchor: left wrist-to-palm %.1f mm",sqrtf(fc2vr::tracking::DotProduct(leftPalm,leftPalm))*1000); }
                }
                if (grabbing && oneHanded && pistolPalmAnchor && !pistolLocked) {
                    const M4 finalHand=Mul(Bw[hand],D);
                    fc2vr::presentation::Matrix before,placed;memcpy(before.data(),finalHand.m,64);
                    if(fc2vr::presentation::PlaceSupportPalm(before,pistolSupportPalm,Read3(fg),placed)) {
                        for(int k=0;k<3;++k) { const float shift=placed[12+k]-before[12+k];D.m[3][k]+=shift;rollP[k]+=shift; }
                        static ULONGLONG last=0;const auto now=GetTickCount64();
                        if(now-last>5000) { last=now;LOG("pistol-19 support: palm contact active, wrist-to-palm %.1f mm",sqrtf(fc2vr::tracking::DotProduct(pistolSupportPalm,pistolSupportPalm))*1000); }
                    }
                }
                // Blend the complete controller-local hold, including the map
                // angles and palm offset. Never smooth a tracked world pose.
                M4 displayed=Mul(Bw[hand],D);
                const bool transitionAllowed=!grabbing && !chargingLocked && !phoneMode
                    && (controls::HandPresentationControls() || controls::MapControls());
                if(TransitionLeftHold(bones,AL,transitionAllowed,leftHoldsMap,displayed)) D=Mul(inv,displayed);
                if(chargingLocked && chargeBlend<1) {
                    if(chargeBlend>0) {
                        fc2vr::presentation::Matrix freeBasis,chargeBasis;
                        memcpy(freeBasis.data(),displayed.m,64);
                        memcpy(chargeBasis.data(),chargeWrist.m,64);
                        const auto eased=fc2vr::presentation::hold_detail::Blend(freeBasis,chargeBasis,chargeBlend);
                        memcpy(displayed.m,eased.data(),64);
                        D=Mul(inv,displayed);
                    }
                    M4 inverse;
                    if(Inv(handAnim,inverse))MapLs=Mul(inverse,displayed);
                }
                if(!grabbing && !chargingLocked && leftAlignment.freePalm && !f.map && !phoneMode
                    && HandPalmOffset(bones,n,hand,leftPalm)
                    && unjam_contact::Clamp(f,displayed,leftPalm,presentationContact)) {
                    D=Mul(inv,displayed);
                    rollP[0]+=presentationContact.correction.x;rollP[1]+=presentationContact.correction.y;
                    rollP[2]+=presentationContact.correction.z;
                }
                leftFree = true;
                SubtreeXform(Bw, bones, n, hand, D);
                if((boatLeft || monocularFreeLeft || neutralWrist || freePose || mapPose || reloadSupport) && !phoneMode && !grabbing && (!chargingLocked || chargeBlend<1)
                    && (boatLeft || controls::HandPresentationControls() || controls::MapControls())) {
                    const bool settled=!g_curWeapon || (g_onHandSince && GetTickCount64()-g_onHandSince>1000);
                    KeepFreeLeftFingers(bones,n,hand,Bw,!boatLeft && !swimming && settled && !ReloadActive() && f.lSqueeze<.35f
                        && !ManualAmmoHandBusy() && !controls::PhysicalThrowClaimed(0)
                        && !f.map && !controls::MapControls(),monocularFreeLeft);
                }
                if(pistolLocked) {
                    fc2vr::presentation::Matrix wrist;memcpy(wrist.data(),Bw[hand].m,64);
                    for(int finger=0;finger<15;++finger) {
                        const auto posed=fc2vr::presentation::Multiply(pistolGrip.local[finger],wrist);
                        memcpy(Bw[pistolGrip.left[finger]].m,posed.data(),64);
                    }
                    static ULONGLONG last=0;const auto now=GetTickCount64();
                    if(now-last>5000) { last=now;LOG("sidearm support: %s grip active (15 finger bones, pose %08x)",pistolGrip.native?"authored iron-sight":"mirrored fallback",(unsigned)supportKey); }
                }
            }
            // Each arm turns with its own controller only: the clavicle and upper arm keep the body's (animated) orientation
            // instead of the right controller's, and the free left forearm takes the left controller's orientation, so
            // rolling one controller turns that hand and forearm together and never the other arm.
            if (g_c.armsIndependent) {
                Bw[clav] = Banim[clav]; Bw[upa] = Banim[upa];
                for (int i = 0; i < n && i < 512; ++i) {
                    if (!g_armMask[i] || i == upa || i == fore || i == hand) continue;
                    int par = bones[i].parent;
                    if (par == clav || par == upa) Bw[i] = Banim[i];
                }
                if (leftFree) {
                    M4 Rf = Translate(0, 0, 0);
                    if (fabsf(g_c.leftHandRoll) > 0.1f && Dot3(rollAx, rollAx) > 0.5f)
                        Rf = Mul(Mul(Translate(-rollP[0], -rollP[1], -rollP[2]), RotMat(rollAx, g_c.leftHandRoll * g_c.leftForearmTwist * 0.0174533f)), Translate(rollP[0], rollP[1], rollP[2]));
                    Bw[fore] = Mul(Mul(Banim[fore], MapLs), Rf);
                    for (int i = 0; i < n && i < 512; ++i)
                        if (g_armMask[i] && i != hand && bones[i].parent == fore) Bw[i] = Mul(Mul(Banim[i], MapLs), Rf);
                }
            }
            // special controls (phone, watch, ...): the wrist keeps its normal bend - the forearm sits on the hand as in
            // a normal hold, not as the game's phone animation bends it
            const bool stableFree=!side && leftFree && !grabbing && !chargingLocked && !phoneMode
                && (boatLeft || monocularFreeLeft || controls::HandPresentationControls() || controls::MapControls());
            const bool captureFree=!boatLeft && !swimming && stableFree && !f.map && !controls::MapControls() && !ReloadActive()
                && f.lSqueeze<.35f && !ManualAmmoHandBusy() && !controls::PhysicalThrowClaimed(0)
                && (!g_curWeapon || (g_onHandSince && GetTickCount64()-g_onHandSince>1000));
            M4 oldFore=Bw[fore];
            const bool settledFore=!mapArms && stableFree && KeepFreeLeftForearm(bones,n,hand,fore,Bw,captureFree);
            if(settledFore) {
                M4 inverse;
                if(Inv(oldFore,inverse)) for(int i=0;i<n && i<512;++i)
                    if(g_armMask[i] && i!=hand && bones[i].parent==fore) Bw[i]=Mul(Mul(Bw[i],inverse),Bw[fore]);
            } else if (!mapArms && !controls::NormalControls() && g_haveForeRel[side] && (side || leftFree)) {
                M4 iaf; bool okf = Inv(Banim[fore], iaf);
                Bw[fore] = Mul(g_foreRel[side], Bw[hand]);
                if (okf) for (int i = 0; i < n && i < 512; ++i)
                    if (g_armMask[i] && i != hand && bones[i].parent == fore) Bw[i] = Mul(Mul(Banim[i], iaf), Bw[fore]);
            }
            // Capture the visible wrist in the driver's basis. The native left
            // wrist is stowed behind the seat. Constrain only along the lever arc.
            controls::DirectWheelPose lever{};
            if(!side && stableFree && wantsTiller && controls::ReadDirectWheel(lever)
                    && lever.tiller && lever.vehicle==f.boatDriver){
                static thread_local uint64_t hold=0;
                static thread_local fc2vr::tracking::Vec3 start{};
                constexpr float radius=fc2vr::wheel::TillerRadius;
                float a=lever.degrees*.01745329252f;
                // The hinge probe needs motion on each grab. Keep the calibrated
                // pose active even when the driver holds the lever still.
                float shown=0;
                if(!cockpit_wheel::TillerAngle(lever,shown))shown=lever.degrees;
                if(fc2vr::presentation::MatchPlayerFingers(bones,n,hand,0,barIds)){
                    M4 inverse;
                    if(Inv(MountBone(bones[hand]),inverse)){
                        fc2vr::presentation::FingerPose sample;
                        for(int k=0;k<15;k++){
                            auto digit=Mul(MountBone(bones[barIds[k]]),inverse);
                            memcpy(sample[k].data(),digit.m,64);
                        }
                        fc2vr::presentation::Matrix wrist;
                        if(fc2vr::presentation::tiller::Pose(sample,f.game,shown,wrist,barPose)){
                            memcpy(Bw[hand].m,wrist.data(),64);
                            lockedBar=f.tillerPinned=true;
                        }
                    }
                }
                if(!lockedBar){
                auto local=f.game.ReferencePosition(Read3(Bw[hand].m[3]));
                if(hold!=lever.hold){
                    hold=lever.hold;start=local;
                    start.z-=radius*sinf(a);start.y+=radius*(1-cosf(a));
                }
                auto goal=start;goal.z+=radius*sinf(a);goal.y-=radius*(1-cosf(a));
                const auto shift=fc2vr::tracking::Subtract(f.game.Position(goal),Read3(Bw[hand].m[3]));
                if(fc2vr::tracking::DotProduct(shift,shift)<.30f*.30f){
                    for(int i=0;i<n && i<512;++i)if(i==hand || i==fore || (g_armMask[i] && bones[i].parent==fore))
                        Put3(Bw[i].m[3],fc2vr::tracking::Add(Read3(Bw[i].m[3]),shift));
                    f.tillerPinned=true;
                }
                }
            }
            // Preserve the complete skinning chain, not just the watch mount.
            // The solved elbow and hand positions remain live.
            if(!side && stableFree && !f.fittingHands) {
                static BoatArmPose boatArm;
                if(boatLeft || (settledFore && captureFree && controls::NormalControls())) {
                    const bool restored=boatArm.Update(bones,n,upa,fore,hand,Bw,boatLeft);
                    static uint64_t report=0;
                    if(boatLeft && GetTickCount64()>=report){
                        report=GetTickCount64()+3000;
                        DLOG("boat: full arm restored=%d helpers=%d",int(restored),restored?6:0);
                    }
                }
            }
            float S[3], E0[3], T[3], P0[3];
            for (int k = 0; k < 3; ++k) { P0[k] = Bw[upa].m[3][k]; E0[k] = Bw[fore].m[3][k]; T[k] = Bw[hand].m[3][k]; }
            float E0u[3];   // the elbow as the (old) upper arm sees it
            { M4 iua; float lp[3], fp[3] = { Banim[fore].m[3][0], Banim[fore].m[3][1], Banim[fore].m[3][2] };
              if (Inv(Banim[upa], iua)) { XformPt(iua, fp, lp); XformPt(Bw[upa], lp, E0u); } else memcpy(E0u, E0, 12); }
            for (int k = 0; k < 3; ++k) S[k] = hp[k] + hr[k] * (sg * g_c.shoulderSide) - up[k] * g_c.shoulderDown - hf[k] * g_c.shoulderBack;
            // bone lengths from the animated pose (the free left hand has already been moved to the controller)
            float a, b;
            { float u0[3] = { Banim[upa].m[3][0], Banim[upa].m[3][1], Banim[upa].m[3][2] }, f0[3] = { Banim[fore].m[3][0], Banim[fore].m[3][1], Banim[fore].m[3][2] },
                    h0b[3] = { Banim[hand].m[3][0], Banim[hand].m[3][1], Banim[hand].m[3][2] };
              a = Dist(u0, f0); b = Dist(f0, h0b); }
            float dv[3] = { T[0] - S[0], T[1] - S[1], T[2] - S[2] }; float dl = sqrtf(Dot3(dv, dv));
            if (dl < 1e-4f) continue;
            float nrm[3] = { dv[0] / dl, dv[1] / dl, dv[2] / dl };
            // Keep the tracked wrist exact. The empty weapon hand has no
            // prop to follow and can pull the shirt in front of the eyes at
            // full extension. Never change a constrained or seated pose.
            if(side && dl>.995f*(a+b) && !g_curWeapon && !f.weapon && !itemHands
                && f.handAuthority && !f.handSynth && !f.fittingHands && !f.map && !phoneMode
                && !swimming && !repairPinned && !mortarPinned && controls::NormalControls()
                && !controls::VehicleMode() && !controls::PassiveRide() && !controls::MountedWeapon()
                && !controls::TurretGripClaimed() && !ClimbingActive() && !ReloadActive()
                && !(controls::WorldGripHands()&2u) && !controls::PhysicalThrowClaimed(1)) {
                const float reach=fc2vr::shoulder::ReachScale(dl,.995f*(a+b),f.worldScale);
                a*=reach;b*=reach;
            }
            float maxL = 0.995f * (a + b), minL = fabsf(a - b) + 0.05f;
            // v231 soft IK: near full reach a millimetre of hand distance moved the elbow by centimetres (and flipped
            // the upper-arm twist), so the arms twitched with the gun held out. From SoftIkStart of the arm's length
            // the shoulder eases toward the hand instead, so the elbow never reaches the unstable straight zone.
            if (g_c.softIk > 0.5f && g_c.softIk < 0.99f) {
                float sStart = g_c.softIk * (a + b), r = maxL - sStart;
                if (r > 1e-4f && dl > sStart) {
                    float deff = sStart + r * (1.0f - expf(-(dl - sStart) / r));
                    float pull = dl - deff;
                    if (!side && !f.tillerPinned && !grabbing && !chargingLocked && pull > g_c.softIkMaxPull) {   // free left hand far out: shoulder stays near the body
                        float over = pull - g_c.softIkMaxPull, nT[3]; for (int k = 0; k < 3; ++k) nT[k] = T[k] - nrm[k] * over;
                        M4 tr = Translate(nT[0] - T[0], nT[1] - T[1], nT[2] - T[2]); SubtreeXform(Bw, bones, n, hand, tr);
                        for (int k = 0; k < 3; ++k) T[k] = nT[k];
                        pull = g_c.softIkMaxPull;
                    }
                    for (int k = 0; k < 3; ++k) S[k] = T[k] - nrm[k] * deff;
                    dl = deff;
                }
            }
            if (dl > maxL) {
                if (!side && !f.tillerPinned && !grabbing && !chargingLocked) {   // free left hand out of reach: keep the shoulder on the body, stop the hand short
                    float nT[3]; for (int k = 0; k < 3; ++k) nT[k] = S[k] + nrm[k] * maxL;
                    M4 tr = Translate(nT[0] - T[0], nT[1] - T[1], nT[2] - T[2]);
                    SubtreeXform(Bw, bones, n, hand, tr);
                    for (int k = 0; k < 3; ++k) T[k] = nT[k];
                } else for (int k = 0; k < 3; ++k) S[k] = T[k] - nrm[k] * maxL;
                dl = maxL;
            }
            if (dl < minL) { for (int k = 0; k < 3; ++k) S[k] = T[k] - nrm[k] * minL; dl = minL; }
            float cosA = (a * a + dl * dl - b * b) / (2 * a * dl); cosA = cosA > 1 ? 1 : cosA < -1 ? -1 : cosA;
            float sinA = sqrtf(1 - cosA * cosA);
            {   // v231: the elbow's sideways offset is damped a little (it is not tracked, the hands stay exact)
                static float smS[2] = { -1, -1 }; static ULONGLONG lt2[2] = { 0, 0 }; ULONGLONG tn = GetTickCount64();
                static unsigned bendRevision=0;
                if(PoseChanged(bendRevision)){smS[0]=smS[1]=-1;lt2[0]=lt2[1]=0;}
                float dt = lt2[side] ? (float)(tn - lt2[side]) * 0.001f : 1.0f; lt2[side] = tn;
                if (smS[side] < 0 || dt > 0.25f || g_c.elbowSmooth <= 0) smS[side] = sinA;
                else smS[side] += (sinA - smS[side]) * (1.0f - expf(-dt / g_c.elbowSmooth));
                float sa = smS[side];
                float maxSin = sqrtf(fmaxf(0.0f, 1.0f - cosA * cosA)) + 0.05f; if (sa > maxSin) sa = maxSin;
                sinA = sa; }
            // elbow hint: down, out to the side, a little back
            float pole[3]; for (int k = 0; k < 3; ++k) pole[k] = -up[k] + hr[k] * sg * 0.6f - hf[k] * 0.3f;
            if((f.bodyHeadingValid && !f.bonePubSeat) || (!side && boatLeft)) {
                float modelHint[3];XformDir(Winv,pole,modelHint);
                bendHints[side]=Read3(modelHint);
            }
            float pd = Dot3(pole, nrm); for (int k = 0; k < 3; ++k) pole[k] -= nrm[k] * pd; Normalize(pole);
            float E[3]; for (int k = 0; k < 3; ++k) E[k] = S[k] + nrm[k] * (a * cosA) + pole[k] * (a * sinA);
            // upper arm and forearm turned onto the new segments, twist bones follow their segment
            M4 oldU = Bw[upa], oldF = Bw[fore];
            float H0[3]; for (int k = 0; k < 3; ++k) H0[k] = E0[k] + (Banim[hand].m[3][k] - Banim[fore].m[3][k]);   // old forearm direction
            { // the rigid re-pose rotated the forearm; recover its direction from the bone itself
              float d0[3] = { Banim[hand].m[3][0] - Banim[fore].m[3][0], Banim[hand].m[3][1] - Banim[fore].m[3][1], Banim[hand].m[3][2] - Banim[fore].m[3][2] }, dl0[3];
              M4 af; if (Inv(Banim[fore], af)) { XformDir(af, d0, dl0); XformDir(oldF, dl0, d0); for (int k = 0; k < 3; ++k) H0[k] = E0[k] + d0[k]; } }
            M4 newU = AimSegment(oldU, P0, E0u, S, E), newF = AimSegment(oldF, E0, H0, E, T);
            if (g_c.armsIndependent && g_c.upperArmTwist > 0.0f) {
                // the upper arm follows part of the forearm's turn (relative to how they sit in the animation),
                // measured about the upper arm's axis on the bone axis closest to the elbow's hinge
                float ur[3], fr[3], n0[3];
                for (int k = 0; k < 3; ++k) { ur[k] = Banim[fore].m[3][k] - Banim[upa].m[3][k]; fr[k] = Banim[hand].m[3][k] - Banim[fore].m[3][k]; }
                n0[0] = ur[1] * fr[2] - ur[2] * fr[1]; n0[1] = ur[2] * fr[0] - ur[0] * fr[2]; n0[2] = ur[0] * fr[1] - ur[1] * fr[0];
                static int hingeRow[2] = { -1, -1 };
                if (Dot3(n0, n0) > 1e-8f) { Normalize(n0); int best = 0; float bv = -1;
                    for (int r = 0; r < 3; ++r) { float row[3] = { Banim[upa].m[r][0], Banim[upa].m[r][1], Banim[upa].m[r][2] }; Normalize(row); float v = fabsf(Dot3(row, n0)); if (v > bv) { bv = v; best = r; } }
                    hingeRow[side] = best; }
                int kr = hingeRow[side];
                if (kr >= 0) {
                    auto twist = [&](const M4& U, const M4& F, const float* axis) {
                        float ax[3] = { axis[0], axis[1], axis[2] }; Normalize(ax);
                        float a[3] = { U.m[kr][0], U.m[kr][1], U.m[kr][2] }, b[3] = { F.m[kr][0], F.m[kr][1], F.m[kr][2] };
                        float da = Dot3(a, ax), db = Dot3(b, ax);
                        for (int k = 0; k < 3; ++k) { a[k] -= ax[k] * da; b[k] -= ax[k] * db; }
                        float c[3] = { a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0] };
                        return atan2f(Dot3(c, ax), Dot3(a, b));
                    };
                    float u1[3] = { E[0] - S[0], E[1] - S[1], E[2] - S[2] };
                    float d = twist(newU, newF, u1) - twist(Banim[upa], Banim[fore], ur);
                    while (d > 3.14159265f) d -= 6.2831853f; while (d < -3.14159265f) d += 6.2831853f;
                    Normalize(u1);
                    // v231: a nearly straight arm has no hinge to measure the twist about - the angle jumps from frame
                    // to frame (up to ~170 deg seen while the gun was held out), which made the arms twitch. Fade the
                    // twist out as the elbow straightens, limit it, and smooth it over a few frames.
                    {   float fdir[3] = { T[0] - E[0], T[1] - E[1], T[2] - E[2] }; Normalize(fdir);
                        float bend = acosf(fmaxf(-1.0f, fminf(1.0f, Dot3(u1, fdir)))) * 57.2958f;   // 0 = straight
                        float w = fminf(1.0f, fmaxf(0.0f, (bend - g_c.twistFadeFrom) / fmaxf(1.0f, g_c.twistFadeTo - g_c.twistFadeFrom)));
                        d *= w;
                        const float lim = 1.5708f; if (d > lim) d = lim; if (d < -lim) d = -lim;
                        static float sm[2] = { 0, 0 }; static ULONGLONG lt[2] = { 0, 0 }; ULONGLONG tn = GetTickCount64();
                        static unsigned twistRevision=0;
                        if(PoseChanged(twistRevision)){sm[0]=sm[1]=0;lt[0]=lt[1]=0;}
                        float dt = lt[side] ? (float)(tn - lt[side]) * 0.001f : 1.0f; lt[side] = tn;
                        float k = (dt > 0.25f || g_c.twistSmooth <= 0) ? 1.0f : 1.0f - expf(-dt / g_c.twistSmooth);
                        sm[side] += (d - sm[side]) * k; d = sm[side];
                        g_dgBend[side] = bend; }
                    newU = Mul(Mul(Mul(newU, Translate(-S[0], -S[1], -S[2])), RotMat(u1, d * g_c.upperArmTwist)), Translate(S[0], S[1], S[2]));
                }
            }
            if(!side && !f.fittingHands && ((boatLeft && boatTorso) ||
                    (settledFore && captureFree && controls::NormalControls()))){
                static fc2vr::torso::Elbow hinge;
                fc2vr::presentation::Matrix upper;memcpy(upper.data(),newU.m,64);
                boatHinge=hinge.Roll(uintptr_t(bones),boatTorso,upper,Read3(S),Read3(E),Read3(T),boatRoll);
                if(boatHinge){
                    float axis[3]={E[0]-S[0],E[1]-S[1],E[2]-S[2]};Normalize(axis);
                    newU=Mul(Mul(Mul(newU,Translate(-S[0],-S[1],-S[2])),RotMat(axis,boatRoll)),Translate(S[0],S[1],S[2]));
                }
            }
            M4 iu, iF; if (!Inv(oldU, iu) || !Inv(oldF, iF)) continue;
            M4 Du = Mul(iu, newU), Df = Mul(iF, newF);
            for (int i = 0; i < n && i < 512; ++i) {
                if (!g_armMask[i] || i == hand || i == upa || i == fore) continue;
                int par = bones[i].parent;
                if (par == upa && i != fore) Bw[i] = Mul(Bw[i], Du);          // upper-arm twist bones
                else if (par == fore && i != hand) Bw[i] = Mul(Bw[i], Df);    // forearm twist bones
            }
            if (!g_c.armsIndependent && leftFree && fabsf(g_c.leftHandRoll) > 0.1f && g_c.leftForearmTwist > 0.0f) {
                // share the hand's roll with the forearm twist bones so the wrist doesn't look wrung
                float ax[3] = { T[0] - E[0], T[1] - E[1], T[2] - E[2] }; Normalize(ax);
                M4 R = Mul(Mul(Translate(-E[0], -E[1], -E[2]), RotMat(ax, g_c.leftHandRoll * g_c.leftForearmTwist * 0.0174533f)), Translate(E[0], E[1], E[2]));
                for (int i = 0; i < n && i < 512; ++i)
                    if (g_armMask[i] && i != hand && i != fore && bones[i].parent == fore) Bw[i] = Mul(Bw[i], R);
            }
            Bw[upa] = newU; Bw[fore] = newF;
            if (g_c.clavSmooth > 0.0f) {
                // v232: the clavicles kept the animation's orientation, which swings ~12 cm with the running cycle and
                // pops where it loops, while the shoulder is held on the view: the shoulders and upper arms twitched.
                // The animated clavicle (relative to the camera bone) is low-pass filtered (ClavicleSmoothing, seconds)
                // and placed so that it ends at the shoulder.
                static float sq[2][4]; static float sc[2][3]; static bool have[2] = { false, false }; static double lt[2] = { 0, 0 };
                static unsigned clavicleRevision=0;
                if(PoseChanged(clavicleRevision)){have[0]=have[1]=false;lt[0]=lt[1]=0;}
                M4 icw; float lp[3]; M4 ica;
                if (Inv(camW, icw) && Inv(Banim[clav], ica)) {
                    float up0[3] = { Banim[upa].m[3][0], Banim[upa].m[3][1], Banim[upa].m[3][2] }; XformPt(ica, up0, lp);   // shoulder in the clavicle's frame
                    M4 rel = Mul(Banim[clav], icw); float q[4]; MatQuat(rel, q);
                    float scl[3]; for (int c = 0; c < 3; ++c) scl[c] = sqrtf(rel.m[c][0] * rel.m[c][0] + rel.m[c][1] * rel.m[c][1] + rel.m[c][2] * rel.m[c][2]);
                    double tn = QpcSec(); float dt = lt[side] > 0 ? (float)(tn - lt[side]) : 1.0f; lt[side] = tn;
                    if (mapArms || !have[side] || dt > 0.25f) { memcpy(sq[side], q, 16); have[side] = true; }
                    else { float o[4]; QuatNlerp(sq[side], q, 1.0f - expf(-dt / g_c.clavSmooth), o); memcpy(sq[side], o, 16); }
                    memcpy(sc[side], scl, 12);
                    M4 r = QuatMat(sq[side]); for (int c = 0; c < 3; ++c) for (int j = 0; j < 3; ++j) r.m[c][j] *= sc[side][c];
                    M4 nc = Mul(r, camW);
                    float e[3]; nc.m[3][0] = nc.m[3][1] = nc.m[3][2] = 0; XformPt(nc, lp, e);
                    for (int k = 0; k < 3; ++k) nc.m[3][k] = S[k] - e[k];
                    M4 io; if (Inv(Bw[clav], io)) { M4 D = Mul(io, nc);
                        for (int i = 0; i < n && i < 512; ++i) if (g_armMask[i] && i != upa && bones[i].parent == clav) Bw[i] = Mul(Bw[i], D); }
                    Bw[clav] = nc;
                } else for (int k = 0; k < 3; ++k) Bw[clav].m[3][k] += S[k] - P0[k];
            } else
            for (int k = 0; k < 3; ++k) Bw[clav].m[3][k] += S[k] - P0[k];       // clavicle follows the shoulder
        }
    }
    // helper bones follow their arm bone: new = old * inv(leaderAnim) * leaderNew
    // The right arm's helper (bone 105, on the forearm; parented to the root) carries the weapon. Its animated place
    // relative to the hand changes in reloads (the crossbow turned on its side to load a bolt), weapon jams etc. -
    // it is held where it sat in the hand once the weapon had settled after being drawn.
    for (int i = 0; i < n && i < 512; ++i) {
        int j = g_follow[i]; if (j < 0) continue;
        M4 inv; if (!Inv(Banim[j], inv)) continue;
        M4 bw = g_folAnim[i];
        M4 r = Mul(Mul(bw, inv), Bw[j]);
        bool right = false;
        for (int q = j, g = 0; q >= 0 && q < n && g < 64; q = bones[q].parent, ++g) if (q == g_slot[15]) { right = true; break; }
        if (right && false) {   // off: bone 105 is a forearm/sleeve helper (locking it bent the right elbow)
            static M4 off[512], offPrev[512]; static void* offW[512]; static bool have[512]; static ULONGLONG wT[512], stillT[512];
            ULONGLONG t = GetTickCount64();
            void* w = g_curWeapon;
            M4 ih, onow; bool okh = Inv(Banim[rh], ih);
            if (okh) onow = Mul(bw, ih);   // animated: helper relative to the animated hand
            if (offW[i] != w) { offW[i] = w; have[i] = false; wT[i] = t; stillT[i] = t; if (okh) offPrev[i] = onow; }
            if (okh && !have[i] && w) {
                float dp = 0, dr = 0; for (int k = 0; k < 3; ++k) { float d = onow.m[3][k] - offPrev[i].m[3][k]; dp += d * d; dr += Dot3(onow.m[k], offPrev[i].m[k]); }
                bool still = sqrtf(dp) < 0.002f && dr > 2.998f;
                offPrev[i] = onow;
                if (!still || !controls::NormalControls()) stillT[i] = t;
                if (t - wT[i] > 1200 && t - stillT[i] > 400) { off[i] = onow; have[i] = true; LOG("arms: weapon %p held fixed in the hand (helper bone %d)", w, i); }
            }
            if (have[i] && w) r = Mul(off[i], Bw[rh]);
        }
        Bw[i] = r;
    }
    g_prevFinalRh = Bw[rh]; for (int k = 0; k < 3; ++k) g_prevFinalRh.m[3][k] += O[k]; g_havePrevFinal = true; InterlockedIncrement(&g_pd.applied);
    {   // diagnostic: which player bone the weapon model is attached to - during a reload (or 3 s after a projectile
        // shot), the weapon's place relative to each bone (last frame's final pose) is tracked; the bones it stays
        // fixed to are logged when the window ends.
        static M4 prevW[512], rel0[512]; static float dev[512]; static bool on = false, have0 = false; static int pn = 0;
        static M4 prevAH, relAH0, ww0; static float devAH = 0, devAbs = 0, devAbsRot = 0; static int frames = 0, changed = 0; static M4 wwPrev;
        ULONGLONG t = GetTickCount64();
        bool want = ReloadActive() || t < g_diagUntil;
        M4 ww;
        if (want && !on) { on = true; have0 = false; for (int i = 0; i < 512; ++i) dev[i] = 0; devAH = devAbs = devAbsRot = 0; frames = changed = 0; }
        if (on && pn == n && g_curWeapon && WeaponWorld(g_curWeapon, ww)) {
            for (int k = 0; k < 3; ++k) ww.m[3][k] -= O[k];
            for (int i = 0; i < n && i < 512; ++i) {
                M4 ib; if (!Inv(prevW[i], ib)) continue;
                M4 rel = Mul(ww, ib);
                if (!have0) { rel0[i] = rel; continue; }
                float tr = 0; for (int k = 0; k < 3; ++k) tr += Dot3(rel.m[k], rel0[i].m[k]);
                float ang = acosf(fmaxf(-1.0f, fminf(1.0f, (tr - 1.0f) * 0.5f))) * 57.2958f;
                float dp[3] = { rel.m[3][0] - rel0[i].m[3][0], rel.m[3][1] - rel0[i].m[3][1], rel.m[3][2] - rel0[i].m[3][2] };
                float d = ang + sqrtf(Dot3(dp, dp)) * 100.0f;   // degrees + cm
                if (d > dev[i]) dev[i] = d;
            }
            {   // also: relative to the hand as the game animated it (before the re-pose), and in the world
                auto dv = [](const M4& a, const M4& b, float* rotOnly) { float tr = 0; for (int k = 0; k < 3; ++k) tr += Dot3(a.m[k], b.m[k]);
                    float ang = acosf(fmaxf(-1.0f, fminf(1.0f, (tr - 1.0f) * 0.5f))) * 57.2958f; float dp[3] = { a.m[3][0] - b.m[3][0], a.m[3][1] - b.m[3][1], a.m[3][2] - b.m[3][2] };
                    if (rotOnly) *rotOnly = ang; return ang + sqrtf(Dot3(dp, dp)) * 100.0f; };
                M4 iah; if (Inv(prevAH, iah)) { M4 r = Mul(ww, iah); if (!have0) relAH0 = r; else devAH = fmaxf(devAH, dv(r, relAH0, nullptr)); }
                if (!have0) ww0 = ww; else { float ro; float d = dv(ww, ww0, &ro); devAbs = fmaxf(devAbs, d); devAbsRot = fmaxf(devAbsRot, ro); }
                ++frames; if (memcmp(&ww, &wwPrev, sizeof ww) != 0) ++changed; wwPrev = ww;
            }
            have0 = true;
        }
        if (on && !want) {
            on = false;
            int best[6] = { -1, -1, -1, -1, -1, -1 };
            for (int k = 0; k < 5; ++k) {
                int bi = -1;
                for (int i = 0; i < n && i < 512; ++i) {
                    bool used = false; for (int q = 0; q < k; ++q) if (best[q] == i) used = true;
                    if (!used && (bi < 0 || dev[i] < dev[bi])) bi = i;
                }
                best[k] = bi;
            }
            LOG("arms: weapon attachment diag - weapon entity %p: vs animated hand %.1f, in the world %.1f (rotation %.0f deg), matrix changed in %d of %d frames", g_curWeapon, devAH, devAbs, devAbsRot, changed, frames);
            LOG("arms: weapon attachment diag - weapon moved (deg+cm) relative to: hand %d %.1f, forearm %d %.1f, bone105 %.1f, camera %d %.1f; steadiest bones: %d %.1f, %d %.1f, %d %.1f, %d %.1f, %d %.1f",
                rh, dev[rh], g_slot[13], g_slot[13] >= 0 ? dev[g_slot[13]] : -1.0f, n > 105 ? dev[105] : -1.0f, cam, dev[cam],
                best[0], best[0] >= 0 ? dev[best[0]] : 0, best[1], best[1] >= 0 ? dev[best[1]] : 0, best[2], best[2] >= 0 ? dev[best[2]] : 0, best[3], best[3] >= 0 ? dev[best[3]] : 0, best[4], best[4] >= 0 ? dev[best[4]] : 0);
        }
        for (int i = 0; i < n && i < 512; ++i) {
            if (g_armMask[i] || g_follow[i] >= 0) prevW[i] = Bw[i];
            else { M4 b; memcpy(b.m, bones[i].model, 64); b.m[0][3] = b.m[1][3] = b.m[2][3] = 0; b.m[3][3] = 1; prevW[i] = Mul(b, W); }
        }
        pn = n; prevAH = Banim[rh];
    }
    // v232 jitter A/B test (F4): each arm chain held rigid on its hand (shoulder end detached from the body). If the
    // forearms still twitch like this, the cause is after the skeleton (skinning / rendering); if they go steady, it is
    // the shoulder end of the arm (body / animation / timing relative to the view).
    static bool s_allRigid = false; s_allRigid = false;
    if (g_rigidTest) {
        static M4 rel[512]; static bool have = false; static int hn = 0; static long gen = -1;
        const bool all = g_rigidMode == 2; s_allRigid = all;
        int hands[2] = { g_slot[20], g_slot[12] }, roots[2] = { g_slot[19], g_slot[15] };
        auto sideOf = [&](int i) { if (g_follow[i] >= 0) i = g_follow[i];
            for (int q = i, g = 0; q >= 0 && q < n && g < 64; q = bones[q].parent, ++g) { if (q == roots[0]) return 0; if (q == roots[1]) return 1; } return -1; };
        auto worldOf = [&](int i) { if (g_armMask[i] || g_follow[i] >= 0) return Bw[i]; M4 b; memcpy(b.m, bones[i].model, 64); b.m[0][3] = b.m[1][3] = b.m[2][3] = 0; b.m[3][3] = 1; return Mul(b, W); };
        auto handFor = [&](int i) { int sd = sideOf(i); if (sd >= 0) return hands[sd]; return all ? hands[1] : -1; };   // mode 2: the rest of the body rides on the right hand
        if (!have || hn != n || gen != g_rigidGen) {
            for (int i = 0; i < n && i < 512; ++i) { if (i == cam) continue; if (!all && !g_armMask[i] && g_follow[i] < 0) continue; int h = handFor(i); if (h < 0) continue;
                M4 ih; if (Inv(Bw[h], ih)) rel[i] = Mul(worldOf(i), ih); }
            have = true; hn = n; gen = g_rigidGen; LOG("arms: rigid test on (%s held on the hands)", all ? "the whole skeleton" : "arm chains");
        }
        for (int i = 0; i < n && i < 512; ++i) { if (i == cam) continue; if (!all && !g_armMask[i] && g_follow[i] < 0) continue; int h = handFor(i); if (h < 0 || i == h) continue;
            Bw[i] = Mul(rel[i], Bw[h]); }
    }
    // Presentation only: a freely controlled body follows physical yaw, including
    // mission briefings and the carried map. LocomotionControls excludes other
    // item/script modes; ItemControls would incorrectly exclude map walking too.
    // Never rotate the native root/controller or Camera bone (that would turn the world).
    const bool trackedBody=f.headValid && f.headAuthority && xr::HeadCurrent(f.source)
        && controls::LocomotionControls() && controls::VehicleMode()==0 && !controls::PassiveRide() && !controls::PhoneOut();
    bool bodyFollow=int(g_c.bodyFollowHead) && trackedBody;
    // Native headset yaw replaces only the visual torso turn, not foot planting.
    // Bw normally contains arms only; initialise the native lower-body basis
    // before solving legs even when visual bodyFollow is disabled.
    const bool walkingAllowed=!s_allRigid && !fc2vr::prone::Active() && !fc2vr::prone::hideBody && WalkingAllowed();
    if(walkingAllowed) for(int i=0;i<n && i<512;++i) if(i!=cam && !g_armMask[i] && g_follow[i]<0) {
        M4 b;memcpy(b.m,bones[i].model,64);b.m[0][3]=b.m[1][3]=b.m[2][3]=0;b.m[3][3]=1;
        Bw[i]=Mul(b,W);
    }
    if (bodyFollow && !s_allRigid) {
        fc2vr::tracking::Vec3 forward{},right{};
        bodyFollow=fc2vr::tracking::HeadFacing(f.game.Direction(Read3(f.headF)),
            f.game.Direction(Read3(f.headU)),forward,right);
        if (bodyFollow) {
            const float a=fc2vr::tracking::BodyYawDelta(f.game.F,forward);
            const float up[3]={0,0,1};
            const M4 turn=Mul(Mul(Translate(-co[0],-co[1],-co[2]),RotMat(up,a)),Translate(co[0],co[1],co[2]));
            for (int i=0;i<n && i<512;++i) if (i!=cam && !g_armMask[i] && g_follow[i]<0) {
                M4 b; memcpy(b.m,bones[i].model,64); b.m[0][3]=b.m[1][3]=b.m[2][3]=0; b.m[3][3]=1;
                Bw[i]=Mul(Mul(b,W),turn);
            }
        }
    }
    bool reportLegs=false;
    // Use fresh native landmarks, never a previously corrected transform.
    // This is the same local presentation path used for visual body yaw.
    {
        const auto now=GetTickCount64(),request=g_uprightRequest.load();
        static const Bone* recovering=nullptr;
        static ULONGLONG lastRequest=0,report=0;
        static uintptr_t recoveredPawn=0;
        if(request!=lastRequest){lastRequest=request;recovering=nullptr;report=0;}
        if(controls::VehicleMode()!=0 || controls::LoadingControls())recovering=nullptr;
        const bool pending=request && now>=request && now-request<3000;
        static fc2vr::torso::StandingReference neutral;
        if(nativeView.valid)neutral.Bind(uintptr_t(bones),nativeView.pawnData);
        const bool land=trackedBody && nativeView.valid && controls::NormalControls() && !f.bonePubSeat
            && !swimming && !ClimbingActive() && !f.fittingHands && !controls::MountedWeapon()
            && !controls::CinematicControls() && !controls::MenuControls() && !controls::LoadingControls();
        const bool standing=land && nativeView.desiredStance==0 && nativeView.effectiveStance==0;
        const bool recover=land && (pending || (recovering==bones && recoveredPawn==nativeView.pawnData));
        const bool learning=standing && !neutral.ready && !recover && !f.map && !f.phone;

        const int lc=g_slot[19],rc=g_slot[15];
        if((boatTorso || recover || learning) && !s_allRigid && !fc2vr::prone::Active() && !fc2vr::prone::hideBody
           && n>13 && lc>=0 && lc<n && rc>=0 && rc<n && bones[1].hash==0xb021fd58u
           && bones[13].hash==0x8023796du && bones[lc].hash==0x43ec5b78u && bones[rc].hash==0x7a8bea23u) {
            auto point=[&](int i){const auto m=Mul(MountBone(bones[i]),W);return Read3(m.m[3]);};
            const auto heading=boatTorso?f.game.F:f.game.Direction(fc2vr::body_yaw::TorsoForward(f.bodyHeadingValid,f.TorsoYaw(),f.headF));
            const auto fit=fc2vr::torso::Fit(point(lc),point(rc),point(1),point(13),heading,boatTorso);
            using namespace fc2vr::torso;
            static SkinReference skin;
            Matrix frame{},anchor{},target{};
            fc2vr::tracking::Vec3 tracked{};
            const bool basis=!boatTorso && TorsoAnchor(f,tracked) &&
                StandingReference::BasisAt(f.game.Position(tracked),heading,anchor) &&
                StandingReference::BasisAt(point(13),heading,frame);
            auto bodyJoint=[&](int i){return i!=cam && !g_armMask[i] && g_follow[i]<0;};
            static constexpr uint32_t keys[]={0,0xb021fd58u,0x04b99707u,0xa5b4f2b2u,0x40600d01u,0x4f1b89b8u,
                0x33587094u,0x9c689159u,0x79bc6eeau,0x90cba05bu,0x530ec1cbu,0x8f39fa4eu,0x1630abf4u,0x8023796du};
            bool known=basis;
            for(int i=1;known && i<=13;++i)known=bones[i].hash==keys[i] && i!=cam && !g_armMask[i] && g_follow[i]<0;
            Chain chain{};
            if(known && (learning || (recover && standing))) {
                for(int i=1;i<=13;++i){auto m=Mul(MountBone(bones[i]),W);memcpy(chain[i].data(),m.m,64);}
                if(learning && neutral.Observe(now,chain,frame,fit)){
                    const bool calibrated=neutral.Calibrate(point(13),anchor);
                    Matrix inv;
                    for(auto& e:skin.entries)e.valid=false;
                    if(Inverse(frame,inv))for(int i=0;i<n;++i)if((i==0||i>13)&&bodyJoint(i)){
                        Matrix world;auto m=Mul(MountBone(bones[i]),W);memcpy(world.data(),m.m,64);
                        skin.Save(i,bones[i].hash,bones[i].parent,world,inv);
                    }
                    DLOG("standing reference saved rig=%p calibrated=%d offset=%.3f,%.3f,%.3f lean=%.3f",
                        bones,int(calibrated),neutral.offset.x,neutral.offset.y,neutral.offset.z,fit.back);
                }
            }
            const bool folded=recover && standing && known && fit.valid && neutral.Folded(chain);
            const bool correct=boatTorso ? fit.valid && fit.apply : recover && (NeedsRecovery(fit,standing) || folded);
            const bool anchored=correct && known && neutral.Target(anchor,target);
            const bool restore=anchored && neutral.Restore(target,chain);
            int branches=0;
            float chestYaw=0;bool calibratedChest=false;
            M4 chestCorrection{};
            if(boatTorso && fit.valid && neutral.ready && neutral.rig==uintptr_t(bones) && bones[12].hash==keys[12]){
                Matrix chest,aligned;
                const auto native=Mul(MountBone(bones[12]),W);
                memcpy(chest.data(),native.m,64);
                calibratedChest=Chest(neutral.relative[12],chest,fit.change,point(13),heading,aligned,chestYaw);
                if(calibratedChest)memcpy(chestCorrection.m,aligned.data(),64);
            }
            if(correct) {
                if(!boatTorso){recovering=bones;recoveredPawn=nativeView.pawnData;}
                M4 correction;memcpy(correction.m,fit.change.data(),64);
                // Fit pivots about the damaged neck. Translate even unmatched
                // branches to the same tracked origin as the restored chain.
                if(anchored)for(int k=0;k<3;++k)correction.m[3][k]+=target[12+k]-frame[12+k];
                for(int i=0;i<n;++i)if(bodyJoint(i)){
                    Matrix m;
                    if(restore && i>=1 && i<=13)memcpy(Bw[i].m,chain[i].data(),64);
                    else if(restore && skin.Read(i,bones[i].hash,bones[i].parent,target,m)){
                        memcpy(Bw[i].m,m.data(),64);++branches;
                    }else Bw[i]=Mul(Mul(MountBone(bones[i]),W),
                        calibratedChest && i>=10 ? chestCorrection : correction);
                }
                if(restore){
                    // The authored straight legs sweep backwards. When feet move
                    // under the hips, their vertical reach increases.
                    auto joint=[&](int i){return Read3(Bw[i].m[3]);};
                    auto length=[&](int i){auto v=fc2vr::tracking::Subtract(joint(i),joint(i+1));
                        return sqrtf(fc2vr::tracking::DotProduct(v,v));};
                    float heights[2]{};
                    for(int side=0;side<2;++side){
                        int i=2+side*4;
                        heights[side]=fc2vr::reset_height::Target(anchor[14]-joint(i).z,length(i),length(i+1),
                            joint(i+2).z-joint(i+3).z+.015f);
                    }
                    if(heights[0]>0 && heights[1]>0 && fabsf(heights[0]-heights[1])<.04f){
                        Lock();g_recoveryEye={uintptr_t(nativeView.pawnData),uintptr_t(skel),now,(heights[0]+heights[1])*.5f};Unlock();
                    }
                    reportLegs=now>=report;
                }
                bodyFollow=true;
            }
            if((pending || (recover && correct) || boatTorso) && now>=report){
                report=now+(boatTorso?2000:500);
                if(anchored)DLOG("tracked shift=%.3f,%.3f,%.3f hipBelow=%.3f anklesBelow=%.3f,%.3f branches=%d",
                    target[12]-frame[12],target[13]-frame[13],target[14]-frame[14],anchor[14]-Bw[1].m[3][2],
                    anchor[14]-Bw[4].m[3][2],anchor[14]-Bw[8].m[3][2],branches);
                if(!boatTorso)DLOG("reset stance=%u/%u reference=%d restored=%d corrected=%d folded=%d lean=%.3f postHeight=%.3f",
                    nativeView.desiredStance,nativeView.effectiveStance,int(neutral.ready),int(restore),int(correct),int(folded),fit.back,
                    correct?Bw[13].m[3][2]-Bw[1].m[3][2]:point(13).z-point(1).z);
                if(boatTorso)DLOG("boat spine=%d extraYaw=%.1f hinge=%d elbowRoll=%.1f",
                    int(calibratedChest&&correct),chestYaw*57.29578f,int(boatHinge),boatRoll*57.29578f);
                DLOG("torso boat=%d valid=%d corrected=%d yawDeg=%.1f leanBack=%.3f leanSide=%.3f",
                    int(boatTorso),int(fit.valid),int(correct),fit.yaw*57.29578f,fit.back,fit.side);
            }
        }
    }
    // Native headset yaw disables the extra visual torso turn. It still
    // needs the same clearance for both eyes at the collar. In that path
    // only the adjusted skin bones are read and published, even with the
    // leg planner disabled. Never depend on Bw left by a previous frame.
    const bool nativeHeading=trackedBody && f.bodyHeadingValid && f.bodyYaw.onFoot
        && !f.bonePubSeat && !controls::MountedWeapon() && !swimming;
    float collarDrop=0;
    if((bodyFollow || nativeHeading) && !s_allRigid && g_collar.head>=0 && g_collar.head<n && f.headF[1]<-.45f) {
        const int head=g_collar.head;
        const float headZ=bodyFollow ? Bw[head].m[3][2] : Mul(MountBone(bones[head]),W).m[3][2];
        const float eyes=(std::min)(f.game.Position(Read3(f.eyeL)).z,f.game.Position(Read3(f.eyeR)).z);
        collarDrop=fc2vr::shoulder::CollarDrop(f.headF[1],eyes-headZ,f.worldScale);
        if(collarDrop>0) for(int i=0;i<n;++i) if(g_collar.weight[i]>0) {
            if(!bodyFollow) Bw[i]=Mul(MountBone(bones[i]),W);
            Bw[i].m[3][2]-=g_collar.weight[i]*collarDrop;
        }
    }
    // Foot planner runs once per native pose, after visual body yaw and before
    // model-space publication. Both eyes consume exactly the same posed skeleton.
    bool walkingWritten[512]{};
    const bool walkingPosed=ApplyWalkingLegs(bones,n,Bw,W,O,f,walkingAllowed,walkingWritten);
    if(reportLegs){
        auto bend=[&](int i){
            using namespace fc2vr::tracking;
            auto u=Subtract(Read3(Bw[i+1].m[3]),Read3(Bw[i].m[3]));
            auto v=Subtract(Read3(Bw[i+2].m[3]),Read3(Bw[i+1].m[3]));
            float denom=sqrtf(DotProduct(u,u)*DotProduct(v,v));
            return denom>.001f?acosf(std::clamp(DotProduct(u,v)/denom,-1.f,1.f))*57.29578f:-1.f;
        };
        DLOG("legs planted=%d kneeDeg=%.1f/%.1f",int(walkingPosed),bend(2),bend(6));
    }
    // Use the native steering animation as the moving reference. Rotate
    // each occupied wrist around the rim by its latched contact offset.
    const auto wheelVehicle=controls::WheelDriver();
    fc2vr::wheel::Rim rim;
    float handCorrection=0;
    M4 wheelWrists[2];
    WheelGripFingers armedGrip;
    const bool haveRim=SteeringRim(wheelVehicle,skel,gfx,bones,n,W,camM,f,rim,handCorrection,wheelWrists,armedGrip);
    // The seated elbow is still solved from the corrected VR shoulder.
    // Only the wrist and fingers inherit the tiller animation.
    float offsets[2]{};
    const unsigned contacts=haveRim?controls::WheelContacts(wheelVehicle,offsets):0;
    const unsigned wheelHands=heldControls & (f.boatDriver || boatTorso || controls::BoatDriver()?2u:3u);
    unsigned posedWheel=0;
    for(int side=0;side<2;++side)
        if((contacts&(1u<<side)) && PlaceWheelArm(bones,n,cam,W,Bw,rim,side,offsets[side]+handCorrection,wheelWrists[side],f.leftHanded))posedWheel|=1u<<side;
    // Driving supplies a closed grip for each anatomical hand. Turning the opposite
    // wrist halfway around the rim also rolls the glove halfway around its forearm.
    // Sample the actual hand at the same contact angle for the player's skin.
    static thread_local std::unique_ptr<M4[]> wheelSkin;
    std::bitset<512> wheelSkinBones;
    if(f.leftHanded && posedWheel && haveRim) {
        if(!wheelSkin) wheelSkin=std::make_unique<M4[]>(512);
        for(int role=0;role<2;++role) if(posedWheel&(1u<<role)) {
            const int physical=1-role;
            const float angle=fc2vr::presentation::AnatomicalWheelAngle(offsets[role],rim.nativePhase[role],
                rim.nativePhase[physical],handCorrection);
            if(PlaceWheelArm(bones,n,cam,W,wheelSkin.get(),rim,physical,angle,wheelWrists[physical],false,&wheelSkinBones)
                    && role==0)
                armedGrip.Apply(wheelSkin.get(),n,g_slot[12],nullptr);
        }
    }
    bool nativeWheel[512]{};unsigned nativeWheelCount=0;
    if(wheelHands&~posedWheel) for(int i=0;i<n;++i) {
        nativeWheel[i]=fc2vr::presentation::NativeWheelBone(bones,n,i,cam,g_follow,g_slot[19],g_slot[15],wheelHands&~posedWheel);
        if(!nativeWheel[i]) continue;
        ++nativeWheelCount;
        Bw[i]=Mul(MountBone(bones[i]),W);
    }
    if(nativeWheel[rh] || (posedWheel&2u)) {
        g_prevFinalRh=Bw[rh];for(int k=0;k<3;++k) g_prevFinalRh.m[3][k]+=O[k];
    }
    {
        static volatile LONG previousWheel=0,reports=0;
        if(InterlockedExchange(&previousWheel,LONG(wheelHands))!=LONG(wheelHands)
            && InterlockedIncrement(&reports)<=40)
            LOG("wheel pose: held=%u positioned=%u native bones=%u offsets %.2f %.2f",
                wheelHands,posedWheel,nativeWheelCount,offsets[0],offsets[1]);
    }
    unsigned freeDigits=0,drivingDigits=0;
    if(!f.fittingHands && !f.map && !f.phone && !swimming && !controls::CinematicControls()
        && !controls::LoadingControls() && !controls::MenuControls() && !controls::WeaponTestMenuActive()) {
        if((controls::VehicleMode()==1 || controls::VehicleMode()==2) && !controls::BoatDriver()
            && !controls::PassiveRide() && !controls::MountedWeapon() && (!g_curWeapon || DriverSidearmAnimating(wheelVehicle))) {
            drivingDigits=(g_curWeapon ? 1u : 3u)&~wheelHands;
            if(!f.handAuthority || f.handSynth)drivingDigits&=~2u;
            if(!f.leftAuthority || f.leftSynth || !g_c.ik || !g_c.freeLeftHand)drivingDigits&=~1u;
            freeDigits|=drivingDigits;
        }
        if((controls::NormalControls() || interiorFree) && !controls::VehicleMode() && !controls::PassiveRide()
            && !controls::MountedWeapon() && !controls::TurretGripClaimed()
            && !ClimbingActive() && !ReloadActive() && !repairPinned && !mortarPinned) {
            const auto occupied=controls::WorldGripHands();
            if(f.handAuthority && !f.handSynth && emptyRight && (!f.weapon || interiorFree)
                && !(occupied&2u) && !controls::PhysicalThrowClaimed(1))freeDigits|=2u;
            if(g_c.ik && g_c.freeLeftHand && f.leftAuthority && !f.leftSynth
                && !f.twoHand && !grabbing && presentationSupport.mode==fc2vr::presentation::SupportMode::None
                && !(occupied&1u) && !controls::PhysicalThrowClaimed(0) && !ManualPistolLeftBusy()
                && !ManualAmmoHandBusy() && !controls::AmmoPouchAdjusting() && !PhysicalUnjamActive())freeDigits|=1u;
        }
    }
    if(boatLeft && !grabbing && !f.fittingHands && !controls::MountedWeapon())freeDigits|=1u;
    PresentFingerGestures(bones,n,skel,Bw,f,freeDigits,drivingDigits);
    PoseWristwatch(bones,n,skel,Bw,f,freeDigits);
    if(g_diagLog){
        static ULONGLONG due=0;
        static unsigned prior=~0u;
        auto ms=GetTickCount64();
        unsigned state=unsigned(controls::BoatDriver())+2*wristwatch::Enabled()+4*freeDigits+32*bool(g_curWeapon)+64*bool(bowRight);
        if(ms>=due || state!=prior){
            prior=state;due=ms+(controls::BoatDriver() || g_typeKey==0x70ad3c10?250:750);
            if(interiorFree)DLOG("interior free wrist=%d hidden=%d fingers=%u",int(haveSwimNeutral[1]),int(g_curWeapon!=nullptr),freeDigits);
            DLOG("pose t=%llu boat=%d watch=%d wheel=%u free=%u weapon=%p type=%08x bowPose=%d leftHanded=%d",ms,int(controls::BoatDriver()),int(wristwatch::Enabled()),unsigned(wheelHands),freeDigits,g_curWeapon,unsigned(g_typeKey),int(bool(bowRight)),int(f.leftHanded));
            auto boneTrace=[&](int slot){
                int i=g_slot[slot]; if(i<0 || i>=n)return;
                auto& m=Bw[i].m;
                DLOG("bone t=%llu slot=%d xyz=%.3f,%.3f,%.3f x=%.3f,%.3f,%.3f y=%.3f,%.3f,%.3f",ms,slot,m[3][0],m[3][1],m[3][2],m[0][0],m[0][1],m[0][2],m[1][0],m[1][1],m[1][2]);
            };
            boneTrace(12);
            if(controls::BoatDriver() || (freeDigits&1u)){boneTrace(18);boneTrace(17);boneTrace(20);}
            auto controller=[&](int side,const float* p,const float* x,const float* y){
                DLOG("controllerRef t=%llu side=%d grip=%.3f,%.3f,%.3f aimR=%.3f,%.3f,%.3f aimU=%.3f,%.3f,%.3f",ms,side,p[0],p[1],p[2],x[0],x[1],x[2],y[0],y[1],y[2]);
            };
            controller(1,f.gripO,f.aimR,f.aimU);if(controls::BoatDriver() || (freeDigits&1u))controller(0,f.lgripO,f.laimR,f.laimU);
        }
    }
    ApplyThrowableFingers(bones,n,Bw,f);
    ApplyShellFingers(bones,n,Bw,f);
    ApplyManualReloadFingers(bones,n,Bw,f);
    if((wheelHands&1u) && !f.leftHanded) armedGrip.Apply(Bw,n,g_slot[20],nativeWheel);
    if(bowSupported)ApplyAuthoredLeftFingers(bowLeft,bones,n,Bw);
    if(bowRight && MatchRightFingers(bowRight,bones,n,rh,rightFingers))ApplyRightFingers(bowRight,Bw,rh,rightFingers);
    else if(mortarPinned)ApplyRightFingers(mortarGrip,Bw,rh,rightFingers);
    else ApplyRepairFingers(Bw,rh,rightFingers);
    ApplyPaperMapGrip(skel,bones,n,Bw,f);
    if(lockedBar){
        for(int k=0;k<15;k++){
            M4 digit;memcpy(digit.m,barPose[k].data(),64);
            Bw[barIds[k]]=Mul(digit,Bw[g_slot[20]]);
        }
    }
    if(wantsTiller && g_slot[20]>=0 && g_slot[20]<n){
        static ULONGLONG due=0;
        if(GetTickCount64()>=due){
            due=GetTickCount64()+500;
            auto p=f.game.ReferencePosition(Read3(Bw[g_slot[20]].m[3]));
            DLOG("tiller locked=%d constrained=%d wrist=%.3f,%.3f,%.3f",int(lockedBar),int(f.tillerPinned),p.x,p.y,p.z);
        }
    }
    comfort_skin::Prepare(*(Bone**)(gfx+0x100),bones,n,Banim,Bw,W,Winv,f,O);
    // write back (model space)
    for (int i = 0; i < n && i < 512; ++i) {
        if(nativeWheel[i]) continue; // byte-exact native model, including opaque fourth-column values
        if (!g_armMask[i] && g_follow[i] < 0 && !((s_allRigid || bodyFollow || (collarDrop>0 && g_collar.weight[i]>0) || (walkingPosed && walkingWritten[i])) && i != cam)) continue;
        M4 r = Mul(Bw[i], Winv);
        float* dst = bones[i].model;
        float w3[4] = { dst[3], dst[7], dst[11], dst[15] };
        memcpy(dst, r.m, 64);
        dst[3] = w3[0]; dst[7] = w3[1]; dst[11] = w3[2]; dst[15] = w3[3];
    }
    if(g_chestBone>=0 && g_chestBone<n && bones[g_chestBone].hash==fc2vr::body_gear::ChestKey) {
        M4 model;memcpy(model.m,bones[g_chestBone].model,64);
        model.m[0][3]=model.m[1][3]=model.m[2][3]=0;model.m[3][3]=1;
        auto world=Mul(model,W);
        for(int i=0;i<3;++i) world.m[3][i]+=O[i];
        GearSample sample;
        memcpy(sample.chest.data(),world.m,64);
        if(fc2vr::presentation::detail::Rigid(sample.chest)) {
            sample.owner={(uintptr_t)skel,(uintptr_t)gfx};
            sample.source=f.source;sample.roomEpoch=f.roomEpoch;sample.driverSeat=controls::DriverSidearmSeat();
        }
        Lock();g_gearSample=sample;Unlock();
    }
    InterlockedIncrement(&g_applied);
    if(transfer==fc2vr::tracking::MountTransfer::None && !controls::CinematicControls()) {
        const bool mounted=controls::MountedWeapon();
        const auto carrier=(mounted || controls::VehicleMode())?MountedSupport():fc2vr::tracking::MountSupport{};
        RememberMountTransferPose(bones,n,gfx,W,O,carrier,mounted);
    }
    late::UpdateHandSkin(*(Bone**)(gfx+0x100),bones,n,f,Winv,wheelSkin.get(),wheelSkinBones);
    RememberPresentation(skel,gfx,bones,n,W,O,f,bodySequence,presentationSupport,presentationContact,repairPinned || mortarPinned,bendHints,nativeView);
    if (g_boneSink) { static float mods[512 * 16]; int m = n < 512 ? n : 512; for (int i = 0; i < m; ++i) memcpy(mods + i * 16, bones[i].model, 64); float w[16]; memcpy(w, W.m, 64); for (int k=0;k<3;++k) w[12+k] += O[k]; g_boneSink(w, mods, m); }
    {   // v231: keep what was written to every arm / helper bone (model space) for the render-time comparison
        Lock(); g_dgN = n < 512 ? n : 512; for (int i = 0; i < g_dgN; ++i) { g_dgWritten[i] = !nativeWheel[i] && (g_armMask[i] || g_follow[i] >= 0 || ((bodyFollow || (collarDrop>0 && g_collar.weight[i]>0) || (walkingPosed && walkingWritten[i])) && i!=cam)); if (g_dgWritten[i]) memcpy(g_dgModel[i], bones[i].model, 64); } g_dgSkel = skel; Unlock();
    }
    {   // v231 diagnostic: world matrix used, drawn right hand and its controller target (world)
        Lock(); for (int k = 0; k < 3; ++k) { g_dgW[k] = W.m[3][k] + O[k]; g_dgHand[k] = Bw[rh].m[3][k] + O[k]; g_dgTarget[k] = grip[k] + O[k]; } ++g_dgSeq; Unlock();
        // v231: the arm bones as written, relative to the Camera bone: per-frame change (position mm, rotation deg)
        M4 icw; if (Inv(camW, icw)) {
            static M4 prevRel[512]; static bool havePrev = false; static int prevN = 0;
            int ids[10] = { g_slot[13], g_slot[17], g_slot[14], g_slot[18], -1, -1, 105, 104, g_slot[12], g_slot[20] };
            for (int i = 0; i < n && i < 512; ++i) { if (bones[i].parent == g_slot[13] && i != g_slot[12] && ids[4] < 0) ids[4] = i; if (bones[i].parent == g_slot[17] && i != g_slot[20] && ids[5] < 0) ids[5] = i; }
            for (int j = 0; j < 10; ++j) { g_dgArmPos[j] = g_dgArmRot[j] = 0; int b = ids[j]; if (b < 0 || b >= n) continue;
                M4 r = Mul(Bw[b], icw);
                if (havePrev && prevN == n) { float d[3] = { r.m[3][0] - prevRel[b].m[3][0], r.m[3][1] - prevRel[b].m[3][1], r.m[3][2] - prevRel[b].m[3][2] }; g_dgArmPos[j] = sqrtf(Dot3(d, d)) * 1000.0f;
                    float qa[4], qb[4]; MatQuat(prevRel[b], qa); MatQuat(r, qb); float dq = fabsf(qa[0] * qb[0] + qa[1] * qb[1] + qa[2] * qb[2] + qa[3] * qb[3]); g_dgArmRot[j] = 2.0f * acosf(fminf(1.0f, dq)) * 57.2958f; }
                prevRel[b] = r; }
            havePrev = true; prevN = n;
        }
    }
    Lock(); g_frameUsage.haveApplied = true; g_frameUsage.appliedSequence = f.frameSequence;
    g_frameUsage.appliedBodySequence = bodySequence; g_frameUsage.anchorSequence = f.bonePubSequence;
    g_frameUsage.bodyCorrection = bodyCorrection;
    g_frameUsage.roomTotal=roomTotal;g_frameUsage.roomApplied=f.roomApplied;g_frameUsage.roomEpoch=roomEpoch;
    g_frameUsage.appliedForward=f.game.F;
    g_frameUsage.appliedHand = {Bw[rh].m[3][0]+O[0],Bw[rh].m[3][1]+O[1],Bw[rh].m[3][2]+O[2]};
    g_frameUsage.appliedTarget = {grip[0]+O[0],grip[1]+O[1],grip[2]+O[2]};
    { float local[3]={rightPalm.x,rightPalm.y,rightPalm.z},palm[3]; XformPt(Bw[rh],local,palm);
      g_frameUsage.appliedPalm={palm[0]+O[0],palm[1]+O[1],palm[2]+O[2]}; g_frameUsage.palmAnchorUsed=rightPalmUsed; }
    ++g_frameUsage.appliedCalls; g_frameUsage.appliedThread = GetCurrentThreadId(); Unlock();
}

// ---------------------------------------------------------------- hand interactions (game thread)
// Grip with a free hand (the left hand when it is not on the weapon; the right hand only without a weapon):
//  - a pickup (ammo, syrette, weapon, diamonds...) within reach is held in the hand; let go over a shoulder to put it
//    in the backpack (the game's own GiveTo + despawn), anywhere else to drop it;
//  - otherwise, if the game's current interaction target (door, vehicle, ...) is within reach, it is used.
struct Handle { uint32_t idLo, idHi, ref; uint8_t* ent; };
static void HandleRelease(Handle* h) {
    if (!h) return;
    if (--h->ref == 0) { typedef void (__fastcall *Rel_t)(Handle*); typedef void (__cdecl *Free_t)(void*);
        ((Rel_t)A(0x1029B7F0))(h); ((Free_t)A(0x10228AD0))(h); }
}
typedef void* (__fastcall *GetComp_t)(void* ent, void* edx, void* type);
static void* GetComp(uint8_t* ent, uintptr_t typeDesc) { return ent ? ((GetComp_t)A(0x104E2CC0))(ent, nullptr, (void*)A(typeDesc)) : nullptr; }
static void* PickupComponent(uint8_t* ent) {
    const auto registered=A(0x10FDE400);
    return registered && *(const uint32_t*)registered?GetComp(ent,0x10FDE410):nullptr;
}
static bool WeaponPickup(uint8_t* ent) {
    const auto registered=A(0x10FDE4E8);
    return registered && *(const uint32_t*)registered && GetComp(ent,0x10FDE4FC);
}
static bool EntPos(uint8_t* ent, float* out) {
    typedef void (__fastcall *Pos_t)(void* ent, void* edx, float* out);
    if (!ent) return false; ((Pos_t)A(0x104DE380))(ent, nullptr, out); return true;
}
// Move an entity: its world matrix is at +0x30 (translation +0x60); 0x104DF440 = SetWorldMatrix(const mat4* aligned,
// component not to notify), thiscall, ret 8. It tells the entity's components and the renderer the entity moved.
// entity matrix from a rotation (quaternion) and a position: 0x10060890 = MatrixFromQuatPos(this = out mat4, quat* (aligned),
// pos*), thiscall, ret 8 (what the character controller uses to place its entity)
static void EntSetPosRot(uint8_t* ent, const float* pos, const float* q, void* except) {
    typedef void (__fastcall *F)(void* ent, void* edx, float* m, void* except);
    typedef float* (__fastcall *Mk)(float* out, void* edx, const float* q, const float* p);
    if (!ent) return;
    alignas(16) float m[16]; alignas(16) float qa[4] = { q[0], q[1], q[2], q[3] }; alignas(16) float pa[4] = { pos[0], pos[1], pos[2], 0 };
    ((Mk)A(0x10060890))(m, nullptr, qa, pa);
    if (!std::isfinite(m[0]) || !std::isfinite(m[12])) return;
    ((F)A(0x104DF440))(ent, nullptr, m, except);
}
static void EntSetPos(uint8_t* ent, const float* pos, void* except) {
    typedef void (__fastcall *F)(void* ent, void* edx, float* m, void* except);
    if (!ent) return;
    alignas(16) float m[16]; memcpy(m, ent + 0x30, 64);
    m[12] = pos[0]; m[13] = pos[1]; m[14] = pos[2];
    ((F)A(0x104DF440))(ent, nullptr, m, except);
}
// Havok rigid body behind an entity (CRigidPhysComponent -> physics entity (+0xF0) -> body wrapper (+0x30) -> hkpRigidBody (+0x68)).
// Wrapper vtable: +0x50 SetLinearVelocity(const float*), +0x54 SetAngularVelocity(const float*) - both wake the body.
// hkpRigidBody: motion type (byte) +0xD8 (6 keyframed, 7 fixed, 9 character), position +0x110, object radius +0x180,
// inverse mass +0x19C, linear velocity +0x1A0, angular velocity +0x1B0.
struct Rigid { uint8_t* rb[8] = {}; int n = 0; int type = 0; float mass = 0, radius = 0; float bmin[3] = {}, bmax[3] = {}; bool box = false; uint32_t vt = 0; };
// CPhysComponent's bounds interface is shared by fixed and movable objects.
// Do not require a grabbable Havok body merely to measure proximity to a turret.
// This is the same native interface used by UseViewAngle below; no physics write.
static bool PhysicsBounds(uint8_t* ent,float* mn,float* mx) {
    if(!ent || !A(0x10FDE930) || !*(uint32_t*)A(0x10FDE930)) return false;
    auto comp=(uint8_t*)GetComp(ent,0x10FDE940);
    if(!comp || IsBadReadPtr(comp,4)) return false;
    auto vt=*(void***)comp;
    if(!vt || IsBadReadPtr(vt,0xC8) || !vt[0xC4/4]) return false;
    // The rigid component forwards this call to its Havok body. A newly
    // streamed pickup can already be selectable while that body is absent.
    if(reinterpret_cast<uintptr_t>(vt)==A(0x10E7B650)
        && (IsBadReadPtr(comp+0xf0,sizeof(void*)) || !*reinterpret_cast<void**>(comp+0xf0))) return false;
    using Box=void (__fastcall*)(void*,void*,float*,float*);
    ((Box)vt[0xC4/4])(comp,nullptr,mn,mx);
    float extent=0;
    for(int k=0;k<3;++k) {
        if(!std::isfinite(mn[k]) || !std::isfinite(mx[k]) || mx[k]<mn[k] || mx[k]-mn[k]>30.f) return false;
        extent+=mx[k]-mn[k];
    }
    return extent>.001f;
}
static uint8_t* RigidBodyOf(uint8_t* pe) {
    // a CPhysRigidEntity (vtable 0x10E64A38): body wrapper +0x30 (vtable 0x10E66EE0) -> hkpRigidBody +0x68;
    // a compound part (vtable 0x10E67958): part object +0x20 (vtable 0x10E67B08) -> hkpRigidBody +0x3C
    if (!pe || IsBadReadPtr(pe, 0x38)) return nullptr;
    uint8_t* rb = nullptr;
    uintptr_t vt = *(uintptr_t*)pe;
    if (vt == A(0x10E67958)) {
        uint8_t* o = *(uint8_t**)(pe + 0x20);
        if (o && !IsBadReadPtr(o, 0x40) && *(uintptr_t*)o == A(0x10E67B08)) rb = *(uint8_t**)(o + 0x3C);
    } else {
        uint8_t* w = *(uint8_t**)(pe + 0x30);
        if (w && !IsBadReadPtr(w, 0x6C) && *(uintptr_t*)w == A(0x10E66EE0)) rb = *(uint8_t**)(w + 0x68);
    }
    return rb && !IsBadReadPtr(rb,0x1C0)?rb:nullptr;
}
static bool BodyOf(uint8_t* pe, Rigid& r) {
    if(r.n>=8) return false;
    auto* rb=RigidBodyOf(pe);
    if(!rb) {
        static unsigned logged=0;
        if(pe && logged<8 && !IsBadReadPtr(pe,sizeof(void*))) {
            ++logged;
            LOG("phys: part %p vtbl %08x: no rigid body",(void*)pe,
                unsigned(*reinterpret_cast<uintptr_t*>(pe)-g_base+0x10000000));
        }
        return false;
    }
    float mi = *(float*)(rb + 0x19C);
    r.rb[r.n] = rb; ++r.n;
    int t = rb[0xD8];
    if (r.n == 1 || (t >= 1 && t <= 5) || t == 8) r.type = t;
    r.mass += mi > 1e-6f ? 1.0f / mi : 1e9f;
    float rad = *(float*)(rb + 0x180); if (rad > r.radius) r.radius = rad;
    return true;
}
// CRigidPhysComponent (vtable 0x10E7B650): one body via +0xF0; CCompoundPhysComponent (0x10E7BFD8): bodies listed at
// +0x40 (count +0x44). Component vtable +0xC4: world bounding box (min*, max*).
static bool GetRigid(uint8_t* ent, Rigid& r) {
    r = Rigid{};
    if (!ent) return false;
    if (*(uint32_t*)A(0x10FDE930) == 0) return false;   // type not registered yet
    uint8_t* comp = (uint8_t*)GetComp(ent, 0x10FDE940);
    if (!comp) return false;
    uintptr_t vt = *(uintptr_t*)comp; r.vt = (uint32_t)(vt - g_base + 0x10000000);
    if (vt == A(0x10E7B650)) BodyOf(*(uint8_t**)(comp + 0xF0), r);
    else if (vt == A(0x10E7BFD8)) {
        uint8_t** arr = *(uint8_t***)(comp + 0x40); uint32_t cnt = *(uint32_t*)(comp + 0x44);
        if (arr && cnt < 64 && !IsBadReadPtr(arr, cnt * 4)) for (uint32_t i = 0; i < cnt; ++i) BodyOf(arr[i], r);
    } else return false;   // static, character, vehicle, ragdoll...
    if (!r.n) { static int logged = 0; if (logged < 6) { ++logged; LOG("phys: comp %p vtbl %08x: no bodies found (+0x40 %p, +0x44 %u)", (void*)comp, r.vt, *(void**)(comp + 0x40), *(uint32_t*)(comp + 0x44)); } return false; }
    typedef void (__fastcall *Box_t)(void* comp, void* edx, float* mn, float* mx);
    float mn[3] = { 0, 0, 0 }, mx[3] = { 0, 0, 0 };
    ((Box_t)(*(void***)comp)[0xC4 / 4])(comp, nullptr, mn, mx);
    if (std::isfinite(mn[0]) && std::isfinite(mx[0]) && mx[0] >= mn[0] && mx[1] >= mn[1] && mx[2] >= mn[2] && mx[0] - mn[0] < 100.0f) {
        memcpy(r.bmin, mn, 12); memcpy(r.bmax, mx, 12); r.box = true;
        float e[3] = { mx[0] - mn[0], mx[1] - mn[1], mx[2] - mn[2] };
        r.radius = 0.5f * sqrtf(Dot3(e, e));
    }
    return true;
}
static float BoxDist(const Rigid& r, const float* p) {   // hand to the object's bounding box, shrunk (boxes are loose fits)
    if (!r.box) return 1e9f;
    float d[3];
    for (int k = 0; k < 3; ++k) {
        float c = 0.5f * (r.bmin[k] + r.bmax[k]), h = 0.5f * (r.bmax[k] - r.bmin[k]) * (1.0f - g_c.grabBoxShrink);
        float lo = c - h, hi = c + h;
        d[k] = p[k] < lo ? lo - p[k] : p[k] > hi ? p[k] - hi : 0.0f;
    }
    return sqrtf(Dot3(d, d));
}
static bool RigidDynamic(const Rigid& r) { return r.n && ((r.type >= 1 && r.type <= 5) || r.type == 8); }
// velocities straight on the Havok bodies, as the game does it (0x104A2370): wake (0x10B56190), then the motion's
// setLinearVelocity (vtable +0x40) / setAngularVelocity (+0x44); never on fixed bodies
static void RbSetVel(uint8_t* rb, const float* v, bool angular) {
    if (!rb || rb[0xD8] == 7) return;
    typedef void (__fastcall *Wake_t)(void* rb, void* edx);
    typedef void (__fastcall *SetV_t)(void* motion, void* edx, const float* v);
    ((Wake_t)A(0x10B56190))(rb, nullptr);
    alignas(16) float a[4] = { v[0], v[1], v[2], 0 };
    void** mvt = *(void***)(rb + 0xD0);
    ((SetV_t)mvt[(angular ? 0x44 : 0x40) / 4])(rb + 0xD0, nullptr, a);
}
static void RigidSetVel(const Rigid& r, const float* v, const float* w) {
    for (int i = 0; i < r.n; ++i) { RbSetVel(r.rb[i], v, false); if (w) RbSetVel(r.rb[i], w, true); }
}
// ground (or anything solid) along a ray: the physics world's ray query (world+0x90 -> 0x1049BFC0 via 0x1048DD30,
// filter 0x5BF as the game's own world ray at 0x10831C30). Results: 0x30-byte hits {pos, normal, ..., +0x1C distance}.
static Handle* HitEntity(uint32_t key);
using IgnoreRayEntity=bool (*)(uint8_t* entity,void* context);
static bool GroundRayEx(const float* from, const float* dir, float len, float* hit, float* normal, uint32_t* key,
        uint32_t mask = 0x5BF, uint8_t* ignoreEntity = nullptr, IgnoreRayEntity skip=nullptr, void* context=nullptr, int rayFlags=5) {
    void* world = *(void**)A(0x11613D60);
    if (!world) return false;
    struct Vec { uint8_t* data; uint32_t size, cap; } v{ nullptr, 0, 0 };
    uint32_t filter[4] = { 0, 0, 0, 0 };
    typedef void* (__fastcall *FilterCtor_t)(void* f, void* edx, uint32_t mask, uint32_t z);
    typedef void (__fastcall *FilterDtor_t)(void* f);
    typedef void (__fastcall *Ray_t)(void* world, void* edx, const float* from, const float* delta, Vec* out, void* filter, void* ignore, int flags);
    typedef void (__fastcall *Free_t)(Vec* v);
    float delta[3] = { dir[0] * len, dir[1] * len, dir[2] * len };
    void* fp = ((FilterCtor_t)A(0x1048EC40))(filter, nullptr, mask, 0);
    ((Ray_t)A(0x1048DD30))(world, nullptr, from, delta, &v, fp ? fp : filter, nullptr, rayFlags);
    ((FilterDtor_t)A(0x1021B110))(filter);
    bool ok = false; float best = 1e30f;
    for (uint32_t i = 0; i < v.size && i < 64 && v.data; ++i) {
        const float* h = (const float*)(v.data + i * 0x30);   // {pos, normal, ..., +0x18 body key, +0x1C distance}
        if(ignoreEntity || skip) {
            Handle* handle=HitEntity(*(const uint32_t*)((const uint8_t*)h+0x18));
            auto entity=handle?handle->ent:nullptr;
            const bool ignored=entity && (entity==ignoreEntity || (skip && skip(entity,context)));
            HandleRelease(handle);
            if(ignored) continue; // retain ground hits at the same height as the player's capsule
        }
        float d = Dist(h, from);
        if (std::isfinite(d) && d < best) { best = d; memcpy(hit, h, 12); if (normal) memcpy(normal, h + 3, 12); if (key) *key = *(const uint32_t*)((const uint8_t*)h + 0x18); ok = true; }
    }
    ((Free_t)A(0x10050F30))(&v);
    return ok;
}
static bool GroundRay(const float* from, const float* dir, float len, float* hit) { return GroundRayEx(from, dir, len, hit, nullptr, nullptr); }
// Where the weapon's sight line (or the scope's, while scoped) meets the world: the bullet ray's own filter (0x5BB,
// as the game's bullets in 0x10113230), from 0.5 m out (clear of the player's own body). No hit: 300 m out.
static float g_aimDist = 0; static DWORD g_aimTick = 0;   // distance along the sight ray to what it points at (game thread)
static bool AimPoint(float o[3], float d[3], float p[3], float* dist) {
    fc2vr::presentation::ScopeRay optical{};
    if (!ReadAim(o,d,nullptr,&optical)) return false;
    if(fc2vr::tracking::DotProduct(optical.direction,optical.direction)>.99f) Put3(o,optical.origin);
    const float start = 0.5f, len = 300.0f;
    float from[3] = { o[0] + d[0] * start, o[1] + d[1] * start, o[2] + d[2] * start }, hit[3];
    float t = len;
    if (GroundRayEx(from, d, len, hit, nullptr, nullptr, 0x5BB)) t = start + Dist(from, hit);
    for (int k = 0; k < 3; ++k) p[k] = o[k] + d[k] * t;
    if (dist) *dist = t;
    return true;
}
// the entity behind a ray hit's body key (world 0x1048E790 -> object, +8 -> handle, as the game does); owned handle
static uint8_t* HitPhysicsObject(uint32_t key) {
    void* world = *(void**)A(0x11613D60);
    if (!world) return nullptr;
    typedef uint8_t* (__fastcall *Find_t)(void* world, void* edx, uint32_t key);
    return ((Find_t)A(0x1048E790))(world, nullptr, key);
}
static Handle* PhysicsObjectHandle(uint8_t* o) {
    typedef void (__fastcall *ToHandle_t)(void* obj, void* edx, Handle** out);
    if (!o) return nullptr;
    Handle* h = nullptr; ((ToHandle_t)A(0x1048ED40))(o + 8, nullptr, &h);
    return h;
}
static Handle* HitEntity(uint32_t key) { return PhysicsObjectHandle(HitPhysicsObject(key)); }
// hand motion history (world), for throws
struct HandHist { float p[16][3]; double t[16]; int n = 0, i = 0; };
static HandHist g_hist[2];
static void HistPush(HandHist& h, const float* p, double t) { memcpy(h.p[h.i], p, 12); h.t[h.i] = t; h.i = (h.i + 1) & 15; if (h.n < 16) ++h.n; }
static bool HistVel(const HandHist& h, double window, float* v) {
    if (h.n < 2) return false;
    int last = (h.i + 15) & 15; int old = last;
    for (int k = 1; k < h.n; ++k) { int j = (last - k + 16) & 15; old = j; if (h.t[last] - h.t[j] >= window) break; }
    double dt = h.t[last] - h.t[old]; if (dt < 0.004) return false;
    for (int k = 0; k < 3; ++k) v[k] = (float)((h.p[last][k] - h.p[old][k]) / dt);
    return true;
}
// objects without a moving physics body (pickups lying in the world) fall and fly with a simple simulation of our own
struct Fall { Handle* h = nullptr; float p[3], v[3], z0 = 0; M4 m; double t0 = 0; bool active = false; };
static Fall g_fall[8];
static double NowSec() { static LARGE_INTEGER f{}; if (!f.QuadPart) QueryPerformanceFrequency(&f); LARGE_INTEGER c; QueryPerformanceCounter(&c); return (double)c.QuadPart / (double)f.QuadPart; }
static void SetEntTM(uint8_t* ent, const M4& m) {
    typedef void (__fastcall *SetTM_t)(void* ent, void* edx, const float* m, void* skip);
    ((SetTM_t)A(0x104DF440))(ent, nullptr, &m.m[0][0], nullptr);
}
static void StartFall(Handle* h, const float* v) {
    uint8_t* ent = h ? h->ent : nullptr; if (!ent) { HandleRelease(h); return; }
    Fall* f = nullptr; for (auto& x : g_fall) if (!x.active) { f = &x; break; }
    if (!f) { HandleRelease(g_fall[0].h); g_fall[0] = Fall{}; f = &g_fall[0]; }
    f->h = h; memcpy(f->m.m, ent + 0x30, 64); f->m.m[0][3] = f->m.m[1][3] = f->m.m[2][3] = 0; f->m.m[3][3] = 1;
    for (int k = 0; k < 3; ++k) { f->p[k] = f->m.m[3][k]; f->v[k] = v[k]; }
    f->z0 = f->p[2]; f->t0 = NowSec(); f->active = true;
}
static void UpdateFalls(float dt) {
    for (auto& f : g_fall) {
        if (!f.active) continue;
        uint8_t* ent = f.h ? f.h->ent : nullptr;
        if (!ent || NowSec() - f.t0 > 12.0) { HandleRelease(f.h); f = Fall{}; continue; }
        f.v[2] -= 9.81f * dt;
        float np[3] = { f.p[0] + f.v[0] * dt, f.p[1] + f.v[1] * dt, f.p[2] + f.v[2] * dt };
        float d[3] = { np[0] - f.p[0], np[1] - f.p[1], np[2] - f.p[2] }, len = sqrtf(Dot3(d, d));
        bool landed = false; float hit[3];
        if (len > 1e-5f) {
            float dir[3] = { d[0] / len, d[1] / len, d[2] / len };
            if (GroundRay(f.p, dir, len + 0.05f, hit) && Dist(hit, f.p) <= len + 0.01f) { memcpy(np, hit, 12); landed = true; }
        }
        if (!landed && np[2] < f.z0 - 60.0f) landed = true;   // never found anything below: stop
        memcpy(f.p, np, 12);
        M4 m = f.m;
        if (landed) {   // come to rest upright, keeping the heading
            float fw[3] = { f.m.m[1][0], f.m.m[1][1], 0 }; if (Dot3(fw, fw) < 1e-4f) { fw[0] = f.m.m[0][1]; fw[1] = -f.m.m[0][0]; }
            Normalize(fw); float up[3] = { 0, 0, 1 }, rt[3] = { fw[1], -fw[0], 0 };
            m = FromRows(rt, fw, up, np);
        } else for (int k = 0; k < 3; ++k) m.m[3][k] = np[k];
        SetEntTM(ent, m);
        if (landed) { HandleRelease(f.h); f = Fall{}; }
    }
}
struct Held {
    Handle* h=nullptr;
    void* pickup=nullptr;
    M4 rel;
    bool active=false;
    Rigid rg;
    bool dyn=false,weaponPickup=false;
    double stuck=0;
    fc2vr::interaction::PickupGesture gesture{};
};
static Held g_held[2];
static bool HandHoldsEntity(uint8_t* ent) {
    for(const auto& held:g_held) if(held.active && held.h && held.h->ent==ent) return true;
    return false;
}
// The pickup virtuals consume their own copy of the player's handle. The
// item stays in the world if its native inventory rules decline the transfer.
static bool TakeHeldPickup(const Held& held,Handle* player) {
    auto* ent=held.h?held.h->ent:nullptr;
    if(!ent || !player || !player->ent || (*(uint32_t*)(ent+0x70)&0x10)
        || !held.pickup || PickupComponent(ent)!=held.pickup) return false;
    auto vt=*(void***)held.pickup;
    using CanTake=bool (__fastcall*)(void*,void*,Handle*);
    using Give=bool (__fastcall*)(void*,void*,Handle*,int);
    using Despawn=void (__fastcall*)(void*,void*);
    if(held.weaponPickup) {
        ++player->ref;
        if(!((CanTake)vt[0x8c/4])(held.pickup,nullptr,player)) return false;
    }
    ++player->ref;
    if(!((Give)vt[0x90/4])(held.pickup,nullptr,player,0)) return false;
    if(held.h->ent==ent && PickupComponent(ent)==held.pickup && *((uint8_t*)held.pickup+0x17))
        ((Despawn)vt[0x80/4])(held.pickup,nullptr);
    return true;
}
static bool g_gripPrev[2] = { false, false };
static volatile bool g_useRequest = false;
static void (*g_useCallback)() = nullptr;

// entities within r of p (synchronous sphere overlap), returned as owned handles
static int OverlapHandles(const float* p, float r, Handle** out, int maxOut, uint32_t mask) {
    uint32_t buf[1026];
    struct Vec { void* data; uint32_t size, cap; } v{ buf, 0, 0x10001 };
    uint32_t filter[4] = { 0, 0, 0, 0 };
    typedef void (__fastcall *FilterCtor_t)(void* f, void* edx, uint32_t mask, uint32_t z);
    typedef void (__fastcall *FilterDtor_t)(void* f);
    typedef void (__fastcall *Overlap_t)(void* world, void* edx, const float* c, float r, Vec* out, void* filter, uint32_t z);
    typedef void (__fastcall *ToHandle_t)(void* obj, void* edx, Handle** out);
    void* world = *(void**)A(0x11613D60);
    if (!world) return 0;
    ((FilterCtor_t)A(0x1048EC40))(filter, nullptr, mask, 0);
    ((Overlap_t)A(0x1048DCB0))(world, nullptr, p, r, &v, filter, 0);
    ((FilterDtor_t)A(0x1021B110))(filter);
    int n = 0;
    for (uint32_t i = 0; i < v.size && i < 1024 && n < maxOut; ++i) {
        uint8_t* obj = ((uint8_t**)v.data)[i];
        if (!obj) continue;
        Handle* h = nullptr; ((ToHandle_t)A(0x1048ED40))(obj + 8, nullptr, &h);
        if (h) out[n++] = h;
    }
    return n;
}


// ---------------------------------------------------------------- grabbing NPCs (ragdolls)
// Every pawn's CCharacterPhysComponent (GetCharPhys 0x1007F3E0, thiscall entity) owns a ragdoll from spawn
// (+0x164 CPhysRagdollEntity -> +0x2C impl -> +0x48 hkaRagdollInstance: +0x8 hkpRigidBody**, +0xC count). Its Driver
// (+0x178, set every frame by the animation component through 0x10547600 thiscall(comp, int)) decides whether the
// ragdoll is in the world: 0 = character proxy only (alive), 1 = limp ragdoll (dead), 2 = limp ragdoll with the proxy
// following its root. A living NPC grabbed by a hand is held at Driver 2 (a knock-down) while held and NpcRagdollTime
// after; the grabbed body part is pulled to the hand with its velocity, the rest follows through the joints.
struct NpcHold { bool on = false; Handle* h = nullptr; uint8_t* comp = nullptr; int body = -1; float off[3] = {}; bool living = false; double strain = 0; };
static NpcHold g_npc[2];
struct NpcForce { uint8_t* comp = nullptr; double until = 0; bool held = false; uint8_t* ent = nullptr; int drv = 1; };
static NpcForce g_npcForce[4];
typedef void (__fastcall *SetDriver_t)(void* comp, void* edx, int d);
static SetDriver_t o_SetDriver = nullptr;
static void __fastcall Hook_SetDriver(void* comp, void* edx, int d) {
    if (d != 1) {
        double t = NowSec();
        for (auto& f : g_npcForce) if (f.comp == comp && (f.held || t < f.until)) {
            // grabbed: Driver 3 = the ragdoll follows the animation (hkaRagdollRigidBodyController) with the character
            // proxy on - the NPC keeps standing while the held limb is pulled by the hand; Driver 1 = knocked down,
            // limp with the proxy off (as a corpse). Coming from the animation (Driver 0), the current animated pose is
            // copied into the ragdoll first (0x10547410 thiscall comp), else the bodies start from a stale pose.
            int cur = *(int*)((uint8_t*)comp + 0x178);
            if (cur == 0) {
                typedef void (__fastcall *Sync_t)(void* comp, void* edx);
                ((Sync_t)A(0x10547410))(comp, nullptr);
            }
            if (cur != f.drv) { static int lg = 0; if (lg < 20) { ++lg; LOG("npc: ragdoll driver %d -> %d (%s)", cur, f.drv, f.drv == 1 ? "knocked down" : "held, standing"); } }
            d = f.drv;
            // the mesh blends the animation with the ragdoll by the graph's PhysWeight (anim+0x1D18, anim =
            // [CAnimationComponent+0x14]); a living NPC has 0 - it stayed upright in its animation while its ragdoll
            // moved. RagdollController (+0x1D20): 1 limp, 2 physics controlled; weight 1 = show the ragdoll.
            if (f.ent && *(uint32_t*)A(0x10FDF180)) {
                uint8_t* ac = (uint8_t*)GetComp(f.ent, 0x10FDF190);
                uint8_t* an = ac && !IsBadReadPtr(ac + 0x14, 4) ? *(uint8_t**)(ac + 0x14) : nullptr;
                if (an && !IsBadWritePtr(an + 0x1D18, 12)) { *(float*)(an + 0x1D18) = f.drv == 1 ? 1.0f : g_c.npcActiveWeight; *(int*)(an + 0x1D20) = f.drv == 1 ? 1 : 2; }
            }
            break;
        }
    }
    o_SetDriver(comp, edx, d);
}
static NpcForce* NpcForceGet(uint8_t* comp) {
    double t = NowSec();
    for (auto& f : g_npcForce) if (f.comp == comp && (f.held || t < f.until)) return &f;
    return nullptr;
}
static void NpcForceSet(uint8_t* comp, bool held, double until, uint8_t* ent = nullptr, int drv = 0) {
    for (auto& f : g_npcForce) if (f.comp == comp) { f.held = held; f.until = until; if (ent) f.ent = ent; if (drv) f.drv = drv; return; }
    for (auto& f : g_npcForce) if (!f.comp || (!f.held && NowSec() > f.until)) { f.comp = comp; f.held = held; f.until = until; f.ent = ent; f.drv = drv ? drv : 1; return; }
}
static bool RagBodies(uint8_t* comp, uint8_t*** bodies, int* n) {
    if (!comp || IsBadReadPtr(comp + 0x164, 0x18)) return false;
    uint8_t* rag = *(uint8_t**)(comp + 0x164); if (!rag || IsBadReadPtr(rag, 0x30)) return false;
    uint8_t* impl = *(uint8_t**)(rag + 0x2C); if (!impl || IsBadReadPtr(impl, 0x50)) return false;
    uint8_t* inst = *(uint8_t**)(impl + 0x48); if (!inst || IsBadReadPtr(inst, 0x10)) return false;
    uint8_t** b = *(uint8_t***)(inst + 8); int c = *(int*)(inst + 0xC);
    if (!b || c <= 0 || c > 64 || IsBadReadPtr(b, c * 4)) return false;
    *bodies = b; *n = c; return true;
}
static int NpcDriver(uint8_t* comp) { return comp && !IsBadReadPtr(comp + 0x178, 4) ? *(int*)(comp + 0x178) : -1; }

// The keyframe controller of Driver 3 (hkaRagdollRigidBodyController at ragdoll impl+0x5C) re-sets each body's
// velocity toward the animation pose every physics step, so the hand's pull on a standing NPC was lost. Its gain
// palette (hkArray of hkaKeyFrameHierarchyUtility::ControlData, 12 floats each: hierarchyGain, velocityDamping,
// accelerationGain, velocityGain, positionGain, ...) is found by shape and softened while the NPC is held.
struct GainSave { float* cd = nullptr; int n = 0; float orig[8][12]; };
static GainSave g_gainSave[2];
static float* FindGainPalette(uint8_t* comp, int* count) {
    uint8_t* rag = comp && !IsBadReadPtr(comp + 0x164, 4) ? *(uint8_t**)(comp + 0x164) : nullptr;
    uint8_t* impl = rag && !IsBadReadPtr(rag + 0x2C, 4) ? *(uint8_t**)(rag + 0x2C) : nullptr;
    uint8_t* ctl = impl && !IsBadReadPtr(impl + 0x5C, 4) ? *(uint8_t**)(impl + 0x5C) : nullptr;
    if (!ctl || IsBadReadPtr(ctl, 0x40)) return nullptr;
    static int dumped = 0;
    if (dumped < 2) { ++dumped; uint32_t* w = (uint32_t*)ctl; LOG("npc: keyframe controller %p: %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x", (void*)ctl, w[0], w[1], w[2], w[3], w[4], w[5], w[6], w[7], w[8], w[9], w[10], w[11]); }
    for (int o = 0; o + 12 <= 0x40; o += 4) {
        float* p = *(float**)(ctl + o); int n = *(int*)(ctl + o + 4);
        if (!p || n < 1 || n > 8 || IsBadReadPtr(p, n * 48)) continue;
        bool ok = true;
        for (int i = 0; i < 12 && ok; ++i) { float v = p[i]; if (!std::isfinite(v) || v < 0.0f || v > 50.0f) ok = false; }
        if (ok && p[2] > 0.0f && p[2] <= 2.0f && p[0] <= 2.0f && p[3] <= 2.0f && p[4] <= 2.0f) {
            static int lg = 0; if (lg < 3) { ++lg; LOG("npc: controller gains at +0x%x (%d): hierarchy %.2f damping %.2f accel %.2f velocity %.2f position %.2f maxLin %.2f maxAng %.2f snap %.2f", o, n, p[0], p[1], p[2], p[3], p[4], p[5], p[6], p[7]); }
            *count = n; return p;
        }
    }
    return nullptr;
}
static void SoftenGains(int hnd, uint8_t* comp, bool on) {
    GainSave& G = g_gainSave[hnd];
    if (on) {
        if (G.cd) return;
        int n = 0; float* p = FindGainPalette(comp, &n);
        if (!p) return;
        G.cd = p; G.n = n; memcpy(G.orig, p, n * 48);
        for (int i = 0; i < n; ++i) { p[i * 12 + 0] *= g_c.npcStiffness; p[i * 12 + 3] *= g_c.npcStiffness; p[i * 12 + 4] *= g_c.npcStiffness; }
    } else if (G.cd) {
        if (!IsBadWritePtr(G.cd, G.n * 48)) memcpy(G.cd, G.orig, G.n * 48);
        G = GainSave{};
    }
}

// The ragdoll impl's frame update (0x104B4D60, thiscall impl, float dt; runs the keyframe controller once per frame
// before the physics sub-steps) re-sets every body's velocity toward the animation pose. Right after it, the held body
// gets the hand's pull back, so the hand wins on that one part while the rest keeps the full animated pose.
// The NPC's walking body follows a pull through its movement input (0x10493920 thiscall(proxy entity, MoveInput*),
// desired velocity at +0), which the AI keeps steering on top of.
struct NpcDrive { uint8_t* impl = nullptr; uint8_t* rb = nullptr; float v[3] = {}; uint8_t* proxy = nullptr; float lead[3] = {}; DWORD tick = 0;
    fc2vr::authority::Stamp source{}; int hand = -1; };
static NpcDrive g_npcDrive[2];
typedef void (__fastcall *RagUpd_t)(void* impl, void* edx, float dt);
static RagUpd_t o_RagUpd = nullptr;
static void __fastcall Hook_RagUpd(void* impl, void* edx, float dt) {
    o_RagUpd(impl, edx, dt);
    if(freecam::BlocksGameplay()) return;
    NpcDrive snapshot[2]; Lock(); memcpy(snapshot,g_npcDrive,sizeof snapshot); Unlock();
    for (auto& d : snapshot) if (d.impl == impl && d.rb && GetTickCount()-d.tick < 200 && d.hand >= 0 && xr::InputCurrent(d.source,d.hand)) RbSetVel(d.rb,d.v,false);
}
typedef void (__fastcall *ProxyMove_t)(void* proxy, void* edx, float* in);
static ProxyMove_t o_ProxyMove = nullptr;
static void __fastcall Hook_ProxyMove(void* proxy, void* edx, float* in) {
    if(freecam::BlocksGameplay()) {o_ProxyMove(proxy,edx,in);return;}
    NpcDrive snapshot[2]; Lock(); memcpy(snapshot,g_npcDrive,sizeof snapshot); Unlock();
    if (in) for (auto& d : snapshot) if (d.proxy == proxy && GetTickCount()-d.tick < 200 && d.hand >= 0 && xr::InputCurrent(d.source,d.hand) && !IsBadWritePtr(in,12)) {
        in[0] += d.lead[0]; in[1] += d.lead[1];
        static int lg = 0; if (lg < 3 && (d.lead[0] != 0 || d.lead[1] != 0)) { ++lg; LOG("npc: led by the hand (%.2f %.2f m/s)", d.lead[0], d.lead[1]); }
    }
    o_ProxyMove(proxy, edx, in);
}
// a pawn (not the player) within reach of the hand: returns its handle (owned) and its character physics component
static Handle* FindNpc(const float* hp, uint8_t* playerEnt, uint8_t** compOut, float* distOut) {
    Handle* hs[64]; int n = OverlapHandles(hp, g_c.npcReach + 0.4f, hs, 64, 0xFFFFFFFFu);
    Handle* best = nullptr; float bestD = 1e9f; uint8_t* bestC = nullptr;
    typedef uint8_t* (__fastcall *CharPhys_t)(void* ent, void* edx);
    for (int i = 0; i < n; ++i) {
        uint8_t* ent = hs[i]->ent;
        uint8_t* comp = ent && ent != playerEnt ? ((CharPhys_t)A(0x1007F3E0))(ent, nullptr) : nullptr;
        bool dup = false; for (int j = 0; j < i; ++j) if (hs[j]->ent == ent) dup = true;
        if (!comp || dup || *(uintptr_t*)comp != A(0x10E72FE0)) continue;
        float d = 1e9f;
        uint8_t** b; int c;
        if (NpcDriver(comp) != 0 && RagBodies(comp, &b, &c)) {   // ragdoll in the world: nearest body part
            for (int k = 0; k < c; ++k) if (b[k] && !IsBadReadPtr(b[k], 0x120)) { float dd = Dist((float*)(b[k] + 0x110), hp); if (dd < d) d = dd; }
        } else {   // standing: an upright capsule from the feet (entity position) up 1.8 m, radius 0.3
            float ep[3]; EntPos(ent, ep);
            float z = hp[2] < ep[2] ? ep[2] : hp[2] > ep[2] + 1.8f ? ep[2] + 1.8f : hp[2];
            float dx = hp[0] - ep[0], dy = hp[1] - ep[1], dz = hp[2] - z;
            d = sqrtf(dx * dx + dy * dy + dz * dz) - 0.3f; if (d < 0) d = 0;
        }
        if (d < bestD) { bestD = d; best = hs[i]; bestC = comp; }
    }
    for (int i = 0; i < n; ++i) if (hs[i] != best) HandleRelease(hs[i]);
    if (best && bestD > g_c.npcReach) { HandleRelease(best); best = nullptr; }
    *compOut = bestC; *distOut = bestD;
    return best;
}
// ---------------------------------------------------------------- climbing
// A grip against fixed world collision holds there. While at least one hand holds,
// the player's character controller is moved so that the holding hands stay where they grabbed (pull down = go up),
// with its velocity zeroed (no falling). A hold that ends up below the chest pulls you over the edge (mantle).
// Player: CCharacterPhysComponent (vtable 0x10E72FE0): +0x80 SetPosition(float*), +0x84 GetPosition(float* out),
// +0xA4 SetLinearVelocity(x, y, z).
struct ClimbHand { bool on = false; float anchor[3] = {}, now[3] = {}; float refStart[3] = {}; unsigned gen = 0; };
static unsigned g_climbGen = 0;
static ClimbHand g_climb[2]; static bool g_climbWas = false;
static fc2vr::interaction::ClimbReach g_climbReach[2];
static volatile LONG g_climbActive = 0;
static volatile LONG g_roomMovedAt = 0;
static bool WalkingAllowed() {
    // On-foot map modes permit walking. Keep the explicit phone exclusion and
    // seat/climb guards without treating every carried item as a movement lock.
    return g_c.walkingLegs && !Swimming() && controls::LocomotionControls() && controls::VehicleMode()==0
        && !controls::PassiveRide() && !controls::MountedWeapon() && !controls::PhoneOut()
        && !g_climbWas && !g_climb[0].on && !g_climb[1].on;
}
static void UpdateLegGround() {
    // Physics queries remain on the camera/game thread, never in the hierarchy job.
    static double lastQuery=0;
    const double now=QpcSec();
    if(!WalkingAllowed()) { Lock();g_legGround={};Unlock();return; }
    if(now-lastQuery<.05) return;
    lastQuery=now;
    Lock();const auto request=g_legRequest;Unlock();
    uint8_t* skel=(uint8_t*)g_playerSkel;
    if(!skel || !request.owner || request.owner!=(uintptr_t)*(Bone**)(skel+0x20)
        || now-request.seconds>.2 || now<request.seconds) { Lock();g_legGround={};Unlock();return; }
    LegGroundSample sample;sample.owner=request.owner;sample.generation=request.generation;sample.seconds=now;
    for(int side=0;side<2;++side) {
        const auto sole=request.sole[side];
        float from[3]={sole.x,sole.y,sole.z+.45f},down[3]={0,0,-1};
        float hit[3],normal[3];
        if(GroundRayEx(from,down,1.0f,hit,normal,nullptr,0x5BF,g_playerEntR)
            && normal[2]>=.55f && fabsf(hit[2]-sole.z)<.45f)
            sample.ground[side]={true,Read3(hit),Read3(normal)};
    }
    Lock();g_legGround=sample;Unlock();
    static double lastLog=0;static unsigned reports=0;
    if(now-lastLog>5 && reports<30) { lastLog=now;++reports;LOG("walking ground: valid=%d/%d owner=%p",sample.ground[0].valid,sample.ground[1].valid,(void*)sample.owner); }
}
bool PhysicalLocomotion() {
    if(freecam::BlocksGameplay())return false;
    const DWORD moved=(DWORD)InterlockedCompareExchange(&g_roomMovedAt,0,0);
    return InterlockedCompareExchange(&g_climbActive,0,0) != 0 || (moved && GetTickCount()-moved<300);
}
static uint8_t* PlayerCharComp(uint8_t* playerEnt) {
    if (!playerEnt || *(uint32_t*)A(0x10FDE930) == 0) return nullptr;
    uint8_t* c = (uint8_t*)GetComp(playerEnt, 0x10FDE940);
    return (c && *(uintptr_t*)c == A(0x10E72FE0)) ? c : nullptr;
}
static void CharSetVel(uint8_t* c, float x, float y, float z) { typedef void (__fastcall *F)(void*, void*, float, float, float); ((F)(*(void***)c)[0xA4 / 4])(c, nullptr, x, y, z); }
static bool CharGetPos(uint8_t* c, float* p) { typedef float* (__fastcall *F)(void*, void*, float*); alignas(16) float t[4] = {}; ((F)(*(void***)c)[0x84 / 4])(c, nullptr, t); memcpy(p, t, 12); return std::isfinite(t[0]); }
// orientation (quaternion x, y, z, w): +0x8C GetOrientation(out*) ret 4, +0x88 SetOrientation(const q*) ret 4
static void CharGetRot(uint8_t* c, float* q) { typedef float* (__fastcall *F)(void*, void*, float*); alignas(16) float t[4] = { 0, 0, 0, 1 }; ((F)(*(void***)c)[0x8C / 4])(c, nullptr, t); memcpy(q, t, 16); }
static void CharSetRot(uint8_t* c, const float* q) { typedef void (__fastcall *F)(void*, void*, const float*); alignas(16) float t[4] = { q[0], q[1], q[2], q[3] }; ((F)(*(void***)c)[0x88 / 4])(c, nullptr, t); }

void ResetBodyYaw() {
    AcquireSRWLockExclusive(&g_bodyYawLock);
    g_bodyYaw.Reset();
    g_appliedBodyYaw.store(0,std::memory_order_relaxed);
    ReleaseSRWLockExclusive(&g_bodyYawLock);
}
float AppliedBodyYaw() { return g_appliedBodyYaw.load(std::memory_order_relaxed); }
uintptr_t BodyYawOwner() {
    AcquireSRWLockShared(&g_bodyYawLock); auto owner=g_bodyYaw.owner; ReleaseSRWLockShared(&g_bodyYawLock); return owner;
}
bool BodyYawBasis(float cameraYaw,bool onFoot,float& corrected,float& transferred,uint64_t& reference,bool* bodyHeadingValid) {
    if(bodyHeadingValid) *bodyHeadingValid=false;
    if(!g_bodyYawSupported) return false;
    AcquireSRWLockExclusive(&g_bodyYawLock);
    if(!int(g_c.headsetBodyYaw) && g_bodyYaw.transferred==0) {ReleaseSRWLockExclusive(&g_bodyYawLock);return false;}
    float position[3]{}, heading=0;
    bool native=int(g_c.headsetBodyYaw) && onFoot && g_bodyYaw.owner==reinterpret_cast<uintptr_t>(g_pawn) && PlayerState(position,&heading);
    // During save loading the pawn can exist before its camera is placed.
    // The settled camera forward is native heading +90 degrees; do not
    // learn a permanent bias from the loading camera at a different heading.
    if(native && !g_bodyYaw.calibrated && fabsf(fc2vr::body_yaw::Wrap(cameraYaw-heading-fc2vr::body_yaw::Pi/2))>0.05f) native=false;
    const bool ok=g_bodyYaw.Render(cameraYaw,heading,native,corrected);
    transferred=g_bodyYaw.transferred;reference=g_bodyYaw.reference;
    if(bodyHeadingValid) *bodyHeadingValid=int(g_c.headsetBodyYaw) && g_bodyYaw.calibrated && !g_bodyYaw.refused;
    ReleaseSRWLockExclusive(&g_bodyYawLock);
    return ok;
}
static fc2vr::body_yaw::Sample CurrentBodyYawSample(const Frame& frame) {
    auto sample=frame.bodyYaw;
    sample.relaxed=int(g_c.headsetBodyYaw)==1;
    bool headCurrent=frame.headAuthority && xr::HeadCurrent(frame.source);
#if defined(FC2VR_BODY_YAW_TESTING)
    headCurrent=headCurrent || frame.bodyYawFixture;
#endif
    sample.tracked=sample.tracked && headCurrent;
    sample.onFoot=sample.onFoot && !freecam::BlocksGameplay() && controls::LocomotionControls() && controls::VehicleMode()==0
        && !controls::MountedWeapon() && !controls::PassiveRide()
        && !(controls::MortarControls() && MortarPlantRequested());
    return sample;
}
static float PresentationBodyYaw(const Frame& frame) {
    if(!int(g_c.headsetBodyYaw) || !g_bodyYawSupported) return frame.transferredBodyYaw;
    const auto sample=CurrentBodyYawSample(frame);
    AcquireSRWLockShared(&g_bodyYawLock);
    const float heading=g_bodyYaw.PresentationYaw(sample,GetTickCount64(),frame.transferredBodyYaw);
    ReleaseSRWLockShared(&g_bodyYawLock);
    return heading;
}
static void BodyYawTick(uint8_t* pawn,uint8_t* pd) {
    if(freecam::BlocksGameplay() || !int(g_c.headsetBodyYaw) || !g_bodyYawSupported) return;
    Handle* player=*(Handle**)(pawn+8); uint8_t* entity=player?player->ent:nullptr;
    if(!entity) return;
    g_pawn=pawn;g_playerEntR=entity;
    Frame frame;Lock();frame=g_frame;Unlock();
    auto sample=CurrentBodyYawSample(frame);
    AcquireSRWLockExclusive(&g_bodyYawLock);
    g_bodyYaw.Owner(reinterpret_cast<uintptr_t>(pawn));
    const float delta=g_bodyYaw.Plan(sample,GetTickCount64());
    if(delta!=0){
        uint8_t* character=PlayerCharComp(entity);
        constexpr int offsets[]={0x180,0x18C,0x310};float old[3]{},q[4]{};
        bool valid=character && !IsBadWritePtr(pd+0x180,0x194);
        for(int i=0;valid && i<3;++i){old[i]=*(float*)(pd+offsets[i]);valid=std::isfinite(old[i]) && fabsf(old[i])<7;}
        if(valid){CharGetRot(character,q);float n=0;for(float v:q)n+=v*v;valid=std::isfinite(n) && fabsf(n-1)<0.02f && fabsf(q[0])+fabsf(q[1])<0.1f;}
        if(valid){
            const float s=sinf(delta*0.5f),c=cosf(delta*0.5f);
            const float next[]={c*q[0]-s*q[1],c*q[1]+s*q[0],c*q[2]+s*q[3],c*q[3]-s*q[2]};
            CharSetRot(character,next);
            for(int i=0;i<3;++i)*(float*)(pd+offsets[i])=fc2vr::body_yaw::Wrap(old[i]+delta);
            float readback[4]{};CharGetRot(character,readback);
            const float error=fc2vr::body_yaw::Wrap(2*atan2f(readback[2],readback[3])-2*atan2f(next[2],next[3]));
            valid=std::isfinite(error) && fabsf(error)<0.01f;
            if(valid)g_bodyYaw.Commit(fc2vr::body_yaw::Wrap(*(float*)(pd+0x310)-old[2]));
            else{CharSetRot(character,q);for(int i=0;i<3;++i)*(float*)(pd+offsets[i])=old[i];}
        }
        if(!valid)g_bodyYaw.refused=true;
        static uint64_t lastLog=0;const uint64_t now=GetTickCount64();
        if(now-lastLog>500 || !valid){lastLog=now;DLOG("body-yaw apply seq=%llu owner=%p head=%.6f native=%.6f transferred=%.6f delta=%.6f accepted=%d thread=%lu",(unsigned long long)sample.sequence,pawn,sample.headYaw,valid?*(float*)(pd+0x310):old[2],g_bodyYaw.transferred,delta,valid,GetCurrentThreadId());}
    }
    g_appliedBodyYaw.store(g_bodyYaw.transferred,std::memory_order_relaxed);
#if defined(FC2VR_BODY_YAW_TESTING)
    if(frame.bodyYawFixture){
        // Read on stationary ticks too: immediate setter readback alone cannot
        // detect a later game update putting the character orientation back.
        float q[4]{};uint8_t* c=PlayerCharComp(entity);if(c)CharGetRot(c,q);
        LOG("body-yaw-native sample=%llu native=%.6f character=%.6f have=%d transferred=%.6f",(unsigned long long)sample.sequence,*(float*)(pd+0x310),2*atan2f(q[2],q[3]),c!=nullptr,g_bodyYaw.transferred);
    }
#endif
    if(g_c.bodyYawDiagnostics){
        static uint64_t lastStatus=0;const auto now=GetTickCount64();
        if(now-lastStatus>=1000){
            lastStatus=now;float q[4]{};auto* c=PlayerCharComp(entity);if(c)CharGetRot(c,q);
            LOG("body-yaw status seq=%llu head=%.6f native=%.6f character=%.6f have=%d transferred=%.6f tracked=%d foot=%d calibrated=%d refused=%d reference=%llu",(unsigned long long)sample.sequence,sample.headYaw,*(float*)(pd+0x310),2*atan2f(q[2],q[3]),c!=nullptr,g_bodyYaw.transferred,sample.tracked,sample.onFoot,g_bodyYaw.calibrated,g_bodyYaw.refused,(unsigned long long)g_bodyYaw.reference);
        }
    }
    ReleaseSRWLockExclusive(&g_bodyYawLock);
}
static void CharSetPos(uint8_t* c, const float* p) { typedef void (__fastcall *F)(void*, void*, const float*); alignas(16) float t[4] = { p[0], p[1], p[2], 0 }; ((F)(*(void***)c)[0x80 / 4])(c, nullptr, t); }
// The stock empty template's Single spawn is underwater. Seat the native character
// on its streamed terrain before allowing the player to fit either hand.
// Captured by the simulation thread before publishing the placed character.
static float g_fitFloor[3]{},g_fitNormal[3]{};
void FitFloorPlane(float* point,float* normal) {
    Lock();memcpy(point,g_fitFloor,sizeof g_fitFloor);memcpy(normal,g_fitNormal,sizeof g_fitNormal);Unlock();
}
void SetFitRoomSpawn(bool requested) { g_fitRoomSpawn.store(requested ? 1 : 0); }
bool FitRoomSpawnReady() {
    const auto placed=g_fitRoomSpawn.load();
    return placed>1 && GetTickCount64()-placed>=700 && !Swimming();
}
// Read the support under the operator on the local game thread. A native
// handle follows a moving hull through physics ticks and expires on unload.
static Handle* g_mountFloor=nullptr;
static uintptr_t g_mountPawn=0;
static bool g_mountVehicle=false,g_mountRail=false;
static uint32_t g_mountRigRoot=0;

// Retail Rover and Unimog carriers have both these bones. Boat tripods,
// emplacements and passenger-only vehicles do not share this rig.
static bool HasGunnerRail(uint8_t* entity,uint32_t& rigRoot) {
    if(!gameaddr::Verified() || !*reinterpret_cast<const uint32_t*>(A(0x10FDF194))) return false;
    auto* gfx=static_cast<uint8_t*>(GetComp(entity,0x10FDF1AC));
    if(!gfx || GadgetEntity(gfx)!=entity || IsBadReadPtr(gfx+0x100,4)) return false;
    auto* skel=static_cast<uint8_t*>(((GetSkel_t)(*reinterpret_cast<void***>(gfx))[0x78/4])(gfx,nullptr));
    if(!skel || IsBadReadPtr(skel+0x20,16)) return false;
    const auto* bones=*reinterpret_cast<Bone**>(skel+0x20);
    const int count=*reinterpret_cast<int*>(skel+0x2c);
    if(!bones || count<=0 || count>128 || IsBadReadPtr(bones,count*sizeof(Bone))
        || *reinterpret_cast<Bone**>(gfx+0x100)!=bones) return false;
    rigRoot=bones[0].hash;
    bool entry=false,haveSocket=false;
    for(int i=0;i<count;++i) {
        if(bones[i].hash==0x7116FB86) entry=true; // P_Entry_Turret_middle
        if(bones[i].hash==0xE2404040) haveSocket=true; // TurretPos
    }
    return entry && haveSocket;
}
static ULONGLONG g_mountProbeAt=0;
static uint64_t g_mountGeneration=0;
static bool g_mountWasOccupied=false;
static fc2vr::tracking::MountSupport g_mountSample;
fc2vr::tracking::MountSupport MountedSupport() {
    if(!g_csInit)return {};
    Lock();const auto sample=g_mountSample;Unlock();return sample;
}
// Render submits the unmodified native aim line. The local game thread owns
// the world query and publishes a world point for both rendered eyes.
struct MountedSightRay {
    fc2vr::tracking::Vec3 origin{},direction{};
    uint64_t generation=0,tick=0,sequence=0;
};
struct MountedSightPoint {
    fc2vr::tracking::Vec3 point{};
    uint64_t generation=0,tick=0,sequence=0;
};
static MountedSightRay g_mountSightRay;
static MountedSightPoint g_mountSightPoint;
void SetMountedSightRay(fc2vr::tracking::Vec3 origin,fc2vr::tracking::Vec3 direction) {
    if(!g_csInit || !fc2vr::shoulder::Finite(origin) || !fc2vr::shoulder::Unit(direction))return;
    const auto now=GetTickCount64();
    Lock();
    if(g_mountSample.generation) {
        if(g_mountSightRay.tick && now-g_mountSightRay.tick>120) g_mountSightPoint={};
        g_mountSightRay={origin,direction,g_mountSample.generation,now,g_mountSightRay.sequence+1};
    }
    Unlock();
}
bool MountedAimPoint(fc2vr::tracking::Vec3& point) {
    if(!g_csInit)return false;
    Lock();
    const auto sample=g_mountSightPoint;
    const bool current=sample.tick && sample.generation==g_mountSample.generation;
    Unlock();
    if(!current || GetTickCount64()-sample.tick>120)return false;
    point=sample.point;return true;
}
static void SampleMountedSightPoint(uint8_t* player) {
    if(!g_mountPawn || !controls::MountedWeapon() || controls::LoadingControls() || LoadingTransition())return;
    Lock();
    const auto ray=g_mountSightRay;
    const bool pending=ray.generation==g_mountSample.generation && ray.sequence!=g_mountSightPoint.sequence;
    Unlock();
    if(!pending || !ray.tick || GetTickCount64()-ray.tick>120)return;
    using namespace fc2vr::tracking;
    constexpr float reach=300.f;
    const Vec3 start=Add(ray.origin,Scale(ray.direction,.5f));
    Vec3 hit{};
    auto* held=HeldEnt();
    const auto ignoreHeld=[](uint8_t* entity,void* weapon){return entity==weapon;};
    if(!GroundRayEx(&start.x,&ray.direction.x,reach-.5f,&hit.x,nullptr,nullptr,0x5BB,
        player,held?+ignoreHeld:nullptr,held))
        hit=Add(ray.origin,Scale(ray.direction,reach));
    Lock();
    if(g_mountSample.generation==ray.generation)
        g_mountSightPoint={hit,ray.generation,ray.tick,ray.sequence};
    Unlock();
}
static void ReleaseMountCarrier() {
    HandleRelease(g_mountFloor);
    g_mountFloor=nullptr;g_mountVehicle=false;g_mountRail=false;g_mountRigRoot=0;
}
static void ClearMountSupport() {
    ReleaseMountCarrier();g_mountPawn=0;g_mountProbeAt=0;g_mountWasOccupied=false;
    Lock();g_mountSample={};g_mountSightRay={};g_mountSightPoint={};Unlock();
}
// The native game thread owns the retained handle. The audio worker only
// sees the resulting gain, never an entity pointer or a borrowed seat.
static Handle* radioVehicle=nullptr;
static uint64_t radioVehicleId=0;
static void ReleaseRadioVehicle(bool destroyed=false) {
    radio::ClearVehicle(destroyed);
    HandleRelease(radioVehicle);
    radioVehicle=nullptr;
    radioVehicleId=0;
}
static void SampleRadioVehicle(uint8_t* pawn,uint8_t* player,bool loading) {
    if(!radio::TrackVehicle() || !player || loading) {
        if(radioVehicle) ReleaseRadioVehicle();
        return;
    }
    static ULONGLONG next=0;
    static bool seated=false;
    const auto now=GetTickCount64();
    const bool seat=controls::RadioSeat();
    if(now<next && seat==seated) return;
    next=now+40;
    seated=seat;
    if(seat) {
        auto* h=static_cast<Handle*>(controls::MountedVehicleHandle(pawn));
        if(h && h!=radioVehicle && h->ent && h->ent!=player) {
            ++h->ref;
            HandleRelease(radioVehicle);
            radioVehicle=h;
            radioVehicleId=(uint64_t(h->idHi)<<32)|h->idLo;
        }
    }
    if(!radioVehicle) return;
    auto* entity=radioVehicle->ent;
    if(!entity || entity==player || radioVehicleId==UINT64_MAX || IsBadReadPtr(entity,0x74)
        || memcmp(entity+8,&radioVehicleId,8) || memcmp(&radioVehicle->idLo,&radioVehicleId,8)) {
        LOG("radio: source vehicle removed");
        ReleaseRadioVehicle();
        return;
    }
    VehicleHealthSample hp{};
    const bool known=ReadVehicleHealth(uintptr_t(entity),hp);
    if(known && (hp.current<=0.f || hp.status>=4)) {
        LOG("radio: destroyed source hp=%.1f/%.1f status=%d",hp.current,hp.maximum,hp.status);
        ReleaseRadioVehicle(true);
        return;
    }
    const auto* p=reinterpret_cast<const float*>(player+0x60);
    const auto* v=reinterpret_cast<const float*>(entity+0x60);
    const float dx=p[0]-v[0],dy=p[1]-v[1],dz=p[2]-v[2];
    const float distance=sqrtf(dx*dx+dy*dy+dz*dz);
    radio::PublishVehicle(distance,v);
}
static void SampleMountSupport(uint8_t* pawn,uint8_t* pd,uint8_t* player) {
    const bool loading=controls::LoadingControls() || LoadingTransition();
    SampleRadioVehicle(pawn,player,loading);
    const bool mounted=controls::MountedWeapon();
    using fc2vr::tracking::MountTransfer;
    const auto transfer=VisualMountTransfer();
    const bool samePawn=g_mountPawn==uintptr_t(pd);
    const bool carrying=samePawn && (transfer==MountTransfer::Exit
        || (transfer==MountTransfer::Enter && g_mountVehicle));
    const bool seated=!mounted && !carrying && controls::VehicleMode()!=0 && !controls::MenuControls();
    if(!player || (!mounted && !carrying && !seated) || loading) {
        if(g_mountPawn && (loading || !controls::MenuControls()))ClearMountSupport();
        return;
    }
    if(!samePawn) {ClearMountSupport();g_mountPawn=uintptr_t(pd);++g_mountGeneration;}
    else if(mounted && !g_mountWasOccupied) {
        ++g_mountGeneration;
        g_mountProbeAt=0;
    }
    g_mountWasOccupied=mounted;
    const auto now=GetTickCount64();
    if(g_mountFloor && !g_mountFloor->ent){
        ReleaseMountCarrier();
    }
    if((mounted || seated) && now>=g_mountProbeAt) {
        g_mountProbeAt=now+300;
        auto* vehicle=static_cast<Handle*>(controls::MountedVehicleHandle(pawn));
        auto* previous=g_mountFloor;
        if(vehicle && vehicle->ent!=player) {
            if(vehicle!=g_mountFloor) {
                ++vehicle->ref;HandleRelease(g_mountFloor);g_mountFloor=vehicle;
            }
            g_mountVehicle=true;
        } else if(seated) {
            ReleaseMountCarrier();
        } else if(!g_mountFloor) {
            float from[3]{},down[3]={0,0,-1},hit[3]{},normal[3]{};uint32_t key=0xffffffff;
            EntPos(player,from);from[2]+=.35f;
            if(GroundRayEx(from,down,1.8f,hit,normal,&key,0x5bf,player) && normal[2]>.45f && key!=0xffffffff)
                g_mountFloor=HitEntity(key);
        }
        if(previous!=g_mountFloor) {g_mountRail=false;g_mountRigRoot=0;}
        const auto previousRig=g_mountRigRoot;
        if(g_mountFloor && g_mountFloor->idLo==UINT32_MAX && g_mountFloor->idHi==UINT32_MAX) {
            ReleaseMountCarrier();
        }
        // A parked vehicle underneath a fixed gun is only a collision
        // support. Its sockets describe the gunner only after native occupancy.
        if(mounted && g_mountVehicle && g_mountFloor && !g_mountRigRoot)
            g_mountRail=HasGunnerRail(g_mountFloor->ent,g_mountRigRoot);
        if(g_mountFloor && (previous!=g_mountFloor || previousRig!=g_mountRigRoot))
            DLOG("mounted camera: candidate source=%s id=%08x%08x rig=%08x rail=%d",
                g_mountVehicle?"vehicle":"collision",g_mountFloor->idHi,g_mountFloor->idLo,g_mountRigRoot,g_mountRail);
    }
    fc2vr::tracking::MountSupport sample{};
    sample.pawn=uintptr_t(pd);sample.generation=g_mountGeneration;
    auto* base=g_mountFloor?g_mountFloor->ent:nullptr;
    if(base && base!=player && !IsBadReadPtr(base,0x70) && !memcmp(base+8,&g_mountFloor->idLo,8)) {
        const auto* m=reinterpret_cast<const float*>(base+0x30);
        if(std::isfinite(m[0]) && std::isfinite(m[1]) && std::hypot(m[0],m[1])>.1f
            && std::isfinite(m[12]) && std::isfinite(m[13]) && std::isfinite(m[14])) {
            sample.position={m[12],m[13],m[14]};sample.yaw=atan2f(m[1],m[0]);
            sample.id=(uint64_t(g_mountFloor->idHi)<<32)|g_mountFloor->idLo;
            sample.rigRoot=g_mountRigRoot;
            if(g_mountRail) {
                // Dunia places this pawn at GunnerPos as the operator climbs
                // onto the rail and as the carrier moves. Its feet do not
                // rise with the barrel like the animated Camera bone does.
                sample.rail=true;
                sample.gunnerFloorZ=Read3(reinterpret_cast<const float*>(player+0x60)).z;
            }
        }
    }
    if(g_mountFloor && !sample.id) ReleaseMountCarrier();
    Lock();g_mountSample=sample;Unlock();
}
static void PlaceFitRoomPlayer(uint8_t* entity) {
    if(g_fitRoomSpawn.load()!=1 || !entity || controls::LoadingControls())return;
    auto* character=PlayerCharComp(entity);
    const float origin[3]={256,256,100},down[3]={0,0,-1};
    float floor[3]{},normal[3]{};
    if(!character || !GroundRayEx(origin,down,120,floor,normal,nullptr,0x5bf,entity))return;
    if(!std::isfinite(normal[2]) || normal[2]<.5f)return;
    Lock();memcpy(g_fitFloor,floor,sizeof floor);memcpy(g_fitNormal,normal,sizeof normal);Unlock();
    floor[2]+=.025f;
    CharSetPos(character,floor);
    CharSetVel(character,0,0,0);
    g_fitRoomSpawn.store(GetTickCount64());
    LOG("controller calibration: native template floor at %.2f %.2f %.2f",floor[0],floor[1],floor[2]);
}
// Copy the local use offer while its monitor is live. Its entity handle and
// native action string stay with the game.
struct GripUseTarget : fc2vr::interaction::GripOffer {
    uint8_t* player=nullptr;
    fc2vr::tracking::Vec3 point{};
    bool havePoint=false,weaponPickup=false,manualRepair=false;
    ULONGLONG tick=0,since=0;
};
static GripUseTarget g_gripTarget;
// Only hands that made it through the ordinary free-grip arbitration can
// guide native fixture checks. A carried item or a tracking fallback cannot.
struct FixtureHands {
    uint8_t* player=nullptr;
    fc2vr::authority::Stamp source{};
    fc2vr::tracking::Vec3 palm[2]{};
    bool free[2]{};
    ULONGLONG tick=0;
};
static FixtureHands g_fixtureHands;
static bool PalmAtFixture(const float* point) {
    if(freecam::BlocksGameplay() || !point || !g_c.handGrab || !g_c.gripInteract || LoadingTransition() || !controls::InteractionControls()
        || controls::VehicleMode() || controls::MountedWeapon() || controls::PassiveRide()
        || controls::MapOpen() || controls::PhoneOut() || controls::WeaponSwapAiming()) return false;
    Lock();const auto hands=g_fixtureHands;Unlock();
    if(!hands.player || hands.player!=g_playerEntR || GetTickCount64()-hands.tick>150) return false;
    for(int hand=0;hand<2;++hand) {
        const auto delta=fc2vr::tracking::Subtract(Read3(point),hands.palm[hand]);
        if(hands.free[hand] && fc2vr::tracking::DotProduct(delta,delta)<=.30f*.30f
            && xr::InputCurrent(hands.source,hand)) return true;
    }
    return false;
}
static bool g_gripMonitorInstalled=false;
static std::atomic<ULONGLONG> g_emptyGripAt{0};
bool InteractionOffered(unsigned minAgeMs) {
    if(!g_csInit || !g_gripMonitorInstalled) return false;
    Lock();
    const auto now=GetTickCount64();
    const bool offered=g_gripTarget.Current(g_gripTarget.player && g_gripTarget.player==g_playerEntR,
        g_gripTarget.tick,now) && now-g_gripTarget.since>=minAgeMs;
    Unlock();
    return offered;
}
bool GripInteractionOffered() {
    const auto handAt=g_emptyGripAt.load(std::memory_order_relaxed);
    return handAt && GetTickCount64()-handAt<=250 && ReadNotebookGripInteract() && InteractionOffered();
}
using fc2vr::interaction::GripSurface;
// Decide from the physics part the hand actually hit. A compound building
// can contain both fixed and movable pieces.
static bool FixedClimbHit(uint32_t key,uint8_t* object,uint8_t* entity,uint8_t* player) {
    if(entity && entity==player) return false;
    const auto type=object?*reinterpret_cast<uintptr_t*>(object):0;
    if(type==A(0x10E67958) || type==A(0x10E64A38)) {
        if(auto* body=RigidBodyOf(object)) return body[0xd8]==7;
    }
    // The terrain key and batched scenery parts such as bark can have no
    // game entity. Unidentified, ownerless collision objects cannot grant a hold.
    if(!entity) return key==0 || type==A(0x10E67958);
    auto* comp=*reinterpret_cast<uint32_t*>(A(0x10FDE930))?GetComp(entity,0x10FDE940):nullptr;
    if(comp && *reinterpret_cast<uintptr_t*>(comp)==A(0x10E7BAE8)) return true;
    Rigid rigid;
    return GetRigid(entity,rigid) && rigid.type==7;
}
static GripSurface ClimbProbe(const float* hp,const float* hr,const float* hb,int hand,uint8_t* player,
                              const GripUseTarget& use,const float* head,float* contact) {
    using namespace fc2vr;
    const auto palm=Read3(hp);
    interaction::GripContacts contacts;
    const auto entryVehicle=use.vehicleEntry?use.id:use.RecentVehicle(GetTickCount64());
    float feet[3];
    if(!EntPos(player,feet)) return GripSurface::None;
    auto cast=[&](tracking::Vec3 from,tracking::Vec3 direction,float length) {
        climb_surface::Hit hit;
        hit.valid=GroundRayEx(&from.x,&direction.x,length,&hit.point.x,&hit.normal.x,&hit.key,0x5BF,player);
        return hit;
    };
    auto consider=[&](const climb_surface::Hit& hit) {
        auto* object=HitPhysicsObject(hit.key);
        auto* h=PhysicsObjectHandle(object);
        auto* entity=h?h->ent:nullptr;
        const auto id=entity?(uint64_t(h->idHi)<<32)|h->idLo:UINT64_MAX;
        const bool selected=use.id!=UINT64_MAX && id==use.id;
        // A parked car can expose a fixed collision part. Touching that car
        // while its seat is offered is still entry, anywhere on its door.
        const bool atVehicle=entryVehicle!=UINT64_MAX && id==entryVehicle;
        const bool support=!atVehicle && climb_surface::CanSupport(hit.normal,hit.point.z,feet[2])
            && FixedClimbHit(hit.key,object,entity,player);
        contacts.AddHit(palm,hit.point,support,selected,use.havePoint?&use.point:nullptr);
        HandleRelease(h);
        return use.id==UINT64_MAX && contacts.Nearest()==GripSurface::Climb;
    };
    const auto eyes=head?Read3(head):tracking::Vec3{};
    climb_surface::Probe(palm,tracking::Scale(Read3(hb),-1),tracking::Scale(Read3(hr),hand?-1.f:1.f),
                         head?&eyes:nullptr,g_c.climbReach,cast,consider);
    const auto result=contacts.Nearest();
    if(result==GripSurface::Climb) Put3(contact,contacts.climbPoint);
    return result;
}
// Climb modes (Home key cycles, for testing): 0 = set the controller's position every frame; 1 = steer it with its
// velocity only; 2 = take the controller out of the physics world while climbing and set its position.
static int g_climbMode = -1;
// Weapon away while climbing: the game's own holster lock (what swimming uses). 0x100A0460 builds the event
// CHolsterInventoryLock(this = buffer, bool lock) thiscall ret 4; entity vtable +0x20 sends it to the player entity;
// 0x100A04E0 destroys the event.
// The swim code also sets the inventory's lock flag (0x101260C0 / 0x101260D0 on pawn->pd + 0x4F0) and, while a weapon
// is still out, posts event 0xC64DABBF ("put it away") to the pawn's graph (pawn vtable +0x78, 0x1029DA10 post(hash));
// unlocking posts 0x08AC6FEA (draw it again).
static bool g_climbHolstered = false;
static void PawnPost(uint32_t hash) {
    if (!g_pawn || (freecam::BlocksGameplay() && hash!=fc2vr::dunia::Crc("stopshooting") && hash!=fc2vr::dunia::Crc("vr_driver_holster"))) return;
    typedef void* (__fastcall *Graph_t)(void* pawn, void* edx);
    typedef void (__fastcall *Post_t)(void* g, void* edx, uint32_t hash);
    void* g = ((Graph_t)(*(void***)g_pawn)[0x78 / 4])(g_pawn, nullptr);
    if (g) ((Post_t)A(0x1029DA10))(g, nullptr, hash);
}
// Use the same native inventory lookup as the pickup/swap preview. Some
// graph transitions temporarily hide the inventory; known one-hand rigs also
// identify their own weapon, even before the slot lookup becomes available.
static bool PlayerHasSlotWeapon(void* pawn,uintptr_t weapon,uint32_t category) {
    using Lookup=void* (__fastcall*)(void*,void*,const uint32_t*);
    const auto lookup=reinterpret_cast<Lookup>(gameaddr::LocalAddress(g_base,0x10129230));
    const auto* p=static_cast<const uint8_t*>(pawn);
    if(!p || IsBadReadPtr(p+0x10,4)) return false;
    auto data=*reinterpret_cast<uint8_t*const*>(p+0x10);
    if(!data || !lookup || IsBadReadPtr(data+0x4f4,4) || !*reinterpret_cast<void**>(data+0x4f4)) return false;
    return weapon && reinterpret_cast<uintptr_t>(lookup(data+0x4f0,nullptr,&category))==weapon;
}
static bool DriverHasSecondary(void* pawn,uintptr_t weapon) {
    return fc2vr::presentation::SidearmSupport(g_typeKey)
        || PlayerHasSlotWeapon(pawn,weapon,fc2vr::dunia::Crc("secondary"));
}
// Called from a native reload callback during a draw, before the graphics
// cache necessarily describes the new weapon. Only resolve the local primary.
static uint8_t* PrimaryReloadGraphics(uint8_t* pawn,uint8_t* weapon,uint8_t* entity) {
    if(!entity || !PlayerHasSlotWeapon(pawn,reinterpret_cast<uintptr_t>(weapon),fc2vr::dunia::Crc("primary")))
        return nullptr;
    return *(const uint32_t*)A(0x10FDF194)?static_cast<uint8_t*>(GetComp(entity,0x10FDF1AC)):nullptr;
}
#include "arms_driver_sidearm.inl"
static fc2vr::holsters::ReturnRequests g_returnRequests;
static bool g_holsterMapLifted=false,g_holsterMapSeen=false;
static double g_holsterMapLiftTime=0,g_holsterMapGoneTime=0;
static bool g_briefingWeaponChosen=false;
static bool g_briefingVisualOnly=false;
static bool g_holdHolster = false; // optional hold-to-grab owns a separate lock reason
static bool g_userHolster = false;   // the player put the weapon away (free left grip + tap right-stick click)
static uint8_t* g_lockEnt = nullptr;  // the player entity the holster lock was sent to
static void SendLockEvent(uint8_t* ent, bool lock) {
    typedef void* (__fastcall *Ctor)(void* ev, void* edx, int lock);
    typedef void (__fastcall *Send)(void* ent, void* edx, void* ev);
    typedef void (__fastcall *Dtor)(void* ev, void* edx);
    alignas(16) uint8_t ev[0x40] = {};
    ((Ctor)A(0x100A0460))(ev, nullptr, lock ? 1 : 0);
    ((Send)(*(void***)ent)[0x20 / 4])(ent, nullptr, ev);
    ((Dtor)A(0x100A04E0))(ev, nullptr);
}
static void HolsterKeepAway(bool reconcileFlag=false) {   // each frame while the lock is on: a weapon still out is put away
    if (!g_climbHolstered || !g_pawn || LoadingTransition() || g_lockEnt!=g_playerEntR) { g_returnRequests.Reset(); return; }
    // weapon put away with free left grip + tap right-stick click (not climbing): not while the game's own items are up (the safehouse watch,
    // the map, the phone, menus, cut scenes). Other scripted modes (e.g. Mike's bar) still put it away.
    if (!g_climbWas && controls::ItemControls()) return;
    uint8_t* inv = *(uint8_t**)(g_pawn + 0x10) + 0x4F0;
    typedef void* (__fastcall *Q_t)(void* inv);
    bool out = ((Q_t)A(0x10127DA0))(inv) || ((Q_t)A(0x10129E20))(inv);
    double t = NowSec();
    const auto action=g_returnRequests.Step(t,out,!g_climbWas && !g_holdHolster);
    if(action==fc2vr::holsters::ReturnAction::Yield) {
            LOG("climb: the game keeps drawing the weapon again - weapon left in hand (lock off)");
            g_returnRequests.Reset();
            uint8_t* fl = *(uint8_t**)(inv + 4); if (fl) fl[0x50] = 0;
            if (g_lockEnt) SendLockEvent(g_lockEnt, false);
            g_climbHolstered = false; g_userHolster = false;
            return;
    }
    // During a load or shore handoff native code can clear the flag before
    // its deferred draw reaches the inventory. Restore the flag immediately.
    if(!reconcileFlag && action!=fc2vr::holsters::ReturnAction::Post) return;
    { uint8_t* fl = *(uint8_t**)(inv + 4);
      if (fl && !IsBadReadPtr(fl + 0x50, 1) && fl[0x50] == 0) { LOG("climb: holster lock was cleared by the game - set again"); typedef void (__fastcall *Flag_t)(void* inv); ((Flag_t)A(0x101260C0))(inv);
          if (g_lockEnt) SendLockEvent(g_lockEnt, true); } }
    if(action==fc2vr::holsters::ReturnAction::Post) PawnPost(0xC64DABBFu);
}
static void HolsterLock(uint8_t* ent, bool lock, bool draw = true) {
    if (!ent || g_climbHolstered == lock) return;
    if (g_pawn) {
        uint8_t* inv = *(uint8_t**)(g_pawn + 0x10) + 0x4F0;
        typedef void (__fastcall *Flag_t)(void* inv);
        ((Flag_t)A(lock ? 0x101260C0 : 0x101260D0))(inv);
        if (!lock && draw) PawnPost(0x08AC6FEAu);
    }
    SendLockEvent(ent, lock); g_lockEnt = ent;
    g_climbHolstered = lock;
    g_returnRequests.Reset();
    LOG("climb: weapon %s (pawn %p)", lock ? "put away" : "back in hand", (void*)g_pawn);
    if (lock) HolsterKeepAway();
}
#include "arms_holsters.inl"
static std::atomic<bool> g_fitHolsterRequested{false};
void SetFitHolster(bool requested) {g_fitHolsterRequested=requested;}

// Only unwind a lock acquired for this specific campaign player. Other
// holster modes keep their own ownership when calibration finishes.
static void TickFitHolster(uint8_t* player) {
    static uint8_t* owner=nullptr;
    if(owner!=player) owner=nullptr;
    const bool onFoot=controls::NormalControls() && !controls::VehicleMode()
        && !controls::MountedWeapon() && !controls::MapOpen() && !controls::PhoneOut();
    if(player && g_fitHolsterRequested.load() && onFoot && !g_climbWas) {
        if(!g_climbHolstered && EquippedWeapon().owner) {
            HolsterLock(player,true);
            owner=player;
        }
        if(owner) HolsterKeepAway();
    } else if(owner) {
        if(!g_userHolster && !g_holdHolster && !g_climbWas && g_lockEnt==owner) {
            const bool redraw=onFoot && controls::WeaponHoldIntent()==int(fc2vr::holsters::Intent::Disabled);
            HolsterLock(owner,false,redraw);
        }
        owner=nullptr;
    }
}
static fc2vr::holsters::DrawGuard g_transitionDrawGuard;
static bool g_wasInSeat=false,g_turretExitHolster=false;
static std::atomic<uint64_t> g_turretExitUntil{0};
bool TurretExitTransition() {return GetTickCount64()<g_turretExitUntil.load();}
static bool TransitionHolsterAllowed() {
    const bool peaceful=controls::WalkingBriefing() && !LoadingTransition() && !controls::MapOpen() && !controls::PhoneOut();
    return (WeaponPresentationAllowed() || peaceful) && !Swimming() && (!controls::PassiveRide() || g_turretExitHolster)
        && !controls::MortarControls() && !controls::WeaponTestMenuActive()
        && !g_holsterMapLifted && !g_climbWas && !VehicleRepairOwnsHands()
        && !g_throwHolsterLifted && !controls::ThrowNeedsInventory();
}
static bool ReconcileTransitionHolster(uint8_t* player,uint64_t shoreUntil) {
    const auto now=GetTickCount64();
    const bool mounted=controls::MountedWeapon();
    g_briefingVisualOnly=false;
    if(!controls::WalkingBriefing()) g_briefingWeaponChosen=false;
    // Only a native seat action map marks a vehicle exit. A paper map or
    // monocular can briefly resemble a passive ride to the camera heuristic.
    const bool inSeat=controls::VehicleMode()!=0;
    if(g_wasInSeat && !inSeat) g_transitionDrawGuard.Load();
    g_wasInSeat=inSeat;
    if(mounted) {
        g_mountEnterUntil=0;
        g_mountExitUntil=0;
    }
    if(g_wasMounted && !mounted) {
        if(!controls::MenuControls() && xr::SessionRunning()) {
            g_mountExitAt=now;
            g_mountExitWeapon=EquippedWeapon().owner;
            // Vehicle climb-downs can keep the cinematic action map beyond
            // 1.5 seconds. The playable map clears this earlier on short exits.
            g_mountExitUntil=now+3000;
        }
        const auto until=now+fc2vr::holsters::DrawGuard::HandoffMs;
        g_turretExitUntil=until;
        g_transitionDrawGuard.Arm(until);
    }
    g_wasMounted=mounted;
    if(mounted) g_turretExitUntil=0;
    if(shoreUntil) g_transitionDrawGuard.Arm(shoreUntil);
    using fc2vr::holsters::Intent;
    const auto intent=Intent(controls::WeaponHoldIntent());
    g_turretExitHolster=now<g_turretExitUntil && intent!=Intent::Held && intent!=Intent::Disabled;
    // Loading, a seat and a scripted action map can last longer than the
    // handoff window. Start the window on the first playable camera tick.
    if(!TransitionHolsterAllowed()) return false;
    auto invData=*(uint8_t**)(g_pawn+0x10);
    auto inv=invData && !IsBadReadPtr(invData+0x4F4,4)?*(uint8_t**)(invData+0x4F4):nullptr;
    if(!inv || IsBadReadPtr(inv+0x50,1)) return false;
    if(controls::WalkingBriefing()) {
        // Enter with empty hands. Only an explicit draw inside this walking map
        // takes ownership away from the transition guard.
        if(intent==Intent::Away) g_briefingWeaponChosen=false;
        if(g_briefingWeaponChosen) return false;
        // Walking briefings include the safehouse bed. Let the native gadget
        // stow the current weapon itself. UpdateStowedWeapons hides automatic
        // draws without repeatedly sending put-away events to the pawn.
        if(intent!=Intent::Disabled && !g_userHolster && !g_climbWas) {
            g_briefingVisualOnly=true;
            if(g_holdHolster) {
                g_holdHolster=false;
                HolsterLock(player,false,false);
            }
            controls::SetHandsAway(true);
            return true;
        }
        if(intent==Intent::Disabled && g_c.climbHolster) g_userHolster=true;
        else g_holdHolster=true;
        HolsterLock(player,true);
        HolsterKeepAway(true);
        controls::SetHandsAway(g_climbHolstered);
        return g_climbHolstered;
    }
    if(intent==Intent::Disabled) {
        const bool deliberate=controls::WeaponSelectionPending();
        const bool take=g_transitionDrawGuard.TakeStickyReturn(now,deliberate);
        if(take && g_c.climbHolster) {
            LOG("holster: returning sticky hands after native handoff");
            g_userHolster=true;
            HolsterLock(player,true);
        }
        if(!g_userHolster || deliberate || !g_c.climbHolster) return false;
        HolsterKeepAway(true);
        controls::SetHandsAway(g_climbHolstered);
        return g_climbHolstered;
    }
    const bool protect=g_transitionDrawGuard.Protect(now,intent,xr::WeaponHoldInputGap());
    if(!protect && intent!=Intent::Away) return false;
    if(!g_holdHolster) {g_holdHolster=true;HolsterLock(player,true);}
    HolsterKeepAway(true);
    controls::SetHandsAway(g_climbHolstered);
    return true;
}
static bool ClimbOwnsHands() { return g_climbWas || g_climb[0].on || g_climb[1].on; }
static void CharEnable(uint8_t* c, bool on) { typedef void (__fastcall *F)(void*, void*, int); ((F)(*(void***)c)[0xB4 / 4])(c, nullptr, on ? 1 : 0); }
// The body follows the most recently grabbing hand: its movement in the room since the grab (tracking space, which
// doesn't lag behind the game like the hand's world position does) moves the body the opposite way.
static void ClimbUpdate(uint8_t* playerEnt, const Frame& f, float dt, bool onFoot) {
    if (g_climbMode < 0) g_climbMode = g_c.climbMode;
    if(onFoot) HolsterKeepAway();
    auto refDirToWorld = [&](const float* r, float* o) { Put3(o, f.game.Direction(Read3(r))); };
    int act = -1;
    for (int i = 0; i < 2; ++i) if (g_climb[i].on && (act < 0 || g_climb[i].gen > g_climb[act].gen)) act = i;
    uint8_t* c = PlayerCharComp(playerEnt);
    static int modeUsed = 0; static unsigned lastGen = 0; static float bodyStart[3], footOfs[3];
    // turning on the wall (right stick): the game turns the controller; while it is out of the world nothing passes
    // that on to the body, so the body takes the controller's rotation here. If the game doesn't turn it while
    // climbing, we turn it ourselves (ClimbTurnSpeed).
    static float yawPrev = 0; static int stillFrames = 0; static bool ownTurn = false;
    auto moveBody = [&](const float* cp) {   // controller (out of the world) and the entity the camera follows
        CharSetPos(c, cp); CharSetVel(c, 0, 0, 0);
        if (modeUsed != 2) return;
        float q[4]; CharGetRot(c, q);
        float yaw = 2.0f * atan2f(q[2], q[3]);
        xr::HandState hands[2]; XrPosef head; bool headValid = false;
        float sx = xr::InputSnapshot(hands,head,headValid) ? hands[1].stick.x : 0;
        bool push = fabsf(sx) > 0.35f && controls::SnapDegrees() < 0.5f;   // snap turning turns the body itself (SnapUpdate)
        if (push && !ownTurn) {
            float d = fabsf(yaw - yawPrev); if (d > 3.14159f) d = 6.28318f - d;
            stillFrames = d < 1e-4f ? stillFrames + 1 : 0;
            if (stillFrames > 6) { ownTurn = true; LOG("climb: the game doesn't turn the body on the wall - turning it here"); }
        }
        if (push && ownTurn) {
            float a = -(sx > 0 ? 1.0f : -1.0f) * g_c.climbTurnSpeed * 0.0174533f * fminf(fmaxf(dt, 0.0f), 0.05f);
            float h = 0.5f * a, zs = sinf(h), zc = cosf(h);   // world Z rotation, applied first: qz * q
            float n[4] = { zc * q[0] - zs * q[1], zc * q[1] + zs * q[0], zc * q[2] + zs * q[3], zc * q[3] - zs * q[2] };
            memcpy(q, n, 16); CharSetRot(c, q);
            yaw = 2.0f * atan2f(q[2], q[3]);
        }
        yawPrev = yaw;
        float e[3] = { cp[0] + footOfs[0], cp[1] + footOfs[1], cp[2] + footOfs[2] };
        EntSetPosRot(playerEnt, e, q, c);
        static int tl = 0; if (push && (++tl % 15) == 0) LOG("climb: turning (stick %.2f, yaw %.1f deg%s)", sx, yaw * 57.2958f, ownTurn ? ", ours" : "");
    };
    if (act < 0) {
        if (g_climbWas && c) {
            float start[3], down[3]={0,0,-1}, floor[3],normal[3];
            EntPos(playerEnt,start);
            start[2]+=.06f;
            const bool supported=GroundRayEx(start,down,.17f,floor,normal,nullptr,0x5BF,playerEnt) && normal[2]>=.65f;
            if (modeUsed == 2) CharEnable(c, true);
            // Wake a suspended airborne capsule even when both thumbsticks are idle.
            CharSetVel(c,0,0,supported ? 0.f : -.45f);
            if (!g_userHolster && !g_holdHolster && g_lockEnt==playerEnt && !LoadingTransition())
                HolsterLock(playerEnt, false, onFoot);
            LOG("climb: let go");
        }
        g_climbWas = false; lastGen = 0; return;
    }
    if (!c) { for (auto& h : g_climb) h.on = false; return; }
    float p[3]; if (!CharGetPos(c, p)) return;
    const float* refNow = act ? f.gripO : f.lgripO;
    if (!g_climbWas) {
        g_climbWas = true; modeUsed = g_climbMode;
        float feet[3]; EntPos(playerEnt, feet); for (int k = 0; k < 3; ++k) footOfs[k] = feet[k] - p[k];
        if (modeUsed == 2) CharEnable(c, false);
        if(g_c.climbHolster) HolsterLock(playerEnt, true);
        LOG("climb: holding on (mode %d, controller state %d)", modeUsed, *(int*)(c + 0x178));
    }
    if (g_climb[act].gen != lastGen) {   // a new hold took over: start from where the body is now
        memcpy(bodyStart, p, 12); memcpy(g_climb[act].refStart, refNow, 12); lastGen = g_climb[act].gen;
    }
    float dref[3] = { g_climb[act].refStart[0] - refNow[0], g_climb[act].refStart[1] - refNow[1], g_climb[act].refStart[2] - refNow[2] }, dw[3];
    refDirToWorld(dref, dw);
    float target[3] = { bodyStart[0] + dw[0], bodyStart[1] + dw[1], bodyStart[2] + dw[2] };
    float step[3] = { target[0] - p[0], target[1] - p[1], target[2] - p[2] };
    float len = sqrtf(Dot3(step, step)), maxStep = 4.0f * fmaxf(dt, 0.005f);   // at most 4 m/s
    if (len > maxStep) for (float& x : step) x *= maxStep / len;
    const auto feet=fc2vr::tracking::Add(Read3(p),Read3(footOfs));
    const float eyeZ=f.headValid?f.game.Position(Read3(f.headO)).z-feet.z:1.65f;
    const float height=std::clamp(eyeZ+.15f,1.05f,1.85f);
    const float radius=std::clamp(g_c.roomRadius,.12f,.35f);
    auto castBody=[&](fc2vr::tracking::Vec3 from,fc2vr::tracking::Vec3 direction,float reach) {
        fc2vr::climb_surface::Hit hit{};
        hit.valid=GroundRayEx(&from.x,&direction.x,reach,&hit.point.x,&hit.normal.x,nullptr,0x5BF,playerEnt);
        return hit;
    };
    static int frame = 0;
    if ((++frame % 10) == 0) { float e[3]; EntPos(playerEnt, e); LOG("climb: pos %.2f %.2f %.2f target %.2f %.2f %.2f entity z %.2f (hand moved %.2f %.2f %.2f in the room)", p[0], p[1], p[2], target[0], target[1], target[2], e[2], dref[0], dref[1], dref[2]); }
    // over the edge: the holding hand is below the chest (room space) -> climb onto what is in front of the hold
    if (f.headValid && fc2vr::climb_surface::CanMantle(dref[1],refNow[1],f.headO[1],g_c.mantleBelowHead)) {
        float fw[3]; refDirToWorld(f.headF, fw); fw[2] = 0; Normalize(fw);
        const float* a = g_climb[act].anchor;   // world point of the hold (taken when it was grabbed)
        float aw[3] = { a[0], a[1], a[2] };
        float probe[3] = { aw[0] + fw[0] * 0.45f, aw[1] + fw[1] * 0.45f, aw[2] + 1.2f }, down[3] = { 0, 0, -1 }, floor[3];
        float normal[3];
        if (GroundRayEx(probe,down,1.6f,floor,normal,nullptr,0x5BF,playerEnt)
            && normal[2]>=.65f && floor[2]>aw[2]-.4f
            && fc2vr::climb_surface::MantleClear(feet,{floor[0],floor[1],floor[2]+.05f},height,radius,castBody)) {
            Put3(p,fc2vr::tracking::Subtract({floor[0],floor[1],floor[2]+.05f},Read3(footOfs)));
            moveBody(p);  // place both entity and capsule before the physics handoff
            if (modeUsed == 2) CharEnable(c, true);
            for (auto& h : g_climb) h.on = false;
            g_climbWas = false; lastGen = 0;
            LOG("climb: pulled up over the edge onto %.2f %.2f %.2f", floor[0], floor[1], floor[2]);
            if (!g_userHolster && !g_holdHolster) HolsterLock(playerEnt, false);
            return;
        }
    }
    if (modeUsed == 1) {
        float k = 1.0f / fmaxf(0.008f, dt);
        CharSetVel(c, step[0] * k, step[1] * k, step[2] * k);
    } else {
        const auto move=fc2vr::climb_surface::LimitPull(feet,Read3(step),height,radius,castBody);
        Put3(p,fc2vr::tracking::Add(Read3(p),move));
        moveBody(p);
    }
}


// ---------------------------------------------------------------- v231 room-scale walking
// The render thread publishes how far the real head is from the body (horizontal, game space). Past a short leash
// (leaning) the player's character controller is moved after the head, at most RoomScaleMaxSpeed, and stops
// RoomScaleWallDistance short of walls (rays at knee and chest height). The amount moved goes back to the render
// thread, which moves its recenter point by the same distance so the view stays where the head is.
static DWORD g_rsTick = 0;
void SetRoomScaleOffset(const float off[3], const fc2vr::tracking::GameBasis& game,
                        fc2vr::tracking::Vec3 applied, uint64_t epoch, bool valid) {
    Lock();g_roomLedger.Request(off?Read3(off):fc2vr::tracking::Vec3{},game,applied,epoch,valid && off && !freecam::BlocksGameplay());
    g_rsTick=GetTickCount();Unlock();
}
uint64_t ResetRoomScale() {
    if(!g_csInit) return 0;
    Lock();g_roomLedger.Reset();const auto epoch=g_roomLedger.Epoch();Unlock();return epoch;
}
uint64_t CurrentRoomScaleEpoch() {
    if(!g_csInit) return 0;
    Lock();const auto epoch=g_roomLedger.Epoch();Unlock();return epoch;
}
bool TakeRoomScaleMoved(float out[3],uint64_t epoch) {
    Lock();Put3(out,g_roomLedger.Take(epoch));Unlock();
    return out[0] != 0 || out[1] != 0 || out[2] != 0;
}
// Free distance along a horizontal direction at height h above the feet.
static float RoomScaleFree(const float* p,const float* d,float h,float len,uint8_t* playerEnt,float* normal=nullptr) {
    float from[3] = { p[0], p[1], p[2] + h };
    float travelled=0;
    for(int tries=0;tries<3;++tries) {
        float hit[3],n[3];uint32_t key=0;
        if(!GroundRayEx(from,d,len-travelled,hit,n,&key)) return len;
        const float distance=Dist(hit,from);
        Handle* handle=HitEntity(key);
        const bool ownBody=handle && handle->ent==playerEnt;
        HandleRelease(handle);
        if(!ownBody) {
            if(normal) memcpy(normal,n,sizeof n);
            return travelled+distance;
        }
        travelled+=distance+.02f;
        for(int axis=0;axis<3;++axis) from[axis]=hit[axis]+d[axis]*.02f;
        if(travelled>=len) return len;
    }
    return len;
}
static float LimitRepairRoomStep(const float* feet,const float* direction,float step);
static void RoomScaleUpdate(uint8_t* playerEnt, float dt, const Frame& frame) {
    static int nLog = 0; static double logT = 0, movedSum = 0; static int blocked = 0;
    if (freecam::BlocksGameplay() || !int(g_c.roomScale) || Swimming() || dt <= 0 || dt > 0.1f || !frame.headValid) return;
    float off[3]; DWORD tick;fc2vr::tracking::GameBasis request;uint64_t epoch;
    Lock();Put3(off,g_roomLedger.Remaining());request=g_roomLedger.RequestBasis();epoch=g_roomLedger.Epoch();tick=g_rsTick;Unlock();
    if (frame.roomEpoch!=epoch || GetTickCount() - tick > 100 || !xr::HeadCurrent(frame.source)) return;
    if (g_climbWas || controls::VehicleMode() != 0 || controls::PassiveRide() || controls::MountedWeapon()
        || controls::MenuControls() || !controls::LocomotionControls()) return;
    uint8_t* c = PlayerCharComp(playerEnt); if (!c) return;
    float len = sqrtf(off[0] * off[0] + off[1] * off[1]);
    // In relaxed-body mode, turning the head cannot rotate the tight rear
    // movement boundary through a stationary sideways lean.
    const auto leashForward=fc2vr::body_yaw::TorsoForward(frame.bodyHeadingValid,AppliedBodyYaw(),frame.headF);
    const float leash=fc2vr::tracking::RoomScaleLeash(Read3(off),request.Direction(leashForward),
        g_c.roomLeash,g_c.roomBackLeash,g_c.roomSideLeash);
    if (len <= leash || !std::isfinite(len)) return;
    const float want=fminf(len-leash,g_c.roomMaxSpeed*dt);
    float p[3]; if (!CharGetPos(c, p)) return;
    const auto move=fc2vr::tracking::RoomScaleStep({off[0]/len,off[1]/len,0},want,g_c.roomRadius,
        [&](fc2vr::tracking::Vec3 direction,float reach) {
            const float d[]={direction.x,direction.y,0};
            float lowerNormal[3]{},upperNormal[3]{};
            const float lower=RoomScaleFree(p,d,.45f,reach,playerEnt,lowerNormal);
            const float upper=RoomScaleFree(p,d,1.20f,reach,playerEnt,upperNormal);
            return fc2vr::tracking::RoomScaleHit{fminf(lower,upper),Read3(lower<=upper?lowerNormal:upperNormal)};
        });
    float step=std::hypot(move.x,move.y);
    if (step < want - 0.001f) ++blocked;
    if (step < 0.0005f) return;
    const float d[]={move.x/step,move.y/step,0};
    step=LimitRepairRoomStep(p,d,step);
    if(step<.0005f || CurrentRoomScaleEpoch()!=epoch) return;
    float np[3] = { p[0] + d[0] * step, p[1] + d[1] * step, p[2] };
    CharSetPos(c, np);
    float resolved[3];
    if(!CharGetPos(c,resolved)) return;
    const auto moved=fc2vr::tracking::RoomScaleResolvedMove(Read3(p),Read3(resolved));
    if(moved.x==0 && moved.y==0) return;
    InterlockedExchange(&g_roomMovedAt,(LONG)GetTickCount());
    Lock();g_roomLedger.Commit(moved,request,epoch);Unlock();
    movedSum += std::hypot(moved.x,moved.y);
    double now = GetTickCount64() * 1.0;
    if (nLog < 40 && now - logT > 5000.0) { ++nLog; logT = now; LOG("room-scale: body followed the head %.2f m in the last 5 s (head %.2f m from the body, %d steps shortened by walls)", movedSum, len, blocked); movedSum = 0; blocked = 0; }
}

// ---------------------------------------------------------------- snap turning
// One push of the right stick turns the body by SnapTurn degrees at once: the character controller's orientation
// (+0x88 SetOrientation) is turned about the world up axis. If the game puts it back (vehicles, scripted states), the
// turn is done through the gamepad stick instead, steered by the controller's yaw until the angle is reached.
static float AngDiff(float a, float b) {   // a - b wrapped to (-pi, pi]; any finite input (fmod: never loops)
    float d = fmodf(a - b, 6.2831853f); if (!std::isfinite(d)) return 1e9f;
    if (d > 3.14159265f) d -= 6.2831853f; else if (d <= -3.14159265f) d += 6.2831853f; return d;
}
static uint8_t* volatile g_snapChar = nullptr;   // the player's character controller (for the diagnostic hook)
static volatile LONG g_snapWatch = 0;             // frames left to log who sets its orientation after a snap
typedef void (__fastcall *CharSetRot_t)(void* self, void* edx, const float* q);
static CharSetRot_t o_CharSetRot = nullptr;
static void __fastcall Hook_CharSetRot(void* self, void* edx, const float* q) {
    if (self == g_snapChar && g_snapWatch > 0 && q) {
        static uintptr_t seen[8]; static int ns = 0;
        uintptr_t raw = (uintptr_t)__builtin_return_address(0);
        if (raw < g_base || raw >= g_base + 0x1400000) { o_CharSetRot(self, edx, q); return; }   // not the game (the mod's own call)
        uintptr_t ra = raw - g_base + 0x10000000;
        bool known = false; for (int i = 0; i < ns; ++i) known |= seen[i] == ra;
        if (!known && ns < 8) { seen[ns++] = ra; LOG("snap: the game sets the player's orientation from %08x (yaw %.1f deg)", (unsigned)ra, 2.0f * atan2f(q[2], q[3]) * 57.2958f); }
    }
    o_CharSetRot(self, edx, q);
}
// diagnostic: where does the game keep the player's heading? A stick turn's memory before/after is compared for
// floats that changed by the turn angle (radians or degrees) and unit pairs (direction vectors, quaternion z/w)
// whose angle changed by it (or half of it).
struct SnapRegion { const char* name; uint8_t* p; int n; };
static float g_snapSnap[6][0x800 / 4]; static SnapRegion g_snapReg[6]; static int g_snapNReg = 0; static float g_snapY0 = 0;
static void SnapScanBegin(uint8_t* playerEnt, uint8_t* c, float yaw) {
    g_snapNReg = 0; g_snapY0 = yaw;
    uint8_t* pd = g_pawn ? *(uint8_t**)(g_pawn + 0x10) : nullptr;
    SnapRegion r[6] = { { "pawn", g_pawn, 0x600 }, { "pawndata", pd, 0x800 }, { "charcomp", c, 0x200 }, { "entity", playerEnt, 0x200 },
                        { "char+160", c ? *(uint8_t**)(c + 0x160) : nullptr, 0x400 }, { "char+164", c ? *(uint8_t**)(c + 0x164) : nullptr, 0x400 } };
    for (auto& x : r) {
        if (!x.p || IsBadReadPtr(x.p, x.n)) continue;
        g_snapReg[g_snapNReg] = x; memcpy(g_snapSnap[g_snapNReg], x.p, x.n); ++g_snapNReg;
    }
}
static void SnapScanEnd(float yaw) {
    static int runs = 0; if (runs >= 3) return; ++runs;
    float d = AngDiff(yaw, g_snapY0); int hits = 0;
    LOG("snap scan %d: yaw %.1f -> %.1f deg (turned %.1f)", runs, g_snapY0 * 57.2958f, yaw * 57.2958f, d * 57.2958f);
    for (int ri = 0; ri < g_snapNReg; ++ri) {
        SnapRegion& R = g_snapReg[ri]; if (IsBadReadPtr(R.p, R.n)) continue;
        const float* o = g_snapSnap[ri]; const float* nw = (const float*)R.p; int cnt = R.n / 4;
        for (int k = 0; k < cnt && hits < 40; ++k) {
            float a0 = o[k], a1 = nw[k];
            if (!std::isfinite(a0) || !std::isfinite(a1) || a0 == a1) continue;
            float dd = a1 - a0;
            bool rad = fabsf(AngDiff(dd, d)) < 0.03f || fabsf(AngDiff(dd, -d)) < 0.03f;
            bool deg = fabsf(dd - d * 57.2958f) < 1.5f || fabsf(dd + d * 57.2958f) < 1.5f || fabsf(fabsf(dd) - 360.0f + fabsf(d) * 57.2958f) < 1.5f;
            if ((rad && fabsf(a0) < 7.0f) || deg) { ++hits; LOG("  %s+%03x: %.4f -> %.4f (%s)", R.name, k * 4, a0, a1, rad ? "radians" : "degrees"); }
            if (k + 1 < cnt) {
                float b0 = o[k + 1], b1 = nw[k + 1];
                float l0 = a0 * a0 + b0 * b0, l1 = a1 * a1 + b1 * b1;
                if (std::isfinite(b0) && std::isfinite(b1) && fabsf(l0 - 1) < 0.02f && fabsf(l1 - 1) < 0.02f) {
                    float ang = AngDiff(atan2f(b1, a1), atan2f(b0, a0));
                    bool full = fabsf(fabsf(ang) - fabsf(d)) < 0.03f, half = fabsf(fabsf(ang) - fabsf(d) * 0.5f) < 0.02f;
                    if ((full || half) && fabsf(ang) > 0.05f) { ++hits; LOG("  %s+%03x/+%03x: (%.3f %.3f) -> (%.3f %.3f) pair turned %.1f deg%s", R.name, k * 4, k * 4 + 4, a0, b0, a1, b1, ang * 57.2958f, half ? " (half: quaternion)" : ""); }
                }
            }
        }
    }
    LOG("snap scan %d: %d candidates", runs, hits);
}
static void SnapUpdate(uint8_t* playerEnt, float dt) {
    static int verify = 0, fails = 0, queued = 0; static float target = 0, burstT = 0; static bool burst = false; static int nLog = 0;
    if(controls::MortarControls() && MortarPlantRequested()) {
        controls::SetSnapStick(0); controls::TakeSnap(); burst=false; verify=queued=0;
        return;
    }
    float deg = controls::SnapDegrees();
    uint8_t* c = PlayerCharComp(playerEnt);
    g_snapChar = c;
    if (g_snapWatch > 0) InterlockedDecrement(&g_snapWatch);
    if (deg < 0.5f && c) {   // v224 smooth turning faster than the game's own: the extra yaw each frame, as the snap turn does
        float ex = controls::TurnExtra();
        if (ex != 0.0f && dt > 0 && dt < 0.1f) {
            float a = -ex * 2.618f * dt;   // the game's full-stick rate ~150 deg/s; stick right turns the yaw down
            float q[4]; CharGetRot(c, q);
            float h = 0.5f * a, zs = sinf(h), zc = cosf(h);
            float n[4] = { zc * q[0] - zs * q[1], zc * q[1] + zs * q[0], zc * q[2] + zs * q[3], zc * q[3] - zs * q[2] };
            CharSetRot(c, n);
            uint8_t* pd = g_pawn ? *(uint8_t**)(g_pawn + 0x10) : nullptr;
            if (pd && !IsBadWritePtr(pd + 0x180, 0x194)) {
                static const int offs[3] = { 0x180, 0x18C, 0x310 };
                for (int o : offs) { float* v = (float*)(pd + o); if (std::isfinite(*v) && fabsf(*v) < 7.0f) *v = AngDiff(*v + a, 0.0f); }
            }
        }
    }
    if (deg < 0.5f || !c) { controls::SetSnapStick(0); burst = false; verify = 0; queued = 0; controls::TakeSnap(); return; }
    float q[4]; CharGetRot(c, q);
    float yaw = 2.0f * atan2f(q[2], q[3]);
    queued += controls::TakeSnap();
    if (queued > 2) queued = 2; if (queued < -2) queued = -2;
    if (verify > 0 && --verify == 0) {
        float off = AngDiff(yaw, target);
        if (fabsf(off) > 0.17f) {   // put back by the game: let the game turn it
            ++fails; burst = true; burstT = 0;
            if (nLog++ < 20) LOG("snap: orientation not kept (%.0f deg off) - turning through the stick%s", off * 57.2958f, fails >= 3 ? " (from now on)" : "");
        } else { fails = 0; if (nLog++ < 6) LOG("snap: turned to %.1f deg", yaw * 57.2958f); }
    }
    if (burst) {   // the game turns at full stick until the angle is reached (no easing: below ~0.4 the stick is in its dead zone)
        float rem = AngDiff(target, yaw); burstT += dt;
        static float remPrev = 0; bool crossed = burstT > dt * 1.5f && remPrev * rem < 0;
        remPrev = rem;
        if (fabsf(rem) < 0.05f || crossed || burstT > 1.0f) {
            burst = false; controls::SetSnapStick(0);
            if (nLog++ < 30) LOG("snap: stick turn done (%.1f deg left, %.2f s)", rem * 57.2958f, burstT);
        } else controls::SetSnapStick(rem < 0 ? 1.0f : -1.0f);   // stick right turns the yaw down
        return;
    }
    if (verify > 0 || !queued) return;
    int r = queued > 0 ? 1 : -1; queued -= r;
    float a = -(float)r * deg * 0.0174533f;
    target = yaw + a;
    if (fails >= 3) { burst = true; burstT = 0; return; }
    float h = 0.5f * a, zs = sinf(h), zc = cosf(h);   // world Z rotation, applied first: qz * q
    float n[4] = { zc * q[0] - zs * q[1], zc * q[1] + zs * q[0], zc * q[2] + zs * q[3], zc * q[3] - zs * q[2] };
    CharSetRot(c, n);
    // the game's own heading (radians, found by a memory scan): pawn data +0x180 / +0x18C (DesiredData +0x40/+0x4C)
    // and +0x310 (EffectiveData +0x40); the controller's orientation follows them
    uint8_t* pd = g_pawn ? *(uint8_t**)(g_pawn + 0x10) : nullptr;
    if (pd && !IsBadWritePtr(pd + 0x180, 0x194)) {
        static const int offs[3] = { 0x180, 0x18C, 0x310 };
        for (int o : offs) {
            float* v = (float*)(pd + o);
            if (std::isfinite(*v) && fabsf(*v) < 7.0f) *v = AngDiff(*v + a, 0.0f);   // turned and wrapped to (-pi, pi]
        }
    }
    InterlockedExchange(&g_snapWatch, 4);
    verify = 3;
}

// ---------------------------------------------------------------- v234: clock under the map
// The map in the hand is the map gadget's own entity: strategy (*(*(gadget+0x24)+8)) -> [[+0x38]+8]+0xC. Its graphic
// (0x104E2CC0, type 0x10FDF1AC; world matrix +0x170) has four corner bones whose name ids the strategy keeps at
// +0xB8 UpLeft, +0xBC UpRight, +0xC0 DownLeft, +0xC4 DownRight (skeleton = graphic vt+0x78; bones [skel+0x20], count
// [skel+0x2C], stride 0xA0, id +0, translation +0x80, model space). Published in the reference frame each frame.
static float g_clkP[3], g_clkW[3], g_clkH[3]; static DWORD g_clkTick = 0;
static uint8_t* g_gpsGfx = nullptr; static DWORD g_gpsTick = 0;
static float g_clkRel[9]; static bool g_clkRelOk = false; static uint8_t* g_clkGfx = nullptr; static float g_clkModel[4][3]; static DWORD g_clkModelTick = 0;   // v234: P, W, H in the left controller's aim frame (R, U, B), same game frame
struct MapGripPlane {
    fc2vr::presentation::Matrix reflection{};
    const uint8_t* owner=nullptr;
    DWORD tick=0;
    fc2vr::tracking::Vec3 lowerLeft{},width{},height{};
};
static MapGripPlane mapGrip[2]; // g_cs; native attachment offset and screen plane in wrist space
static MapGripPlane MapScreenPlane(uint8_t* entity,int wrist,fc2vr::tracking::Vec3 centre,
                                  fc2vr::tracking::Vec3 width,fc2vr::tracking::Vec3 height={}) {
    using namespace fc2vr::tracking;
    using namespace fc2vr::presentation;
    if(!entity || IsBadReadPtr(entity+0x78,4)) return {};
    auto* attachment=*(uint8_t**)(entity+0x78);
    if(!attachment || IsBadReadPtr(attachment,0xC0) || *(int*)(attachment+0x1C)!=wrist) return {};
    auto* handle=*(uint8_t**)(attachment+0x18);
    if(!handle || IsBadReadPtr(handle+12,4) || *(uint8_t**)(handle+12)!=g_playerEntR) return {};
    M4 offset;memcpy(offset.m,attachment+0x80,64);
    float centreInWrist[3],widthInWrist[3],p[3],v[3];Put3(p,centre);Put3(v,width);
    XformPt(offset,p,centreInWrist);XformDir(offset,v,widthInWrist);
    const auto c=Read3(centreInWrist),w=Read3(widthInWrist);
    const float length=std::sqrt(DotProduct(w,w));
    if(!detail::Finite(c) || !std::isfinite(length) || length<.01f || DotProduct(c,c)>1.f) return {};
    float h[3],heightInWrist[3];Put3(h,height);XformDir(offset,h,heightInWrist);
    const auto edgeHeight=Read3(heightInWrist);
    const auto lowerLeft=Subtract(c,Scale(Add(w,edgeHeight),.5f));
    return {GripReflection(c,Scale(w,1.f/length)),g_playerEntR,GetTickCount(),lowerLeft,w,edgeHeight};
}

static void ApplyPaperMapGrip(const uint8_t* skel,Bone* bones,int n,M4* world,const Frame& f) {
    using namespace fc2vr::presentation;
    struct Pose {
        const uint8_t* skeleton=nullptr;
        const Bone* bones=nullptr;
        const uint8_t* player=nullptr;
        int count=0,wrist=-1;
        int fingers[15]{};
        FingerPose grip{};
        bool ready=false;
    };
    static Pose pose;
    if(!f.map || f.phone || controls::MonocularOut() || controls::VehicleMode()
        || controls::LoadingControls() || controls::MenuControls()) {
        pose.ready=false;
        return;
    }
    if(!f.leftValid)return;
    const auto* player=g_playerEntR;
    const int wrist=g_slot[20];
    if(!pose.ready || pose.skeleton!=skel || pose.bones!=bones || pose.count!=n
        || pose.player!=player || pose.wrist!=wrist) {
        pose.ready=false;
        if(!controls::LocalMapControls())return;
        Lock(); const auto paper=mapGrip[0]; Unlock();
        if(!player || paper.owner!=player || GetTickCount()-paper.tick>=200
            || !MatchPlayerFingers(bones,n,wrist,0,pose.fingers))return;
        M4 inverse;
        if(!Inv(MountBone(bones[wrist]),inverse))return;
        FingerPose native;
        for(unsigned i=0;i<native.size();++i) {
            const auto local=Mul(MountBone(bones[pose.fingers[i]]),inverse);
            memcpy(native[i].data(),local.m,64);
        }
        if(!PaperMapGrip(native,paper.lowerLeft,paper.width,paper.height,pose.grip))return;
        pose.skeleton=skel;pose.bones=bones;pose.player=player;pose.count=n;pose.wrist=wrist;
        pose.ready=true;
        LOG("paper map: held left edge grip set on %d finger bones",int(pose.grip.size()));
    }
    // The final tracked wrist also carries the map attachment. Commit the
    // same local joints after the locomotion and free-hand pose passes.
    for(unsigned i=0;i<pose.grip.size();++i) {
        M4 local;memcpy(local.m,pose.grip[i].data(),64);
        world[pose.fingers[i]]=Mul(local,world[wrist]);
    }
}
static void ClearMapPanels() {
    // Only the game owner writes these ticks. Most frames have no map out.
    if(!g_clkTick && !g_clkModelTick && !g_gpsTick) return;
    Lock();
    mapGrip[0]=mapGrip[1]={};
    g_gpsGfx=g_clkGfx=nullptr;
    g_clkTick=g_clkModelTick=g_gpsTick=0;
    g_clkRelOk=false;
    Unlock();
}
static uint8_t* EquippedGadgetStrategy(uint8_t* pd) {
    if (!pd || IsBadReadPtr(pd+0x4F4,4)) return nullptr;
    const auto inventory=*(uint8_t**)(pd+0x4F4);
    if(!inventory || IsBadReadPtr(inventory,0x24)) return nullptr;
    typedef uint8_t* (__fastcall *Get_t)(void* inv, void* edx);
    uint8_t* g = ((Get_t)A(0x10129E20))(pd + 0x4F0, nullptr);
    uint8_t* u = g && !IsBadReadPtr(g + 0x24, 4) ? *(uint8_t**)(g + 0x24) : nullptr;
    return u && !IsBadReadPtr(u + 8, 4) ? *(uint8_t**)(u + 8) : nullptr;
}
static void ObservePhone(uint8_t* strategy,const uint8_t* player) {
    const bool equipped=LocalGadget(strategy,g_phoneStrategyType,player,0x4C)!=nullptr;
    controls::SetNativePhone(equipped);
    if(g_c.phoneDiag) {
        // Reflected native fields Ringing and Playing. Both are clear during
        // pickup and put-away, so the handset itself owns that whole interval.
        const int phase=equipped ? 1 | (strategy[0x48] ? 2 : 0) | (strategy[0x4A] ? 4 : 0) : 0;
        static int previous=-1;
        if(phase!=previous) {
            LOG("phone: local handset equipped=%d ringing=%d playing=%d",equipped,(phase&2)!=0,(phase&4)!=0);
            previous=phase;
        }
    }
}
static void MapClockUpdate(const Frame& f, uint8_t* pd, const std::function<void(const float*, float*)>& toRef) {
    // The GPS handle and corner bones belong only to the local paper map.
    if (!controls::MapOpen()) {ClearMapPanels();return;}
    // Inventory actions earlier in this tick may have replaced the gadget.
    uint8_t* st=EquippedGadgetStrategy(pd);
    uint8_t* gd = LocalMapGadget(st,g_mapStrategyType,g_playerEntR);
    if (!gd || IsBadReadPtr(gd + 8, 4)) {ClearMapPanels();return;}
    uint8_t* h = *(uint8_t**)(gd + 8); if (!h || IsBadReadPtr(h + 0xC, 4)) return;
    uint8_t* ent = *(uint8_t**)(h + 0xC); if (!ent) return;
    typedef uint8_t* (__fastcall *Comp_t)(void* ent, void* edx, const void* type);
    if (!*(uint32_t*)A(0x10FDF194)) return;
    uint8_t* gpsEntity=nullptr;
    {   // v234: the GPS (strategy +0x108 CompassEntity handle -> +0xC entity) for the health panel under it
        uint8_t* gg = nullptr;
        if (!IsBadReadPtr(st + 0x108, 4)) { uint8_t* hg = *(uint8_t**)(st + 0x108);
            if (hg && !IsBadReadPtr(hg + 0xC, 4)) { gpsEntity = *(uint8_t**)(hg + 0xC); if (gpsEntity) gg = ((Comp_t)A(0x104E2CC0))(gpsEntity, nullptr, (const void*)A(0x10FDF1AC)); } }
        Lock(); g_gpsGfx = gg && !IsBadReadPtr(gg + 0x170, 64) ? gg : nullptr; g_gpsTick = GetTickCount(); Unlock();
    }
    uint8_t* gfx = ((Comp_t)A(0x104E2CC0))(ent, nullptr, (const void*)A(0x10FDF1AC));
    if (!gfx || IsBadReadPtr(gfx + 0x170, 64)) return;
    typedef uint8_t* (__fastcall *Sk_t)(void* g, void* edx);
    uint8_t* sk = ((Sk_t)(*(void***)gfx)[0x78 / 4])(gfx, nullptr);
    if (!sk || IsBadReadPtr(sk + 0x20, 0x10)) return;
    uint8_t* bones = *(uint8_t**)(sk + 0x20); int n = *(int*)(sk + 0x2C);
    if (!bones || n <= 0 || n > 256 || IsBadReadPtr(bones, n * 0xA0)) return;
    auto bonePos = [&](uint32_t id, float out[3]) { for (int i = 0; i < n; ++i) if (*(uint32_t*)(bones + i * 0xA0) == id) { memcpy(out, bones + i * 0xA0 + 0x80, 12); return true; } return false; };
    float ul[3], dl[3], dr[3];
    if (!bonePos(*(uint32_t*)(st + 0xB8), ul) || !bonePos(*(uint32_t*)(st + 0xC0), dl) || !bonePos(*(uint32_t*)(st + 0xC4), dr)) {
        static int nl = 0; if (nl++ < 3) LOG("map clock: map corner bones not found (%d bones)", n); return; }
    if(!controls::MonocularOut() && controls::LocalMapControls() && !controls::VehicleMode()) {
        using namespace fc2vr::tracking;
        const auto paper=MapScreenPlane(ent,g_slot[20],Scale(Add(Read3(ul),Read3(dr)),.5f),
            Subtract(Read3(dr),Read3(dl)),Subtract(Read3(ul),Read3(dl)));
        MapGripPlane gps;
        auto* gg=f.leftHanded ? GpsGfx() : nullptr;
        if(gg && gpsEntity) {
            auto* gpsSk=((Sk_t)(*(void***)gg)[0x78/4])(gg,nullptr);
            if(gpsSk && !IsBadReadPtr(gpsSk+0x20,16) && *(int*)(gpsSk+0x2C)==9) {
                auto* b=*(Bone**)(gpsSk+0x20);
                // Opposite display corners and the horizontal axis of the native GPS screen.
                if(b && !IsBadReadPtr(b,9*sizeof(Bone)) && b[4].hash==0x782d8707 && b[6].hash==0xf07e307d)
                    gps=MapScreenPlane(gpsEntity,g_slot[12],Scale(Add(Read3(b[4].model+12),Read3(b[6].model+12)),.5f),Read3(b[4].model));
            }
        }
        Lock();mapGrip[0]=paper;mapGrip[1]=gps;Unlock();
    }
    const float* M = (const float*)(gfx + 0x170);
    auto toW = [&](const float* m, float* w) { for (int k = 0; k < 3; ++k) w[k] = m[0] * M[k] + m[1] * M[4 + k] + m[2] * M[8 + k] + M[12 + k]; };
    float mid[3], top[3], right[3]; for (int k = 0; k < 3; ++k) { mid[k] = (dl[k] + dr[k]) * 0.5f; top[k] = mid[k] + (ul[k] - dl[k]); right[k] = dr[k]; }
    Lock(); g_clkGfx = gfx; memcpy(g_clkModel[0], mid, 12); memcpy(g_clkModel[1], top, 12); memcpy(g_clkModel[2], dl, 12); memcpy(g_clkModel[3], dr, 12); g_clkModelTick = GetTickCount(); Unlock();   // v234: drawn from the render thread
    float wm[3], wt[3], wr[3], wl[3]; toW(mid, wm); toW(top, wt); toW(right, wr); toW(dl, wl);
    float rm[3], rt[3], rr[3], rl[3]; toRef(wm, rm); toRef(wt, rt); toRef(wr, rr); toRef(wl, rl);
    Lock(); for (int k = 0; k < 3; ++k) { g_clkP[k] = rm[k]; g_clkW[k] = rr[k] - rl[k]; g_clkH[k] = rt[k] - rm[k]; } g_clkTick = GetTickCount();
    // relative to the left controller in the same game frame: drawn from the current controller pose, the clock stays
    // on the map while you move (the map's world position and the drawn view are a frame or two apart)
    g_clkRelOk = f.leftValid;
    if (f.leftValid) { const float* ax[3] = { f.laimR, f.laimU, f.laimB }; float d[3] = { rm[0] - f.lgripO[0], rm[1] - f.lgripO[1], rm[2] - f.lgripO[2] };
        for (int a = 0; a < 3; ++a) { g_clkRel[a] = Dot3(d, ax[a]); g_clkRel[3 + a] = Dot3(g_clkW, ax[a]); g_clkRel[6 + a] = Dot3(g_clkH, ax[a]); } }
    Unlock();
    static bool once = false; if (!once) { once = true; float w = sqrtf(Dot3(g_clkW, g_clkW)), hh = sqrtf(Dot3(g_clkH, g_clkH)); LOG("map clock: map %.2f x %.2f (reference units)", w, hh); }
}
// v234: the map's graphic and its bottom-middle / top-middle / bottom-left / bottom-right points in model space
bool MapClockModel(uint8_t*& gfx, float pts[4][3]) { if (!g_csInit) return false; Lock(); bool ok = g_clkGfx && g_clkModelTick && GetTickCount() - g_clkModelTick < 200; gfx = g_clkGfx; memcpy(pts, g_clkModel, sizeof g_clkModel); Unlock(); return ok; }
uint8_t* GpsGfx() { if (!g_csInit) return nullptr; Lock(); uint8_t* g = g_gpsTick && GetTickCount() - g_gpsTick < 200 ? g_gpsGfx : nullptr; Unlock(); return g; }   // v234
bool MapClockHand(float rel[9]) { if (!g_csInit) return false; Lock(); bool ok = g_clkRelOk && g_clkTick && GetTickCount() - g_clkTick < 200; memcpy(rel, g_clkRel, 36); Unlock(); return ok; }
bool MapClock(float p[3], float w[3], float h[3]) {
    if (!g_csInit) return false; Lock(); bool ok = g_clkTick && GetTickCount() - g_clkTick < 200; memcpy(p, g_clkP, 12); memcpy(w, g_clkW, 12); memcpy(h, g_clkH, 12); Unlock(); return ok; }
// the game's time of day: environment manager [0x10FE4174] +0x260, seconds since midnight
bool GameTimeOfDay(int& hh, int& mm) {
    uint8_t* env = *(uint8_t**)A(0x10FE4174); if (!env || IsBadReadPtr(env + 0x260, 4)) return false;
    float t = *(float*)(env + 0x260); if (!(t >= 0.0f && t < 86400.5f)) return false;
    int s = (int)t; hh = (s / 3600) % 24; mm = (s % 3600) / 60; return true;
}
// ---------------------------------------------------------------- safehouse watch (sleep): the right stick sets the time
// CGadgetUseWatchStrategy update (0x1072DFD0, thiscall this, float dt): in its time-setting mode (+0x80 == 1) the
// time hand turns by the input axis at +0x68 (written by the input listener from A / D); the right stick writes it.
typedef void (__fastcall *WatchUpd_t)(void* self, void* edx, float dt);
static WatchUpd_t o_WatchUpd = nullptr;
static void __fastcall Hook_WatchUpd(void* self, void* edx, float dt) {
    uint8_t* s = (uint8_t*)self;
    static bool wrote = false; static int nLog = 0;
    if(freecam::BlocksGameplay()) {
        if(wrote) {*(float*)(s+0x68)=0;wrote=false;}
        o_WatchUpd(self,edx,dt);return;
    }
    if (*(int*)(s + 0x80) == 1) {
        controls::SetWatchActive();
        float sx = xr::Hand(1).stick.x;
        if (fabsf(sx) > 0.3f) { *(float*)(s + 0x68) = (sx > 0 ? 1.0f : -1.0f) * g_c.watchStickSign; wrote = true; if (nLog < 4 && !nLog++) LOG("watch: right stick sets the time"); }
        else if (wrote) { *(float*)(s + 0x68) = 0; wrote = false; }
    }
    o_WatchUpd(self, edx, dt);
}

// ---- throwing arc (grip + trigger of a hand): the arc follows the controller, the throw lands where it ends.
// CGadgetUseThrowStrategy::ComputeThrowParams 0x101AA3A0 (thiscall strategy, ctx; [ctx+0x10] = thrower's pawn data)
// writes the launch position (+0xA4) and velocity (+0xB0, world m/s) that Launch (0x101AB870) then gives the
// projectile; fThrowStrength at +0x64. After it runs, a pending player throw replaces both.
static const float kThrowG = 9.82f;
static float g_arcRef[64][3], g_arcNrmRef[3]; static int g_arcN = 0; static bool g_arcLand = false, g_arcOk = false;
static float g_arcPos[3], g_arcVel[3]; static bool g_arcValid = false;
static fc2vr::authority::Stamp g_arcSource; static int g_arcHand = -1;
static bool g_throwPend = false; static float g_pendPos[3], g_pendVel[3]; static DWORD g_pendT = 0;
static fc2vr::authority::Stamp g_pendingSource; static int g_pendingHand = -1; static uint8_t* g_pendingPd = nullptr;
static float g_throwStrength = 0;   // learned from the game at the first throw
static uint8_t* g_throwPd = nullptr;
static bool g_pendingPhysical=false;
static float g_pendingSpin[3]{};
#include "arms_throwable.inl"
typedef void (__fastcall *ThrowCalc_t)(void* strat, void* edx, void* ctx);
static ThrowCalc_t o_ThrowCalc = nullptr;
static void __fastcall Hook_ThrowCalc(void* strat, void* edx, void* ctx) {
    native_throw::RestoreLaunchSize((uint8_t*)strat);
    o_ThrowCalc(strat, edx, ctx);
    uint8_t* st = (uint8_t*)strat;
    uint8_t* pd = ctx && !IsBadReadPtr(ctx, 0x14) ? *(uint8_t**)((uint8_t*)ctx + 0x10) : nullptr;
    if (!st || !pd || pd != g_throwPd) return;
    controls::ThrowComputed(); // this callback is inside the native Launch routine
    float str = *(float*)(st + 0x64);
    if (str > 0.5f && str < 200.0f && fabsf(str - g_throwStrength) > 0.01f) { g_throwStrength = str; LOG("throw: the game's throw strength is %.1f m/s", str); }
    float pos[3],vel[3]; fc2vr::authority::Stamp source; int hand;
    Lock(); const bool pending = g_throwPend && pd == g_pendingPd && GetTickCount()-g_pendT < 3000;
    source = g_pendingSource; hand = g_pendingHand; memcpy(pos,g_pendPos,12); memcpy(vel,g_pendVel,12); g_throwPend = false; Unlock();
    if (pending && xr::AcceptedInputCurrent(source,hand)) {
        float* gp = (float*)(st + 0xA4); float* gv = (float*)(st + 0xB0);
        LOG("throw: %s launch from %.2f %.2f %.2f vel %.2f %.2f %.2f (game: from %.2f %.2f %.2f vel %.2f %.2f %.2f)",
            g_pendingPhysical?"physical":"arc",pos[0],pos[1],pos[2],vel[0],vel[1],vel[2],gp[0],gp[1],gp[2],gv[0],gv[1],gv[2]);
        memcpy(gp,pos,12); memcpy(gv,vel,12);
        if(g_pendingPhysical && native_throw::lease.strategy==st && native_throw::Entity(native_throw::lease.object)) {
            M4 inverse;const M4 world=native_throw::Read(native_throw::lease.object->ent+0x30);
            if(Inv(world,inverse)) {
                // Native Launch rotates this local angular velocity through the
                // projectile orientation before passing it to Havok.
                float spin[3];for(int k=0;k<3;++k)spin[k]=g_pendingSpin[0]*inverse.m[0][k]+g_pendingSpin[1]*inverse.m[1][k]+g_pendingSpin[2]*inverse.m[2][k];
                memcpy(st+0xBC,spin,12);
            }
            native_throw::Clear(false); // the native projectile now owns itself
        }
    }
}

// ---- test helper: grenades / molotovs to the maximum. Throwables are CGadget items in the inventory pack
// ([[pd+0x4F0+4]+4] = {item**, count}); 0x1018FD00 (thiscall item) -> CGadget* or 0; AddAmmo 0x10149EC0 (thiscall g, n)
// caps at the gadget's max. Missing ones are spawned (0x109FAFF0 cdecl(&id, archetype)) and given to the player
// (0x109F9460 cdecl(id)), as the game's script functions SpawnWeapon / AddGadget do.
static volatile LONG g_giveThrow = 0;
void RequestGiveThrowables() { InterlockedExchange(&g_giveThrow, 1); }
static int FillGadgets(uint8_t* pd, bool* haveGren, bool* haveMolo) {
    uint8_t* inner = *(uint8_t**)(pd + 0x4F0 + 4);
    if (!inner || IsBadReadPtr(inner, 0x30)) return 0;
    struct Pack { void** items; uint32_t count; };
    Pack* pk = (Pack*)(inner + 4);
    if (!pk->items || pk->count > 256 || IsBadReadPtr(pk->items, pk->count * 4)) return 0;
    typedef void* (__fastcall *ToGadget_t)(void* item, void* edx);
    typedef int (__fastcall *AddAmmo_t)(void* g, void* edx, int n);
    typedef int (__fastcall *GetInt_t)(void* g, void* edx);
    int n = 0;
    for (uint32_t i = 0; i < pk->count; ++i) {
        void* it = pk->items[i]; if (!it || IsBadReadPtr(it, 0x10)) continue;
        void* g = ((ToGadget_t)A(0x1018FD00))(it, nullptr);
        if (!g || IsBadReadPtr(g, 0x28)) continue;
        // name of the gadget's entity: [[g+8]+0xC] -> entity, std::string at +0x14 (MSVC: inline buffer if cap < 16)
        char name[64] = "?";
        uint8_t* h = *(uint8_t**)((uint8_t*)g + 8);
        uint8_t* ent = h && !IsBadReadPtr(h, 0x10) ? *(uint8_t**)(h + 0xC) : nullptr;
        if (ent && !IsBadReadPtr(ent + 0x14, 0x1C)) {
            uint32_t len = *(uint32_t*)(ent + 0x14 + 0x10), cap = *(uint32_t*)(ent + 0x14 + 0x14);
            const char* str = cap < 16 ? (const char*)(ent + 0x14) : *(const char**)(ent + 0x14);
            if (len < 63 && str && !IsBadReadPtr(str, len)) { memcpy(name, str, len); name[len] = 0; }
        }
        int before = ((GetInt_t)A(0x101496C0))(g, nullptr);
        int added = ((AddAmmo_t)A(0x10149EC0))(g, nullptr, 999);
        int maxA = ((GetInt_t)A(0x10149E30))(g, nullptr);
        LOG("throwables: gadget %s: %d -> %d (max %d)", name, before, before + added, maxA);
        if (strstr(name, "olotov") || strstr(name, "OLOTOV")) { if (haveMolo) *haveMolo = true; }
        else if (haveGren) *haveGren = true;
        ++n;
    }
    return n;
}
static void GiveThrowables(uint8_t* pd) {
    if (!pd) return;
    bool gren = false, molo = false;
    int n = FillGadgets(pd, &gren, &molo);
    typedef void* (__cdecl *Spawn_t)(uint64_t* out, const char* arch);
    typedef void (__cdecl *AddGadget_t)(uint64_t id);
    const char* want[2] = { gren ? nullptr : "gadgets.Grenades.M67", molo ? nullptr : "gadgets.Grenades.Molotov" };
    bool added = false;
    for (const char* a : want) {
        if (!a) continue;
        uint64_t id = 0;
        ((Spawn_t)A(0x109FAFF0))(&id, a);
        LOG("throwables: spawned %s -> id %08x%08x", a, (unsigned)(id >> 32), (unsigned)id);
        if (id == 0 || id == ~0ull || (uint32_t)id == 0xFFFFFFFFu) continue;
        ((AddGadget_t)A(0x109F9460))(id);
        added = true;
    }
    if (added) n = FillGadgets(pd, nullptr, nullptr);
    typedef void* (__fastcall *Q_t)(void* inv);
    typedef bool (__fastcall *Cycle_t)(void* inv);
    if (!((Q_t)A(0x10129EC0))(pd + 0x4F0)) ((Cycle_t)A(0x10129F10))(pd + 0x4F0);
    LOG("throwables: %d gadget(s), throwable ready %d", n, ((Q_t)A(0x10129EC0))(pd + 0x4F0) != nullptr);
}
// Only the selected throwable getter owns the gadget type conversion. Do not
// walk inventory entries or invoke a weapon virtual method on a gadget.
static uint8_t* SelectedThrowable(uint8_t* pd,int& kind,int& ammo) {
    kind=0;ammo=-1;
    if(!pd || controls::LoadingControls() || !controls::NormalControls() || controls::MapOpen() || controls::PhoneOut() || IsBadReadPtr(pd+0x4F4,4))return nullptr;
    auto inner=*(uint8_t**)(pd+0x4F4);
    if(!inner || IsBadReadPtr(inner,0x30))return nullptr;
    auto pack=*(uint8_t**)(inner+4);
    if(!pack || IsBadReadPtr(pack,8))return nullptr;
    const auto count=*(unsigned*)(pack+4);auto items=*(void***)(pack);
    if(!items || count>256 || IsBadReadPtr(items,count*sizeof(void*)))return nullptr;
    using Query=uint8_t* (__fastcall*)(void*,void*);
    auto gadget=((Query)A(0x10129EC0))(pd+0x4F0,nullptr);
    if(!gadget || IsBadReadPtr(gadget,0x28))return nullptr;
    auto props=*(uint8_t**)(gadget+0x24);
    // Native CGadget::GetAmmo (GOG 10148C40 / Steam 101496C0).
    if(!props || IsBadReadPtr(props,0x80))return nullptr;
    const int available=*reinterpret_cast<const int*>(props+0x7C);
    if(available<=0)return nullptr;
    auto handle=*(uint8_t**)(gadget+8);
    auto entity=handle && !IsBadReadPtr(handle,16)?*(uint8_t**)(handle+12):nullptr;
    if(!entity || IsBadReadPtr(entity,0x2C))return nullptr;
    const auto length=*(unsigned*)(entity+0x24),capacity=*(unsigned*)(entity+0x28);
    auto name=capacity<16?(const char*)(entity+0x14):*(const char**)(entity+0x14);
    if(!name || !length || length>128 || IsBadReadPtr(name,length))return nullptr;
    char text[129]{};memcpy(text,name,length);
    kind=strstr(text,"olotov") || strstr(text,"OLOTOV")?2:1;
    ammo=available;
    return gadget;
}
template <class TW, class TR>
static void ThrowArcUpdate(const Frame& f, uint8_t* pd, TW toWorld, TR toRef) {
    g_throwPd = pd;
    if (InterlockedExchange(&g_giveThrow, 0)) GiveThrowables(pd);
    const int hand = controls::ThrowAimHand();
    static int lastHand = 1; if (hand >= 0) lastHand = hand;
    const bool release = controls::TakeThrowRelease() != 0;
    int kind=0,count=-1;auto throwable=SelectedThrowable(pd,kind,count);
    unsigned busy=0;for(int h=0;h<2;++h)if(g_held[h].active || g_npc[h].on || g_climb[h].on)busy|=1u<<h;
    controls::PublishThrowable((uintptr_t)throwable,kind,busy,count);
    fc2vr::throwing::Release physical;
    if(controls::TakePhysicalThrow(physical) && throwable && physical.item==(uintptr_t)throwable
        && xr::InputCurrent(physical.source,physical.hand) && !controls::VehicleMode() && !controls::PassiveRide()) {
        const auto r=f.inputReference.Position(physical.position);
        const auto v=f.inputReference.Direction(fc2vr::throwing::AssistedVelocity(physical.velocity,g_c.throwScale));
        const auto world=f.game.Position({r.x*f.worldScale,r.y*f.worldScale,r.z*f.worldScale});
        const auto velocity=f.game.Direction({v.x*f.worldScale,v.y*f.worldScale,v.z*f.worldScale});
        const auto spin=f.game.Direction(f.inputReference.Direction(physical.spin));
        float start[3]{world.x,world.y,world.z},head[3]{},hit[3]{},normal[3]{};
        toWorld(f.headO,head,true);float dir[3]{start[0]-head[0],start[1]-head[1],start[2]-head[2]};
        const float distance=std::sqrt(Dot3(dir,dir));
        // Prevent throwing through a nearby wall by clipping the release point
        // to the native world collision ray. No projectile/physics surrogate.
        if(distance>.05f) {
            for(float& x:dir)x/=distance;
            if(GroundRayEx(head,dir,distance,hit,normal,nullptr,0x5BF,g_playerEntR))for(int k=0;k<3;++k)start[k]=hit[k]-dir[k]*.04f;
            Lock();memcpy(g_pendPos,start,12);g_pendVel[0]=velocity.x;g_pendVel[1]=velocity.y;g_pendVel[2]=velocity.z;
            g_pendT=GetTickCount();g_throwPend=true;g_pendingSource=physical.source;g_pendingHand=physical.hand;g_pendingPd=pd;g_pendingPhysical=true;Unlock();
            g_pendingSpin[0]=spin.x;g_pendingSpin[1]=spin.y;g_pendingSpin[2]=spin.z;
            if(native_throw::Current(throwable,f)){native_throw::lease.pending=true;native_throw::lease.releaseTime=g_pendT;}
            controls::FireThrow();LOG("throw-149: physical release hand=%d speed=%.2f",physical.hand,std::sqrt(velocity.x*velocity.x+velocity.y*velocity.y+velocity.z*velocity.z));
        }
    }
    native_throw::Update(f,throwable,kind);
    if (release) {
        const bool tracked = g_arcHand == 1 ? f.handValid : g_arcHand == 0 ? f.leftValid : false;
        if (g_arcValid && throwable && tracked && xr::InputCurrent(g_arcSource,g_arcHand)) {
            Lock(); memcpy(g_pendPos,g_arcPos,12); memcpy(g_pendVel,g_arcVel,12); g_pendT = GetTickCount(); g_throwPend = true;
            g_pendingSource = g_arcSource; g_pendingHand = g_arcHand; g_pendingPd = pd; g_pendingPhysical=false; Unlock();
            controls::FireThrow();
            xr::Haptic(lastHand, 0.6f, 0.08f);
            LOG("throw: released - throwing along the arc");
        } else LOG("throw: released without %s", throwable ? "an arc" : "a grenade or molotov");
    }
    int n = 0; bool land = false; float nrm[3] = { 0, 0, 1 };
    g_arcValid = false;
    const bool valid = hand == 1 ? f.handValid : hand == 0 ? f.leftValid : false;
    if (hand >= 0 && valid) {
        float o[3], b[3], d[3];
        toWorld(hand ? f.aimO : f.laimO, o, true); toWorld(hand ? f.aimB : f.laimB, b, false);
        for (int k = 0; k < 3; ++k) d[k] = -b[k];
        Normalize(d);
        const float speed = (g_c.throwSpeed > 0.5f ? g_c.throwSpeed : g_throwStrength > 0.5f ? g_throwStrength : 15.0f) * sqrtf(fmaxf(0.1f, g_c.throwRange));
        float v[3] = { d[0] * speed, d[1] * speed, d[2] * speed };
        memcpy(g_arcPos,o,12); memcpy(g_arcVel,v,12); g_arcValid = true; g_arcSource = f.source; g_arcHand = hand;
        float p[3]; memcpy(p, o, 12); float pv[3]; memcpy(pv, v, 12);
        float pts[64][3]; memcpy(pts[n++], p, 12);
        const float dt = 1.0f / 20.0f;
        for (int i = 1; i <= 100 && n < 64; ++i) {   // up to 5 s of flight
            float q[3] = { p[0] + pv[0] * dt, p[1] + pv[1] * dt, p[2] + pv[2] * dt - 0.5f * kThrowG * dt * dt };
            pv[2] -= kThrowG * dt;
            float seg[3] = { q[0] - p[0], q[1] - p[1], q[2] - p[2] }; float len = sqrtf(Dot3(seg, seg));
            if (i > 2 && len > 1e-4f) {   // skip the first ~0.1 s (the player's own body)
                float dn[3] = { seg[0] / len, seg[1] / len, seg[2] / len }, hit[3], hn[3];
                if (GroundRayEx(p, dn, len, hit, hn, nullptr)) { memcpy(pts[n++], hit, 12); memcpy(nrm, hn, 12); land = true; break; }
            }
            memcpy(p, q, 12);
            if (i % 2 == 0 || i == 100) memcpy(pts[n++], p, 12);
        }
        float ref[64][3]; for (int i = 0; i < n; ++i) toRef(pts[i], ref[i]);
        float nr[3]; Put3(nr, f.game.ReferenceDirection(Read3(nrm)));
        Lock(); memcpy(g_arcRef, ref, sizeof(float) * 3 * n); g_arcN = n; g_arcLand = land; memcpy(g_arcNrmRef, nr, 12); g_arcOk = throwable != nullptr; Unlock();
        static int lg = 0; if (lg < 3 && land) { ++lg; LOG("throw: arc lands %.1f m away (%d points, speed %.1f)", Dist(pts[n - 1], o), n, speed); }
    } else { Lock(); g_arcN = 0; Unlock(); }
}
int GetThrowArc(float (*pts)[3], int maxPts, bool& land, float normal[3], bool& ok) {
    if (!g_csInit) return 0;
    Lock(); int n = g_arcN < maxPts ? g_arcN : maxPts; memcpy(pts, g_arcRef, sizeof(float) * 3 * n); land = g_arcLand; memcpy(normal, g_arcNrmRef, 12); ok = g_arcOk; Unlock();
    return n;
}

// ---- contact pushes: a moving hand (or the gun / machete in it) shoves loose objects and bodies it touches. Points
// along the hand (and the weapon's line) are tested against nearby dynamic bodies; a body the hand moves into gets the
// hand's speed along that direction (lighter objects fully, heavy ones less). Corpse ragdoll parts are pushed the same way.
static bool RepairContactTarget(const Handle* handle);
template <class TW>
static void ContactPush(const Frame& f, uint8_t* playerEnt, TW toWorld, void* weapon, const fc2vr::BladePush& bladePush) {
    static double lastLog = 0;
    for (int hnd = 0; hnd < 2; ++hnd) {
        bool valid = hnd ? f.handValid : f.leftValid;
        if (!valid || g_held[hnd].active || g_npc[hnd].on || g_climb[hnd].on) continue;
        float hp[3], hb[3]; toWorld(hnd ? f.gripO : f.lgripO, hp, true); toWorld(hnd ? f.aimB : f.laimB, hb, false);
        // contact points: the hand, and along the held weapon (right hand: the shot line; machete: the hand's forward)
        float pts[4][3]; int np = 0; memcpy(pts[np++], hp, 12);
        bool armed = hnd == 1 && weapon;
        bool cutting=armed && bladePush.valid;
        bool machete=armed && (cutting || controls::MacheteEquipped());
        if(cutting){
            for(int k=1;k<=3;k++)bladePush.point(pts[np++],k/3.f*fc2vr::BladePush::pushFraction(g_c.bladeLen));
        } else if (armed) {
            float d[3] = { -hb[0], -hb[1], -hb[2] }; Normalize(d);
            float len = machete ? g_c.bladeLen*fc2vr::BladePush::pushFraction(g_c.bladeLen) : g_c.pushWeaponLen;
            for (int k = 1; k <= 3; ++k) { for (int j = 0; j < 3; ++j) pts[np][j] = hp[j] + d[j] * len * k / 3.0f; ++np; }
        }
        float previous[4][3]{};
        float elapsed=0;
        if(hnd==1){
            static float last[4][3]{};
            static double timestamp=0;
            static void* owner=nullptr;
            static bool usedFit=false;
            double now=NowSec();
            if(machete && owner==weapon && usedFit==cutting){
                elapsed=float(now-timestamp);
                memcpy(previous,last,sizeof last);
            }
            owner=machete?weapon:nullptr;usedFit=cutting;timestamp=now;
            if(machete)memcpy(last,pts,sizeof last);
        }
        float hv[3]; if (!HistVel(g_hist[hnd], 0.05, hv)) continue;
        float sp = sqrtf(Dot3(hv, hv)); if (sp < g_c.pushMinSpeed) continue;
        float n[3] = { hv[0] / sp, hv[1] / sp, hv[2] / sp };
        for (int pi = 0; pi < np; ++pi) {
            Handle* hs[24]; int nh = OverlapHandles(pts[pi], 0.25f, hs, 24, 0xFFFFFFFFu);
            for (int i = 0; i < nh; ++i) {
                uint8_t* ent = hs[i]->ent;
                bool dup = false; for (int j = 0; j < i; ++j) if (hs[j]->ent == ent) dup = true;
                if (!ent || ent == playerEnt || dup || HandHoldsEntity(ent)) continue;
                if(RepairContactTarget(hs[i])) continue;
                // loose objects
                Rigid rg;
                if (GetRigid(ent, rg) && RigidDynamic(rg) && rg.box && BoxDist(rg, pts[pi]) < g_c.pushRadius) {
                    if(pi==0 && PickupComponent(ent)) continue;
                    float pushDir[3]={n[0],n[1],n[2]},pushSpeed=sp;
                    if(machete){
                        float center[3];
                        for(int j=0;j<3;j++)center[j]=(rg.bmin[j]+rg.bmax[j])*.5f;
                        bool matched=false;
                        auto sameSurface=[&](const float* start,const float* dir,float length,float* normal){
                            float surface[3]; uint32_t key=0xffffffffu;
                            if(!GroundRayEx(start,dir,length,surface,normal,&key,0x5BB,playerEnt,nullptr,nullptr,11)
                                || key==0xffffffffu || !(Dist(surface,start)<=length+.0001f))return false;
                            Handle* match=HitEntity(key);
                            matched=match && match->ent==ent;
                            HandleRelease(match);
                            return matched;
                        };
                        pushSpeed=fc2vr::BladePush::pressure(pts[pi],previous[pi],elapsed,hp,center,hv,pushDir,sameSurface);
                        int state=pushSpeed>0?2:matched?1:0;
                        static double lastContact[3]{};
                        double time=NowSec();
                        if(time-lastContact[state]>.35){
                            lastContact[state]=time;
                            DLOG("push sample=%d fit=%d surface=%d inward=%.3f box_mm=%.1f mass=%.1f",pi,int(cutting),int(matched),pushSpeed,1000.f*BoxDist(rg,pts[pi]),rg.mass);
                        }
                        if(!(pushSpeed>0))continue;
                    }
                    // Preserve loose-object collisions, with less added velocity during a chop.
                    const float factor=cutting?bladePush.scale:1.f;
                    float k = fminf(1.0f, g_c.pushMass / fmaxf(1.0f, rg.mass));
                    for (int b = 0; b < rg.n; ++b) {
                        uint8_t* rb = rg.rb[b]; const float* bv = (float*)(rb + 0x1A0);
                        float along = Dot3(bv, pushDir), want = pushSpeed * g_c.pushScale * k * factor;
                        if (along < want) { float v[3] = { bv[0] + pushDir[0] * (want - along), bv[1] + pushDir[1] * (want - along), bv[2] + pushDir[2] * (want - along) }; RbSetVel(rb, v, false); }
                    }
                    if (NowSec() - lastLog > 0.5) { lastLog = NowSec(); LOG("push: %s %s shoved an object (%.1f kg) at %.1f m/s scale=%.2f", hnd ? "right" : "left", pi ? "weapon" : "hand", rg.mass, pushSpeed * g_c.pushScale * k * factor,factor); }
                    continue;
                }
                // bodies (ragdolls that are in the world: corpses, knocked-down NPCs)
                typedef uint8_t* (__fastcall *CharPhys_t)(void* ent, void* edx);
                uint8_t* comp = ((CharPhys_t)A(0x1007F3E0))(ent, nullptr);
                uint8_t** bb; int c;
                if (comp && *(uintptr_t*)comp == A(0x10E72FE0) && NpcDriver(comp) == 1 && RagBodies(comp, &bb, &c)) {
                    for (int b = 0; b < c; ++b) {
                        uint8_t* rb = bb[b]; if (!rb || IsBadReadPtr(rb, 0x1C0)) continue;
                        if (Dist((float*)(rb + 0x110), pts[pi]) > g_c.pushRadius + 0.12f) continue;
                        const float* bv = (float*)(rb + 0x1A0);
                        float along = Dot3(bv, n), want = sp * g_c.pushScale;
                        if (along < want) { float v[3] = { bv[0] + n[0] * (want - along), bv[1] + n[1] * (want - along), bv[2] + n[2] * (want - along) }; RbSetVel(rb, v, false); }
                    }
                }
            }
            for (int i = 0; i < nh; ++i) HandleRelease(hs[i]);
        }
    }
}

// ---- machete: a real swing of the blade into an NPC lands the game's own machete hit. The weapon's
// CWeaponFireMeleeStrategy ([[weapon+0x24]+0x54], vtbl 0x10E21DE0) supports an explicit target (as its network
// replay does): 0x1014EEA0 builds the target descriptor (thiscall desc, bone -1, id lo, id hi, &target pos,
// &origin offset from the attacker, flag; ret 0x18), 0x1012F130 (thiscall weapon, desc, 0; ret 8) sets it,
// DoMeleeHit 0x101550F0 (fastcall strategy) runs the stock hit - 1.5 m ray, damage stim, blood - and 0x1012E9D0
// (fastcall weapon) clears the target again.
#include "arms_tree_probe.inl"
#include "arms_foliage_bend.inl"
#include "arms_blade_trees.inl"
struct MeleeHitLog { uint8_t* ent; double t; };
static MeleeHitLog g_meleeRecent[8];
static unsigned g_notebookMotionGeneration=0;
template <class TW>
static void MacheteSwing(const Frame& f, uint8_t* playerEnt, TW toWorld, void* weapon, fc2vr::BladePush& bladePush) {
    if (!controls::WeaponGripAllowsAttack() || !int(g_c.macheteHits) || !weapon || !f.handValid || !controls::MacheteEquipped() || !playerEnt) return;
    uint8_t* w = (uint8_t*)weapon;
    if (IsBadReadPtr(w + 0x24, 4)) return;
    uint8_t* a = *(uint8_t**)(w + 0x24);
    uint8_t* strat = a && !IsBadReadPtr(a + 0x54, 4) ? *(uint8_t**)(a + 0x54) : nullptr;
    if (!strat || IsBadReadPtr(strat, 0x40) || *(uintptr_t*)strat != A(0x10E21DE0)) {
        static int lg = 0; if (lg < 3) { ++lg; LOG("machete: weapon %p has no melee strategy (%p)", weapon, (void*)strat); }
        return;
    }
    // blade: from the hand along the controller's pointing direction
    float hp[3], hb[3]; toWorld(f.gripO, hp, true); toWorld(f.aimB, hb, false);
    float d[3] = { -hb[0], -hb[1], -hb[2] }; Normalize(d);
    float tip[3] = { hp[0] + d[0] * g_c.bladeLen, hp[1] + d[1] * g_c.bladeLen, hp[2] + d[2] * g_c.bladeLen };
    static float prevTip[3], prevRel[3]; static bool havePrev = false; static double tPrev = 0;
    static unsigned settingsGeneration=0;
    if(settingsGeneration!=g_notebookMotionGeneration) {havePrev=false;settingsGeneration=g_notebookMotionGeneration;}
    double t = NowSec();
    float tipV = 0, relV = 0;
    float body[3]; EntPos(playerEnt, body);
    float rel[3] = { tip[0] - body[0], tip[1] - body[1], tip[2] - body[2] };   // the blade relative to the player (walking doesn't count as a swing)
    if (havePrev && t > tPrev) { tipV = Dist(tip, prevTip) / (float)(t - tPrev); relV = Dist(rel, prevRel) / (float)(t - tPrev); }
    memcpy(prevTip, tip, 12); memcpy(prevRel, rel, 12); havePrev = true; tPrev = t;
    {   // the game's machete swoosh (the two sounds its own attack plays, 2D on channel 15) on a fast swing
        static bool fast = false; static double lastSnd = 0;
        if (g_c.macheteSound && relV >= g_c.macheteSoundSpeed && !fast && t - lastSnd > 0.35) {
            fast = true; lastSnd = t;
            uintptr_t mp = A(0x11648F04); uint8_t* mgr = mp ? *(uint8_t**)mp : nullptr;
            if (mgr && !IsBadReadPtr(mgr, 4)) {
                typedef int (__fastcall *Play2D_t)(void* mgr, void* edx, uint32_t id, int channel, int z, float f);
                Play2D_t play = (Play2D_t)(*(void***)mgr)[0x9C / 4];
                for (uint32_t id : g_c.macheteSnd) if (id) play(mgr, nullptr, id, 15, 0, 0.0f);
                static int nl = 0; if (nl++ < 5) LOG("machete: swing sound at %.1f m/s (blade relative to the body)", relV);
            }
        }
        if (relV < g_c.macheteSoundSpeed * 0.5f) fast = false;
    }
    // The visual blade inherits pitch and yaw from the weapon fit. Roll
    // about the blade itself has no effect on its centre line.
    static fc2vr::BladeContact edge;
    static fc2vr::foliage::CutArc arc;
    static unsigned edgeGeneration=0;
    static double softUntil=0;
    static uintptr_t edgeOwner=0;
    if(edgeGeneration!=g_notebookMotionGeneration || edgeOwner!=uintptr_t(weapon)){
        edge={};arc={};softUntil=0;edgeGeneration=g_notebookMotionGeneration;edgeOwner=uintptr_t(weapon);
    }
    float right[3],up[3],blade[3],end[3],surface[3],incoming[3];
    toWorld(f.aimR,right,false);toWorld(f.aimU,up,false);Normalize(right);Normalize(up);
    XformDir(Mul(RotMat(right,g_c.macheteAngle*.0174533f),RotMat(up,g_c.macheteYaw*.0174533f)),d,blade);
    Normalize(blade);
    for(int j=0;j<3;++j)end[j]=hp[j]+blade[j]*g_c.bladeLen;
    uint32_t bodyKey=0xffffffffu;
    typedef uint8_t* (__fastcall *CharPhys_t)(void* ent, void* edx);
    tree_diag::Poll();
    static fc2vr::treeprobe::Clock scan;
    if(scan.Sample(GetTickCount64()))
        CutBladeTrees(hp,end,hp,end,0,false,body);
    AcquireSRWLockShared(&treeFitLock);
    const TreeFit fit=treeFit;
    ReleaseSRWLockShared(&treeFitLock);
    const bool fitted=fit.key==uintptr_t(weapon) && GetTickCount64()-fit.tick<120;
    float treeH[3],treeT[3];
    for(int j=0;j<3;++j){
        treeH[j]=fitted?hp[j]+right[j]*fit.local[0]+up[j]*fit.local[1]-d[j]*fit.local[2]:hp[j];
        treeT[j]=fitted?treeH[j]+g_c.bladeLen*(right[j]*fit.dir[0]+up[j]*fit.dir[1]-d[j]*fit.dir[2]):end[j];
    }
    if(relV>=g_c.macheteSoundSpeed && relV<35.f && edge.last && t>edge.last && t-edge.last<.09)
        softUntil=t+.10;
    bladePush.set(treeH,treeT,t<softUntil);
    // Keep the same visible blade for foliage and rigid scenery.
    bool treeImpact=false;
    // Continue only an already registered vegetation stroke. The normal
    // latch and cooldown still guard the rigid-object and initial hit paths.
    if(arc.follow(t,edge.last,edge.latched,edge.fitted==fitted,relV,g_c.macheteSoundSpeed))
        treeImpact=CutBladeTrees(edge.hand,edge.tip,treeH,treeT,relV,fitted,nullptr,&arc);
    const bool scenery=edge.Strike(t,treeH,treeT,relV,g_c.macheteSoundSpeed,g_c.macheteCooldown,
        [&](const float* oldHand,const float* oldTip){
            arc={};arc.until=t+.15;
            treeImpact=CutBladeTrees(oldHand,oldTip,treeH,treeT,relV,fitted,nullptr,&arc);
            // Fast sweeps can cross two stems between frames.
            if(treeImpact && arc.until>0)
                CutBladeTrees(oldHand,oldTip,treeH,treeT,relV,fitted,nullptr,&arc);
            if(!treeImpact)arc={};
            return treeImpact;
        },
        [&](const float* start,const float* finish){
            const float length=Dist(start,finish);
            if(!(length>.002f && length<=1.f))return false;
            for(int j=0;j<3;++j)incoming[j]=(finish[j]-start[j])/length;
            // Bullet collision mask, native melee material/part query flags.
            if(!GroundRayEx(start,incoming,length,surface,nullptr,&bodyKey,0x5bb,playerEnt,nullptr,nullptr,11)
                || bodyKey==0xffffffffu || !(Dist(surface,hp)<=g_c.bladeLen+.18f))return false;
            Handle* handle=HitEntity(bodyKey);
            auto ent=handle?handle->ent:nullptr;
            auto comp=ent?((CharPhys_t)A(0x1007F3E0))(ent,nullptr):nullptr;
            bool character=comp && *(uintptr_t*)comp==A(0x10E72FE0);
            HandleRelease(handle);
            return !character && ent!=playerEnt;
        },fitted);
    if(edge.probes)DLOG("scenery fit=%d casts=%u contact=%d speed=%.2f",int(fitted),edge.probes,int(scenery),relV);
    if(treeImpact){xr::Haptic(1,.55f,.06f);return;}
    if (!scenery && tipV < g_c.macheteSpeed) return;
    // an NPC the blade is in: standing pawns as an upright capsule, bodies by their ragdoll parts
    float mid[3] = { (hp[0] + tip[0]) * 0.5f, (hp[1] + tip[1]) * 0.5f, (hp[2] + tip[2]) * 0.5f };
    Handle* hs[24]; int nh = scenery?0:OverlapHandles(mid, g_c.bladeLen * 0.5f + 0.4f, hs, 24, 0xFFFFFFFFu);
    uint8_t* hitEnt = nullptr; float hitP[3] = { 0, 0, 0 };
    for (int i = 0; i < nh && !hitEnt; ++i) {
        uint8_t* ent = hs[i]->ent;
        if (!ent || ent == playerEnt) continue;
        uint8_t* comp = ((CharPhys_t)A(0x1007F3E0))(ent, nullptr);
        if (!comp || *(uintptr_t*)comp != A(0x10E72FE0)) continue;
        bool recent = false; for (auto& r : g_meleeRecent) if (r.ent == ent && t - r.t < g_c.macheteCooldown) recent = true;
        if (recent) continue;
        float ep[3]; EntPos(ent, ep);
        for (int k = 0; k <= 4 && !hitEnt; ++k) {   // points along the blade
            float q[3]; for (int j = 0; j < 3; ++j) q[j] = hp[j] + (tip[j] - hp[j]) * (0.2f + 0.2f * k);
            float z = q[2] < ep[2] ? ep[2] : q[2] > ep[2] + 1.85f ? ep[2] + 1.85f : q[2];
            float dx = q[0] - ep[0], dy = q[1] - ep[1], dz = q[2] - z;
            if (dx * dx + dy * dy + dz * dz < 0.32f * 0.32f) { hitEnt = ent; memcpy(hitP, q, 12); }
        }
    }
    if (hitEnt || scenery) {
        if(scenery)memcpy(hitP,surface,sizeof hitP);
        float pp[3]; EntPos(playerEnt, pp);
        // the hit's ray (1.5 m) starts half a metre before the contact, on the line from the player's chest
        float n[3] = { hitP[0] - pp[0], hitP[1] - pp[1], hitP[2] - (pp[2] + 1.3f) }; Normalize(n);
        float o[3] = { hitP[0] - n[0] * 0.5f, hitP[1] - n[1] * 0.5f, hitP[2] - n[2] * 0.5f };
        // World targets use the native invalid entity ID. Start just outside
        // contact so the stock impact resolves the part, including foliage.
        if(scenery)for(int j=0;j<3;++j)o[j]=hitP[j]-.05f*incoming[j];
        float off[3] = { o[0] - pp[0], o[1] - pp[1], o[2] - pp[2] };
        uint32_t idLo = scenery?~0u:*(uint32_t*)(hitEnt + 8), idHi = scenery?~0u:*(uint32_t*)(hitEnt + 0xC);
        alignas(16) uint8_t desc[0x40] = {};
        alignas(16) float tp[4] = { hitP[0], hitP[1], hitP[2], 0 }, of[4] = { off[0], off[1], off[2], 0 };
        typedef void (__fastcall *Desc_t)(void* desc, void* edx, int bone, uint32_t lo, uint32_t hi, const float* pos, const float* off, int flag);
        typedef void (__fastcall *SetT_t)(void* weapon, void* edx, void* desc, int z);
        typedef void (__fastcall *Hit_t)(void* strat, void* edx);
        typedef void (__fastcall *Clr_t)(void* weapon, void* edx);
        ((Desc_t)A(0x1014EEA0))(desc, nullptr, -1, idLo, idHi, tp, of, 0);
        ((SetT_t)A(0x1012F130))(weapon, nullptr, desc, 0);
        ((Hit_t)A(0x101550F0))(strat, nullptr);
        ((Clr_t)A(0x1012E9D0))(weapon, nullptr);
        if(scenery){
            xr::Haptic(1,.55f,.06f);
            LOG("machete: world strike key=%08x range=%.2f m speed=%.2f threshold=%.2f",bodyKey,Dist(hp,hitP),relV,g_c.macheteSoundSpeed);
            return;
        }
        int slot = 0; double oldest = 1e30; for (int i = 0; i < 8; ++i) if (g_meleeRecent[i].t < oldest) { oldest = g_meleeRecent[i].t; slot = i; }
        g_meleeRecent[slot] = { hitEnt, t };
        xr::Haptic(1, 0.9f, 0.1f);
        LOG("machete: swing hit entity %p at %.1f m/s", (void*)hitEnt, tipV);
    }
    for (int i = 0; i < nh; ++i) HandleRelease(hs[i]);
}
static void CancelNotebookNpcHolds() {
    // Run on the native interaction owner even if this frame has no tracked
    // hands. Disabling the feature is a release, never a throw or shove.
    for(int side=0;side<2;++side) {
        auto& hold=g_npc[side];if(!hold.on) continue;
        SoftenGains(side,hold.comp,false);
        Lock();g_npcDrive[side]=NpcDrive{};Unlock();
        if(hold.living) NpcForceSet(hold.comp,false,NowSec()+.3);
        HandleRelease(hold.h);hold=NpcHold{};
    }
}
#include "arms_notebook.inl"
namespace manual_launcher { static void StowRound(uint8_t* weapon,uint8_t* parent,bool hide); }
#include "arms_stowed.inl"
// GetOutTurret shows the local headless mesh as the actor turns away from
// its first-person look. Hide this one visual owner only during that move.
static Handle* g_turretExitBody=nullptr;
static void RestoreTurretExitBody() {
    if(!g_turretExitBody)return;
    auto* player=g_turretExitBody->ent;
    if(player && !IsBadReadPtr(player,0x74) && !(*(uint32_t*)(player+0x70)&0x100)) {
        stowed::setVisible(player,nullptr,1);
        DLOG("turret exit body: restored local player");
    }
    HandleRelease(g_turretExitBody);g_turretExitBody=nullptr;
}
static void UpdateTurretExitBody(uint8_t* playerHandle) {
    if(!stowed::setVisible)return;
    auto* owner=reinterpret_cast<Handle*>(playerHandle);
    const bool hide=TurretExitTransition() && controls::CinematicControls() && !LoadingTransition()
        && VisualMountTransfer()!=fc2vr::tracking::MountTransfer::Exit
        && !controls::MountedWeapon() && xr::SessionRunning() && owner;
    if(!hide || owner!=g_turretExitBody)RestoreTurretExitBody();
    if(!hide || IsBadReadPtr(owner,sizeof(Handle)) || !owner->ent || IsBadReadPtr(owner->ent,0x74))return;
    if(!(*(uint32_t*)(owner->ent+0x70)&0x100))return;
    if(!g_turretExitBody) {
        ++owner->ref;g_turretExitBody=owner;
        DLOG("turret exit body: hiding local player for climb-down");
    }
    stowed::setVisible(owner->ent,nullptr,0);
}

#include "arms_jam_plan.inl"
namespace no_jam { static void ResumeHeld(); }
static const char* SpawnTestEntity(const fc2vr::weapon_test::TestSpawn& model,uint8_t* pawn);
#include "arms_weapon_test.inl"
static void UpdateStowedWeapons(uint8_t* pd,uint8_t* gfx,uint8_t* skel,bool suppressDraw) {
    stowed::Update(pd,gfx,skel,suppressDraw && GadgetEntity(gfx)==g_playerEntR && TransitionHolsterAllowed());
}
static void TraceTestFireState() {
    if(!g_c.weaponTestingReserve)return;
    static uintptr_t previousWeapon=0;
    static ULONGLONG started=0;
    static int startingClip=-1;
    static bool reported=false;
    static unsigned reports=0;
    const auto weapon=reinterpret_cast<uintptr_t>(g_curWeapon);
    if(!weapon||controls::RightTriggerValue()<=.25f||!WeaponPresentationAllowed()) {
        started=0;
        return;
    }
    if(reports>=40)return;
    const auto now=GetTickCount64();
    if(started&&weapon==previousWeapon&&(reported||now-started<350))return;
    auto read=[](uintptr_t address,void* dst,size_t size) {
        return fc2vr::diagnostics::CopyReadable(address,dst,size)==size;
    };
    fc2vr::weapon_test::State state;
    if(!fc2vr::weapon_test::Read(weapon,read,state))return;
    if(!started||weapon!=previousWeapon) {
        previousWeapon=weapon;started=now;startingClip=state.clip;reported=false;
        return;
    }
    reported=true;
    if(state.clip!=startingClip)return;
    ++reports;
    float origin[3],direction[3],up[3];
    const bool sight=SightFrame(origin,direction,up);
    LOG("weapon-test-165: sustained trigger weapon=%p key=%08x unchanged clip=%d jam=%d condition=%.2f/%.2f sight=%d",
        reinterpret_cast<void*>(weapon),uint32_t(g_typeKey),state.clip,state.jam,state.condition,state.maximum,int(sight));
}
#include "arms_pump_audio.inl"
#include "arms_vehicle_repair.inl"
#include "arms_fan_nitro.inl"
#include "arms_land_lift.inl"
#include "arms_cockpit_wheel.inl"
static void UseWithHand(int hand,bool& usedThisFrame,const GripUseTarget& offer) {
    usedThisFrame=true;
    for(auto& reach:g_climbReach) reach.pending=false;
    if(offer.manualRepair && RequestSelectedRepair(offer.id)) return;
    g_useRequest=true;
    if(g_useCallback) g_useCallback();
    static unsigned reports=0;
    if(reports<80) {
        ++reports;
        LOG("hands: %s grip -> interact, native offer=%016llx seat=%d recentSeat=%d",
            hand?"right":"left",static_cast<unsigned long long>(offer.id),int(offer.vehicleEntry),
            int(offer.RecentVehicle(GetTickCount64())!=offer.NoTarget));
    }
}
static GripUseTarget CurrentHandOffer(uint8_t* player,ULONGLONG now) {
    Lock();const auto offer=g_gripTarget;Unlock();
    return offer.player==player && now-offer.tick<=250 ? offer : GripUseTarget{};
}
static void ResolveFreeGrip(int hand,const Frame& f,const M4& palm,uint8_t* player,bool pressed,bool held,
                            bool canClimb,bool useReady,bool& usedThisFrame) {
    auto& reach=g_climbReach[hand];
    if(usedThisFrame || controls::WeaponSwapAiming()) {reach.pending=false;return;}
    const auto now=GetTickCount64();
    const bool contextUse=!ClimbOwnsHands() && g_c.gripInteract && useReady && !f.map && !f.phone
        && !controls::MapOpen() && !controls::PhoneOut() && controls::InteractionControls();
    GripUseTarget target;
    if(g_gripMonitorInstalled && (canClimb || contextUse)) target=CurrentHandOffer(player,now);
    const bool seatOffered=target.vehicleEntry || target.RecentVehicle(now)!=target.NoTarget;
    const bool allowUse=contextUse && (seatOffered || !PhysicalRepairGripNearHood());
    float contact[3]{};
    const auto action=reach.Step(now,Read3(palm.m[3]),pressed,held,canClimb,allowUse,g_gripMonitorInstalled,
        target,[&]() {
            const auto head=f.game.Position(Read3(f.headO));
            auto contactOffer=target;
            if(!allowUse || (!pressed && reach.useTarget!=target.id && !target.vehicleEntry)) {
                contactOffer.id=target.NoTarget;contactOffer.havePoint=false;
            }
            return ClimbProbe(palm.m[3],palm.m[0],palm.m[2],hand,player,contactOffer,f.headValid?&head.x:nullptr,contact);
        });
    if(action==GripSurface::Climb) {
        auto& hold=g_climb[hand];
        hold.on=true; hold.gen=++g_climbGen;
        memcpy(hold.anchor,contact,sizeof contact); memcpy(hold.now,palm.m[3],sizeof contact);
        // The other hand can still be reaching for the face. Its squeeze now belongs to climbing.
        g_climbReach[1-hand].DisarmUse();
        xr::Haptic(hand,.5f,.05f);
        LOG("climb: %s hand holds on",hand?"right":"left");
    } else if(action==GripSurface::Use) {
        UseWithHand(hand,usedThisFrame,target);
    }
}

static M4 dashboardOnSeat{};
static uintptr_t dashboardSeatGraphics;
static uint64_t dashboardVehicle;
static DWORD dashboardSettled;
static DWORD dashboardTick;
static uint8_t* dashboardGpsGraphics; // g_cs
static void SampleDashboardGps(uint8_t* pawn,uint8_t* pd) {
    if(!gameaddr::Verified())return;
    auto pointer=[](uint8_t* base, unsigned offset)->uint8_t* {
        return base && !IsBadReadPtr(base+offset,4) ? *(uint8_t**)(base+offset) : nullptr;
    };
    uint8_t* gfx=nullptr;
    const auto gpsEnabled=A(0x10FDF194);
    if(controls::VehicleMode()==1 && !controls::LoadingControls() && gpsEnabled && *(uint32_t*)gpsEnabled) {
        auto* entity=pointer(pointer(pointer(pd,0x4F4),0x54),0xC);
        if(entity && !IsBadReadPtr(entity,0xA0))
            gfx=(uint8_t*)GetComp(entity,0x10FDF1AC);
    }
    const auto* vehicle=gfx ? static_cast<const Handle*>(controls::MountedVehicleHandle(pawn)) : nullptr;
    const auto* seat=(const uint8_t*)g_playerGfx;
    const uint64_t id=vehicle && !IsBadReadPtr(vehicle,sizeof *vehicle) ? (uint64_t(vehicle->idHi)<<32)|vehicle->idLo : 0;
    const DWORD now=GetTickCount();
    Lock();
    dashboardGpsGraphics=gfx;
    if(id!=dashboardVehicle || uintptr_t(seat)!=dashboardSeatGraphics) {
        dashboardVehicle=id;
        dashboardSeatGraphics=uintptr_t(seat);
        dashboardSettled=now;
        dashboardTick=0;
    }
    if(id && gfx && seat && now-dashboardSettled>=350) {
        if(!dashboardTick && !IsBadReadPtr(gfx+0x170,64) && !IsBadReadPtr(seat+0x170,64)) {
            M4 gps,root,inverse;
            memcpy(gps.m,gfx+0x170,64);
            memcpy(root.m,seat+0x170,64);
            gps.m[0][3]=gps.m[1][3]=gps.m[2][3]=0; gps.m[3][3]=1;
            root.m[0][3]=root.m[1][3]=root.m[2][3]=0; root.m[3][3]=1;
            const auto delta=fc2vr::tracking::Subtract(Read3(gps.m[3]),Read3(root.m[3]));
            if(fc2vr::tracking::DotProduct(delta,delta)<4 && Inv(root,inverse)) {
                dashboardOnSeat=Mul(gps,inverse);
                dashboardTick=now;
            }
        } else if(dashboardTick)dashboardTick=now;
    }
    Unlock();
}
bool DashboardGpsMatrix(const fc2vr::tracking::BodyPose& seat,float out[16]) {
    if(!g_csInit || !seat.valid)return false;
    Lock();
    const bool ok=seat.graphics==dashboardSeatGraphics && dashboardTick
        && GetTickCount()-dashboardTick<150;
    if(ok) {
        M4 root;
        memcpy(root.m,seat.root.data(),64);
        root.m[0][3]=root.m[1][3]=root.m[2][3]=0; root.m[3][3]=1;
        const M4 gps=Mul(dashboardOnSeat,root);
        memcpy(out,gps.m,64);
    }
    Unlock();
    return ok;
}
static bool MirrorDashboardPad(const Bone* bones,int count,int role,fc2vr::tracking::Vec3& pad);
unsigned DashboardFingertips(const fc2vr::tracking::BodyPose& seat,int hand,
                             fc2vr::tracking::Vec3 (&tips)[2]) {
    if(unsigned(hand)>=2 || !seat.valid || seat.graphics!=uintptr_t(g_playerGfx) || seat.skeleton!=uintptr_t(g_playerSkel))return 0;
    const auto* skeleton=reinterpret_cast<const uint8_t*>(seat.skeleton);
    if(IsBadReadPtr(skeleton+0x20,16))return 0;
    const int count=*(const int*)(skeleton+0x2C);
    const auto* bones=*(const Bone*const*)(skeleton+0x20);
    if(!bones || count<=0 || count>512 || IsBadReadPtr(bones,count*sizeof(Bone)))return 0;

    using namespace fc2vr::tracking;
    const auto& hashes=fc2vr::presentation::PlayerFingerHashes;
    constexpr int distal[]={14,2};
    const bool mirrored=fc2vr::handedness::LeftHanded();
    const auto& m=seat.root;
    unsigned valid=0;
    for(int i=0;i<count && valid!=3;++i) {
        const int parent=bones[i].parent;
        if(parent<0 || parent>=count)continue;
        for(unsigned tip=0;tip<std::size(distal);++tip) {
            if((valid&(1u<<tip)) || bones[i].hash!=hashes[distal[tip]][hand]
               || bones[parent].hash!=hashes[distal[tip]-1][hand]) continue;
            const Vec3 joint=Read3(bones[i].model+12);
            Vec3 local=Add(joint,Scale(Subtract(joint,Read3(bones[parent].model+12)),.45f));
            if(mirrored && !MirrorDashboardPad(bones,count,hand,local)) continue;
            const Vec3 point{local.x*m[0]+local.y*m[4]+local.z*m[8]+m[12],
                             local.x*m[1]+local.y*m[5]+local.z*m[9]+m[13],
                             local.x*m[2]+local.y*m[6]+local.z*m[10]+m[14]};
            if(std::isfinite(point.x) && std::isfinite(point.y) && std::isfinite(point.z)) {
                tips[tip]=point;
                valid|=1u<<tip;
            }
        }
    }
    return valid;
}
static void HandInteract(uint8_t* pawn, uint8_t* pd) {
    static bool blockedBefore=false;
    const bool blocked=freecam::BlocksGameplay();
    if(blocked!=blockedBefore) {++g_notebookMotionGeneration;blockedBefore=blocked;}
    if(blocked) {
        // Keep the official calibration/mounted lifecycle observable even
        // while gameplay gestures are captured. Ordinary posing stays native.
        Handle* player=*(Handle**)(pawn+8);
        uint8_t* playerEnt=player?player->ent:nullptr;
        SampleMountSupport(pawn,pd,playerEnt);
        PlaceFitRoomPlayer(playerEnt);
        TickFitHolster(playerEnt);
        // Capture prevents new actions, but it must not prevent a fresh idle
        // observation. Publish BEFORE clearing transient gestures so a queued
        // use/climb cannot disappear from the entry safety decision.
        PublishFreecamReadiness();
        // Pausing a gesture must not turn its travelled distance into a throw,
        // shove or machete strike on return. Existing owners are never retired.
        for(int hand=0;hand<2;++hand) {g_hist[hand].n=0;g_gripPrev[hand]=true;g_climbReach[hand].pending=false;}
        g_useRequest=false;g_useHeadTick=0;g_emptyGripAt.store(0,std::memory_order_relaxed);
        Lock();g_gripTarget={};g_fixtureHands={};
        for(auto& drive:g_npcDrive)drive={};
        g_roomLedger.Request({}, {},g_roomLedger.Total(),g_roomLedger.Epoch(),false);
        g_shotValid=false;g_rayTick=g_scopeTick=0;Unlock();
        return;
    }
    struct ReadinessAtExit {
        ~ReadinessAtExit() {if(freecam::Enabled()) PublishFreecamReadiness();}
    } readiness;
    SampleDashboardGps(pawn,pd);
    ConsumeNotebookArms();
    InterlockedIncrement(&g_jamEpoch);
    const LONG gripSetting=InterlockedExchange(&g_notebookGripRequest,-1);
    if(gripSetting>=0) {
        g_c.gripInteract=gripSetting!=0;
        for(auto& gate:g_notebookGripRearm) gate.Changed();
        for(auto& reach:g_climbReach) reach.pending=false;
        g_useRequest=false;
        controls::CancelPendingUse();
        // This setting owns only the empty-grip use fallback. Do not reset the
        // shared grip history, release objects/NPCs, or interrupt a climb.
        LOG("notebook arms: empty-grip interaction %d; awaiting released grips",g_c.gripInteract);
    }
    // Equipment tracking must also run with physical grabbing disabled or before the first VR frame.
    ReadEquippedWeapon(pd);
    if(VisualMountTransfer()==fc2vr::tracking::MountTransfer::Exit && !controls::CinematicControls()) {
        const auto elapsed=GetTickCount64()-g_mountExitAt;
        const bool released=g_mountExitWeapon ? EquippedWeapon().owner!=g_mountExitWeapon : elapsed>=450;
        if(elapsed>=40 && released) g_mountExitUntil=0;
    }
    no_jam::bypassManual.store(no_jam::Unlimited(),std::memory_order_relaxed);
    no_jam::ResumeHeld();
    no_jam::RefillHeld();
    ied::Depth(g_iedStrategy);
    weapon_testing::Tick(pawn);
    ObserveJamCue();
    PumpFeedback();
    Handle* player = *(Handle**)(pawn + 8);
    uint8_t* playerEnt = player ? player->ent : nullptr;
    foliage_bend::publish(playerEnt ? player : nullptr);
    SampleMountSupport(pawn,pd,playerEnt);
    SampleMountedSightPoint(playerEnt);
    PlaceFitRoomPlayer(playerEnt);
    TickFitHolster(playerEnt);
    if(g_phoneStrategyType) ObservePhone(controls::LoadingControls() ? nullptr : EquippedGadgetStrategy(pd),playerEnt);
    Frame f; Lock(); f = g_frame; Unlock();
    const bool climbControls=controls::LocomotionControls() && !f.map && !f.phone
        && !controls::MapOpen() && !controls::PhoneOut() && !controls::VehicleMode() && !controls::MountedWeapon();
    const bool canClimb=g_c.climbing && g_c.handGrab && climbControls;
    if((controls::WeaponTestMenuActive() || !canClimb || !f.valid || !g_camBoneSeq || !xr::InputCurrent()) && ClimbOwnsHands()) {
        for(auto& hold:g_climb) hold.on=false;
        for(auto& reach:g_climbReach) reach.pending=false;
        ClimbUpdate(playerEnt,f,0,false);
        InterlockedExchange(&g_climbActive,0);
    }
    if(controls::WeaponTestMenuActive())return;
    if (!f.valid || g_camBoneSeq == 0) {for(auto& reach:g_climbReach) reach.pending=false;native_throw::Clear(true);return;}
    f.game=f.gameplay; // physics/interaction ownership never follows presentation cancellation
    if (!xr::InputCurrent()) {
        if(xr::InputPublicationPaused()) {
            for(auto& history:g_hist) history.n=0;
            for(auto& reach:g_climbReach) reach.pending=false;
            return;
        }
        controls::CancelPendingInput(true);
    }
    // Keep presentation fallback out of gameplay, including when render publication stops.
    f.handValid = f.handValid && (f.handSynth || (f.handAuthority && xr::InputCurrent(f.source,1)));
    f.leftValid = f.leftValid && (f.leftSynth || (f.leftAuthority && xr::InputCurrent(f.source,0)));   // v234: a held two-handed grip survives the left controller's tracking dropouts
    f.headValid = f.headValid && f.headAuthority && xr::HeadCurrent(f.source);
    static fc2vr::authority::Stamp previousInput;
    for (int hnd = 0; hnd < 2; ++hnd) {
        if (previousInput.generation != f.source.generation || previousInput.handGeneration[hnd] != f.source.handGeneration[hnd]) {
            // A short dropout can occur entirely between game ticks. Cancel old
            // holds/history once even if the newest sample is tracked again.
            if (hnd) { if (!f.handSynth) f.handValid = false; } else if (!f.leftSynth) f.leftValid = false;
            g_hist[hnd].n = 0; g_gripPrev[hnd] = true;
            Lock(); g_npcDrive[hnd] = NpcDrive{}; Unlock();
        }
    }
    previousInput = f.source;
    const float drop=f.worldScale>0 ? f.inputReference.heightOffset-f.headO[1]/f.worldScale : 0;
    controls::ApplyPhysicalCrouch(pawn,pd,f.headValid && g_c.roomScale && !Swimming()
        && !ClimbOwnsHands() && !g_fitRoomSpawn.load() && !f.fittingHands,drop);
    f.twoHand = f.twoHand && f.handValid && f.leftValid;
    Lock(); g_frameUsage.haveInteraction = true; g_frameUsage.interactionSequence = f.frameSequence;
    ++g_frameUsage.interactionCalls; g_frameUsage.interactionThread = GetCurrentThreadId(); Unlock();
    auto toWorld = [&](const float* ref, float* o, bool point) { Put3(o, point ? f.game.Position(Read3(ref)) : f.game.Direction(Read3(ref))); };
    if (f.headValid) {   // v234: head ray for the game's interaction target (UseFromHead)
        float o[3], d[3]; toWorld(f.headO, o, true); toWorld(f.headF, d, false);
        float l = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        if (l > 1e-4f) { for (float& x : d) x /= l; memcpy(g_useHeadO, o, 12); memcpy(g_useHeadD, d, 12); g_useHeadTick = GetTickCount64(); }
        if (f.handValid) toWorld(f.gripO, g_useHand, true);
    }
    ReloadInputTick();
    void* graphicsWeapon=g_curWeapon;
    {   // the held weapon's graphic component, as the projectile code finds it (entity -> component 0x104E2CC0 with
        // the type id at 0x10FDF1AC; muzzle bones are read from it with 0x1051D2F0, world matrix at +0x170)
        uint8_t* gfx = nullptr; uint8_t* sk = nullptr;
        void* w = g_curWeapon;
        uint8_t* wh = w && !IsBadReadPtr((uint8_t*)w + 8, 4) ? *(uint8_t**)((uint8_t*)w + 8) : nullptr;
        uint8_t* went = wh && !IsBadReadPtr(wh, 16) ? *(uint8_t**)(wh + 12) : nullptr;
        if (went && *(uint32_t*)A(0x10FDF194) != 0) {
            typedef uint8_t* (__fastcall *Comp_t)(void* ent, void* edx, const void* type);
            gfx = ((Comp_t)A(0x104E2CC0))(went, nullptr, (const void*)A(0x10FDF1AC));
            if (gfx && !IsBadReadPtr(gfx, 0x1B0)) { typedef uint8_t* (__fastcall *Sk_t)(void* g, void* edx); sk = ((Sk_t)(*(void***)gfx)[0x78 / 4])(gfx, nullptr); }
            else gfx = nullptr;
        }
        if (gfx != g_wGfx) { int sn = sk && !IsBadReadPtr(sk + 0x2C, 4) ? *(int*)(sk + 0x2C) : -1; LOG("arms: held weapon graphic %p, skeleton %p (%d bones)", gfx, sk, sn); }
        g_wGfx = gfx; g_wSkel = sk;
        WorldBodyOcclusion(gfx,sk,"weapon");
        HeldWeaponGfx(nullptr);   // game thread, each frame
        CallerReport();
    }
    void* weapon = g_curWeapon;
    {   // v209: the weapon's hold key, from its model: bone count, bone name hashes and bone lengths (5 cm steps). The HUD
        // reticle id was shared by most guns (one saved hold for a rifle, a pistol and a sniper rifle) and lags a weapon
        // change by seconds; the inventory slot wasn't found. The model is the weapon's own and is there at once.
        static void* kw = nullptr; static ULONGLONG since = 0;
        ULONGLONG tk = GetTickCount64();
        if (weapon != kw) { kw = weapon; since = tk; g_typeKey = 0; }
        // The shipped Ithaca rig has an exact hash/parent signature. Recognize
        // it on redraw before its jam clip can move the root for 300 ms.
        if(weapon && !g_typeKey && g_wSkel && !IsBadReadPtr(g_wSkel+0x20,16)) {
            const int n=*(int*)(g_wSkel+0x2C);auto bones=*(Bone**)(g_wSkel+0x20);
            if(n>=7 && n<=12 && weapon==graphicsWeapon && bones && !IsBadReadPtr(bones,n*sizeof(Bone))) {
                const auto launcher=fc2vr::launchers::Model(bones,n);
                if(launcher==fc2vr::launchers::Rig::Gustaf)g_typeKey=fc2vr::launchers::GustafHoldKey;
                else if(launcher==fc2vr::launchers::Rig::MGL)g_typeKey=fc2vr::launchers::MglHoldKey;
                else if(g_jamSupported && fc2vr::weapons::IsIthacaRig(bones,n))g_typeKey=fc2vr::weapons::IthacaWeaponKey;
                else g_typeKey=PistolRigKey(bones,n);
                if(!g_typeKey)g_typeKey=RifleReloadRig(bones,n).key;
                if(!g_typeKey && (n==8 || n==9)) {
                    using namespace fc2vr::special_reload;
                    const auto* rig=Match(bones,n);
                    if(rig && rig->kind==Kind::Dart)g_typeKey=DartHoldKey;
                    else if(rig && rig->kind==Kind::Flame)g_typeKey=FlameHoldKey;
                }
                if(g_typeKey)LOG("arms: weapon %p hold key %08x matched its shipped rig (%d bones)",weapon,(uint32_t)g_typeKey,n);
            }
        }
        if (weapon && !g_typeKey && tk - since > 300 && !ReloadActive()) {
            uint8_t* sk = g_wSkel; int nb = (sk && !IsBadReadPtr(sk + 0x2C, 4)) ? *(int*)(sk + 0x2C) : 0;
            Bone* bb = (sk && nb > 0 && nb <= 64) ? *(Bone**)(sk + 0x20) : nullptr;
            if (bb && !IsBadReadPtr(bb, nb * sizeof(Bone))) {
                uint32_t k = 2166136261u ^ (uint32_t)nb;
                char lens[160]; int lo = 0;
                for (int i = 0; i < nb; ++i) {
                    const float* L = bb[i].local; float len = sqrtf(L[12] * L[12] + L[13] * L[13] + L[14] * L[14]);
                    uint32_t q = (i == 0 || bb[i].parent < 0) ? 0u : (uint32_t)lroundf(len * 20.0f);   // 5 cm steps (the root's offset animates: left out)
                    k = (k ^ bb[i].hash) * 16777619u; k = (k ^ q) * 16777619u;
                    if (lo < 140) lo += snprintf(lens + lo, sizeof lens - lo, "%s%.2f", i ? " " : "", len);
                }
                if (!k || k == 0xFFFFFFFFu) k = 0x5EA70001u;
                g_typeKey = k;
                LOG("arms: weapon %p hold key %08x (%d bones, lengths %s)", weapon, k, nb, lens);
            }
        }
        if (!weapon) g_typeKey = 0;
    }
    AttachWatch();
    if(g_typeKey==Mp5Key && g_c.manualRifleReload
        && stowed::RestoreHeldVisibility(HeldEnt(),g_playerEntR,g_slot[12],
            WeaponAttachmentAllowed() && controls::WeaponGripAllowsAttack())) {
        static int restored=0;
        if(restored++<12)LOG("reload-191: restored the held MP5 visibility flag");
    }
    MonoWatch(); FlashTick();
    {
        const bool matched=weapon && weapon==graphicsWeapon && g_wGfx && g_wSkel;
        Lock(); g_diagnosticWeapon={(uintptr_t)weapon,matched ? (uint32_t)g_typeKey : 0,QpcSec()*1000}; Unlock();
        if (matched) CaptureRig('W',g_wSkel,g_wGfx,0);
    }
    controls::SetRightHandFree(weapon == nullptr);
    static double tPrev = 0; double tNow = NowSec(); float dt = tPrev > 0 ? (float)(tNow - tPrev) : 0.016f; tPrev = tNow;
    if (dt <= 0.0f || dt > 0.1f) dt = 0.016f;
    if(barge_hatch::watching.load()) UpdateBargePose(playerEnt);
    if(g_c.handGrab)UpdateFalls(dt);
    const bool repairing=g_c.handGrab && TickVehicleRepair(pawn,playerEnt,f,weapon);
    // free left grip + tap right-stick click: weapon away (the game's holster lock, as for climbing) / back; selecting a weapon brings it back too
    if (!repairing) {
        const int chosen=controls::TakeWeaponSelect();
        const bool sel=chosen!=0;
        bool tog=controls::TakeHolsterToggle()!=0;
        const auto holdIntent=fc2vr::holsters::Intent(controls::WeaponHoldIntent());
        // The optional utility chord cannot override continuous hold ownership.
        if(holdIntent!=fc2vr::holsters::Intent::Disabled) tog=false;
        if(sel || tog) g_transitionDrawGuard={}; // selection can dismiss the map before normal controls resume
        if (controls::VehicleMode() == 0 && playerEnt && g_c.climbHolster) {
            if (tog && !g_userHolster && !g_climbWas) { HolsterLock(playerEnt, true); g_userHolster = true; LOG("hands: weapon put away (free left grip + tap right-stick click)"); }
            else if ((tog || sel) && g_userHolster) { g_userHolster = false; if (!g_climbWas) HolsterLock(playerEnt, false, tog); LOG("hands: weapon back (%s)", tog ? "free left grip + tap right-stick click" : "weapon selected"); }
            else if (tog && !g_userHolster && g_climbWas) LOG("hands: weapon is already away while climbing");
        }
        // the game's holster lock flag (inventory): also set without the mod - a game saved with the weapon put away
        // comes back with it set, and then neither a weapon nor the map / GPS / phone can come out
        bool gameLocked = false;
        if (g_pawn) {
            uint8_t* inv = *(uint8_t**)(g_pawn + 0x10) + 0x4F0;
            uint8_t* fl = !IsBadReadPtr(inv + 4, 4) ? *(uint8_t**)(inv + 4) : nullptr;
            gameLocked = fl && !IsBadReadPtr(fl + 0x50, 1) && fl[0x50] != 0;
        }
        const bool foreignLock = gameLocked && !g_climbHolstered && !g_climbWas;
        if ((sel || tog) && foreignLock && g_c.climbHolster && playerEnt && controls::VehicleMode() == 0) {   // a weapon chosen: the stale lock goes
            g_climbHolstered = true; HolsterLock(playerEnt, false, tog); g_userHolster = false; LOG("hands: the game had the weapon locked away (not set by the mod) - unlocked for the weapon");
        }
        // the map button with the weapon away: lift the holster lock (without drawing the weapon) so the map / GPS
        // (diamond tracker) or the phone can come out; once the game's normal controls are back, lock it again.
        // A lock the mod didn't set is lifted for good (the game draws the weapon again when the map goes away).
        bool& lifted=g_holsterMapLifted;double& liftT=g_holsterMapLiftTime;
        if (controls::TakeMapLift() && !g_climbWas && playerEnt) {
            if ((g_userHolster || g_holdHolster) && g_climbHolstered) { HolsterLock(playerEnt, false, false); lifted = true; liftT = tNow; LOG("hands: holster lock lifted for the map / phone"); }
            else if (foreignLock && g_c.climbHolster) { g_climbHolstered = true; HolsterLock(playerEnt, false, false); LOG("hands: the game had the weapon locked away (not set by the mod, e.g. from a saved game) - lock lifted for the map"); }
        }
        // A real call can stay on default controls from pickup through its last line.
        // Keep the lock lifted until the local handset has actually been put away.
        bool& seenMap=g_holsterMapSeen;double& mapGoneT=g_holsterMapGoneTime;
        if (lifted) {
            if (controls::MapControls() || controls::PhoneOut()) { seenMap = true; mapGoneT = tNow; }
            // Normal controls plus the confirmed closed map/phone are the
            // ownership boundary. Waiting here lets native Draw run for 1.5 s.
            const bool onFoot=controls::NormalControls() || controls::WalkingBriefing();
            bool done = fc2vr::pistol::MapLiftFinished(seenMap,tNow,liftT,onFoot,controls::MapOpen(),controls::PhoneOut());
            if (sel || tog || (!g_userHolster && holdIntent==fc2vr::holsters::Intent::Disabled) || g_climbWas) { lifted = false; seenMap = false; }
            else if (done && onFoot && !controls::MapOpen() && !controls::PhoneOut() && playerEnt) {
                seenMap = false;
                lifted = false; if(g_userHolster) HolsterLock(playerEnt, true); LOG("hands: map / phone away - weapon kept away");
            }
        }
        const bool peaceful=controls::WalkingBriefing() && !g_climbWas && !controls::MapOpen() && !controls::PhoneOut();
        if(peaceful) {
            if(sel) g_briefingWeaponChosen=true;
            else if(tog) g_briefingWeaponChosen=!g_userHolster;
        }
        const bool visualOnly=peaceful && g_briefingVisualOnly && !g_briefingWeaponChosen;
        if(!visualOnly) {
            UpdateHoldHolster(playerEnt,holdIntent,lifted,controls::ThrowNeedsInventory(),g_turretExitHolster);
            if(g_holdHolster && holdIntent==fc2vr::holsters::Intent::Away) HolsterKeepAway();
        }
        if(peaceful && sel && chosen<=4 && !g_climbHolstered) {
            // Briefing imports locomotion and Use but has no weapon-pad bindings.
            // Send just the selected slot to the native pawn graph.
            using fc2vr::dunia::Crc;
            static constexpr uint32_t select[]={Crc("select_primary_weapon"),Crc("select_secondary_weapon"),
                Crc("select_special_weapon"),Crc("select_hand_to_hand_weapon")};
            PawnPost(select[chosen-1]);
            DLOG("safe house: selected native holster %d",chosen-1);
        }
        controls::SetHandsAway(visualOnly || g_climbHolstered || (g_userHolster && !g_climbWas && !g_throwHolsterLifted)
            || (foreignLock && !sel && !tog && controls::NormalControls()));
    }
    { auto toRef = [&](const float* w, float* out) { Put3(out, f.game.ReferencePosition(Read3(w))); };
      ThrowArcUpdate(f, pd, toWorld, toRef); MapClockUpdate(f, pd, toRef); }
    PistolReloadTick(f);
    BoltCasingFeedback();
    ShotgunReloadTick(f);
    LauncherReloadTick(f);
    PhysicalUnjamTick(f);
    TraceTestFireState();
    { float o[3], d[3], p[3], t; if (AimPoint(o, d, p, &t)) { g_aimDist = t; g_aimTick = GetTickCount(); } }   // the aiming dot sits on what the weapon points at
    // HandGrab controls interaction with world objects. Weapon handling, the
    // throwable inventory and map above use their own settings and native owners.
    if(!g_c.handGrab)return;
    if (controls::VehicleMode() != 0 || (controls::PassiveRide() && !g_climbWas && !g_climb[0].on && !g_climb[1].on)) {   // an existing climb keeps authority
        for (int i = 0; i < 2; ++i) {
            g_climbReach[i].pending=false;
            if (g_held[i].active) { HandleRelease(g_held[i].h); g_held[i] = Held{}; }
            const bool tracked=i?f.handValid:f.leftValid;
            const float squeeze=i?f.rSqueeze:f.lSqueeze;
            g_gripPrev[i]=!controls::MountedWeapon() || !tracked || squeeze>=.35f;
        }
        controls::TakeSnap(); controls::SetSnapStick(0);
        return;
    }
    bool usedThisFrame=false,emptyGripReady=false;
    FixtureHands fixtureHands;
    fixtureHands.player=playerEnt;fixtureHands.source=f.source;
    for (int hnd = 0; hnd < 2; ++hnd) {
        bool valid = hnd ? f.handValid : f.leftValid;
        float sq = hnd ? f.rSqueeze : f.lSqueeze;
        const bool physicalSettingReady=g_notebookPhysicalRearm[hnd].Allow(sq,.35f,valid);
        const bool notebookUseAllowed=g_notebookGripRearm[hnd].Allow(sq,.35f,valid);
        bool grip = valid && sq > (g_gripPrev[hnd] ? 0.35f : 0.6f);
        bool press = grip && !g_gripPrev[hnd];
        // A tracking gap cannot supply the release edge for a new world grip.
        g_gripPrev[hnd] = !valid || (hnd?f.handSynth:f.leftSynth) || grip;
        auto& reach=g_climbReach[hnd];
        if(hnd==xr::PhysicalSide(1) && wristwatch::OwnsGrip()) {
            reach.pending=false;
            continue;
        }
        if(reach.pending && (!climbControls || (!canClimb && reach.waitingVehicle==reach.NoTarget)
            || repairing || controls::PhysicalThrowClaimed(hnd) || controls::TurretGripClaimed()
            || g_held[hnd].active || g_npc[hnd].on || g_climb[hnd].on)) reach.pending=false;
        if(repairing) continue;
        if(controls::PhysicalThrowClaimed(hnd) && !g_held[hnd].active && !g_climb[hnd].on && !g_npc[hnd].on)continue;
        if(controls::TurretGripClaimed() && !g_held[hnd].active && !g_climb[hnd].on && !g_npc[hnd].on) continue;
        bool free = hnd ? (weapon == nullptr || (controls::WalkingBriefing() && (g_climbHolstered || (g_briefingVisualOnly && !g_briefingWeaponChosen)))) : (!f.twoHand && !ManualPistolLeftBusy() && !ManualAmmoHandBusy()
            && !controls::AmmoPouchAdjusting() && !PhysicalUnjamActive());
        Held& H = g_held[hnd];
        // hand frame in world (rows right, up, back, grip position)
        float hr[3]{}, hu[3]{}, hb[3]{}, hp[3]{};
        if (valid) {
            toWorld(hnd ? f.aimR : f.laimR, hr, false); toWorld(hnd ? f.aimU : f.laimU, hu, false); toWorld(hnd ? f.aimB : f.laimB, hb, false);
            toWorld(hnd ? f.gripO : f.lgripO, hp, true);
        }
        M4 Hm = FromRows(hr, hu, hb, hp);
        if (valid) HistPush(g_hist[hnd], hp, tNow); else g_hist[hnd].n = 0;
        if (g_npc[hnd].on) {   // a hand holding an NPC
            NpcHold& N = g_npc[hnd];
            uint8_t* ent = N.h ? N.h->ent : nullptr;
            bool keep = int(g_c.npcGrab) && grip && valid && ent && (NpcDriver(N.comp) > 0 || (N.living && N.body < 0));
            uint8_t** b = nullptr; int c = 0;
            bool have = keep && RagBodies(N.comp, &b, &c);
            if (have && N.body < 0 && NpcDriver(N.comp) > 0) {   // the ragdoll is in the world now: take the body part nearest the hand
                float bd = 1e9f;
                for (int k = 0; k < c; ++k) if (b[k] && !IsBadReadPtr(b[k], 0x1C0)) { float dd = Dist((float*)(b[k] + 0x110), hp); if (dd < bd) { bd = dd; N.body = k; } }
                if (N.body >= 0) { const float* bp = (float*)(b[N.body] + 0x110); for (int k = 0; k < 3; ++k) N.off[k] = bp[k] - hp[k];
                    float ol = sqrtf(Dot3(N.off, N.off)); if (ol > 0.15f) for (float& x : N.off) x *= 0.15f / ol;   // pull it into the hand
                    LOG("npc: %s hand holds body part %d of %d (%.2f m from the hand)", hnd ? "right" : "left", N.body, c, bd); }
            }
            if (keep && have && N.body >= 0 && N.body < c && b[N.body]) {
                uint8_t* rb = b[N.body];
                const float* bp = (float*)(rb + 0x110);
                float gap[3] = { hp[0] + N.off[0] - bp[0], hp[1] + N.off[1] - bp[1], hp[2] + N.off[2] - bp[2] };
                NpcForce* F = N.living ? NpcForceGet(N.comp) : nullptr;
                if (F && F->drv == 3) {   // diagnostics: where the held part, the pelvis and the NPC are
                    static double lastLog = 0;
                    if (tNow - lastLog > 0.15) { lastLog = tNow; float ep[3] = { 0, 0, 0 }; EntPos(ent, ep);
                        const float* p0 = (float*)(b[0] + 0x110);
                        LOG("npc diag: held %d at %.2f %.2f %.2f, hand+off %.2f %.2f %.2f (gap %.2f), body0 %.2f %.2f %.2f, npc %.2f %.2f %.2f, driver %d",
                            N.body, bp[0], bp[1], bp[2], hp[0] + N.off[0], hp[1] + N.off[1], hp[2] + N.off[2], sqrtf(Dot3(gap, gap)), p0[0], p0[1], p0[2], ep[0], ep[1], ep[2], NpcDriver(N.comp)); }
                }
                SoftenGains(hnd, N.comp, F && F->drv == 3 && g_c.npcStiffness < 0.999f);
                NpcDrive drive; Lock(); drive = g_npcDrive[hnd]; Unlock();
                if (F && F->drv == 3) {
                    // held standing: the NPC's feet (its character proxy) follow a sideways pull - he is led by the
                    // arm / collar; a pull down to the ground, or one he can't follow, knocks him down
                    float gh = sqrtf(gap[0] * gap[0] + gap[1] * gap[1]);
                    NpcDrive& D = drive;
                    D.lead[0] = D.lead[1] = D.lead[2] = 0;
                    {   // the hand's own sideways speed (so he keeps pace) plus a correction that closes the gap
                        float hv[3] = { 0, 0, 0 }; HistVel(g_hist[hnd], 0.1, hv);
                        float lx = 0, ly = 0;
                        if (gh > 0.04f) { float sp = (gh - 0.04f) * g_c.npcLeadGain; lx = gap[0] / gh * sp; ly = gap[1] / gh * sp; }
                        if (gh > 0.04f) { lx += hv[0]; ly += hv[1]; }
                        float ls = sqrtf(lx * lx + ly * ly); if (ls > g_c.npcLeadSpeed) { lx *= g_c.npcLeadSpeed / ls; ly *= g_c.npcLeadSpeed / ls; }
                        D.lead[0] = lx; D.lead[1] = ly;
                    }
                    bool down = gap[2] < -g_c.npcKnockDown, tooFar = sqrtf(Dot3(gap, gap)) > g_c.npcKnockPull;
                    if (down || tooFar) { if (N.strain == 0) N.strain = tNow; else if (tNow - N.strain > 0.25) { F->drv = 1; LOG("npc: %s (%.2f m from the hand, %.2f m below)", down ? "pulled to the ground" : "pulled over", sqrtf(Dot3(gap, gap)), -gap[2]); xr::Haptic(hnd, 0.7f, 0.08f); } }
                    else N.strain = 0;
                }
                float v[3]; for (int k = 0; k < 3; ++k) v[k] = gap[k] / dt * g_c.npcGain;
                float sp = sqrtf(Dot3(v, v)); if (sp > g_c.npcMaxSpeed) for (float& x : v) x *= g_c.npcMaxSpeed / sp;
                RbSetVel(rb, v, false);
                {   // the same pull again right after the ragdoll's own frame update (Hook_RagUpd), and the lead for the feet
                    NpcDrive& D = drive;
                    uint8_t* rag = *(uint8_t**)(N.comp + 0x164);
                    D.impl = rag ? *(uint8_t**)(rag + 0x2C) : nullptr; D.rb = rb; memcpy(D.v, v, 12);
                    D.proxy = *(uint8_t**)(N.comp + 0x160); D.tick = GetTickCount();
                    if (!(F && F->drv == 3)) { D.lead[0] = D.lead[1] = D.lead[2] = 0; }
                    D.source = f.source; D.hand = hnd; Lock(); g_npcDrive[hnd] = D; Unlock();
                }
                continue;
            }
            if (keep && !have) continue;   // waiting for the ragdoll
            // let go: the held part keeps the hand's speed (a shove / throw); a living NPC stays down a moment
            if (have && N.body >= 0 && N.body < c && b[N.body]) {
                float tv[3] = { 0, 0, 0 };
                if (HistVel(g_hist[hnd], 0.07, tv)) { for (float& x : tv) x *= g_c.throwScale; float sp = sqrtf(Dot3(tv, tv)); if (sp > g_c.npcMaxSpeed) for (float& x : tv) x *= g_c.npcMaxSpeed / sp; }
                RbSetVel(b[N.body], tv, false);
            } else if (RagBodies(N.comp, &b, &c) && N.body >= 0 && N.body < c && b[N.body]) {
                float tv[3] = { 0, 0, 0 };
                if (HistVel(g_hist[hnd], 0.07, tv)) { for (float& x : tv) x *= g_c.throwScale; float sp = sqrtf(Dot3(tv, tv)); if (sp > g_c.npcMaxSpeed) for (float& x : tv) x *= g_c.npcMaxSpeed / sp; }
                RbSetVel(b[N.body], tv, false);
            }
            SoftenGains(hnd, N.comp, false);
            Lock(); g_npcDrive[hnd] = NpcDrive{}; Unlock();
            const char* why = !grip ? "grip released" : !valid ? "hand lost tracking" : !ent ? "entity gone" : "ragdoll off";
            if (N.living) {
                bool other = g_npc[1 - hnd].on && g_npc[1 - hnd].comp == N.comp;   // still held by the other hand
                NpcForce* F = NpcForceGet(N.comp);
                float hv[3] = { 0, 0, 0 }; HistVel(g_hist[hnd], 0.07, hv);
                bool shove = sqrtf(Dot3(hv, hv)) > g_c.npcKnockSpeed;
                if (F && F->drv == 3 && shove && !other) { F->drv = 1; LOG("npc: shoved over (%.1f m/s)", sqrtf(Dot3(hv, hv))); }
                if (!other) NpcForceSet(N.comp, false, NowSec() + (F && F->drv == 1 ? g_c.npcRagdollTime : 0.3));
            }
            LOG("npc: %s hand let go (%s, %s)", hnd ? "right" : "left", N.living ? "living" : "corpse", why);
            HandleRelease(N.h); N = NpcHold{};
            continue;
        }
        if (g_climb[hnd].on) {   // a hand holding on to a building: nothing else while the grip is held
            if (!grip || (hnd?f.handSynth:f.leftSynth)) { g_climb[hnd].on = false; LOG("climb: %s hand let go", hnd ? "right" : "left"); }
            else memcpy(g_climb[hnd].now, hp, 12);
            continue;
        }
        if (H.active) {
            uint8_t* ent = H.h ? H.h->ent : nullptr;
            if (!ent || !valid || (hnd?f.handSynth:f.leftSynth)
                || (H.pickup && (PickupComponent(ent)!=H.pickup || (*(uint32_t*)(ent+0x70)&0x10)))) {
                HandleRelease(H.h); H = Held{}; continue;
            }
            const auto palm=Read3(hnd?f.gripO:f.lgripO);
            bool takeWeapon=false;
            if(H.weaponPickup && player && f.headValid && controls::InteractionControls() && !f.map && !f.phone
                && !controls::MapOpen() && !controls::PhoneOut()) {
                H.gesture.Observe(palm,f.worldScale);
                const bool chest=H.gesture.Chest(fc2vr::interaction::AtChest(palm,Read3(f.headO),Read3(f.headF),f.worldScale),grip);
                const bool tap=!grip && notebookUseAllowed && g_c.gripInteract && H.gesture.Tap(tNow);
                takeWeapon=chest || tap;
                if(takeWeapon) {
                    const bool taken=TakeHeldPickup(H,player);
                    LOG("hands: %s weapon pickup (%s)",chest?"chest":"tap",taken?"taken":"refused");
                    xr::Haptic(hnd,taken?.75f:.25f,.06f);
                    if(taken) {HandleRelease(H.h);H=Held{};continue;}
                    // A declined chest gesture can be retried by moving out and back.
                    H.gesture.wasOutside=false;
                }
            }
            bool consumable = H.pickup && *(uintptr_t*)H.pickup == A(0x10E96330);   // CPickupHealth: food, water
            if (consumable && f.headValid && player) {   // bring it to your mouth to eat / drink it
                const float* hpr = hnd ? f.gripO : f.lgripO;
                float hf2[3] = { f.headF[0], 0, f.headF[2] }; Normalize(hf2);
                float mouth[3] = { f.headO[0] + hf2[0] * 0.06f, f.headO[1] - 0.09f, f.headO[2] + hf2[2] * 0.06f };
                if (Dist(hpr, mouth) < g_c.mouthReach) {
                    bool ok=TakeHeldPickup(H,player);
                    LOG("hands: consumed at the mouth (%s)", ok ? "ok" : "refused");
                    xr::Haptic(hnd, 0.6f, 0.1f);
                    HandleRelease(H.h); H = Held{};
                    continue;
                }
            }
            if (grip) {   // carry: object keeps the pose it had relative to the hand when grabbed
                M4 m = Mul(H.rel, Hm);
                if (H.dyn) {   // a moving physics body is steered there with its velocity, so it still collides
                    M4 cur; memcpy(cur.m, ent + 0x30, 64);
                    // Bulky props can hurt the player. Handheld items follow their palm contact all the way to the chest.
                    float bodyGap = 1e9f;
                    if (f.headValid && fc2vr::interaction::BodyClearanceNeeded(H.pickup!=nullptr,H.rg.mass,H.rg.radius)) {
                        auto target=Read3(m.m[3]);
                        const float clearance=g_c.bodyRadius+std::min(.5f,H.rg.radius*.7f);
                        bodyGap=fc2vr::interaction::LimitBulkyCarry(target,Read3(cur.m[3]),f.game.Position(Read3(f.headO)),clearance);
                        Put3(m.m[3],target);
                    }
                    float err[3] = { m.m[3][0] - cur.m[3][0], m.m[3][1] - cur.m[3][1], m.m[3][2] - cur.m[3][2] };
                    float v[3]; for (int k = 0; k < 3; ++k) v[k] = err[k] / dt * 0.6f;
                    float vmax = bodyGap < 0.4f ? 2.5f : 12.0f;   // gentle next to the body
                    float sp = sqrtf(Dot3(v, v)); if (sp > vmax) for (float& x : v) x *= vmax / sp;
                    // rotation from the current orientation to the wanted one, as an angular velocity (world)
                    float A3[3][3]; for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) { float a = 0; for (int k = 0; k < 3; ++k) a += cur.m[k][i] * m.m[k][j]; A3[i][j] = a; }
                    float ax[3] = { A3[1][2] - A3[2][1], A3[2][0] - A3[0][2], A3[0][1] - A3[1][0] };
                    float c = (A3[0][0] + A3[1][1] + A3[2][2] - 1) * 0.5f; c = c > 1 ? 1 : c < -1 ? -1 : c;
                    float ang = acosf(c), sn = sqrtf(Dot3(ax, ax)), w[3] = { 0, 0, 0 };
                    if (sn > 1e-5f) for (int k = 0; k < 3; ++k) w[k] = ax[k] / sn * ang / dt * 0.5f;
                    float ws = sqrtf(Dot3(w, w)); if (ws > 25.0f) for (float& x : w) x *= 25.0f / ws;
                    RigidSetVel(H.rg, v, w);
                    // stuck far from the hand (wedged behind something) for half a second: let go
                    if (Dot3(err, err) > 0.6f * 0.6f) { if (H.stuck == 0) H.stuck = tNow; else if (tNow - H.stuck > 0.5) { LOG("hands: object stuck, dropped"); HandleRelease(H.h); H = Held{}; } }
                    else H.stuck = 0;
                    continue;
                }
                SetEntTM(ent, m);
                continue;
            }
            // released: over a shoulder = into the backpack, anywhere else = dropped where it is
            float rel[3] = { (hnd ? f.gripO : f.lgripO)[0] - f.headO[0], (hnd ? f.gripO : f.lgripO)[1] - f.headO[1], (hnd ? f.gripO : f.lgripO)[2] - f.headO[2] };
            float hf[3] = { f.headF[0], 0, f.headF[2] }; Normalize(hf);
            float fwd = rel[0] * hf[0] + rel[2] * hf[2];   // ref frame: -z forward, headF already ref
            bool shoulder = f.headValid && fwd < g_c.backpackFwd && rel[1] > g_c.backpackUp;
            if (shoulder && !takeWeapon && H.pickup && player && *(uintptr_t*)H.pickup != A(0x10E96330)) {
                bool ok=TakeHeldPickup(H,player);
                LOG("hands: %s hand stored the item in the backpack (%s)", hnd ? "right" : "left", ok ? "taken" : "refused");
                xr::Haptic(hnd, ok ? 0.8f : 0.3f, ok ? 0.12f : 0.05f);
                HandleRelease(H.h); H = Held{};
                continue;
            }
            // let go anywhere else: it flies off with the hand's speed (a throw if the hand was moving) and falls
            float tv[3] = { 0, 0, 0 };
            if (HistVel(g_hist[hnd], 0.07, tv)) {
                for (float& x : tv) x *= g_c.throwScale;
                float sp = sqrtf(Dot3(tv, tv));
                if (sp > g_c.throwMaxSpeed) for (float& x : tv) x *= g_c.throwMaxSpeed / sp;
                if (sp < 0.4f) tv[0] = tv[1] = tv[2] = 0;
            }
            float tsp = sqrtf(Dot3(tv, tv));
            if (H.dyn) { float z[3] = { 0, 0, 0 }; RigidSetVel(H.rg, tv, tsp > 0.5f ? nullptr : z); HandleRelease(H.h); }
            else StartFall(H.h, tv);   // the fall owns the handle now
            LOG("hands: %s hand %s the item (%.1f m/s)", hnd ? "right" : "left", tsp > 0.5f ? "threw" : "dropped", tsp);
            if (tsp > 0.5f) xr::Haptic(hnd, 0.3f, 0.04f);
            H = Held{};
            continue;
        }
        if (!valid || (hnd?f.handSynth:f.leftSynth) || !physicalSettingReady || !free
            || (hnd && controls::RightHandInHolsterZone())) {reach.pending=false;continue;}
        fixtureHands.free[hnd]=notebookUseAllowed && !f.map && !f.phone;
        fixtureHands.palm[hnd]=Read3(hp);
        if(!grip && notebookUseAllowed) emptyGripReady=true;
        // While one hand holds the wall, the free hand can reach for the next hold.
        if(!press || ClimbOwnsHands()) {
            if(press || reach.pending)
                ResolveFreeGrip(hnd,f,Hm,playerEnt,press,grip,canClimb,notebookUseAllowed,usedThisFrame);
            continue;
        }
        // The game's current offer already passed its interaction and sight
        // checks. Give the same nearby box, save point or gun the press before
        // loose physics or the shelf behind it can take ownership of the hand.
        GripUseTarget offered;
        if(notebookUseAllowed && g_c.gripInteract && g_gripMonitorInstalled && !usedThisFrame
            && !controls::WeaponSwapAiming() && !f.map && !f.phone && !controls::MapOpen()
            && !controls::PhoneOut() && controls::InteractionControls() && !PhysicalRepairGripNearHood())
            offered=CurrentHandOffer(playerEnt,GetTickCount64());
        const bool localOffer=offered.id!=offered.NoTarget && !offered.vehicleEntry;
        if(localOffer && !offered.weaponPickup) {
            UseWithHand(hnd,usedThisFrame,offered);
            continue;
        }
        // a pickup within reach?
        Handle* hs[64]; int n = free ? OverlapHandles(hp, g_c.grabRadius, hs, 64, g_c.grabMask) : 0;
        if (g_c.grabPhysics && free) {   // loose objects may sit on other collision layers: the game's world-ray layers too
            Handle* h2[32]; int n2 = OverlapHandles(hp, g_c.grabRadius, h2, 32, 0x5BF);
            for (int j = 0; j < n2; ++j) {
                bool dup = false; for (int i = 0; i < n; ++i) if (hs[i]->ent == h2[j]->ent) dup = true;
                if (!dup && n < 64) hs[n++] = h2[j]; else HandleRelease(h2[j]);
            }
        }
        int best=-1,bestRank=-1; float bestD=1e9f; void* bestComp=nullptr;
        Rigid bestRg; bool bestDyn=false,bestWeapon=false;
        for (int i = 0; i < n; ++i) {
            uint8_t* ent = hs[i]->ent;
            if (!ent || ent == playerEnt || HandHoldsEntity(ent) || ((*(uint32_t*)(ent + 0x70) >> 4) & 1)) continue;
            void* pc=PickupComponent(ent);
            Rigid rg; bool hasRg = GetRigid(ent, rg), dyn = hasRg && RigidDynamic(rg);
            bool small = dyn && rg.mass <= g_c.grabMaxMass && rg.radius <= g_c.grabMaxSize;
            if (!pc && !(g_c.grabPhysics && small)) continue;
            float ep[3];
            if(!rg.box && !EntPos(ent,ep)) continue;
            const float d=rg.box?BoxDist(rg,hp):Dist(ep,hp);
            if (pc && hasRg && rg.type == 7) continue;   // A mounted pickup belongs to native Use.
            if (pc && dyn && !small) dyn = false;
            float reach=pc?g_c.pickupReach:g_c.grabReach;
            if (d > reach) continue;
            const bool typed=pc && WeaponPickup(ent);
            const bool selected=localOffer && ((uint64_t(hs[i]->idHi)<<32)|hs[i]->idLo)==offered.id;
            const int rank=selected?3:typed?2:pc?1:0;
            if(rank<bestRank || (rank==bestRank && d>=bestD)) continue;
            if(pc) {
                const auto contact=rg.box?fc2vr::interaction::PalmContact(Read3(hp),Read3(rg.bmin),Read3(rg.bmax)):Read3(ep);
                const auto delta=fc2vr::tracking::Subtract(contact,Read3(hp));
                const float gap=std::sqrt(fc2vr::tracking::DotProduct(delta,delta));
                float hit[3];uint32_t key=0;
                const auto direction=gap>.02f?fc2vr::tracking::Scale(delta,1/gap):fc2vr::tracking::Vec3{};
                if(gap>.02f && GroundRayEx(hp,&direction.x,gap-.01f,hit,nullptr,&key,0x5BF,playerEnt)) {
                    auto* blocker=HitEntity(key);
                    const bool clear=blocker && blocker->ent==ent;
                    HandleRelease(blocker);
                    if(!clear) continue;
                }
            }
            bestRank=rank;bestD=d;best=i;bestComp=pc;bestRg=rg;bestDyn=dyn;bestWeapon=typed;
        }
        if(!bestComp && localOffer) {
            for(int i=0;i<n;++i) HandleRelease(hs[i]);
            UseWithHand(hnd,usedThisFrame,offered);
            continue;
        }
        if (best < 0 && n > 0) {   // tell what was there (to tune what counts as grabbable)
            static int logged = 0;
            if (logged < 40) for (int i = 0; i < n && i < 6; ++i) {
                uint8_t* ent = hs[i]->ent; if (!ent || ent == playerEnt) continue; ++logged;
                Rigid rg; bool has = GetRigid(ent, rg);
                void* comp = *(uint32_t*)A(0x10FDE930) ? GetComp(ent, 0x10FDE940) : nullptr;
                float ep[3]; EntPos(ent, ep);
                LOG("hands: nothing grabbed: entity %p phys comp %p vtbl %08x bodies %d type %d mass %.1f size %.2f, hand %.2f m from its box, %.2f m from its origin", (void*)ent, comp,
                    comp ? (unsigned)(*(uintptr_t*)comp - g_base + 0x10000000) : 0u, has ? rg.n : 0, rg.type, rg.n ? rg.mass : 0.0f, rg.radius, BoxDist(rg, hp), Dist(ep, hp));
            }
        }
        for (int i = 0; i < n; ++i) if (i != best) HandleRelease(hs[i]);
        if (best >= 0) {
            H.h = hs[best]; H.pickup = bestComp; H.active = true; H.rg = bestRg; H.dyn = bestDyn;
            H.weaponPickup=bestWeapon;
            H.gesture.pressed=tNow;
            H.gesture.start=Read3(hnd?f.gripO:f.lgripO);
            H.gesture.wasOutside=f.headValid && !fc2vr::interaction::AtChest(H.gesture.start,Read3(f.headO),Read3(f.headF),f.worldScale);
            for (auto& fl : g_fall) if (fl.active && fl.h && fl.h->ent == H.h->ent) { HandleRelease(fl.h); fl = Fall{}; }   // caught in the air
            M4 em; memcpy(em.m, H.h->ent + 0x30, 64); em.m[0][3] = em.m[1][3] = em.m[2][3] = 0; em.m[3][3] = 1;
            M4 hinv; if (!Inv(Hm, hinv)) { HandleRelease(H.h); H = Held{}; continue; }
            const auto palm=Read3(hp);
            const auto contact=bestRg.box?fc2vr::interaction::PalmContact(palm,Read3(bestRg.bmin),Read3(bestRg.bmax)):Read3(em.m[3]);
            Put3(em.m[3],fc2vr::tracking::Add(Read3(em.m[3]),fc2vr::tracking::Subtract(palm,contact)));
            H.rel=Mul(em,hinv);
            xr::Haptic(hnd, 0.5f, 0.05f);
            LOG("hands: %s hand picked up %s %.2f m away (body type %d, %.1f kg, radius %.2f m)", hnd ? "right" : "left", bestComp ? "a pickup" : "an object", bestD, H.rg.type, H.rg.n ? H.rg.mass : 0.0f, H.rg.radius);
            continue;
        }
        // an NPC (or a body) at the hand: take hold of the nearest body part
        if (int(g_c.npcGrab) && free && !(hnd && controls::RightHandInHolsterZone())) {
            uint8_t* nc = nullptr; float nd = 0;
            Handle* nh = FindNpc(hp, playerEnt, &nc, &nd);
            if (nh) {
                NpcHold& N = g_npc[hnd]; N = NpcHold{}; N.on = true; N.h = nh; N.comp = nc;
                int drv = NpcDriver(nc);
                NpcForce* F0 = NpcForceGet(nc);
                N.living = F0 != nullptr || drv != 1;   // knocked down by us = still alive
                if (N.living) NpcForceSet(nc, true, 0, nh->ent, F0 ? F0->drv : (g_c.npcActive ? 3 : 1));   // the game's next ragdoll update (every frame) takes it there
                xr::Haptic(hnd, 0.6f, 0.06f);
                LOG("npc: %s hand grabs %s %.2f m away (entity %p, driver %d -> %d)", hnd ? "right" : "left", N.living ? "a living NPC" : "a body", nd, (void*)nh->ent, drv, NpcDriver(nc));
                continue;
            }
        }
        ResolveFreeGrip(hnd,f,Hm,playerEnt,true,grip,canClimb,notebookUseAllowed,usedThisFrame);
    }
    const bool canTeachUse=emptyGripReady && g_c.gripInteract && controls::InteractionControls()
        && !controls::WeaponSwapAiming() && !ClimbOwnsHands() && !PhysicalRepairGripNearHood();
    g_emptyGripAt.store(canTeachUse?GetTickCount64():0,std::memory_order_relaxed);
    if(ClimbOwnsHands() || repairing || PhysicalRepairGripNearHood()) fixtureHands={};
    fixtureHands.tick=GetTickCount64();
    Lock();g_fixtureHands=fixtureHands;Unlock();
    if(!repairing) {
        fc2vr::BladePush bladePush;
        MacheteSwing(f, playerEnt, toWorld, weapon,bladePush);
        if (int(g_c.contactPush)) ContactPush(f, playerEnt, toWorld, weapon,bladePush);
    }
    if (canClimb) {
        InterlockedExchange(&g_climbActive,(g_climbWas || g_climb[0].on || g_climb[1].on) ? 1 : 0);
        ClimbUpdate(playerEnt, f, dt,climbControls);
        InterlockedExchange(&g_climbActive,(g_climbWas || g_climb[0].on || g_climb[1].on) ? 1 : 0);
    }
    SnapUpdate(playerEnt, dt);
    if(!controls::MortarControls() || !MortarPlantRequested())RoomScaleUpdate(playerEnt, dt, f);
}

typedef void (__fastcall *Hier_t)(void* skel);
static Hier_t o_Hier = nullptr;
static void __fastcall Hook_Hier(void* skel) { o_Hier(skel); Apply((uint8_t*)skel); }

typedef void (__cdecl *HierJob_t)(void* job);
static HierJob_t o_HierJob = nullptr;
static void __cdecl Hook_HierJob(void* job) {
    o_HierJob(job);
    uint8_t* s = (uint8_t*)g_playerSkel;
    if (!s && !VehicleRepairRequested()) return;
    // the job works on a bone array; match it with the player's skeleton
    typedef void* (__fastcall *JobGet_t)(void* job, void* edx, int i);
    void* arr = ((JobGet_t)A(0x102AF580))(job, nullptr, 0);
    if (arr && s && arr == *(void**)(s + 0x20)) Apply(s);
    else if (arr) ApplyRepairHood(static_cast<Bone*>(arr));
}

// ---------------------------------------------------------------- shots
#include "arms_spread.inl"

typedef void (__fastcall *PlayerShot_t)(void* self, void* edx, void* pawn, float* origin, float* dir, int p4);
static PlayerShot_t o_PlayerShot = nullptr;
static void __fastcall Hook_PlayerShot(void* self, void* edx, void* pawn, float* origin, float* dir, int p4) {
    void* previous = g_spreadShot;
    g_spreadShot = g_diagLog && pawn == g_pawn ? self : nullptr;
    o_PlayerShot(self, edx, pawn, origin, dir, p4);
    g_spreadShot = previous;
    if(freecam::BlocksGameplay()) return;
    if(pawn && pawn==g_pawn && origin && dir) {
        Lock();++g_shotSequence;g_shotTimeMs=QpcSec()*1000;Unlock();
    }
    if(pawn && pawn==g_pawn && origin && dir && controls::MountedWeapon()) controls::MountedShotHaptics();
    if (!g_c.aimFromController || !pawn || pawn!=g_pawn || !origin || !dir) return;
    if (controls::MountedWeapon()) {   // v221: a mounted gun fires along the game's camera line (where its dot is), not the hand's
        static int nl = 0; if (nl++ < 3) LOG("arms: mounted gun shot left as the game aims it (dir %.3f %.3f %.3f)", dir[0], dir[1], dir[2]); return; }
    float ao[3], af[3], cfw[3];
    fc2vr::presentation::ScopeRay optical{};
    const bool controllerShot=ReadAim(ao,af,cfw,&optical);
    static volatile LONG traced=0;
    const bool trace=g_c.cameraKickTrace==2 && pawn && pawn==g_pawn && InterlockedIncrement(&traced)<=32;
    if(!controllerShot) {
        if(trace) LOG("recoil aim: native fallback, weapon=%08x",static_cast<unsigned>(g_typeKey));
        return;
    }
    if(fc2vr::tracking::DotProduct(optical.direction,optical.direction)>.99f) {
        float sight[3],hit[3];Put3(sight,optical.origin);
        const auto target=GroundRayEx(sight,af,300.f,hit,nullptr,nullptr,0x5BB,g_playerEntR)
            ?Read3(hit):fc2vr::tracking::Add(optical.origin,fc2vr::tracking::Scale(optical.direction,300.f));
        Put3(af,fc2vr::crossbow_aim::TowardReticle(Read3(ao),optical.direction,target));
    }
    // keep the game's spread: the deviation of its direction from the camera's forward
    float nd[3]; for (int k = 0; k < 3; ++k) nd[k] = af[k] + (dir[k] - cfw[k]);
    Normalize(nd);
    for (int k = 0; k < 3; ++k) { origin[k] = ao[k]; dir[k] = nd[k]; }
    if(trace) LOG("recoil aim: controller %.4f %.4f %.4f, final %.4f %.4f %.4f",af[0],af[1],af[2],nd[0],nd[1],nd[2]);
    if (InterlockedIncrement(&g_shots) <= 3) LOG("arms: shot from controller %.2f %.2f %.2f dir %.3f %.3f %.3f", ao[0], ao[1], ao[2], nd[0], nd[1], nd[2]);
}

// Projectile weapons (crossbow, rocket and grenade launchers): CWeaponFireProjectileStrategy, player branch
// 0x101998F0 (thiscall: shooter pawn, out muzzle position, out angles, out "hit" flag, out hit point, bool; ret 0x18).
// The game aims from the muzzle at what its camera's ray (250 m) hits; here the projectile still leaves the muzzle,
// aimed at what the weapon's sight line (or the scope) points at. (0x10199CA0 is the AI branch.)
// Angles from a direction: 0x100506F0 (thiscall angles, dir).
typedef void (__fastcall *ProjAim_t)(void* self, void* edx, void* pawn, float* origin, float* angles, uint8_t* hitFlag, float* hitPos, int p6);
static ProjAim_t o_ProjAim = nullptr;
static bool ResolveLauncherShot(fc2vr::launchers::Rig rig,void* strategy,void* pawn,float* origin,float* direction);
static void __fastcall Hook_ProjAim(void* self, void* edx, void* pawn, float* origin, float* angles, uint8_t* hitFlag, float* hitPos, int p6) {
    o_ProjAim(self, edx, pawn, origin, angles, hitFlag, hitPos, p6);
    if(freecam::BlocksGameplay()) return;
    if(pawn==g_pawn && controls::MortarControls() && MortarPhysicalMode())return;
    bool localProjectile=false;
    if(pawn && pawn==g_pawn && origin && angles && WeaponAttachmentAllowed()) {
        uint32_t owner=0,controller=0,active=0;
        if(fc2vr::weapons::ReadFireField((uintptr_t)self,0x40,owner,RecoilRead) && owner==(uintptr_t)g_curWeapon
            && fc2vr::weapons::ReadFireField(owner,0x24,controller,RecoilRead)
            && fc2vr::weapons::ReadFireField(controller,0x54,active,RecoilRead) && active==(uintptr_t)self) {
            localProjectile=true;
            RecordWeaponRecoil(owner,pawn,"projectile");
        }
    }
    static int calls = 0; bool logIt = calls++ < 5;
    if (!g_c.aimFromController || !origin || !angles || controls::MountedWeapon()) return;   // v221: mounted guns as the game aims them
    typedef void (__fastcall *Ang_t)(float* angles, void* edx, const float* dir);
    const auto toAngles=(Ang_t)A(0x100506F0);
    float crossbowMuzzle[3],crossbowBore[3];fc2vr::presentation::ScopeRay crossbowSight;bool crossbowScoped=false;
    if(toAngles && pawn==g_pawn && localProjectile && CrossbowPresentationEnabled() && ReadCrossbowAim(crossbowMuzzle,crossbowBore,crossbowSight,crossbowScoped)) {
        using namespace fc2vr::tracking;
        float direction[3];memcpy(direction,crossbowBore,12);
        if(crossbowScoped) {
            float from[3],axis[3],hit[3];Put3(from,crossbowSight.origin);Put3(axis,crossbowSight.direction);
            const auto target=GroundRayEx(from,axis,300.f,hit,nullptr,nullptr,0x5BB,g_playerEntR)
                ?Read3(hit):Add(crossbowSight.origin,Scale(crossbowSight.direction,300.f));
            Put3(direction,fc2vr::crossbow_aim::TowardReticle(Read3(crossbowMuzzle),crossbowSight.direction,target));
        }
        memcpy(origin,crossbowMuzzle,12);toAngles(angles,nullptr,direction);
        if(hitFlag) {
            float hit[3];const float start[3]={origin[0]+direction[0]*.025f,origin[1]+direction[1]*.025f,origin[2]+direction[2]*.025f};
            *hitFlag=hitPos && GroundRayEx(start,direction,300.f,hit,nullptr,nullptr,0x5BB,g_playerEntR);
            if(*hitFlag)memcpy(hitPos,hit,12);
        }
        return;
    }
    const auto rig=pawn==g_pawn?HeldLauncherRig():fc2vr::launchers::Rig::None;
    if(fc2vr::launchers::HasBreech(rig)) {
        float muzzle[3],bore[3];
        const bool gustaf=rig==fc2vr::launchers::Rig::Gustaf;
        fc2vr::presentation::ScopeRay reticle;
        bool scoped=false,trackedBore=false;
        if(gustaf) {
            if(!ReadGustafAim(muzzle,bore,trackedBore,reticle,scoped))return;
        } else {
            float sightOrigin[3],sight[3];
            if(!ReadAim(sightOrigin,sight))return;
        }
        if(!ResolveLauncherShot(rig,self,pawn,trackedBore?nullptr:muzzle,trackedBore?nullptr:bore))return;
        float direction[3];memcpy(direction,bore,12);
        if(scoped) {
            using namespace fc2vr::tracking;
            float from[3],axis[3],hit[3];
            Put3(from,reticle.origin);Put3(axis,reticle.direction);
            const auto target=GroundRayEx(from,axis,300.f,hit,nullptr,nullptr,0x5BB,g_playerEntR)
                ?Read3(hit):Add(reticle.origin,Scale(reticle.direction,300.f));
            Put3(direction,fc2vr::launchers::GustafScopedDirection(Read3(muzzle),reticle.direction,target));
        }
        memcpy(origin,muzzle,12);toAngles(angles,nullptr,direction);
        if(hitFlag) {
            float hit[3];
            const float start[3]={muzzle[0]+direction[0]*.025f,muzzle[1]+direction[1]*.025f,muzzle[2]+direction[2]*.025f};
            *hitFlag=hitPos && GroundRayEx(start,direction,300.f,hit,nullptr,nullptr,0x5BB,g_playerEntR);
            if(*hitFlag)memcpy(hitPos,hit,12);
        }
        const auto now=GetTickCount64();g_diagUntil=now+3500;
        static ULONGLONG lastLog=0;
        static bool lastScoped=false;
        if(gustaf && (scoped!=lastScoped || now-lastLog>2000)) {
            lastScoped=scoped;lastLog=now;
            LOG("launcher-188: Gustaf %s launch from %s muzzle, direction %.3f %.3f %.3f",
                scoped?"reticle":"bore",trackedBore?"tracked":"native",direction[0],direction[1],direction[2]);
        }
        return;
    }
    float o[3], d[3], p[3], t = 0;
    if (!AimPoint(o, d, p, &t)) { if (logIt) LOG("arms: projectile - no sight line"); return; }
    float nd[3] = { p[0] - origin[0], p[1] - origin[1], p[2] - origin[2] };
    if (Dot3(nd, nd) < 1e-6f) return;
    Normalize(nd);
    if (Dot3(nd, d) < 0.9f) memcpy(nd, d, 12);   // the muzzle far off the sight line (target right at the muzzle): the sight direction
    toAngles(angles,nullptr,nd);
    if (hitFlag && hitPos && t < 299.0f) { *hitFlag = 1; memcpy(hitPos, p, 12); }
    else if (hitFlag) *hitFlag = 0;
    g_diagUntil = GetTickCount64() + 3500;
    if (logIt) LOG("arms: projectile from muzzle %.2f %.2f %.2f dir %.3f %.3f %.3f -> sight point %.1f m away", origin[0], origin[1], origin[2], nd[0], nd[1], nd[2], Dist(origin, p));
}

// ---------------------------------------------------------------- who moves the crossbow (diagnostic)
// Cheat Engine found the writers: the entity world setters 0x104DF850 / 0x104DF440 (thiscall entity, matrix, flags;
// ret 8) for the crossbow object, and the quaternion+position -> matrix routine 0x100D7B10 (thiscall quat, out, pos;
// ret 8) for its model's bones. All are shared by everything, so their callers are counted for the held weapon only,
// in and out of the 3.5 s after a projectile shot, and logged.
struct CallerHist { uintptr_t ra[24]; int cnt[24]; int n; };
static CallerHist g_chEnt[2], g_chBone[2];
static void HistAdd(CallerHist& h, uintptr_t ra) {
    int nn = h.n; if (nn > 24) nn = 24; for (int i = 0; i < nn; ++i) if (h.ra[i] == ra) { ++h.cnt[i]; return; }
    int k = h.n; if (k >= 0 && k < 24) { h.ra[k] = ra; h.cnt[k] = 1; h.n = k + 1; }
}
static void HistLog(const char* what, CallerHist& h) {
    char b[700]; int o = snprintf(b, sizeof b, "arms: callers %s:", what);
    for (int i = 0; i < h.n && o < 680; ++i) o += snprintf(b + o, sizeof b - o, " %08x x%d", (unsigned)(h.ra[i] - g_base + 0x10000000), h.cnt[i]);
    LOG("%s", b); h.n = 0;
}
static uint8_t* HeldEnt() {
    uint8_t* g = g_wGfx; if (!g || IsBadReadPtr(g + 8, 4)) return nullptr;
    uint8_t* h = *(uint8_t**)(g + 8); if (!h || IsBadReadPtr(h + 12, 4)) return nullptr;
    return *(uint8_t**)(h + 12);
}
typedef void (__fastcall *EntSet_t)(void* ent, void* edx, const float* m, int fl);
static EntSet_t o_EntSetA = nullptr, o_EntSetB = nullptr;
static void __fastcall Hook_EntSetA(void* ent, void* edx, const float* m, int fl) {
    if (ent && ent == HeldEnt()) HistAdd(g_chEnt[GetTickCount64() < g_diagUntil], (uintptr_t)__builtin_return_address(0));
    o_EntSetA(ent, edx, m, fl);
}
static void __fastcall Hook_EntSetB(void* ent, void* edx, const float* m, int fl) {
    if (ent && ent == HeldEnt()) HistAdd(g_chEnt[GetTickCount64() < g_diagUntil], (uintptr_t)__builtin_return_address(0) + 1);   // +1: told apart from setter A
    o_EntSetB(ent, edx, m, fl);
}
typedef void (__fastcall *QuatMat_t)(const float* q, void* edx, float* out, const float* pos);
static QuatMat_t o_QuatMat = nullptr;
static void __fastcall Hook_QuatMat(const float* q, void* edx, float* out, const float* pos) {
    uint8_t* sk = g_wSkel;
    if (sk && out) {
        Bone* b = *(Bone**)(sk + 0x20); int n = *(int*)(sk + 0x2C);
        if (b && n > 0 && n < 64 && (uint8_t*)out >= (uint8_t*)b && (uint8_t*)out < (uint8_t*)(b + n))
            HistAdd(g_chBone[GetTickCount64() < g_diagUntil], (uintptr_t)__builtin_return_address(0));
    }
    o_QuatMat(q, edx, out, pos);
}
// The held weapon hangs from its parent through an attachment node ([entity+0x78]; the attachment update 0x10553500
// computes child world = offset(+0x80) * parent bone (index +0x1C, the parent's skeleton) * parent world, 0x105530F0).
// Logged whenever the bone or the offset changes; the normal bone/offset are put back while a
// projectile reload runs.
static volatile bool g_attachForced = false;          // the held weapon was moved back onto the hand this frame
static float g_wRestBones[64][16]; static volatile int g_wRestN = 0; static Bone* volatile g_wRestBase = nullptr;
struct AttachmentRest {
    fc2vr::weapons::AttachmentOwner owner{}; ULONGLONG published=0,until=0,scopeUntil=0;
    float offset[16]{},bones[64][16]{};int count=0;
    bool sightAnchor=false;
};
static SRWLOCK g_attachmentRestLock=SRWLOCK_INIT;
static AttachmentRest g_attachmentRest;
static uint8_t* volatile g_restAttachment=nullptr;
static Bone* volatile g_restBones=nullptr;
bool ScopedAttachmentReady(const void* weapon) {
    const auto now=GetTickCount64();
    AcquireSRWLockShared(&g_attachmentRestLock);
    const auto& rest=g_attachmentRest;
    const bool ready=rest.sightAnchor && weapon==g_curWeapon && rest.count>0
        && rest.owner.weapon==reinterpret_cast<uintptr_t>(weapon)
        && now>=rest.published && now-rest.published<=250;
    ReleaseSRWLockShared(&g_attachmentRestLock);
    return ready;
}
bool SightAttachmentReady(const void* weapon) { return !g_c.weaponFollow || ScopedAttachmentReady(weapon); }
bool WeaponShotPresentationReady() {
    // A first-draw crossbow shot can start its roll before the resting pose
    // exists. Defer only that tracked shot; normal reload/shot timing is native.
    return !physical_scope_native::Enabled() || g_typeKey!=0x70ad3c10 || SightAttachmentReady(g_curWeapon);
}
static bool SightHandOffset(void* weapon,M4& offset) {
    const auto now=GetTickCount64();
    AcquireSRWLockShared(&g_attachmentRestLock);
    const auto& rest=g_attachmentRest;
    const bool use=rest.sightAnchor && weapon==g_curWeapon && rest.owner.weapon==reinterpret_cast<uintptr_t>(weapon)
        && now>=rest.published && now-rest.published<=250 && (controls::SightsUp() || now<rest.scopeUntil);
    if(use) {
        memcpy(offset.m,rest.offset,sizeof rest.offset);
        offset.m[0][3]=offset.m[1][3]=offset.m[2][3]=0;
        offset.m[3][3]=1;
    }
    ReleaseSRWLockShared(&g_attachmentRestLock);
    return use;
}
static bool CurrentIthacaModel(Bone* bones,int count) {
    return g_jamSupported && g_typeKey==0x29630135 && bones && bones==g_restBones
        && count==fc2vr::weapons::IthacaBoneCount && !IsBadReadPtr(bones,count*sizeof(Bone))
        && fc2vr::weapons::IsIthacaRig(bones,count);
}
#include "arms_pump.inl"
#include "arms_pistol_audio.inl"
#include "arms_pistol_reload.inl"
#include "arms_special_reload.inl"
#include "arms_launcher_reload.inl"
fc2vr::tutorial::Lesson ReloadTutorial() {
    using fc2vr::tutorial::Lesson;
    if(PhysicalUnjamInput()) return Lesson::Jam;
    if(controls::VehicleMode() || !controls::NormalControls() || !g_curWeapon) return Lesson::None;
    if(WeaponJammed()) return Lesson::ButtonJam;
    special_reload::Owner owner;
    const special_reload::Rig* rig=nullptr;
    if(special_reload::Inspect(owner,rig)) {
        using fc2vr::special_reload::Kind;
        switch(rig->kind) {
            case Kind::Spas: return Lesson::Spas;
            case Kind::Dart: return Lesson::Dart;
            case Kind::Pkm: case Kind::M249: return Lesson::Belt;
            case Kind::Mgl: return Lesson::Revolver;
            case Kind::Mortar: return Lesson::Mortar;
            case Kind::Flare: return Lesson::Flare;
            case Kind::Flame: return Lesson::Fuel;
            case Kind::Crossbow: return Lesson::Crossbow;
            default: break;
        }
    }
    if(ManualPistolReloadInput()) return Lesson::Magazine;
    if(ManualShotgunReloadInput())
        return g_typeKey==fc2vr::weapons::IthacaWeaponKey && ReadManualPump()?Lesson::Pump:Lesson::Shells;
    manual_pistol::Owner launcher;
    uint8_t* strategy=nullptr;
    auto launcherRig=fc2vr::launchers::Rig::None;
    if(manual_pistol::Mode() && manual_launcher::Inspect(launcher,strategy,launcherRig)
        && manual_launcher::unavailable!=launcher.weapon) {
        if(launcherRig==fc2vr::launchers::Rig::M79) return Lesson::Breech;
        if(launcherRig==fc2vr::launchers::Rig::MGL) return Lesson::Revolver;
        if(launcherRig==fc2vr::launchers::Rig::Gustaf) return Lesson::Gustaf;
        return Lesson::Rocket;
    }
    // Only offer the native reload prompt on a confirmed, visible gun.
    // Held utilities and unclassified equipment have no reload lesson.
    const auto identity=EquippedWeapon();
    return identity.owner==(uintptr_t)g_curWeapon && identity.kind==fc2vr::weapons::Kind::Other
        && WeaponVisibleForHud() && !controls::MonocularOut()?Lesson::ButtonReload:Lesson::None;
}
bool ClimbingActive() { return InterlockedCompareExchange(&g_climbActive,0,0)!=0; }
bool MotionSwimmingEnabled() { return g_c.motionSwimming!=0; }

static bool ManualPistolOwnsReload() {
    manual_pistol::Owner owner;
    return manual_pistol::CurrentOwner(owner);
}
static bool ManualChargingWrist(const Frame& frame,const Bone* bones,int count,int hand,const M4& right,const float* localOrigin,M4& left,float& blend,bool& trigger) {
    if(special_reload::Wrist(frame,right,localOrigin,left))return true;
    if(manual_launcher::BarrelWrist(frame,bones,count,hand,right,localOrigin,left))return true;
    M4 relative;
    if(!manual_pistol::HandPose(frame,&relative,&blend,nullptr,&trigger))return false;
    left=Mul(relative,right);return true;
}
static bool SpecialPumpWrist(const Frame& frame,const M4& right,const float* localOrigin,M4& left) {
    return special_reload::Wrist(frame,right,localOrigin,left);
}
static void ApplyManualReloadFingers(Bone* bones,int n,M4* world,const Frame& frame) {
    fc2vr::presentation::NativePistolPose blended;
    float amount=1;
    const auto* pose=manual_pistol::HandPose(frame,nullptr,&amount,&blended);
    if(!pose)pose=manual_launcher::HandPose(frame);
    if(!pose)pose=special_reload::HandPose(frame);
    const bool applied=ApplyAuthoredLeftFingers(pose,bones,n,world,amount);
    if(pose==&special_reload::mortarPose.shell) {
        static std::atomic<unsigned> reported{};
        const unsigned result=applied?1:2;
        if(!(reported.fetch_or(result)&result))LOG("mortar: authored shell fingers applied=%d on %d-bone rig",applied,n);
    }
}
static uint32_t PlayIthacaFeedback(void*,uint32_t,unsigned*,bool);
static bool SupportContactBusy(){return g_held[0].active||g_climb[0].on||g_npc[0].on||ManualPistolLeftBusy()||ManualShotgunLeftBusy()||manual_launcher::busy||special_reload::Busy()||controls::AmmoPouchAdjusting();}
static bool ContactSettled(){return g_onHandSince&&GetTickCount64()-g_onHandSince>=1000;}
#include "arms_unjam_audio.inl"
#include "arms_shotgun_audio.inl"
#include "arms_shotgun_reload.inl"
bool ManualReloadClaimsLeftGrip(const Frame& f) {
    if(freecam::BlocksGameplay())return false;
    if(ManualAmmoHandBusy() || manual_pistol::ClaimsChargingReach(f) || manual_launcher::ClaimsReach(f) || special_reload::Claims(f))return true;
    fc2vr::body_gear::Pouch pose;bool nearPouch=false;
    return f.lTrigger<.15f && ManualAmmoPouchAvailable() && controls::PistolMagazinePouch(pose,nearPouch) && nearPouch;
}
void* ManualChargingTriggerTarget(fc2vr::tracking::Vec3 grip,const fc2vr::authority::Stamp& input) {
    if(freecam::BlocksGameplay() || !g_c.chargingWithTrigger || !g_csInit || !xr::InputCurrent(input,1))return nullptr;
    Frame frame;
    Lock();frame=g_frame;Unlock();
    if(!fc2vr::authority::Fresh(frame.source,input,GetTickCount64(),0)
        || !fc2vr::authority::Fresh(frame.source,input,GetTickCount64(),1))return nullptr;
    using namespace fc2vr::tracking;
    Put3(frame.lgripO,Scale(frame.inputReference.Position(grip),frame.worldScale));
    frame.source=input;
    return manual_pistol::ClaimsChargingReach(frame,true)?frame.weapon:nullptr;
}
#include "arms_unjam.inl"
#include "arms_no_jam.inl"
#include "arms_pump_casing.inl"
// The game thread owns these interaction states. Render/input consumers read
// only a fresh ready stamp and never inspect live native reload/physics data.
static void PublishFreecamReadiness() {
    using namespace fc2vr::freecam_entry;
    arms::Frame frame;Lock();frame=g_frame;Unlock();
    bool pumpBusy=false;
    AcquireSRWLockShared(&g_pumpLock);
    if(g_pumpCurrent>=0 && g_pumpCurrent<8) {
        const auto& pump=g_pumpOwners[g_pumpCurrent];
        pumpBusy=PumpOwnerCurrent(pump.owner) && (pump.pending
            || pump.output.fraction*fc2vr::weapons::kPumpTravel>fc2vr::weapons::kPumpFront);
    }
    ReleaseSRWLockShared(&g_pumpLock);
    uint32_t blockers=0;
    if(!frame.valid || !frame.headValid) blockers|=Block::Frame;
    if((frame.bodyOwner.skeleton || frame.bodyOwner.graphics)
        && !frame.bodyOwner.Matches(reinterpret_cast<uintptr_t>(g_playerSkel),reinterpret_cast<uintptr_t>(g_playerGfx)))
        blockers|=OwnerChanged;
    if(LoadingTransition() || controls::LoadingControls())blockers|=Loading;
    // Peaceful walking interiors use briefing action maps. Entry shares the
    // renderer/input policy; weapon gameplay retains its stricter normal map.
    if(!controls::FreecamControls() || controls::MenuControls()
        || frame.fittingHands || g_fitRoomSpawn.load())blockers|=Controls;
    if(controls::VehicleMode() || controls::MountedWeapon() || controls::PassiveRide())blockers|=Vehicle;
    if(frame.map || frame.phone || controls::MapOpen() || controls::PhoneOut() || controls::WeaponTestMenuActive())blockers|=Gadget;
    if(SwimmingOrShoreTransition())blockers|=Block::Swimming;
    if(ClimbOwnsHands() || g_climbReach[0].pending || g_climbReach[1].pending)blockers|=Climbing;
    if(g_held[0].active || g_held[1].active || g_npc[0].on || g_npc[1].on)blockers|=HeldObject;
    if(ReloadActive() || ProjectileReloadActive() || ManualPistolLeftBusy() || pumpBusy)blockers|=Reload;
    if(ManualAmmoHandBusy(true))blockers|=Ammo;
    if(PhysicalUnjamActive())blockers|=Unjam;
    if(RepairBusy(VehicleRepairOwnsHands(),g_repair.target,g_repair.ownsHolster))blockers|=Repair;
    if(controls::MortarControls() || native_throw::lease.object || g_throwPend || controls::PhysicalThrowHand()>=0)blockers|=Throw;
    if(g_useRequest)blockers|=Use;
    if(!(frame.rTrigger<.15f) || !(frame.lTrigger<.15f))blockers|=Trigger;
    const Snapshot next{GetTickCount64(),g_interactionEpoch,reinterpret_cast<uintptr_t>(g_interactionPawn),blockers};
    AcquireSRWLockExclusive(&g_freecamReadinessLock);
    g_freecamReadiness.Publish(next,freecam::BlocksGameplay());
    ReleaseSRWLockExclusive(&g_freecamReadinessLock);
}
static fc2vr::freecam_entry::Snapshot ReadFreecamSnapshot(unsigned* ticking=nullptr) {
    AcquireSRWLockShared(&g_freecamReadinessLock);
    const auto sample=g_freecamReadiness.sample;
    if(ticking) *ticking=g_freecamGameTick.load();
    ReleaseSRWLockShared(&g_freecamReadinessLock);
    return sample;
}
uintptr_t FreecamPawnIdentity() {
    if(!freecam::Enabled() || LoadingTransition()) return 0;
    const auto sample=ReadFreecamSnapshot();
    return fc2vr::freecam_entry::CurrentPawn(sample,GetTickCount64(),g_loadingEpoch.load());
}
FreecamReadiness ReadFreecamReadiness(uintptr_t pawn) {
    if(!freecam::Enabled()) return {};
    // Read tick ownership under the sample lock, so a completed update cannot
    // be paired with the previous tick's hand state.
    unsigned ticks;
    const auto sample=ReadFreecamSnapshot(&ticks);
    return fc2vr::freecam_entry::Evaluate(sample,GetTickCount64(),pawn,g_loadingEpoch.load(),ticks);
}
static void RetireInteractionOwner() {
    ReleaseRadioVehicle();
    if(freecam::Enabled()) {
        AcquireSRWLockExclusive(&g_freecamReadinessLock);
        g_freecamReadiness.Retire(g_loadingEpoch.load());
        ReleaseSRWLockExclusive(&g_freecamReadinessLock);
    }
    if(g_phoneStrategyType) controls::SetNativePhone(false);
    g_briefingWeaponChosen=g_briefingVisualOnly=false;
    PublishSwimMode(fc2vr::swimming::Mode::Land);
    g_swimShoreUntil=0;
    g_transitionDrawGuard.Load();
    RestoreTurretExitBody();
    g_wasMounted=g_wasInSeat=g_turretExitHolster=false;g_turretExitUntil=0;
    g_mountEnterUntil=g_mountExitUntil=0;
    AcquireSRWLockExclusive(&g_transferPoseLock);
    for(auto& pose:g_transferPose)pose.bones=nullptr;
    ReleaseSRWLockExclusive(&g_transferPoseLock);
    RetireRepair(nullptr);
    weapon_testing::Reset();
    stowed::Reset();
    // Loading may already have destroyed the previous scene. Forget its pose
    // leases without restoring through old pointers or sending lock events.
    native_throw::Clear(false);
    manual_launcher::ResetRack(false);
    special_reload::Reset(false);
    g_climbHolstered=g_userHolster=g_holdHolster=g_throwHolsterLifted=g_vehicleHolsterReturn=false;
    g_lockEnt=nullptr;g_returnRequests.Reset();
    g_holsterMapLifted=g_holsterMapSeen=false;g_holsterMapLiftTime=g_holsterMapGoneTime=0;
    for(int h=0;h<2;++h) {
        HandleRelease(g_held[h].h);g_held[h]={};
        HandleRelease(g_npc[h].h);g_npc[h]={};
        g_climb[h]={};g_climbReach[h]={};g_hist[h]={};g_gripPrev[h]=true;
    }
    for(auto& fall:g_fall){HandleRelease(fall.h);fall={};}
    for(auto& force:g_npcForce)force={};
    ClearMountSupport();
    g_climbWas=false;g_climbActive=0;g_useRequest=false;
    g_emptyGripAt.store(0,std::memory_order_relaxed);
    Lock();g_gripTarget={};g_fixtureHands={};g_weaponRecoil={};Unlock();
    ClearMapPanels();
    g_curWeapon=nullptr;g_wGfx=g_wSkel=nullptr;g_typeKey=0;
    AcquireSRWLockExclusive(&g_attachmentRestLock);
    g_firstPump={};g_firstPumpBones.store(nullptr);
    ReleaseSRWLockExclusive(&g_attachmentRestLock);
    g_reloadOn=false;g_reloadState=nullptr;g_reloadT=g_reloadEndAt=0;g_reloadClip=-1;
    AcquireSRWLockExclusive(&manual_pistol::lock);
    manual_pistol::lease={};manual_pistol::visual={};
    for(auto& e:manual_pistol::entries)e={};manual_pistol::current=-1;
    manual_pistol::active=manual_pistol::busy=manual_pistol::grasp=manual_pistol::blocked=0;
    manual_pistol::ejectRequest=0;manual_pistol::ejectOwner=nullptr;
    ReleaseSRWLockExclusive(&manual_pistol::lock);
    AcquireSRWLockExclusive(&manual_shotgun::lock);
    manual_shotgun::lease={};manual_shotgun::visual={};
    for(auto& e:manual_shotgun::entries)e={};manual_shotgun::current=-1;
    manual_shotgun::active=manual_shotgun::busy=manual_shotgun::blocked=manual_shotgun::pouchAvailable=0;
    ReleaseSRWLockExclusive(&manual_shotgun::lock);
    physical_unjam::Reset();
    Lock();g_frame={};g_gearSample={};g_legRequest={};g_legGround={};
    for(auto& drive:g_npcDrive)drive={};g_roomLedger.Reset();
    g_arcValid=g_arcOk=g_throwPend=false;g_arcN=0;g_arcHand=g_pendingHand=-1;
    g_throwPd=g_pendingPd=nullptr;Unlock();
    ResetBodyYaw();controls::CancelPendingInput();
    LOG("owner-162: retired interaction state before player/loading handoff");
}
typedef uint32_t (__fastcall *AnimationSound_t)(void*,void*,void*,void*);
static AnimationSound_t o_AnimationSound=nullptr;
static uint32_t PlayIthacaFeedback(void* weapon,uint32_t soundId,unsigned* stage=nullptr,bool allowJammed=false) {
    if(stage) *stage=0;
    auto read=[](uintptr_t address,void* out,size_t size) {
        return fc2vr::diagnostics::CopyReadable(address,out,size)==size;
    };
    auto sk=g_wSkel;auto gfx=g_wGfx;auto player=g_playerEntR;
    if(!weapon || weapon!=g_curWeapon || !g_jamSupported
        || g_typeKey!=fc2vr::weapons::IthacaWeaponKey || !WeaponPresentationAllowed()
        || !sk || !gfx || !player || reinterpret_cast<uintptr_t>(sk)>UINTPTR_MAX-0x30
        || !gameaddr::Verified()) return UINT32_MAX;
    if(stage) *stage=1;
    uint32_t rig[4]{};Bone bones[fc2vr::weapons::IthacaBoneCount]{};
    if(!read(reinterpret_cast<uintptr_t>(sk)+0x20,rig,sizeof rig)
        || rig[3]!=fc2vr::weapons::IthacaBoneCount || !rig[0]
        || !read(rig[0],bones,sizeof bones) || !fc2vr::weapons::IsIthacaRig(bones,rig[3])) return UINT32_MAX;
    // Exact CSoundEvent 2D branch: GetSoundManager (GOG106139E0 /
    // Steam106215B0) returns this global, then calls vtable+9C with id,type,0,0.f.
    if(stage) *stage=2;
    const uintptr_t managerAddress=g_base+(gameaddr::Detect()==gameaddr::GOG?0x15982E4u:0x1648F04u);
    uint32_t manager=0,vtable=0,play=0;
    if(!read(managerAddress,&manager,sizeof manager) || !manager
        || !read(manager,&vtable,sizeof vtable) || !vtable || vtable>UINT32_MAX-0xA0
        || !read(vtable+0x9C,&play,sizeof play) || !play) return UINT32_MAX;
    if(stage) *stage=3;
    MEMORY_BASIC_INFORMATION code{};
    if(!VirtualQuery(reinterpret_cast<void*>(play),&code,sizeof code) || code.State!=MEM_COMMIT
        || (code.Protect&(PAGE_GUARD|PAGE_NOACCESS))
        || !(code.Protect&(PAGE_EXECUTE|PAGE_EXECUTE_READ|PAGE_EXECUTE_READWRITE|PAGE_EXECUTE_WRITECOPY))) return UINT32_MAX;
    // Recheck ownership and actual native clearance immediately before feedback.
    if(stage) *stage=4;
    bool jammed=false;
    if(weapon!=g_curWeapon || sk!=g_wSkel || gfx!=g_wGfx || player!=g_playerEntR
        || !fc2vr::weapons::ReadJamState(reinterpret_cast<uintptr_t>(weapon),read,jammed) || (jammed&&!allowJammed)) return UINT32_MAX;
    typedef uint32_t (__fastcall *Play2D_t)(void*,void*,uint32_t,int,int,float);
    if(stage) *stage=5;
    return reinterpret_cast<Play2D_t>(play)(reinterpret_cast<void*>(manager),nullptr,soundId,8,0,0.0f);
}
static void PlayPendingJamClear(void* weapon) {
    PlayIthacaFeedback(weapon,0x0045C2CE);
}
static void PlayManualPumpCue(bool rear) {
    // Drained on the game thread after a real rear/closed edge, outside the
    // pump lock. These are separate native reload-start/end cue wrappers;
    // audio leaf IDs have a different payload and are not valid Play2D cues.
    auto weapon=g_curWeapon;
    if(!ManualPumpAudioActive()) return;
    const uint32_t id=fc2vr::weapons::ManualPumpCueId(rear);
    unsigned stage=0;
    const auto handle=PlayIthacaFeedback(weapon,id,&stage);
    TrackPumpAudioVoice(handle);
    if(handle==UINT32_MAX || handle==UINT32_MAX-1) {
        static LONG failures=0;
        if(InterlockedIncrement(&failures)<=4)
            LOG("weapon-142: manual pump %s cue %08x unavailable (handle %08x, stage %u: 0 owner,1 rig,2 manager,3 code,4 jam,5 native)",rear?"rear":"closed",id,handle,stage);
    }
}
static uint32_t __fastcall Hook_AnimationSound(void* event,void* edx,void* ownerHandle,void* emitter) {
    auto read=[](uintptr_t address,void* out,size_t size) {
        return fc2vr::diagnostics::CopyReadable(address,out,size)==size;
    };
    uint32_t soundId=0;const auto eventAddress=reinterpret_cast<uintptr_t>(event);
    if(!eventAddress || eventAddress>UINTPTR_MAX-0x34 || !read(eventAddress+0x30,&soundId,sizeof soundId))
        return o_AnimationSound(event,edx,ownerHandle,emitter);
    if((soundId==0x004B26BB || soundId==0x004B659A) && MortarPlantRequested()) {
        special_reload::Owner owner;const special_reload::Rig* rig=nullptr;
        const auto handleAddress=reinterpret_cast<uintptr_t>(ownerHandle);
        uint8_t* entity=nullptr;
        if(special_reload::Inspect(owner,rig) && rig->kind==fc2vr::special_reload::Kind::Mortar
            && handleAddress && handleAddress<=UINTPTR_MAX-0x10
            && read(handleAddress+0x0c,&entity,sizeof entity)
            && entity && (entity==owner.entity || entity==g_playerEntR)) {
            alignas(16) std::array<uint8_t,fc2vr::weapons::SoundEventSize> copy{};
            uint32_t copiedId=0;
            if(eventAddress<=UINTPTR_MAX-copy.size() && read(eventAddress,copy.data(),copy.size())) {
                memcpy(&copiedId,copy.data()+0x30,sizeof copiedId);
                if(copiedId==soundId) {
                    constexpr uint32_t silent=UINT32_MAX;
                    memcpy(copy.data()+0x30,&silent,sizeof silent);
                    LOG("mortar: suppressed stock deployment cue %08x",soundId);
                    return o_AnimationSound(copy.data(),edx,ownerHandle,emitter);
                }
            }
        }
    }
    const bool manualPump=soundId==0x0045C2CE && ManualPumpAudioActive();
    if(!fc2vr::weapons::IsIthacaJamSound(soundId) && !manualPump)
        return o_AnimationSound(event,edx,ownerHandle,emitter);
    fc2vr::weapons::AnimationAudioContext context{};
    auto weapon=g_curWeapon;auto sk=g_wSkel;auto gfx=g_wGfx;auto player=g_playerEntR;const auto key=g_typeKey;
    if(g_jamSupported && weapon && sk && gfx && player
        && reinterpret_cast<uintptr_t>(sk)<=UINTPTR_MAX-0x30 && reinterpret_cast<uintptr_t>(gfx)<=UINTPTR_MAX-0x0C
        && key==fc2vr::weapons::IthacaWeaponKey && WeaponPresentationAllowed()) {
        uint32_t rig[4]{};Bone bones[fc2vr::weapons::IthacaBoneCount]{};
        uint32_t handle=0,entity=0;
        if(read(reinterpret_cast<uintptr_t>(sk)+0x20,rig,sizeof rig)
            && rig[3]==fc2vr::weapons::IthacaBoneCount && rig[0]
            && read(rig[0],bones,sizeof bones) && fc2vr::weapons::IsIthacaRig(bones,rig[3])
            && read(reinterpret_cast<uintptr_t>(gfx)+8,&handle,sizeof handle) && handle && handle<=UINT32_MAX-0x10
            && read(handle+0x0C,&entity,sizeof entity)) {
            context={weapon==g_curWeapon && sk==g_wSkel && gfx==g_wGfx && player==g_playerEntR && key==g_typeKey,
                key,reinterpret_cast<uintptr_t>(player),entity,reinterpret_cast<uintptr_t>(weapon)};
            context.manualPump=manualPump && ManualPumpAudioActive();
        }
    }
    // The original owns/relinquishes ownerHandle. Even a muted sound goes
    // through its native invalid-ID branch exactly once; events keep running.
    return fc2vr::weapons::DispatchAnimationSound(event,ownerHandle,emitter,context,read,
        [weapon,sk,gfx,player,key,read](uint32_t id,const fc2vr::weapons::AnimationAudioContext& current) {
            auto action=fc2vr::weapons::AnimationSoundAction::Mute;
            AcquireSRWLockExclusive(&g_jamCueLock);
            if(weapon==g_curWeapon && sk==g_wSkel && gfx==g_wGfx && player==g_playerEntR
                && key==g_typeKey && current.weaponIdentity==reinterpret_cast<uintptr_t>(weapon)
                && WeaponPresentationAllowed()) {
                auto observed=current;
                observed.jamKnown=fc2vr::weapons::ReadJamState(observed.weaponIdentity,read,observed.jammed);
                g_jamCue.Observe(observed.weaponIdentity,observed.jamKnown,observed.jammed);
                action=g_jamCue.Decide(observed.weaponIdentity,id);
            } else g_jamCue.Reset();
            ReleaseSRWLockExclusive(&g_jamCueLock);
            return action; // Native sound dispatch below never holds this lock.
        },
        [edx,event,soundId](void* sound,void* owner,void* source) {
            static LONG notices=0;
            if(sound!=event && InterlockedIncrement(&notices)<=8) {
                uint32_t forwarded=0;memcpy(&forwarded,static_cast<uint8_t*>(sound)+0x30,sizeof forwarded);
                LOG("weapon-139: local Ithaca animation sound %08x -> %08x",soundId,forwarded);
            }
            return o_AnimationSound(sound,edx,owner,source);
        });
}
static void PublishAttachmentRest(uint8_t* ent,uint8_t* attachment,bool have,const float* offset) {
    AttachmentRest next;
    const int count=g_wRestN;
    if(have && ent && attachment && count>0 && count<=64 && g_curWeapon && g_playerEntR && WeaponAttachmentAllowed()) {
        next.owner={reinterpret_cast<uintptr_t>(g_curWeapon),reinterpret_cast<uintptr_t>(ent),reinterpret_cast<uintptr_t>(attachment),
            reinterpret_cast<uintptr_t>(g_playerEntR),reinterpret_cast<uintptr_t>(g_wGfx),reinterpret_cast<uintptr_t>(g_wSkel),
            reinterpret_cast<uintptr_t>(g_wRestBase),g_slot[12],g_slot[0],reinterpret_cast<uintptr_t>(g_playerSkel)};
        next.published=GetTickCount64();next.count=count;
        memcpy(next.offset,offset,sizeof next.offset);memcpy(next.bones,g_wRestBones,sizeof next.bones);
        // Ordinary iron-sight animations can reparent the gun to the camera
        // exactly like a scoped rifle. Keep the tracked weapon on its hand.
        const auto equipped=EquippedWeapon();
        const bool trackedGun=g_c.weaponFollow && equipped.owner==next.owner.weapon
            && equipped.kind==fc2vr::weapons::Kind::Other;
        if(trackedGun || ScopedWeaponPose(g_curWeapon)) {
            double delta[4][3];
            next.sightAnchor=fc2vr::weapons::model_detail::Finite(next.offset)
                && fc2vr::weapons::model_detail::RootDelta(next.bones[0],next.bones[0],delta);
        }
    }
    auto early=next.count?PumpDraw{}:FirstDrawPump(ent,attachment);
    AcquireSRWLockExclusive(&g_attachmentRestLock);
    if(!early.haveHandBasis && g_firstPump.haveHandBasis && fc2vr::weapons::SameAttachment(early.owner,g_firstPump.owner)) {
        memcpy(early.offset,g_firstPump.offset,sizeof early.offset);
        memcpy(early.root,g_firstPump.root,sizeof early.root);
        early.haveHandBasis=true;
    }
    g_firstPump=early;g_firstPumpBones.store(reinterpret_cast<Bone*>(early.owner.bones));
    if(fc2vr::weapons::SameAttachment(next.owner,g_attachmentRest.owner)) {
        if(attachment && !IsBadReadPtr(attachment+0x1C,4) && *(int*)(attachment+0x1C)==next.owner.hand)
            next.until=g_attachmentRest.until;
        next.scopeUntil=g_attachmentRest.scopeUntil;
    }
    if(next.sightAnchor && controls::SightsUp()) next.scopeUntil=next.published+fc2vr::weapons::ScopeAttachmentSettleMs;
    g_attachmentRest=next;
    g_restAttachment=reinterpret_cast<uint8_t*>(next.owner.attachment);g_restBones=reinterpret_cast<Bone*>(next.owner.bones);
    ReleaseSRWLockExclusive(&g_attachmentRestLock);
}
typedef uintptr_t (__fastcall *AttachmentMatrix_t)(uint8_t*,void*,uint8_t*,const float*);
static bool AnchorHeldCrossbow(const AttachmentRest& rest,const fc2vr::weapons::AttachmentOwner& current,
                              ULONGLONG now,bool allowed,int& bone,float* offset,Bone* model,int count) {
    if(!allowed || !CrossbowPresentationEnabled() || count!=rest.count || !model
        || reinterpret_cast<uintptr_t>(model)!=current.bones || IsBadWritePtr(model,count*sizeof(Bone)))return false;
    uint32_t parentHash=0;
    auto ps=reinterpret_cast<uint8_t*>(current.parentSkeleton);
    if(ps && !IsBadReadPtr(ps+0x20,16)) {
        const int n=*(int*)(ps+0x2C);auto bb=*(Bone**)(ps+0x20);
        if(n>0 && n<=1024 && bone>=0 && bone<n && bb && !IsBadReadPtr(bb,n*sizeof(Bone)))parentHash=bb[bone].hash;
    }
    const auto* mount=g_crossbowHold.Find(1);
    return fc2vr::crossbow_attachment::AnchorHeld(rest.owner,current,now,rest.published,
        g_c.weaponFollow,controls::WeaponGripAllowsAttack(),bone,parentHash,
        offset,mount?mount->wrist.data():rest.offset,model,count,fc2vr::presentation::Identity().data());
}
static AttachmentMatrix_t o_AttachmentMatrix=nullptr;
static uintptr_t mortarAttachmentReturn=0;
static uintptr_t __fastcall Hook_AttachmentMatrix(uint8_t* parent,void* edx,uint8_t* child,const float* world) {
    if(child && (child==special_reload::mortarAttachment.load() || child==special_reload::mortarRoundAttachment.load())) {
        const auto result=o_AttachmentMatrix(parent,edx,child,world);
        if(reinterpret_cast<uintptr_t>(__builtin_return_address(0))==mortarAttachmentReturn)
            special_reload::PinMortarAttachment(parent,child);
        return result;
    }
    // Shared by the world: unrelated attachments pay only this identity check.
    if(!child || child!=g_restAttachment) return o_AttachmentMatrix(parent,edx,child,world);
    struct Pin { fc2vr::weapons::AttachmentOwner owner;ULONGLONG published,until,scopeUntil;
        float offset[16];int count;bool sightAnchor; } saved;
    AcquireSRWLockShared(&g_attachmentRestLock);
    saved.owner=g_attachmentRest.owner;saved.published=g_attachmentRest.published;saved.until=g_attachmentRest.until;
    saved.count=g_attachmentRest.count;memcpy(saved.offset,g_attachmentRest.offset,sizeof saved.offset);
    saved.sightAnchor=g_attachmentRest.sightAnchor;saved.scopeUntil=g_attachmentRest.scopeUntil;
    ReleaseSRWLockShared(&g_attachmentRestLock);
    const auto& owner=saved.owner;
    if(child && reinterpret_cast<uintptr_t>(child)==owner.attachment && parent && world && saved.count>0
        && !IsBadReadPtr(parent+8,4) && !IsBadReadPtr(parent+0xC0,4) && !IsBadReadPtr(child,0xC0)) {
        auto parentHandle=*(uint8_t**)(parent+8);auto linkedParent=*(uint8_t**)(child+0x18);
        auto sk=g_wSkel;auto parentSkel=*(uint8_t**)(parent+0xC0);
        if(parentHandle && linkedParent && sk && !IsBadReadPtr(parentHandle+12,4)
            && !IsBadReadPtr(linkedParent+12,4) && !IsBadReadPtr(sk+0x20,16)
            && parentSkel && !IsBadReadPtr(parentSkel+0x2C,4)) {
            const auto parentEntity=*(uint8_t**)(parentHandle+12);
            const bool direct=parentEntity==*(uint8_t**)(linkedParent+12) && parentEntity==g_playerEntR;
            fc2vr::weapons::AttachmentOwner current{reinterpret_cast<uintptr_t>(g_curWeapon),reinterpret_cast<uintptr_t>(HeldEnt()),
                reinterpret_cast<uintptr_t>(child),reinterpret_cast<uintptr_t>(parentEntity),reinterpret_cast<uintptr_t>(g_wGfx),
                reinterpret_cast<uintptr_t>(sk),reinterpret_cast<uintptr_t>(*(Bone**)(sk+0x20)),g_slot[12],g_slot[0],reinterpret_cast<uintptr_t>(parentSkel)};
            const bool allowed=direct && WeaponAttachmentAllowed() && *(int*)(sk+0x2C)==saved.count
                && fc2vr::weapons::ValidParentRig(reinterpret_cast<uintptr_t>(g_playerSkel),reinterpret_cast<uintptr_t>(parentSkel),
                    *(int*)(parentSkel+0x2C),current.hand,current.camera);
            const auto now=GetTickCount64();
            auto& bone=*(int*)(child+0x1C);
            auto offset=(float*)(child+0x80);
            const bool entering=bone==owner.camera;
            // A manual Ithaca cycle can reparent to Camera with an animated
            // nonzero offset. Keep its proven hand placement in that transition.
            const bool manualIthaca=allowed && !UnlimitedLoadedAmmo() && entering && g_c.manualShotgunReload
                && g_pumpSupported && CurrentIthacaModel(reinterpret_cast<Bone*>(current.bones),saved.count);
            const bool scope=fc2vr::weapons::ScopedAttachment(owner,current,now,saved.published,saved.scopeUntil,
                saved.sightAnchor || manualIthaca,controls::SightsUp() || manualIthaca,allowed,bone,offset);
            const bool jammed=!scope && allowed && WeaponJammed();
            const bool pinned=!scope && fc2vr::weapons::PinAttachment(owner,current,now,saved.published,true,allowed,jammed,
                now<saved.until,bone,offset,saved.offset);
            // Idle hand attachments do not need pinning, but still publish the
            // current physical fore-end after the preceding lease restoration.
            const bool pump=allowed && !UnlimitedLoadedAmmo() && g_pumpEnabled && g_pumpSupported && !ReloadActive()
                && CurrentIthacaModel(reinterpret_cast<Bone*>(current.bones),saved.count);
            bool slidePublished=false;
            const bool crossbow=allowed && CrossbowPresentationEnabled() && saved.count==fc2vr::crossbow_attachment::Count;
            if(scope || pinned || pump || crossbow) {
                AcquireSRWLockExclusive(&g_attachmentRestLock);
                if(fc2vr::weapons::SameAttachment(owner,g_attachmentRest.owner)) {
                    if(manualIthaca || (pinned && (entering || jammed))) g_attachmentRest.until=now+600;
                    // PoseBones can precede this attachment callback. Repair the
                    // already-evaluated model now, before native publication;
                    // a later PoseBones callback also uses the guarded hold.
                    auto model=reinterpret_cast<Bone*>(current.bones);
                    if(model && !IsBadWritePtr(model,saved.count*sizeof(Bone))) {
                        if(crossbow && AnchorHeldCrossbow(g_attachmentRest,current,now,allowed,bone,offset,model,saved.count)) {
                            // Do not learn our corrected shot/reload pose as a new rest.
                            g_attachmentRest.until=now+600;
                        } else if(scope) {
                            if(fc2vr::weapons::AnchorModelRoot(model,saved.count,g_attachmentRest.bones[0])) {
                                bone=owner.hand;
                                memcpy(offset,saved.offset,sizeof saved.offset);
                                if(pump)slidePublished=DriveCurrentPumpSlide(g_attachmentRest,current,now,bone,offset,model,saved.count);
                                static LONG notices=0;
                                if(entering && InterlockedIncrement(&notices)<=16)
                                    LOG("%s: held weapon %p retained hand attachment through Camera reparent",
                                        manualIthaca?"Ithaca reload":"sights",g_curWeapon);
                            }
                        }
                        else if(CurrentIthacaModel(model,saved.count)) {
                            const bool anchored=fc2vr::weapons::AnchorIthacaRoot(owner,current,now,saved.published,true,
                                allowed,*(int*)(child+0x1C),(float*)(child+0x80),model,saved.count,
                                g_attachmentRest.bones[0],g_attachmentRest.count);
                            if(anchored) slidePublished=DriveCurrentPumpSlide(g_attachmentRest,current,now,bone,offset,model,saved.count);
                        }
                        else fc2vr::weapons::RestoreModelPose(model,saved.count,g_attachmentRest.bones,g_attachmentRest.count);
                    }
                }
                ReleaseSRWLockExclusive(&g_attachmentRestLock);
            }
            if(direct && !slidePublished)PumpRestoreSlideLeases(nullptr,child);
        }
    }
    // Let the original function build child+40 and all later native publication.
    return o_AttachmentMatrix(parent,edx,child,world);
}
static void AttachWatch() {
    uint8_t* ent = HeldEnt();
    static uint8_t* lastEnt = nullptr; static float handOff[16]; static bool haveOff = false; static int lastIdx = -3; static ULONGLONG onHandSince = 0;
    static ULONGLONG forcedUntil=0;
    uint8_t* publishAttachment=nullptr;
    struct Publish { uint8_t* ent;uint8_t*& attachment;bool& have;float* offset;
        ~Publish(){PublishAttachmentRest(ent,attachment,have,offset);} } publish{ent,publishAttachment,haveOff,handOff};
    // Preserve only this exact player's weapon/graphics/rig across a native
    // holster. A null active weapon used to discard its rest pose before saving.
    struct Saved { uint8_t* ent; void* weapon; uint8_t* player; uint8_t* gfx; uint8_t* sk;
        float off[16]; float bones[64][16]; int n; Bone* base; };
    static Saved saved[8]; static int nSaved = 0;
    static void* lastWeapon=nullptr;static uint8_t *lastPlayer=nullptr,*lastGfx=nullptr,*lastSk=nullptr;
    if(ent!=lastEnt && lastEnt && haveOff && g_wRestN>0) {
        int k=0;while(k<nSaved && saved[k].ent!=lastEnt) ++k;
        if(k==nSaved) {if(nSaved<8) ++nSaved;else k=0;}
        auto& rest=saved[k];rest.ent=lastEnt;rest.weapon=lastWeapon;rest.player=lastPlayer;
        rest.gfx=lastGfx;rest.sk=lastSk;rest.n=g_wRestN;rest.base=g_wRestBase;
        memcpy(rest.off,handOff,64);memcpy(rest.bones,g_wRestBones,sizeof g_wRestBones);
    }
    int hand = g_slot[12];
    if (!ent || IsBadReadPtr(ent + 0x78, 4) || hand < 0) { lastEnt = nullptr; g_attachForced = false; g_wRestN = 0; g_onHandSince = 0; return; }
    uint8_t* at = *(uint8_t**)(ent + 0x78);
    if (!at || IsBadReadPtr(at, 0xC0)) return;
    publishAttachment=at;
    int idx = *(int*)(at + 0x1C); float* off = (float*)(at + 0x80);
    ULONGLONG t = GetTickCount64();
    AcquireSRWLockShared(&g_attachmentRestLock);
    const bool pinned=WeaponAttachmentAllowed() && g_attachmentRest.owner.weapon==reinterpret_cast<uintptr_t>(g_curWeapon)
        && g_attachmentRest.owner.attachment==reinterpret_cast<uintptr_t>(at) && t<g_attachmentRest.until;
    const bool scopeSettling=g_attachmentRest.sightAnchor && g_attachmentRest.owner.weapon==reinterpret_cast<uintptr_t>(g_curWeapon)
        && g_attachmentRest.owner.attachment==reinterpret_cast<uintptr_t>(at) && (controls::SightsUp() || t<g_attachmentRest.scopeUntil);
    ReleaseSRWLockShared(&g_attachmentRestLock);
    if (ent != lastEnt) {
        forcedUntil=0;g_attachForced=false;
        lastEnt = ent; haveOff = false; lastIdx = -3; onHandSince = t; g_wRestN = 0; g_onHandSince = 0;
        lastWeapon=g_curWeapon;lastPlayer=g_playerEntR;lastGfx=g_wGfx;lastSk=g_wSkel;
        for (int k = 0; k < nSaved; ++k) if (saved[k].ent == ent && saved[k].weapon==lastWeapon
            && saved[k].player==lastPlayer && saved[k].gfx==lastGfx && saved[k].sk==lastSk) {
            memcpy(handOff, saved[k].off, 64); memcpy(g_wRestBones, saved[k].bones, sizeof g_wRestBones); g_wRestBase = saved[k].base; g_wRestN = saved[k].n; haveOff = true;
            LOG("arms: held weapon %p - its hand pose from before is used", ent); break;
        }
    }
    // the model's bone array must still be the saved one
    { uint8_t* sk = g_wSkel; if (g_wRestN > 0 && (!sk || IsBadReadPtr(sk + 0x20, 4) || *(Bone**)(sk + 0x20) != g_wRestBase)) { g_wRestN = 0; haveOff = false; } }
    if (idx != lastIdx) { static int nl = 0; if (nl++ < 40) LOG("arms: held weapon attachment %p: game puts it on bone %d (hand %d)", at, idx, hand); lastIdx = idx; if (idx == hand) onHandSince = t; }
    if(!WeaponAttachmentAllowed()) {forcedUntil=0;g_attachForced=false;g_onHandSince=0;return;}
    if(scopeSettling && (idx==hand || idx==g_slot[0])) {
        // Keep the last unzoomed sample until the native exit has settled.
        forcedUntil=0;g_attachForced=false;onHandSince=t;g_onHandSince=0;return;
    }
    // A hand attachment restored by our entry hook is not native resting-pose
    // evidence. Do not teach the next frame an animated/pinned pump pose.
    if(pinned && idx==hand) { onHandSince=t;g_onHandSince=0;return; }
    // the weapon's place on the hand and its model's pose there, taken once it has hung on the hand for a moment
    if (idx == hand && t < forcedUntil) { g_onHandSince = 0; if (g_diagUntil + 300 > forcedUntil) forcedUntil = g_diagUntil + 300; return; }   // still our pin: keep the model's pose held (through the reload after the shot)
    if (idx == hand) {
        g_attachForced = false;
        if (!g_onHandSince) g_onHandSince = t;
        // v207: each weapon type's place in the hand is recorded once (normal controls, settled, saved in [Holds] O<key>)
        // and restored whenever the game re-attaches the weapon turned or shifted (after a phone call, the map, climbing,
        // putting it away, a cut scene) - the weapon sat tilted in the steady hand until free left grip + hold right-stick click.
        if (g_c.seatWeapon && g_typeKey) {
            uint8_t* skx = g_wSkel; int nb = (skx && !IsBadReadPtr(skx + 0x2C, 4)) ? *(int*)(skx + 0x2C) : 0;
            auto* heldBones=nb==fc2vr::crossbow_attachment::Count?*(Bone**)(skx+0x20):nullptr;
            const bool heldBow=heldBones && !IsBadReadPtr(heldBones,nb*sizeof(Bone))
                && fc2vr::crossbow_attachment::Model(heldBones,nb) && controls::WeaponGripAllowsAttack();
            uint32_t rk = g_typeKey;
            static uint32_t refKey = 0; static float ref[16]; static bool haveRef = false, triedLoad = false; static uint8_t* refEnt = nullptr;
            static ULONGLONG normalSince = 0; static int fixes = 0;
            if (rk != refKey || ent != refEnt) { refKey = rk; refEnt = ent; haveRef = false; triedLoad = false; }
            bool normal = controls::NormalControls() && !ReloadActive() && t > g_diagUntil + 300;
            if (!normal) normalSince = t;
            const auto* authored=heldBow && CrossbowPresentationEnabled()?g_crossbowHold.Find(1):nullptr;
            if(authored) {
                // The native idle clip puts the model root inside the wrist attachment.
                // Our anchored model has an identity root, so put that transform here.
                memcpy(ref,authored->wrist.data(),64);haveRef=true;
            }
            if (!haveRef && !triedLoad && g_ini[0]) {
                triedLoad = true; char k[16], v[512]; snprintf(k, sizeof k, "O%08X", rk);
                GetPrivateProfileStringA("Holds", k, "", v, sizeof v, g_ini);
                if (v[0] && sscanf(v, "%f %f %f %f %f %f %f %f %f %f %f %f %f %f %f %f", &ref[0], &ref[1], &ref[2], &ref[3], &ref[4], &ref[5], &ref[6], &ref[7],
                                   &ref[8], &ref[9], &ref[10], &ref[11], &ref[12], &ref[13], &ref[14], &ref[15]) == 16
                    && fc2vr::weapons::SavedDirectionMatrix(ref,.3f)) { haveRef = true; LOG("arms: weapon %p uses its saved place in the hand (%08x)", ent, rk); }
            }
            if(heldBow && !haveOff) {
                // The complete DLC rig identifies its bind root without
                // sampling a native draw or holster animation as a rest pose.
                const auto identity=fc2vr::presentation::Identity();
                memcpy(handOff,haveRef?ref:identity.data(),sizeof handOff);
                memcpy(off,handOff,sizeof handOff);
                for(int i=0;i<nb;++i)memcpy(g_wRestBones[i],heldBones[i].model,64);
                g_wRestBase=heldBones;g_wRestN=nb;haveOff=true;
            }
            float ang = 0, dist = 0;
            if (haveRef) {
                float tr = 0; for (int r = 0; r < 3; ++r) { float a[3] = { off[r * 4], off[r * 4 + 1], off[r * 4 + 2] }, b[3] = { ref[r * 4], ref[r * 4 + 1], ref[r * 4 + 2] };
                    float la = sqrtf(Dot3(a, a)), lb = sqrtf(Dot3(b, b)); if (la > 1e-6f && lb > 1e-6f) tr += Dot3(a, b) / (la * lb); }
                ang = acosf(fmaxf(-1.0f, fminf(1.0f, (tr - 1.0f) * 0.5f))) * 57.2958f;
                float d[3] = { off[12] - ref[12], off[13] - ref[13], off[14] - ref[14] }; dist = sqrtf(Dot3(d, d));
            }
            if (!haveRef && normal && fc2vr::weapons::SavedDirectionMatrix(off,.3f) && t - onHandSince > 1500 && t - normalSince > 2000) {   // the first normal hold: record it
                memcpy(ref, off, 64); haveRef = true;
                char k[16], v[512]; int o = 0; snprintf(k, sizeof k, "O%08X", rk);
                for (int i = 0; i < 16 && o < (int)sizeof v - 20; ++i) o += snprintf(v + o, sizeof v - o, "%s%.6f", i ? " " : "", ref[i]);
                if (g_ini[0]) WritePrivateProfileStringA("Holds", k, v, g_ini);
                LOG("arms: weapon %p place in the hand recorded (%08x)", ent, rk);
            } else if (haveRef && ((heldBow && std::isfinite(dist) && (ang>1.f || dist>.005f)) || (normal && (controls::WeaponHoldIntent()==int(fc2vr::holsters::Intent::Held) || t - onHandSince > 400)
                && (ang > 1.0f || dist > 0.005f) && ang < 150.0f && dist < 0.5f))) {
                memcpy(off, ref, 64);
                if (fixes++ < 60) LOG("arms: weapon %p re-seated in the hand (was %.1f deg / %.1f cm off)", ent, ang, dist * 100.0f);
            }
        }
        if (t - onHandSince > 1500 && t > g_diagUntil && !ReloadActive() && !WeaponJammed()) {
            memcpy(handOff, off, 64); haveOff = true;
            uint8_t* sk = g_wSkel;
            if (sk && !IsBadReadPtr(sk + 0x2C, 4)) { int n = *(int*)(sk + 0x2C); Bone* bb = *(Bone**)(sk + 0x20);
                if (bb && n > 0 && n <= 64 && !IsBadReadPtr(bb, n * sizeof(Bone))) { for (int i = 0; i < n; ++i) memcpy(g_wRestBones[i], bb[i].model, 64); g_wRestBase = bb; g_wRestN = n; } }
        }
        return;
    }
    g_onHandSince = 0;
    // the game hung it elsewhere (the crossbow's bolt reload: the spine, or the camera while scoped): back on the hand,
    // with the model held in its pose there (Hook_PoseBones) - in VR the hand holds the weapon throughout
    g_attachForced = false;
    // (only with no offset of its own: putting the weapon away hangs it on the spine WITH an offset - the back holster)
    bool noOff = fabsf(off[12]) < 0.001f && fabsf(off[13]) < 0.001f && fabsf(off[14]) < 0.001f;
    if (haveOff && g_wRestN > 0 && controls::NormalControls() && noOff) {
        *(int*)(at + 0x1C) = hand; memcpy(off, handOff, 64);
        g_attachForced = true;
        { ULONGLONG a = t + 600, b2 = g_diagUntil + 300; forcedUntil = a > b2 ? a : b2; }
        return;
        static int nf = 0; if (nf++ < 10) LOG("arms: held weapon put back on the hand (the game moved it to bone %d)", idx);
    }
}
// The weapon models' animated bones are set straight from the animation pose by 0x1061FB70 (cdecl count, bone index
// map, poses, bone array). While the held weapon is kept on the hand, its model keeps the pose it had there.
typedef void (__cdecl *PoseBones_t)(int count, const int* map, const float* poses, Bone* bones);
static PoseBones_t o_PoseBones = nullptr;
static void __cdecl Hook_PoseBones(int count, const int* map, const float* poses, Bone* bones) {
    if(bones) {PumpRestoreSlideLeases(bones);manual_pistol::Restore(bones);manual_shotgun::Restore(bones);manual_launcher::RestoreBreech(bones);special_reload::Restore(bones);}
    o_PoseBones(count, map, poses, bones);
    struct ReloadPoseEnd {Bone* b;~ReloadPoseEnd(){manual_pistol::Pose(b);manual_shotgun::Pose(b);manual_launcher::PoseBreech(b);special_reload::Pose(b);}} reloadPoseEnd{bones};
    if (WeaponAttachmentAllowed() && g_attachForced && bones && bones == g_wRestBase && !CurrentIthacaModel(bones,g_wRestN)
        && !(CrossbowPresentationEnabled() && fc2vr::crossbow_attachment::Model(bones,g_wRestN))) { int n = g_wRestN; for (int i = 0; i < n; ++i) memcpy(bones[i].model, g_wRestBones[i], 64); }
    if(!bones) return;
    if(bones!=g_restBones) {
        if(bones!=g_firstPumpBones.load())return;
        AcquireSRWLockShared(&g_attachmentRestLock);
        const auto draw=g_firstPump;
        ReleaseSRWLockShared(&g_attachmentRestLock);
        const auto& owner=draw.owner;
        if(owner.bones==uintptr_t(bones) && PumpOwnerCurrent(owner) && PumpSlideNativeOwner(owner)) {
            auto* at=reinterpret_cast<uint8_t*>(owner.attachment);
            if(!IsBadReadPtr(at,0xc0))
                DriveCurrentPumpSlide(owner,draw.published,owner,GetTickCount64(),*(int*)(at+0x1c),
                                      (float*)(at+0x80),bones,fc2vr::weapons::IthacaBoneCount);
        }
        return;
    }
    auto sk=g_wSkel;auto ent=HeldEnt();auto ps=(uint8_t*)g_playerSkel;
    bool allowed=WeaponAttachmentAllowed() && sk && ent && ps && !IsBadReadPtr(sk+0x20,16)
        && !IsBadReadPtr(ent+0x78,4) && !IsBadReadPtr(ps+0x2C,4);
    uint8_t* at=allowed?*(uint8_t**)(ent+0x78):nullptr;
    allowed=allowed && at && !IsBadReadPtr(at,0xC0);
    uint8_t* ph=allowed?*(uint8_t**)(at+0x18):nullptr;
    allowed=allowed && ph && !IsBadReadPtr(ph+12,4) && *(uint8_t**)(ph+12)==g_playerEntR;
    fc2vr::weapons::AttachmentOwner current{};int bone=-1,actualCount=0;
    if(allowed) {
        current={reinterpret_cast<uintptr_t>(g_curWeapon),reinterpret_cast<uintptr_t>(ent),reinterpret_cast<uintptr_t>(at),
            reinterpret_cast<uintptr_t>(g_playerEntR),reinterpret_cast<uintptr_t>(g_wGfx),reinterpret_cast<uintptr_t>(sk),
            reinterpret_cast<uintptr_t>(*(Bone**)(sk+0x20)),g_slot[12],g_slot[0],reinterpret_cast<uintptr_t>(ps)};
        bone=*(int*)(at+0x1C);actualCount=*(int*)(sk+0x2C);
        allowed=fc2vr::weapons::ValidParentRig(current.parentSkeleton,current.parentSkeleton,*(int*)(ps+0x2C),current.hand,current.camera);
    }
    const auto now=GetTickCount64();const bool jammed=allowed && WeaponJammed();
    AcquireSRWLockExclusive(&g_attachmentRestLock);
    auto& held=g_attachmentRest;
    const bool heldMp5=allowed && g_typeKey==Mp5Key && g_c.manualRifleReload && bone==current.hand
        && actualCount==9 && RifleReloadRig(bones,actualCount).key==Mp5Key
        && controls::WeaponGripAllowsAttack() && actualCount==held.count
        && fc2vr::weapons::SameAttachment(held.owner,current) && now>=held.published && now-held.published<=250;
    if(allowed && AnchorHeldCrossbow(held,current,now,allowed,bone,(float*)(at+0x80),bones,actualCount)) {
        *(int*)(at+0x1C)=bone;
        held.until=now+600;
    } else if(heldMp5 && !IsBadWritePtr(bones,actualCount*sizeof(Bone))) {
        fc2vr::weapons::AnchorModelRoot(bones,actualCount,held.bones[0]);
    } else if(allowed && actualCount==held.count && reinterpret_cast<uintptr_t>(bones)==current.bones
        && fc2vr::weapons::ScopedAttachment(held.owner,current,now,held.published,held.scopeUntil,
            held.sightAnchor,controls::SightsUp(),allowed,bone,(float*)(at+0x80))
        && !IsBadWritePtr(bones,actualCount*sizeof(Bone))) {
        if(fc2vr::weapons::AnchorModelRoot(bones,actualCount,held.bones[0]) && CurrentIthacaModel(bones,actualCount))
            DriveCurrentPumpSlide(held,current,now,bone,(float*)(at+0x80),bones,actualCount);
    } else if(allowed && CurrentIthacaModel(bones,actualCount) && !IsBadWritePtr(bones,actualCount*sizeof(Bone))) {
        // Native pump/unjam clips animate the whole gun even while it remains
        // attached to hand81. Stabilize only its verified root, preserving all
        // internal part motion. This follows native pose evaluation every time;
        // it does not depend on a shot timer or the gameplay jam counter.
        float rootChange=0;
        for(int row=0;row<4;++row) for(int col=0;col<3;++col)
            rootChange+=std::fabs(bones[0].model[row*4+col]-held.bones[0][row*4+col]);
        const bool anchored=fc2vr::weapons::AnchorIthacaRoot(held.owner,current,now,held.published,true,
            allowed,bone,(float*)(at+0x80),bones,actualCount,held.bones[0],held.count);
        if(anchored) DriveCurrentPumpSlide(held,current,now,bone,(float*)(at+0x80),bones,actualCount);
        static LONG confirmations=0;
        if(anchored && rootChange>.5f && InterlockedIncrement(&confirmations)<=4)
            LOG("weapon-138: Ithaca root corrected before bounds (weapon %p, skeleton %p, bones %d, matrix delta %.3f)",
                g_curWeapon,sk,actualCount,rootChange);
    } else if(reinterpret_cast<uintptr_t>(bones)==held.owner.bones && fc2vr::weapons::HoldPose(held.owner,current,
        now,held.published,held.until,true,allowed,bone,held.count,actualCount,allowed?(float*)(at+0x80):nullptr,jammed)) {
        // PoseBones marks model matrices authoritative; native hierarchy next
        // computes bounds from them. Cover camera transition before that pass,
        // even when the attachment entry hook has not yet run this frame.
        if(jammed || fc2vr::weapons::CameraTransition(held.owner,bone,(float*)(at+0x80))) held.until=now+600;
        fc2vr::weapons::RestoreModelPose(bones,actualCount,held.bones,held.count);
    }
    ReleaseSRWLockExclusive(&g_attachmentRestLock);
}
static void CallerReport() {   // game thread, each frame
    static bool was = false; bool w = GetTickCount64() < g_diagUntil;
    if (was && !w) { HistLog("of the held weapon's world setter AFTER a shot", g_chEnt[1]); HistLog("of its bone matrices AFTER a shot", g_chBone[1]);
                     HistLog("of the world setter normally", g_chEnt[0]); HistLog("of its bone matrices normally", g_chBone[0]); }
    was = w;
}


// v223 "brown filter" and rim lighting. The environment's per-frame adaptive bloom / post settings (time of day blend,
// transitions, scripted overrides) are produced by 0x101177D0 (thiscall(env, float), ret 4) into the render setting
// it gets with 0x10455410 thiscall(mgr 0x10F96AD8, env + 0x3A0, 1): +0x2C/+0x30/+0x34 fColorRemapRed/Green/Blue,
// +0x38 fContrast, +0x3C fSaturation. Neutral (the ModDB tutorial's world .fcb values): remap 0, contrast 0,
// saturation 1. The lighting (sun, ambient, rim) is blended by 0x10119100 thiscall(env, float, out*) (ret 8):
// out +0x60 = fRimLightIntensity.
typedef void (__fastcall *EnvBloom_t)(void* env, void* edx, float w);
static EnvBloom_t o_EnvBloom = nullptr;
static SRWLOCK g_environmentColourLock = SRWLOCK_INIT;
static EnvironmentColourGrade g_environmentColourGrade;
EnvironmentColourGrade ReadEnvironmentColourGrade() {
    AcquireSRWLockShared(&g_environmentColourLock);
    const auto grade = g_environmentColourGrade;
    ReleaseSRWLockShared(&g_environmentColourLock);
    return grade;
}
bool BrownColourFilterRemovalActive() {
    return o_EnvBloom && int(g_c.noColorFilter) != 0;
}
static void __fastcall Hook_EnvBloom(void* env, void* edx, float w) {
    o_EnvBloom(env, edx, w);
    if (!env) return;
    const bool neutral = BrownColourFilterRemovalActive();
    typedef uint8_t* (__fastcall *Get_t)(void* mgr, void* edx, void* h, int wr);
    uint8_t* o = ((Get_t)A(0x10455410))((void*)A(0x10F96AD8), nullptr, (uint8_t*)env + 0x3A0, neutral ? 1 : 0);
    if (!o || IsBadReadPtr(o + 0x2C, 0x14)) return;
    float* f = (float*)(o + 0x2C);
    const auto colour = [](float v) { return std::isfinite(v) ? std::clamp(v, -1.0f, 1.0f) : 0.0f; };
    AcquireSRWLockExclusive(&g_environmentColourLock);
    g_environmentColourGrade = {colour(f[0]), colour(f[1]), colour(f[2]), colour(f[3])};
    ReleaseSRWLockExclusive(&g_environmentColourLock);
    if (!neutral || IsBadWritePtr(o + 0x2C, 0x14)) return;
    static int nl = 0; if (nl++ < 2) LOG("colour filter off: remap %.2f %.2f %.2f contrast %.2f saturation %.2f -> neutral", f[0], f[1], f[2], f[3], f[4]);
    f[0] = f[1] = f[2] = 0.0f; f[3] = 0.0f; f[4] = 1.0f;
}
typedef void (__fastcall *EnvLight_t)(void* env, void* edx, float t, uint8_t* out);
static EnvLight_t o_EnvLight = nullptr;
static void __fastcall Hook_EnvLight(void* env, void* edx, float t, uint8_t* out) {
    o_EnvLight(env, edx, t, out);
    if (!int(g_c.noRimLight) || !out || IsBadWritePtr(out + 0x60, 4)) return;
    static int nl = 0; if (nl++ < 2) LOG("rim light off (was %.2f)", *(float*)(out + 0x60));
    *(float*)(out + 0x60) = 0.0f;
}
// v234 the game's gamepad aim assist. The mod plays through a synthesised pad, so the right-thumb PadFilter's helpers
// (Config\InputActionMap*.xml: StickyHelper, FollowEnemyHelper - strafeStrength 1.0 in the "look" map, IronSightHelper,
// ShootCorrectionHelper) turned the view toward nearby enemies by themselves, most noticeably while strafing.
// CActionMapPadFilter apply = 0x107DA700 (thiscall filter, 3 args, ret 0Ch); its enable flags are bytes +0x15C follow
// enemy, +0x15D sticky, +0x15E iron sight, +0x15F shoot correction (set by the XML loader 0x107DB1E0).
typedef void (__fastcall *AimHelp_t)(void* f, void* edx, void* a, void* b, void* c);
static AimHelp_t o_AimHelp = nullptr;
static void __fastcall Hook_AimHelp(void* f, void* edx, void* a, void* b, void* c) {
    if (!g_c.gameAimAssist && f && !IsBadWritePtr((uint8_t*)f + 0x15C, 4)) {
        uint8_t* fl = (uint8_t*)f + 0x15C;
        if (fl[0] | fl[1] | fl[2] | fl[3]) {
            static int nl = 0; if (nl++ < 4) LOG("aim assist: the game's pad aim helpers off (filter %p: follow enemy %d, sticky %d, iron sight %d, shoot correction %d)", f, fl[0], fl[1], fl[2], fl[3]);
            fl[0] = fl[1] = fl[2] = fl[3] = 0;
        }
    }
    o_AimHelp(f, edx, a, b, c);
}
// Use the shipped CPickupWeapon class, then let the player's normal
// interaction monitor decide eligibility, reach, line of sight and exchange.
static SwapAim AimAtWeapon(const Frame& f) {
    using namespace fc2vr::tracking;
    static thread_local SwapAim cached;
    static thread_local uint64_t checked=0;
    const auto now=GetTickCount64();
    const auto weapon=(uintptr_t)g_curWeapon;
    const bool gunRay=weapon && !controls::WalkingBriefing() && controls::WeaponGripAllowsAttack() && !g_climbHolstered;
    if((gunRay && (f.machete || f.weapon!=g_curWeapon)) || !gameaddr::Verified()
        || (!controls::NormalControls() && !controls::WalkingBriefing()) || controls::VehicleMode() || controls::PassiveRide()
        || controls::MountedWeapon() || controls::MapOpen() || controls::PhoneOut() || controls::PhysicalThrowHand()>=0
        || !f.valid || !f.handValid || !f.handAuthority || !xr::InputCurrent(f.source,1) || !xr::HeadCurrent(f.source)
        || !g_playerEntR) {cached={};checked=0;return {};}
    if(checked && now-checked<(cached.offer.target?32u:100u) && cached.gunRay==gunRay && cached.offer.weapon==weapon && cached.offer.generation==f.source.generation
        && cached.offer.hand==f.source.handGeneration[1]) return cached;
    checked=now;cached={};cached.gunRay=gunRay;cached.offer.weapon=weapon;cached.offer.generation=f.source.generation;cached.offer.hand=f.source.handGeneration[1];
    const auto registered=A(0x10FDE4E8);
    if(!registered || !*(const uint32_t*)registered) return cached;
    float aimOrigin[3],aimDir[3];
    const auto grip=f.gameplay.Position(Read3(f.gripO));
    Vec3 from=grip,dir=Scale(f.gameplay.Direction(Read3(f.aimB)),-1);
    if(gunRay && ReadAim(aimOrigin,aimDir)) {
        dir=Read3(aimDir);
        const auto sight=Read3(aimOrigin);
        from=Add(sight,Scale(dir,DotProduct(Subtract(grip,sight),dir)));
    }
    const auto ray=fc2vr::interaction::MakeRay(from,dir,true);
    if(!ray.valid) return cached;
    const Vec3 head=f.gameplay.Position(Read3(f.headO)),middle=Add(grip,Scale(ray.direction,.80f));
    Handle* objects[64];
    const int count=OverlapHandles(&middle.x,1.20f,objects,64,g_c.grabMask|0x5BF);
    float closest=1.8f;Vec3 point{};
    for(int i=0;i<count;++i) {
        const auto h=objects[i];auto ent=h->ent;
        if(ent && ent!=g_playerEntR && ent!=HeldEnt() && !IsBadReadPtr(ent,0x80)
            && !(*(uint32_t*)(ent+0x70)&0x10)) {
            auto* pickup=static_cast<uint8_t*>(GetComp(ent,0x10FDE4FC));
            if(!pickup || IsBadReadPtr(pickup+0xf4,8)) {HandleRelease(h);continue;}
            float low[3],high[3];
            if(!PhysicsBounds(ent,low,high)) {
                for(int k=0;k<3;++k) {low[k]=((float*)(ent+0x60))[k]-.08f;high[k]=low[k]+.16f;}
            }
            const Vec3 center=Scale(Add(Read3(low),Read3(high)),.5f);
            const auto offset=Subtract(center,head);
            float distance=0;
            if(DotProduct(offset,offset)<4 && fc2vr::weapon_swap::Intersects(from,ray.direction,Read3(low),Read3(high),closest,distance)
                && (!cached.offer.target || distance<closest)) {
                closest=distance;point=center;cached.offer.target=(uint64_t(h->idHi)<<32)|h->idLo;
                cached.offer.incoming=*reinterpret_cast<const uint32_t*>(pickup+0xf4);
                cached.offer.category=*reinterpret_cast<const uint32_t*>(pickup+0xf8);
            }
        }
        HandleRelease(h);
    }
    if(cached.offer.target) {
        float hit[3];uint32_t key=0;
        if(closest>.04f && GroundRayEx(&from.x,&ray.direction.x,closest-.03f,hit,nullptr,&key,0x5BF,g_playerEntR)) {
            Handle* h=HitEntity(key);
            const bool clear=h && (h->ent==HeldEnt() || ((uint64_t(h->idHi)<<32)|h->idLo)==cached.offer.target);
            HandleRelease(h);
            if(!clear) cached.offer.target=0;
        }
        const auto toTarget=Subtract(point,head);
        const float length=std::sqrt(DotProduct(toTarget,toTarget));
        if(length>.01f) cached.direction=Scale(toTarget,1/length);else cached.offer.target=0;
    }
    if(cached.offer.target) {
        if(!g_pawn) {cached={};return cached;}
        // CPickupWeapon queries the pawn inventory with this exact category
        // before it drops the outgoing weapon. Holding a different gun is valid.
        using Lookup=uint8_t* (__fastcall*)(void*,void*,const uint32_t*);
        auto lookup=reinterpret_cast<Lookup>(gameaddr::LocalAddress(g_base,0x10129230));
        auto* data=*reinterpret_cast<uint8_t**>(g_pawn+0x10);
        if(!data || !lookup || IsBadReadPtr(data+0x4f4,4) || !*reinterpret_cast<void**>(data+0x4f4)) {cached={};return cached;}
        auto* old=lookup(data+0x4f0,nullptr,&cached.offer.category);
        cached.offer.replacement=reinterpret_cast<uintptr_t>(old);
        if(old && !IsBadReadPtr(old+0x24,4)) {
            auto* controller=*reinterpret_cast<uint8_t**>(old+0x24);
            auto* props=controller && !IsBadReadPtr(controller+4,4)?*reinterpret_cast<uint8_t**>(controller+4):nullptr;
            if(props && !IsBadReadPtr(props+4,4)) cached.offer.outgoing=*reinterpret_cast<const uint32_t*>(props+4);
        }
    }
    return cached;
}
static void ObserveWeaponSwap(const uint8_t* monitor,SwapAim aim) {
    if(aim.offer.target && !IsBadReadPtr(monitor+0x10,12)) {
        const auto h=*(Handle* const*)(monitor+0x10);
        aim.offer.selected=h && !IsBadReadPtr(h,sizeof *h) && h->ent
            && ((uint64_t(h->idHi)<<32)|h->idLo)==aim.offer.target
            && *(const uint32_t*)(monitor+0x14)==h->idLo && *(const uint32_t*)(monitor+0x18)==h->idHi;
        if(!aim.offer.selected && h && !IsBadReadPtr(h,sizeof *h) && h->ent
            && !IsBadReadPtr(h->ent+8,8) && !std::memcmp(h->ent+8,&h->idLo,8)
            && fc2vr::interaction::SelectedUse(monitor,(uint64_t(h->idHi)<<32)|h->idLo,ReadableUseData))
            aim.offer.worldUse=!WeaponPickup(h->ent);
    }
    if(g_c.useDiag) {
        static thread_local uint64_t last=0;
        static thread_local bool selected=false;
        if(last!=aim.offer.target || selected!=aim.offer.selected) {
            LOG("weapon swap: pointed=%016llx nativeSelected=%d held=%p",(unsigned long long)aim.offer.target,
                aim.offer.selected,(void*)aim.offer.weapon);
            if(aim.offer.target) DLOG("pickup preview: incoming=%08x outgoing=%08x category=%08x occupant=%p",aim.offer.incoming,aim.offer.outgoing,aim.offer.category,(void*)aim.offer.replacement);
            last=aim.offer.target;selected=aim.offer.selected;
        }
    }
    controls::PublishWeaponSwap(aim.offer);
}
// v234 interaction from the head (see UseAimRay): the player's interaction monitor update
typedef void (__fastcall *UseMon_t)(uint8_t* self, void* edx, uint32_t a, uint32_t b);
static UseMon_t o_UseMon = nullptr;
// The post-query monitor holds the selected entity handle at self+10h.
// The committed interaction record starts at self+14h. The native usage
// distinguishes a boat's mounted gun from the other uses of its hull entity.
static bool SelectedMountedUse(const uint8_t* monitor,const Handle& handle) {
    const auto id=(uint64_t(handle.idHi)<<32)|handle.idLo;
    return g_useRecordSupported && fc2vr::interaction::SelectedUseName(monitor,id,ReadableUseData)=="use_mounted_weapon";
}
// This only observes the native target. PulseUse still performs all native
// eligibility/LOS checks, animation and collision handling when actually used.
static void ObserveTurretTarget(uint8_t* monitor) {
    uint64_t target=0;bool handsNear=false;
    if(g_physicalTurretSupported && g_c.handGrab && controls::InteractionControls() &&
       !controls::VehicleMode() && monitor && !IsBadReadPtr(monitor+0x10,4)) {
        const auto handle=*(Handle**)(monitor+0x10);
        auto entity=handle && !IsBadReadPtr(handle,sizeof(Handle)) ? handle->ent : nullptr;
        using Mounted=void* (__fastcall*)(void*,void*);
        bool mountedUse=false;
        if(entity && !IsBadReadPtr(entity,0xA0) && *(uint32_t*)(entity+8)==handle->idLo
            && *(uint32_t*)(entity+0xC)==handle->idHi && (handle->idLo!=0xffffffffu || handle->idHi!=0xffffffffu)) {
            mountedUse=SelectedMountedUse(monitor,*handle);
            if(mountedUse || ((Mounted)gameaddr::LocalAddress(g_base,0x100C15D0))(entity,nullptr))
                target=(uint64_t(handle->idHi)<<32)|handle->idLo;
        }
        Frame f;Lock();f=g_frame;Unlock();
        if(target && f.valid && f.handValid && f.leftValid && !f.handSynth && !f.leftSynth &&
           f.handAuthority && f.leftAuthority && xr::InputCurrent(f.source,0) && xr::InputCurrent(f.source,1) &&
           !g_held[0].active && !g_held[1].active && !ClimbOwnsHands() &&
           !g_npc[0].on && !g_npc[1].on && controls::ThrowAimHand()<0 && !controls::PhysicalThrowClaimed(0) && !controls::PhysicalThrowClaimed(1)) {
            const auto l=f.gameplay.Position(Read3(f.lgripO)),r=f.gameplay.Position(Read3(f.gripO));
            float lp[3],rp[3];Put3(lp,l);Put3(rp,r);
            Rigid body;
            const float spacing=Dist(lp,rp);
            body.box=!mountedUse && PhysicsBounds(entity,body.bmin,body.bmax);
            // Some mounted models have no separate physics body. The native
            // use target and entity origin still constrain the reach.
            float pivot[3]{};
            if(mountedUse) memcpy(pivot,monitor+0x38,sizeof pivot);
            const bool havePivot=mountedUse || (!body.box && EntPos(entity,pivot));
            const float left=body.box?BoxDist(body,lp):havePivot?Dist(pivot,lp):100.f;
            const float right=body.box?BoxDist(body,rp):havePivot?Dist(pivot,rp):100.f;
            const float reach=body.box?.32f:.80f;
            handsNear=left<reach && right<reach && spacing>.10f && spacing<.95f;
            static uint64_t lastTarget=0;static bool lastNear=false;
            if(target!=lastTarget || handsNear!=lastNear) {
                LOG("turret: selected %016llx bothNear=%d mountedUse=%d bounds=%d distances=%.2f/%.2f",(unsigned long long)target,handsNear,mountedUse,body.box,left,right);
                lastTarget=target;lastNear=handsNear;
            }
        }
    }
    controls::PublishTurretTarget(target,handsNear);
}
static void ObserveGripTarget(const uint8_t* monitor,uint8_t* player) {
    GripUseTarget target;
    target.player=player;target.tick=GetTickCount64();
    uint64_t candidate=UINT64_MAX;
    const auto h=*reinterpret_cast<Handle* const*>(monitor+0x10);
    if(h && !IsBadReadPtr(h,sizeof *h) && h->ent && !IsBadReadPtr(h->ent+8,8)
        && !std::memcmp(h->ent+8,&h->idLo,8)) {
        candidate=(uint64_t(h->idHi)<<32)|h->idLo;
        if(fc2vr::interaction::SelectedUse(monitor,candidate,ReadableUseData)) {
            const auto action=fc2vr::interaction::NativeUseName(monitor+0x1c,ReadableUseData);
            target.id=candidate;
            target.weaponPickup=WeaponPickup(h->ent);
            target.vehicleEntry=NativeVehicleEntry(h->ent,action);
            target.manualRepair=action=="ratchet" && VehicleRepairRequested() &&
                (candidate==fc2vr::mission_hatch::Trigger ? barge_hatch::manualGraph.load() :
                    ReadRepairModel(h->ent).profile!=nullptr);
            target.point=Read3(reinterpret_cast<const float*>(monitor+0x38));
            target.havePoint=std::isfinite(target.point.x) && std::isfinite(target.point.y) && std::isfinite(target.point.z);
        }
    }
    Lock();
    const bool changed=target.id!=g_gripTarget.id || target.player!=g_gripTarget.player;
    target.since=(changed || target.tick-g_gripTarget.tick>250) ? target.tick : g_gripTarget.since;
    target.RememberVehicle(g_gripTarget.player==player?g_gripTarget:GripUseTarget{},candidate,target.tick);
    g_gripTarget=target;
    Unlock();
    if(g_c.useDiag && changed && target.id!=target.NoTarget) {
        static unsigned reports=0;
        if(reports++<100) DLOG("hands: native offer %016llx %s at %.2f %.2f %.2f",
            (unsigned long long)target.id,target.weaponPickup?"weapon":target.vehicleEntry?"seat":"world",
            target.point.x,target.point.y,target.point.z);
    }
}
static void __fastcall Hook_UseMon(uint8_t* self, void* edx, uint32_t a, uint32_t b) {
    if(freecam::BlocksGameplay()) {o_UseMon(self,edx,a,b);return;}
    bool mine = false;
    if (g_playerEntR && self && !IsBadReadPtr(self+4,0x40)) {
        static const int kOffs[2] = { 4, 0xC };
        for (int off : kOffs) {   // owner handles (-> entity at +0xC)
            uint8_t* h = *(uint8_t**)(self + off);
            if (h && !IsBadReadPtr(h + 0xC, 4) && *(uint8_t**)(h + 0xC) == g_playerEntR) mine = true;
        }
        static int nd = 0; if (!mine && nd++ < 3) LOG("interaction: monitor %p is not the player's (player entity %p)", self, g_playerEntR);
    }
    if (!mine || !g_c.useFromHead || GetTickCount64()-g_useHeadTick>=250) {
        o_UseMon(self,edx,a,b);
        if(mine && g_gripMonitorInstalled) ObserveGripTarget(self,g_playerEntR);
        return;
    }
    static int nl = 0; if (nl++ == 0) LOG("interaction: the game's use target follows the head (monitor %p)", self);
    g_useThread = GetCurrentThreadId();
    g_useDiagLen = 0; g_useDiagLine[0] = 0; g_useBoxHits = g_useSphereHits = 0xFFFFFFFF;
    Frame f;Lock();f=g_frame;Unlock();
    const auto previous=g_swapQuery;
    const auto aim=AimAtWeapon(f);
    g_swapQuery=controls::PointUseAt(aim.offer.target)?aim:SwapAim{};
    o_UseMon(self, edx, a, b);
    if(g_gripMonitorInstalled) ObserveGripTarget(self,g_playerEntR);
    ObserveWeaponSwap(self,aim);
    g_swapQuery=previous;
    g_useThread = 0;
    if(mine) ObserveTurretTarget(self);
    if (g_c.useDiag && g_useBoxHits != 0xFFFFFFFF && g_useDiagN < 600) {
        static char last[2048] = ""; ULONGLONG now = GetTickCount64();
        if (strcmp(last, g_useDiagLine) != 0 || now - g_useDiagLast > 3000) {
            strcpy(last, g_useDiagLine); g_useDiagLast = now; ++g_useDiagN;
            const float* hb = g_useBox; float pitch = asinf(fmaxf(-1.0f, fminf(1.0f, g_useHeadD[2]))) * 57.29578f;
            DLOG("use: head z %.2f pitch %+.0f | box half %.2f %.2f %.2f at z %.2f (%+.2f from head) | box %u sphere %u candidates%s",
                g_useHeadO[2], pitch, hb[0], hb[1], hb[2], hb[5], hb[5] - g_useHeadO[2], g_useBoxHits, g_useSphereHits, g_useDiagLine[0] ? g_useDiagLine : " | none asked");
        }
    }
}
// v234 test 12: who answers the usable question (event->SetUsable(bool) 0x102DC380: mov al,[esp+4]; mov [ecx+34h],al; ret 4)
static uint32_t g_useSetBy[6], g_useSetVt[6]; static uint8_t g_useSetVal[6]; static int g_useSetN = 0; static bool g_useRec = false;
typedef void (__fastcall *SetUsable_t)(uint8_t* ev, void* edx, int v);
static SetUsable_t o_SetUsable = nullptr;
static void UsePlayerState(uint32_t by, int v, uint8_t* comp);
static void __fastcall Hook_SetUsable(uint8_t* ev, void* edx, int v) {
    uint8_t* comp; asm volatile("mov %%esi, %0" : "=r"(comp));   // the answering component (esi in the pickup handler)
    ev[0x34] = (uint8_t)v;
    {   uint32_t by = (uint32_t)(uintptr_t)__builtin_return_address(0) - (uint32_t)g_base + 0x10000000u;
        if (g_useThread == GetCurrentThreadId() && (by == 0x10147F19 || by == 0x10147D4E)) UsePlayerState(by, v, comp); }
    if (g_useRec && g_useThread == GetCurrentThreadId() && g_useSetN < 6) {
        g_useSetBy[g_useSetN] = (uint32_t)(uintptr_t)__builtin_return_address(0) - (uint32_t)g_base + 0x10000000u; g_useSetVal[g_useSetN] = (uint8_t)v;
        g_useSetVt[g_useSetN] = comp && !IsBadReadPtr(comp, 4) && *(uint32_t*)comp ? *(uint32_t*)comp - (uint32_t)g_base + 0x10000000u : 0; ++g_useSetN;
    }
}
// the pickup check's player-side conditions (0x10146BF0), read directly, logged when they change
static void UsePlayerState(uint32_t by, int v, uint8_t* comp) {
    if (!g_playerEntR) return;
    typedef uint8_t* (__fastcall *PComp_t)(void*, void*, void*);
    uint8_t* pawn = ((PComp_t)A(0x104E2CC0))(g_playerEntR, nullptr, (void*)A(0x10FDE39C));   // as the pickup check finds it
    if (!pawn || IsBadReadPtr(pawn + 0x10, 4)) return;
    uint8_t* pd = *(uint8_t**)(pawn + 0x10); if (!pd || IsBadReadPtr(pd + 0x4F4, 4)) return;
    int dead = pd[0x499], st = IsBadReadPtr(pd + 0xD8 + 0x50, 1) ? -1 : pd[0xD8 + 0x50];
    int tag = -1, busy = -1, veh = -1, itemCount = -9;
    {   void** vt = *(void***)pawn; typedef void* (__fastcall *Get_t)(void*, void*); typedef bool (__fastcall *Has_t)(void*, void*, void*);
        void* list = ((Get_t)vt[0x78 / 4])(pawn, nullptr);
        if (list) tag = ((Has_t)A(0x1029DBA0))(list, nullptr, (void*)A(0x10FE4C7C)) ? 1 : 0; }
    if (g_playerEntR) {   typedef void* (__fastcall *Comp_t)(void*, void*, void*); typedef bool (__fastcall *B_t)(void*, void*);
        void* c = ((Comp_t)A(0x104E2CC0))(g_playerEntR, nullptr, (void*)A(0x10FDEAC0));
        if (c) busy = ((B_t)(*(void***)c)[0x7C / 4])(c, nullptr) ? 1 : 0; }
    {   typedef void* (__cdecl *V_t)(void*); veh = ((V_t)A(0x100E7330))(pawn) ? 1 : 0; }
    {   uint8_t* inv = pd + 0x4F0; uint8_t* m = !IsBadReadPtr(inv + 4, 4) ? *(uint8_t**)(inv + 4) : nullptr;
        uint8_t* h = m && !IsBadReadPtr(m + 0x10, 4) ? *(uint8_t**)(m + 0x10) : nullptr;
        uint8_t* e = h && !IsBadReadPtr(h + 0xC, 4) ? *(uint8_t**)(h + 0xC) : nullptr;
        typedef uint8_t* (__fastcall *Comp_t)(void*, void*, void*);
        uint8_t* wc = e ? ((Comp_t)A(0x104E2CC0))(e, nullptr, (void*)A(0x10FE01F8)) : nullptr;
        uint8_t* q = wc && !IsBadReadPtr(wc + 0x24, 4) ? *(uint8_t**)(wc + 0x24) : nullptr;
        itemCount = q && !IsBadReadPtr(q + 0x18, 4) ? *(int*)(q + 0x18) : (e ? -2 : -1); }
    uint32_t cvt = comp && !IsBadReadPtr(comp, 4) ? *(uint32_t*)comp : 0;
    uint32_t f8c = cvt && !IsBadReadPtr((void*)(uintptr_t)(cvt + 0x8C), 4) ? *(uint32_t*)(uintptr_t)(cvt + 0x8C) : 0;
    char line[256]; snprintf(line, sizeof line, "%s: dead %d state %d tag %d busy %d vehicle %d hands-item count %d | pickup comp vt %08x (+8c %08x) flags %d %d %d +7c %d",
        v ? "yes" : "no", dead, st, tag, busy, veh, itemCount, cvt ? cvt - (uint32_t)g_base + 0x10000000u : 0, f8c ? f8c - (uint32_t)g_base + 0x10000000u : 0,
        comp ? comp[0x14] : -1, comp ? comp[0x15] : -1, comp ? comp[0x16] : -1, comp && !IsBadReadPtr(comp + 0x7C, 4) ? *(int*)(comp + 0x7C) : -1);
    static char last[256] = ""; static int n = 0;
    if (strcmp(last, line) && n < 200) { strcpy(last, line); ++n; LOG("use pickup check %s", line); }
    (void)by;
}
// v234: pickups such as diamond cases decide "can be taken" in 0x106C4E90 (thiscall comp, arg -> asker handle ptr,
// ret 4, AL) from the player's view angles (pawn data +0x2D0, then +0x54 (flag 4 at +4) or +0x38: pitch, roll, yaw in rad;
// forward = (-cos p sin y, cos p cos y, sin p)) - facing the case's front, the case inside its look cone - and reach from
// aim slot 3. In VR those were the body's level view. Both when the prompt is chosen and when use is pressed, the check
// sees the head: its position for slot 3 and its view, aimed at the case when it is within UseCone.
typedef bool (__fastcall *CaseCheck_t)(uint8_t* comp, void* edx, void* arg);
static CaseCheck_t o_CaseCheck = nullptr;
static float UseViewAngle(void* cand,const float* pos);
static bool __fastcall Hook_CaseCheck(uint8_t* comp, void* edx, void* arg) {
    uint8_t* h = arg && !IsBadReadPtr(arg, 4) ? *(uint8_t**)arg : nullptr;
    uint8_t* asker = h && !IsBadReadPtr(h + 0xC, 4) ? *(uint8_t**)(h + 0xC) : nullptr;
    // The local owner already supplies this pawn on both editions. Looking
    // its type up again made GOG fall back to the body's level view.
    uint8_t* pc=g_interactionPawn;
    if (!g_c.useFromHead || !asker || asker!=g_interactionPlayer || asker!=g_playerEntR || !pc
        || LoadingTransition() || GetTickCount64()-g_useHeadTick>250) return o_CaseCheck(comp,edx,arg);
    uint8_t* pd = pc && !IsBadReadPtr(pc + 0x10, 4) ? *(uint8_t**)(pc + 0x10) : nullptr;
    uint8_t* vs = pd && !IsBadReadPtr(pd + 0x2D0, 0x60) ? pd + 0x2D0 : nullptr;
    if (!vs) return o_CaseCheck(comp, edx, arg);
    float d[3]; memcpy(d, g_useHeadD, 12);
    {   // the pickup's own entity (comp +8 handle): aim at it when it is near the view
        uint8_t* ph = !IsBadReadPtr(comp + 8, 4) ? *(uint8_t**)(comp + 8) : nullptr;
        uint8_t* pe = ph && !IsBadReadPtr(ph + 0xC, 4) ? *(uint8_t**)(ph + 0xC) : nullptr;
        if (pe && !IsBadReadPtr(pe + 0x60, 12)) {
            const float* p0 = (const float*)(pe + 0x60);
            // Native case reach/cone uses the entity's use position exactly.
            // A fixed +10 cm aim bias becomes a large angle at close range.
            float v[3] = { p0[0] - g_useHeadO[0], p0[1] - g_useHeadO[1], p0[2] - g_useHeadO[2] };
            float l = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
            if (l > 0.05f) {
                if (PalmAtFixture(p0) || (g_c.useCone>0 && UseViewAngle(&ph,p0)<=g_c.useCone))
                    for (int k = 0; k < 3; ++k) d[k] = v[k] / l;
            }
        }
    }
    float* ang = (float*)(vs + ((vs[4] & 4) ? 0x54 : 0x38)); float saved[3]; memcpy(saved, ang, 12);
    ang[0] = asinf(fmaxf(-1.0f, fminf(1.0f, d[2]))); ang[1] = 0; ang[2] = atan2f(-d[0], d[1]);
    DWORD prevThread = g_useThread; bool prevCand = g_useCandOn;
    g_useThread = GetCurrentThreadId(); g_useCandOn = false; g_useInCheck = true;   // AimPos slot 3 -> the head
    bool r = o_CaseCheck(comp, edx, arg);
    g_useInCheck = false; g_useCandOn = prevCand; g_useThread = prevThread;
    memcpy(ang, saved, 12);
    static int nl = 0; if (nl < 6) { ++nl; LOG("interaction: case check from the head %s (view pitch %.0f yaw %.0f, game had %.0f %.0f)%s", r ? "yes" : "no",
        asinf(fmaxf(-1.0f, fminf(1.0f, d[2]))) * 57.29578f, atan2f(-d[0], d[1]) * 57.29578f, saved[0] * 57.29578f, saved[2] * 57.29578f, prevThread ? "" : " - use pressed"); }
    return r;
}
#include "arms_use_box.inl"
// candidate sphere ahead of the chest: put just in front of the eyes
typedef void (__fastcall *SphereQuery_t)(void* world, void* edx, float* point, float radius, void* results, void* filter, int z);
static void __fastcall Use_SphereQuery(void* world, void* edx, float* point, float radius, void* results, void* filter, int z) {
    float o[3], d[3];
    if (point && UseAimRay(o, d)) for (int k = 0; k < 3; ++k) point[k] = o[k] + d[k] * 0.5f;
    ((SphereQuery_t)A(0x1048DCB0))(world, edx, point, radius, results, filter, z);
    if (g_useThread == GetCurrentThreadId() && results) g_useSphereHits = ((uint32_t*)results)[1];
}
// v234 test 8 diagnostic (UseDiag=1): what the interaction monitor finds and what each candidate answers
typedef bool (__fastcall *IsUsable_t)(void* self, void* edx, void* cand, void* usage, float* pos);
// angle (deg) from the view centre to the candidate's bounds: 0 when the view ray passes through them
static float UseViewAngle(void* cand, const float* pos) {
    uint8_t* h = cand && !IsBadReadPtr(cand, 4) ? *(uint8_t**)cand : nullptr;
    uint8_t* e = h && !IsBadReadPtr(h + 0xC, 4) ? *(uint8_t**)(h + 0xC) : nullptr;
    if (barge_hatch::ready && e && !g_swapQuery.offer.target && !IsBadReadPtr(h,sizeof(Handle)) &&
        RepairId(reinterpret_cast<Handle*>(h))==fc2vr::mission_hatch::Trigger &&
        !IsBadReadPtr(e+0x60,12) && fc2vr::mission_hatch::OnDeckOpening(
            g_useHeadO,UseDirection(),reinterpret_cast<const float*>(e+0x60))) return 0.f;
    float c[3], rad = 0; bool have = false;
    float mn[3]{},mx[3]{};
    if(PhysicsBounds(e,mn,mx)) {
        const float extent[3]={mx[0]-mn[0],mx[1]-mn[1],mx[2]-mn[2]};
        for(int k=0;k<3;++k) c[k]=.5f*(mn[k]+mx[k]);
        rad=.4f*std::sqrt(Dot3(extent,extent));
        have=true;
    }
    if (!have && pos) { memcpy(c, pos, 12); rad = 0.15f; have = true; }
    if (!have) return 1e9f;
    float v[3] = { c[0] - g_useHeadO[0], c[1] - g_useHeadO[1], c[2] - g_useHeadO[2] };
    float d = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (d <= rad) return 0;
    float a = acosf(fmaxf(-1.0f, fminf(1.0f, (v[0] * UseDirection()[0] + v[1] * UseDirection()[1] + v[2] * UseDirection()[2]) / d))) * 57.29578f;
    return fmaxf(0.0f, a - asinf(rad / d) * 57.29578f);
}
#include "arms_vehicle_entry.inl"
static bool __fastcall Use_IsUsable(void* self, void* edx, void* cand, void* usage, float* pos) {
    float cone = -1;
    bool handContact=false;
    if(g_swapQuery.offer.target) {
        const auto h=cand && !IsBadReadPtr(cand,4)?*(Handle**)cand:nullptr;
        if(!h || IsBadReadPtr(h,sizeof *h) || ((uint64_t(h->idHi)<<32)|h->idLo)!=g_swapQuery.offer.target) return false;
    }
    if (g_useThread == GetCurrentThreadId()) {
        uint8_t* h0 = cand && !IsBadReadPtr(cand, 4) ? *(uint8_t**)cand : nullptr;
        uint8_t* e0 = h0 && !IsBadReadPtr(h0 + 0xC, 4) ? *(uint8_t**)(h0 + 0xC) : nullptr;
        if (e0 && !IsBadReadPtr(e0 + 0x60, 12)) {
            const float* p0 = (const float*)(e0 + 0x60);
            float v[3] = { p0[0] - g_useHeadO[0], p0[1] - g_useHeadO[1], p0[2] - g_useHeadO[2] };
            float l = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
            const auto* handle=reinterpret_cast<const Handle*>(h0);
            if(!g_swapQuery.offer.target && l<12.f && !IsBadReadPtr(handle,sizeof *handle)
                && VehicleEntryAim(*handle,g_useCandPt)) {
                g_useCandOn=true;
            } else if (l > 0.05f && l < 4.0f) {
                handContact=!g_swapQuery.offer.target && l<1.5f && PalmAtFixture(p0) && !WeaponPickup(e0);
                if(g_c.useCone>0) cone=UseViewAngle(cand,p0);
                if (handContact || (cone>=0 && cone<=g_c.useCone)) { memcpy(g_useCandPt,p0,12); g_useCandOn = true; }
            }
        }
    }
    int asks0 = g_useAimAsks; g_useSetN = 0; g_useRec = true;
    bool r = ((IsUsable_t)A(0x1009D480))(self, edx, cand, usage, pos);
    g_useRec = false;
    if(r) r=RepairOfferAllowed(self,cand,usage);
    // v234: only offer what the view centre is on or near: the angle from the view centre to the object's bounds (the
    // physics box when it has one, else the use point it reports) must be within UseCenter - the same margin on all sides
    if (r && !handContact && g_c.useCenter > 0 && g_useThread == GetCurrentThreadId()) {
        float a = UseViewAngle(cand, pos);
        if (a > g_c.useCenter && !VehicleEntryWithinReach(cand,usage,pos)) r = false;
        static int nl = 0; if (nl < 20 && a < 1e8f) { ++nl; DLOG("use: candidate %.0f deg outside its bounds from the view centre -> %s", a, r ? "offered" : "not offered"); }
    }
    bool aimed = g_useCandOn; g_useCandOn = false;
    int asked = g_useAimAsks - asks0;
    if (g_c.useDiag && g_useThread == GetCurrentThreadId() && g_useDiagLen < (int)sizeof g_useDiagLine - 160) {
        uint8_t* h = cand && !IsBadReadPtr(cand, 4) ? *(uint8_t**)cand : nullptr;
        uint8_t* e = h && !IsBadReadPtr(h + 0xC, 4) ? *(uint8_t**)(h + 0xC) : nullptr;
        float d = -1, dz = 0, ad = -1;
        const float* ep = (e && !IsBadReadPtr(e + 0x60, 12)) ? (const float*)(e + 0x60) : nullptr;   // entity world matrix translation
        if (r && pos) ep = pos;
        if (ep) {
            float dx = ep[0] - g_useHeadO[0], dy = ep[1] - g_useHeadO[1]; dz = ep[2] - g_useHeadO[2]; d = sqrtf(dx * dx + dy * dy + dz * dz);
            if (d > 1e-3f) ad = acosf(fmaxf(-1.0f, fminf(1.0f, (dx * g_useHeadD[0] + dy * g_useHeadD[1] + dz * g_useHeadD[2]) / d))) * 57.29578f;
        }
        uint32_t vt = e && !IsBadReadPtr(e, 4) ? *(uint32_t*)e : 0;
        int eflag = e && !IsBadReadPtr(e + 0x70, 4) ? (int)((*(uint32_t*)(e + 0x70) >> 4) & 1) : -1;   // the monitor's own skip flag (0x1009D480)
        float hd = -1; if (ep) { float hx = ep[0] - g_useHand[0], hy = ep[1] - g_useHand[1], hz = ep[2] - g_useHand[2]; hd = sqrtf(hx * hx + hy * hy + hz * hz); }
        (void)vt;
        if (r && e) VehDescribe(e);
        g_useDiagLen += snprintf(g_useDiagLine + g_useDiagLen, sizeof g_useDiagLine - g_useDiagLen, " | %p %s %.2f m dz %+.2f %.0f deg off view, %.2f m from right hand, aim %s (asked %d), skip flag %d, answered by",
                                 (void*)e, r ? "USABLE" : "no", d, dz, ad, hd, aimed ? "on it" : "view", asked, eflag);
        for (int k = 0; k < g_useSetN && g_useDiagLen < (int)sizeof g_useDiagLine - 24; ++k)
            g_useDiagLen += snprintf(g_useDiagLine + g_useDiagLen, sizeof g_useDiagLine - g_useDiagLen, " %08x=%d (comp vt %08x)", g_useSetBy[k], g_useSetVal[k], g_useSetVt[k]);
        if (!g_useSetN) g_useDiagLen += snprintf(g_useDiagLine + g_useDiagLen, sizeof g_useDiagLine - g_useDiagLen, " nobody");
    }
    return r;
}
static bool RedirectKnownCall(uintptr_t site, uintptr_t want, void* fn, const char* what) {
    uint8_t* p=reinterpret_cast<uint8_t*>(site);
    if (!p || !want || p[0] != 0xE8 || (uintptr_t)p + 5 + *(int32_t*)(p + 1) != want) { LOG("%s: unexpected bytes, not applied", what); return false; }
    DWORD old;
    if (!VirtualProtect(p,5,PAGE_EXECUTE_READWRITE,&old)) return false;
    *(int32_t*)(p + 1) = (int32_t)((uintptr_t)fn - ((uintptr_t)p + 5));
    VirtualProtect(p, 5, old, &old); FlushInstructionCache(GetCurrentProcess(), p, 5);
    return true;
}
static bool PatchCallSite(uintptr_t va, uintptr_t callee, void* fn, const char* what) {
    return RedirectKnownCall(A(va),A(callee),fn,what);
}

#include "arms_barge_hatch.inl"

using PawnCommandState = uint8_t* (__fastcall*)(void*,void*);
static PawnCommandState nativeShotCommandState=nullptr;
static bool onFootShotViewInstalled=false;

bool IsolatesOnFootShotView() {
    return !freecam::BlocksGameplay() && onFootShotViewInstalled && xr::SessionRunning() && g_c.weaponInHand && g_pawn && controls::LocomotionControls()
        && !controls::PassiveRide() && !controls::VehicleMode() && !controls::MountedWeapon()
        && !controls::MortarControls();
}

static uint8_t* __fastcall ShotCommandState(void* pawn,void* edx) {
    if(pawn!=g_pawn || !IsolatesOnFootShotView()) return nativeShotCommandState(pawn,edx);
    // The following four stores enqueue the flat-screen aim kick in the pawn's
    // command state. The firing routine discards the returned pointer immediately
    // afterwards. Consume just those stores without disturbing the live commands.
    alignas(16) static thread_local uint8_t discardedKick[0xe4];
    return discardedKick;
}

static bool InstallOnFootShotView(uintptr_t base) {
    const bool gog=gameaddr::Detect()==gameaddr::GOG;
    const uintptr_t call=base+(gog?0x12fb5f:0x13072f);
    const uintptr_t getter=base+(gog?0x7d8b0:0x7e1b0);
    constexpr uint8_t stateGetter[]={0x8b,0x41,0x10,0x05,0x40,0x01,0x00,0x00,0xc3};
    // Verify all three floats and the dirty byte, plus the first independent
    // instructions after them, before substituting the destination.
    constexpr uint8_t stores[]={
        0xf3,0x0f,0x10,0x44,0x24,0x14,0xd9,0x44,0x24,0x18,0x05,0xd4,0,0,0,
        0xf3,0x0f,0x11,0x00,0xd9,0x58,0x04,0xf3,0x0f,0x10,0x44,0x24,0x1c,
        0xf3,0x0f,0x11,0x40,0x08,0x88,0x58,0x0c,0x8b,0x4e,0x54,0x8b,0x11,0x8b,0x42,0x20};
    if(memcmp((void*)getter,stateGetter,sizeof stateGetter) || memcmp((void*)(call+5),stores,sizeof stores))
        return false;
    nativeShotCommandState=reinterpret_cast<PawnCommandState>(getter);
    return RedirectKnownCall(call,getter,(void*)&ShotCommandState,"on-foot shot view");
}
#include "arms_ied.inl"
using MountStateBegin = void (__fastcall *)(uint8_t*,void*,void*,void*);
using MountStateOwner = void (__fastcall *)(uint8_t*,void*,void*,void**,uint8_t**);
using MountStateDuration = void (__fastcall *)(uint8_t*,void*,int,float,float,int);
static MountStateBegin o_mountStateBegin=nullptr;
static MountStateOwner g_mountStateOwner=nullptr;
static MountStateDuration g_mountStateDuration=nullptr;

static void __fastcall BeginTurretMount(uint8_t* state,void* edx,void* context,void* start) {
    o_mountStateBegin(state,edx,context,start);

    // weapons.gosm.xml uses Pawn_Generic_GetInTurret and times its end events
    // against MoveLayer 1. The stock begin registers that layer's completion
    // callback and disables the generic state clock at +0x61.
    constexpr uint32_t getInTurret=0xa2fa37a8;
    constexpr int completionLayer=1;
    if(*(const uint32_t*)(state+0x68)!=getInTurret || LoadingTransition()) return;
    const bool grip=controls::TurretMountGripPending();
    const auto layer=*(const int*)(state+0x80);
    static unsigned reports=0;
    if(reports++<12) LOG("turret: native get-in state grip=%d layer=%d animationClock=%d",grip,layer,state[0x61]!=0);
    const auto player=g_playerEntR;
    if(!player) return;
    void* pawn=nullptr;
    uint8_t* animation=nullptr;
    g_mountStateOwner(state,nullptr,context,&pawn,&animation);
    if(!animation) return;
    const auto handle=*(uint8_t* const*)(animation+8);
    if(!handle || *(uint8_t* const*)(handle+0xc)!=player) return;
    if(xr::SessionRunning()) {
        g_mountExitUntil=0;
        g_mountEnterUntil=GetTickCount64()+1600;
    }
    if(!grip || layer!=completionLayer) return;

    // Dunia's animation duration override advances the normal completion
    // callback and end events, including holstering before native attachment.
    constexpr float duration=.055f;
    if(state[0x61]) {
        const int moveState=*(const int*)(state+0x74+4*completionLayer);
        if(moveState<0) return;
        g_mountStateDuration(animation,nullptr,moveState,duration,duration,completionLayer);
    } else {
        auto& stateDuration=*(float*)(state+0x58);
        if(!std::isfinite(stateDuration) || stateDuration<=duration) return;
        stateDuration=duration;
    }
    LOG("turret: local grip entry animation requested at %.0f ms",duration*1000.f);
}

static bool InstallTurretSnapMount(PatchFn patch) {
    constexpr uint8_t begin[]={0x51,0x8b,0x44,0x24,0x0c,0x56,0x57,0x8b,0x7c,0x24,0x10,0x50,0x57,0x8b,0xf1};
    constexpr uint8_t owner[]={0x8b,0x4c,0x24,0x08,0x8b,0x44,0x24,0x04,0x85,0xc0,0x53};
    constexpr uint8_t duration[]={0xa1,0xf4,0x4c,0x55,0x11,0x8b,0x54,0x24,0x04,0x56,0x8b,0xf1};
    constexpr uint32_t beginRva=0x00cb06d0,ownerRva=0x00cb0570,durationRva=0x00511990;
    const auto address=[](uint32_t rva){return gameaddr::LocalAddress(g_base,0x10000000u+rva);};
    const auto* slot=reinterpret_cast<const uintptr_t*>(address(0x00eb28a0));
    if(!patch || !slot || *slot!=address(beginRva)
        || !gameaddr::LocalMatch(g_base,beginRva,begin,sizeof begin)
        || !gameaddr::LocalMatch(g_base,ownerRva,owner,sizeof owner)
        || !gameaddr::LocalMatch(g_base,durationRva,duration,sizeof duration)) return false;

    g_mountStateOwner=reinterpret_cast<MountStateOwner>(address(ownerRva));
    g_mountStateDuration=reinterpret_cast<MountStateDuration>(address(durationRva));
    // Intercept the implementation used by the base and derived state tables.
    // The six copied bytes end between instructions and have no relocations.
    return patch(address(beginRva),begin,6,reinterpret_cast<void*>(&BeginTurretMount),
        reinterpret_cast<void**>(&o_mountStateBegin));
}

// Guarded renderer adapters are separate from native animation/interaction ownership.
static bool PhysicalScopeEligible(uintptr_t weapon,uintptr_t graphics) {
    if(!g_csInit || !weapon || !graphics || !PhysicalScopesReady() || freecam::BlocksGameplay())return false;
    Lock();
    const bool ok=weapon==reinterpret_cast<uintptr_t>(g_curWeapon) && graphics==reinterpret_cast<uintptr_t>(g_wGfx)
        && g_c.weaponInHand && g_c.weaponFollow && fc2vr::physical_scope::Find(g_typeKey)
        && reinterpret_cast<void*>(weapon)!=stowed::hiddenWeapon.load();
    Unlock();return ok;
}
#include "arms_late.inl"
void ResetBodyPose() {
    if(!g_csInit) return;
    // Retire presentation samples only. No old bone pointers are dereferenced
    // and the native seat, inventory and interaction ownership remain live.
    Lock();
    g_bodyHistory.ClearSamples();
    g_frame={};g_frameUsage={};g_gearSample={};g_legRequest={};g_legGround={};
    g_shotValid=false;g_rayTick=g_scopeTick=0;g_weaponRecoil={};
    comfort_skin::owner=nullptr;comfort_skin::published.worker=nullptr;
    for(auto& p:late::poses) p.count=0;
    for(auto& s:late::skins) s.output=nullptr;
    for(auto& w:late::worlds) w.source.body=0;
    for(auto& w:late::markerWorlds) w.source.body=0;
    late::handSkin.worker=nullptr;
    late::physicalLens.valid=false;late::boltSeat.graphics=0;
    if(controls::NormalControls() && !controls::VehicleMode() && !controls::MountedWeapon() && !Swimming() && !ClimbingActive()){
        controls::RequestStandingReset();
        g_uprightRequest.store(GetTickCount64());
    }else g_uprightRequest.store(0);
    g_recoveryEye={};
    ++g_poseRevision;
    Unlock();
    AcquireSRWLockExclusive(&g_transferPoseLock);
    for(auto& pose:g_transferPose)pose.bones=nullptr;
    ReleaseSRWLockExclusive(&g_transferPoseLock);
}
// Match the fingertips to the wrist and reflection plane that produced the visible glove.
static bool MirrorDashboardPad(const Bone* bones,int count,int role,fc2vr::tracking::Vec3& pad) {
    using namespace fc2vr::tracking;
    Lock();
    const auto& rig=late::handSkin;
    const int wrist=rig.wristIndex[role];
    bool valid=rig.worker && int(rig.count)==count && wrist>=0 && wrist<count;
    if(valid) {
        const auto pose=late::Affine(late::Read(bones[wrist].model));
        const auto axis=rig.lateral[role];
        valid=late::Near(pose,rig.wristModel[role]) && std::fabs(DotProduct(axis,axis)-1.f)<.01f;
        if(valid) pad=Subtract(pad,Scale(axis,2.f*DotProduct(Subtract(pad,Read3(pose.data()+12)),axis)));
    }
    Unlock();
    return valid;
}
// ---------------------------------------------------------------- install
#if defined(FC2VR_PURSUIT_TRACE)
#include "arms_pursuit_trace.inl"
#endif
#include "arms_stealth.inl"
#include "arms_gps_pursuit.inl"

void Install(uintptr_t base, const Config& c, PatchFn patch) {
    g_base = base; g_c = c;
#if defined(FC2VR_PURSUIT_TRACE)
    pursuit_trace::Install(patch);
#else
    gps_pursuit::Install(patch);
#endif
    LOG("parity-115: shared GOG/Steam notebook, presentation, interaction and motion profiles");
    InterlockedExchange(&g_notebookGripValue,c.gripInteract!=0);
    InterlockedExchange(&g_notebookGripRequest,-1);
    const bool knownImage=BodyYawImageSupported();
    if(knownImage && gameaddr::Verified()){
        const unsigned char owner[]={0x8d,0x46,4,0x52,0x50,0x8d,0x4b,0xfc,0x89,0x7c,0x24,0x38,0x89,0x7c,0x24,0x3c,0xe8,9,0xef,0xff,0xff};
        const bool steam=gameaddr::Detect()==gameaddr::Steam;
        const unsigned char first[]={0xe8,uint8_t(steam?0x10:0xe0),uint8_t(steam?0xdc:0xdb),0xff,0xff,0xd9,0x5c,0x24,0x48};
        bool enabled=!memcmp((void*)(base+gameaddr::LocalRva(0x524e52)),owner,sizeof owner)
            && !memcmp((void*)(base+gameaddr::LocalRva(0x52416b)),first,sizeof first)
            && RedirectKnownCall(base+gameaddr::LocalRva(0x524e52)+16,base+gameaddr::LocalRva(0x523d70),(void*)foliage_bend::query,"foliage owner")
            && RedirectKnownCall(base+gameaddr::LocalRva(0x52416b),base+gameaddr::LocalRva(0x521d50),(void*)foliage_bend::score,"foliage overlap");
        LOG("foliage bend installed=%d playerScale=0.25",int(enabled));
    }
    onFootShotViewInstalled=knownImage && InstallOnFootShotView(base);
    LOG("on-foot shot view: native firing command isolated=%d",int(onFootShotViewInstalled));
    LOG("turret: local grip entry duration hook=%d",knownImage && InstallTurretSnapMount(patch));
    g_physicalTurretSupported=knownImage;
    if(g_physicalTurretSupported) {
        constexpr uint8_t selected[]={0x8b,0x77,0x10,0x83,0x46,0x08,0xff,0x8d,0x5f,0x10,0x75,0x10};
        const uintptr_t selectedSite=g_base+(gameaddr::Detect()==gameaddr::GOG?0x9d8f7:0x9e717);
        const auto cast=(const uint8_t*)(gameaddr::LocalAddress(g_base,0x100C15D0));
        g_physicalTurretSupported=cast && !memcmp((void*)selectedSite,selected,sizeof selected) &&
            cast[0]==0x83 && cast[1]==0x3d && *(const uint32_t*)(cast+2)==gameaddr::LocalAddress(g_base,0x10F2E01C);
        constexpr uint8_t copy[]={0x8d,0x43,0x08,0x50,0x8d,0x4f,0x20,0xe8};
        constexpr uint8_t point[]={0xd9,0x43,0x24,0xd9,0x5f,0x3c,0xd9,0x43,0x28,0xd9,0x5f,0x40,0xd9,0x43,0x2c,0xd9,0x5f,0x44};
        const auto record=(const uint8_t*)(g_base+(gameaddr::Detect()==gameaddr::GOG?0x9cbb2:0x9d9d2));
        g_useRecordSupported=!memcmp(record,copy,sizeof copy) && !memcmp(record+12,point,sizeof point);
    }
    LOG("motion-113 physical turret target adapter: exact image and native helpers verified=%d",g_physicalTurretSupported);
    g_defaultBodyFollow=int(c.bodyFollowHead);
    g_bodyYawSupported=knownImage;
    if(int(c.headsetBodyYaw)){
        g_bodyYawSupported=knownImage;
        // Native yaw and render-only torso rotation must not both turn the rig.
        // Retain the visual fallback if the exact native image is unsupported.
        if(g_bodyYawSupported) g_c.bodyFollowHead=0;
        LOG("body-yaw configured enabled=1 exactSupportedImage=%d; default=off",g_bodyYawSupported);
    }
    LoadNativePistolPoses();
    LoadNativeShellPose();
    SetManualSpasPump(g_c.manualSpasPump);
    LoadNativeHandPoses("fc2vr_native_crossbow_grip.bin",g_crossbowHold);
    const bool specialPoses=LoadNativeHandPoses("fc2vr_native_special_reload_pose.bin",special_reload::poses);
    if(const auto* fingers=special_reload::poses.Find(3))
        special_reload::crossbowGrip=fc2vr::crossbow_loading::GripPose(*fingers);
    {
        uint8_t poseBytes[fc2vr::mortar::AuthoredPose::FileBytes+1];
        const auto poseSize=ReadNativePoseFile("fc2vr_native_mortar_pose.bin",poseBytes,sizeof poseBytes);
        const bool pose=fc2vr::mortar::ParseAuthoredPose(poseBytes,poseSize,special_reload::mortarPose);
        const auto table=gameaddr::LocalAddress(g_base,0x10d9fc00);
        const auto signal=gameaddr::LocalAddress(g_base,0x1019d780);
        const uint8_t request[]={0xc6,0x46,0x78,0x01,0xf3,0x0f,0x11,0x86,0x98,0x00,0x00,0x00};
        const uint8_t viewGetter[]={0x8b,0x41,0x10,0x05,0xd0,0x02,0x00,0x00,0xc3};
        const uint8_t viewSelect[]={0xe8,0x9a,0x1f,0xee,0xff,0xf6,0x40,0x04,0x04,0x74,0x05,0x83,0xc0,0x54,0xeb,0x03,0x83,0xc0,0x38};
        const bool guard=gameaddr::LocalMatch(g_base,0x0019da84,request,sizeof request);
        const bool dispatch=table && signal && !IsBadReadPtr((void*)table,0x40)
            && *(const uintptr_t*)(table+0x3c)==signal;
        special_reload::mortarType=guard && dispatch?table:0;
        special_reload::mortarLookSupported=special_reload::mortarType
            && gameaddr::LocalMatch(g_base,0x0007d8c0,viewGetter,sizeof viewGetter)
            && gameaddr::LocalMatch(g_base,0x0019b921,viewSelect,sizeof viewSelect);
        constexpr uint8_t attackView[]={0x8b,0x41,0x10,0x05,0x40,0x01,0x00,0x00,0xc3};
        special_reload::mortarRangeSupported=special_reload::mortarLookSupported
            && gameaddr::LocalMatch(g_base,0x0007d8b0,attackView,sizeof attackView)
            && gameaddr::LocalMatch(g_base,0x0019cf77,special_reload::mortarRangeSelector,sizeof special_reload::mortarRangeSelector)
            && gameaddr::LocalMatch(g_base,0x0019d149,special_reload::mortarRangePitch,sizeof special_reload::mortarRangePitch);
        LOG("mortar: native deployment guard=%d dispatch=%d authored rig and shell=%d",guard,dispatch,pose);
        LOG("mortar: native aim view verified=%d range verified=%d",
            special_reload::mortarLookSupported,special_reload::mortarRangeSupported);
    }
    LOG("reload-190: special reload pose records %u",specialPoses?unsigned(special_reload::poses.count):0);
    const bool magGrip=LoadNativeHandPoses("fc2vr_native_magazine_poses_extended.bin",manual_pistol::magazinePoses)
        || LoadNativeHandPoses("fc2vr_native_magazine_poses.bin",manual_pistol::magazinePoses);
    LoadNativeHandPoses("fc2vr_native_pistol_magazine_pickup.bin",manual_pistol::magazinePickupPoses);
    manual_pistol::haveChargingAnchors=LoadNativeHandPoses("fc2vr_native_charging_grips_extended.bin",manual_pistol::chargingPoses)
        || LoadNativeHandPoses("fc2vr_native_charging_grips.bin",manual_pistol::chargingPoses);
    const bool chargingGrip=manual_pistol::haveChargingAnchors
        || LoadNativeHandPoses("fc2vr_native_charging_poses.bin",manual_pistol::chargingPoses);
    LOG("reload-170: authored grips magazines=%u pickup=%u charging=%u wrist anchors=%d",
        magGrip?unsigned(manual_pistol::magazinePoses.count):0,unsigned(manual_pistol::magazinePickupPoses.count),
        chargingGrip?unsigned(manual_pistol::chargingPoses.count):0,
        manual_pistol::haveChargingAnchors);
    if(!native_throw::Init())LOG("throw-150: native model adapter unavailable; native image contract did not match");
    LOG("playability-10: WorldBodyOcclusion=%d native setter verified=%d LegMotionTrace=%d",
        c.worldBodyOcclusion,InitWorldBodyOcclusion(),c.legMotionTrace);
    LOG("body-holsters-146: typed native inventory visibility adapter verified=%d",stowed::Init());
    LOG("playability-12: WalkingLegs=%d base alignment freePalm=%d weaponPalm=%d macheteRoll=%.1f; Quest automatic=%d freePalm=%d weaponPalm=%d rollOffset=%.1f",c.walkingLegs,c.freeHandPalmAnchor,c.weaponPalmAnchor,c.macheteRoll,c.questAlignment.automatic,c.questAlignment.freePalm,c.questAlignment.weaponPalm,c.questAlignment.macheteRollOffset);
    if (!g_csInit) { InitializeCriticalSection(&g_cs); g_csInit = true; }
    for (int i = 0; i < 21; ++i) g_slot[i] = -1;
    if (!c.weaponInHand && !c.aimFromController && !c.dump && !int(c.headsetBodyYaw)) { LOG("arms: off"); return; }
    InstallPresentation(patch);
    physical_scope_native::Install(reinterpret_cast<HMODULE>(base),patch,&PhysicalScopeEligible);
    static const uint8_t pro[6] = { 0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF0 };   // push ebp; mov ebp,esp; and esp,-16
    bool a = patch(A(0x10693C00), pro, 6, (void*)&Hook_CamUpdate, (void**)&o_CamUpdate);
    g_swimSupported=a && InstallSwimming();
    LOG("swimming-229: native motion installed=%d, physical strokes=%d",g_swimSupported,g_c.motionSwimming);
    InterlockedExchange(&g_notebookGripReady,a);
    if(a && c.cameraKickTrace==1) LOG("onfoot-13: camera kick trace requested=%d installed=%d",c.cameraKickTrace,InstallCameraKickTrace(patch));
    bool b = patch(A(0x103322C0), pro, 6, (void*)&Hook_Hier, (void**)&o_Hier);
    bool d = patch(A(0x1064EC50), pro, 6, (void*)&Hook_HierJob, (void**)&o_HierJob);
    const bool pumpAudio=InstallPumpAudio(base,knownImage);
    InstallVehicleRepair(a && b && d && c.handGrab && c.weaponInHand,patch,late::originalPublish);
    cockpit_wheel::original=g_vehiclePartPublisher;
    // Keep native mounted-shot feedback available with controller redirection disabled.
    bool e = patch(A(0x10112600), pro, 6, (void*)&Hook_PlayerShot, (void**)&o_PlayerShot);
    if (e && c.aimFromController) LOG("arms: native two-handed spread profiles %s", InstallSpreadProfile(base, patch) ? "active" : "unavailable");
    bool pj = (c.aimFromController || (knownImage && c.weaponInHand)) ? patch(A(0x101998F0), pro, 6, (void*)&Hook_ProjAim, (void**)&o_ProjAim) : false;
    LOG("arms: projectile aim hook %d", pj);
    if (c.aimFromController && gameaddr::Verified())
        LOG("IED: native controller placement and toss adapters verified=%d",ied::Install());
    LOG("arms: weapon pose hook %d", patch(A(0x1061FB70), pro, 6, (void*)&Hook_PoseBones, (void**)&o_PoseBones));
    if(gameaddr::Verified()) {
        const auto phoneTable=gameaddr::LocalAddress(g_base,0x10E113F0);
        const auto phoneUpdate=gameaddr::LocalAddress(g_base,0x106DD310);
        if(phoneTable && phoneUpdate && *reinterpret_cast<const uintptr_t*>(phoneTable+0x10)==phoneUpdate)
            g_phoneStrategyType=phoneTable;
        static const uint8_t mapUpdateHead[]={0xd9,0x44,0x24,0x04,0x83,0xec,0x14};
        const auto table=gameaddr::LocalAddress(g_base,0x10E11B68);
        const auto update=gameaddr::LocalAddress(g_base,0x106E76D0);
        if(table && update && *reinterpret_cast<const uintptr_t*>(table+0x10)==update) {
            g_mapStrategyType=table;
            const bool watched=patch(update,mapUpdateHead,sizeof mapUpdateHead,
                (void*)&Hook_MapUpdate,(void**)&o_MapUpdate);
            const bool equip=patch(A(0x106EFB40),pro,sizeof pro,(void*)&Hook_EquipMono,(void**)&o_EquipMono);
            LOG("arms: monocular map update hook=%d equip hook=%d",watched,equip);
        }
    }
    { static const uint8_t proB[5] = { 0x83, 0xEC, 0x08, 0x56, 0x57 };   // sub esp,8; push esi; push edi
        LOG("arms: colour filter off hook %d", patch(A(0x101177D0), proB, 5, (void*)&Hook_EnvBloom, (void**)&o_EnvBloom)); }
    LOG("arms: rim light off hook %d", patch(A(0x10119100), pro, 6, (void*)&Hook_EnvLight, (void**)&o_EnvLight));
    if (!c.gameAimAssist) { static const uint8_t proH[10] = { 0x8B, 0x44, 0x24, 0x04, 0x81, 0xEC, 0x80, 0x00, 0x00, 0x00 };   // mov eax,[esp+4]; sub esp,80h
        LOG("arms: game aim assist off hook %d", patch(A(0x107DA700), proH, 10, (void*)&Hook_AimHelp, (void**)&o_AimHelp)); }
    bool upstreamInteraction = false;
    if (c.useFromHead || c.handGrab) {
        static const uint8_t proU[6] = { 0x81, 0xEC, 0xC4, 0x00, 0x00, 0x00 };   // sub esp,0C4h
        bool u1 = patch(A(0x1009E460), proU, 6, (void*)&Hook_UseMon, (void**)&o_UseMon);
        g_gripMonitorInstalled=u1 && g_useRecordSupported;
        upstreamInteraction = u1 && c.useFromHead;
    }
    if(c.useFromHead) {
        const bool u1=upstreamInteraction;
        bool u2 = u1 && PatchCallSite(0x1009CF12, 0x1048DCE0, (void*)&Use_BoxQuery, "interaction box");
        bool u3 = u1 && PatchCallSite(0x1009D010, 0x1048DCB0, (void*)&Use_SphereQuery, "interaction sphere");
        bool u4 = u1 && PatchCallSite(0x1009DC8C, 0x1009D480, (void*)&Use_IsUsable, "interaction usable check");
        { static const uint8_t proC[7] = { 0x8B, 0x44, 0x24, 0x04, 0x83, 0xEC, 0x60 };   // mov eax,[esp+4]; sub esp,60h
          LOG("arms: pickup view check from the head %d", patch(A(0x106C4E90), proC, 7, (void*)&Hook_CaseCheck, (void**)&o_CaseCheck)); }
        if (c.useDiag) { static const uint8_t proS[7] = { 0x8A, 0x44, 0x24, 0x04, 0x88, 0x41, 0x34 };
            LOG("arms: usable-answer probe %d", patch(A(0x102DC380), proS, 7, (void*)&Hook_SetUsable, (void**)&o_SetUsable)); }
        LOG("arms: interaction from the head: monitor %d, box %d, sphere %d, check %d (diagnostic %d)", u1, u2, u3, u4, c.useDiag);
    }
    {   static const uint8_t proP[6] = { 0x83, 0xEC, 0x18, 0x56, 0x8B, 0xF1 };   // sub esp,18h; push esi; mov esi,ecx
        bool m1 = patch(A(0x1072C260), pro, 6, (void*)&Hook_MonoUpd, (void**)&o_MonoUpd);
        bool m2 = patch(A(0x1010D780), proP, 6, (void*)&Hook_AimPos, (void**)&o_AimPos);
        bool m3 = patch(A(0x1010D850), pro, 6, (void*)&Hook_AimRot, (void**)&o_AimRot);
        LOG("arms: monocular tag ray hooks %d %d %d", m1, m2, m3);
        if(m2 && c.useFromHead) LOG("barge mission: headset targeting ready=%d (%s)",barge_hatch::Install(patch),gameaddr::Name());
        // Both adapters own the same native monitor. Never detour it twice.
        const bool interaction=m2 && m3 && !upstreamInteraction && InstallInteractionUpdate(patch);
        LOG("arms: headset interaction targeting %d (requested %d, %s)",interaction,c.headInteraction,gameaddr::Name()); }
    { bool h1 = patch(A(0x104DF850), pro, 6, (void*)&Hook_EntSetA, (void**)&o_EntSetA), h2 = patch(A(0x104DF440), pro, 6, (void*)&Hook_EntSetB, (void**)&o_EntSetB), h3 = patch(A(0x100D7B10), pro, 6, (void*)&Hook_QuatMat, (void**)&o_QuatMat); LOG("arms: crossbow caller diagnostics %d %d %d", h1, h2, h3); }
    if(gameaddr::Verified()) {
        const uintptr_t getter=base+(gameaddr::Detect()==gameaddr::GOG?0x12DD90u:0x12E940u);
        unsigned char bytes[sizeof fc2vr::weapons::JamAccessor]{};
        g_jamSupported=fc2vr::diagnostics::CopyReadable(getter,bytes,sizeof bytes)==sizeof bytes
            && !memcmp(bytes,fc2vr::weapons::JamAccessor,sizeof bytes);
        static const uint8_t attachmentPrologue[]={0x55,0x8B,0xEC,0x83,0xE4,0xF0,0x83,0xEC,0x44};
        const bool attachment=patch(A(0x105530F0),attachmentPrologue,sizeof attachmentPrologue,
            (void*)&Hook_AttachmentMatrix,(void**)&o_AttachmentMatrix);
        const bool gog=gameaddr::Detect()==gameaddr::GOG;
        const uintptr_t sound=base+(gog?0x5187A0u:0x526660u);
        const uintptr_t invalid=base+(gog?0xDFA6BCu:0xE82B14u);
        uint32_t sentinels[2]{};
        const bool silentPath=fc2vr::diagnostics::CopyReadable(invalid,sentinels,sizeof sentinels)==sizeof sentinels
            && sentinels[0]==UINT32_MAX && sentinels[1]==UINT32_MAX;
        const bool audio=silentPath && patch(sound,fc2vr::weapons::SoundEventPlayPrologue,
            sizeof fc2vr::weapons::SoundEventPlayPrologue,(void*)&Hook_AnimationSound,(void**)&o_AnimationSound);
        const bool pumpCasing=InstallPumpCasing(base,knownImage,patch);
        InstallManualPump(base,knownImage,attachment && audio && pumpAudio && pumpCasing,patch);
        special_reload::InstallBulletCase(base,knownImage,patch);
        manual_pistol::Install(base,knownImage,patch);
        if(late::installed)manual_launcher::Init();
        const uint8_t attachmentOrigin[]={0x80,0xbb,0xc5,0x00,0x00,0x00,0x00};
        const uint8_t attachmentUpdate[]={0xe8,0xaa,0xf9,0xff,0xff,0x0f,0x28,0x46,0x40,0x0f,0x29,0x44,0x24,0x60};
        if(attachment && gameaddr::LocalMatch(base,0x00545663,attachmentOrigin,sizeof attachmentOrigin)
            && gameaddr::LocalMatch(base,0x00545871,attachmentUpdate,sizeof attachmentUpdate))
            mortarAttachmentReturn=gameaddr::LocalAddress(base,0x10545871)+5;
        special_reload::mortarManualLoad=special_reload::InstallMortarReload(base,mortarAttachmentReturn!=0,
            manual_launcher::pawnFor,manual_launcher::lookup,manual_launcher::manager);
        LOG("mortar: manual transfer gates=%d held ammo cycle=%d",special_reload::mortarManualLoad,
            special_reload::mortarAttachRound!=nullptr);
        special_reload::mortarShotSupported=special_reload::mortarManualLoad && special_reload::mortarRangeSupported
            && special_reload::InstallMortarShot(base);
        LOG("mortar: shared VR preview and launch verified=%d",special_reload::mortarShotSupported);
        physical_unjam::Install(base,knownImage,patch);
        no_jam::Install(base,knownImage,patch);
        LOG("weapon-138: native jam reader=%d, held attachment publication=%d, selective Ithaca animation audio=%d",g_jamSupported,attachment,audio);
    }
    const bool reloadReady=InstallReloadDetour();
    LOG("arms: reload detour %d", reloadReady);
    { static const uint8_t proA[8] = { 0x8B, 0x44, 0x24, 0x04, 0x83, 0xF8, 0xFF, 0x56 }; LOG("arms: animation event hook %d", patch(A(0x101FA340), proA, 8, (void*)&Hook_AnimEvt, (void**)&o_AnimEvt)); }
    static const uint8_t proW[7] = { 0xD9, 0x44, 0x24, 0x04, 0x83, 0xEC, 0x08 };   // fld [esp+4]; sub esp,8
    bool w = patch(A(0x1072DFD0), proW, 7, (void*)&Hook_WatchUpd, (void**)&o_WatchUpd);
    static const uint8_t proR[10] = { 0x56, 0x8B, 0xF1, 0x83, 0xBE, 0x64, 0x01, 0x00, 0x00, 0x00 };   // push esi; mov esi,ecx; cmp [esi+0x164],0
    bool sr = patch(A(0x10544380), proR, 10, (void*)&Hook_CharSetRot, (void**)&o_CharSetRot);
    bool th = patch(A(0x101AA3A0), pro, 6, (void*)&Hook_ThrowCalc, (void**)&o_ThrowCalc);
    static const uint8_t proD[7] = { 0x8B, 0x44, 0x24, 0x04, 0x83, 0xEC, 0x0C };   // mov eax,[esp+4]; sub esp,0Ch
    bool sd = patch(A(0x10547600), proD, 7, (void*)&Hook_SetDriver, (void**)&o_SetDriver);
    bool ru = patch(A(0x104B4D60), pro, 6, (void*)&Hook_RagUpd, (void**)&o_RagUpd);
    static const uint8_t proP[5] = { 0x8B, 0x49, 0x2C, 0x8B, 0x01 };   // mov ecx,[ecx+2Ch]; mov eax,[ecx]
    bool pm = patch(A(0x10493920), proP, 5, (void*)&Hook_ProxyMove, (void**)&o_ProxyMove);
    g_notebookArmsReady=knownImage && a?kNotebookArmsMask:notebook::Mask{};
    if(!manual_pistol::supported)
        g_notebookArmsReady&=~(notebook::Bit(notebook::Id::ChargingInput)|notebook::Bit(notebook::Id::PistolReload)
            |notebook::Bit(notebook::Id::RifleReload)|notebook::Bit(notebook::Id::ShotgunReload));
    if(!physical_unjam::supported) g_notebookArmsReady&=~notebook::Bit(notebook::Id::PhysicalUnjam);
    if(!VehicleRepairSupported()) g_notebookArmsReady&=~notebook::Bit(notebook::Id::ManualRepair);
    if(!o_EnvBloom) g_notebookArmsReady&=~notebook::Bit(notebook::Id::NoColorFilter);
    if(!o_EnvLight) g_notebookArmsReady&=~notebook::Bit(notebook::Id::NoRimLight);
    if(!(sd && ru && pm)) g_notebookArmsReady&=~notebook::Bit(notebook::Id::NpcGrab);
    LOG("arms: NPC grab %d (ragdoll driver hook %d, ragdoll update hook %d, movement hook %d)", int(c.npcGrab), sd, ru, pm);
    LOG("arms: throw hook %d", th);
    LOG("arms: orientation hook %d", sr);
    LOG("arms: watch hook %d", w);
    LOG("arms: hooks camera %d hierarchy %d hierarchy-job %d shots %d (weapon in hand %d, aim from controller %d)", a, b, d, e, c.weaponInHand, c.aimFromController);
}
bool ProjectileReloadActive() { return GetTickCount64() < g_diagUntil; }
bool MotionGestureBusy() { return g_reloadOn || ProjectileReloadActive() || InterlockedCompareExchange(&g_climbActive,0,0)!=0; }
bool IsLocalPawn(const void* pawn) { return pawn && pawn==g_pawn; }
void* LocalPawnIdentity() { return g_pawn; }
float AimDistance() { return g_aimTick && GetTickCount() - g_aimTick < 300 ? g_aimDist : 0.0f; }
bool SightRay(float o[3], float d[3], RayContext* context,bool throughScope) { if (freecam::BlocksGameplay() || !g_csInit) return false; fc2vr::authority::Stamp source; void* weapon;
    Lock(); bool ok = g_shotValid && g_rayTick && GetTickCount()-g_rayTick < 200; source = g_shotSource; weapon = g_shotWeapon;
    const bool optic=throughScope && g_opticRay;
    if(throughScope && g_trackedOptic && !optic) ok=false;
    memcpy(o,optic?g_opticRefO:g_rayRefO,12);memcpy(d,optic?g_opticRefD:g_rayRefD,12);
    if (context) *context = {source,weapon}; Unlock(); return ok && ShotCurrent(source,weapon); }
bool SightFrame(float o[3], float d[3], float u[3]) {   // v234: the sight line plus its up direction, fixed to the held weapon (ref frame)
    if (freecam::BlocksGameplay() || !g_csInit) return false; Lock(); bool ok = g_rayTick && GetTickCount() - g_rayTick < 200; memcpy(o, g_rayRefO, 12); memcpy(d, g_rayRefD, 12); memcpy(u, g_rayRefU, 12); Unlock(); return ok; }
static bool MonoAimRay(float o[3], float d[3]) {
    if (freecam::BlocksGameplay() || !g_inMonoUpd || !controls::MonocularAtFace() || !g_csInit) return false;
    Lock(); bool ok = g_scopeTick && GetTickCount() - g_scopeTick < 250; memcpy(o, g_scopeO, 12); memcpy(d, g_scopeD, 12); Unlock();
    return ok;
}
// v216: the drawn monocular moved with the scope camera, right before the scope view is drawn (same frame: no lag).
void MonoRenderFix(const float game[16], const float posed[16]) {
    uint8_t* gfx = g_monoGfx;
    if (!gfx || !controls::MonocularAtFace() || IsBadWritePtr(gfx + 0x170, 64)) return;
    static float lastW[16], lastBase[16]; static bool wrote = false;
    float cur[16]; memcpy(cur, gfx + 0x170, 64);
    if (wrote && !memcmp(cur, lastW, 64)) memcpy(cur, lastBase, 64);   // the game didn't place it again since our write
    else memcpy(lastBase, cur, 64);
    M4 Wm, G, P, iG; memcpy(Wm.m, cur, 64); memcpy(G.m, game, 64); memcpy(P.m, posed, 64);
    float w3[4] = { Wm.m[0][3], Wm.m[1][3], Wm.m[2][3], Wm.m[3][3] };
    M4* ms[3] = { &Wm, &G, &P }; for (M4* m : ms) { m->m[0][3] = m->m[1][3] = m->m[2][3] = 0; m->m[3][3] = 1; }
    if (!Inv(G, iG)) return;
    M4 o = Mul(Mul(Wm, iG), P);
    o.m[0][3] = w3[0]; o.m[1][3] = w3[1]; o.m[2][3] = w3[2]; o.m[3][3] = w3[3];
    memcpy(gfx + 0x170, o.m, 64); memcpy(lastW, o.m, 64); wrote = true;
}
bool MonoEquipped() { return g_monoAt != nullptr; }
bool MonoTarget() { return g_monoTarget && GetTickCount() - g_monoTargetTick < 300; }
void SetScopeRay(const float o[3], const float d[3], const RayContext& context,
                 fc2vr::tracking::Vec3 displayedOrigin,fc2vr::tracking::Vec3 displayedDirection) {
    if (!g_csInit) return;
    Lock();
    memcpy(g_scopeO,o,12);memcpy(g_scopeD,d,12);
    g_scopeKeepsShotOrigin=false;
    g_displayedScope={displayedOrigin,displayedDirection};
    g_scopeSource=context.source;g_scopeWeapon=context.weapon;g_scopeTick=GetTickCount();
    Unlock();
}
bool AdjustScopeReference(float origin[3],float direction[3],const RayContext& context) {
    if(!g_csInit || !optic_trials::Stabilization() || !ShotCurrent(context.source,context.weapon))return false;
    Lock();
    bool adjusted=false;
    if(context.weapon==g_adsAim.weapon && g_shotWeapon==context.weapon &&
       fc2vr::authority::SameContext(context.source,g_adsAim.source,1)) {
        const auto& basis=g_adsAim.gameplay;
        float worldO[3],worldD[3];
        Put3(worldO,basis.Position(Read3(origin)));Put3(worldD,basis.Direction(Read3(direction)));
        if(ApplyAdsAimLocked(worldO,worldD)) {
            Put3(origin,basis.ReferencePosition(Read3(worldO)));Put3(direction,basis.ReferenceDirection(Read3(worldD)));
            adjusted=true;
        }
    }
    Unlock();
    return adjusted;
}
void SetSniperGunstockEnabled(bool enabled){optic_trials::SetGunstock(enabled);}
bool AdsPresentationReady(){return late::installed;}
bool PhysicalScopesReady(){return physical_scope_native::Ready()&&late::installed;}
uint32_t PhysicalScopeWeaponKey(const void* weapon){
    if(!g_csInit || !weapon)return 0;Lock();
    const uint32_t key=weapon==g_curWeapon && g_c.weaponFollow
        && fc2vr::physical_scope::Find(g_typeKey) && weapon!=stowed::hiddenWeapon.load()
        && physical_scope_native::CanTrack(reinterpret_cast<uintptr_t>(weapon),reinterpret_cast<uintptr_t>(g_wGfx))?g_typeKey:0;
    Unlock();return key;
}
bool PhysicalScopeOwnsZoom(const void* weapon) {
    return physical_scope_native::Enabled() && PhysicalScopeWeaponKey(weapon)!=0;
}
void EnablePhysicalScopes(bool enabled){
    if(physical_scope_native::Enabled()==enabled)return;
    physical_scope_native::Enable(enabled);
    if(!enabled)ClearPhysicalScopeRay();
}
void SetPhysicalScopeRay(const float direction[3],const RayContext& context,fc2vr::tracking::Vec3 gameplayOrigin) {
    if(!g_csInit||!physical_scope_native::Enabled()||!direction
        ||!std::isfinite(direction[0])||!std::isfinite(direction[1])||!std::isfinite(direction[2]))return;
    const float length=direction[0]*direction[0]+direction[1]*direction[1]+direction[2]*direction[2];
    if(length<.99f||length>1.01f||!ShotCurrent(context.source,context.weapon))return;
    Lock();
    if(context.weapon==g_curWeapon&&fc2vr::physical_scope::Find(g_typeKey)) {
        memcpy(g_scopeD,direction,12);g_scopeKeepsShotOrigin=true;
        Put3(g_scopeO,gameplayOrigin);g_displayedScope={gameplayOrigin,Read3(direction)};
        g_scopeSource=context.source;g_scopeWeapon=context.weapon;g_scopeTick=GetTickCount();
    }
    Unlock();
}
void ClearPhysicalScopeRay() {
    if(!g_csInit)return;
    Lock();
    if(g_scopeKeepsShotOrigin){g_scopeTick=0;g_scopeKeepsShotOrigin=false;}
    Unlock();
}
void ClearScopeRay() { if (!g_csInit) return; Lock(); g_scopeTick=0; Unlock(); }
bool ScopedWeaponPose(const void* weapon) {
    return weapon && weapon==g_curWeapon && g_c.weaponFollow
        && (fc2vr::presentation::ScopedWeaponForegrip(g_typeKey,HeldLauncherRig()).x>0
            || g_typeKey==fc2vr::special_reload::DartHoldKey || g_typeKey==fc2vr::launchers::MglHoldKey);
}
bool WeaponVisibleForHud() {
    void* const weapon=g_curWeapon;
    return weapon && weapon!=stowed::hiddenWeapon.load();
}
bool IedHandAim() { return ied::installed; }
int IedMode(uintptr_t& owner) {
    owner=0;
    if (!g_csInit) return -1;
    Lock();
    const uintptr_t current=(uintptr_t)g_curWeapon;
    if (g_iedMode>=0 && g_equippedWeapon.IedFor(current) && (void*)current!=stowed::hiddenWeapon.load())
        owner=current;
    const int mode=owner ? g_iedMode : -1;
    Unlock();
    return mode;
}
void* CurrentWeapon() { return g_curWeapon; }
fc2vr::weapons::Identity EquippedWeapon() {
    if (!g_csInit) return {};
    Lock(); auto identity=g_equippedWeapon; Unlock(); return identity;
}
// v234 test 70: whether the held weapon is a melee weapon (its strategy is the melee one, vtable 0x10E21DE0): 1 yes,
// 0 no, -1 nothing held / not readable. The machete used to be taken from the weapon-slot guess, which a game-side
// switch can leave on the machete while the crossbow is held - then the machete hand angles tilted the crossbow and a
// hold taken then (free left grip + hold right-stick click) was saved tilted.
int HeldMelee() {
    uint8_t* w = (uint8_t*)g_curWeapon;
    static uint8_t* lastW = nullptr; static int last = -1;
    if (!w) return -1;
    if (w == lastW && last >= 0) return last;
    int r = -1;
    if (!IsBadReadPtr(w + 0x24, 4)) {
        uint8_t* a = *(uint8_t**)(w + 0x24);
        uint8_t* strat = a && !IsBadReadPtr(a + 0x54, 4) ? *(uint8_t**)(a + 0x54) : nullptr;
        if (strat && !IsBadReadPtr(strat, 4)) r = *(uintptr_t*)strat == A(0x10E21DE0) ? 1 : 0;
        else if (a) r = 0;
    }
    if (r >= 0) { if (w != lastW) LOG("arms: held weapon %p is %s", w, r ? "a melee weapon (machete)" : "not a melee weapon"); lastW = w; last = r; }
    return r;
}
void SetMachete(float angle, float yaw, float roll) { g_c.macheteAngle = angle; g_c.macheteYaw = yaw; g_c.macheteRoll = roll; }
// Calibration UI reads/saves base angles. Never bake the runtime Quest offset
// into MacheteRoll: reconnecting/restarting must not apply it a second time.
void GetMachete(float& angle, float& yaw, float& roll) { angle = g_c.macheteAngle; yaw = g_c.macheteYaw; roll = g_c.macheteRoll; }
void SetMapHands(float angle, float yaw, float roll) { g_c.mapAngle = angle; g_c.mapYaw = yaw; g_c.mapRoll = roll; }
void GetMapHands(float& angle, float& yaw, float& roll) { angle = g_c.mapAngle; yaw = g_c.mapYaw; roll = g_c.mapRoll; }
void SetFreeHands(float angle, float yaw, float roll) { g_c.freePitch = angle; g_c.freeYaw = yaw; g_c.freeRoll = roll; }
void GetFreeHands(float& angle, float& yaw, float& roll) { angle = g_c.freePitch; yaw = g_c.freeYaw; roll = g_c.freeRoll; }
void SetPhoneHands(float angle, float yaw, float roll) { g_c.phonePitch = angle; g_c.phoneYaw = yaw; g_c.phoneRoll = roll; }
void GetPhoneHands(float& angle, float& yaw, float& roll) { angle = g_c.phonePitch; yaw = g_c.phoneYaw; roll = g_c.phoneRoll; }
void SetUseCallback(void (*cb)()) { g_useCallback = cb; }
void SetWeaponKey(uint32_t k) { g_weaponKey = k; }
void SetIniPath(const char* p) {
    snprintf(g_ini, sizeof g_ini, "%s", p);
}
float LastHandSpan() { return g_lastSpan; }
bool Foregrip(void* weapon,float out[3],bool& oneHanded,const Frame* approach) {
    if(!g_csInit)return false;
    Lock();
    const bool current=g_foregripValid && weapon==g_foregripWeapon;
    memcpy(out,g_foregripRef,12);oneHanded=g_oneHanded;const auto up=g_foregripUpRef;
    const bool dragunov=g_foregripDragunov,boxPistol=g_foregripBoxPistol;
    const auto bolt=g_foregripBoltRef,forward=g_foregripForwardRef;
    Unlock();
    if(!current || !approach || (oneHanded && !boxPistol))return current;
    const auto hand=fc2vr::tracking::Subtract(Read3(approach->lgripO),Read3(out));
    return fc2vr::presentation::ForegripApproach(hand,up,approach->worldScale)
        && !(dragunov && fc2vr::presentation::DragunovBoltSide(hand,bolt,forward,approach->worldScale));
}
// v209 steady camera: the player entity's position (its world matrix translation, +0x60) and the game's own
// effective heading (pawn data +0x310, radians) - read without calling into the game (any thread)
bool PlayerState(float pos[3], float* heading) {
    uint8_t* e = g_playerEntR; uint8_t* p = g_pawn;
    if (!e || !p || IsBadReadPtr(e + 0x60, 12) || IsBadReadPtr(p + 0x10, 4)) return false;
    uint8_t* pd = *(uint8_t**)(p + 0x10);
    if (!pd || IsBadReadPtr(pd + 0x310, 4)) return false;
    float h = *(float*)(pd + 0x310);
    if (!std::isfinite(h) || fabsf(h) > 7.0f) return false;
    memcpy(pos, e + 0x60, 12); *heading = h;
    return std::isfinite(pos[0]) && std::isfinite(pos[1]) && std::isfinite(pos[2]);
}
void SetMonoCams(const float game[16], const float posed[16]) {
    if (!g_csInit) return; Lock();
    memcpy(g_monoG.m, game, 64); memcpy(g_monoP.m, posed, 64);
    M4* ms[2] = { &g_monoG, &g_monoP }; for (M4* m : ms) { m->m[0][3] = m->m[1][3] = m->m[2][3] = 0; m->m[3][3] = 1; }
    g_monoCamTick = GetTickCount(); Unlock();
}
bool DiagHand(float applyW[3], float liveW[3], float hand[3], float target[3], long* seq) {
    uint8_t* gfx = (uint8_t*)g_playerGfx; if (!g_csInit || !gfx || IsBadReadPtr(gfx + 0x170, 64)) return false;
    const float* m = (const float*)(gfx + 0x170); liveW[0] = m[12]; liveW[1] = m[13]; liveW[2] = m[14];
    Lock(); memcpy(applyW, g_dgW, 12); memcpy(hand, g_dgHand, 12); memcpy(target, g_dgTarget, 12); *seq = g_dgSeq; Unlock();
    return true;
}
bool DiagLiveHand(float out[3]) {   // v231: the right hand bone as it is in the skeleton right now (world)
    uint8_t* skel = (uint8_t*)g_playerSkel; uint8_t* gfx = (uint8_t*)g_playerGfx;
    if (!g_csInit || !skel || !gfx || IsBadReadPtr(skel + 0x20, 16) || IsBadReadPtr(gfx + 0x170, 64)) return false;
    Bone* bones = *(Bone**)(skel + 0x20); int n = *(int*)(skel + 0x2C); int rh = g_slot[12];
    if (!bones || rh < 0 || rh >= n || IsBadReadPtr(&bones[rh], sizeof(Bone))) return false;
    M4 W; memcpy(W.m, gfx + 0x170, 64); W.m[0][3] = W.m[1][3] = W.m[2][3] = 0; W.m[3][3] = 1;
    M4 b; memcpy(b.m, bones[rh].model, 64); b.m[0][3] = b.m[1][3] = b.m[2][3] = 0; b.m[3][3] = 1;
    M4 r = Mul(b, W); for (int k = 0; k < 3; ++k) out[k] = r.m[3][k];
    return std::isfinite(out[0]);
}
float DiagForeStep() { return g_dgForeStep; }
void DiagArm(float pos[10], float rot[10]) { memcpy(pos, g_dgArmPos, 40); memcpy(rot, g_dgArmRot, 40); }
static bool g_armStab = true; static float g_stabKeep[5];
bool LocalFrameToggle() { g_c.localFrame = !g_c.localFrame; return g_c.localFrame != 0; }
bool ClavFix(bool toggle) { static float c0 = -1, f0 = -1; if (c0 < 0) { c0 = g_c.clavSmooth > 0 ? g_c.clavSmooth : 0.5f; f0 = g_c.foregripSmooth > 0 ? g_c.foregripSmooth : 0.3f; }
    if (toggle) { bool on = g_c.clavSmooth > 0; g_c.clavSmooth = on ? 0 : c0; g_c.foregripSmooth = on ? 0 : f0; } return g_c.clavSmooth > 0; }
void SetBoneSink(void (*fn)(const float*, const float*, int)) { g_boneSink = fn; }
void SetDiagnosticSink(bool (*active)(),void (*record)(char,const void*,uint32_t)) { g_captureActive=active; g_captureRecord=record; }
DiagnosticWeapon ReadDiagnosticWeapon() { if (!g_csInit) return {}; Lock(); auto result=g_diagnosticWeapon; Unlock(); return result; }
void DiagApplied(float p[3], float fw[3], uint64_t* seq) { memcpy(p, g_dbgApplyP, 12); memcpy(fw, g_dbgApplyF, 12); *seq = g_dbgApplySeq; }
int RigidArmTest() { return g_rigidMode; }
void SetRigidArmTest(int mode) { InterlockedIncrement(&g_rigidGen); g_rigidMode = mode; g_rigidTest = mode != 0; LOG("arms: rigid test mode %d (%s)", mode, mode == 0 ? "off" : mode == 1 ? "arm chains" : "whole skeleton"); }
bool ArmStability() { return g_armStab; }
void SetArmStability(bool on) {
    if (on == g_armStab) return;
    if (!on) { g_stabKeep[0] = g_c.softIk; g_stabKeep[1] = g_c.twistFadeFrom; g_stabKeep[2] = g_c.twistFadeTo; g_stabKeep[3] = g_c.twistSmooth; g_stabKeep[4] = g_c.elbowSmooth;
        g_c.softIk = 0; g_c.twistFadeFrom = -1; g_c.twistFadeTo = 0; g_c.twistSmooth = 0; g_c.elbowSmooth = 0; }
    else { g_c.softIk = g_stabKeep[0]; g_c.twistFadeFrom = g_stabKeep[1]; g_c.twistFadeTo = g_stabKeep[2]; g_c.twistSmooth = g_stabKeep[3]; g_c.elbowSmooth = g_stabKeep[4]; }
    g_armStab = on;
}
float ArmSmooth() { return g_c.armSmooth; }
void SetArmSmooth(float s) { g_c.armSmooth = s; }
// v231: compare the arm bones in the skeleton now with what the mod wrote: count differing bones, worst bone and size
bool DiagArmLive(int* differ, int* worstBone, float* worstMm) {
    uint8_t* skel = (uint8_t*)g_playerSkel; if (!g_csInit || !skel || IsBadReadPtr(skel + 0x20, 16)) return false;
    Bone* bones = *(Bone**)(skel + 0x20); int n = *(int*)(skel + 0x2C); if (!bones || n <= 0 || n > 512) return false;
    int d = 0, wb = -1; float wm = 0;
    Lock();
    if (g_dgSkel != skel || g_dgN != n) { Unlock(); return false; }
    for (int i = 0; i < n; ++i) { if (!g_dgWritten[i]) continue;
        const float* a = bones[i].model; const float* b = g_dgModel[i]; float m = 0;
        for (int k = 0; k < 3; ++k) m = fmaxf(m, fabsf(a[12 + k] - b[12 + k]));
        for (int k = 0; k < 11; ++k) if (k != 3 && k != 7) m = fmaxf(m, fabsf(a[k] - b[k]) * 0.3f);   // rotation difference as mm at 0.3 m
        if (m > 0.002f) { ++d; if (m > wm) { wm = m; wb = i; } } }
    Unlock();
    *differ = d; *worstBone = wb; *worstMm = wm * 1000.0f; return true;
}
long CamBoneSeq() { return g_camBoneSeq; }
bool BodyClock() { return g_c.bodyClock != 0; }
void SetBodyClock(bool on) { g_c.bodyClock = on ? 1 : 0; }
fc2vr::tracking::BodyPoses ReadBodyPoses() { if (!g_csInit) return {}; Lock(); auto poses = g_bodyHistory.Capture(); Unlock(); return poses; }
bool CamBoneRoot(float cam[3], float W[16], bool previous) { const auto poses = ReadBodyPoses(); const auto& pose = poses.Select(previous); if (!pose.valid) return false; Put3(cam,pose.camera); memcpy(W,pose.root.data(),64); return true; }
bool CamBonePos(float out[3]) { if (!g_csInit || g_camBoneSeq == 0) return false; Lock(); memcpy(out, g_camBonePos, 12); Unlock(); return true; }
void Stats(LONG& applied, LONG& shots) { applied = InterlockedExchange(&g_applied, 0); shots = g_shots; }

} // namespace arms
