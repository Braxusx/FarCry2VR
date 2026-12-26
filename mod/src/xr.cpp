// xr.cpp - OpenXR session, D3D11 device, keyed-mutex shared eye textures, layer submission.
#include "xr.h"
#include "arms.h"
#include "notebook.h"
#include "common/controls_guide.h"
#include "common/profile_walk.h"
#include "log.h"
#include "xr_layer_session.h"
#include "diag.h"
#include <vector>
#include <cstdlib>
#include <cstring>
#include <cstdio>
#include <cmath>
#include <atomic>
#include <d3dcompiler.h>
#include "common/xr_runtime_probe.h"
#include "common/panel_anchor.h"
#include "common/interaction_prompt.h"
#include "common/loading_quad.h"
#include "common/menu_footer.h"
#include "common/xr_swapchain_image.h"
#include "common/keyed_texture.h"
#include "common/eye_transfer.h"
#include "common/controller_alignment.h"
#include "common/controller_bindings.h"
#include "common/gameplay_input.h"
#include "common/controller_anchor.h"
#include "common/hand_stabilizer.h"
#include "../assets/controllers/outlines.h"
#include "common/haptic_feedback.h"

namespace xr {

// ---------------------------------------------------------------- loader / function table
static HMODULE g_loader = nullptr;
static PFN_xrGetInstanceProcAddr p_xrGetInstanceProcAddr = nullptr;

#define XR_FUNCS(X) \
    X(xrCreateInstance) X(xrDestroyInstance) X(xrGetSystem) X(xrCreateSession) X(xrDestroySession) \
    X(xrBeginSession) X(xrEndSession) X(xrPollEvent) X(xrWaitFrame) X(xrBeginFrame) X(xrEndFrame) \
    X(xrLocateViews) X(xrCreateReferenceSpace) X(xrEnumerateSwapchainFormats) X(xrCreateSwapchain) \
    X(xrDestroySwapchain) X(xrEnumerateSwapchainImages) X(xrAcquireSwapchainImage) X(xrWaitSwapchainImage) \
    X(xrReleaseSwapchainImage) X(xrEnumerateViewConfigurationViews) X(xrGetInstanceProperties) \
    X(xrGetSystemProperties) X(xrResultToString) X(xrRequestExitSession) \
    X(xrStringToPath) X(xrCreateActionSet) X(xrCreateAction) X(xrSuggestInteractionProfileBindings) \
    X(xrAttachSessionActionSets) X(xrCreateActionSpace) X(xrSyncActions) X(xrGetActionStateFloat) \
    X(xrGetActionStateBoolean) X(xrGetActionStateVector2f) X(xrGetActionStatePose) X(xrLocateSpace) \
    X(xrApplyHapticFeedback) X(xrStopHapticFeedback) X(xrGetCurrentInteractionProfile) X(xrPathToString)

#define XR_DECL(name) static PFN_##name p_##name = nullptr;
XR_FUNCS(XR_DECL)
static PFN_xrGetD3D11GraphicsRequirementsKHR p_xrGetD3D11GraphicsRequirementsKHR = nullptr;
static PFN_xrSessionInsertDebugUtilsLabelEXT p_xrSessionInsertDebugUtilsLabelEXT = nullptr;

// ---------------------------------------------------------------- state
static XrInstance  g_inst = XR_NULL_HANDLE;
static XrSystemId  g_sys = XR_NULL_SYSTEM_ID;
static XrSession   g_sess = XR_NULL_HANDLE;
static XrSpace     g_local = XR_NULL_HANDLE;
static XrSpace     g_view = XR_NULL_HANDLE;
static XrSessionState g_state = XR_SESSION_STATE_UNKNOWN;
static bool        g_running = false;
static char        g_err[256] = "";
static bool        g_fatal = false;   // a failure that retrying cannot fix: do not churn sessions

static ID3D10Device*        g_dev10 = nullptr;
static ID3D11Device*        g_dev11 = nullptr;
static ID3D11DeviceContext* g_ctx11 = nullptr;

static UINT g_w = 0, g_h = 0;                    // backbuffer (screen quad)
static DXGI_FORMAT g_bbFormat = DXGI_FORMAT_UNKNOWN;
static bool g_bbMsaa = false;
static UINT g_eyeW = 0, g_eyeH = 0;              // eye render targets
static UINT g_outW = 0, g_outH = 0;              // DLSS upscaling: the eye swapchains' (output) size, 0 = the eye target size
static DXGI_FORMAT g_eyeFormat = DXGI_FORMAT_UNKNOWN;
static uint32_t g_recW = 0, g_recH = 0;          // runtime-recommended eye size
static DXGI_FORMAT g_eyeChainFmt = DXGI_FORMAT_UNKNOWN;

struct Shared {
    ID3D10Texture2D*  tex10 = nullptr;   // owned by the game's D3D10 device
    ID3D11Texture2D*  tex11 = nullptr;   // same memory opened on our D3D11 device
    IDXGIKeyedMutex*  km10 = nullptr;    // v234 test 63: keyed mutex (texture made with SHARED_KEYEDMUTEX), D3D10 side
    IDXGIKeyedMutex*  km11 = nullptr;    // and D3D11 side
    fc2vr::presentation::KeyedTexture ownership;
};
static Shared g_shared[6];   // 0,1 = eyes, 2 = screen quad, 3 = HUD, 4 = reticle, 5 = interaction row

struct Chain {
    XrSwapchain sc = XR_NULL_HANDLE;
    std::vector<XrSwapchainImageD3D11KHR> images;
    fc2vr::presentation::SwapchainImage image;
    int32_t w = 0, h = 0;
};
static Chain g_eye[2];
static XrRect2Di g_eyeRect[2]; static bool g_eyeRectSet[2];
static fc2vr::presentation::EyeTransfer g_eyeTransfer[2];
static ID3D11Texture2D* g_guideTex=nullptr;
static Chain g_screen;
static Chain g_hud, g_ret;
static bool g_retOn = false; static XrPosef g_retPose{}; static float g_retWidth = 0.1f, g_retFrac = 0.3f;
// aiming dot: a tiny static texture shown as a quad
static bool g_pointerDotReleased=false;
static Chain g_prompt;
static bool g_promptReleased=false,g_promptNative=false;
static float g_promptDistance=0;
static constexpr int PromptSide=fc2vr::prompt::Side;
static uint32_t g_promptPixels[PromptSide*PromptSide];
static Chain g_dot; static ID3D11Texture2D* g_dotTex = nullptr;
static bool g_dotOn = false; static XrPosef g_dotPose{}; static float g_dotSize = 0.06f;
static Chain g_menu; static ID3D11Texture2D* g_menuTex = nullptr; static bool g_menuOn = false, g_menuDirty = false, g_menuReleased = false; static XrPosef g_menuPose{}; static float g_menuWidth = 0.6f;
// A native scene may advance for many frames before both eyes contain the room.
static Chain g_fitLoading;
static std::atomic<bool> g_coverFitRoom{false};
static std::atomic<ULONGLONG> g_fitLastShown{0};
static XrTime g_fitEyeTime=0;
static unsigned g_fitEyeMask=0;
static bool g_fitCardUploaded=false;
static bool FillFitLoadingQuad(XrCompositionLayerQuad& quad);
void CoverFitRoom(bool enabled) {
    g_fitLastShown.store(GetTickCount64());
    g_coverFitRoom.store(enabled);
}
bool FitRoomPresentationStalled() {return GetTickCount64()-g_fitLastShown.load()>10000;}
void FitRoomEyeReady(XrTime displayTime,int eye) {
    if(displayTime!=g_fitEyeTime){g_fitEyeTime=displayTime;g_fitEyeMask=0;}
    g_fitEyeMask|=1u<<eye;
}
static uint32_t g_menuPx[MenuW * MenuH];
static uint64_t g_menuPixelsRevision=1;
uint64_t MenuPixelsRevision() {return g_menuPixelsRevision;}
static int g_menuFooterRows=0;
static bool g_menuFooterOverPanel=false;
static uint32_t g_menuFooterRevision=0;
static Chain g_clk; static ID3D11Texture2D* g_clkTex = nullptr; static bool g_clkDirty = false, g_clkHave = false, g_clkOn = false; static uint32_t g_clkPx[ClockW * ClockH]; static XrPosef g_clkPose{}; static float g_clkWidth = 0.07f;
static Chain g_hp; static ID3D11Texture2D* g_hpTex = nullptr; static bool g_hpDirty = false, g_hpHave = false, g_hpOn = false; static uint32_t g_hpPx[HealthW * HealthH]; static XrPosef g_hpPose{}; static float g_hpWidth = 0.07f;
static Chain g_ammo; static ID3D11Texture2D* g_ammoTex = nullptr; static bool g_ammoDirty = false, g_ammoHave = false; static uint32_t g_ammoPx[AmmoW * AmmoH];
// scope: round window + crosshair drawn over the (square-cropped) scope view
static Chain g_vig; static ID3D11Texture2D* g_vigTex = nullptr; static ID3D11Texture2D* g_vigPlainTex = nullptr; static int g_scopeCross = 2;
static void FillScopeReticle(uint32_t* px,int N,int style) {
    const float R=N*.5f-6;
        for (int y = 0; y < N; ++y) for (int x = 0; x < N; ++x) {
            float dx = x + 0.5f - N * 0.5f, dy = y + 0.5f - N * 0.5f, r = sqrtf(dx * dx + dy * dy);
            float a = r > R ? 1.0f : r > R - 10 ? (r - (R - 10)) / 10 : 0.0f;          // soft rim
            float adx = fabsf(dx), ady = fabsf(dy);
            if (style && r < R) {   // sniper reticle: fine cross, heavy posts from the rim, mil dots
                auto cov = [](float d, float half) { return fminf(1.0f, fmaxf(0.0f, half + 0.5f - d)); };   // antialiased band
                float c = fmaxf(cov(adx, 1.0f), cov(ady, 1.0f));
                if (adx > R * 0.5f) c = fmaxf(c, cov(ady, 4.0f));
                if (ady > R * 0.5f) c = fmaxf(c, cov(adx, 4.0f));
                if (style >= 2) {
                    const float step = R * 0.08f;
                    for (int k = 1; k <= 5; ++k) {
                        float o = step * k;
                        c = fmaxf(c, cov(sqrtf((adx - o) * (adx - o) + ady * ady), 3.5f));
                        c = fmaxf(c, cov(sqrtf((ady - o) * (ady - o) + adx * adx), 3.5f));
                    }
                }
                a = fmaxf(a, c * 0.92f);
            }
            uint8_t A = (uint8_t)(fminf(1.0f, a) * 255);
            px[(size_t)y * N + x] = (uint32_t)A << 24;   // black, premultiplied
        }
}
static void RefreshScopeReticle() {
    if(!g_vigTex || !g_ctx11) return;
    constexpr int N=1024;
    std::vector<uint32_t> pixels(size_t(N)*N);
    FillScopeReticle(pixels.data(),N,g_scopeCross);
    g_ctx11->UpdateSubresource(g_vigTex,0,nullptr,pixels.data(),N*4,0);
    LOG("XR: scope reticle changed live style=%d",g_scopeCross);
}
void SetScopeCrosshair(int style) {
    if(style<0 || style>2 || style==g_scopeCross) return;
    g_scopeCross=style;
    RefreshScopeReticle(); // same render owner, no swapchain/resource replacement
}
static float g_monoScale = 1.15f;
static ID3D11Texture2D* g_vigMonoTex[2] = {}; static bool g_monoTarget = false; static float g_monoRing = 0.90f;
void SetMonoRingSize(float k) { g_monoRing = k < 0.05f ? 0.05f : k > 0.97f ? 0.97f : k; }
void SetMonoTarget(bool on) { g_monoTarget = on; }
void SetMonoViewScale(float k) { g_monoScale = k < 0.5f ? 0.5f : k > 3.0f ? 3.0f : k; }
static bool g_hudOn = false, g_hudMenu = false; static XrPosef g_hudPose{}; static float g_hudWidth = 1.0f, g_hudAspect = 0; static bool g_hudView = false;
// v227: the HUD's top strip (objective updates, tutorial and system messages) is shown as its own quad, lowered toward
// the upper middle of the view (at the very top of the HUD they sat at the edge of the headset's view)
static float g_hudBand = 0.22f, g_hudDrop = 0.16f; static bool g_hudBandOn = false;
void SetHudTopBandOn(bool on) { g_hudBandOn = on; }
void SetHudTopBand(float band, float drop) { g_hudBand = band < 0 ? 0 : band > 0.5f ? 0.5f : band; g_hudDrop = drop < 0 ? 0 : drop > 0.5f ? 0.5f : drop; }
static bool  g_ready = false;
static bool  g_frameBegun = false;

const char* LastError() { return g_err; }
bool Ready() { return g_ready; }
bool Fatal() { return g_fatal; }
bool SessionRunning() { return g_ready && g_running; }

static bool Check(XrResult r, const char* what) {
    if (XR_SUCCEEDED(r)) return true;
    char s[XR_MAX_RESULT_STRING_SIZE] = "";
    if (p_xrResultToString && g_inst) p_xrResultToString(g_inst, r, s);
    snprintf(g_err, sizeof(g_err), "%s failed: %d %s", what, (int)r, s);
    LOG("XR: %s", g_err);
    return false;
}

template <class T> static void SafeRelease(T*& p) { if (p) { p->Release(); p = nullptr; } }

// ---------------------------------------------------------------- helpers
static DXGI_FORMAT TypelessFamily(DXGI_FORMAT f) {
    switch (f) {
    case DXGI_FORMAT_R8G8B8A8_UNORM: case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: case DXGI_FORMAT_R8G8B8A8_TYPELESS:
        return DXGI_FORMAT_R8G8B8A8_TYPELESS;
    case DXGI_FORMAT_B8G8R8A8_UNORM: case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: case DXGI_FORMAT_B8G8R8A8_TYPELESS:
        return DXGI_FORMAT_B8G8R8A8_TYPELESS;
    case DXGI_FORMAT_R10G10B10A2_UNORM: case DXGI_FORMAT_R10G10B10A2_TYPELESS:
        return DXGI_FORMAT_R10G10B10A2_TYPELESS;
    default: return f;
    }
}
static DXGI_FORMAT SrgbOf(DXGI_FORMAT f) {
    if (f == DXGI_FORMAT_R8G8B8A8_UNORM) return DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    if (f == DXGI_FORMAT_B8G8R8A8_UNORM) return DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
    return f;
}

static bool LoadLoader() {
    if (g_loader) return true;
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&LoadLoader), &self);
    wchar_t filename[32768];
    const DWORD length = GetModuleFileNameW(self, filename, 32768);
    if (!length || length >= 32768) { snprintf(g_err, sizeof(g_err), "could not locate the VR mod"); return false; }
    std::wstring path(filename, length);
    path.replace(path.find_last_of(L"\\/") + 1, std::wstring::npos, L"openxr_loader.dll");
    xrlayers::prepare(path.substr(0,path.find_last_of(L"\\/")));
    g_loader = LoadLibraryW(path.c_str());
    if (!g_loader) { DWORD error = GetLastError(); snprintf(g_err, sizeof(g_err), "cannot load OpenXR loader (%lu)", error); LOG("XR: %s: %s", g_err, xrprobe::N(path).c_str()); return false; }

    p_xrGetInstanceProcAddr = (PFN_xrGetInstanceProcAddr)GetProcAddress(g_loader, "xrGetInstanceProcAddr");
    if (!p_xrGetInstanceProcAddr) { snprintf(g_err, sizeof(g_err), "xrGetInstanceProcAddr missing"); return false; }
    p_xrGetInstanceProcAddr(XR_NULL_HANDLE, "xrCreateInstance", (PFN_xrVoidFunction*)&p_xrCreateInstance);
    return p_xrCreateInstance != nullptr;
}

static bool LoadInstanceFuncs() {
#define XR_LOAD(name) if (XR_FAILED(p_xrGetInstanceProcAddr(g_inst, #name, (PFN_xrVoidFunction*)&p_##name))) { LOG("XR: missing %s", #name); return false; }
    XR_FUNCS(XR_LOAD)
#undef XR_LOAD
    return XR_SUCCEEDED(p_xrGetInstanceProcAddr(g_inst, "xrGetD3D11GraphicsRequirementsKHR",
                        (PFN_xrVoidFunction*)&p_xrGetD3D11GraphicsRequirementsKHR));
}

// v230: timing wrappers (PACE diagnostics) and XR_FB_display_refresh_rate
static PFN_xrWaitFrame o_xrWaitFrame; static PFN_xrEndFrame o_xrEndFrame;
static PFN_xrEnumerateDisplayRefreshRatesFB p_xrEnumerateDisplayRefreshRatesFB;
static PFN_xrGetDisplayRefreshRateFB p_xrGetDisplayRefreshRateFB;
static PFN_xrRequestDisplayRefreshRateFB p_xrRequestDisplayRefreshRateFB;
static bool g_hasRefreshExt;
static bool g_wantPalmPose=true,g_hasPalmPose=false,g_palmBindings=false;
void SetRuntimePalmPose(bool enabled) { g_wantPalmPose=enabled; }
static float g_wantRefresh;   // ini DisplayRefreshRate (0 = leave it to the runtime)
volatile double g_displayPeriod = 0;   // v232: seconds, from xrWaitFrame (frame pacing)
double DisplayPeriod() { return g_displayPeriod; }
static double QpcMs() { static double k = 0; if (!k) { LARGE_INTEGER f; QueryPerformanceFrequency(&f); k = 1000.0 / (double)f.QuadPart; } LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart * k; }
static XrResult XRAPI_CALL W_xrWaitFrame(XrSession s, const XrFrameWaitInfo* wi, XrFrameState* fs) {
    const double t0 = g_diagLog ? QpcMs() : 0;
    XrResult r = o_xrWaitFrame(s, wi, fs);
    if (g_diagLog && XR_SUCCEEDED(r) && fs) diag::OnWaitFrame(QpcMs() - t0, (int64_t)fs->predictedDisplayPeriod, fs->shouldRender != XR_FALSE);
    if (XR_SUCCEEDED(r) && fs && fs->predictedDisplayPeriod > 0) g_displayPeriod = (double)fs->predictedDisplayPeriod * 1e-9;
    return r;
}
static XrResult XRAPI_CALL W_xrEndFrame(XrSession s, const XrFrameEndInfo* ei) {
    XrFrameEndInfo guarded{};
    XrCompositionLayerQuad loading{XR_TYPE_COMPOSITION_LAYER_QUAD};
    const XrCompositionLayerBaseHeader* cover=reinterpret_cast<const XrCompositionLayerBaseHeader*>(&loading);
    static int lastMode=-1;
    int mode=0;
    if(ei && g_coverFitRoom.load()) {
        bool projection=false;
        for(uint32_t i=0;i<ei->layerCount;++i)
            projection|=ei->layers[i]->type==XR_TYPE_COMPOSITION_LAYER_PROJECTION;
        if(projection && g_fitEyeTime==ei->displayTime && g_fitEyeMask==3) {
            mode=2;g_fitLastShown.store(GetTickCount64());
        } else {
            mode=1;guarded=*ei;
            guarded.layerCount=ei->layerCount && FillFitLoadingQuad(loading) ? 1u : 0u;
            guarded.layers=guarded.layerCount?&cover:nullptr;
            ei=&guarded;
        }
    }
    if(mode!=lastMode) {
        if(mode || lastMode>0)LOG("controller calibration: XR presentation %s",mode==1?"loading cover":mode==2?"complete room stereo":"normal");
        lastMode=mode;
    }
    if (!g_diagLog) return o_xrEndFrame(s, ei);
    diag::GpuFrameEnd();
    const double t0=QpcMs();
    const XrResult r=o_xrEndFrame(s,ei);
    const double submitted=QpcMs(),elapsed=submitted-t0;
    diag::OnEndFrame(elapsed);
    static double slowReported=0;
    if(elapsed>=35.0 && submitted-slowReported>=1000.0) {
        slowReported=submitted;
        LOG("XR: xrEndFrame blocked %.1f ms (result %d)",elapsed,int(r));
    }
    return r;
}
static void LogRefreshRates(const char* when) {
    if (!g_hasRefreshExt || !p_xrGetDisplayRefreshRateFB || !g_sess) return;
    float cur = 0; p_xrGetDisplayRefreshRateFB(g_sess, &cur);
    char list[160] = ""; size_t len = 0;
    uint32_t n = 0;
    if (p_xrEnumerateDisplayRefreshRatesFB && XR_SUCCEEDED(p_xrEnumerateDisplayRefreshRatesFB(g_sess, 0, &n, nullptr)) && n && n < 32) {
        float r[32]; p_xrEnumerateDisplayRefreshRatesFB(g_sess, n, &n, r);
        for (uint32_t i = 0; i < n && len < sizeof(list) - 12; i++) len += snprintf(list + len, sizeof(list) - len, "%s%.0f", i ? " " : "", r[i]);
    }
    LOG("XR: display refresh %.1f Hz (%s), headset supports: %s", cur, when, len ? list : "?");
}

static bool CreateD3D11(const LUID& luid) {
    IDXGIFactory1* fac = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&fac))) return false;
    IDXGIAdapter1* chosen = nullptr; IDXGIAdapter1* a = nullptr;
    for (UINT i = 0; fac->EnumAdapters1(i, &a) != DXGI_ERROR_NOT_FOUND; ++i) {
        DXGI_ADAPTER_DESC1 d; a->GetDesc1(&d);
        if (!chosen && memcmp(&d.AdapterLuid, &luid, sizeof(LUID)) == 0) { chosen = a; continue; }
        a->Release();
    }
    fac->Release();
    if (!chosen) { snprintf(g_err, sizeof(g_err), "no adapter matches XR LUID"); LOG("XR: %s", g_err); return false; }
    D3D_FEATURE_LEVEL fl[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1 };
    HRESULT hr = D3D11CreateDevice(chosen, D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, fl, 3, D3D11_SDK_VERSION,
                                   &g_dev11, nullptr, &g_ctx11);
    if (FAILED(hr)) { // 11_1 not accepted on some systems
        hr = D3D11CreateDevice(chosen, D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, fl + 1, 2, D3D11_SDK_VERSION,
                               &g_dev11, nullptr, &g_ctx11);
    }
    DXGI_ADAPTER_DESC1 d; chosen->GetDesc1(&d);
    LOG("XR: D3D11 device on adapter '%ls' hr=%08lx", d.Description, (unsigned long)hr);
    chosen->Release();
    return SUCCEEDED(hr);
}

static ID3D10Query* g_evt10 = nullptr;

