// controls.h - motion controllers mapped onto the game's gamepad input (see controls.cpp).
#pragma once
#include "common/weapon_test_menu.h"
#include <cstdint>
#include <windows.h>
#include "common/notebook_model.h"
#include "common/live_value.h"
#include "common/physical_throw.h"
#include "common/body_gear.h"
#include "common/weapon_swap.h"
#include "common/pose_authority.h"

namespace fc2vr::wheel { struct Rim; }

namespace controls {
void CancelPendingInput(bool suspendHeldWeapon=false,bool keepTurretGesture=false);
void PublishWeaponSwap(fc2vr::weapon_swap::Offer);
fc2vr::weapon_swap::Offer ReadWeaponSwap();
bool WeaponSwapLessonPending();
void CancelPendingUse();     // native owner: cancel only the queued hand-interaction pulse
struct Config {
    int weaponTesting = 0; // Temporary: hold right stick 2 s for weapon/wear testing
    int   enable = 1;          // MotionControls
    fc2vr::LiveValue<int> motionSteering = 1;  // Also read by the native physics callback
    float steeringLock = 45;   // SteeringFullLockDegrees: hand rotation per direction at full steering
    fc2vr::LiveValue<int> armSwingSprint = 1;  // Also read by the native sprint gate
    int   handbrakeA = 1;      // DrivingHandbrakeOnA: A handbrake, left-stick click changes seats
    int   motionInputTrace = 0; // MotionInputTrace: opt-in text-only gesture gate/output diagnostics
    int   shadowTestController = 0; // temporary test: hold left Y for 1 s instead of opening the map on foot
    float rumble = 1.0f;       // ControllerRumble: scale of the game's rumble on the controllers (0 = off)
    int   stickPitch = 0;      // TurnStickPitch: 1 = right stick up/down also pitches the view
    int   turnFull = 1;        // TurnFullSpeed: any left/right push of the right stick turns at full speed
    float snapTurn = 0.0f;    // SnapTurn: degrees per right-stick push (0 = smooth turning)
    int   holdMs = 400;        // ButtonHoldMs: hold threshold for throwable selection and a pointed weapon swap
    fc2vr::gameplay_bindings::Bindings bindings = fc2vr::gameplay_bindings::Defaults();
    // holster zones, metres relative to the head (head-yaw frame)
    float shoulderFwd = -0.02f, shoulderUp = -0.20f;
    float hipUp = -0.45f;
    float chestUpMin = -0.55f, chestUpMax = -0.10f;
    int   logZones = 0;        // LogHolsterZones
    int   weaponGrip = 1;     // WeaponGripMode: 0 sticky, 1 hold to keep weapon
    int   holsterLayout = 1;   // HolsterLayout: 0 shoulder cycling, 1 separate shoulders
    float holsterReach = 1;    // HolsterReachScale
    float holsterHipDepth = .70f; // HolsterHipDepth: metres below headset
    int   holsterHaptics = 1;  // HolsterHaptics: proximity, draw and return cues
    float sightOn = 0.25f, sightOff = 0.35f;
    int   throwArc = 1;        // ThrowArc: grip + trigger of a hand aims a throw along an arc, releasing throws
    int   throwArcRight = 1;   // ThrowArcRight: the right hand can do it too (right grip held blocks the gun trigger)
    int   physicalGrenades = 1; // PhysicalGrenades: free hand grabs selected throwable from left chest
    int   monocular = 1;       // Monocular: right grip with the map up takes the monocular out / puts it back (v212)
    int   recenterHoldMs = 2000; // Both upper face buttons on non-Meta systems. Zero disables the chord.
    int   turretInvertY = 0;   // TurretInvertY: 1 = stick up lowers a mounted gun (v221)
    int   turretMotionInvY = 1; // TurretMotionInvertY (v234 test 90): 1 = controller down raises the barrel (rear handles)
    int   turretMotion = 1;    // TurretMotionAim (v234 test 88): grip held on a mounted gun - point either controller to aim it
    int   flashlight = 0;      // Flashlight: left hand at the left temple + left trigger switches a head-mounted light on / off (v220)
    float flashRadius = 0.13f; // FlashlightGestureRadius: how close (m) the left hand must be to the temple
    int   macheteTrigger = 0;  // MacheteTriggerAttack: 1 = the right trigger also does the game's machete attack (its animation sways the camera)
    int   moveDir = 1;         // MovementDirection (v231): 0 = the left stick walks where the body faces, 1 = where the head looks
    int   sightNeedsGrip = 1;   // ScopeNeedsGrip: sights only with the left hand on the weapon   // SightOnDistance / SightOffDistance: right hand to head (m)
};
using PatchFn=bool (*)(uintptr_t,const uint8_t*,size_t,void*,void**);
void Install(HMODULE dunia, const Config& c,PatchFn patch);
bool Active();   // VR controllers currently drive the game's gamepad
uint8_t WheelHands(bool presentation=false); // bit0 left, bit1 right; zero outside driving
uintptr_t BoatDriver();
uintptr_t WheelDriver();
uintptr_t QuadDriverSeat();
bool QuadTransition(); // native occupant on the cinematic map, no steering authority
bool DriverHasHandlebars(uintptr_t vehicle);
void SetDriverSidearmGraphReady(bool verified);
bool DriverSidearmAvailable();
void SetDriverSidearmEnabled(bool enabled);
void SetNitroSoundVolume(int percent);
bool DrivingSidearm();
uintptr_t DriverSidearmSeat();
unsigned DriverSidearmInput(void* localPawn,uintptr_t& vehicle);
struct DirectWheelPose {
    uintptr_t vehicle=0;
    uint64_t hold=0;
    float degrees=0;
    bool tiller=false;
};
bool ReadDirectWheel(DirectWheelPose& pose);
void PublishWheelRim(uintptr_t vehicle,const fc2vr::authority::Stamp& source,const fc2vr::wheel::Rim& rim);
uint8_t WheelContacts(uintptr_t vehicle,float (&offset)[2]);
void PublishBoatLeverReach(uintptr_t vehicle,const fc2vr::authority::Stamp& source,bool withinReach);
bool WheelTraceInput(float& degrees,float& axis,uint64_t& holdGeneration); // read-only, trace-enabled coherent held-wheel sample
bool OwnsSprintStickTurn(const void* pawn,float horizontal);
bool MotionSprintCurrent(); // fresh arm-swing request, head-directed on-foot movement only
void SetBodyForward(float x, float z, bool valid,bool anatomical=false); // horizontal recenter forward in XR LOCAL
float LastMoveStick();           // v231: magnitude of the last on-foot left stick (0..1)
void SetLeftGripClaimed(bool c, void* supportingWeapon=nullptr);
bool SupportingWeapon(void* weapon);
bool ChargingTriggerClaimed(void* weapon);
void PulseUse();
void PublishTurretTarget(uint64_t target,bool handsNear); // native-selected target only, no ownership transfer
bool TurretGripClaimed(); // suppress duplicate generic grip-use while approaching/holding a turret
bool SightsUp();
bool MacheteEquipped();
bool MacheteSelected();
bool SecondarySelected();   // v234: the secondary (hip) slot is out (the mod's guess from your selections)
float RightTriggerValue();
bool MonocularOut();              // the monocular is out (the game's aim button held with the map up)
bool FlashlightOn();
bool TakeShadowTestToggle();     // render thread: consume a fresh request before drawing either eye
bool TakeRecenterRequest();      // Once per completed controller recenter chord
bool TakeBodyResetRequest();
bool MonocularAtFace();           // ... and held at the eye: scope view, the trigger tags       // the right controller's trigger (0..1), last frame
void CaptureAlignmentInput(bool on);
void SetMenuMode(bool on);
void SetMountedCamera(float yaw, float pitch);
bool TurretGripped();   // v234 test 91: a grip aims the mounted gun - the hands stay on its handles (the game's pose)   // v234 test 88: the game camera's heading on a mounted gun (radians; render thread)
bool TurretMountViewPending();
bool TurretMountGripPending();
bool MapOpen();
bool LocalMapControls(); // confirmed native map or its monocular, excluding the phone
bool MapPresentation(); // includes the native map putaway transition
void SetSightsAllowed(bool a);
int TakeSnap();                  // snap turns requested since the last call (+1 right, -1 left each)
void SetSnapStick(float x);      // right stick x sent to the game for a turn it must do itself (0 = none)
float SnapDegrees();
// Notebook publishes changed fields only. Native input applies them, cancels
// old mapped actions, and requires per-channel neutral before new input.
void QueueNotebookControls(const notebook::Values& values,notebook::Mask changed);
bool NotebookSettingAvailable(notebook::Id id);
void ReadNotebookControls(notebook::Values& values); // effective values, overlaid with queued changes
void SetTurnSpeed(float k);      // v224: smooth turning speed (1 = the game's full stick)
float TurnSpeed();
float TurnExtra();               // v224: extra turn the mod adds (stick direction x speed above 1)
void SetWatchActive();           // the safehouse watch is in its time-setting mode (call every frame it is)
bool WatchActive();
bool BedWatchControls(); // Exact native watch action map, without the stick debounce.
bool RadioSeat();
uint64_t OccupiedSeatKey();
void* MountedVehicleHandle(void* pawn); // borrowed, native game thread only
bool PlayerVehicleTrackingAvailable();
void PublishPlayerVehicle(void* pawn,bool allowed); // native camera tick only
bool MountedWeapon();             // on a mounted gun / turret
void MountedShotHaptics();         // observed native player discharge
bool MenuControls();              // the game's pause menu (in-game menu) action map is active
bool CinematicControls();         // native cinematic/lyingdown control maps, not inferred from speed
bool ItemControls();              // the game's own item / menu / cut-scene controls (watch, map, phone, menus, cinematic)
bool LoadingControls();           // no action map / the loading-screen map (405707ae)
bool MapControls();               // the game's map / GPS action map is up (also while answering the phone)
bool NormalControls();            // the game's normal on-foot action map is active (not phone, watch, map, menus)
bool IedControls();               // confirmed on-foot IED held in a tracked right hand
bool MortarControls();
bool HandPresentationControls();  // visual alignment, including peaceful on-foot areas; never input authority
bool FreecamControls();
bool WalkingBriefing();          // peaceful on-foot interiors with native movement and Use
bool OwnsPhysicalCrouch(uintptr_t pawnData);
void RequestStandingReset();
void ApplyPhysicalCrouch(void* pawn,uint8_t* playerData,bool tracked,float drop);
void ApplyBriefingCrouch(void* pawn,uint8_t* playerData);
bool WeaponSwapAiming();
bool PointUseAt(uint64_t pickup);
bool InteractionControls();       // native on-foot use is permitted, including mission briefings
bool LocomotionControls();        // native on-foot movement is permitted, including briefings and the carried map
uint32_t ActionMapId();            // diagnostic context, not a synthesized gameplay state
int VehicleMode();
void SetPassiveRide(bool riding); // visual ride inference; does not change native driving/seat controls
bool PassiveRide();
int ThrowAimHand();              // -1 none, 0 left, 1 right: that hand is aiming a throw (grip + trigger held)
int TakeThrowRelease();          // the aiming hand let go since the last call (1) - the arc decides whether to throw
void FireThrow();                // press the game's throw button
bool ThrowNeedsInventory();      // bounded request/launch window, consumed only by the native holster owner
void ThrowComputed();            // the local native Launch reached ComputeThrowParams
void PublishThrowable(uintptr_t item,int kind,unsigned busyHands,int count=-1); // native owner; kind 1 grenade, 2 molotov, 0 empty
bool TakePhysicalThrow(fc2vr::throwing::Release& release);
unsigned WorldGripHands(); // currently occupied by world objects, NPCs or climbing
int PhysicalThrowHand();
int PhysicalThrowKind();
bool ReadHeldThrowableHud(int& hand,int& count);
bool PhysicalThrowClaimed(int hand); // includes the release frame / neutral rearm
bool PistolMagazinePouch(fc2vr::body_gear::Pouch& pose,bool& isNear);
bool AmmoPouchAdjusting(); // support grip+trigger hold, drag, and neutral rearm own this hand
bool WeaponTestMenuActive();
fc2vr::weapon_test::Menu WeaponTestMenuState();
bool PhysicalThrowVisual(float pose[7],int& kind,bool& held,const fc2vr::authority::Stamp* frame=nullptr); // LOCAL position, quaternion; presentation only
bool PhoneOut();
void SetNativePhone(bool equipped);
int TakeRecapture();              // unclaimed left grip + right-stick click held 1s: take the hold again
int TakeHolsterToggle();          // same chord tapped: put the weapon away / bring it back
int TakeReloadPress();            // the reload button was pressed since the last call
void SetRightHandFree(bool f);   // arms: nothing in the right hand (it may aim a throw)
void SetHandsAway(bool a);       // arms: the weapon is put away
int TakeMapLift();               // the map button was pressed with the weapon away: lift the holster lock
bool WeaponSelectionPending();
int TakeWeaponSelect();           // selected slot plus one, or zero without a fresh draw
int WeaponHoldIntent();           // -2 sticky, -1 suspended, 0 empty, 1 held; current input only
bool WeaponGripAllowsAttack();  // current authoritative input for firing and melee
bool RightHandInHolsterZone();   // the right hand is in a weapon holster zone   // the map (left Y) is out, as far as the controls know   // sticks go to the mod menu, not the game
   // the last weapon slot chosen was the machete   // the weapon is held up to the face (iron sight / scope)   // press 'use' briefly (hand interaction)   // the left grip is holding the weapon (no 'use')
}
