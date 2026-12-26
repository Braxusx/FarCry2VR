// xr.h - OpenXR runtime + D3D11 interop for the FC2 VR mod (game renders with D3D10.1).
#pragma once
#include <windows.h>
#include <d3d10_1.h>
#include <d3d11.h>
#include <dxgi.h>
#define XR_USE_GRAPHICS_API_D3D11
#define XR_USE_PLATFORM_WIN32
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>
#include "common/pose_authority.h"
#include "common/handedness.h"
#include "common/controller_anchor.h"
#include "common/damage_feedback.h"

namespace xr {

void SetDamageFeedback(const fc2vr::damage::Frame& damage,const XrQuaternionf& head);

struct FrameViews {
    bool    valid = false;        // views located with valid orientation
    bool    positionValid = false; // finite valid eye positions; required before recenter/height/6DoF use
    bool    poseTracked = false;   // tracking flags from xrLocateViews
    bool    localHeadTracked = false; // independent VIEW-in-LOCAL location at this display time
    XrPosef localHead{};
    bool    shouldRender = false;
    XrTime  displayTime = 0;
    uint64_t spaceGeneration = 0;
    XrView  views[2]{};           // LOCAL space, per eye

    bool HasTrackedHead() const {
        return valid && positionValid && (poseTracked || localHeadTracked);
    }
    XrPosef HeadPose() const {
        if(!poseTracked && localHeadTracked) return localHead;
        XrPosef head=views[0].pose;
        const auto& other=views[1].pose.position;
        head.position={(head.position.x+other.x)*.5f,(head.position.y+other.y)*.5f,(head.position.z+other.z)*.5f};
        return head;
    }