static bool g_kmOk = true;   // every shared texture has a keyed mutex (else: the render thread waits for the GPU)
static void ReleaseShared(Shared& s) {
    if (s.km11 && s.ownership.CompositorOwned()) s.km11->ReleaseSync(0);
    if (s.km10 && s.ownership.GameOwned()) s.km10->ReleaseSync(0);
    s.ownership = {};
    SafeRelease(s.km10); SafeRelease(s.km11); SafeRelease(s.tex10); SafeRelease(s.tex11);
}
static bool CreateSharedPlain(Shared& s, UINT w, UINT h, DXGI_FORMAT fmt) {
    D3D10_TEXTURE2D_DESC td{};
    td.Width = w; td.Height = h; td.MipLevels = 1; td.ArraySize = 1;
    td.Format = fmt; td.SampleDesc.Count = 1; td.Usage = D3D10_USAGE_DEFAULT;
    td.BindFlags = D3D10_BIND_RENDER_TARGET | D3D10_BIND_SHADER_RESOURCE;
    td.MiscFlags = D3D10_RESOURCE_MISC_SHARED;
    HRESULT hr = g_dev10->CreateTexture2D(&td, nullptr, &s.tex10);
    if (FAILED(hr)) { LOG("XR: D3D10 shared CreateTexture2D hr=%08lx fmt=%d %ux%u", (unsigned long)hr, (int)fmt, w, h); return false; }
    IDXGIResource* res = nullptr; HANDLE sh = nullptr;
    s.tex10->QueryInterface(__uuidof(IDXGIResource), (void**)&res);
    hr = res ? res->GetSharedHandle(&sh) : E_NOINTERFACE;
    if (res) res->Release();
    if (FAILED(hr) || !sh) { LOG("XR: GetSharedHandle hr=%08lx", (unsigned long)hr); return false; }
    hr = g_dev11->OpenSharedResource(sh, __uuidof(ID3D11Texture2D), (void**)&s.tex11);
    if (FAILED(hr)) { LOG("XR: D3D11 OpenSharedResource hr=%08lx", (unsigned long)hr); return false; }
    return true;
}
// v234 test 63: each shared texture carries its own keyed mutex, so the GPU orders every hand-over of that texture
// between the two devices (test 54-56 used one separate 1x1 keyed-mutex texture as a fence; drivers only order the
// resource the mutex belongs to, and a slower GPU showed the right eye - written last - from an unfinished frame).
// Made on our D3D11 device and opened on the game's D3D10 device (the order that works; needs the DXGI 1.1 factory).
static bool CreateSharedKM(Shared& s, UINT w, UINT h, DXGI_FORMAT fmt, const char** stepOut, HRESULT* hrOut) {
    const char* step = "D3D11 CreateTexture2D"; HANDLE sh = nullptr;
    D3D11_TEXTURE2D_DESC td{}; td.Width = w; td.Height = h; td.MipLevels = td.ArraySize = 1; td.Format = fmt;
    td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    td.MiscFlags = D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;
    HRESULT hr = g_dev11->CreateTexture2D(&td, nullptr, &s.tex11);
    if (SUCCEEDED(hr)) { step = "GetSharedHandle"; IDXGIResource* r = nullptr; s.tex11->QueryInterface(__uuidof(IDXGIResource), (void**)&r); hr = r ? r->GetSharedHandle(&sh) : E_NOINTERFACE; if (r) r->Release(); }
    if (SUCCEEDED(hr) && sh) { step = "D3D10 OpenSharedResource"; hr = g_dev10->OpenSharedResource(sh, __uuidof(ID3D10Texture2D), (void**)&s.tex10); }
    if (SUCCEEDED(hr) && s.tex10) { step = "keyed mutex"; hr = s.tex10->QueryInterface(__uuidof(IDXGIKeyedMutex), (void**)&s.km10); }
    if (SUCCEEDED(hr) && s.km10) hr = s.tex11->QueryInterface(__uuidof(IDXGIKeyedMutex), (void**)&s.km11);
    if (SUCCEEDED(hr) && s.km11) { step = "first AcquireSync"; hr = s.ownership.TakeGame(s.km10, 100); }
    if (hr == S_OK && s.ownership.GameOwned()) return true;
    *stepOut = step; *hrOut = hr; ReleaseShared(s); return false;
}
static bool CreateShared(Shared& s, UINT w, UINT h, DXGI_FORMAT fmt) {
    if (!g_evt10) { D3D10_QUERY_DESC qd{ D3D10_QUERY_EVENT, 0 }; g_dev10->CreateQuery(&qd, &g_evt10); }
    const char* step = ""; HRESULT hr = S_OK;
    if (CreateSharedKM(s, w, h, fmt, &step, &hr)) return true;
    LOG("XR: keyed-mutex shared texture %ux%u fmt %d failed (%s hr=%08lx) - plain shared texture, the render thread waits for the GPU", w, h, (int)fmt, step, (unsigned long)hr);
    g_kmOk = false;
    return CreateSharedPlain(s, w, h, fmt);
}
// v234 test 66: extra keyed-mutex textures other modules hand from the game's device to ours each frame (the DLSS
// guides: depth, motion vectors, near-pass mask per eye); they join the same hand-over as g_shared
static Shared g_extra[8];
// v234 test 68: the same, but made on the game's D3D10 device and opened on ours (the way the plain DLSS guides were
// always made); test 66/67 made them on D3D11, and the hands and weapon trembled under DLSS with those
static bool CreateSharedKM10(Shared& s, UINT w, UINT h, DXGI_FORMAT fmt, const char** stepOut, HRESULT* hrOut) {
    const char* step = "D3D10 CreateTexture2D"; HANDLE sh = nullptr;
    D3D10_TEXTURE2D_DESC td{}; td.Width = w; td.Height = h; td.MipLevels = td.ArraySize = 1; td.Format = fmt;
    td.SampleDesc.Count = 1; td.Usage = D3D10_USAGE_DEFAULT; td.BindFlags = D3D10_BIND_RENDER_TARGET | D3D10_BIND_SHADER_RESOURCE;
    td.MiscFlags = D3D10_RESOURCE_MISC_SHARED_KEYEDMUTEX;
    HRESULT hr = g_dev10->CreateTexture2D(&td, nullptr, &s.tex10);
    if (SUCCEEDED(hr)) { step = "GetSharedHandle"; IDXGIResource* r = nullptr; s.tex10->QueryInterface(__uuidof(IDXGIResource), (void**)&r); hr = r ? r->GetSharedHandle(&sh) : E_NOINTERFACE; if (r) r->Release(); }
    if (SUCCEEDED(hr) && sh) { step = "D3D11 OpenSharedResource"; hr = g_dev11->OpenSharedResource(sh, __uuidof(ID3D11Texture2D), (void**)&s.tex11); }
    if (SUCCEEDED(hr) && s.tex11) { step = "keyed mutex"; hr = s.tex10->QueryInterface(__uuidof(IDXGIKeyedMutex), (void**)&s.km10); }
    if (SUCCEEDED(hr) && s.km10) hr = s.tex11->QueryInterface(__uuidof(IDXGIKeyedMutex), (void**)&s.km11);
    if (SUCCEEDED(hr) && s.km11) { step = "first AcquireSync"; hr = s.ownership.TakeGame(s.km10, 100); }
    if (hr == S_OK && s.ownership.GameOwned()) return true;
    *stepOut = step; *hrOut = hr; ReleaseShared(s); return false;
}

// Make the D3D10 copies visible to D3D11: flush the game device and wait for its GPU work to finish.
static bool Sync10Wait() {
    if (!g_evt10) { g_dev10->Flush(); return false; }
    g_evt10->End();
    g_dev10->Flush();
    BOOL done = FALSE; DWORD t0 = GetTickCount();
    HRESULT hr;
    while ((hr = g_evt10->GetData(&done, sizeof(done), 0)) == S_FALSE) {
        if (GetTickCount() - t0 > 100) return false;
        YieldProcessor();
    }
    return hr == S_OK && done;
}
// v234 test 54/63: GPU-side handover. The game's D3D10 device holds every shared texture's keyed mutex (key 0) while
// it renders a frame. At the end it releases them with key 1 (queued behind its work), our D3D11 device acquires key 1
// (the GPU waits, the CPU goes on), copies, releases key 0, and D3D10 takes key 0 back at once, so its next writes wait
// on the GPU for our copies. The render thread no longer waits for the GPU. EndFrameWait=1: it also waits as before.
static bool g_gpuHandover = false;   // ini EndFrameWait=0
static double g_hoMs = 0, g_hoMax = 0; static int g_hoN = 0; static bool g_hoLastGpu = false;
static EyeFilter g_eyeFilter = nullptr; static bool g_copyBack = false, g_plainSharing = false;
// after our D3D11 work on the shared textures: give them back to D3D10
template <class F> static void ForAllShared(F f) { for (Shared& s : g_shared) f(s); for (Shared& s : g_extra) f(s); }
// v234 test 69: with the GPU hand-over the render thread can run a whole frame ahead of a busy GPU; then frames reach
// the headset late, the runtime re-projects them for the head only, and what the controllers hold (arms, weapon)
// trembles (Pala, DLAA, GPU near its limit). A query after our copies marks the end of each frame's GPU work; the next
// frame's hand-over waits for the previous one, so at most one frame is in flight (FrameAheadLimit=0: no limit).
static ID3D11Query* g_frameQ[2] = {}; static bool g_frameQPending[2] = {}; static int g_frameQi = 0; static bool g_frameAheadLimit = true;
static double g_aheadMs = 0, g_aheadMax = 0; static int g_aheadN = 0, g_aheadWaits = 0;
static void FrameQueryMark() {
    if (!g_frameQ[g_frameQi]) { D3D11_QUERY_DESC qd{ D3D11_QUERY_EVENT, 0 }; if (FAILED(g_dev11->CreateQuery(&qd, &g_frameQ[g_frameQi]))) return; }
    g_ctx11->End(g_frameQ[g_frameQi]); g_frameQPending[g_frameQi] = true; g_frameQi ^= 1;
}
static void FrameQueryWaitPrevious() {
    const int p = g_frameQi ^ 1;   // the query issued at the end of the previous frame
    if (!g_frameAheadLimit || !g_frameQ[p] || !g_frameQPending[p]) return;
    double t0 = QpcMs(); BOOL done = FALSE; bool waited = false;
    while (g_ctx11->GetData(g_frameQ[p], &done, sizeof done, 0) == S_FALSE) { waited = true; if (QpcMs() - t0 > 100) break; YieldProcessor(); }
    g_frameQPending[p] = false;
    double d = QpcMs() - t0; g_aheadMs += d; if (d > g_aheadMax) g_aheadMax = d; ++g_aheadN; if (waited) ++g_aheadWaits;
}
// Plain shared resources have no key. Fence their last D3D11 access before
// the game can overwrite them, including after a timeout on the previous frame.
static ID3D11Query* g_plainQuery = nullptr;
static bool g_plainRead = false, g_plainPending = false;
static bool PlainWorkDone() {
    if (g_plainRead) {
        g_ctx11->End(g_plainQuery);
        g_ctx11->Flush();
        g_plainPending = true;
        g_plainRead = false;
    }
    if (!g_plainPending) return true;
    const DWORD start = GetTickCount();
    HRESULT hr;
    while ((hr = g_ctx11->GetData(g_plainQuery, nullptr, 0, 0)) == S_FALSE) {
        if (GetTickCount() - start >= 100) return false;
        YieldProcessor();
    }
    if (hr != S_OK) return false;
    g_plainPending = false;
    return true;
}
// End the frame-ahead query after the last D3D11 draw/copy, inside the
// existing submission. Marking after Flush can leave the event buffered
// until next frame's GetData, even when the GPU already finished the work.
// Keyed ownership and the plain-resource fence are still handled separately.
static void FlushFrame() {
    bool had = false;
    ForAllShared([&](Shared& s) {
        if (s.km11 && s.ownership.CompositorOwned()) had = true;
    });
    if (had) FrameQueryMark();
    g_ctx11->Flush();
}
static bool HandoverDone() {
    bool ok = PlainWorkDone();
    DWORD timeout = ok ? 100 : 0;
    ForAllShared([&](Shared& s) {
        if (!s.km11) return;
        if (s.ownership.ReturnToGame(s.km11, timeout) != S_OK) { ok = false; timeout = 0; }
    });
    ForAllShared([&](Shared& s) {
        if (s.km10 && s.ownership.TakeGame(s.km10, timeout) != S_OK) { ok = false; timeout = 0; }
    });
    return ok;
}
static bool Sync10() {
    if (!HandoverDone()) return false;
    double t0 = QpcMs();
    // DLSS / AFW move more textures between the devices (plain shared ones): those still need the GPU to be done
    const bool plain = !g_kmOk || g_plainSharing;
    const bool wait = !g_gpuHandover || plain || g_copyBack;
    if (wait) {
        if (!Sync10Wait() && plain) return false;
    } else { g_dev10->Flush(); FrameQueryWaitPrevious(); }
    if (plain && !g_plainQuery) {
        const D3D11_QUERY_DESC desc{D3D11_QUERY_EVENT, 0};
        if (FAILED(g_dev11->CreateQuery(&desc, &g_plainQuery))) return false;
    }
    bool ok = true;
    ForAllShared([&](Shared& s) {
        if (s.km10 && s.ownership.ReleaseGame(s.km10) != S_OK) ok = false;
    });
    g_dev10->Flush();
    DWORD timeout = ok ? 100 : 0;
    ForAllShared([&](Shared& s) {
        if (!s.km11) return;
        const HRESULT hr = s.ownership.TakeCompositor(s.km11, timeout);
        if (hr != S_OK) {
            ok = false; timeout = 0;
            static int n = 0; if (n++ < 5) LOG("XR: shared texture unavailable on D3D11 (hr=%08lx)", (unsigned long)hr);
        }
    });
    g_plainRead = ok && plain;
    double d = QpcMs() - t0; g_hoMs += d; if (d > g_hoMax) g_hoMax = d; ++g_hoN; g_hoLastGpu = !wait;
    return ok;
}

static bool CreateChain(Chain& c, int32_t w, int32_t h, int64_t fmt) {
    XrSwapchainCreateInfo ci{ XR_TYPE_SWAPCHAIN_CREATE_INFO };
    ci.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT;
    ci.format = fmt; ci.sampleCount = 1; ci.width = w; ci.height = h; ci.faceCount = 1; ci.arraySize = 1; ci.mipCount = 1;
    if (!Check(p_xrCreateSwapchain(g_sess, &ci, &c.sc), "xrCreateSwapchain")) return false;
    uint32_t n = 0;
    if (Check(p_xrEnumerateSwapchainImages(c.sc, 0, &n, nullptr), "xrEnumerateSwapchainImages") && n) {
        c.images.assign(n, XrSwapchainImageD3D11KHR{ XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR });
        if (!Check(p_xrEnumerateSwapchainImages(c.sc, n, &n, (XrSwapchainImageBaseHeader*)c.images.data()), "xrEnumerateSwapchainImages"))
            n = 0;
    }
    if (!n || n > c.images.size()) {
        p_xrDestroySwapchain(c.sc);
        c = Chain{};
        return false;
    }
    c.images.resize(n);
    c.w = w; c.h = h;
    return true;
}

// ---------------------------------------------------------------- controller input
// Profiles bind to the same logical actions, regardless of headset or dominant hand.
namespace pad=fc2vr::controllers;
static pad::ProfileExtensions g_profileExtensions;
static const pad::Profile* g_layout[2]{};
static pad::PadPress g_padPress[2];
static int g_indexHandle[2]={-1,-1};
static XrAction g_gripClick{},g_pad{},g_padClick{},g_otherLower{},g_otherUpper{},g_bumper{},g_viewButton{};
static XrActionSet g_set = XR_NULL_HANDLE;
static XrAction g_aGrip = XR_NULL_HANDLE, g_aAim = XR_NULL_HANDLE, g_aTrig = XR_NULL_HANDLE, g_aSqueeze = XR_NULL_HANDLE,
                g_aStick = XR_NULL_HANDLE, g_aStickClick = XR_NULL_HANDLE, g_aBtn1 = XR_NULL_HANDLE, g_aBtn2 = XR_NULL_HANDLE,
                g_aMenu = XR_NULL_HANDLE, g_aHaptic = XR_NULL_HANDLE;
static XrPath g_hand[2] = { XR_NULL_PATH, XR_NULL_PATH };
static XrSpace g_gripSpace[2] = { XR_NULL_HANDLE, XR_NULL_HANDLE }, g_aimSpace[2] = { XR_NULL_HANDLE, XR_NULL_HANDLE };
static XrAction g_aPalm=XR_NULL_HANDLE;
static XrSpace g_palmSpace[2]={XR_NULL_HANDLE,XR_NULL_HANDLE};
static fc2vr::controllers::PalmCalibration g_palmCalibration[2];
static bool g_inputOk = false;
static bool g_linkTouchProfiles = false;
static fc2vr::controllers::Detection g_controllerDetection;
static bool g_forceQuestTouch=false;
void SetForceQuestTouch(bool force) {g_forceQuestTouch=force;}
static XrPath g_controllerProfile[2]{};
static char g_fitSystem[XR_MAX_SYSTEM_NAME_SIZE]{},g_fitRuntime[XR_MAX_RUNTIME_NAME_SIZE]{};
static uint64_t g_fitIdentity[2]{};
static int g_detectedModel[2]={-1,-1},g_outlineModel[2]={-2,-2};
static bool g_captureFit=false;
static bool g_preferLeft=false;
using fc2vr::handedness::useLeft;
uint64_t ControllerFitIdentity(int side) {return g_fitIdentity[side];}
// The detected profile belongs to the device; cycling the hologram is visual only.
bool UseIndexHandle(int side) { return g_indexHandle[side]==1; }
int SuggestedControllerModel(int side) {return g_detectedModel[side];}
const char* ControllerModelLabel(int model) {
    return model>=0 && model<8 ? fc2vr::reference::models[model].label : "GRIP AXES";
}
void SetControllerOutline(int side,int model) {g_outlineModel[side]=model;}
static int IdentifyModel(const char* profile) {
    const int linkModel=fc2vr::controllers::LinkTouchOutline(profile);
    if (linkModel>=0) return linkModel;
    if (!strcmp(profile,"/interaction_profiles/valve/index_controller")) return 4;
    if (strstr(profile,"/htc/vive_controller")) return 5;
    if (strstr(profile,"/microsoft/motion_") || strstr(profile,"/samsung/odyssey_")) return 6;
    if (strstr(profile,"/bytedance/pico4_")) return 7;
    if (strstr(profile,"touch_controller_plus") || strstr(profile,"touch_plus")) return 0;
    if (strstr(profile,"touch_controller_pro") || strstr(profile,"touch_pro")) return 3;
    if (!strstr(profile,"/oculus/touch_controller")) return -1;
    if (strstr(g_fitSystem,"PICO 4") || strstr(g_fitSystem,"Pico 4")) return 7;
    if (strstr(g_fitSystem,"Quest 3")) return 0;
    if (strstr(g_fitSystem,"Quest 2") || strstr(g_fitSystem,"Quest2")) return 1;
    if (strstr(g_fitSystem,"Quest Pro")) return 3;
    if (g_controllerDetection.QuestHeadset() || strstr(g_fitSystem,"Rift S")) return 2;
    return -1;
}
static uint64_t FitIdentity(const char* profile) {
    // Keep the hand fits saved on this runtime and headset under 1.2's shared Touch profile.
    if (fc2vr::controllers::LinkTouchOutline(profile)>=0) profile=fc2vr::controllers::LegacyTouch;
    uint64_t hash=14695981039346656037ULL;
    for (const char* s : {static_cast<const char*>(g_fitRuntime),static_cast<const char*>(g_fitSystem),profile}) {
        while (*s) {hash^=static_cast<unsigned char>(*s++); hash*=1099511628211ULL;}
        hash^=255; hash*=1099511628211ULL;
    }
    return hash;
}
static bool g_profilesDirty=true;
static ULONGLONG g_profileRetryAt=0;
static HandState g_hs[2]; // Physical OpenXR slots.
static HandState g_visualRole[2]; // Same role/buttons as gameplay, with visual fallback for tracking loss.
// game-thread copy (XInputGetState runs on the game thread)
struct CsInit { CRITICAL_SECTION cs; CsInit() { InitializeCriticalSection(&cs); } };
static CsInit g_inCsHolder; static CRITICAL_SECTION& g_inCs = g_inCsHolder.cs;
static HandState g_snap[2]; static XrPosef g_snapHead{ { 0, 0, 0, 1 }, { 0, 0, 0 } }; static bool g_snapHeadValid = false;
static uint64_t g_snapSeq = 0; static float g_rumble[2] = { 0, 0 };
static SRWLOCK g_hapticLock=SRWLOCK_INIT;
static fc2vr::haptics::Channel g_hapticChannel[2];
static void SubmitHaptic(int side,const fc2vr::haptics::Command& command);

