// arms.h - weapon/arms follow the right controller; player shots follow its aim ray (see arms.cpp).
#pragma once
#include "common/handedness.h"
#include "common/stowed_graphics.h"
#include "common/weapon_alignment.h"
#include "common/freecam_readiness.h"
#include <windows.h>
#include <cstdint>
#include <cstddef>
#include "common/vehicle_repair_socket.h"
#include "common/live_value.h"
#include "common/notebook_model.h"
#include "common/pose_frame.h"
#include "common/mounted_view.h"
#include "common/body_gear.h"
#include "common/pose_authority.h"
#include "common/weapon_identity.h"
#include "common/controller_alignment.h"
#include "common/headset_body_yaw.h"
#include "common/shoulder_frame.h"

namespace fc2vr::tutorial { enum class Lesson : uint8_t; }
#include "common/deck_motion.h"
namespace arms {
float RecoveryEyeHeight(uintptr_t pawn,uintptr_t skeleton);
fc2vr::deck::Observation ReadBargePose();
void SetLoadingTransition(bool loading);
bool LoadingTransition();
bool NotebookSettingAvailable(notebook::Id id);
void QueueNotebookSettings(const notebook::Values&,notebook::Mask);
void ReadNotebookSettings(notebook::Values&);
struct Config {
    bool manualVehicleRepair=true; // uses the native repair interaction when the local assets are unavailable
    int weaponTestingReserve = 0; // Opt-in testing: refill reserve pools, preserve loaded ammo and native wear
    int manualPistolReload = 1; // Magazine out, left-chest reach on right pec, insert, rack if empty
    int manualRifleReload = 1; // Verified magazine rigs and the RPG-7
    fc2vr::LiveValue<int> chargingWithTrigger = 0;
    int manualShotgunReload = 1; // Ithaca: individual shells, native capacity, physical chamber cycle
    int physicalUnjam = 1; // Supported pistols/Ithaca: support-palm taps and gripped shakes
    int manualShotgunPump = 1; // Ithaca: physical fore-end cycle; 0 retains automatic pumping
    bool manualSpasPump = true;
    int bodyYawDiagnostics = 0;
    fc2vr::LiveValue<int> headsetBodyYaw = 1;       // HeadsetBodyYaw: 0 off, 1 relaxed, 2 direct native yaw
    float twistFadeFrom = -1.0f, twistFadeTo = 0.0f;   // UpperArmTwistFadeFrom / To (v231): elbow bend (deg) where the upper-arm twist starts / is full
    float twistSmooth = 0.0f;
    float softIk = 0.0f;         // SoftIkStart (v231): share of the arm length where the shoulder starts easing toward the hand (0 = off)
    float softIkMaxPull = 0.12f;  // SoftIkMaxShoulderPull (v231): m, for the free left hand
    float elbowSmooth = 0.0f;    // ElbowSmoothing (v231): seconds    // UpperArmTwistSmoothing (v231): seconds
    int localFrame = 1;          // ArmLocalFrame (v232): arm maths in a frame near the player (float precision)
    float clavSmooth = 0.5f;     // ClavicleSmoothing (v232): seconds; the animated clavicles are low-pass filtered (0 = off)
    float foregripSmooth = 0.3f; // ForegripSmoothing (v232): seconds; the animation's support-hand place on the weapon (0 = off)
    float armSmooth = 0.0f;      // ArmSmoothing (v231): seconds; the animated arm bones the solve starts from are smoothed (0 = off)
    int bodyClock = 1;            // HandsOnBodyClock (v231): hands follow the body's movement since the frame was published
    int vehicleHandsFollowSeat = 1; // transport visual hand origin and yaw with the seated body
    int freeHandPalmAnchor = 0;    // base calibration: original wrist placement, unless explicitly overridden
    int weaponPalmAnchor = 0;     // also anchor equipped weapons at the palm, preserving their saved rotation
    int nativePistolSupport = 1;  // use verified private iron-sight poses for matching pistol rigs
    fc2vr::controllers::QuestPreset questAlignment{}; // applied per hand only on a recognized Quest + Touch profile
    int walkingLegs = 1;          // visual foot planting and leg IK for the static first-person lower body
    fc2vr::LiveValue<int> bodyFollowHead = 1;       // visual torso/legs follow physical yaw on foot
    int worldBodyOcclusion = 1;   // use the native world pass for player body/weapon (verified GOG/Steam builds)
    int legMotionTrace = 0;       // bounded native-pose trace; does not change animation
    fc2vr::LiveValue<int> roomScale = 1;            // RoomScale (v231): real steps move the player (the body follows the head)
    float roomLeash = 0.10f;      // RoomScaleLeash: the head may move this far (m) from the body before the body follows (leaning)
    float roomBackLeash = 0.02f;  // RoomScaleBackLeash: tighter rear allowance to keep eyes out of the torso
    float roomSideLeash = 0.01f;  // RoomScaleSideLeash: follow lateral neck translation promptly
    float roomMaxSpeed = 4.0f;    // RoomScaleMaxSpeed: m/s the body may be moved at
    float roomRadius = 0.30f;     // RoomScaleWallDistance: the body stops this far (m) short of a wall
    bool motionSwimming = true;  // button-free swimming strokes
    int weaponInHand = 1;         // WeaponInHand
    int aimFromController = 1;    // AimFromController
    int dump = 1;                 // DumpSkeleton: log the player skeleton's bone list once
    float handOfs[3] = { 0, 0, 0 };   // HandOffsetX/Y/Z: right-hand position relative to the controller grip (m; right, up, back)
    int ik = 1;                   // ArmIK: shoulders from the head, elbows solved
    int freeLeftHand = 1;         // FreeLeftHand: left hand follows the left controller when not holding the weapon
    float shoulderSide = 0.17f, shoulderDown = 0.22f, shoulderBack = 0.06f;   // ShoulderSide/Down/Back (m from the eyes)
    float leftHandRoll = 45.0f;   // LeftHandRoll: free left hand turned clockwise about the controller axis (deg)
    float leftHandYaw = 30.0f;    // LeftHandYaw: free left hand turned inward about the controller's up axis (deg)
    float leftForearmTwist = 1.0f;   // LeftForearmTwist: share of LeftHandRoll carried by the forearm
    float upperArmTwist = 0.5f;   // UpperArmTwist: share of the forearm's turn the upper arm follows
    int   weaponFollow = 1;   // WeaponFollow (v234 test 75): a held weapon's barrel points where the controller points, sights up; the hand is placed from the weapon (no learned per-weapon grips)
    int   armsIndependent = 1;   // ArmsIndependent: upper arms keep the body orientation; the free left forearm follows the left controller
    float mapAngle = 0.0f, mapYaw = 0.0f, mapRoll = 0.0f;   // MapPitch/MapYaw/MapRoll: hands holding the map and GPS (deg)
    float macheteRoll = 0.0f;     // MacheteRoll: machete hand turned about the controller's pointing axis (deg, + = clockwise seen from behind)
    float macheteYaw = 15.0f;     // MacheteYaw: machete angled inward about the controller's up axis (deg)
    float macheteAngle = 60.0f;   // MacheteAngle: machete (and hand) tilted up from the controller's pointing direction (deg)
    int headInteraction = 1;      // HeadInteraction: native use targeting follows the HMD (verified GOG/Steam builds)
    int cameraKickTrace = 0;      // observation only, follows OnFootTrace
    int handGrab = 1;             // HandGrab: grab pickups / use things with a free hand's grip
    float grabRadius = 0.35f;     // GrabRadius: search radius around the hand (m)
    float grabBoxShrink = 0.25f;  // GrabBoxShrink: the object's bounding box is shrunk by this share before measuring the reach
    float grabReach = 0.06f;      // GrabReach: a loose object is grabbed when the hand is this close to it (m)
    float pickupReach = 0.20f;    // PickupReach: hand to a pickup item (m)
    int   grabPhysics = 1;        // GrabPhysics: loose physics objects can be picked up and thrown
    float grabMaxMass = 25.0f;    // GrabMaxMass: heaviest loose object a hand can lift (kg)
    float grabMaxSize = 0.8f;     // GrabMaxSize: largest loose object (Havok object radius, m)
    float bodyRadius = 0.30f;     // BodyRadius: held objects are kept this far from the body's centre line (m)
    fc2vr::LiveValue<int> climbing = 1;           // Climbing: grip fixed world surfaces
    int   climbMode = 0;          // ClimbMode: 0 set position, 1 velocity, 2 controller out of the world (Home cycles)
    float climbReach = 0.10f;     // ClimbReach: hand to the surface (m)
    float freePitch = 0, freeYaw = 0, freeRoll = 0;
    int   phoneDiag = 0;          // PhoneDiag: log the arm/skeleton diagnostic during calls and other scripted scenes
    float phonePitch = 0, phoneYaw = 0, phoneRoll = 0;   // PhonePitch/Yaw/Roll: the hands during a phone call (scripted scenes), instead of the free-hand angles   // FreeHandPitch/Yaw/Roll: empty hands (left hand off the weapon, right hand with nothing equipped)
    int   weaponRollFix = 0;     // WeaponRollFix: turn the hand when the game leaves the weapon turned in it (after the phone)
    fc2vr::LiveValue<int> macheteHits = 1;      // MacheteHits: swinging the machete into an NPC lands the game's machete hit
    float macheteSpeed = 2.5f;   // MacheteSwingSpeed: m/s the blade tip must move
    float macheteCooldown = 0.5f; // MacheteCooldown: s before the same NPC can be hit again
    int   seatWeapon = 1;       // SeatWeapon: put a weapon the game re-attached turned/shifted back in its recorded place in the hand
    int   macheteSound = 1;      // MacheteSwingSound: the game's machete swoosh plays on a fast VR swing
    fc2vr::LiveValue<int> noColorFilter = 0;  // NoColorFilter: 1 = no colour grading / desaturation ("brown filter") - v223
    fc2vr::LiveValue<int> noRimLight = 0;     // NoRimLight: 1 = no rim lighting on characters - v223
    int   gameAimAssist = 0;  // GameAimAssist (v234): 0 = the game's gamepad aim assist off (it turned the view by itself)
    float flashRange = 30.0f, flashInner = 18.0f, flashOuter = 32.0f;   // v220 Flashlight: FlashlightRange (m), FlashlightInnerAngle / OuterAngle (deg)
    float flashBright = 1.0f, flashForward = 0.10f;   // FlashlightBrightness (colour scale), FlashlightForward (m in front of the head)
    float macheteSoundSpeed = 6.0f; // MacheteSoundSpeed: blade-tip m/s that counts as a swing for the sound
    uint32_t macheteSnd[2] = { 0x004B2686, 0x004B2689 };   // MacheteSoundIds: the sounds the game plays on its own machete attack
    float bladeLen = 0.55f;      // MacheteBladeLength: m from the hand
    fc2vr::LiveValue<int> contactPush = 1;      // ContactPush: a moving hand / held weapon shoves loose objects and bodies it touches
    float pushMinSpeed = 0.3f;   // PushMinSpeed: m/s the hand must move
    float pushRadius = 0.06f;    // PushRadius: contact distance (m) from the object's box / a body part
    float pushScale = 1.0f;      // PushScale: object speed = hand speed x this
    float pushMass = 40.0f;      // PushMass: kg up to which an object takes the full speed (heavier: less)
    float pushWeaponLen = 0.7f;  // PushWeaponLen: m of the held weapon that pushes
    fc2vr::LiveValue<int> npcGrab = 1;          // NpcGrab: grab NPCs / bodies by a body part (living ones are knocked down while held)
    float npcReach = 0.25f;      // NpcReach: hand to body / standing NPC distance for a grab (m)
    float npcGain = 0.6f;        // NpcPullGain: share of the gap to the hand closed per frame
    float npcMaxSpeed = 10.0f;   // NpcMaxSpeed: m/s
    float npcRagdollTime = 2.5f;
    float npcActiveWeight = 1.0f; // NpcActiveWeight: how much of the ragdoll the standing NPC's mesh shows (0..1)
    float npcStiffness = 1.0f;   // NpcStiffness: how strongly a held standing NPC's body holds its animated pose (x the game's gains)
    int   npcActive = 1;         // NpcActive: 1 = a grabbed NPC stays standing (its ragdoll follows its animation) until pulled / shoved over
    float npcKnockPull = 1.6f;   // NpcKnockPull: m the held limb is pulled from where its body wants it, for 0.25 s = knocked down
    float npcKnockDown = 0.35f;  // NpcKnockDown: m the held limb is pulled below where its body wants it = pulled to the ground
    float npcLeadGain = 8.0f;    // NpcLeadGain: how quickly a held standing NPC steps after a sideways pull (1/s)
    float npcLeadSpeed = 4.5f;   // NpcLeadSpeed: m/s at most
    float npcKnockSpeed = 3.0f;  // NpcKnockSpeed: hand speed (m/s) when letting go that shoves the NPC over // NpcRagdollTime: a released living NPC stays limp this long (s)
    float throwRange = 1.5f;     // ThrowRange: throw distance x this (speed x its square root)
    float throwSpeed = 0.0f;     // ThrowSpeed: m/s of an arc throw (0 = the throwable's own strength)
    float watchStickSign = 1.0f; // WatchStickSign: -1 reverses the right stick on the safehouse watch
    float climbTurnSpeed = 120.0f; // ClimbTurnSpeed: right-stick turning on the wall, if the game doesn't turn the body itself (deg/s)
    int   climbHolster = 1;       // ClimbHolster: put the weapon away while climbing, back in hand on the roof
    int   gripInteract = 1;       // GripInteract: 1 = an empty grip press also interacts (E); 0 = X interacts
    float mantleBelowHead = 0.55f; // MantleBelowHead: a hold this far below your eyes pulls you over the edge (m)
    float throwScale = 1.3f;      // ThrowScale: hand speed at release x this = throw speed
    float throwMaxSpeed = 25.0f;  // ThrowMaxSpeed (m/s)
    float useReach = 0.9f;
    float useCenter = 10.0f;      // UseCenter (v234): objects are offered only when the view centre is on them or this close to their edge (deg; 0 = any)
    float useCone = 30.0f;        // UseCone (v234): while the game asks a candidate, the aim line points at it if it is this close to the view (deg; 0 = view centre only)
    int useDiag = 0;              // UseDiag: opt-in interaction monitor logging
    int useFromHead = 1;          // UseFromHead (v234): the game's interaction target follows the head (box, sphere, aim ray)
    float mouthReach = 0.18f;     // MouthReach: food/water consumed this close to the mouth (m)        // UseReach: hand to the game's interaction point (m)
    float backpackFwd = 0.0f, backpackUp = -0.25f;   // BackpackZoneFwd/Up: over the shoulder, relative to the head (m)
    uint32_t grabMask = 0x4A7;    // GrabQueryMask: physics query layers
    float twoHandMaxSpan = 0.65f; // the animation's hands further apart than this = one-handed weapon (pistol)
};
// Per-frame data from the render thread. "ref" = the recentred tracking frame (x right, y up, -z forward),
// scaled to game units; game is the exact effective frame also used by the eyes.
struct Frame {
    bool leftHanded=false;
    bool otherControllerPalms=true;
    bool fittingHands=false;
    bool questAlignmentEnabled=true;
    fc2vr::body_yaw::Sample bodyYaw{};
#if defined(FC2VR_BODY_YAW_TESTING)
    bool bodyYawFixture=false;
#endif
    bool valid = false, handValid = false;
    bool handAuthority = false, leftAuthority = false, headAuthority = false;
    bool pumpTracked[2]{}; // raw tracked evidence, never held/synthesized poses
    float worldScale=1.f;
    bool questTouch[2]{};     // same input publication as the visual poses; never queried from the animation job
    bool runtimePalm[2]{};
    bool fittedPalm[2]{}; // saved fit or supported default handgrip
    bool CalibratedContact() const {
        return (runtimePalm[0] || fittedPalm[0]) && (runtimePalm[1] || fittedPalm[1]);
    }
    fc2vr::authority::Stamp source{};
    void* weapon = nullptr;   // instance identity, not a model/cache generation lease
    bool tillerPinned = false;
    uintptr_t boatDriver = 0;  // verified local boat driver identity
    fc2vr::tracking::GameBasis game{};
    fc2vr::tracking::GameBasis gameplay{};
    fc2vr::tracking::Vec3 repairReach{};
    fc2vr::tracking::ReferenceFrame inputReference{}; // raw LOCAL throw vectors use this frame once, at release
    uint64_t frameSequence = 0;   // diagnostic application-frame stamp, not a freshness lease
    uint64_t bonePubSequence = 0; // identity of the camera's captured body anchor
    bool bonePubSeat = false;    // full seat transport only for vehicle anchors
    bool driverSeatEye = false;
    float transferredBodyYaw=0; // render sample's native-yaw compensation, also used by seat transport
    bool bodyHeadingValid=false; // torso/shoulders/feet share the native holster heading
    float presentationBodyYaw=0;
    bool hasPresentationBodyYaw=false;
    float TorsoYaw() const { return hasPresentationBodyYaw ? presentationBodyYaw : transferredBodyYaw; }
    fc2vr::tracking::NativeViewSample nativeView{};
    bool comfortActive=false;
    bool preserveShotHeading=false; // body yaw already supplied the current tracking-to-world direction
    bool gameplayCameraTransport=false;
    fc2vr::tracking::Vec3 gameplayCameraAnchor{};
    fc2vr::tracking::Vec3 roomApplied{}; // body-follow already removed from this reference
    uint64_t roomEpoch = 0;
    std::array<float,16> bonePubTransform{};
    uintptr_t bonePubSkeleton = 0, bonePubGraphics = 0;
    fc2vr::tracking::BodyOwner bodyOwner{}; // local rig identity even on native-camera fallback
    float bonePub[3] = {}; bool bonePubValid = false; bool bonePubRoot = false;   // matched scene root, or native Camera bone fallback
    float camRows[3][3];          // RAW native camera rows (incl. pitch): bone-axis calibration only
    float aimO[3], aimR[3], aimU[3], aimB[3];   // right controller aim pose (ref)
    float gripO[3];               // right controller grip position (ref)
    bool leftValid = false, twoHand = false, headValid = false;
    // The left controller position in the right controller's basis on grip acquisition.
    fc2vr::tracking::Vec3 supportSpan{};
    bool supportSpanValid=false;
    bool scopeReleased = false;  // presentation clearance after a scoped foregrip release
    bool mapRightHeld = false, mapLeftHeld = false; // visual map poses only
    bool handSynth = false;       // v234: the right hand's pose is held on the weapon (two-handed grip, right or both controllers untracked)
    bool leftSynth = false;       // v234: the left hand's pose is held on the weapon (two-handed grip, left controller untracked)
    float lSqueeze = 0, rSqueeze = 0, lTrigger = 0, rTrigger = 0;
    bool machete = false, map = false;   // machete in hand; map/GPS out
    bool phone = false;                 // explicit phone mode, stamped with this solve
    float laimO[3], laimR[3], laimU[3], laimB[3], lgripO[3];   // left controller (ref)
    float headO[3], headF[3];     // head position and forward (ref)
    float headU[3]{};            // same view orientation as headF; required for neck-pivot compensation
    float eyeL[3], eyeR[3];       // v234 test 80: the two eye positions (ref)
};
// One origin for the native arm solve and late torso presentation. The existing
// vehicle/legacy paths retain their raw-eye origin; only a proven on-foot body
// heading enables anatomical compensation. Invalid samples cannot publish it.
inline bool TorsoAnchor(const Frame& f,fc2vr::tracking::Vec3& out) {
    const fc2vr::tracking::Vec3 eyes{f.headO[0],f.headO[1],f.headO[2]};
    if(!f.bodyHeadingValid) {
        if(!fc2vr::shoulder::Finite(eyes)) return false;
        out=eyes;return true;
    }
    return std::isfinite(f.TorsoYaw()) && fc2vr::shoulder::Anchor(eyes,
        {f.headF[0],f.headF[1],f.headF[2]},{f.headU[0],f.headU[1],f.headU[2]},
        fc2vr::body_yaw::TorsoForward(true,f.TorsoYaw(),f.headF),f.worldScale,out);
}
typedef bool (*PatchFn)(uintptr_t target, const uint8_t* expect, size_t n, void* hook, void** tramp);
void Install(uintptr_t base, const Config& c, PatchFn patch);
bool BrownColourFilterRemovalActive();
void ApplyNotebookLighting(bool removeColourFilter, bool removeRimLight);
struct EnvironmentColourGrade { float red = 0, green = 0, blue = 0, contrast = 0; };
EnvironmentColourGrade ReadEnvironmentColourGrade();
void SetWeaponKey(uint32_t k);     // current weapon type id (HUD reticle element name), 0 = unknown
void SetIniPath(const char* p);    // fc2vr.ini: saved weapon holds [Holds]
void SubmitFrame(const Frame& f);
bool ReadBodyGearSpace(const fc2vr::authority::Stamp&,fc2vr::body_gear::Space&,uintptr_t driverSeat=0);
bool ManualPumpAvailable();
bool SpasPumpAvailable();
bool UnlimitedLoadedAmmo();
bool ManualPistolReloadActive();
bool ManualPistolLeftBusy();
bool ManualPistolGrasp();
bool ManualPistolReloadInput();
void* ManualChargingTriggerTarget(fc2vr::tracking::Vec3 grip,const fc2vr::authority::Stamp& input);
bool ManualShotgunReloadActive();
bool ManualShotgunReloadInput();
bool ManualShotgunLeftBusy();
bool ManualAmmoPouchAvailable();
bool ManualAmmoHandBusy(bool retainForegrip=false);
bool ManualLauncherReloadInput();
fc2vr::tutorial::Lesson ReloadTutorial();
bool ClimbingActive();
uint8_t FilterSpecialReloadTrigger(uint8_t);
void RequestSpecialNativeReload();
struct ReloadRoundVisual {float matrix[16]{};int kind=0;bool seatedBolt=false;};
bool CrossbowBoltForEye(float world[16]);
unsigned ReadSpecialReloadProps(ReloadRoundVisual*,unsigned capacity);
bool CrossbowPresentationEnabled();
bool CrossbowReloadInputReady(void* weapon);
bool MortarPhysicalMode();
bool MortarDropPress(const fc2vr::authority::Stamp& source);
bool ContinueMortarSupportGrip(const fc2vr::authority::Stamp& previous,std::uint64_t press,std::uint64_t now);
bool MortarPlantRequested(fc2vr::tracking::Vec3* viewOrigin=nullptr,float headOffset=0,float scale=1);
bool MortarPlantReady();
enum class MortarHudAnchor { Controller, PlantedWrist, Unavailable };
MortarHudAnchor ReadMortarHudAnchor(fc2vr::tracking::Vec3& position,fc2vr::tracking::Vec3& forward,fc2vr::tracking::Vec3& up);
bool QueueMortarAmmoCycle();
bool MortarAimPoint(fc2vr::tracking::Vec3& point);
bool ManualReloadClaimsLeftGrip(const Frame&);
bool SpecialPumpGripReach(const Frame&);
uint8_t FilterManualShotgunTrigger(uint8_t trigger);
bool PhysicalUnjamActive();
bool PhysicalUnjamInput();
uint8_t FilterManualPistolTrigger(uint8_t trigger);
bool ReadManualPump();
void QueueManualPump(bool enabled);
void SetManualSpasPump(bool enabled);
void ManualPumpLoading(bool active);
uint8_t FilterManualPumpTrigger(uint8_t trigger,bool trackedRelease);
struct RecoilDrawTrace {
    uint64_t frame=0;
    float pitch=0;
    unsigned lanes=0; // bit 0 is the wrist skin, bit 1 the rigid weapon
};
RecoilDrawTrace LastRecoilDraw();
// Freeze one tracking input for both eyes; only native presentation providers
// are corrected during eye drawing. Native poses and physics stay intact.
void PreparePresentation(bool enabled);
void BeginPresentationEye();
void EndPresentationEye();
// Compositor map HUD uses the same proven attachment correction as the map mesh.
// Returns false without modifying output if the exact source cannot be matched.
bool PresentationMapWorld(uint8_t* graphics,float world[16]);
// Observation only: these stamps do not grant freshness or pose authority.
struct FrameUsage {
    bool haveApplied = false, haveInteraction = false;
    uint64_t appliedSequence = 0, interactionSequence = 0;
    uint32_t appliedCalls = 0, interactionCalls = 0, appliedThread = 0, interactionThread = 0;
    uint64_t appliedBodySequence = 0, anchorSequence = 0;
    fc2vr::tracking::Vec3 bodyCorrection{};
    fc2vr::tracking::Vec3 roomTotal{},roomApplied{},appliedForward{};
    uint64_t roomEpoch=0;
    fc2vr::tracking::Vec3 appliedHand{}, appliedTarget{};
    fc2vr::tracking::Vec3 appliedPalm{};
    bool palmAnchorUsed=false;
};
bool ReadFrameUsage(FrameUsage& out);
struct CameraKickTrace {
    uint64_t sequence=0;
    double timeMs=0;
    uintptr_t component=0,weapon=0;
    float base[3]{},kick[3]{};
    bool sighted=false;
};
CameraKickTrace ReadCameraKickTrace();
void SetCameraKickTrace(bool enabled);
fc2vr::tracking::BodyPoses ReadBodyPoses();
bool CamBonePos(float out[3]);
bool CamBoneRoot(float cam[3], float W[16], bool previous = false);   // v232: Camera bone and the skeleton's world matrix from the same update
bool BodyClock(); void SetBodyClock(bool on);
long CamBoneSeq();
bool DiagArmLive(int* differ, int* worstBone, float* worstMm);   // v231
float DiagForeStep();
void DiagArm(float pos[10], float rot[10]);   // v231: per-frame change of R/L forearm, R/L upper arm, R/L forearm twist (mm, deg)   // v231: largest per-frame turn of the animated forearms (deg)
float ArmSmooth(); void SetArmSmooth(float s);
bool ArmStability(); void SetArmStability(bool on);
bool LocalFrameToggle();   // v232 Ctrl+F5 A/B
bool ClavFix(bool toggle);   // v232 F4 A/B: clavicle + foregrip smoothing on/off
void DiagApplied(float p[3], float fw[3], uint64_t* seq);   // v232 mocap
void SetBoneSink(void (*fn)(const float* W, const float* models, int n));   // v232: skeleton as written, each frame (GPU capture)
void SetDiagnosticSink(bool (*active)(),void (*record)(char,const void*,uint32_t));
struct DiagnosticWeapon { uintptr_t owner=0; uint32_t modelKey=0; double timeMs=0; };
DiagnosticWeapon ReadDiagnosticWeapon(); // game-thread observation, no gameplay authority
int RigidArmTest(); void SetRigidArmTest(int mode);   // v232 F4: 0 off, 1 arm chains held rigid on the hands, 2 whole skeleton (jitter A/B)   // v231 F4 A/B
bool DiagLiveHand(float out[3]);
bool DiagHand(float applyW[3], float liveW[3], float hand[3], float target[3], long* seq);   // v231 jitter diagnostic                                  // v231: skeleton updates so far (diagnostic)   // v231 (F4 test toggle)
void SetMonoCams(const float game[16], const float posed[16]);
bool MonoTarget();
void SetHeadWorld(const float pos[3], const float dir[3], const float up[3]);
void SetRoomScaleOffset(const float off[3], const fc2vr::tracking::GameBasis& game,
                        fc2vr::tracking::Vec3 applied, uint64_t epoch, bool valid);
bool TakeRoomScaleMoved(float out[3],uint64_t epoch); // reference-space game units, consumed once
uint64_t ResetRoomScale(); // recenter invalidates old requests and compensation
uint64_t CurrentRoomScaleEpoch(); // observe game-owner retirement; zero before initialization
bool MonoEquipped();   // v218: the game has the monocular out (in the hand)   // v217: something taggable is in the monocular's ring (the game's binoculars target)
void MonoRenderFix(const float game[16], const float posed[16]);   // v216: move the drawn monocular with the scope camera (same frame)   // v215: the game's render camera world and the head-aimed scope camera world
fc2vr::tracking::MountSupport MountedSupport();
bool PlayerState(float pos[3], float* heading);   // player entity position and the game's heading (radians)
void ResetBodyYaw();
void ResetBodyPose();
bool BodyYawBasis(float cameraYaw, bool onFoot, float& corrected, float& transferred, uint64_t& reference, bool* bodyHeadingValid=nullptr);
float AppliedBodyYaw(); // latest committed physical transfer for native locomotion
uintptr_t BodyYawOwner();
void RequestGiveThrowables();   // test: fill grenades and molotovs to the maximum (adds them if missing)
bool WeaponTestCommand(const char*,bool devMode,char* reply,size_t size);
bool PollWeaponTestMessage(char*,size_t size);
void RequestTestWeapon(int index);
void RequestTestVehicle(int index);
// throwing arc for display: points in the ref frame (game units), landing surface normal (ref), ok = a throwable is ready
int GetThrowArc(float (*pts)[3], int maxPts, bool& land, float normal[3], bool& ok);
// where the left hand grips the weapon (ref frame); oneHanded = pistol-style weapon
bool Foregrip(void* weapon,float out[3],bool& oneHanded,const Frame* approach=nullptr);
float LastHandSpan();
struct RayContext { fc2vr::authority::Stamp source{}; void* weapon = nullptr; };
struct PhysicalScopeLens {
    RayContext context{};
    uint32_t key=0;
    float frameWorld[16]{};
    fc2vr::tracking::Vec3 center{},right{},up{},forward{};
    float radius=0;
    bool late=false;
};
bool PhysicalScopesReady();
bool PhysicalScopeOwnsZoom(const void* weapon);
void SetSniperGunstockEnabled(bool);
bool AdsPresentationReady();
bool AdjustScopeReference(float origin[3],float direction[3],const RayContext&);
bool StabilizeAdsWeapon();
uint32_t PhysicalScopeWeaponKey(const void* weapon);
void EnablePhysicalScopes(bool enabled);
bool GetPhysicalScopeLens(PhysicalScopeLens&,bool presentation=false);
// Call once after obtaining the current unfiltered late lens, then read it
// again. Only controller orientation changes; native animation stays intact.
void ClearPhysicalScopeStabilization(bool resetHistory=true);
bool BeginPhysicalScopeCapture();
void EndPhysicalScopeCapture();
// Changes only the scoped direction. The native tracked shot origin remains
// g_shotO, so a scope image never moves a bullet through nearby cover.
void SetPhysicalScopeRay(const float direction[3],const RayContext&,
                           fc2vr::tracking::Vec3 gameplayOrigin);
void SetScopeRay(const float o[3], const float d[3], const RayContext& context,
                 fc2vr::tracking::Vec3 displayedOrigin,fc2vr::tracking::Vec3 displayedDirection);
void ClearScopeRay();
void ClearPhysicalScopeRay();
bool ScopedWeaponPose(const void* weapon);
bool ScopedAttachmentReady(const void* weapon);
bool SightAttachmentReady(const void* weapon);
bool WeaponShotPresentationReady();
void SetUseCallback(void (*cb)());
void QueueNotebookGripInteract(bool on); // game owner applies; an existing held grip must release before use
bool NotebookWeaponGripAvailable();
bool NotebookGripInteractAvailable();
bool ReadNotebookGripInteract();         // effective value, or latest queued desired value
bool InteractionOffered(unsigned minAgeMs=0); // current native Use target, including button-only play
bool GripInteractionOffered();           // fresh native Use target and an available empty tracked grip
void SetMachete(float angle, float yaw, float roll);
void GetMachete(float& angle, float& yaw, float& roll);
void SetMapHands(float angle, float yaw, float roll);
void GetMapHands(float& angle, float& yaw, float& roll);
void SetFreeHands(float angle, float yaw, float roll);
void GetFreeHands(float& angle, float& yaw, float& roll);
void SetPhoneHands(float angle, float yaw, float roll);
void GetPhoneHands(float& angle, float& yaw, float& roll);
bool WeaponVisibleForHud();
bool IedHandAim();
int IedMode(uintptr_t& owner); // charge 0, remote 1, or -1 when hidden or unavailable
void* CurrentWeapon(); // the player's current weapon object (identity only)
bool IsolatesOnFootShotView();
fc2vr::weapons::Identity EquippedWeapon(); // coherent native identity; no game memory reads on render/input threads
bool PhysicalLocomotion(); // active climbing, or room-scale body movement enabled: not passive transport
bool MotionSwimmingEnabled();
bool Swimming(); // native deep-water state for the current local pawn
using FreecamReadiness=fc2vr::freecam_entry::Status;
uintptr_t FreecamPawnIdentity();
FreecamReadiness ReadFreecamReadiness(uintptr_t pawn);
bool SwimmingOrShoreTransition(); // keeps swim-to-shore motion out of passive ride detection
bool TurretExitTransition();
fc2vr::tracking::MountTransfer VisualMountTransfer();
bool MotionGestureBusy(); // reload/climb activity excludes arm-swing sprint; observation only
bool IsLocalPawn(const void* pawn); // exact native movement-owner guard
struct RepairVisual {
    fc2vr::vehicle_repair::ToolPose tool{};
    fc2vr::vehicle_repair::Point socket{}, ringRight{}, socketNormal{};
    bool shown=false, seated=false, finished=false, holding=false;
    fc2vr::vehicle_repair::Point extension{};
};
bool VehicleRepairRequested();
bool VehicleRepairSupported();
bool VehicleRepairOwnsHands();
bool RequestSelectedRepair(uint64_t expected=0);
fc2vr::tracking::Vec3 VehicleRepairReach();
void SetVehicleRepairVisualReady(bool ready);
bool ReadVehicleRepairVisual(RepairVisual& visual);
struct VehicleHealthSample { float current=0, maximum=0; int status=0; };
bool ReadVehicleHealth(uintptr_t entity, VehicleHealthSample& sample); // native game thread
void* LocalPawnIdentity(); // borrowed identity for a guarded current-vehicle lookup on the input thread
bool DriverSidearmAnimating(uintptr_t vehicle);
bool ReadNotebookAlignment(fc2vr::alignment::Weapon& weapon);
bool SaveNotebookAlignment(const fc2vr::alignment::Weapon& opened, const fc2vr::alignment::Sliders& values);
void CancelAlignMode();
void SetAlignMode(int mode);   // v234 test 84: the weapon alignment menu - 0 off, 1 the right stick turns the gun, 2 it moves the dot
int AlignStatus(uint32_t* key, float adj[4]);   // adj: gun right/up, dot right/up (deg);   // 0 no gun, 1 measuring the eye, 2 the right stick turns the gun, 3 a gun held (box unticked)
int HeldMelee();        // v234 test 70: 1 the held weapon is the machete, 0 another weapon, -1 unknown
// the weapon's sight line (ref frame: origin, unit direction); false if not updated recently
bool SightRay(float o[3], float d[3], RayContext* context = nullptr, bool throughScope = false);
bool SightFrame(float o[3], float d[3], float u[3]);
int PaperMapType();
bool MapClock(float p[3], float w[3], float h[3]);
bool MapClockHand(float rel[9]);
bool MapClockModel(uint8_t*& gfx, float pts[4][3]);
void ConfigureFanNitro(bool enabled,const notebook::Values&);
void LandNitroLift(uintptr_t havok,uintptr_t entity,uint64_t started);
bool FanNitroRequested();
bool FanNitroInput(uintptr_t vehicle,float stickY);
void FanNitroTick(uintptr_t vehicle,uintptr_t entity);
struct GpsPursuitMarker { float center[3], right[3], up[3], width; bool handheld, onFoot, worldDepth, alerted, yellow, boat; };
bool GpsPursuitAvailable();
bool GpsPursuitEnabled();
void SetGpsPursuitEnabled(bool enabled);
bool GpsPursuitDepthNeeded();
unsigned GpsPursuitMarkers(const fc2vr::tracking::BodyPose& seat, GpsPursuitMarker* output, unsigned capacity, bool firstEye, int captureEye);
bool DashboardGpsMatrix(const fc2vr::tracking::BodyPose& seat,float out[16]);
// Valid-finger bits correspond to the thumb at index 0 and the index fingertip at index 1.
unsigned DashboardFingertips(const fc2vr::tracking::BodyPose& seat,int hand,
                             fc2vr::tracking::Vec3 (&tips)[2]);
uint8_t* GpsGfx();   // v234: the GPS graphic while the map is out (world matrix at +0x170)   // v234: the held map's graphic + bottom-mid / top-mid / bottom-left / bottom-right (model space)   // v234: the same, in the left controller's aim frame (right, up, back; ref units)   // v234: held map's bottom-middle point, width and height vectors (ref frame)
void SetFitRoomSpawn(bool requested);
void SetFitHolster(bool requested);
bool FitRoomSpawnReady();
void FitFloorPlane(float* point,float* normal);
bool FitBodyHasWorldDepth(uintptr_t graphics);
bool GameTimeOfDay(int& hh, int& mm);   // v234: sight line + up, fixed to the held weapon (ref frame)
float AimDistance();
bool ProjectileReloadActive();     // within the 3.5 s after a projectile weapon shot (its reload)
bool WeaponJammed(); // verified current native JamCounter; read-only, clip/reserve independent
void NotifyClip(int clip, int pouch);         // the HUD clip count changed (player's weapon)               // game units along the sight ray to what the weapon points at (0 = unknown)
void SetMountedSightRay(fc2vr::tracking::Vec3 origin,fc2vr::tracking::Vec3 direction);
bool MountedAimPoint(fc2vr::tracking::Vec3& point);
void Stats(LONG& applied, LONG& shots);
}