    // Menus may have an established world behind them. During gameplay,
    // valid eye views can present the scene while tracking or the body recovers.
    bool CanRenderWorld(bool loading, bool menu, bool hasPlayerPose) const {
        return shouldRender && valid && positionValid && !loading && (!menu || hasPlayerPose);
    }
};

// Two-phase init on the render thread.
// 1) instance/system/session; returns the runtime-recommended per-eye size.
bool InitInstance(ID3D10Device* dev10, uint32_t& recW, uint32_t& recH);
// 2) swapchains + shared textures for the eye render targets and the backbuffer (screen quad).
// DLSS upscaling: the eye swapchains are w x h (the output) while the eyes render smaller; call before InitSwapchains
void SetEyeOutputSize(UINT w, UINT h);
bool InitSwapchains(const D3D10_TEXTURE2D_DESC& eyeDesc, const D3D10_TEXTURE2D_DESC& bbDesc);
bool Ready();             // instance + session + swapchains created
bool Fatal();             // init failed in a way retrying will not fix
bool SessionRunning();    // session in a state where frames should be submitted
void PollEvents();

// Stereo frame: Begin -> CopyEye(0), CopyEye(1) -> End
double DisplayPeriod();               // v232: the runtime's display period in seconds (0 = unknown)
bool BeginFrame(FrameViews& out);       // xrWaitFrame + xrBeginFrame + xrLocateViews
void CopyEye(int eye, ID3D10Texture2D* src, bool visibleOnly=false);
void EndFrame(const FrameViews& fv, bool submittedEyes, bool loadingPanel=false,float mountCover=0);
// Part of eye e's swapchain image to show this frame (pixels); reset by EndFrame.
void SetEyeRect(int e, int x, int y, int w, int h);
// After D3D10 handover, return a replacement image or null to use the game image.
// If visible points to both submitted rectangles, a padded subimage may be
// returned at (dstX,dstY). Otherwise the replacement must cover the full eye.
typedef ID3D11Texture2D* (*EyeFilter)(ID3D11Device* dev, ID3D11DeviceContext* ctx, int eye, ID3D11Texture2D* eyeImage, ID3D11Texture2D* nextEye, const XrRect2Di* visible, unsigned& dstX, unsigned& dstY);
void SetEyeFilter(EyeFilter f);
void SetPlainSharing(bool on);
void SetFrameAheadLimit(bool on);   // v234 test 69: at most one frame of GPU work in flight with the GPU hand-over
bool FrameAheadStats(double& avgMs, double& maxMs, int& frames, int& waits);
// v234 test 66: a texture made with a keyed mutex that the game's device writes each frame and ours reads, handed over
// with the eye images (the caller gets its own reference to both; ReleaseHandoverTexture drops ours)
bool CreateHandoverTexture(UINT w, UINT h, DXGI_FORMAT fmt, ID3D10Texture2D** t10, ID3D11Texture2D** t11);
void ReleaseHandoverTexture(ID3D10Texture2D* t10);   // v234 test 64: DLSS / AFW pass plain shared textures this frame (the render thread waits for the GPU)
// AFW with DLSS: copy each filtered (DLSS) result back into the eye's shared texture, so the game device can rebuild
// that eye from what it showed. EyeTexture10: that texture on the game's device; WaitEyeCopies before reading it.
void SetCopyBack(bool on);
ID3D10Texture2D* EyeTexture10(int e);
void WaitEyeCopies();

// Flat "virtual screen" frame for menus/loading (whole frame as a quad layer).
// pose: quad centre/orientation in LOCAL space (null = 2 m ahead of the LOCAL origin); width in metres.
void SubmitScreen(ID3D10Texture2D* src, const XrPosef* pose = nullptr, float width = 2.4f, float distance = 3.0f, bool loadingPanel=false);
XrPosef FixedPanelPose(const FrameViews& fv,int mode,float distance,float vertical=0);
XrPosef LoadingPanelPose(const FrameViews& fv,float distance);
XrPosef HeadFacingHudPose(const FrameViews& fv,float distance,float vertical=0);
void ResetPanelAnchor();
// End the current (BeginFrame) frame showing only src as a flat quad at pose (LOCAL), width metres.
void EndFrameScreen(const FrameViews& fv, ID3D10Texture2D* src, const XrPosef& pose, float width, bool loadingPanel=false, bool menu=false);
// Scope: square centre crop of src in a round window with a crosshair; hudRect (x,y,w,h px of the HUD texture) shown at hudPose.
void EndFrameScope(const FrameViews& fv, ID3D10Texture2D* src, const XrPosef& pose, float width, const float reticleRect[4], const float ammoRect[4], const XrPosef& ammoPose, float ammoWidth, bool srcResolved = false, bool ownAmmo = false, bool plain = false);

// HUD layer: an eye-sized transparent texture on the game device that the game's UI is redirected into.
ID3D10Texture2D* HudTexture();
// Show the HUD as a quad this frame (call between BeginFrame and EndFrame). pose in LOCAL space, width in metres.
void SetHudLayer(const XrPosef& pose, float width, bool viewSpace = false, float contentAspect = 0, bool menu = false); // 0: texture aspect; otherwise logical UI width/height
ID3D10Texture2D* PromptTexture();
void SetInteractionPrompt(float distance, bool native);

// Reticle layer: eye-sized texture; the central `frac` of it is shown as a quad (LOCAL space), `width` metres wide.
ID3D10Texture2D* ReticleTexture();
void SetReticleLayer(const XrPosef& pose, float width, float frac);
// Aiming dot (a small round quad), LOCAL space, size in metres; call each frame it should show.
void SetDotLayer(const XrPosef& pose, float size);
// Throwing arc: points in LOCAL space (metres), drawn into both eye images this frame (no depth test). land = draw a
// landing ring at the last point (normal = its surface normal, LOCAL); ok = the throw would work (white) or not (red).
void SetArc(const XrVector3f* pts, int n, bool land, const XrVector3f& normal, bool ok);
constexpr int MenuW = 512, MenuH = 320;
constexpr int AmmoW = 384, AmmoH = 96;
constexpr int WAmmoW = 256, WAmmoH = 224;
constexpr int GrenW = 256, GrenH = 144;
constexpr int ClockW = 320, ClockH = 112;
constexpr int HealthW = 320, HealthH = 128;
void SetHealthImage(const uint32_t* px);                     // v234: health + syrettes under the GPS
void SetHealthLayer(const XrPosef& pose, float width);
void SetClockImage(const uint32_t* px);                      // v234: clock under the map (ClockW x ClockH)
void SetClockLayer(const XrPosef& pose, float width);
void SetAmmoImage(const uint32_t* px);   // the mod's own ammo counter (RGBA premultiplied, AmmoW x AmmoH)
void SetMenu(const uint32_t* px, const XrPosef& pose, float width);   // this frame: show the mod menu (px: new RGBA premultiplied pixels, or null to keep)
void SetMenuFooter(const uint32_t* pixels,int rows,uint32_t revision,bool overMenu=false);
uint64_t MenuPixelsRevision();
void SetScopeCrosshair(int style);
void SetMonoTarget(bool on);
void SetHudTopBand(float band, float drop);
void SetHudTopBandOn(bool on);   // v228: only in gameplay (not menus / loading screens)   // v227: HUD top strip (part of the height) shown lowered by drop (part of the height)
void SetMonoRingSize(float k);   // v218: the ring's radius as a part of the window's (call before Init)   // v217: the monocular's ring green (something taggable in it) or red
void SetMonoViewScale(float k);   // v216: the monocular view is cropped this much tighter (lens fills the window)   // 0 none, 1 duplex, 2 duplex with mil dots (call before Init)

// Motion controllers (synced in BeginFrame; poses in LOCAL space at the predicted display time). side 0 = left, 1 = right.
struct HandState {
    // gripValid/aimValid describe the visual pose (including the cached pose during tracking loss).
    // Only poseAuthority plus raw tracked evidence can authorize physical use.
    bool active = false, gripValid = false, aimValid = false;
    bool questTouch = false; // headset + this hand's interaction profile, captured with its poses
    bool systemRecenter = false;
    bool pauseChord = false; // Profile has no dedicated menu binding.
    bool palmOffsetValid=false,usingRuntimePalm=false,fittedPalm=false;
    fc2vr::tracking::Vec3 palmOffset{}; // runtime palm relative to raw grip, metres; calibration only
    fc2vr::authority::PoseEvidence gripEvidence{}, aimEvidence{};
    bool gripHeld = false, aimHeld = false, poseAuthority = false;
    XrPosef grip{ { 0, 0, 0, 1 }, { 0, 0, 0 } }, aim{ { 0, 0, 0, 1 }, { 0, 0, 0 } };
    uint8_t titleButtons=0; // Individually rearmed face buttons and trigger, independent of pose or grip.
    bool fitInputsActive=false;
    float trigger = 0, squeeze = 0;
    XrVector2f stick{ 0, 0 };
    XrVector2f walkOnly{}; // Live on-foot axes during a peer profile reset. Never buttons.
    uint32_t extraButtons = 0; // Frame D-pad left/right, right X/Y, bumpers and View
    bool frameLayout = false, indexLayout = false;
    bool stickClick = false, btn1 = false /* A or X */, btn2 = false /* B or Y */, menu = false /* left only */;
};
using fc2vr::handedness::LeftHanded;
using fc2vr::handedness::PhysicalSide;
void SetLeftHanded(bool left);
const HandState& Hand(int side);   // render thread only; visual fallback, never gameplay authority
void Haptic(int side, float amplitude, float seconds, float frequency = 0);   // amplitude 0 stops
// Thread-safe physical snapshot: checks focus/sync/receipt age, masks pose flags
// to tracked/rearmed authority, and clears failed head validity. Buttons are independent.
using InputStamp = fc2vr::authority::Stamp;
bool InputSnapshot(HandState out[2], XrPosef& head, bool& headValid, InputStamp* stamp = nullptr);
InputStamp CurrentInputStamp();
bool InputCurrent(const InputStamp& source, int hand = -1);
bool InputCurrent();
bool SteamVrRuntime();   // OpenXR identity, independent of the headset driver
void SetWeaponHoldForInputGap(bool held);
bool WeaponHoldInputGap();
void SetBarGripTime(uint64_t receivedMs);
bool ResumablePublicationGap(const InputStamp& last,uint64_t now);
bool InputPublicationPaused();
bool HeadCurrent(const InputStamp& source);
bool AcceptedInputCurrent(const InputStamp& source, int hand);   // accepted snapshot, not permission to refresh a raw pose
void InvalidateForRecenter();   // render thread; invalidates leases and requires neutral controls again
void SetRumble(float left, float right);
void SetGpuHandover(bool on);   // v234 test 54: EndFrameWait=0 - the GPU hands the frame over (keyed-mutex fence), the render thread does not wait
bool GpuHandover();
bool GpuHandoverAvailable();
bool HandoverStats(double& avgMs, double& maxMs, int& frames, bool& gpu);   // since the last call (render thread)
void SetRuntimePalmPose(bool enabled);
void CoverFitRoom(bool enabled);
bool FitRoomPresentationStalled();
void FitRoomEyeReady(XrTime displayTime,int eye); // optional runtime calibration; configure before Init
// These are render-thread interfaces. The outline always uses the raw grip.
uint64_t ControllerFitIdentity(int side);
bool UseIndexHandle(int side);
int SuggestedControllerModel(int side);
const char* ControllerModelLabel(int model);
void SetControllerOutline(int side,int model);
void CaptureHandFitInput(bool capture);
void SetForceQuestTouch(bool force);  // render thread, including notebook Apply

void Shutdown();
const char* LastError();

} // namespace xr