static XrPath P(const char* s) { XrPath p = XR_NULL_PATH; p_xrStringToPath(g_inst, s, &p); return p; }
static XrAction MakeAction(const char* name, const char* loc, XrActionType t, bool perHand) {
    XrActionCreateInfo ci{ XR_TYPE_ACTION_CREATE_INFO };
    strcpy(ci.actionName, name); strcpy(ci.localizedActionName, loc); ci.actionType = t;
    if (perHand) { ci.countSubactionPaths = 2; ci.subactionPaths = g_hand; }
    XrAction a = XR_NULL_HANDLE;
    if (!Check(p_xrCreateAction(g_set, &ci, &a), name)) return XR_NULL_HANDLE;
    return a;
}
static bool InputImpl() {
    g_hand[0] = P("/user/hand/left"); g_hand[1] = P("/user/hand/right");
    XrActionSetCreateInfo si{ XR_TYPE_ACTION_SET_CREATE_INFO };
    strcpy(si.actionSetName, "gameplay"); strcpy(si.localizedActionSetName, "Gameplay"); si.priority = 0;
    if (!Check(p_xrCreateActionSet(g_inst, &si, &g_set), "xrCreateActionSet")) return false;
    g_aGrip = MakeAction("grip_pose", "Grip pose", XR_ACTION_TYPE_POSE_INPUT, true);
    g_aAim = MakeAction("aim_pose", "Aim pose", XR_ACTION_TYPE_POSE_INPUT, true);
    g_aPalm=g_wantPalmPose && (g_hasPalmPose || g_linkTouchProfiles || g_profileExtensions.Has("XR_KHR_generic_controller")
        || g_profileExtensions.Has("XR_BD_ultra_controller_interaction")) ? MakeAction("palm_pose","Palm location",XR_ACTION_TYPE_POSE_INPUT,true) : XR_NULL_HANDLE;
    g_aTrig = MakeAction("trigger", "Trigger", XR_ACTION_TYPE_FLOAT_INPUT, true);
    g_aSqueeze = MakeAction("squeeze", "Grip", XR_ACTION_TYPE_FLOAT_INPUT, true);
    g_aStick = MakeAction("thumbstick", "Thumbstick", XR_ACTION_TYPE_VECTOR2F_INPUT, true);
    g_aStickClick = MakeAction("thumbstick_click", "Thumbstick click", XR_ACTION_TYPE_BOOLEAN_INPUT, true);
    g_aBtn1 = MakeAction("button_lower", "A / X", XR_ACTION_TYPE_BOOLEAN_INPUT, true);
    g_aBtn2 = MakeAction("button_upper", "B / Y", XR_ACTION_TYPE_BOOLEAN_INPUT, true);
    g_aMenu = MakeAction("menu", "Menu", XR_ACTION_TYPE_BOOLEAN_INPUT, false);
    g_aHaptic = MakeAction("haptic", "Vibration", XR_ACTION_TYPE_VIBRATION_OUTPUT, true);
    if (!g_aGrip || !g_aAim || !g_aTrig || !g_aSqueeze || !g_aStick || !g_aStickClick || !g_aBtn1 || !g_aBtn2 || !g_aMenu || !g_aHaptic) return false;
    g_gripClick=MakeAction("grip_click","Digital grip",XR_ACTION_TYPE_BOOLEAN_INPUT,true);
    g_pad=MakeAction("trackpad","Trackpad",XR_ACTION_TYPE_VECTOR2F_INPUT,true);
    g_padClick=MakeAction("trackpad_click","Trackpad press",XR_ACTION_TYPE_BOOLEAN_INPUT,true);
    const bool frame=g_profileExtensions.Has("XR_VALVE_frame_controller_interaction");
    g_otherLower=frame?MakeAction("other_lower","D-pad left or right X",XR_ACTION_TYPE_BOOLEAN_INPUT,true):XR_NULL_HANDLE;
    g_otherUpper=frame?MakeAction("other_upper","D-pad right or right Y",XR_ACTION_TYPE_BOOLEAN_INPUT,true):XR_NULL_HANDLE;
    g_bumper=frame?MakeAction("frame_bumper","Bumper",XR_ACTION_TYPE_BOOLEAN_INPUT,true):XR_NULL_HANDLE;
    g_viewButton=frame?MakeAction("frame_view","View",XR_ACTION_TYPE_BOOLEAN_INPUT,true):XR_NULL_HANDLE;
    using A=pad::Action;
    const XrAction handles[]={g_aGrip,g_aAim,g_aTrig,g_aSqueeze,g_aStick,g_aStickClick,g_aBtn1,g_aBtn2,
        g_aMenu,g_aHaptic,g_gripClick,g_pad,g_padClick,g_otherLower,g_otherUpper,g_aPalm,g_bumper,g_viewButton};
    static_assert(sizeof handles/sizeof *handles==size_t(A::Count));
    g_palmBindings=false;
    unsigned accepted=0;
    for(const auto& profile:pad::profiles) {
        if(!g_profileExtensions.Has(profile.extension))continue;
        if(!g_linkTouchProfiles && pad::LinkTouchOutline(profile.path)>=0)continue;
        XrInteractionProfileSuggestedBinding sb{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
        sb.interactionProfile=P(profile.path);
        if(!sb.interactionProfile)continue;
        std::vector<XrActionSuggestedBinding> bindings;
        bool complete=true;
        unsigned palms=0;
        pad::Bindings(profile,g_aPalm && (profile.gripSurface || g_hasPalmPose),
            [&](A action,int side,const char* part) {
                char path[XR_MAX_PATH_LENGTH];
                snprintf(path,sizeof path,"/user/hand/%s/%s",side?"right":"left",part);
                const XrPath input=P(path);
                const auto handle=handles[size_t(action)];
                if(!input || !handle) {
                    if(action!=A::Palm)complete=false;
                    return;
                }
                bindings.push_back({handle,input});
                if(action==A::Palm)++palms;
            });
        if(!complete) {LOG("XR: incomplete action paths for %s",profile.path);continue;}
        sb.suggestedBindings=bindings.data();
        sb.countSuggestedBindings=static_cast<uint32_t>(bindings.size());
        auto result=p_xrSuggestInteractionProfileBindings(g_inst,&sb);
        if(palms && XR_SUCCEEDED(result))g_palmBindings=true;
        if(palms && XR_FAILED(result)) {
            sb.countSuggestedBindings-=palms;
            result=p_xrSuggestInteractionProfileBindings(g_inst,&sb);
        }
        LOG("XR: suggested %s bindings: %d (%u paths)",profile.path,int(result),sb.countSuggestedBindings);
        if(XR_SUCCEEDED(result))++accepted;
    }
    if(!accepted)return false;
    for (int h = 0; h < 2; ++h) {
        XrActionSpaceCreateInfo ac{ XR_TYPE_ACTION_SPACE_CREATE_INFO };
        ac.subactionPath = g_hand[h]; ac.poseInActionSpace.orientation.w = 1.0f;
        ac.action = g_aGrip; Check(p_xrCreateActionSpace(g_sess, &ac, &g_gripSpace[h]), "grip space");
        ac.action = g_aAim;  Check(p_xrCreateActionSpace(g_sess, &ac, &g_aimSpace[h]), "aim space");
        if(g_palmBindings) { ac.action=g_aPalm;Check(p_xrCreateActionSpace(g_sess,&ac,&g_palmSpace[h]),"optional palm space"); }
    }
    XrSessionActionSetsAttachInfo ai{ XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO };
    ai.countActionSets = 1; ai.actionSets = &g_set;
    if (!Check(p_xrAttachSessionActionSets(g_sess, &ai), "xrAttachSessionActionSets")) return false;
    LOG("XR: controller input ready (%u profiles accepted)",accepted);
    return true;
}

static float GetF(XrAction a, int h, bool* anyActive) { XrActionStateGetInfo gi{ XR_TYPE_ACTION_STATE_GET_INFO }; gi.action = a; gi.subactionPath = g_hand[h];
    XrActionStateFloat st{ XR_TYPE_ACTION_STATE_FLOAT }; const bool active = p_xrGetActionStateFloat(g_sess,&gi,&st) == XR_SUCCESS && st.isActive;
    *anyActive |= active; return active ? fc2vr::authority::FiniteAxis(st.currentState,0,1) : 0; }
static bool GetB(XrAction a, int h, bool* anyActive) { XrActionStateGetInfo gi{ XR_TYPE_ACTION_STATE_GET_INFO }; gi.action = a; gi.subactionPath = h >= 0 ? g_hand[h] : XR_NULL_PATH;
    XrActionStateBoolean st{ XR_TYPE_ACTION_STATE_BOOLEAN }; const bool active = p_xrGetActionStateBoolean(g_sess,&gi,&st) == XR_SUCCESS && st.isActive;
    *anyActive |= active; return active && st.currentState; }
static XrVector2f GetV(XrAction a, int h, bool* anyActive) { XrActionStateGetInfo gi{ XR_TYPE_ACTION_STATE_GET_INFO }; gi.action = a; gi.subactionPath = g_hand[h];
    XrActionStateVector2f st{ XR_TYPE_ACTION_STATE_VECTOR2F }; const bool active = p_xrGetActionStateVector2f(g_sess,&gi,&st) == XR_SUCCESS && st.isActive;
    *anyActive |= active; return active ? XrVector2f{fc2vr::authority::FiniteAxis(st.currentState.x),fc2vr::authority::FiniteAxis(st.currentState.y)} : XrVector2f{0,0}; }

static fc2vr::authority::PoseCache<XrPosef> g_poseCache[2][2];
static uint8_t g_titleArmed[2]{},g_titleTrigger[2]{};
static fc2vr::authority::RearmGate g_buttonGate[2], g_poseGate[2];
static fc2vr::authority::SupportSqueeze g_supportSqueeze;
static bool g_wasTracked[2]{};
static fc2vr::input::ProfileWalk g_profileWalk;
static InputStamp g_stamp;
static uint64_t g_generation = 1, g_handGeneration[2] = {1,1}, g_spaceGeneration = 1;
static std::atomic<bool> g_heldWeaponForGap{false};
static std::atomic<bool> g_weaponHoldInputGap{false};
static std::atomic<uint64_t> g_barGripTime{0};
void SetBarGripTime(uint64_t receivedMs) { g_barGripTime.store(receivedMs); }
bool ResumablePublicationGap(const InputStamp& last,uint64_t now) {
    return fc2vr::authority::BriefPublicationGap(last,now,g_barGripTime.load());
}
static std::atomic<bool> g_steamVrRuntime{false};
bool SteamVrRuntime() { return g_steamVrRuntime.load(); }
static uint64_t g_publicationGaps=0;
void SetWeaponHoldForInputGap(bool held) { g_heldWeaponForGap.store(held); }
bool WeaponHoldInputGap() { return g_weaponHoldInputGap.load(); }
static std::vector<XrTime> g_referenceChanges;
static void ClearButtons(HandState& s) {
    s.trigger = s.squeeze = 0; s.stick = {0,0}; s.walkOnly={};
    s.stickClick = s.btn1 = s.btn2 = s.menu = false;
    s.extraButtons=0;
}
static bool Neutral(const HandState& s,bool continuingGrip) {
    return s.trigger <= 0.15f && (continuingGrip||s.squeeze <= 0.2f) && fabsf(s.stick.x) <= 0.2f && fabsf(s.stick.y) <= 0.2f
        && !s.stickClick && !s.btn1 && !s.btn2 && !s.menu && !s.extraButtons;
}
static bool FinitePosition(const XrPosef& p) {
    return fc2vr::authority::FinitePosition(p);
}
static bool FiniteOrientation(const XrPosef& p) {
    return fc2vr::authority::FiniteOrientation(p);
}
static fc2vr::authority::PoseEvidence Evidence(bool active, bool located, const XrSpaceLocation& l) {
    return {active,
        located && (l.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT) && FinitePosition(l.pose),
        located && (l.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT) && FiniteOrientation(l.pose),
        located && (l.locationFlags & XR_SPACE_LOCATION_POSITION_TRACKED_BIT) != 0,
        located && (l.locationFlags & XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT) != 0};
}
static void PublishInput(bool synced, const XrPosef& head, bool headValid, XrTime predictedTime = 0) {
    EnterCriticalSection(&g_inCs);
    g_stamp.sequence = ++g_snapSeq;
    g_stamp.receivedMs = GetTickCount64();
    g_stamp.generation = g_generation;
    g_stamp.publicationGaps = g_publicationGaps;
    g_stamp.focused = g_state == XR_SESSION_STATE_FOCUSED;
    g_stamp.synced = synced;
    if (g_captureFit) g_stamp.supportSqueeze=0;
    else g_stamp.supportSqueeze = synced ? g_supportSqueeze.Held() : 0;
    g_stamp.predictedTime = predictedTime;
    for (int h = 0; h < 2; ++h) {
        const bool tracked = headValid && g_hs[h].gripEvidence.Tracked() && g_hs[h].aimEvidence.Tracked();
        if (g_wasTracked[h] && !tracked) ++g_handGeneration[h];
        g_wasTracked[h] = tracked;
        const int role=PhysicalSide(h);
        g_stamp.handGeneration[role] = g_handGeneration[h];
        auto& sample=g_snap[role];
        sample=fc2vr::handedness::ForRole(g_hs,role,LeftHanded());
        sample.walkOnly=g_hs[role].walkOnly;
        sample.extraButtons=g_hs[role].extraButtons;
        sample.frameLayout=g_hs[role].frameLayout;
        sample.indexLayout=g_hs[role].indexLayout;
        g_visualRole[role]=sample;
        if (g_captureFit) ClearButtons(sample);
    }
    g_snapHeadValid = headValid && synced && g_stamp.focused;
    g_snapHead = g_snapHeadValid ? head : XrPosef{{0,0,0,1},{0,0,0}};
    const auto stamp = g_stamp;
    LeaveCriticalSection(&g_inCs);
    static int previousState = -1;
    const int state = (stamp.focused ? 1 : 0) | (stamp.synced ? 2 : 0) | (g_hs[0].poseAuthority ? 4 : 0)
        | (g_hs[1].poseAuthority ? 8 : 0) | (headValid ? 16 : 0);
    if (state != previousState || stamp.sequence % 900 == 0) {
        previousState = state;
        DLOG("XR: input-authority-1 seq=%llu gen=%llu focused=%d sync=%d headTracked=%d L(active=%d gripValid=%d gripTracked=%d aimValid=%d aimTracked=%d held=%d authority=%d gripReason=%s aimReason=%s) R(active=%d gripValid=%d gripTracked=%d aimValid=%d aimTracked=%d held=%d authority=%d gripReason=%s aimReason=%s)",
            (unsigned long long)stamp.sequence,(unsigned long long)stamp.generation,stamp.focused,synced,headValid,
            g_hs[0].active,g_hs[0].gripEvidence.Valid(),g_hs[0].gripEvidence.Tracked(),g_hs[0].aimEvidence.Valid(),g_hs[0].aimEvidence.Tracked(),g_hs[0].gripHeld||g_hs[0].aimHeld,g_hs[0].poseAuthority,g_poseCache[0][0].Reason(),g_poseCache[0][1].Reason(),
            g_hs[1].active,g_hs[1].gripEvidence.Valid(),g_hs[1].gripEvidence.Tracked(),g_hs[1].aimEvidence.Valid(),g_hs[1].aimEvidence.Tracked(),g_hs[1].gripHeld||g_hs[1].aimHeld,g_hs[1].poseAuthority,g_poseCache[1][0].Reason(),g_poseCache[1][1].Reason());
    }
}
static void InvalidateInput(const char* reason, bool clearPoses = false,bool publicationGap = false,bool profile=false) {
    g_profileWalk.Invalidate(profile);
    // A frame stall invalidates actions and poses. Only an established grip
    // may survive, and only across a gap within the same focused input session.
    SetBarGripTime(0);
    g_weaponHoldInputGap.store(publicationGap&&g_heldWeaponForGap.load());
    g_supportSqueeze.Update(0);
    const auto nowMs = GetTickCount64();
    for (int h = 0; h < 2; ++h) {
        g_titleArmed[h]=0;g_titleTrigger[h]=0;g_padPress[h]={};
        g_buttonGate[h].Clear(); g_poseGate[h].Clear();
        g_hs[h] = HandState{};
        // Held visual poses retain their calibration through focus/tracking loss.
        // Profile changes clear detection AND cached poses before calling here.
        g_hs[h].questTouch = g_controllerDetection.QuestTouch(h,g_forceQuestTouch);
        g_hs[h].systemRecenter = g_controllerDetection.SystemRecenter() || g_hs[h].questTouch;
        if(clearPoses) g_palmCalibration[h].Reset();
        g_hs[h].palmOffsetValid=g_palmCalibration[h].Valid();g_hs[h].palmOffset=g_palmCalibration[h].Offset();
        for (int k = 0; k < 2; ++k) {
            if (clearPoses) g_poseCache[h][k].Clear();
            const auto kept = g_poseCache[h][k].Resolve(XrPosef{}, {}, true, nowMs);
            if (k) { g_hs[h].aim = kept.pose; g_hs[h].aimValid = kept.visualValid; g_hs[h].aimHeld = kept.held; }
            else { g_hs[h].grip = kept.pose; g_hs[h].gripValid = kept.visualValid; g_hs[h].gripHeld = kept.held; }
        }
    }
    EnterCriticalSection(&g_inCs);
    const bool wasCurrent = g_stamp.synced;
    ++g_generation; g_rumble[0] = g_rumble[1] = 0;
    // Revoke the published lease atomically; do not leave an old synced stamp
    // readable between generation advancement and the neutral publication below.
    g_stamp.generation = g_generation; g_stamp.synced = false; g_snapHeadValid = false;
    for (auto& snapshot : g_snap) { snapshot.active = snapshot.poseAuthority = false; ClearButtons(snapshot); }
    LeaveCriticalSection(&g_inCs);
    PublishInput(false, {}, false);
    AcquireSRWLockExclusive(&g_hapticLock);
    for(int side=0;side<2;++side){g_hapticChannel[side].Reset();if(wasCurrent&&g_inputOk&&g_running)SubmitHaptic(side,{true,0,0,0});}
    ReleaseSRWLockExclusive(&g_hapticLock);
    if (wasCurrent) LOG("XR: input authority invalidated (%s)", reason);
}
void SetLeftHanded(bool left) {
    g_preferLeft=left;
    if(useLeft.exchange(left && !g_captureFit)!=(left && !g_captureFit)) {
        InvalidateInput("weapon hand changed",true);
        LOG("XR: weapon hand=%s",left?"left":"right");
    }
}
void CaptureHandFitInput(bool capture) {
    if (g_captureFit==capture) return;
    g_captureFit=capture;
    useLeft.store(g_preferLeft && !capture);
    InvalidateInput("live controller calibration");
}
void InvalidateForRecenter() { InvalidateInput("recenter"); }
InputStamp CurrentInputStamp() {
    EnterCriticalSection(&g_inCs); const InputStamp stamp = g_stamp; LeaveCriticalSection(&g_inCs); return stamp;
}
bool InputCurrent(const InputStamp& source, int hand) {
    EnterCriticalSection(&g_inCs);
    const bool ok = fc2vr::authority::Fresh(source,g_stamp,GetTickCount64(),hand)
        && (hand < 0 || (hand < 2 && g_snapHeadValid && g_snap[hand].poseAuthority));
    LeaveCriticalSection(&g_inCs); return ok;
}
bool InputCurrent() { return InputCurrent(CurrentInputStamp()); }
bool InputPublicationPaused() {
    return ResumablePublicationGap(CurrentInputStamp(),GetTickCount64());
}
bool HeadCurrent(const InputStamp& source) {
    EnterCriticalSection(&g_inCs); const auto now = GetTickCount64();
    const bool ok = g_snapHeadValid && fc2vr::authority::Fresh(source,g_stamp,now,0) && fc2vr::authority::Fresh(source,g_stamp,now,1);
    LeaveCriticalSection(&g_inCs); return ok;
}
bool AcceptedInputCurrent(const InputStamp& source, int hand) {
    if (hand < 0 || hand > 1) return false;
    EnterCriticalSection(&g_inCs);
    const bool ok = fc2vr::authority::Fresh(g_stamp,g_stamp,GetTickCount64(),hand)
        && fc2vr::authority::SameContext(source,g_stamp,hand) && g_snapHeadValid && g_snap[hand].poseAuthority;
    LeaveCriticalSection(&g_inCs); return ok;
}
static void ClearControllerProfiles() {
    g_controllerDetection.ClearProfiles();
    for(auto& calibration:g_palmCalibration) calibration.Reset();
    g_controllerProfile[0]=g_controllerProfile[1]=XR_NULL_PATH;
    g_layout[0]=g_layout[1]=nullptr;
    g_indexHandle[0]=g_indexHandle[1]=-1;
    g_fitIdentity[0]=g_fitIdentity[1]=0;
    g_detectedModel[0]=g_detectedModel[1]=-1;
    g_profilesDirty=true; g_profileRetryAt=0;
}
static void RefreshControllerProfiles() {
    if (!g_profilesDirty || GetTickCount64()<g_profileRetryAt) return;
    g_profilesDirty=false; g_profileRetryAt=GetTickCount64()+1000;
    bool changed=false;
    for (int h=0;h<2;++h) {
        XrInteractionProfileState ps{XR_TYPE_INTERACTION_PROFILE_STATE};
        char name[XR_MAX_PATH_LENGTH]{}; uint32_t count=0;
        const bool known=p_xrGetCurrentInteractionProfile(g_sess,g_hand[h],&ps)==XR_SUCCESS
            && ps.interactionProfile!=XR_NULL_PATH
            && p_xrPathToString(g_inst,ps.interactionProfile,sizeof name,&count,name)==XR_SUCCESS
            && count>1 && count<=sizeof name && name[count-1]=='\0';
        if (!known) {
            // An absent controller can briefly report a null profile while idle.
            // Retain the last confirmed identity until the runtime can identify it again.
            g_profilesDirty=true;
            continue;
        }
        const XrPath path=ps.interactionProfile;
        const bool oldQuest=g_controllerDetection.QuestTouch(h,g_forceQuestTouch);
        g_controllerDetection.Profile(h,name,true);
        if (g_controllerProfile[h]!=path || oldQuest!=g_controllerDetection.QuestTouch(h,g_forceQuestTouch)) {
            changed=true;
            for (auto& pose : g_poseCache[h]) pose.Clear();
            g_palmCalibration[h].Reset();
            g_indexHandle[h]=-1;
            LOG("XR: controller alignment %s profile=%s family=%s (per-hand profile)",
                h ? "right" : "left",name,
                g_controllerDetection.QuestTouch(h,g_forceQuestTouch) ? "Quest/Touch" : "OpenXR");
        }
        g_layout[h]=pad::FindProfile(name);
        g_controllerProfile[h]=path;
        g_fitIdentity[h]=FitIdentity(name);
        g_detectedModel[h]=IdentifyModel(name);
    }
    if (changed) InvalidateInput("controller profile changed",false,false,true);
}
static void SyncInput(XrTime t,FrameViews& views) {
    bool spaceChanged = false;
    for (auto it = g_referenceChanges.begin(); it != g_referenceChanges.end();) {
        if (t >= *it) { it = g_referenceChanges.erase(it); ++g_spaceGeneration; spaceChanged = true; }
        else ++it;
    }
    if (spaceChanged) InvalidateInput("reference-space effective",true);
    const auto previous = CurrentInputStamp();
    if (!g_inputOk || g_state != XR_SESSION_STATE_FOCUSED || !g_referenceChanges.empty()) {
        InvalidateInput("unfocused/pending space"); return;
    }
    const auto now=GetTickCount64();
    if(ResumablePublicationGap(previous,now)) {
        ++g_publicationGaps;
        LOG("XR: resumed input after %llu ms publication gap",(unsigned long long)(now-previous.receivedMs));
    } else if(previous.synced && !fc2vr::authority::Fresh(previous,previous,now)) {
        InvalidateInput("publication gap",false,true);
    }
    XrActiveActionSet as{ g_set, XR_NULL_PATH };
    XrActionsSyncInfo si{ XR_TYPE_ACTIONS_SYNC_INFO }; si.countActiveActionSets = 1; si.activeActionSets = &as;
    if (p_xrSyncActions(g_sess, &si) != XR_SUCCESS) { InvalidateInput("sync failed"); return; }
    RefreshControllerProfiles();
    XrSpaceLocation hl{XR_TYPE_SPACE_LOCATION};
    const bool headLocated = g_view && p_xrLocateSpace(g_view,g_local,t,&hl) == XR_SUCCESS;
    views.localHeadTracked = Evidence(headLocated,headLocated,hl).Tracked();
    if (views.localHeadTracked) views.localHead=hl.pose;
    // Publish once with both location results. Valid inferred eyes can share
    // a LOCAL frame with a directly tracked head and controllers.
    const bool headOk = views.valid && views.positionValid && views.localHeadTracked;
    const auto poseNowMs = GetTickCount64();
    XrVector2f liveLeft{};
    bool leftCurrent=false,leftAccepted=false,peerTracked=false;
    for (int h = 0; h < 2; ++h) {
        HandState s;
        s.questTouch = g_controllerDetection.QuestTouch(h,g_forceQuestTouch);
        s.systemRecenter = g_controllerDetection.SystemRecenter() || s.questTouch;
        for (int k = 0; k < 2; ++k) {
            XrActionStateGetInfo gi{XR_TYPE_ACTION_STATE_GET_INFO};
            gi.action = k ? g_aAim : g_aGrip; gi.subactionPath = g_hand[h];
            XrActionStatePose ps{XR_TYPE_ACTION_STATE_POSE};
            const bool active = p_xrGetActionStatePose(g_sess,&gi,&ps) == XR_SUCCESS && ps.isActive;
            XrSpaceLocation l{XR_TYPE_SPACE_LOCATION};
            const bool located = active && p_xrLocateSpace(k ? g_aimSpace[h] : g_gripSpace[h],g_local,t,&l) == XR_SUCCESS;
            const auto evidence = Evidence(active,located,l);
            const auto visual = g_poseCache[h][k].Resolve(l.pose, evidence, true, poseNowMs);
            if (k) { s.aim = visual.pose; s.aimEvidence = evidence; s.aimValid = visual.visualValid; s.aimHeld = visual.held; }
            else { s.grip = visual.pose; s.gripEvidence = evidence; s.gripValid = visual.visualValid; s.gripHeld = visual.held; }
            s.active |= active;
        }
        if(g_layout[h] && g_layout[h]->layout==pad::Layout::Index && g_indexHandle[h]<0
            && s.gripEvidence.Tracked() && s.aimEvidence.Tracked()) {
            g_indexHandle[h]=pad::IndexGeometry(h,s.grip,s.aim);
            LOG("XR: %s Index binding, Valve grip geometry=%d",h?"right":"left",g_indexHandle[h]);
        }
        if(g_palmBindings && g_palmSpace[h] && !g_palmCalibration[h].Valid()
            && s.gripEvidence.Tracked() && s.aimEvidence.Tracked()) {
            XrActionStateGetInfo gi{XR_TYPE_ACTION_STATE_GET_INFO};gi.action=g_aPalm;gi.subactionPath=g_hand[h];
            XrActionStatePose ps{XR_TYPE_ACTION_STATE_POSE};XrSpaceLocation palm{XR_TYPE_SPACE_LOCATION};
            const bool active=p_xrGetActionStatePose(g_sess,&gi,&ps)==XR_SUCCESS && ps.isActive;
            // Relative location removes tracking/world motion; this is a fixed
            // controller calibration, not a second independently filtered pose.
            // Once known, keep it until a context/profile reset: no added
            // per-frame pose query or independent palm tracking jitter.
            const bool located=active && p_xrLocateSpace(g_palmSpace[h],g_gripSpace[h],t,&palm)==XR_SUCCESS;
            const bool trusted=located && (palm.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT) && FinitePosition(palm.pose);
            const bool had=g_palmCalibration[h].Valid();
            if(g_palmCalibration[h].Observe({palm.pose.position.x,palm.pose.position.y,palm.pose.position.z},trusted) && !had) {
                const auto offset=g_palmCalibration[h].Offset();
                LOG("alignment-16: %s runtime palm relative to grip: %.1f %.1f %.1f mm (grip-local axes)",h?"right":"left",offset.x*1000,offset.y*1000,offset.z*1000);
            }
        }
        s.palmOffsetValid=g_palmCalibration[h].Valid();s.palmOffset=g_palmCalibration[h].Offset();
        // Buttons are independent of positional tracking and even pose-action activity.
        bool buttonsActive = false;
        bool triggerActive=false,gripActive=false;
        const auto* profile=g_layout[h];
        s.pauseChord=profile && profile->NeedsChord();
        s.trigger=GetF(g_aTrig,h,&triggerActive);
        const bool digital=profile && profile->digitalGrip && g_gripClick;
        if(digital)s.squeeze=GetB(g_gripClick,h,&gripActive)?1.f:0.f;
        if(!gripActive)s.squeeze=GetF(g_aSqueeze,h,&gripActive);
        if(!digital && !gripActive && g_gripClick)
            s.squeeze=GetB(g_gripClick,h,&gripActive)?1.f:0.f;
        s.fitInputsActive=triggerActive && gripActive;
        buttonsActive=triggerActive || gripActive;
        bool axisActive=false;
        s.stick = GetV(g_aStick,h,&axisActive);
        buttonsActive|=axisActive;
        s.stickClick = GetB(g_aStickClick,h,&buttonsActive);
        bool lowerActive=false,upperActive=false;
        s.btn1 = GetB(g_aBtn1,h,&lowerActive); s.btn2 = GetB(g_aBtn2,h,&upperActive);
        if(profile && (profile->layout==pad::Layout::Motion || profile->layout==pad::Layout::Wand)
            && g_pad && g_padClick) {
            bool padActive=false,pressActive=false;
            const auto xy=GetV(g_pad,h,&padActive);
            const bool click=GetB(g_padClick,h,&pressActive);
            const auto key=g_padPress[h].Update(profile->layout,click && padActive,xy.x,xy.y);
            s.btn1|=key==pad::PadPress::Lower;
            lowerActive|=pressActive && padActive;
            if(profile->layout==pad::Layout::Wand) {
                if(key!=pad::PadPress::Lower)s.stick=xy;
                s.stickClick|=key==pad::PadPress::Stick;
            } else {
                s.btn2|=key==pad::PadPress::Upper;
                upperActive|=pressActive && padActive;
            }
            buttonsActive|=padActive || pressActive;
        }
        s.frameLayout=profile && profile->layout==pad::Layout::Frame;
        s.indexLayout=profile && profile->layout==pad::Layout::Index;
        if(s.frameLayout && g_otherLower && g_otherUpper && g_bumper && g_viewButton) {
            const bool lower=GetB(g_otherLower,h,&buttonsActive);
            const bool upper=GetB(g_otherUpper,h,&buttonsActive);
            const bool bumper=GetB(g_bumper,h,&buttonsActive);
            const bool view=h==0 && GetB(g_viewButton,h,&buttonsActive);
            s.extraButtons=fc2vr::gameplay_bindings::FrameInputs(h,lower,upper,bumper,view);
        }
        buttonsActive|=lowerActive || upperActive;
        if(!triggerActive || s.trigger<.25f)g_titleTrigger[h]=0;
        else if(s.trigger>.60f)g_titleTrigger[h]=1;
        const uint8_t active=uint8_t(lowerActive)|(uint8_t(upperActive)<<1)|(uint8_t(triggerActive)<<2);
        const uint8_t held=uint8_t(s.btn1)|(uint8_t(s.btn2)<<1)|(g_titleTrigger[h]<<2);
        g_titleArmed[h]=active & (g_titleArmed[h] | ~held);
        s.titleButtons=g_titleArmed[h] & held;
        s.menu = h == 0 && GetB(g_aMenu,-1,&buttonsActive);
        s.active |= buttonsActive;
        const bool tracked=headOk&&s.active&&s.gripEvidence.Tracked()&&s.aimEvidence.Tracked();
        const int role=PhysicalSide(h);
        if(role==0)g_supportSqueeze.Update(s.squeeze);
        if(role==1&&!tracked)g_weaponHoldInputGap.store(false);
        const bool continuingGrip=role==1&&tracked&&WeaponHoldInputGap()&&g_heldWeaponForGap.load();
        const bool neutral = Neutral(s,continuingGrip);
        const bool poseNeutral = s.trigger <= 0.15f && (continuingGrip||s.squeeze <= 0.2f);
        s.poseAuthority = g_poseGate[h].Update(tracked,poseNeutral);
        // Recover only a previously claimed support grip. Other uses of the hand
        // still require a neutral pose sample after tracking has returned.
        const bool mortarGrip=role==0 && !s.poseAuthority && g_supportSqueeze.ResumePose(previous,tracked,
            g_wasTracked[h],s.trigger,now,arms::ContinueMortarSupportGrip);
        s.poseAuthority|=mortarGrip;
        const bool accepted=g_buttonGate[h].Update(s.active,neutral);
        if(h==0){
            liveLeft=s.stick;
            leftCurrent=axisActive && tracked && !g_captureFit;
            leftAccepted=accepted;
        }else peerTracked=tracked;
        static unsigned lastFlags[2]={~0u,~0u};
        static ULONGLONG due[2]{};
        unsigned flags=unsigned(accepted)+2*s.active+4*tracked+8*s.poseAuthority;
        if(flags!=lastFlags[h] || now>=due[h]){
            lastFlags[h]=flags;due[h]=now+(role==0 || !accepted?250:1000);
            DLOG("xr t=%llu physical=%d role=%d raw=%.2f,%.2f trigger=%.2f squeeze=%.2f buttons=%d%d%d%d extra=%u active=%d tracked=%d neutral=%d accepted=%d pose=%d",
                (unsigned long long)now,h,role,s.stick.x,s.stick.y,s.trigger,s.squeeze,int(s.stickClick),int(s.btn1),int(s.btn2),int(s.menu),unsigned(s.extraButtons),int(s.active),int(tracked),int(neutral),int(accepted),int(s.poseAuthority));
        }
        if (!accepted) {
            s.fitInputsActive=false;
            const float grip=s.squeeze;
            ClearButtons(s);
            if((continuingGrip||mortarGrip)&&s.poseAuthority)s.squeeze=grip;
        }
        g_hs[h] = s;
    }
    // Both profile invalidations (event and refresh) still clear all gates.
    // Only fresh axes from the same moving left controller may pass separately.
    const bool walkOnly=g_profileWalk.Sample(poseNowMs,g_controllerProfile[0],g_controllerProfile[1],
        leftCurrent,peerTracked,leftAccepted,liveLeft.x,liveLeft.y);
    if(walkOnly)g_hs[0].walkOnly=liveLeft;
    static bool lastWalkOnly=false;
    if(lastWalkOnly!=walkOnly){
        DLOG("walking continuity=%d leftTracked=%d rightTracked=%d buttonsAccepted=%d axis=%.2f,%.2f",
            int(walkOnly),int(leftCurrent),int(peerTracked),int(leftAccepted),liveLeft.x,liveLeft.y);
        lastWalkOnly=walkOnly;
    }
    PublishInput(true,hl.pose,headOk,t);
    float want[2]; EnterCriticalSection(&g_inCs); want[0] = g_rumble[0]; want[1] = g_rumble[1]; LeaveCriticalSection(&g_inCs);
    AcquireSRWLockExclusive(&g_hapticLock);
    for (int h = 0; h < 2; ++h) {
        SubmitHaptic(h,g_hapticChannel[h].Native(GetTickCount64(),want[h]));
    }
    ReleaseSRWLockExclusive(&g_hapticLock);
}
bool InputSnapshot(HandState out[2], XrPosef& head, bool& headValid, InputStamp* stamp) {
    EnterCriticalSection(&g_inCs);
    const bool fresh = fc2vr::authority::Fresh(g_stamp,g_stamp,GetTickCount64());
    if (stamp) *stamp = g_stamp;
    headValid = fresh && g_snapHeadValid;
    head = headValid ? g_snapHead : XrPosef{{0,0,0,1},{0,0,0}};
    for (int h = 0; h < 2; ++h) {
        out[h] = fresh ? g_snap[h] : HandState{};
        // Gameplay uses current tracked evidence. Hand() also retains visual fallback.
        out[h].gripValid = fresh && out[h].poseAuthority && out[h].gripEvidence.Tracked();
        out[h].aimValid = fresh && out[h].poseAuthority && out[h].aimEvidence.Tracked();
    }
    LeaveCriticalSection(&g_inCs); return fresh;
}
void SetRumble(float left, float right) { EnterCriticalSection(&g_inCs); g_rumble[PhysicalSide(0)] = left; g_rumble[PhysicalSide(1)] = right; LeaveCriticalSection(&g_inCs); }
const HandState& Hand(int side) { return g_visualRole[side ? 1 : 0]; }
static void SubmitHaptic(int side,const fc2vr::haptics::Command& command) {
    if(!command.submit)return;
    XrHapticActionInfo hi{ XR_TYPE_HAPTIC_ACTION_INFO }; hi.action = g_aHaptic; hi.subactionPath = g_hand[side ? 1 : 0];
    if (command.amplitude <= 0.0f) { p_xrStopHapticFeedback(g_sess, &hi); return; }
    XrHapticVibration v{ XR_TYPE_HAPTIC_VIBRATION };
    v.amplitude = command.amplitude; v.duration = (XrDuration)(command.seconds * 1e9);
    v.frequency = command.frequency > 0 ? command.frequency : XR_FREQUENCY_UNSPECIFIED;
    p_xrApplyHapticFeedback(g_sess, &hi, (const XrHapticBaseHeader*)&v);
}
void Haptic(int side, float amplitude, float seconds, float frequency) {
    side=PhysicalSide(side?1:0);
    if (!g_inputOk || !g_running) return;
    AcquireSRWLockExclusive(&g_hapticLock);
    if(amplitude<=0||InputCurrent())SubmitHaptic(side,g_hapticChannel[side?1:0].Pulse(GetTickCount64(),amplitude,seconds,frequency));
    ReleaseSRWLockExclusive(&g_hapticLock);
}

// ---------------------------------------------------------------- init
static void ReleaseFeedbackGraphics();
static void Teardown() {
    ReleaseFeedbackGraphics();
    g_ready = false;
    g_frameBegun = false;
    SafeRelease(g_plainQuery); g_plainRead = g_plainPending = false; g_kmOk = true;
    g_controllerDetection.System("",false); ClearControllerProfiles();
    InvalidateInput("teardown",true); g_referenceChanges.clear(); ++g_spaceGeneration;
    for (Shared& s : g_shared) ReleaseShared(s);
    for (Shared& e : g_extra) ReleaseShared(e);
    for (auto& q : g_frameQ) SafeRelease(q); g_frameQPending[0] = g_frameQPending[1] = false;
    g_hud = Chain{}; g_ret = Chain{}; g_dot = Chain{}; SafeRelease(g_dotTex); g_menu = Chain{}; SafeRelease(g_menuTex); g_ammo = Chain{}; SafeRelease(g_ammoTex); g_clk = Chain{}; SafeRelease(g_clkTex); g_hp = Chain{}; SafeRelease(g_hpTex); g_vig = Chain{}; SafeRelease(g_vigTex); SafeRelease(g_vigPlainTex); SafeRelease(g_vigMonoTex[0]); SafeRelease(g_vigMonoTex[1]);
    g_pointerDotReleased=false;
    g_prompt=Chain{}; g_promptReleased=false; g_promptDistance=0;
    g_menuFooterRows=0;g_menuFooterRevision=0;g_menuOn=false;g_menuReleased=false;g_menuDirty=true;
    ++g_menuPixelsRevision;
    g_fitLoading=Chain{};g_fitCardUploaded=false;g_fitEyeTime=0;g_fitEyeMask=0;
    g_eye[0] = Chain{}; g_eye[1] = Chain{}; g_screen = Chain{}; SafeRelease(g_guideTex);
    if (g_inst && p_xrDestroyInstance) p_xrDestroyInstance(g_inst);   // also destroys session/space/swapchains
    g_inst = XR_NULL_HANDLE; g_sess = XR_NULL_HANDLE; g_local = XR_NULL_HANDLE; g_view = XR_NULL_HANDLE; g_sys = XR_NULL_SYSTEM_ID;
    SafeRelease(g_ctx11); SafeRelease(g_dev11);
    g_running = false; g_state = XR_SESSION_STATE_UNKNOWN;
    g_steamVrRuntime.store(false);
    g_linkTouchProfiles=false;
    g_inputOk = false; g_set = XR_NULL_HANDLE;g_aPalm=XR_NULL_HANDLE;g_palmBindings=false;
    for (int h = 0; h < 2; ++h) { g_gripSpace[h] = g_aimSpace[h] = g_palmSpace[h] = XR_NULL_HANDLE;g_palmCalibration[h].Reset();g_hs[h] = HandState{}; }
}

static bool InstanceImpl(ID3D10Device* dev10) {
    g_dev10 = dev10;
    if (!LoadLoader()) return false;
    const char* exts[4+pad::profileCount] = { XR_KHR_D3D11_ENABLE_EXTENSION_NAME };
    g_profileExtensions={};
    bool debugUtils=false;
    p_xrSessionInsertDebugUtilsLabelEXT=nullptr;
    uint32_t nExt = 1;
    {   // v230: log what the runtime offers; enable XR_FB_display_refresh_rate when present (read / request the refresh rate)
        PFN_xrEnumerateInstanceExtensionProperties enumExt = nullptr;
        p_xrGetInstanceProcAddr(XR_NULL_HANDLE, "xrEnumerateInstanceExtensionProperties", (PFN_xrVoidFunction*)&enumExt);
        uint32_t n = 0; g_hasRefreshExt = false;g_hasPalmPose=false;
        if (enumExt && XR_SUCCEEDED(enumExt(nullptr, 0, &n, nullptr)) && n) {
            std::vector<XrExtensionProperties> props(n, XrExtensionProperties{ XR_TYPE_EXTENSION_PROPERTIES });
            enumExt(nullptr, n, &n, props.data());
            static char all[4096]; size_t len = 0; all[0] = 0;
            for (auto& e : props) {
                if (len + strlen(e.extensionName) + 2 < sizeof all) len += snprintf(all + len, sizeof all - len, "%s ", e.extensionName);
                g_profileExtensions.Offer(e.extensionName);
                if (!strcmp(e.extensionName, XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME)) g_hasRefreshExt = true;
                if (!strcmp(e.extensionName,XR_EXT_PALM_POSE_EXTENSION_NAME)) g_hasPalmPose=g_wantPalmPose;
                if (!strcmp(e.extensionName,XR_EXT_DEBUG_UTILS_EXTENSION_NAME)) debugUtils=true;
            }
            LOG("XR: %u runtime extensions: %s", n, all);
        }
        if (g_hasRefreshExt) exts[nExt++] = XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME;
        if(g_hasPalmPose) exts[nExt++]=XR_EXT_PALM_POSE_EXTENSION_NAME;
        if(debugUtils) exts[nExt++]=XR_EXT_DEBUG_UTILS_EXTENSION_NAME;
        for(size_t i=0;i<g_profileExtensions.count;++i)exts[nExt++]=g_profileExtensions.names[i];
        LOG("alignment-16: runtime palm extension requested=%d enabled=%d",g_wantPalmPose,g_hasPalmPose);
        char ip[MAX_PATH]; GetModuleFileNameA(GetModuleHandleA("dinput8.dll"), ip, MAX_PATH);
        char* sl = strrchr(ip, '\\'); if (sl) strcpy(sl + 1, "fc2vr.ini");
        char buf[32] = ""; GetPrivateProfileStringA("VR", "DisplayRefreshRate", "0", buf, sizeof buf, ip); g_wantRefresh = (float)atof(buf);
    }
    XrInstanceCreateInfo ici{ XR_TYPE_INSTANCE_CREATE_INFO };
    strcpy(ici.applicationInfo.applicationName, "FarCry2VR");
    strcpy(ici.applicationInfo.engineName, "Dunia");
    ici.applicationInfo.applicationVersion = 1;
    const bool metaLink=xrprobe::IsMetaLink(xrprobe::Active32());
    ici.applicationInfo.apiVersion = metaLink ? XR_API_VERSION_1_1 : XR_API_VERSION_1_0;
    ici.enabledExtensionCount = nExt; ici.enabledExtensionNames = exts;
    xrlayers::beginInstance();
    {   XrResult cr = p_xrCreateInstance(&ici, &g_inst);
        if (XR_FAILED(cr) && metaLink) {
            LOG("XR: Meta Quest Link OpenXR 1.1 startup returned %d, retrying existing 1.0 Touch path",int(cr));
            ici.applicationInfo.apiVersion=XR_API_VERSION_1_0;
            g_inst=XR_NULL_HANDLE;
            cr=p_xrCreateInstance(&ici,&g_inst);
        }
        if(XR_FAILED(cr) && g_profileExtensions.count) {
            LOG("XR: instance rejected optional controller extensions (%d), retrying core profiles",int(cr));
            nExt-=uint32_t(g_profileExtensions.count);
            g_profileExtensions={};ici.enabledExtensionCount=nExt;g_inst=XR_NULL_HANDLE;
            cr=p_xrCreateInstance(&ici,&g_inst);
        }
        if(XR_FAILED(cr) && debugUtils) {
            LOG("XR: instance rejected optional capture labels (%d); retrying without them",(int)cr);
            debugUtils=false;ici.enabledExtensionCount=--nExt;g_inst=XR_NULL_HANDLE;
            cr=p_xrCreateInstance(&ici,&g_inst);
        }
        if(XR_FAILED(cr) && g_hasPalmPose) {
            LOG("XR: instance rejected optional palm extension (%d); retrying without it",(int)cr);
            g_hasPalmPose=false;ici.enabledExtensionCount=--nExt;g_inst=XR_NULL_HANDLE;
            cr=p_xrCreateInstance(&ici,&g_inst);
        }
        if (XR_FAILED(cr) && g_hasRefreshExt) {
            LOG("XR: retrying with the required D3D11 extension only (%d)", int(cr));
            g_hasRefreshExt = false;
            ici.enabledExtensionCount = 1;
            g_inst = XR_NULL_HANDLE;
            cr = p_xrCreateInstance(&ici, &g_inst);
        }
        xrlayers::endInstance(XR_SUCCEEDED(cr));
        if (XR_FAILED(cr)) {   // v231: say which runtime this 32-bit game was given and whether it can load here
            static bool told = false;
            if (!told) {
                told = true;
                std::wstring src; xrprobe::Runtime a = xrprobe::Active32(&src), b = xrprobe::Active64();
                LOG("XR: runtime for this 32-bit game (%s): %s -> %s (%s)", xrprobe::N(src).c_str(), a.json.empty() ? "(none)" : xrprobe::N(a.json).c_str(),
                    a.library.empty() ? "(no library)" : xrprobe::N(a.library).c_str(), xrprobe::BitsText(a.bits));
                LOG("XR: 64-bit active runtime: %s (%s)", b.json.empty() ? "(none)" : xrprobe::N(b.json).c_str(), xrprobe::BitsText(b.bits));
                for (auto& r : xrprobe::Installed()) LOG("XR: installed runtime %s: %s", xrprobe::N(r.json).c_str(), xrprobe::BitsText(r.bits));
                if (cr == XR_ERROR_RUNTIME_UNAVAILABLE || a.bits != xrprobe::Bits32)
                    LOG("XR: Far Cry 2 is a 32-bit game and needs an OpenXR runtime with 32-bit support (for example Virtual Desktop, or SteamVR 2.17 or later set as the OpenXR runtime). Pick one under Launcher > Display > OpenXR runtime.");
            }
        }
        if (!Check(cr, "xrCreateInstance")) return false;
        g_linkTouchProfiles=metaLink && ici.applicationInfo.apiVersion==XR_API_VERSION_1_1;
        if (metaLink) LOG("XR: Meta Quest Link using OpenXR 1.%u",unsigned(XR_VERSION_MINOR(ici.applicationInfo.apiVersion)));
    }
    if (!LoadInstanceFuncs()) { snprintf(g_err, sizeof(g_err), "function load failed"); return false; }
    if(debugUtils) p_xrGetInstanceProcAddr(g_inst,"xrSessionInsertDebugUtilsLabelEXT",(PFN_xrVoidFunction*)&p_xrSessionInsertDebugUtilsLabelEXT);
    LOG("capture-menu-109: optional frame menu labels %s",p_xrSessionInsertDebugUtilsLabelEXT ? "available" : "unavailable");
    o_xrWaitFrame = p_xrWaitFrame; p_xrWaitFrame = W_xrWaitFrame;
    o_xrEndFrame = p_xrEndFrame; p_xrEndFrame = W_xrEndFrame;
    if (g_hasRefreshExt) {
        p_xrGetInstanceProcAddr(g_inst, "xrEnumerateDisplayRefreshRatesFB", (PFN_xrVoidFunction*)&p_xrEnumerateDisplayRefreshRatesFB);
        p_xrGetInstanceProcAddr(g_inst, "xrGetDisplayRefreshRateFB", (PFN_xrVoidFunction*)&p_xrGetDisplayRefreshRateFB);
        p_xrGetInstanceProcAddr(g_inst, "xrRequestDisplayRefreshRateFB", (PFN_xrVoidFunction*)&p_xrRequestDisplayRefreshRateFB);
    }
    XrInstanceProperties ip{ XR_TYPE_INSTANCE_PROPERTIES };
    p_xrGetInstanceProperties(g_inst, &ip);
    const bool steamVr=std::strncmp(ip.runtimeName,"SteamVR",7)==0
        && (ip.runtimeName[7]=='\0' || ip.runtimeName[7]=='/' || ip.runtimeName[7]==' ');
    g_steamVrRuntime.store(steamVr);
    if(steamVr) LOG("controls: SteamVR pause menu on A+X");
    LOG("XR: runtime %s %u.%u.%u", ip.runtimeName, XR_VERSION_MAJOR(ip.runtimeVersion),
        XR_VERSION_MINOR(ip.runtimeVersion), XR_VERSION_PATCH(ip.runtimeVersion));
    XrSystemGetInfo sgi{ XR_TYPE_SYSTEM_GET_INFO }; sgi.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    if (!Check(p_xrGetSystem(g_inst, &sgi, &g_sys), "xrGetSystem")) return false;   // headset absent: retryable
    g_fatal = true;   // from here on, failures are not fixed by retrying; avoid session churn
    XrSystemProperties sp{ XR_TYPE_SYSTEM_PROPERTIES };
    const bool systemKnown=p_xrGetSystemProperties(g_inst,g_sys,&sp)==XR_SUCCESS;
    sp.systemName[XR_MAX_SYSTEM_NAME_SIZE-1]='\0';
    snprintf(g_fitSystem,sizeof g_fitSystem,"%s",systemKnown?sp.systemName:"");
    snprintf(g_fitRuntime,sizeof g_fitRuntime,"%s",ip.runtimeName);
    g_controllerDetection.System(sp.systemName,systemKnown); ClearControllerProfiles();
    LOG("XR: system '%s'; Quest alignment headset match=%d",systemKnown ? sp.systemName : "unknown",g_controllerDetection.QuestHeadset());
    uint32_t nv = 0; XrViewConfigurationView vcv[2]{ { XR_TYPE_VIEW_CONFIGURATION_VIEW }, { XR_TYPE_VIEW_CONFIGURATION_VIEW } };
    p_xrEnumerateViewConfigurationViews(g_inst, g_sys, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 2, &nv, vcv);
    g_recW = vcv[0].recommendedImageRectWidth; g_recH = vcv[0].recommendedImageRectHeight;
    LOG("XR: recommended eye %ux%u", g_recW, g_recH);
    XrGraphicsRequirementsD3D11KHR req{ XR_TYPE_GRAPHICS_REQUIREMENTS_D3D11_KHR };
    if (!Check(p_xrGetD3D11GraphicsRequirementsKHR(g_inst, g_sys, &req), "xrGetD3D11GraphicsRequirementsKHR")) return false;
    if (!CreateD3D11(req.adapterLuid)) return false;
    XrGraphicsBindingD3D11KHR gb{ XR_TYPE_GRAPHICS_BINDING_D3D11_KHR }; gb.device = g_dev11;
    XrSessionCreateInfo sci{ XR_TYPE_SESSION_CREATE_INFO }; sci.next = &gb; sci.systemId = g_sys;
    // Some 32-bit runtimes can exit inside the call, without returning an XR error.
    LOG("XR: entering xrCreateSession on thread %lu", (unsigned long)GetCurrentThreadId());
    const XrResult sessionResult = p_xrCreateSession(g_inst, &sci, &g_sess);
    LOG("XR: xrCreateSession returned %d", (int)sessionResult);
    if (!Check(sessionResult, "xrCreateSession")) return false;
    LogRefreshRates("at session start");
    if (g_wantRefresh > 0 && p_xrRequestDisplayRefreshRateFB) {
        XrResult rr = p_xrRequestDisplayRefreshRateFB(g_sess, g_wantRefresh);
        LOG("XR: DisplayRefreshRate=%.0f requested -> %d", g_wantRefresh, (int)rr);
    }
    XrReferenceSpaceCreateInfo rs{ XR_TYPE_REFERENCE_SPACE_CREATE_INFO };
    rs.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL; rs.poseInReferenceSpace.orientation.w = 1.0f;
    if (!Check(p_xrCreateReferenceSpace(g_sess, &rs, &g_local), "xrCreateReferenceSpace")) return false;
    rs.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
    if (p_xrCreateReferenceSpace(g_sess, &rs, &g_view) != XR_SUCCESS) { g_view = XR_NULL_HANDLE; LOG("XR: no VIEW space"); }
    g_inputOk = InputImpl();
    if (!g_inputOk) LOG("XR: controller input unavailable (%s)", g_err);
    return true;
}

// Pick a swapchain format in the source's typeless family, preferring the sRGB variant
// (the game's output is already gamma-encoded, so an sRGB swapchain displays it correctly).
static int64_t ChooseFormat(DXGI_FORMAT src) {
    uint32_t nf = 0; p_xrEnumerateSwapchainFormats(g_sess, 0, &nf, nullptr);
    std::vector<int64_t> fmts(nf); p_xrEnumerateSwapchainFormats(g_sess, nf, &nf, fmts.data());
    DXGI_FORMAT want[2] = { SrgbOf(src), src };
    for (DXGI_FORMAT w : want) for (int64_t f : fmts) if (f == (int64_t)w) return f;
    for (int64_t f : fmts) if (TypelessFamily((DXGI_FORMAT)f) == TypelessFamily(src)) return f;
    return 0;
}

static bool SwapchainsImpl(const D3D10_TEXTURE2D_DESC& eye, const D3D10_TEXTURE2D_DESC& bb) {
    g_eyeW = eye.Width; g_eyeH = eye.Height; g_eyeFormat = eye.Format;
    g_w = bb.Width; g_h = bb.Height; g_bbFormat = bb.Format; g_bbMsaa = bb.SampleDesc.Count > 1;
    LOG("XR: eye targets %ux%u fmt=%d, backbuffer %ux%u fmt=%d samples=%u", g_eyeW, g_eyeH, (int)g_eyeFormat,
        g_w, g_h, (int)g_bbFormat, bb.SampleDesc.Count);
    int64_t fe = ChooseFormat(g_eyeFormat), fs = ChooseFormat(g_bbFormat);
    if (!fe || !fs) { snprintf(g_err, sizeof(g_err), "no compatible swapchain format (eye %d, screen %d)", (int)g_eyeFormat, (int)g_bbFormat); LOG("XR: %s", g_err); return false; }
    LOG("XR: swapchain formats eye=%lld screen=%lld", (long long)fe, (long long)fs);
    g_eyeChainFmt = (DXGI_FORMAT)fe;
    {   const int32_t cw = (int32_t)(g_outW ? g_outW : g_eyeW), ch = (int32_t)(g_outH ? g_outH : g_eyeH);
        if (g_outW) LOG("XR: DLSS upscaling: eyes render %ux%u, shown %dx%d", g_eyeW, g_eyeH, cw, ch);
        for (int e = 0; e < 2; ++e) if (!CreateChain(g_eye[e], cw, ch, fe)) return false; }
    if (!CreateChain(g_screen, (int32_t)g_w, (int32_t)g_h, fs)) return false;
    for (int i = 0; i < 2; ++i) if (!CreateShared(g_shared[i], g_eyeW, g_eyeH, g_eyeFormat)) { snprintf(g_err, sizeof(g_err), "shared eye texture %d failed", i); return false; }
    if (!CreateShared(g_shared[2], g_w, g_h, g_bbFormat)) { snprintf(g_err, sizeof(g_err), "shared screen texture failed"); return false; }
    if (CreateChain(g_hud, (int32_t)g_eyeW, (int32_t)g_eyeH, fe) && CreateShared(g_shared[3], g_eyeW, g_eyeH, g_eyeFormat)) LOG("XR: HUD layer %ux%u ready", g_eyeW, g_eyeH);
    else { LOG("XR: HUD layer unavailable"); ReleaseShared(g_shared[3]); }
    if (g_view && g_shared[3].tex11 && CreateChain(g_prompt,fc2vr::prompt::Width,fc2vr::prompt::Height,fe)) {
        if (!CreateShared(g_shared[5],g_prompt.w,g_prompt.h,g_eyeFormat)) ReleaseShared(g_shared[5]);
        for(int y=0;y<PromptSide;++y) for(int x=0;x<PromptSide;++x)
            g_promptPixels[y*PromptSide+x]=fc2vr::prompt::Pixel(x+.5f,y+.5f);
    }
    if (CreateChain(g_ret, (int32_t)g_eyeW, (int32_t)g_eyeH, fe) && CreateShared(g_shared[4], g_eyeW, g_eyeH, g_eyeFormat)) LOG("XR: reticle layer ready");
    else { LOG("XR: reticle layer unavailable"); ReleaseShared(g_shared[4]); }
    if (CreateChain(g_ammo, AmmoW, AmmoH, fe)) {
        D3D11_TEXTURE2D_DESC td{}; td.Width = AmmoW; td.Height = AmmoH; td.MipLevels = td.ArraySize = 1; td.Format = (DXGI_FORMAT)fe;
        td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(g_dev11->CreateTexture2D(&td, nullptr, &g_ammoTex))) g_ammoTex = nullptr;
    }
    if (CreateChain(g_clk, ClockW, ClockH, fe)) {
        D3D11_TEXTURE2D_DESC td{}; td.Width = ClockW; td.Height = ClockH; td.MipLevels = td.ArraySize = 1; td.Format = (DXGI_FORMAT)fe;
        td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(g_dev11->CreateTexture2D(&td, nullptr, &g_clkTex))) g_clkTex = nullptr;
    }
    if (CreateChain(g_hp, HealthW, HealthH, fe)) {
        D3D11_TEXTURE2D_DESC td{}; td.Width = HealthW; td.Height = HealthH; td.MipLevels = td.ArraySize = 1; td.Format = (DXGI_FORMAT)fe;
        td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(g_dev11->CreateTexture2D(&td, nullptr, &g_hpTex))) g_hpTex = nullptr;
    }
    if (CreateChain(g_menu, MenuW, MenuH, fe)) {
        D3D11_TEXTURE2D_DESC td{}; td.Width = MenuW; td.Height = MenuH; td.MipLevels = td.ArraySize = 1; td.Format = (DXGI_FORMAT)fe;
        td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(g_dev11->CreateTexture2D(&td, nullptr, &g_menuTex))) g_menuTex = nullptr;
    }
    if (CreateChain(g_dot, 64, 64, fe)) {   // white dot with a dark rim, premultiplied alpha
        static uint32_t px[64 * 64];
        for (int y = 0; y < 64; ++y) for (int x = 0; x < 64; ++x) {
            float dx = x + 0.5f - 32, dy = y + 0.5f - 32, r = sqrtf(dx * dx + dy * dy);
            float a = r < 22 ? 1.0f : r < 30 ? 1.0f - (r - 22) / 8 : 0.0f;    // body + soft edge
            float c = r < 18 ? 1.0f : r < 22 ? 1.0f - (r - 18) / 4 * 0.8f : 0.2f;   // white centre, dark rim
            uint8_t A = (uint8_t)(a * 255), C = (uint8_t)(a * c * 255);
            px[y * 64 + x] = (uint32_t)C | ((uint32_t)C << 8) | ((uint32_t)C << 16) | ((uint32_t)A << 24);
        }
        D3D11_TEXTURE2D_DESC td{}; td.Width = td.Height = 64; td.MipLevels = td.ArraySize = 1; td.Format = (DXGI_FORMAT)fe;
        td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA sd{ px, 64 * 4, 0 };
        if (SUCCEEDED(g_dev11->CreateTexture2D(&td, &sd, &g_dotTex))) LOG("XR: aiming dot layer ready"); else g_dotTex = nullptr;
    }
    if (CreateChain(g_vig, 1024, 1024, fe)) {   // black outside a circle, crosshair inside (premultiplied alpha)
        const int N = 1024; const float R = N * 0.5f - 6;
        std::vector<uint32_t> px((size_t)N * N);
        FillScopeReticle(px.data(),N,g_scopeCross);
        D3D11_TEXTURE2D_DESC td{}; td.Width = td.Height = N; td.MipLevels = td.ArraySize = 1; td.Format = (DXGI_FORMAT)fe;
        td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA sd{ px.data(), N * 4, 0 };
        if (SUCCEEDED(g_dev11->CreateTexture2D(&td, &sd, &g_vigTex))) LOG("XR: scope window layer ready"); else g_vigTex = nullptr;
        // v214: the monocular's window - the round rim only (the game draws its own targeting ring)
        for (int y = 0; y < N; ++y) for (int x = 0; x < N; ++x) {
            float dx = x + 0.5f - N * 0.5f, dy = y + 0.5f - N * 0.5f, r = sqrtf(dx * dx + dy * dy);
            float a = r > R ? 1.0f : r > R - 10 ? (r - (R - 10)) / 10 : 0.0f;
            px[(size_t)y * N + x] = (uint32_t)(uint8_t)(fminf(1.0f, a) * 255) << 24;
        }
        if (FAILED(g_dev11->CreateTexture2D(&td, &sd, &g_vigPlainTex))) g_vigPlainTex = nullptr;
        // v217: the monocular's targeting ring (red; green with something taggable in it), drawn by the mod in the window
        for (int k = 0; k < 2; ++k) {
            const float rr = R * g_monoRing, half = 3.0f;   // v218: ring radius (MonocularRingSize, part of the window radius)   // ring radius and half thickness (px of 1024)
            const float col[2][3] = { { 0.95f, 0.12f, 0.08f }, { 0.20f, 0.95f, 0.25f } };
            for (int y = 0; y < N; ++y) for (int x = 0; x < N; ++x) {
                float dx = x + 0.5f - N * 0.5f, dy = y + 0.5f - N * 0.5f, r = sqrtf(dx * dx + dy * dy);
                float a = r > R ? 1.0f : r > R - 10 ? (r - (R - 10)) / 10 : 0.0f;   // rim (black)
                float c = fminf(1.0f, fmaxf(0.0f, half + 0.5f - fabsf(r - rr)));     // ring (antialiased)
                float A = fminf(1.0f, a + c * 0.9f * (1.0f - a));
                float cr = col[k][0] * c * 0.9f, cg = col[k][1] * c * 0.9f, cb = col[k][2] * c * 0.9f;   // premultiplied
                px[(size_t)y * N + x] = (uint32_t)(uint8_t)(cr * 255) | ((uint32_t)(uint8_t)(cg * 255) << 8) | ((uint32_t)(uint8_t)(cb * 255) << 16) | ((uint32_t)(uint8_t)(A * 255) << 24);
            }
            if (FAILED(g_dev11->CreateTexture2D(&td, &sd, &g_vigMonoTex[k]))) g_vigMonoTex[k] = nullptr;
        }
    }
    else LOG("XR: scope window layer unavailable");
    g_ready = true; g_fatal = false;
    LOG("XR: ready");
    return true;
}

ID3D10Texture2D* HudTexture() { return g_shared[3].tex10; }
void SetClockImage(const uint32_t* px) { if (px) { memcpy(g_clkPx, px, sizeof g_clkPx); g_clkDirty = true; g_clkHave = true; } }
void SetClockLayer(const XrPosef& pose, float width) { if (g_clk.sc && g_clkTex && g_clkHave) { g_clkOn = true; g_clkPose = pose; g_clkWidth = width; } }
void SetHealthImage(const uint32_t* px) { if (px) { memcpy(g_hpPx, px, sizeof g_hpPx); g_hpDirty = true; g_hpHave = true; } }
void SetHealthLayer(const XrPosef& pose, float width) { if (g_hp.sc && g_hpTex && g_hpHave) { g_hpOn = true; g_hpPose = pose; g_hpWidth = width; } }
void SetAmmoImage(const uint32_t* px) { if (px) { memcpy(g_ammoPx, px, sizeof g_ammoPx); g_ammoDirty = true; g_ammoHave = true; } }
void SetMenu(const uint32_t* px, const XrPosef& pose, float width) {
    if (!g_menu.sc || !g_menuTex) return;
    if (px) { memcpy(g_menuPx, px, sizeof g_menuPx); g_menuDirty = true; g_menuFooterRevision=0; ++g_menuPixelsRevision; }
    g_menuFooterRows=0;
    g_menuOn = true; g_menuPose = pose; g_menuWidth = width;
}
void SetMenuFooter(const uint32_t* pixels,int rows,uint32_t revision,bool overMenu) {
    // A toast or editor already using this texture takes precedence.
    if (g_menuOn || !g_menu.sc || !g_menuTex || !g_hudOn || !g_hudMenu || g_hudBandOn
        || !pixels || !revision || rows<=0 || rows>MenuH) return;
    if (g_menuFooterRevision!=revision) {
        memcpy(g_menuPx,pixels,rows*MenuW*sizeof(*pixels));
        g_menuDirty=true;g_menuFooterRevision=revision;
        ++g_menuPixelsRevision;
    }
    g_menuFooterRows=rows;g_menuFooterOverPanel=overMenu;g_menuOn=true;
}
void SetDotLayer(const XrPosef& pose, float size) { if (g_dot.sc && g_dotTex) { g_dotOn = true; g_dotPose = pose; g_dotSize = size; } }
ID3D10Texture2D* ReticleTexture() { return g_shared[4].tex10; }
void SetReticleLayer(const XrPosef& pose, float width, float frac) { if (g_ret.sc && g_shared[4].tex11) { g_retOn = true; g_retPose = pose; g_retWidth = width; g_retFrac = frac; } }
void SetHudLayer(const XrPosef& pose, float width, bool viewSpace, float contentAspect, bool menu) { if (g_hud.sc && g_shared[3].tex11) { g_hudOn = true; g_hudMenu = menu; g_hudPose = pose; g_hudWidth = width; g_hudView = viewSpace && g_view; g_hudAspect = contentAspect; } }
ID3D10Texture2D* PromptTexture() { return g_shared[5].tex10; }
void SetInteractionPrompt(float distance, bool native) {
    g_promptDistance=distance;
    g_promptNative=native;
}

bool InitInstance(ID3D10Device* dev10, uint32_t& recW, uint32_t& recH) {
    if (g_sess) { recW = g_recW; recH = g_recH; return true; }
    if (InstanceImpl(dev10)) { recW = g_recW; recH = g_recH; return true; }
    Teardown();
    return false;
}

static bool ArcInit();
bool InitSwapchains(const D3D10_TEXTURE2D_DESC& eye, const D3D10_TEXTURE2D_DESC& bb) {
    if (g_ready) return true;
    if (SwapchainsImpl(eye, bb)) {
        // Damage indicators share the throwing arc shaders. Prepare the device
        // objects here so the first hit doesn't compile HLSL inside an eye pass.
        // Swapchain views still require an acquired image. Feedback is optional.
        if (g_dev11) ArcInit();
        return true;
    }
    Teardown();
    return false;
}

// ---------------------------------------------------------------- events
void PollEvents() {
    if (!g_inst) return;
    XrEventDataBuffer ev{ XR_TYPE_EVENT_DATA_BUFFER };
    while (p_xrPollEvent(g_inst, &ev) == XR_SUCCESS) {
        if (ev.type == XR_TYPE_EVENT_DATA_INTERACTION_PROFILE_CHANGED) {
            const auto* change=(const XrEventDataInteractionProfileChanged*)&ev;
            if (change->session==g_sess) {
                // A driver can change devices without changing the emulated profile.
                ClearControllerProfiles();
                InvalidateInput("controller profile event",true,false,true);
            }
        }
        if (ev.type == XR_TYPE_EVENT_DATA_EVENTS_LOST) {
            ClearControllerProfiles(); InvalidateInput("events lost",true);
        }
        if (ev.type == XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING) { g_running = false; InvalidateInput("instance loss",true); }
        if (ev.type == XR_TYPE_EVENT_DATA_DISPLAY_REFRESH_RATE_CHANGED_FB) {
            auto* d = (XrEventDataDisplayRefreshRateChangedFB*)&ev;
            LOG("XR: display refresh changed %.1f -> %.1f Hz", d->fromDisplayRefreshRate, d->toDisplayRefreshRate);
        }
        if (ev.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
            auto* s = (XrEventDataSessionStateChanged*)&ev;
            if (s->session != g_sess) { ev = XrEventDataBuffer{XR_TYPE_EVENT_DATA_BUFFER}; continue; }
            g_state = s->state;
            // Refresh after focus returns as well as on profile-change events.
            if (g_state == XR_SESSION_STATE_FOCUSED) { g_profilesDirty=true; g_profileRetryAt=0; }
            if (g_state != XR_SESSION_STATE_FOCUSED) InvalidateInput("session state");
            LOG("XR: session state %d", (int)g_state);
            if (g_state == XR_SESSION_STATE_READY) {
                g_menuReleased=false;
                XrSessionBeginInfo bi{ XR_TYPE_SESSION_BEGIN_INFO };
                bi.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
                if (Check(p_xrBeginSession(g_sess, &bi), "xrBeginSession")) g_running = true;
            } else if (g_state == XR_SESSION_STATE_STOPPING) {
                p_xrEndSession(g_sess); g_running = false;
            } else if (g_state == XR_SESSION_STATE_EXITING || g_state == XR_SESSION_STATE_LOSS_PENDING) {
                g_running = false;
            }
        }
        if (ev.type == XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING) {
            const auto* change = (const XrEventDataReferenceSpaceChangePending*)&ev;
            if (change->session == g_sess && change->referenceSpaceType == XR_REFERENCE_SPACE_TYPE_LOCAL) {
                g_referenceChanges.push_back(change->changeTime);
                InvalidateInput("reference-space pending");
                LOG("XR: LOCAL reference change queued at %lld", (long long)change->changeTime);
            }
        }
        ev = XrEventDataBuffer{ XR_TYPE_EVENT_DATA_BUFFER };
    }
}

// ---------------------------------------------------------------- frames
static bool WaitBegin(XrFrameState& fs) {
    XrFrameWaitInfo wi{ XR_TYPE_FRAME_WAIT_INFO };
    if (!Check(p_xrWaitFrame(g_sess, &wi, &fs), "xrWaitFrame")) { InvalidateInput("wait failed"); return false; }
    XrFrameBeginInfo bi{ XR_TYPE_FRAME_BEGIN_INFO };
    XrResult r = p_xrBeginFrame(g_sess, &bi);
    if (!Check(r, "xrBeginFrame")) { InvalidateInput("begin failed"); return false; }
    // A scope or flat-screen submission may have skipped the regular layer list.
    if (g_menuFooterRows) {g_menuFooterRows=0;g_menuOn=false;}
    g_frameBegun = true;
    diag::GpuFrameStart(g_dev10);
    return true;
}

bool BeginFrame(FrameViews& out) {
    out = FrameViews{};
    if (!SessionRunning() || g_frameBegun) return false;
    // Screen and scope frames can bypass the stereo EndFrame.
    g_eyeRectSet[0]=g_eyeRectSet[1]=false;
    g_eyeTransfer[0]=g_eyeTransfer[1]={};
    const bool gameOwnsTextures = HandoverDone();
    XrFrameState fs{ XR_TYPE_FRAME_STATE };
    if (!WaitBegin(fs)) return false;
    if (!gameOwnsTextures) {
        SyncInput(fs.predictedDisplayTime,out); // buttons still work without a spatial frame
        XrFrameEndInfo end{XR_TYPE_FRAME_END_INFO};
        end.displayTime = fs.predictedDisplayTime;
        end.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
        Check(p_xrEndFrame(g_sess, &end), "xrEndFrame(shared textures unavailable)");
        g_frameBegun = false;
        return false;
    }
    out.displayTime = fs.predictedDisplayTime;
    out.shouldRender = fs.shouldRender == XR_TRUE;
    XrViewLocateInfo li{ XR_TYPE_VIEW_LOCATE_INFO };
    li.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    li.displayTime = fs.predictedDisplayTime; li.space = g_local;
    XrViewState vs{ XR_TYPE_VIEW_STATE }; uint32_t n = 0;
    out.views[0].type = out.views[1].type = XR_TYPE_VIEW;
    if (XR_SUCCEEDED(p_xrLocateViews(g_sess, &li, &vs, 2, &n, out.views)) && n == 2 &&
        (vs.viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT) && FiniteOrientation(out.views[0].pose) && FiniteOrientation(out.views[1].pose))
        out.valid = true;
    out.positionValid = out.valid && (vs.viewStateFlags & XR_VIEW_STATE_POSITION_VALID_BIT)
        && FinitePosition(out.views[0].pose) && FinitePosition(out.views[1].pose);
    const XrViewStateFlags trackedViews = XR_VIEW_STATE_ORIENTATION_VALID_BIT | XR_VIEW_STATE_POSITION_VALID_BIT
        | XR_VIEW_STATE_ORIENTATION_TRACKED_BIT | XR_VIEW_STATE_POSITION_TRACKED_BIT;
    out.poseTracked=out.positionValid && (vs.viewStateFlags & trackedViews)==trackedViews;
    SyncInput(fs.predictedDisplayTime,out);
    out.spaceGeneration = g_spaceGeneration; // SyncInput applies effective LOCAL changes
    return true;
}

static void CopyInto(Shared& s, ID3D10Texture2D* src, bool msaa, DXGI_FORMAT fmt) {
    if (msaa) g_dev10->ResolveSubresource(s.tex10, 0, src, 0, fmt);
    else      g_dev10->CopyResource(s.tex10, src);
}

void CopyEye(int eye, ID3D10Texture2D* src, bool visibleOnly) {
    if(!g_ready || eye<0 || eye>1)return;
    // Full images are needed by temporal filters and by reconstructed eyes.
    auto& area=g_eyeTransfer[eye];
    area={};
    if(visibleOnly && g_eyeRectSet[eye] && !g_outW && !g_copyBack
        && g_eye[eye].w==int(g_eyeW) && g_eye[eye].h==int(g_eyeH))
        area=fc2vr::presentation::VisibleEyeTransfer(g_eye[eye].w,g_eye[eye].h,g_eyeRect[eye]);
    if(area) {
        const D3D10_BOX box{area.left,area.top,0,area.right,area.bottom,1};
        g_dev10->CopySubresourceRegion(g_shared[eye].tex10,0,box.left,box.top,0,src,0,&box);
    } else CopyInto(g_shared[eye],src,false,g_eyeFormat);
}

static void DrawEyeFeedback(ID3D11Texture2D* tex, int e, const XrRect2Di& rect, bool transparent=false);
template<class Draw> static bool WriteChainImage(Chain& chain, Draw draw) {
    const fc2vr::presentation::SwapchainCalls calls{
        p_xrAcquireSwapchainImage, p_xrWaitSwapchainImage, p_xrReleaseSwapchainImage};
    return chain.image.Write(chain.sc, calls, [&](uint32_t index) {
        return index < chain.images.size() && chain.images[index].texture && draw(chain.images[index].texture);
    }, Check);
}
// Only allocate this view-locked card when entering calibration from the title.
static bool FillFitLoadingQuad(XrCompositionLayerQuad& quad) {
    if(!g_view || !g_ready || !g_ctx11)return false;
    constexpr int width=384,height=64;
    if(!g_fitLoading.sc) {
        const auto format=ChooseFormat(DXGI_FORMAT_R8G8B8A8_UNORM);
        if(!format || !CreateChain(g_fitLoading,width,height,format))return false;
    }
    if(!g_fitCardUploaded) {
        BITMAPINFO info{};info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth=width;info.bmiHeader.biHeight=-height;
        info.bmiHeader.biPlanes=1;info.bmiHeader.biBitCount=32;info.bmiHeader.biCompression=BI_RGB;
        HDC dc=CreateCompatibleDC(nullptr);
        void* pixels=nullptr;
        HBITMAP bitmap=dc?CreateDIBSection(dc,&info,DIB_RGB_COLORS,&pixels,nullptr,0):nullptr;
        if(!bitmap || !pixels){if(bitmap)DeleteObject(bitmap);if(dc)DeleteDC(dc);return false;}
        const auto old=SelectObject(dc,bitmap);
        auto* rgba=static_cast<uint32_t*>(pixels);
        std::fill(rgba,rgba+width*height,0xff202020u);
        RECT rect{0,0,width,height};
        auto font=CreateFontW(-27,0,0,0,FW_NORMAL,0,0,0,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,
            CLIP_DEFAULT_PRECIS,ANTIALIASED_QUALITY,DEFAULT_PITCH,L"Segoe UI");
        auto oldFont=SelectObject(dc,font?static_cast<HGDIOBJ>(font):GetStockObject(DEFAULT_GUI_FONT));
        SetBkMode(dc,TRANSPARENT);SetTextColor(dc,RGB(230,230,230));
        DrawTextW(dc,L"Controller calibration", -1,&rect,DT_CENTER|DT_VCENTER|DT_SINGLELINE);
        GdiFlush();
        for(int i=0;i<width*height;++i)rgba[i]|=0xff000000u;
        g_fitCardUploaded=WriteChainImage(g_fitLoading,[&](ID3D11Texture2D* dest) {
            g_ctx11->UpdateSubresource(dest,0,nullptr,pixels,width*4,0);
            return true;
        });
        SelectObject(dc,oldFont);SelectObject(dc,old);if(font)DeleteObject(font);DeleteObject(bitmap);DeleteDC(dc);
    }
    if(!g_fitCardUploaded)return false;
    quad.space=g_view;quad.eyeVisibility=XR_EYE_VISIBILITY_BOTH;
    quad.subImage.swapchain=g_fitLoading.sc;quad.subImage.imageRect.extent={width,height};
    quad.pose.orientation.w=1;quad.pose.position.z=-1.3f;quad.size={.68f,.68f*height/width};
    return true;
}
static bool BlitStatic(Chain& c, ID3D11Texture2D* src, int arcEye = -1, const XrRect2Di* arcRect = nullptr) {
    return WriteChainImage(c, [&](ID3D11Texture2D* dest) {
        g_ctx11->CopyResource(dest, src);
        if (arcEye >= 0 && arcRect) DrawEyeFeedback(dest, arcEye, *arcRect);
        return true;
    });
}
#include "controls_guide.inl"
static bool BlitToChain(Chain& c, Shared& s, int arcEye = -1, const XrRect2Di* arcRect = nullptr) {
    const int page=notebook::GuidePage();
    if(page<0 && g_guideTex) SafeRelease(g_guideTex);
    if(page>=0 && s.tex11 && ((&c==&g_screen) || (&c==&g_hud && g_hudMenu))) {
        if(auto tex=GuideTexture(s.tex11,page)) return BlitStatic(c,tex,arcEye,arcRect);
    }
    return BlitStatic(c, s.tex11, arcEye, arcRect);
}


// ---------------------------------------------------------------- throwing arc overlay (drawn into the eye images)
static XrVector3f g_arcPts[96]; static int g_arcN = 0; static bool g_arcLand = false, g_arcOk = true; static XrVector3f g_arcNrm{ 0, 1, 0 };
static bool g_arcFrame = false; static XrView g_arcViews[2];
static float g_mountCover=0;
static fc2vr::damage::Frame g_damageFrame{};
static XrQuaternionf g_damageHead{0,0,0,1};
void SetDamageFeedback(const fc2vr::damage::Frame& damage,const XrQuaternionf& head) {
    g_damageFrame=damage;g_damageHead=head;
}
void SetArc(const XrVector3f* pts, int n, bool land, const XrVector3f& normal, bool ok) {
    if (n > 96) n = 96;
    if (n < 2 || !pts) { g_arcN = 0; return; }
    memcpy(g_arcPts, pts, sizeof(XrVector3f) * n); g_arcN = n; g_arcLand = land; g_arcNrm = normal; g_arcOk = ok; g_arcFrame = true;
}
static ID3D11VertexShader* g_arcVS = nullptr; static ID3D11PixelShader* g_arcPS = nullptr; static ID3D11InputLayout* g_arcIL = nullptr;
static ID3D11Buffer* g_arcVB = nullptr; static ID3D11BlendState* g_arcBS = nullptr; static ID3D11BlendState* g_damageLayerBS = nullptr; static ID3D11RasterizerState* g_arcRS = nullptr;
static ID3D11DepthStencilState* g_arcDS = nullptr; static bool g_arcInitTried = false, g_arcReady = false;
struct ArcRtv { ID3D11Texture2D* tex; ID3D11RenderTargetView* rtv; };
static std::vector<ArcRtv> g_arcRtvs;
[[gnu::used]] static const char g_controllerAssetLicense[]=R"license(MIT License

Copyright (c) 2019 Amazon

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is furnished
to do so, subject to the following conditions:

The above copyright notice and this permission notice (including the next
paragraph) shall be included in all copies or substantial portions of the
Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS
FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS
OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY,
WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF
OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.)license";
static const int ArcMaxV = 24576;
struct ArcVtx { float x, y, z, w, r, g, b, a; };
static bool ArcInit() {
    if (g_arcInitTried) return g_arcReady;
    g_arcInitTried = true;
    // Keep one compiler reference across swapchain recreation.
    static const HMODULE dc = LoadLibraryW(L"d3dcompiler_47.dll");
    pD3DCompile comp = dc ? (pD3DCompile)GetProcAddress(dc, "D3DCompile") : nullptr;
    if (!comp) { LOG("XR: throwing arc needs d3dcompiler_47.dll - not available"); return false; }
    static const char* src =
        "struct V { float4 p : POSITION; float4 c : COLOR; }; struct P { float4 p : SV_Position; float4 c : COLOR; };\n"
        "P vs(V v) { P o; o.p = v.p; o.c = v.c; return o; }\n"
        "float4 ps(P i) : SV_Target { return i.c; }\n";
    ID3DBlob *bv = nullptr, *bp = nullptr, *err = nullptr;
    bool ok = SUCCEEDED(comp(src, strlen(src), "arc", nullptr, nullptr, "vs", "vs_4_0", 0, 0, &bv, &err)) &&
              SUCCEEDED(comp(src, strlen(src), "arc", nullptr, nullptr, "ps", "ps_4_0", 0, 0, &bp, &err));
    if (!ok) { LOG("XR: throwing arc shader failed: %s", err ? (const char*)err->GetBufferPointer() : "?"); if (err) err->Release(); if (bv) bv->Release(); if (bp) bp->Release(); return false; }
    D3D11_INPUT_ELEMENT_DESC il[2] = { { "POSITION", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
                                       { "COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 16, D3D11_INPUT_PER_VERTEX_DATA, 0 } };
    ok = SUCCEEDED(g_dev11->CreateVertexShader(bv->GetBufferPointer(), bv->GetBufferSize(), nullptr, &g_arcVS)) &&
         SUCCEEDED(g_dev11->CreatePixelShader(bp->GetBufferPointer(), bp->GetBufferSize(), nullptr, &g_arcPS)) &&
         SUCCEEDED(g_dev11->CreateInputLayout(il, 2, bv->GetBufferPointer(), bv->GetBufferSize(), &g_arcIL));
    bv->Release(); bp->Release();
    D3D11_BUFFER_DESC bd{}; bd.ByteWidth = sizeof(ArcVtx) * ArcMaxV; bd.Usage = D3D11_USAGE_DYNAMIC; bd.BindFlags = D3D11_BIND_VERTEX_BUFFER; bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    ok = ok && SUCCEEDED(g_dev11->CreateBuffer(&bd, nullptr, &g_arcVB));
    D3D11_BLEND_DESC bl{}; bl.RenderTarget[0].BlendEnable = TRUE; bl.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA; bl.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    bl.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD; bl.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO; bl.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
    bl.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD; bl.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    ok = ok && SUCCEEDED(g_dev11->CreateBlendState(&bl, &g_arcBS));
    // On a transparent scope layer the runtime needs accumulated premultiplied alpha.
    bl.RenderTarget[0].SrcBlendAlpha=D3D11_BLEND_ONE;
    bl.RenderTarget[0].DestBlendAlpha=D3D11_BLEND_INV_SRC_ALPHA;
    ok = ok && SUCCEEDED(g_dev11->CreateBlendState(&bl,&g_damageLayerBS));
    D3D11_RASTERIZER_DESC rd{}; rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; rd.DepthClipEnable = FALSE;
    ok = ok && SUCCEEDED(g_dev11->CreateRasterizerState(&rd, &g_arcRS));
    D3D11_DEPTH_STENCIL_DESC dd{}; dd.DepthEnable = FALSE; dd.StencilEnable = FALSE;
    ok = ok && SUCCEEDED(g_dev11->CreateDepthStencilState(&dd, &g_arcDS));
    g_arcReady = ok;
    LOG("XR: throwing arc overlay %s", ok ? "ready" : "failed");
    return ok;
}
static ID3D11RenderTargetView* ArcRtvFor(ID3D11Texture2D* t) {
    for (auto& r : g_arcRtvs) if (r.tex == t) return r.rtv;
    D3D11_RENDER_TARGET_VIEW_DESC rv{}; rv.Format = g_eyeChainFmt; rv.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
    ID3D11RenderTargetView* v = nullptr;
    if (FAILED(g_dev11->CreateRenderTargetView(t, &rv, &v))) v = nullptr;
    g_arcRtvs.push_back({ t, v });
    return v;
}
static XrVector3f QRotX(const XrQuaternionf& q, const XrVector3f& v) {   // rotate v by q
    float tx = 2 * (q.y * v.z - q.z * v.y), ty = 2 * (q.z * v.x - q.x * v.z), tz = 2 * (q.x * v.y - q.y * v.x);
    return { v.x + q.w * tx + (q.y * tz - q.z * ty), v.y + q.w * ty + (q.z * tx - q.x * tz), v.z + q.w * tz + (q.x * ty - q.y * tx) };
}
// Draw into the visible eye rectangle. The scope uses a transparent eye layer.
static void DrawEyeFeedback(ID3D11Texture2D* tex, int e, const XrRect2Di& rect,bool transparent) {
    const int arcPoints=!transparent && g_arcFrame?g_arcN:0;
    const bool outlines=!transparent && g_captureFit && (g_outlineModel[0]>=-1 || g_outlineModel[1]>=-1);
    const float cover=transparent?0:g_mountCover;
    if ((arcPoints<2 && !g_damageFrame.confirmation && !outlines && cover<=0) || !ArcInit()) return;
    ID3D11RenderTargetView* rtv = ArcRtvFor(tex);
    if (!rtv) return;
    const XrView& v = g_arcViews[e];
    XrQuaternionf qi{ -v.pose.orientation.x, -v.pose.orientation.y, -v.pose.orientation.z, v.pose.orientation.w };
    const float tl = tanf(v.fov.angleLeft), tr = tanf(v.fov.angleRight), tu = tanf(v.fov.angleUp), td = tanf(v.fov.angleDown);
    const float pxW = (float)rect.extent.width, pxH = (float)rect.extent.height;
    auto toView = [&](const XrVector3f& p) { XrVector3f d{ p.x - v.pose.position.x, p.y - v.pose.position.y, p.z - v.pose.position.z }; return QRotX(qi, d); };
    auto ndc = [&](const XrVector3f& q, float& x, float& y) { float iz = 1.0f / -q.z; x = (2 * q.x * iz - (tr + tl)) / (tr - tl); y = (2 * q.y * iz - (tu + td)) / (tu - td); };
    static ArcVtx vb[ArcMaxV]; int nv = 0;
    float cr = 1.0f, cg = 1.0f, cb = 1.0f;   // white (dimmer without a grenade / molotov)
    const float okA = g_arcOk ? 1.0f : 0.45f;
    auto quad = [&](float x0, float y0, float x1, float y1, float hw0, float hw1, float a0, float a1) {   // thick segment in NDC
        if (nv + 6 > ArcMaxV) return;
        float dx = (x1 - x0) * pxW, dy = (y1 - y0) * pxH, l = sqrtf(dx * dx + dy * dy); if (l < 1e-4f) return;
        float nx = -dy / l, ny = dx / l;   // pixel-space normal
        float ox0 = nx * hw0 * 2 / pxW, oy0 = ny * hw0 * 2 / pxH, ox1 = nx * hw1 * 2 / pxW, oy1 = ny * hw1 * 2 / pxH;
        ArcVtx a{ x0 - ox0, y0 - oy0, 0.5f, 1, cr, cg, cb, a0 }, b{ x0 + ox0, y0 + oy0, 0.5f, 1, cr, cg, cb, a0 },
               c{ x1 - ox1, y1 - oy1, 0.5f, 1, cr, cg, cb, a1 }, d{ x1 + ox1, y1 + oy1, 0.5f, 1, cr, cg, cb, a1 };
        vb[nv++] = a; vb[nv++] = b; vb[nv++] = c; vb[nv++] = b; vb[nv++] = d; vb[nv++] = c;
    };
    const float focal = pxW / (tr - tl);   // pixels per unit of tan
    const float thick = 0.012f;           // arc half-width in metres
    // dashed arc: every other segment, fading in from the hand
    for (int i = 0; i + 1 < arcPoints; ++i) {
        if ((i / 2) % 2) continue;
        XrVector3f a = toView(g_arcPts[i]), b = toView(g_arcPts[i + 1]);
        if (a.z > -0.05f || b.z > -0.05f) continue;
        float x0, y0, x1, y1; ndc(a, x0, y0); ndc(b, x1, y1);
        float hw0 = fmaxf(1.0f, thick * focal / -a.z), hw1 = fmaxf(1.0f, thick * focal / -b.z);
        float f0 = fminf(1.0f, (float)i / 4.0f) * 0.85f, f1 = fminf(1.0f, (float)(i + 1) / 4.0f) * 0.85f;
        quad(x0, y0, x1, y1, hw0, hw1, f0 * okA, f1 * okA);
    }
    // landing ring on the surface
    if (arcPoints>=2 && g_arcLand) {
        XrVector3f c = g_arcPts[g_arcN - 1], n = g_arcNrm;
        float nl = sqrtf(n.x * n.x + n.y * n.y + n.z * n.z); if (nl < 1e-4f) n = { 0, 1, 0 }; else n = { n.x / nl, n.y / nl, n.z / nl };
        XrVector3f t = fabsf(n.y) < 0.9f ? XrVector3f{ 0, 1, 0 } : XrVector3f{ 1, 0, 0 };
        XrVector3f u{ n.y * t.z - n.z * t.y, n.z * t.x - n.x * t.z, n.x * t.y - n.y * t.x };
        float ul = sqrtf(u.x * u.x + u.y * u.y + u.z * u.z); u = { u.x / ul, u.y / ul, u.z / ul };
        XrVector3f w{ n.y * u.z - n.z * u.y, n.z * u.x - n.x * u.z, n.x * u.y - n.y * u.x };
        const float R = 0.6f; const int K = 32;
        for (int k = 0; k < K; ++k) {
            float a0 = 6.2831853f * k / K, a1 = 6.2831853f * (k + 1) / K;
            XrVector3f p0{ c.x + (u.x * cosf(a0) + w.x * sinf(a0)) * R + n.x * 0.03f, c.y + (u.y * cosf(a0) + w.y * sinf(a0)) * R + n.y * 0.03f, c.z + (u.z * cosf(a0) + w.z * sinf(a0)) * R + n.z * 0.03f };
            XrVector3f p1{ c.x + (u.x * cosf(a1) + w.x * sinf(a1)) * R + n.x * 0.03f, c.y + (u.y * cosf(a1) + w.y * sinf(a1)) * R + n.y * 0.03f, c.z + (u.z * cosf(a1) + w.z * sinf(a1)) * R + n.z * 0.03f };
            XrVector3f a = toView(p0), b = toView(p1);
            if (a.z > -0.05f || b.z > -0.05f) continue;
            float x0, y0, x1, y1; ndc(a, x0, y0); ndc(b, x1, y1);
            quad(x0, y0, x1, y1, fmaxf(1.0f, 0.025f * focal / -a.z), fmaxf(1.0f, 0.025f * focal / -b.z), 0.9f * okA, 0.9f * okA);
        }
    }
    if(g_damageFrame.confirmation) {
        const auto axis=[&](XrVector3f local){return QRotX(qi,QRotX(g_damageHead,local));};
        const auto right=axis({1,0,0}),up=axis({0,1,0}),forward=axis({0,0,-1});
        const auto vertex=[&](const auto& a) {
            const float x=forward.x+a.x*right.x+a.y*up.x;
            const float y=forward.y+a.x*right.y+a.y*up.y;
            const float w=-(forward.z+a.x*right.z+a.y*up.z);
            return ArcVtx{(2*x-(tr+tl)*w)/(tr-tl),(2*y-(tu+td)*w)/(tu-td),0,w,1,.075f,.032f,a.alpha};
        };
        fc2vr::damage::Triangles(g_damageFrame,[&](const auto& a,const auto& b,const auto& c) {
            if(nv+3<=ArcMaxV) {vb[nv++]=vertex(a);vb[nv++]=vertex(b);vb[nv++]=vertex(c);}
        });
    }
    if (outlines) for (int side=0;side<2;++side) {
        const int model=g_outlineModel[side];
        const auto& hand=g_hs[side];
        if (model < -1 || !hand.gripEvidence.Tracked()) continue;
        auto pose=hand.grip;
        float scale=1.f;
        XrPosef mount{{0,0,0,1},{0,0,0}};
        if (model==4) {
            // WebXR outlines registered against Valve's retail left/right
            // button, trigger and touchpad meshes in OpenXR grip space.
            static const XrPosef indexMount[2]={
                {{-.01557955f,.01683408f,-.00708479f,.99971181f},{-.00098727f,-.00172873f,-.02874658f}},
                {{-.01545177f,-.01683303f,.00708706f,.99971379f},{.00112752f,-.00313611f,-.03231958f}}};
            mount=indexMount[side];
        } else if (model==0 && (SteamVrRuntime() || !strcmp(g_fitRuntime,"VirtualDesktopXR"))) {
            // Measured PC OpenXR Touch Plus grip mount, converted from LH centimetres.
            static const XrPosef touchMount[2]={
                {{-.156717715f,-.000538771f,-.015167977f,.987526810f},{-.003049409f,-.010952857f,-.026290432f}},
                {{-.158246104f,-.001219562f,.014932092f,.987286035f},{.002928231f,-.010796468f,-.026351068f}}};
            mount=touchMount[side];
            scale=1.075f;
        }
        const auto offset=QRotX(pose.orientation,mount.position);
        pose.position={pose.position.x+offset.x,pose.position.y+offset.y,pose.position.z+offset.z};
        pose.orientation=fc2vr::controllers::Compose(pose.orientation,mount.orientation);
        const auto center=toView(pose.position);
        const auto rotation=fc2vr::controllers::Compose(qi,pose.orientation);
        const auto eye=QRotX(fc2vr::controllers::Conjugate(rotation),{-center.x,-center.y,-center.z});
        cr=side?1.f:.15f; cg=side?.72f:.93f; cb=side?.23f:1.f;
        auto line=[&](XrVector3f a,XrVector3f b,float alpha) {
            auto transform=[&](XrVector3f point) {
                point=QRotX(rotation,point);
                return XrVector3f{center.x+point.x,center.y+point.y,center.z+point.z};
            };
            a=transform(a); b=transform(b);
            if (a.z>-.035f || b.z>-.035f) return;
            float x0,y0,x1,y1;ndc(a,x0,y0);ndc(b,x1,y1);
            const float width=std::clamp(pxH*.00065f,.7f,1.8f);
            quad(x0,y0,x1,y1,width,width,alpha,alpha);
        };
        if (model<0) {
            line({-.025f,0,0},{.025f,0,0},.85f);
            line({0,-.025f,0},{0,.025f,0},.85f);
            line({0,0,.01f},{0,0,-.07f},.9f);
            continue;
        }
        const auto& mesh=fc2vr::reference::models[model].hand[side];
        const int start=nv;
        auto point=[&](unsigned index) {
            const auto& p=mesh.points[index];
            const float unit=scale*.0001f;
            return XrVector3f{p.x*unit,p.y*unit,p.z*unit};
        };
        for (unsigned i=0;i<mesh.count && nv-start<11520;++i) {
            const auto& edge=mesh.edges[i];const auto a=point(edge.a),b=point(edge.b);
            const XrVector3f toEye{eye.x-(a.x+b.x)*.5f,eye.y-(a.y+b.y)*.5f,eye.z-(a.z+b.z)*.5f};
            const float front=edge.nx*toEye.x+edge.ny*toEye.y+edge.nz*toEye.z;
            const float other=edge.mx*toEye.x+edge.my*toEye.y+edge.mz*toEye.z;
            if ((front>=0)!=(other>=0)) line(a,b,.81f);
            else if (front>0 && edge.nx*edge.mx+edge.ny*edge.my+edge.nz*edge.mz<10500) line(a,b,.32f);
        }
    }
    if(cover>0) {
        const ArcVtx a{-1,-1,.5f,1,0,0,0,cover},b{1,-1,.5f,1,0,0,0,cover},
            c{-1,1,.5f,1,0,0,0,cover},d{1,1,.5f,1,0,0,0,cover};
        vb[0]=a;vb[1]=b;vb[2]=c;vb[3]=b;vb[4]=d;vb[5]=c;nv=6;
    }
    if (!nv) return;
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(g_ctx11->Map(g_arcVB, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return;
    memcpy(m.pData, vb, sizeof(ArcVtx) * nv); g_ctx11->Unmap(g_arcVB, 0);
    D3D11_VIEWPORT vp{ (float)rect.offset.x, (float)rect.offset.y, pxW, pxH, 0, 1 };
    UINT stride = sizeof(ArcVtx), off = 0; float bf[4] = { 0, 0, 0, 0 };
    g_ctx11->OMSetRenderTargets(1, &rtv, nullptr);
    g_ctx11->OMSetBlendState(transparent?g_damageLayerBS:g_arcBS, bf, 0xFFFFFFFF); g_ctx11->OMSetDepthStencilState(g_arcDS, 0);
    g_ctx11->RSSetState(g_arcRS); g_ctx11->RSSetViewports(1, &vp);
    g_ctx11->IASetInputLayout(g_arcIL); g_ctx11->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx11->IASetVertexBuffers(0, 1, &g_arcVB, &stride, &off);
    g_ctx11->VSSetShader(g_arcVS, nullptr, 0); g_ctx11->PSSetShader(g_arcPS, nullptr, 0);
    g_ctx11->GSSetShader(nullptr, nullptr, 0);
    g_ctx11->Draw(nv, 0);
    ID3D11RenderTargetView* none = nullptr; g_ctx11->OMSetRenderTargets(1, &none, nullptr);
}
void SetEyeFilter(EyeFilter f) { g_eyeFilter = f; }
// the eye image, or what the filter (DLSS) made of it
static ID3D11Query* g_copyQ = nullptr; static bool g_copyPending = false;
void SetCopyBack(bool on) { g_copyBack = on; }
void SetPlainSharing(bool on) { g_plainSharing = on; }
void SetFrameAheadLimit(bool on) { g_frameAheadLimit = on; }
bool FrameAheadStats(double& avgMs, double& maxMs, int& frames, int& waits) {
    if (!g_aheadN) return false;
    avgMs = g_aheadMs / g_aheadN; maxMs = g_aheadMax; frames = g_aheadN; waits = g_aheadWaits;
    g_aheadMs = g_aheadMax = 0; g_aheadN = g_aheadWaits = 0; return true;
}
ID3D10Texture2D* EyeTexture10(int e) { return (e == 0 || e == 1) ? g_shared[e].tex10 : nullptr; }
// the D3D10 device may read the eye textures again once the D3D11 copy-backs of the last frame are done
void WaitEyeCopies() {
    if (!g_copyPending || !g_copyQ) return;
    DWORD t0 = GetTickCount();
    while (g_ctx11->GetData(g_copyQ, nullptr, 0, 0) == S_FALSE) { if (GetTickCount() - t0 > 20) break; YieldProcessor(); }
    g_copyPending = false;
}
static XrRect2Di g_arcRect[2];
void SetEyeOutputSize(UINT w, UINT h) { g_outW = w; g_outH = h; }
// rect: the eye's shown rect in swapchain (output) pixels; out: the rect actually used for this frame's image
static bool BlitEye(int e, const XrRect2Di& rect, XrRect2Di& out, const XrRect2Di* visible) {
    out = rect;
    unsigned dstX=0, dstY=0;
    if (g_eyeFilter) if (ID3D11Texture2D* t = g_eyeFilter(g_dev11, g_ctx11, e, g_shared[e].tex11,
                                                           e == 0 ? g_shared[1].tex11 : nullptr, visible, dstX, dstY)) {
        // AFW: the eye's shared texture holds what it showed (the DLSS result), the source for rebuilding it next frame
        if (g_copyBack && !g_outW) {
            g_ctx11->CopyResource(g_shared[e].tex11, t);
            if (!g_copyQ) { D3D11_QUERY_DESC qd{ D3D11_QUERY_EVENT, 0 }; g_dev11->CreateQuery(&qd, &g_copyQ); }
            if (g_copyQ) { g_ctx11->End(g_copyQ); g_copyPending = true; }
        }
        g_arcRect[e] = out;
        // Keep the original submitted rect and overlay coordinates even if
        // the upscaler returned only a padded window of the complete eye.
        if (visible) return WriteChainImage(g_eye[e],[&](ID3D11Texture2D* dest) {
            g_ctx11->CopySubresourceRegion(dest,0,dstX,dstY,0,t,0,nullptr);
            DrawEyeFeedback(dest,e,g_arcRect[e]);
            return true;
        });
        return BlitStatic(g_eye[e], t, e, &g_arcRect[e]);
    }
    if (g_outW && (g_outW != g_eyeW || g_outH != g_eyeH)) {
        // upscaling without a DLSS result (DLSS off, starting or failed): the smaller eye image goes in the swapchain's
        // corner and the compositor scales it up through the sub-image rect
        const double sx = (double)g_eyeW / g_outW, sy = (double)g_eyeH / g_outH;
        int32_t x0 = (int32_t)(rect.offset.x * sx + 0.5), y0 = (int32_t)(rect.offset.y * sy + 0.5);
        int32_t x1 = (int32_t)((rect.offset.x + rect.extent.width) * sx + 0.5), y1 = (int32_t)((rect.offset.y + rect.extent.height) * sy + 0.5);
        if (x1 > (int32_t)g_eyeW) x1 = (int32_t)g_eyeW; if (y1 > (int32_t)g_eyeH) y1 = (int32_t)g_eyeH;
        out = { { x0, y0 }, { x1 - x0, y1 - y0 } };
        g_arcRect[e] = out;
        return WriteChainImage(g_eye[e], [&](ID3D11Texture2D* dest) {
            g_ctx11->CopySubresourceRegion(dest, 0, 0, 0, 0, g_shared[e].tex11, 0, nullptr);
            DrawEyeFeedback(dest, e, g_arcRect[e]);
            return true;
        });
    }
    g_arcRect[e] = out;
    const auto& area=g_eyeTransfer[e];
    if(area) {
        return WriteChainImage(g_eye[e],[&](ID3D11Texture2D* dest) {
            const D3D11_BOX box{area.left,area.top,0,area.right,area.bottom,1};
            g_ctx11->CopySubresourceRegion(dest,0,box.left,box.top,0,g_shared[e].tex11,0,&box);
            DrawEyeFeedback(dest,e,g_arcRect[e]);
            return true;
        });
    }
    return BlitToChain(g_eye[e], g_shared[e], e, &g_arcRect[e]);
}
void SetEyeRect(int e, int x, int y, int w, int h) { if (e < 0 || e > 1 || w <= 0 || h <= 0) return; g_eyeRect[e] = { { x, y }, { w, h } }; g_eyeRectSet[e] = true; }

// v232: the lowered top strip of the HUD was cut at a fixed row, and a tutorial message crossing that row was split
// in two (its top half lowered, the rest left in place). The HUD's alpha is read back small (a mip level ~256 rows,
// two frames late) and the strip is cut at the empty row nearest to HudTopBand; no empty row nearby = no strip.
static ID3D10Texture2D* g_bandMip = nullptr; static ID3D10ShaderResourceView* g_bandSrv = nullptr; static ID3D10Texture2D* g_bandSt[3] = {};
static int g_bandLevel = 0, g_bandIdx = 0, g_bandFrames = 0; static int32_t g_bandCut = -1; static bool g_bandBad = false;
static void HudBandScan() {
    if (g_bandBad || !g_shared[3].tex10 || !g_dev10) return;
    if (!g_bandMip) {
        g_bandBad = true;
        D3D10_TEXTURE2D_DESC d{}; d.Width = g_eyeW; d.Height = g_eyeH; d.MipLevels = 0; d.ArraySize = 1; d.Format = g_eyeFormat; d.SampleDesc.Count = 1;
        d.Usage = D3D10_USAGE_DEFAULT; d.BindFlags = D3D10_BIND_RENDER_TARGET | D3D10_BIND_SHADER_RESOURCE; d.MiscFlags = D3D10_RESOURCE_MISC_GENERATE_MIPS;
        if (FAILED(g_dev10->CreateTexture2D(&d, nullptr, &g_bandMip)) || FAILED(g_dev10->CreateShaderResourceView(g_bandMip, nullptr, &g_bandSrv))) { LOG("HUD strip: mip texture failed"); return; }
        g_bandLevel = 0; while ((g_eyeH >> (g_bandLevel + 1)) >= 256) ++g_bandLevel;
        D3D10_TEXTURE2D_DESC s{}; s.Width = g_eyeW >> g_bandLevel; s.Height = g_eyeH >> g_bandLevel; if (!s.Width) s.Width = 1; s.MipLevels = 1; s.ArraySize = 1; s.Format = g_eyeFormat; s.SampleDesc.Count = 1;
        s.Usage = D3D10_USAGE_STAGING; s.CPUAccessFlags = D3D10_CPU_ACCESS_READ;
        for (auto& t : g_bandSt) if (FAILED(g_dev10->CreateTexture2D(&s, nullptr, &t))) { LOG("HUD strip: staging failed"); return; }
        g_bandBad = false; LOG("HUD strip: cut row from the HUD alpha (mip %d, %ux%u)", g_bandLevel, s.Width, s.Height);
    }
    g_dev10->CopySubresourceRegion(g_bandMip, 0, 0, 0, 0, g_shared[3].tex10, 0, nullptr);
    g_dev10->GenerateMips(g_bandSrv);
    int i = g_bandIdx; g_bandIdx = (g_bandIdx + 1) % 3;
    g_dev10->CopySubresourceRegion(g_bandSt[i], 0, 0, 0, 0, g_bandMip, g_bandLevel, nullptr);
    if (++g_bandFrames < 3) return;
    ID3D10Texture2D* rd = g_bandSt[g_bandIdx];   // written two frames ago
    D3D10_MAPPED_TEXTURE2D m;
    if (FAILED(rd->Map(0, D3D10_MAP_READ, D3D10_MAP_FLAG_DO_NOT_WAIT, &m))) return;
    D3D10_TEXTURE2D_DESC sd; rd->GetDesc(&sd);
    auto empty = [&](int y) { const uint8_t* row = (const uint8_t*)m.pData + (size_t)y * m.RowPitch; for (UINT k = 0; k < sd.Width; ++k) if (row[k * 4 + 3] > 2) return false; return true; };
    int want = (int)(sd.Height * g_hudBand), range = (int)(sd.Height * 0.08f) + 1, found = -1;
    for (int d = 0; d <= range && found < 0; ++d) {
        if (want + d < (int)sd.Height && empty(want + d)) found = want + d;
        else if (d && want - d > 0 && empty(want - d)) found = want - d;
    }
    rd->Unmap(0);
    int32_t cut = found < 0 ? -1 : (int32_t)(((found << g_bandLevel)) + (1 << g_bandLevel) / 2);
    if ((cut < 0) != (g_bandCut < 0)) LOG("HUD strip: %s", cut < 0 ? "something crosses the strip line - strip off" : "strip on");
    g_bandCut = cut;
}

static fc2vr::tracking::PanelAnchor g_panelAnchor,g_loadingPanelAnchor;
static void LoadingPanelState(bool active,const char* source,bool image,const XrPosef& pose) {
    if(!active) g_loadingPanelAnchor.Reset();
    static bool previous=false;static const char* previousSource=nullptr;static unsigned logs=0;
    if((active!=previous || (active && source!=previousSource)) && logs<32) {
        ++logs;LOG("loading-panel-138: %s source=%s image=%d LOCAL=(%.3f %.3f %.3f) rotation=(%.3f %.3f %.3f %.3f)",
            active?"enter":"exit",source,image,pose.position.x,pose.position.y,pose.position.z,
            pose.orientation.x,pose.orientation.y,pose.orientation.z,pose.orientation.w);
    }
    previous=active;previousSource=source;
}
static void ReleaseFeedbackGraphics() {
    for(auto& r:g_arcRtvs)SafeRelease(r.rtv);
    g_arcRtvs.clear();
    SafeRelease(g_arcVS);SafeRelease(g_arcPS);SafeRelease(g_arcIL);SafeRelease(g_arcVB);
    SafeRelease(g_arcRS);SafeRelease(g_arcBS);SafeRelease(g_arcDS);SafeRelease(g_damageLayerBS);
    g_arcInitTried=g_arcReady=false;
}

#include "xr_menu_pointer.inl"

void EndFrame(const FrameViews& fv, bool submittedEyes, bool loadingPanel,float mountCover) {
    bool rectSet[2] = { g_eyeRectSet[0], g_eyeRectSet[1] }; g_eyeRectSet[0] = g_eyeRectSet[1] = false;
    if (!g_frameBegun) return;
    XrCompositionLayerProjectionView pv[2]{};
    XrCompositionLayerProjection layer{ XR_TYPE_COMPOSITION_LAYER_PROJECTION };
    XrCompositionLayerQuad hq{ XR_TYPE_COMPOSITION_LAYER_QUAD };
    XrCompositionLayerQuad promptQuad{ XR_TYPE_COMPOSITION_LAYER_QUAD };
    XrCompositionLayerQuad rq{ XR_TYPE_COMPOSITION_LAYER_QUAD };
    XrCompositionLayerQuad dq{ XR_TYPE_COMPOSITION_LAYER_QUAD }, mq{ XR_TYPE_COMPOSITION_LAYER_QUAD }, bq{ XR_TYPE_COMPOSITION_LAYER_QUAD }, cq{ XR_TYPE_COMPOSITION_LAYER_QUAD }, hq2{ XR_TYPE_COMPOSITION_LAYER_QUAD };
    XrCompositionLayerQuad pointer[2]{};
    const XrCompositionLayerBaseHeader* layers[13] = { (XrCompositionLayerBaseHeader*)&layer, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr };
    uint32_t layerCount = 0;
    if(loadingPanel && fv.shouldRender) {
        // The native engine can render sky/scene viewports behind its loading
        // UI. Submit only the opaque LOCAL-space panel until loading/artwork
        // ends; never expose that unfinished projection or gameplay overlays.
        if(g_hudOn && Sync10() && BlitToChain(g_hud,g_shared[3])) {
            fc2vr::presentation::ConfigureLoadingQuad(hq,g_local,g_hud.sc,g_hud.w,g_hud.h,g_hudPose,g_hudWidth,g_hudAspect);
            // No source-alpha flag: transparent UI pixels become black inside
            // this panel, with the opaque environment black outside it too.
            layers[0]=(XrCompositionLayerBaseHeader*)&hq;layerCount=1;
        }
    } else if (submittedEyes && fv.valid && fv.shouldRender) {
        if (g_hudOn && g_hudBandOn && g_hudDrop > 0) HudBandScan();
        XrRect2Di used[2];
        for (int e = 0; e < 2; ++e) g_arcViews[e] = fv.views[e];
        g_mountCover=mountCover;
        const auto* visible = g_outW && !g_copyBack && rectSet[0] && rectSet[1] ? g_eyeRect : nullptr;
        const bool ok = Sync10() && fc2vr::presentation::WriteStereoImages([&](int eye) {
            return BlitEye(eye, rectSet[eye] ? g_eyeRect[eye] : XrRect2Di{{0,0},{g_eye[eye].w,g_eye[eye].h}}, used[eye], visible);
        });
        g_mountCover=0;
        if (ok) {
            for (int e = 0; e < 2; ++e) {
                pv[e].type = XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW;
                pv[e].pose = fv.views[e].pose; pv[e].fov = fv.views[e].fov;
                pv[e].subImage.swapchain = g_eye[e].sc;
                pv[e].subImage.imageRect = used[e];
            }
            layer.space = g_local; layer.viewCount = 2; layer.views = pv;
            layerCount = 1;
            if (g_hudOn && BlitToChain(g_hud, g_shared[3])) {
                hq.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
                hq.space = g_hudView ? g_view : g_local; hq.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
                hq.subImage.swapchain = g_hud.sc; hq.subImage.imageRect.extent = { g_hud.w, g_hud.h };
                hq.pose = g_hudPose;
                hq.size = { g_hudWidth, fc2vr::tracking::PanelHeight(g_hudWidth,g_hudAspect,(float)g_hud.w/g_hud.h) };
                layers[layerCount++] = (XrCompositionLayerBaseHeader*)&hq;
                // VIEW follows head pitch. The upright status panel stays put when
                // looking down into a hatch or up at a vehicle.
                if (!g_hudMenu && g_promptDistance>0 && g_view && g_prompt.sc) {
                    using namespace fc2vr::prompt;
                    bool ready=false;
                    if (g_promptNative) {
                        g_promptReleased=false;
                        ready=BlitToChain(g_prompt,g_shared[5]);
                    } else if (!g_promptReleased) g_promptReleased=WriteChainImage(g_prompt,[](ID3D11Texture2D* dest) {
                        const D3D11_BOX rect{0,0,0,PromptSide,PromptSide,1};
                        g_ctx11->UpdateSubresource(dest,0,&rect,g_promptPixels,PromptSide*4,0);
                        return true;
                    });
                    if (ready || g_promptReleased) {
                        promptQuad=hq;
                        promptQuad.space=g_view;
                        promptQuad.pose={{0,0,0,1},{0,0,-g_promptDistance}};
                        promptQuad.subImage.swapchain=g_prompt.sc;
                        if (g_promptNative) {
                            promptQuad.subImage.imageRect.extent={Width,Height};
                            promptQuad.size={hq.size.width*Width/PanelWidth,hq.size.height*Height/PanelHeight};
                        } else {
                            promptQuad.subImage.imageRect.extent={PromptSide,PromptSide};
                            const float side=hq.size.width*.05f;
                            promptQuad.size={side,side};
                        }
                        layers[layerCount++]=(XrCompositionLayerBaseHeader*)&promptQuad;
                    }
                }
                int32_t b = g_bandBad ? (int32_t)(g_hud.h * g_hudBand) : g_bandCut;
                if (g_hudBandOn && b > 0 && b < g_hud.h && g_hudDrop > 0) {
                    const float H = hq.size.height, px = H / (float)g_hud.h;
                    auto shifted = [&](float dy) {   // the HUD pose moved by dy along its own up axis
                        XrPosef p = g_hudPose; const XrQuaternionf& q = p.orientation;
                        float ux = 2 * (q.x * q.y - q.w * q.z), uy = 1 - 2 * (q.x * q.x + q.z * q.z), uz = 2 * (q.y * q.z + q.w * q.x);
                        p.position.x += ux * dy; p.position.y += uy * dy; p.position.z += uz * dy; return p; };
                    bq = hq;   // the top strip, lowered
                    bq.subImage.imageRect.offset = { 0, 0 }; bq.subImage.imageRect.extent = { g_hud.w, b };
                    bq.size = { hq.size.width, b * px };
                    bq.pose = shifted((g_hud.h - b) * 0.5f * px - g_hudDrop * H);
                    hq.subImage.imageRect.offset = { 0, b }; hq.subImage.imageRect.extent = { g_hud.w, g_hud.h - b };   // the rest, where it was
                    hq.size = { hq.size.width, (g_hud.h - b) * px };
                    hq.pose = shifted(-b * 0.5f * px);
                    layers[layerCount++] = (XrCompositionLayerBaseHeader*)&bq;
                }
            }
            if (g_retOn && BlitToChain(g_ret, g_shared[4])) {
                XrCompositionLayerQuad& q = rq;
                q = XrCompositionLayerQuad{ XR_TYPE_COMPOSITION_LAYER_QUAD };
                q.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
                q.space = g_local; q.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
                int32_t cw = (int32_t)(g_ret.w * g_retFrac), ch = (int32_t)(g_ret.h * g_retFrac);
                q.subImage.swapchain = g_ret.sc;
                q.subImage.imageRect.offset = { (g_ret.w - cw) / 2, (g_ret.h - ch) / 2 };
                q.subImage.imageRect.extent = { cw, ch };
                q.pose = g_retPose;
                q.size = { g_retWidth, g_retWidth * (float)ch / (float)cw };
                layers[layerCount++] = (XrCompositionLayerBaseHeader*)&q;
            }
            if (g_dotOn && g_dot.sc && g_dotTex && BlitStatic(g_dot, g_dotTex)) {
                dq.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
                dq.space = g_local; dq.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
                dq.subImage.swapchain = g_dot.sc; dq.subImage.imageRect.extent = { g_dot.w, g_dot.h };
                dq.pose = g_dotPose; dq.size = { g_dotSize, g_dotSize };
                layers[layerCount++] = (XrCompositionLayerBaseHeader*)&dq;
            }
            if (g_hpOn && g_hp.sc && g_hpTex) {   // v234: health + syrettes under the GPS
                if (g_hpDirty) { g_ctx11->UpdateSubresource(g_hpTex, 0, nullptr, g_hpPx, HealthW * 4, 0); g_hpDirty = false; }
                if (BlitStatic(g_hp, g_hpTex)) {
                    hq2.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
                    hq2.space = g_local; hq2.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
                    hq2.subImage.swapchain = g_hp.sc; hq2.subImage.imageRect.extent = { g_hp.w, g_hp.h };
                    hq2.pose = g_hpPose; hq2.size = { g_hpWidth, g_hpWidth * (float)HealthH / (float)HealthW };
                    layers[layerCount++] = (XrCompositionLayerBaseHeader*)&hq2;
                }
            }
            if (g_clkOn && g_clk.sc && g_clkTex) {   // v234: clock under the map
                if (g_clkDirty) { g_ctx11->UpdateSubresource(g_clkTex, 0, nullptr, g_clkPx, ClockW * 4, 0); g_clkDirty = false; }
                if (BlitStatic(g_clk, g_clkTex)) {
                    cq.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
                    cq.space = g_local; cq.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
                    cq.subImage.swapchain = g_clk.sc; cq.subImage.imageRect.extent = { g_clk.w, g_clk.h };
                    cq.pose = g_clkPose; cq.size = { g_clkWidth, g_clkWidth * (float)ClockH / (float)ClockW };
                    layers[layerCount++] = (XrCompositionLayerBaseHeader*)&cq;
                }
            }
            if (notebook::GuidePage()<0 && g_menuOn && g_menu.sc && g_menuTex && (!g_menuFooterRows || hq.subImage.swapchain)) {
                if (g_menuDirty) {
                    g_ctx11->UpdateSubresource(g_menuTex,0,nullptr,g_menuPx,MenuW*4,0);
                    g_menuDirty=false;g_menuReleased=false;
                }
                // OpenXR keeps presenting the last released image. A still
                // pickup card only needs a new layer pose on subsequent frames.
                if(!g_menuReleased) g_menuReleased=BlitStatic(g_menu,g_menuTex);
                if (g_menuReleased) {
                    mq.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
                    mq.space = g_local; mq.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
                    mq.subImage.swapchain = g_menu.sc; mq.subImage.imageRect.extent = { g_menu.w, g_menu.h };
                    mq.pose = g_menuPose; mq.size = { g_menuWidth, g_menuWidth * (float)MenuH / (float)MenuW };
                    if (g_menuFooterRows && g_menuFooterOverPanel) {
                        mq.space=hq.space;
                        mq.pose=hq.pose;
                        mq.size=hq.size;
                    } else if (g_menuFooterRows) {
                        fc2vr::presentation::PlaceMenuFooter(mq,hq,MenuW,g_menuFooterRows);
                    }
                    layers[layerCount++] = (XrCompositionLayerBaseHeader*)&mq;
                }
            }
        }
    }
    if(!loadingPanel && mountCover>0 && layerCount>1) layerCount=1;
    if(notebook::GuidePage()<0 && g_hudMenu && !g_hudBandOn && hq.subImage.swapchain && mountCover<=0 && layerCount)
        AddMenuPointer(fv,hq,pointer,layers,layerCount);
    g_promptDistance=0;
    g_hudOn = false; g_retOn = false; g_dotOn = false; g_menuOn = false; g_menuFooterRows=0; g_clkOn = false; g_hpOn = false; g_arcFrame = false;
    g_outlineModel[0]=g_outlineModel[1]=-2;
    FlushFrame();
    XrFrameEndInfo ei{ XR_TYPE_FRAME_END_INFO };
    ei.displayTime = fv.displayTime; ei.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    ei.layerCount = layerCount; ei.layers = layers;
    // The notebook shares the HUD swapchain and coexists with a projection.
    // Identify this frame's actual menu quad for optional capture tools. No
    // layer/pose/image is changed; normal HUD, scope and wrist panels are not menus.
    bool menuAnnotated = false;
    if(g_hudMenu && !g_hudBandOn && hq.subImage.swapchain && p_xrSessionInsertDebugUtilsLabelEXT) {
        for(uint32_t k=0;k<layerCount;++k) if(layers[k]==(XrCompositionLayerBaseHeader*)&hq) {
            char name[80];snprintf(name,sizeof name,"VRCapture.Menu.v1:%lld:%u",(long long)ei.displayTime,k);
            XrDebugUtilsLabelEXT label{XR_TYPE_DEBUG_UTILS_LABEL_EXT};label.labelName=name;
            if(XR_FAILED(p_xrSessionInsertDebugUtilsLabelEXT(g_sess,&label))) {
                LOG("capture-menu-109: optional label failed; disabling annotations for this instance");
                p_xrSessionInsertDebugUtilsLabelEXT=nullptr;
            } else menuAnnotated = true;
            break;
        }
    }
    static int lastCaptureState = -1;
    static unsigned captureStateLogs = 0;
    const int captureState = (g_hudMenu ? 1 : 0) | (g_hudBandOn ? 2 : 0) |
        (hq.subImage.swapchain ? 4 : 0) | (menuAnnotated ? 8 : 0);
    if(captureState != lastCaptureState && captureStateLogs < 128) {
        LOG("capture-menu-109: menu=%d band=%d hudQuad=%d annotated=%d layers=%u",
            g_hudMenu,g_hudBandOn,hq.subImage.swapchain!=XR_NULL_HANDLE,menuAnnotated,layerCount);
        lastCaptureState = captureState;
        ++captureStateLogs;
    }
    LoadingPanelState(loadingPanel,"isolated-ui",hq.subImage.swapchain!=XR_NULL_HANDLE,hq.pose);
    g_hudMenu=false;
    HandoverDone(); Check(p_xrEndFrame(g_sess, &ei), "xrEndFrame");
    g_frameBegun = false;
}

// Ends the frame begun by BeginFrame with only a flat quad showing src (scope / binocular view); everything else black.
void EndFrameScreen(const FrameViews& fv, ID3D10Texture2D* src, const XrPosef& pose, float width, bool loadingPanel, bool menu) {
    if (!g_frameBegun) return;
    XrCompositionLayerQuad quad{ XR_TYPE_COMPOSITION_LAYER_QUAD };
    XrCompositionLayerQuad pointer[2]{};
    const XrCompositionLayerBaseHeader* layers[3] = { (XrCompositionLayerBaseHeader*)&quad };
    uint32_t layerCount = 0;
    if (src && fv.shouldRender) {
        CopyInto(g_shared[2], src, g_bbMsaa, g_bbFormat);
        if (Sync10() && BlitToChain(g_screen, g_shared[2])) {
            quad.space = g_local; quad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
            quad.subImage.swapchain = g_screen.sc; quad.subImage.imageRect.extent = { g_screen.w, g_screen.h };
            quad.pose = pose;
            quad.size = { width, width * (float)g_screen.h / (float)g_screen.w };
            layerCount = 1;
        }
    }
    g_hudOn = false; g_retOn = false;
    if(notebook::GuidePage()<0 && menu && layerCount)AddMenuPointer(fv,quad,pointer,layers,layerCount);
    FlushFrame();
    XrFrameEndInfo ei{ XR_TYPE_FRAME_END_INFO };
    ei.displayTime = fv.displayTime; ei.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    ei.layerCount = layerCount; ei.layers = layers;
    LoadingPanelState(loadingPanel,"flat-viewport",layerCount!=0,quad.pose);
    HandoverDone(); Check(p_xrEndFrame(g_sess, &ei), "xrEndFrame(scope)");
    g_frameBegun = false;
}

// Scope view: square crop of the flat frame + round window/crosshair + a crop of the HUD layer (ammo) beside it.
static bool DrawScopeDamage(const FrameViews& fv,XrCompositionLayerProjectionView (&views)[2]) {
    if(!g_damageFrame.confirmation || !ArcInit()) return false;
    return fc2vr::presentation::WriteStereoImages([&](int eye) {
        auto& chain=g_eye[eye];
        return WriteChainImage(chain,[&](ID3D11Texture2D* texture) {
            auto* rtv=ArcRtvFor(texture);
            if(!rtv) return false;
            const float clear[4]={};
            g_ctx11->ClearRenderTargetView(rtv,clear);
            g_arcViews[eye]=fv.views[eye];
            auto& v=views[eye];
            v.type=XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW;
            v.pose=fv.views[eye].pose;
            v.fov=fv.views[eye].fov;
            v.subImage.swapchain=chain.sc;
            v.subImage.imageRect.extent={chain.w,chain.h};
            DrawEyeFeedback(texture,eye,v.subImage.imageRect,true);
            return true;
        });
    });
}

void EndFrameScope(const FrameViews& fv, ID3D10Texture2D* src, const XrPosef& pose, float width, const float reticleRect[4], const float ammoRect[4], const XrPosef& ammoPose, float ammoWidth, bool srcResolved, bool ownAmmo, bool plain) {
    if (plain) { ammoWidth = 0; ownAmmo = false; }   // v214 monocular: no crosshair, no ammo counter
    if (!g_frameBegun) return;
    XrCompositionLayerQuad q[4]; for (auto& x : q) x = XrCompositionLayerQuad{ XR_TYPE_COMPOSITION_LAYER_QUAD };
    const XrCompositionLayerBaseHeader* layers[5]; uint32_t n = 0;
    XrCompositionLayerProjection damage{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
    XrCompositionLayerProjectionView damageViews[2]{};
    auto hudQuad = [&](const float* r, const XrPosef& p, float w) {
        int32_t x0 = (int32_t)r[0], y0 = (int32_t)r[1], rw = (int32_t)r[2], rh = (int32_t)r[3];
        if (rw <= 0 || rh <= 0 || x0 < 0 || y0 < 0 || x0 + rw > g_hud.w || y0 + rh > g_hud.h) return;
        XrCompositionLayerQuad& u = q[n];
        u.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
        u.space = g_local; u.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
        u.subImage.swapchain = g_hud.sc; u.subImage.imageRect.offset = { x0, y0 }; u.subImage.imageRect.extent = { rw, rh };
        u.pose = p; u.size = { w, w * (float)rh / (float)rw };
        layers[n] = (XrCompositionLayerBaseHeader*)&q[n]; ++n;
    };
    if (src && fv.shouldRender) {
        CopyInto(g_shared[2], src, g_bbMsaa && !srcResolved, g_bbFormat);
        if (Sync10() && BlitToChain(g_screen, g_shared[2])) {
            int32_t side = g_screen.w < g_screen.h ? g_screen.w : g_screen.h;
            if (plain) side = (int32_t)(side / g_monoScale) & ~1;   // v216: the monocular's lens fills the window
            XrCompositionLayerQuad& a = q[n];
            a.space = g_local; a.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
            a.subImage.swapchain = g_screen.sc;
            a.subImage.imageRect.offset = { (g_screen.w - side) / 2, (g_screen.h - side) / 2 };
            a.subImage.imageRect.extent = { side, side };
            a.pose = pose; a.size = { width, width };
            layers[n] = (XrCompositionLayerBaseHeader*)&q[n]; ++n;
            bool hud = g_hud.sc && g_shared[3].tex11 && BlitToChain(g_hud, g_shared[3]);
            if (hud && reticleRect) hudQuad(reticleRect, pose, width);   // the game's own scope reticle
            ID3D11Texture2D* vt = plain ? (g_vigMonoTex[g_monoTarget ? 1 : 0] ? g_vigMonoTex[g_monoTarget ? 1 : 0] : g_vigPlainTex) : g_vigTex; if (!vt) vt = g_vigTex;
            if (g_vig.sc && vt && BlitStatic(g_vig, vt)) {
                XrCompositionLayerQuad& v = q[n];
                v.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
                v.space = g_local; v.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
                v.subImage.swapchain = g_vig.sc; v.subImage.imageRect.extent = { g_vig.w, g_vig.h };
                v.pose = pose; v.size = { width * 1.002f, width * 1.002f };
                layers[n] = (XrCompositionLayerBaseHeader*)&q[n]; ++n;
            }
            if (ownAmmo && ammoWidth > 0 && g_ammoHave && g_ammo.sc && g_ammoTex) {   // the mod's own counter
                if (g_ammoDirty) { g_ctx11->UpdateSubresource(g_ammoTex, 0, nullptr, g_ammoPx, AmmoW * 4, 0); g_ammoDirty = false; }
                if (BlitStatic(g_ammo, g_ammoTex)) {
                    XrCompositionLayerQuad& u = q[n];
                    u.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
                    u.space = g_local; u.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
                    u.subImage.swapchain = g_ammo.sc; u.subImage.imageRect.extent = { g_ammo.w, g_ammo.h };
                    u.pose = ammoPose; u.size = { ammoWidth, ammoWidth * (float)AmmoH / (float)AmmoW };
                    layers[n] = (XrCompositionLayerBaseHeader*)&q[n]; ++n;
                }
            } else if (ammoRect && ammoWidth > 0) {   // the game's ammo counter, cropped from the flat frame (lower right)
                int32_t x0 = (int32_t)ammoRect[0], y0 = (int32_t)ammoRect[1], rw = (int32_t)ammoRect[2], rh = (int32_t)ammoRect[3];
                if (rw > 0 && rh > 0 && x0 >= 0 && y0 >= 0 && x0 + rw <= g_screen.w && y0 + rh <= g_screen.h) {
                    XrCompositionLayerQuad& u = q[n];
                    u.space = g_local; u.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
                    u.subImage.swapchain = g_screen.sc; u.subImage.imageRect.offset = { x0, y0 }; u.subImage.imageRect.extent = { rw, rh };
                    u.pose = ammoPose; u.size = { ammoWidth, ammoWidth * (float)rh / (float)rw };
                    layers[n] = (XrCompositionLayerBaseHeader*)&q[n]; ++n;
                }
            }
        }
    }
    if(n && fv.valid && DrawScopeDamage(fv,damageViews)) {
        damage.layerFlags=XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
        damage.space=g_local;
        damage.viewCount=2;
        damage.views=damageViews;
        layers[n++]=reinterpret_cast<const XrCompositionLayerBaseHeader*>(&damage);
    }
    g_hudOn = false; g_retOn = false; g_dotOn = false; g_arcFrame=false;
    FlushFrame();
    XrFrameEndInfo ei{ XR_TYPE_FRAME_END_INFO };
    ei.displayTime = fv.displayTime; ei.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    ei.layerCount = n; ei.layers = layers;
    HandoverDone(); Check(p_xrEndFrame(g_sess, &ei), "xrEndFrame(scope)");
    g_frameBegun = false;
}

void ResetPanelAnchor() { g_panelAnchor.Reset();g_loadingPanelAnchor.Reset(); }
XrPosef HeadFacingHudPose(const FrameViews& fv,float distance,float vertical) {
    // Reuse the upright panel geometry, but choose it from this head sample.
    // Do not retain gameplay HUD heading in the menu's world anchor. Opening
    // the notebook again should place it in front of the player's new heading.
    g_panelAnchor.Reset();
    const auto pose=FixedPanelPose(fv,1,distance,vertical);
    g_panelAnchor.Reset();
    return pose;
}
static XrPosef AnchoredPanelPose(fc2vr::tracking::PanelAnchor& anchor,const FrameViews& fv,int mode,float distance,float vertical) {
    if (anchor.generation!=fv.spaceGeneration) anchor.Reset();
    if (fv.valid && fv.positionValid) {
        const auto& a=fv.views[0].pose; const auto& b=fv.views[1].pose;
        const auto& q=a.orientation;
        fc2vr::tracking::Vec3 head{(a.position.x+b.position.x)*.5f,(a.position.y+b.position.y)*.5f,(a.position.z+b.position.z)*.5f};
        fc2vr::tracking::Vec3 forward{-2*(q.x*q.z+q.w*q.y),0,-(1-2*(q.x*q.x+q.y*q.y))};
        anchor.Update(head,forward,fv.spaceGeneration,mode,distance,vertical);
    }
    XrPosef result{}; result.orientation.w=1; result.position={0,0,-distance};
    if (anchor.valid) {
        auto p=anchor.position; result.position={p.x,p.y,p.z};
        result.orientation={0,std::sin(anchor.yaw*.5f),0,std::cos(anchor.yaw*.5f)};
    }
    return result;
}
XrPosef FixedPanelPose(const FrameViews& fv,int mode,float distance,float vertical) {
    return AnchoredPanelPose(g_panelAnchor,fv,mode,distance,vertical);
}
XrPosef LoadingPanelPose(const FrameViews& fv,float distance) {
    // Gameplay HUD resets its own anchor every frame; loading retains a
    // separate pose across flat/stereo/menu render paths until the handoff.
    return AnchoredPanelPose(g_loadingPanelAnchor,fv,0,distance,0);
}
void SubmitScreen(ID3D10Texture2D* src, const XrPosef* pose, float width, float distance, bool loadingPanel) {
    FrameViews fv;
    if (!BeginFrame(fv)) return;
    const XrPosef fixed=loadingPanel?LoadingPanelPose(fv,distance):FixedPanelPose(fv,0,distance);
    XrCompositionLayerQuad quad{ XR_TYPE_COMPOSITION_LAYER_QUAD };
    XrCompositionLayerQuad pointer[2]{};
    const XrCompositionLayerBaseHeader* layers[3] = { (XrCompositionLayerBaseHeader*)&quad };
    uint32_t layerCount = 0;
    if (fv.shouldRender && fv.valid && fv.positionValid) {
        CopyInto(g_shared[2], src, g_bbMsaa, g_bbFormat);
        if (Sync10() && BlitToChain(g_screen, g_shared[2])) {
            quad.space = g_local;
            quad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
            quad.subImage.swapchain = g_screen.sc;
            quad.subImage.imageRect.extent = { g_screen.w, g_screen.h };
            if (pose) quad.pose = *pose;
            else quad.pose=fixed;
            quad.size = { width, width * (float)g_screen.h / (float)g_screen.w };
            layerCount = 1;
        }
    }
    if(notebook::GuidePage()<0 && layerCount)AddMenuPointer(fv,quad,pointer,layers,layerCount);
    FlushFrame();
    XrFrameEndInfo ei{ XR_TYPE_FRAME_END_INFO };
    ei.displayTime = fv.displayTime; ei.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    ei.layerCount = layerCount; ei.layers = layers;
    LoadingPanelState(loadingPanel,"flat-present",layerCount!=0,quad.pose);
    HandoverDone(); Check(p_xrEndFrame(g_sess, &ei), "xrEndFrame(screen)");
    g_frameBegun = false;
}

void Shutdown() {
    if (g_sess && g_running) { p_xrRequestExitSession(g_sess); }
    // Process is exiting; the runtime and driver reclaim resources. Avoid teardown under loader lock.
}

} // namespace xr

namespace xr {
void SetGpuHandover(bool on) { g_gpuHandover = on; LOG("XR: end-of-frame handover: %s", on ? "GPU (render thread does not wait)" : "render thread waits for the GPU"); }
bool GpuHandover() { return g_gpuHandover && g_kmOk; }
bool GpuHandoverAvailable() { return g_kmOk; }
bool HandoverStats(double& avgMs, double& maxMs, int& frames, bool& gpu) {
    if (!g_hoN) return false;
    avgMs = g_hoMs / g_hoN; maxMs = g_hoMax; frames = g_hoN; gpu = g_hoLastGpu;
    g_hoMs = g_hoMax = 0; g_hoN = 0; return true;
}
}

namespace xr {
bool CreateHandoverTexture(UINT w, UINT h, DXGI_FORMAT fmt, ID3D10Texture2D** t10, ID3D11Texture2D** t11) {
    *t10 = nullptr; *t11 = nullptr;
    if (!g_dev10 || !g_dev11) return false;
    for (Shared& s : g_extra) if (!s.tex10 && !s.tex11) {
        const char* step = ""; HRESULT hr = S_OK;
        if (!CreateSharedKM10(s, w, h, fmt, &step, &hr)) { LOG("XR: hand-over texture %ux%u fmt %d failed (%s hr=%08lx)", w, h, (int)fmt, step, (unsigned long)hr); return false; }
        s.tex10->AddRef(); s.tex11->AddRef(); *t10 = s.tex10; *t11 = s.tex11;
        return true;
    }
    LOG("XR: no free hand-over texture slot"); return false;
}
void ReleaseHandoverTexture(ID3D10Texture2D* t10) {
    if (!t10) return;
    for (Shared& s : g_extra) if (s.tex10 == t10) { ReleaseShared(s); return; }
}
}
