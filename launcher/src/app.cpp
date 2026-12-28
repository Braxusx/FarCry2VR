// app.cpp - Far Cry 2 VR launcher: window, Direct3D 11 + Dear ImGui loop, pages.
// The launcher's design follows the Dishonored VR launcher (GingasVR, zlib licence); this is a separate
// implementation for Far Cry 2 with its own theme (theme.cpp).
#include "game.h"
#include "updates.h"
#include "../../version.h"
#include "update_summary.h"
#include "launch_target.h"
#include "theme.h"
#include "payload_ids.h"
#include "../../mod/src/vr_startup.h"
#include "imgui.h"
#include "imgui_impl_win32.h"
#include "imgui_impl_dx11.h"
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <d3d11.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <thread>
#include <future>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);
namespace fc2 { int ElevatedMain(int argc, wchar_t** argv); }
namespace page { void Bindings(float uiScale, const char* turnText, bool motionSteering, bool handbrakeA, bool armSprint, bool leftHanded); }
using namespace fc2;

// ---------------------------------------------------------------- D3D
static ID3D11Device* g_dev = nullptr; static ID3D11DeviceContext* g_ctx = nullptr;
static IDXGISwapChain* g_swap = nullptr; static ID3D11RenderTargetView* g_rtv = nullptr;
static Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> g_banner;
static float g_bannerAspect = 1.0f;
static UINT g_resizeW = 0, g_resizeH = 0;
static float g_scale = 1.0f; static bool g_fontsDirty = true;
static ULONGLONG g_graphicsRetryAt = 0;
static int g_framesPending = 3;
static bool g_targetPinned=false;
static Game g_targetGame;

static HRESULT LoadBanner() {
    using Microsoft::WRL::ComPtr;
    const HINSTANCE application = GetModuleHandleW(nullptr);
    const HRSRC resource = FindResourceW(application, MAKEINTRESOURCEW(IDR_LAUNCHER_ART), L"LAUNCHER_ART");
    if (!resource) return HRESULT_FROM_WIN32(GetLastError());
    const DWORD length = SizeofResource(application, resource);
    auto* bytes = static_cast<BYTE*>(LockResource(LoadResource(application, resource)));
    if (!bytes || !length) return E_FAIL;

    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICFormatConverter> rgba;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
    if (SUCCEEDED(hr)) hr = factory->CreateStream(&stream);
    if (SUCCEEDED(hr)) hr = stream->InitializeFromMemory(bytes, length);
    if (SUCCEEDED(hr)) hr = factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &decoder);
    if (SUCCEEDED(hr)) hr = decoder->GetFrame(0, &frame);
    if (SUCCEEDED(hr)) hr = factory->CreateFormatConverter(&rgba);
    if (SUCCEEDED(hr)) hr = rgba->Initialize(frame.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone,
        nullptr, 0.0, WICBitmapPaletteTypeCustom);
    UINT width = 0, height = 0;
    if (SUCCEEDED(hr)) hr = rgba->GetSize(&width, &height);
    if (FAILED(hr)) return hr;
    if (!width || !height || width > 4096 || height > 4096) return E_INVALIDARG;
    const UINT pitch = width * 4;
    std::vector<BYTE> pixels(pitch * height);
    hr = rgba->CopyPixels(nullptr, pitch, static_cast<UINT>(pixels.size()), pixels.data());
    if (FAILED(hr)) return hr;

    D3D11_TEXTURE2D_DESC info{};
    info.Width = width;
    info.Height = height;
    info.MipLevels = 1;
    info.ArraySize = 1;
    info.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    info.SampleDesc.Count = 1;
    info.Usage = D3D11_USAGE_IMMUTABLE;
    info.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    const D3D11_SUBRESOURCE_DATA image{pixels.data(), pitch, 0};
    ComPtr<ID3D11Texture2D> texture;
    hr = g_dev->CreateTexture2D(&info, &image, &texture);
    if (FAILED(hr)) return hr;
    hr = g_dev->CreateShaderResourceView(texture.Get(), nullptr, &g_banner);
    if (SUCCEEDED(hr)) g_bannerAspect = static_cast<float>(width) / height;
    return hr;
}

static HRESULT CreateRT() {
    ID3D11Texture2D* buffer = nullptr;
    HRESULT hr = g_swap->GetBuffer(0, IID_PPV_ARGS(&buffer));
    if (FAILED(hr)) return hr;
    hr = g_dev->CreateRenderTargetView(buffer, nullptr, &g_rtv);
    buffer->Release();
    return hr;
}
static HRESULT CreateDevice(HWND hwnd) {
    DXGI_SWAP_CHAIN_DESC sd{}; sd.BufferCount = 2; sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM; sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd; sd.SampleDesc.Count = 1; sd.Windowed = TRUE; sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    const D3D_FEATURE_LEVEL fl[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0 }; D3D_FEATURE_LEVEL got;
    HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, fl, 3, D3D11_SDK_VERSION, &sd, &g_swap, &g_dev, &got, &g_ctx);
    if (FAILED(hr)) { sd.BufferCount = 1; sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD; hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, fl, 3, D3D11_SDK_VERSION, &sd, &g_swap, &g_dev, &got, &g_ctx); }
    if (FAILED(hr)) hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, fl, 3, D3D11_SDK_VERSION, &sd, &g_swap, &g_dev, &got, &g_ctx);
    return FAILED(hr) ? hr : CreateRT();
}

static void ReleaseGraphics() {
    const bool deviceAvailable = g_dev && SUCCEEDED(g_dev->GetDeviceRemovedReason());
    if (ImGui::GetIO().BackendRendererUserData) ImGui_ImplDX11_Shutdown();
    if (deviceAvailable && g_ctx) g_ctx->ClearState();
    g_banner.Reset();
    if (g_rtv) { g_rtv->Release(); g_rtv = nullptr; }
    if (g_swap) { g_swap->Release(); g_swap = nullptr; }
    if (g_ctx) {
        if (deviceAvailable) g_ctx->Flush();
        g_ctx->Release(); g_ctx = nullptr;
    }
    if (g_dev) { g_dev->Release(); g_dev = nullptr; }
}

static bool RetryGraphics(const char* operation, HRESULT hr) {
    if (!g_graphicsRetryAt)
        Log("Launcher graphics recovery: %s failed (0x%08lx, device 0x%08lx)", operation,
            static_cast<unsigned long>(hr), static_cast<unsigned long>(g_dev ? g_dev->GetDeviceRemovedReason() : S_OK));
    ReleaseGraphics();
    g_graphicsRetryAt = GetTickCount64() + 1000;
    g_framesPending = 3;
    return false;
}

static bool PrepareGraphics(HWND hwnd) {
    if (GetTickCount64() < g_graphicsRetryAt) return false;
    if (!g_dev) {
        HRESULT hr = CreateDevice(hwnd);
        if (FAILED(hr)) return RetryGraphics("create device", hr);
        if (!ImGui_ImplDX11_Init(g_dev, g_ctx)) return RetryGraphics("initialize renderer", E_FAIL);
        const HRESULT banner = LoadBanner();
        if (FAILED(banner))
            Log("Launcher artwork unavailable (0x%08lx)", static_cast<unsigned long>(banner));
        // The new swap chain already uses the current client size.
        g_resizeW = g_resizeH = 0;
    }
    HRESULT hr = g_dev->GetDeviceRemovedReason();
    if (FAILED(hr)) return RetryGraphics("device check", hr);
    if (g_resizeW && g_resizeH) {
        g_ctx->OMSetRenderTargets(0, nullptr, nullptr);
        g_rtv->Release(); g_rtv = nullptr;
        hr = g_swap->ResizeBuffers(0, g_resizeW, g_resizeH, DXGI_FORMAT_UNKNOWN, 0);
        if (FAILED(hr)) return RetryGraphics("resize buffers", hr);
        hr = CreateRT();
        if (FAILED(hr)) return RetryGraphics("resize render target", hr);
        g_resizeW = g_resizeH = 0;
    }
    if (g_fontsDirty) {
        ImGui_ImplDX11_InvalidateDeviceObjects();
        theme::LoadFonts(g_scale);
        theme::ApplyStyle(g_scale);
        g_fontsDirty = false;
    }
    ImFontAtlas* atlas = ImGui::GetIO().Fonts;
    if (!atlas->TexID || !atlas->IsBuilt()) {
        if (!ImGui_ImplDX11_CreateDeviceObjects() || !atlas->TexID || !atlas->IsBuilt())
            return RetryGraphics("create renderer objects and fonts", E_FAIL);
    }
    if (g_graphicsRetryAt) Log("Launcher graphics recovered");
    g_graphicsRetryAt = 0;
    return true;
}

// ---------------------------------------------------------------- app state
enum Page { PageOverview, PageSettings, PageOptional, PageBindings, PageCheats, PageHelp };
struct ReleaseCheck { updates::Release release; std::string error; };
struct App {
    Page page = PageOverview;
    std::vector<Game> games; int gameIdx = -1;
    Game game; State state; bool running = false;
    // worker (install / uninstall)
    bool busy = false, haveReport = false; std::string busyText; Report report;
    std::future<Report> operation;
    ReleaseCheck github; std::future<ReleaseCheck> lookup;
    bool confirmUninstall = false, deleteIni = false;
    // 1.2.7: the big button. wantPlay: pressed in this frame; playNow: go (outside the frame, it may ask something);
    // playAfter: the running install goes on into the game; repaired: it just did.
    Needs needs;
    bool wantPlay = false, playNow = false, playAfter = false, repaired = false;
    ULONGLONG startedAt = 0;
    bool jackalEnabled = true;
    std::string notice; ImU32 noticeCol = 0;
    LaunchOptions launch;
    // optional features (mirrors fc2vr.ini)
    bool optClimb = false, optNpc = false, optDot = true, optSteady = true, optFlash = false, optNoFilter = false, optNoRim = false;
    // v1.0.2: OpenXR runtimes as a 32-bit game sees them
    vr::Scan runtimes;
    bool rtScanned = false;
} g_app;
static const Game& g_app_game_for_settings() { return g_app.game; }

// ---------------------------------------------------------------- settings (fc2vr.ini, edited as a draft and applied)
enum SType { SCheck, SSlider, SCombo };
struct SOpt { const char* label; const char* value; };
struct Setting {
    int tab; const char* section; const wchar_t* key; const char* label; const char* help; SType type;
    float mn, mx; const char* fmt; float shown;   // slider range, display format, display factor
    const SOpt* opts; int nopts; const char* def;
};
static const SOpt kUpscaler[] = { { "Off", "0" }, { "NVIDIA DLSS", "1" } };
static const SOpt kQuality[] = { { "DLAA (native)", "0" }, { "Ultra Quality", "1" }, { "Quality", "2" }, { "Balanced", "3" }, { "Performance", "4" }, { "Ultra Performance", "5" } };
static const float kQualityRatio[] = { 1.0f, 0.77f, 0.667f, 0.58f, 0.5f, 0.333f };
static const SOpt kPreset[] = { { "Transformer K", "11" }, { "Transformer J", "10" }, { "Transformer 2 M", "13" }, { "Transformer 2 L", "12" }, { "NVIDIA recommended per mode", "16" } };
static const SOpt kShadowRes[] = { { "Game's own (2048)", "0" }, { "High (2720)", "2720" } };
static const Setting kSettings[] = {
    // Display
    { 0, "Picture", L"RenderScale", "Resolution scale (per side)", "Width and height relative to what the headset asks for. Higher is sharper and slower.", SSlider, 0.5f, 2.0f, "%.0f%%", 100, nullptr, 0, "1.0" },
    { 0, "Upscaling & anti-aliasing", L"Dlss", "Upscaler", "RTX graphics cards.", SCombo, 0, 0, nullptr, 0, kUpscaler, 2, "1" },
    { 0, "Upscaling & anti-aliasing", L"DlssQuality", "Upscaler quality", nullptr, SCombo, 0, 0, nullptr, 0, kQuality, 6, "0" },
    { 0, "Upscaling & anti-aliasing", L"DlssPreset", "DLSS preset", "K and J are the tested models. M suits Performance and L suits Ultra Performance; \"NVIDIA recommended\" picks K, M or L by mode.", SCombo, 0, 0, nullptr, 0, kPreset, 5, "10" },
    { 0, "Performance", L"Afw", "AFW (alternate frame warping)", "Renders one eye per frame and rebuilds the other: much lighter, with some artefacts in motion. Works with DLAA only (not the upscaling modes).", SCheck, 0, 0, nullptr, 0, nullptr, 0, "0" },
    { 0, "Performance", L"CpuPlacement", "Best CPU cores", "Keeps the game on the CPU's fastest cores for games: the performance cores on Intel CPUs with E-cores, the 3D V-Cache cores on AMD X3D CPUs. Other programs keep the rest.", SCheck, 0, 0, nullptr, 0, nullptr, 0, "1" },
    { 0, "Performance", L"CpuPriority", "Higher game priority", "Runs the game above normal priority, so background programs can't hold it up.", SCheck, 0, 0, nullptr, 0, nullptr, 0, "0" },
    { 0, "Shadows", L"ShadowMapSize", "Shadow resolution", nullptr, SCombo, 0, 0, nullptr, 0, kShadowRes, 2, "2720" },
    { 0, "Troubleshooting", L"DiagLog", "Record diagnostic logs", "Record local game and DLSS logs and frame timings on the next launch.", SCheck, 0, 0, nullptr, 0, nullptr, 0, "0" },
};
static const int kNumSettings = (int)(sizeof kSettings / sizeof kSettings[0]);
struct SettingsDraft { std::wstring saved[kNumSettings], draft[kNumSettings]; bool loaded = false; int tab = 0; };
static SettingsDraft g_set;
static void LoadSettings() {
    for (int i = 0; i < kNumSettings; ++i) { std::wstring v = IniGet(g_app_game_for_settings(), kSettings[i].key, Widen(kSettings[i].def).c_str()); g_set.saved[i] = g_set.draft[i] = v; }
    g_set.loaded = true;
}
static bool SettingsDirty() { if (!g_set.loaded) return false; for (int i = 0; i < kNumSettings; ++i) if (g_set.saved[i] != g_set.draft[i]) return true; return false; }
static bool ApplySettings() {
    std::vector<std::pair<std::string,std::string>> edits;
    for(int i=0;i<kNumSettings;++i) {
        if(g_set.saved[i]!=g_set.draft[i])
            edits.emplace_back(Narrow(kSettings[i].key),Narrow(g_set.draft[i]));
    }
    if(!SaveIniSettings(g_app.game,edits,g_app.notice)) {
        g_app.noticeCol=theme::Bad();
        return false;
    }
    for(int i=0;i<kNumSettings;++i) g_set.saved[i]=g_set.draft[i];
    g_app.notice="Settings saved. They apply the next time the game starts.";
    g_app.noticeCol=theme::Good();
    return true;
}

static void LoadPrefs() {
    LaunchOptions& o = g_app.launch;
    o.godMode = GetPref(L"Cheats", L"GodMode", L"0") == L"1"; o.unlimitedAmmo = GetPref(L"Cheats", L"UnlimitedAmmo", L"0") == L"1";
    o.noJam = GetPref(L"Cheats", L"NoGunJam", L"0") == L"1"; o.allWeapons = GetPref(L"Cheats", L"UnlockAllWeapons", L"0") == L"1";
    o.unlimitedDiamonds = GetPref(L"Cheats", L"UnlimitedDiamonds", L"0") == L"1";
    o.originalExe = GetPref(L"Game", L"OriginalExecutable", L"0") == L"1";
    o.skipIntro = GetPref(L"Cheats", L"SkipIntroMovies", L"1") == L"1";
    o.coreLimit = _wtoi(GetPref(L"Launch", L"CoreLimit", L"16").c_str()); if (o.coreLimit < 0) o.coreLimit = 16;
    o.runtime = vr::LoadPreference();
}
static void SavePrefs() {
    LaunchOptions& o = g_app.launch;
    SetPref(L"Cheats", L"GodMode", o.godMode ? L"1" : L"0"); SetPref(L"Cheats", L"UnlimitedAmmo", o.unlimitedAmmo ? L"1" : L"0");
    SetPref(L"Cheats", L"NoGunJam", o.noJam ? L"1" : L"0"); SetPref(L"Cheats", L"UnlockAllWeapons", o.allWeapons ? L"1" : L"0");
    SetPref(L"Cheats", L"UnlimitedDiamonds", o.unlimitedDiamonds ? L"1" : L"0");
    SetPref(L"Game", L"OriginalExecutable", o.originalExe ? L"1" : L"0");
    SetPref(L"Cheats", L"SkipIntroMovies", o.skipIntro ? L"1" : L"0");
}
// v234 options: ini key, label, help, default, inverted (the checkbox means "0" in the ini)
struct V234Opt { const wchar_t* key; const char* label; const char* help; const wchar_t* def; bool inv; bool on; };
static V234Opt g_v234Game[] = {
    { L"PredecessorMissions", "Predecessor missions", "Unlocks the 7 Intel predecessor missions (an anonymous phone call in the central town).", L"1", false, true },
    { L"BonusMachetes", "Bonus machetes", "Unlocks the Primitive and Homemade machetes: main menu > Options > Game > Machete Type.", L"1", false, true },
};
static void NotebookSettingsNotice() {
    theme::Wrapped("Open Options > VR Settings in game to change controls, reloading, sights, HUD and desktop mirroring.",theme::Faded());
}
static void ReadV234(V234Opt* o, int n) { for (int i = 0; i < n; ++i) { bool v = IniGet(g_app.game, o[i].key, o[i].def) != L"0"; o[i].on = o[i].inv ? !v : v; } }
static bool DrawV234(V234Opt* o, int n) {
    bool changed=false;
    for(int i=0;i<n;++i) {
        auto& opt=o[i];
        if(!theme::Checkbox(opt.label,&opt.on,opt.help)) continue;
        const bool value=opt.inv?!opt.on:opt.on;
        if(!SaveIniSettings(g_app.game,{{Narrow(opt.key),value?"1":"0"}},g_app.notice)) {
            opt.on=!opt.on;
            g_app.noticeCol=theme::Bad();
            return false;
        }
        changed=true;
    }
    return changed;
}
static void ReadOptional() {
    if (!g_app.state.iniExists) return;
    g_app.jackalEnabled = GetPrivateProfileIntW(L"JackalFix", L"Enabled", 1, IniPath(g_app.game).c_str()) != 0;
    ReadV234(g_v234Game, (int)(sizeof g_v234Game / sizeof g_v234Game[0]));
}
// Existing launcher preferences seed installations without saved VR cheat keys.
struct SharedCheat {const wchar_t* key;bool LaunchOptions::*field;};
static constexpr SharedCheat sharedCheats[]={
    {L"CheatGodMode",&LaunchOptions::godMode},
    {L"CheatUnlimitedAmmo",&LaunchOptions::unlimitedAmmo},
    {L"CheatNoGunJam",&LaunchOptions::noJam},
    {L"CheatUnlockAllWeapons",&LaunchOptions::allWeapons},
    {L"CheatUnlimitedDiamonds",&LaunchOptions::unlimitedDiamonds},
};
static void ReadSharedCheats(){
    if(!g_app.game.valid)return;
    auto& o=g_app.launch;
    for(auto item:sharedCheats){
        auto v=IniGet(g_app.game,item.key,L"");
        if(v==L"0" || v==L"1")o.*item.field=v==L"1";
    }
}
static void SelectGame(const Game& g) {
    g_app.game = g; g_app.state = Check(g); g_app.needs = FindNeeds(g, g_app.state, g_app.launch); ReadSharedCheats(); g_set.loaded = false;
    if (g.valid) SetPref(L"Game", L"Directory", g.root);
    ReadOptional();
}
static void Rescan() {
    g_app.games = g_targetPinned ? std::vector<Game>{Inspect(g_targetGame.root)} : FindGames();
    g_app.gameIdx = g_app.games.empty() ? -1 : 0;
    if (g_app.gameIdx >= 0) SelectGame(g_app.games[0]); else { g_app.game = Game{}; g_app.state = State{}; g_app.needs = Needs{}; }
}
static void StatusLine(char kind, const char* text);
static void ScanRuntimes() {
    g_app.runtimes = vr::Discover(g_app.launch.runtime);
    g_app.rtScanned = true;
}
static void Refresh() { if (g_app.game.valid) { g_app.state = Check(g_app.game); g_app.needs = FindNeeds(g_app.game, g_app.state, g_app.launch); ReadSharedCheats(); ReadOptional(); } g_app.running = GameRunning(); ScanRuntimes(); }
static std::string RuntimeLabel(const xrprobe::Runtime& r) {
    if (vr::Steam(r)) return "SteamVR";
    if (vr::Desktop(r)) return "Virtual Desktop (VDXR)";
    if (xrprobe::IsMetaLink(r)) return "Meta Quest Link (Air Link / USB)";
    return r.name.empty() ? Narrow(r.json) : r.name;
}
static void RuntimeSection() {
    if (!g_app.rtScanned) ScanRuntimes();
    theme::Section("VR runtime");
    auto& pref = g_app.launch.runtime;
    const auto& scan = g_app.runtimes;
    const auto decision = vr::Choose(pref, scan);
    if (!decision.warning.empty()) StatusLine('!', decision.warning.c_str());
    if (vr::Usable(decision.selected)) {
        const std::string status = "Play will use " + RuntimeLabel(decision.selected)
            + " (32-bit, " + decision.reason + ").";
        StatusLine('+', status.c_str());
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", Narrow(decision.selected.json).c_str());
    } else {
        StatusLine('!', "No 32-bit OpenXR runtime detected for this choice. Start your VR software and click Check again, or pick a 32-bit runtime below.");
    }
    std::string current = vr::ModeName(pref.mode);
    if (pref.mode == vr::Mode::Manual)
        current = vr::Usable(scan.saved) ? RuntimeLabel(scan.saved) : "Saved runtime unavailable";
    auto select = [&](vr::Preference next) {
        pref = std::move(next);
        vr::SavePreference(pref);
        g_app.rtScanned = false;
        if (g_app.game.valid) g_app.needs = FindNeeds(g_app.game, g_app.state, g_app.launch);
        g_framesPending = 3;
    };
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##xrruntime", current.c_str())) {
        if (ImGui::Selectable("Automatic", pref.mode == vr::Mode::Auto)) select({});
        if (ImGui::Selectable("Windows default", pref.mode == vr::Mode::System)) select({vr::Mode::System, {}});
        for (const auto& r : scan.options) {
            const auto path = Narrow(r.json);
            ImGui::PushID(path.c_str());
            const bool selected = pref.mode == vr::Mode::Manual && vr::Same(pref.json, r.json);
            if (ImGui::Selectable(RuntimeLabel(r).c_str(), selected)) select({vr::Mode::Manual, r.json});
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", path.c_str());
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    if (pref.mode == vr::Mode::Auto && vr::Usable(scan.saved))
        theme::Wrapped("Automatic keeps your previous Link choice unless SteamVR is running. Select Meta Quest Link to always use it.", theme::Faded());
    else
        theme::Wrapped("Automatic checks for running SteamVR at Play. Choose a specific runtime to use it for Far Cry 2 only.", theme::Faded());
    if (theme::Button("Check again")) ScanRuntimes();
}

static void CheckForUpdate() {
    if (g_app.lookup.valid()) return;
    // The task owns its result and never accesses the window, including after close.
    std::packaged_task<ReleaseCheck()> task([] {
        ReleaseCheck result;
        updates::CheckLatest(result.release, result.error);
        return result;
    });
    g_app.lookup = task.get_future();
    std::thread(std::move(task)).detach();
}
static void StartOp(const char* op, bool deleteIni, std::string version = {}) {
    if (g_app.busy) return;
    g_app.busy = true;
    g_app.busyText = !strcmp(op,"install-ubi4gb") ? "Preparing 4 GB access..." :
        !strcmp(op,"restore-ubi4gb") ? "Restoring FarCry2.exe..." :
        version.empty() ? "Removing Far Cry 2 VR..." : version == kModVersion ?
        "Installing Far Cry 2 VR " + version + "..." : "Preparing and installing Far Cry 2 VR " + version + "...";
    g_app.haveReport = false; g_app.notice.clear();
    Game g = g_app.game; std::string o = op;
    g_app.operation = std::async(std::launch::async, [g, o, deleteIni, version, latest = g_app.github.release] {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        const auto name = L"Local\\FarCry2VR.Install." + target::ProfileId(g.root);
        HANDLE gate = CreateMutexW(nullptr, FALSE, name.c_str());
        const DWORD acquired = gate ? WaitForSingleObject(gate, 0) : WAIT_FAILED;
        Report r{false, false, {"x Another installer may be changing this game folder. Try again."}};
        if (acquired == WAIT_OBJECT_0 || acquired == WAIT_ABANDONED) {
            try {
                r = version.empty() ? RunOperation(g, o.c_str(), deleteIni) : updates::InstallVersion(g, version, latest);
            } catch (const std::exception& e) { r = {false, false, {std::string("x Installation failed: ") + e.what()}}; }
            ReleaseMutex(gate);
        }
        if (gate) CloseHandle(gate);
        CoUninitialize();
        return r;
    });
}
// The big button: finds what would keep VR from starting, puts it right and starts the game. One click, nothing to repeat.
static bool Starting() { return !g_app.running && g_app.startedAt && GetTickCount64() - g_app.startedAt < 25000; }
static void Play(HWND hwnd, bool repaired) {
    Refresh();
    if (!g_app.game.valid || g_app.busy || g_app.running || Starting()) return;
    const State& s = g_app.state; const Needs& n = g_app.needs;
    auto install = [&](const char* why) {
        if (s.unreadableDinput) { startup::notify(L"The VR mod can't be installed right now", L"Another program is using dinput8.dll in the game's bin folder.\n\nClose other programs that work with Far Cry 2, or restart the PC. Then click the big orange button again.", hwnd); return; }
        if (s.foreignDinput && askbox::Ask(hwnd, nullptr, vrsetup::Title, L"Another mod is in the way",
                L"The game's bin folder has a dinput8.dll that belongs to another mod. The VR mod needs that name for its own file.\n\nWhat happens when you go on:\n\n"
                L"\x2022  The other mod's file is kept as a backup and switched off.\n\x2022  Uninstalling the VR mod in this launcher puts it back.",
                { { 101, L"Go on" }, { 103, L"Cancel" } }, 101, 103) != 101) return;
        Log("play: %s, installing first", why);
        g_app.playAfter = true; g_app.confirmUninstall = false;
        StartOp("install", false, updates::Newer(s.installedVersion, kModVersion) ? s.installedVersion : kModVersion);
    };
    if (!repaired && (n.install || n.update)) { install(n.install ? "not installed yet" : "older version installed"); return; }
    const Ready r = StartupCheck(hwnd, g_app.game, g_app.launch, repaired);
    if (r == Ready::Repair) { install("the player chose to repair"); return; }
    if (r == Ready::Stop) { Refresh(); return; }
    std::string err;
    if (Launch(g_app.game, g_app.launch, err)) { g_app.notice = "Far Cry 2 is starting. This can take a moment. Put your headset on now."; g_app.noticeCol = theme::Good(); g_app.startedAt = GetTickCount64(); }
    else startup::notify(L"The game couldn't be started", Widen(err), hwnd);
    g_app.launch.flat = false;
    if (g_app.game.valid) g_app.needs = FindNeeds(g_app.game, g_app.state, g_app.launch);
}
static void PollWorker(HWND hwnd) {
    const auto poll = std::chrono::seconds(0);
    if (g_app.lookup.valid() && g_app.lookup.wait_for(poll) == std::future_status::ready) {
        try { g_app.github = g_app.lookup.get(); }
        catch (const std::exception&) { g_app.github = {{}, "Couldn't complete the GitHub check."}; }
        g_framesPending = 3;
    }
    if (!g_app.operation.valid() || g_app.operation.wait_for(poll) != std::future_status::ready) return;
    g_app.report = g_app.operation.get(); g_app.haveReport = true; g_app.busy = false; g_set.loaded = false;
    if (g_app.report.reopenLauncher) {
        const auto folder = g_targetPinned ? g_targetGame.root : std::wstring{};
        if (updates::OpenUpdatedLauncher(folder, SW_SHOWNORMAL, hwnd)) { PostQuitMessage(0); return; }
        g_app.report.lines.push_back("! The mod was updated. To reopen the new launcher, click Update again. If Windows blocked it, check Windows Security > Protection history.");
    }
    Refresh(); g_framesPending = 3;
    if (!g_app.playAfter) return;
    g_app.playAfter = false;
    if (g_app.report.ok) { g_app.playNow = g_app.repaired = true; return; }   // after the next frame, so the page no longer says "Please wait"
    std::wstring t; for (const auto& l : g_app.report.lines) if (l.size() > 2 && l[0] == 'x') t += L"\x2022  " + Widen(l.substr(2)) + L"\n";
    startup::notify(L"The VR mod couldn't be installed", t + L"\nThe game wasn't started. Put this right, then click the big orange button again.", hwnd);
}

static void BrowseForGame(HWND hwnd) {
    IFileOpenDialog* d = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d)))) return;
    DWORD o; d->GetOptions(&o); d->SetOptions(o | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM); d->SetTitle(L"Select the Far Cry 2 folder");
    if (SUCCEEDED(d->Show(hwnd))) {
        IShellItem* it = nullptr;
        if (SUCCEEDED(d->GetResult(&it))) {
            PWSTR p = nullptr;
            if (SUCCEEDED(it->GetDisplayName(SIGDN_FILESYSPATH, &p))) {
                Game g = Inspect(p);
                if (g.valid) { g_app.games.insert(g_app.games.begin(), g); g_app.gameIdx = 0; SelectGame(g); g_app.notice.clear(); }
                else { g_app.notice = "That folder doesn't contain Far Cry 2 (bin\\FarCry2.exe). Choose the game's main folder."; g_app.noticeCol = theme::Bad(); }
                CoTaskMemFree(p);
            }
            it->Release();
        }
    }
    d->Release();
}
static bool ShortcutForGame(const std::wstring& path,const std::wstring& args) {
    IShellLinkW* link=nullptr;
    if(FAILED(CoCreateInstance(CLSID_ShellLink,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&link)))) return false;
    IPersistFile* file=nullptr;
    wchar_t existing[2048]={};
    const bool same=SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(&file)))
        && SUCCEEDED(file->Load(path.c_str(),STGM_READ)) && SUCCEEDED(link->GetArguments(existing,2048))
        && !_wcsicmp(existing,args.c_str());
    if(file) file->Release();
    link->Release();
    return same;
}
static void DesktopShortcut() {
    wchar_t self[MAX_PATH];
    PWSTR desktop=nullptr;
    const DWORD length=GetModuleFileNameW(nullptr,self,MAX_PATH);
    bool saved=false;
    if(length && length<MAX_PATH && SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Desktop,0,nullptr,&desktop))) {
        std::wstring executable;
        if (!SaveShortcutLauncher(self, executable)) {
            CoTaskMemFree(desktop);
            g_app.notice = "Couldn't save the shortcut's launcher. Check disk space and Windows Security > Protection history.";
            g_app.noticeCol = theme::Bad();
            return;
        }
        const auto& game=g_app.game;
        const auto args=target::ShortcutArguments(game.root);
        const wchar_t* edition=game.store==StoreSteam?L"Steam":game.store==StoreGog?L"GOG":game.store==StoreUbisoft?L"Ubisoft Connect":L"Selected game";
        std::wstring linkPath;
        for(unsigned copy=1;copy<=100;++copy) {
            const auto candidate=std::wstring(desktop)+L"\\"+target::ShortcutName(edition,copy);
            if(GetFileAttributesW(candidate.c_str())==INVALID_FILE_ATTRIBUTES) {
                if(GetLastError()==ERROR_FILE_NOT_FOUND) linkPath=candidate;
                break;
            }
            if(ShortcutForGame(candidate,args)) {linkPath=candidate;break;}
        }
        IShellLinkW* link=nullptr;
        if(!linkPath.empty() && SUCCEEDED(CoCreateInstance(CLSID_ShellLink,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&link)))) {
            IPersistFile* file=nullptr;
            const auto dir=executable.substr(0,executable.find_last_of(L"\\/"));
            saved=SUCCEEDED(link->SetPath(executable.c_str())) && SUCCEEDED(link->SetArguments(args.c_str()))
                && SUCCEEDED(link->SetIconLocation(executable.c_str(),0)) && SUCCEEDED(link->SetDescription(L"Far Cry 2 VR launcher"))
                && SUCCEEDED(link->SetWorkingDirectory(dir.c_str())) && SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(&file)))
                && SUCCEEDED(file->Save(linkPath.c_str(),TRUE));
            if(file) file->Release();
            link->Release();
        }
        CoTaskMemFree(desktop);
    }
    g_app.notice=saved?"Desktop shortcut created for this game folder.":"Couldn't create the desktop shortcut.";
    g_app.noticeCol=saved?theme::Good():theme::Bad();
}

// ---------------------------------------------------------------- pages
static const char* StoreName(Store s) { return s == StoreSteam ? "Steam" : s == StoreGog ? "GOG" : s == StoreUbisoft ? "Ubisoft Connect" : "Retail / custom install"; }
static void StatusLine(char kind, const char* text) { theme::Mark(kind); ImGui::TextWrapped("%s", text); }

static void ReadyCard() {
    const Needs& n = g_app.needs;
    ImGui::Dummy(ImVec2(1, 10 * g_scale));
    const char* label = g_app.running ? "RUNNING" : Starting() ? "STARTING..." : n.install ? "INSTALL AND PLAY" : n.update ? "UPDATE AND PLAY" : n.Fix() ? "FIX AND PLAY" : "PLAY";
    const float width = ImGui::GetContentRegionAvail().x, bw = std::min(440 * g_scale, width);
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (width - bw) * 0.5f);
    if (theme::PlayButton(label, g_app.game.valid && !g_app.busy && !g_app.running && !Starting(), bw, g_scale)) g_app.wantPlay = true;
    ImGui::Dummy(ImVec2(1, 6 * g_scale));
    auto centre = [&](const char* text, ImU32 col) {
        const float w = ImGui::CalcTextSize(text).x;
        if (w < width) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (width - w) * 0.5f);
        theme::Wrapped(text, col);
    };
    if (!g_app.game.valid) { StatusLine('!', "The game wasn't found on this PC. Click Browse below and choose your Far Cry 2 folder (the one with the bin folder in it)."); return; }
    centre("1. Connect your headset to this PC    2. Click the orange button    3. Put your headset on", theme::Faded());
    if (n.install) centre("The button installs the VR mod first. The game then starts by itself.", theme::Warn());
    else if (n.update) centre(("The button updates the VR mod to " + std::string(kModVersion) + " first. The game then starts by itself.").c_str(), theme::Warn());
    else if (n.Fix()) {
        StatusLine('!', "A few things need fixing. The button fixes them, then the game starts by itself:");
        ImGui::Indent(28 * g_scale);
        for (const auto& l : n.lines) theme::Wrapped(l.c_str(), theme::Sand());
        ImGui::Unindent(28 * g_scale);
    }
}
static void PageOverviewDraw(HWND hwnd) {
    ReadyCard();
    const auto available=g_app.game.valid
        ? updates::Available(g_app.state.installedVersion,kModVersion,g_app.github.release) : std::string{};
    if (!available.empty()) {
        const auto& latest=g_app.github.release;
        const std::string summary=available==latest.version && !latest.summary.empty() ? latest.summary
            : available==kModVersion ? FC2VR_UPDATE_SUMMARY : "";
        if (!summary.empty()) DrawUpdateSummary(summary,g_scale);
        else if (ImGui::SmallButton("Read update notes")) {
            const auto url=L"https://github.com/Braxusx/FarCry2VR/releases/tag/v"+Widen(available);
            ShellExecuteW(hwnd,L"open",url.c_str(),nullptr,nullptr,SW_SHOWNORMAL);
        }
        const bool can=!g_app.busy && !g_app.running && !g_app.state.unreadableDinput;
        // The big button installs this launcher's own version. Only a newer one on GitHub needs a button of its own.
        if (available!=kModVersion && theme::Button(("Update to "+available).c_str(),true,can)) {
            g_app.confirmUninstall=false;
            StartOp("install",false,available);
        }
    }
    theme::Section("Game");
    if (!g_app.game.valid) {
        StatusLine('x', "Far Cry 2 wasn't found automatically. Use Browse to pick the game folder (the one that contains the bin folder).");
    } else {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(theme::Faded())); ImGui::TextUnformatted("Location"); ImGui::PopStyleColor();
        ImGui::SameLine(110 * g_scale); ImGui::TextWrapped("%s", Narrow(g_app.game.root).c_str());
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(theme::Faded())); ImGui::TextUnformatted("Edition"); ImGui::PopStyleColor();
        ImGui::SameLine(110 * g_scale);
        ImGui::Text("%s%s", StoreName(g_app.game.store), g_app.game.build == BuildUnknown ? "  (engine layout checked at launch)" : "");
        if (g_app.games.size() > 1) {
            ImGui::SetNextItemWidth(-1);
            std::string cur = Narrow(g_app.game.root);
            if (ImGui::BeginCombo("##games", cur.c_str())) {
                for (int i = 0; i < (int)g_app.games.size(); ++i) { std::string n = Narrow(g_app.games[i].root) + "  (" + StoreName(g_app.games[i].store) + ")"; if (ImGui::Selectable(n.c_str(), i == g_app.gameIdx)) { g_app.gameIdx = i; SelectGame(g_app.games[i]); } }
                ImGui::EndCombo();
            }
        }
    }
    if (!g_targetPinned) {
        if (theme::Button("Browse...", false, !g_app.busy)) BrowseForGame(hwnd);
        ImGui::SameLine();
    }
    if (theme::Button(g_targetPinned ? "Refresh" : "Search again", false, !g_app.busy)) Rescan();
    if (g_app.game.valid) { ImGui::SameLine(); if (theme::Button("Open game folder")) ShellExecuteW(nullptr, L"open", g_app.game.bin.c_str(), nullptr, nullptr, SW_SHOWNORMAL); }

    if (g_app.game.valid) {
        theme::Section("VR mod");
        const State& s = g_app.state;
        const bool hasInstall = s.installed || !s.installedVersion.empty() || (s.backupPresent && !s.foreignDinput)
            || s.driverPatch==DriverPatch::Installed || s.driverPatch==DriverPatch::Overridden || s.driverPatch==DriverPatch::Recovery;
        if (s.installed) {
            std::string t = "Installed" + (s.installedVersion.empty() ? std::string() : " (version " + s.installedVersion + ")") + ".";
            StatusLine('+', t.c_str());
            if (s.useOriginalExe) StatusLine('+', "Play uses the original FarCry2.exe.");
            else if (!s.vrExe) StatusLine('!', "FarCry2VR.exe is missing: Reinstall to recreate it.");
        } else if (!s.unreadableDinput) {
            StatusLine('!', hasInstall ? "The VR installation is incomplete. Reinstall to repair it or choose Uninstall." : "Not installed.");
        }
        if (s.unreadableDinput) StatusLine('!', "Close applications using dinput8.dll so the launcher can identify it.");
        if (s.foreignDinput) StatusLine('!', s.backupPresent
            ? "An older dinput8.dll backup already exists. Install saves the current DLL as a separate .fc2vr-modified copy. Uninstall restores the older backup."
            : "Another mod's dinput8.dll is in the bin folder. Installing keeps it as a backup and puts it back on uninstall.");
        const auto standalone=g_app.game.bin+L"\\plugins\\FC2JackalFix.asi";
        if (GetFileAttributesW(standalone.c_str())!=INVALID_FILE_ATTRIBUTES) {
            StatusLine('!',"Standalone Jackal Fix is present. Use the VR edition only.");
            if (theme::Button("Move standalone Jackal Fix to _disabled",false,!g_app.busy && !g_app.running)
                && MessageBoxW(hwnd,L"Move the standalone FC2JackalFix.asi into plugins\\_disabled?",
                    L"Standalone Jackal Fix",MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2)==IDYES) {
                const auto disabled=g_app.game.bin+L"\\plugins\\_disabled";
                CreateDirectoryW(disabled.c_str(),nullptr);
                if (!MoveFileExW(standalone.c_str(),(disabled+L"\\FC2JackalFix.asi").c_str(),MOVEFILE_WRITE_THROUGH))
                    StatusLine('x',"Could not move the plugin. Check for an existing disabled copy or a running game.");
            }
        }
        if (s.needsElevation) StatusLine('!', "The game folder needs administrator rights to change; Windows will ask once.");
        if (g_app.running) StatusLine('!', "Far Cry 2 is running. Close it to install or remove the mod.");
        ImGui::Dummy(ImVec2(1, 4));
        bool can = !g_app.busy && !g_app.running && !s.unreadableDinput;
        const std::string current = s.installedVersion.empty() ? kModVersion : s.installedVersion;
        if (theme::Button(hasInstall ? "Reinstall" : "Install without playing", false, can)) {
            if (!s.foreignDinput || MessageBoxW(hwnd,L"Replace and back up the current dinput8.dll?",
                L"Far Cry 2 VR install",MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2)==IDYES) {
                g_app.confirmUninstall=false;
                StartOp("install",false,current);
            }
        }
        if (available.empty()) {
            ImGui::SameLine();
            theme::Button("Update",false,false);
        }
        if (hasInstall) {
            ImGui::SameLine();
            if (theme::Button("Uninstall", false, can)) g_app.confirmUninstall = !g_app.confirmUninstall;
        }
        if (g_app.lookup.valid()) theme::Wrapped("Checking GitHub for updates...", theme::Faded());
        else {
            if (!g_app.github.error.empty()) theme::Wrapped(g_app.github.error.c_str(), theme::Faded());
            else if (!g_app.github.release.version.empty()) {
                const auto label = "Latest GitHub release " + g_app.github.release.version;
                theme::Wrapped(label.c_str(), theme::Faded());
            }
            if (ImGui::SmallButton("Check for updates")) CheckForUpdate();
        }
        if (SupportsUbisoft4GB(g_app.game)) {
            if(!s.layerWarning.empty())StatusLine('!',s.layerWarning.c_str());
            if (!s.lastStartup.empty()) StatusLine(s.lastStartupLarge ? '+' : '!', s.lastStartup.c_str());
            if (!s.error4GB.empty()) StatusLine('x', s.error4GB.c_str());
            else if (s.ready4GB) StatusLine('+', "Both game executables have 4 GB access.");
            else if (hasInstall && current == kModVersion) {
                theme::Wrapped("If Ubisoft Connect starts FarCry2.exe with only 2 GB, you can enable 4 GB access for that file too.",theme::Faded());
                if (theme::Button("Enable 4 GB for Ubisoft Connect",false,can) &&
                    MessageBoxW(hwnd,L"Back up FarCry2.exe and enable 4 GB access?\n\n"
                        L"This reinstalls the bundled VR mod and changes the original game executable. "
                        L"Use Restore original EXE or uninstall with this launcher to undo it. "
                        L"Restore before verifying game files or switching launchers.",
                        L"Far Cry 2 VR - Ubisoft Connect",MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2)==IDYES)
                    StartOp("install-ubi4gb",false);
            }
            if (s.backup4GB && theme::Button("Restore original EXE",false,can && s.error4GB.empty()) &&
                MessageBoxW(hwnd,L"Restore the verified backup of FarCry2.exe? The VR mod and your settings will stay installed.",
                    L"Far Cry 2 VR - Ubisoft Connect",MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2)==IDYES)
                StartOp("restore-ubi4gb",false);
        }
        if (g_app.confirmUninstall && hasInstall) {
            ImGui::Dummy(ImVec2(1, 2));
            ImGui::Indent(14 * g_scale);
            theme::Wrapped("Remove Far Cry 2 VR from this game? The game itself and your save games are not touched.", theme::Sand());
            ImGui::Checkbox("Also delete my VR settings (fc2vr.ini)", &g_app.deleteIni);
            if (theme::Button("Yes, uninstall", true, can)) { g_app.confirmUninstall = false; StartOp("uninstall", g_app.deleteIni); }
            ImGui::SameLine(); if (theme::Button("Cancel")) g_app.confirmUninstall = false;
            ImGui::Unindent(14 * g_scale);
        }
        RuntimeSection();
        theme::Section("Game settings");
        StatusLine('+', "DirectX 10, anti-aliasing off and V-Sync off: set for VR at every start. You don't have to change anything in the game.");
        theme::Section("Shortcuts");
        if (theme::Button("Create desktop shortcut")) DesktopShortcut();
        ImGui::SameLine(); theme::Wrapped("A shortcut to this launcher. Play starts the game in VR from here.", theme::Faded());
    }
    if (g_app.haveReport) {
        theme::Section(g_app.report.ok ? "Done" : "Something went wrong");
        for (auto& l : g_app.report.lines) if (l.size() > 2) StatusLine(l[0], l.c_str() + 2);
    }
}

static int SettingIndex(const wchar_t* key) { for (int i = 0; i < kNumSettings; ++i) if (!wcscmp(kSettings[i].key, key)) return i; return -1; }
static void SettingRow(int i) {
    const Setting& st = kSettings[i]; std::wstring& v = g_set.draft[i];
    // the upscaler's options only matter with DLSS on; AFW only with DLAA
    static const int iDlss = SettingIndex(L"Dlss"), iQual = SettingIndex(L"DlssQuality"), iScale = SettingIndex(L"RenderScale");
    const bool dlssOn = iDlss >= 0 && g_set.draft[iDlss] != L"0";
    const int qual = iQual >= 0 ? _wtoi(g_set.draft[iQual].c_str()) : 0;
    const bool disabled = (!dlssOn && (!wcscmp(st.key, L"DlssQuality") || !wcscmp(st.key, L"DlssPreset"))) || (!wcscmp(st.key, L"Afw") && dlssOn && qual > 0);
    if (disabled) ImGui::BeginDisabled();
    ImGui::PushID(i);
    float labelW = 230 * g_scale, ctrlW = ImGui::GetContentRegionAvail().x - labelW;
    if (st.type == SCheck) {
        bool on = v != L"0" && !v.empty();
        if (ImGui::Checkbox(st.label, &on)) v = on ? L"1" : L"0";
    } else {
        ImGui::AlignTextToFramePadding(); ImGui::TextUnformatted(st.label); ImGui::SameLine(labelW); ImGui::SetNextItemWidth(ctrlW);
        if (st.type == SSlider) {
            float f = (float)_wtof(v.c_str()); float d = f * st.shown;
            if (ImGui::SliderFloat("##s", &d, st.mn * st.shown, st.mx * st.shown, st.fmt)) {
                f = d / st.shown; wchar_t b[32];
                swprintf(b, 32, st.shown >= 100 ? L"%.2f" : L"%.2f", f);
                std::wstring nv = b; while (nv.size() > 3 && nv.back() == L'0' && nv[nv.size() - 2] != L'.') nv.pop_back();
                v = nv;
            }
        } else {
            int cur = -1; for (int k = 0; k < st.nopts; ++k) if (Widen(st.opts[k].value) == v) cur = k;
            const char* preview = cur >= 0 ? st.opts[cur].label : "(custom value)";
            if (ImGui::BeginCombo("##c", preview)) { for (int k = 0; k < st.nopts; ++k) if (ImGui::Selectable(st.opts[k].label, k == cur)) v = Widen(st.opts[k].value); ImGui::EndCombo(); }
        }
    }
    if (st.help) { ImGui::Indent(ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x); theme::Wrapped(st.help, theme::Faded()); ImGui::Unindent(ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x); }
    if (!wcscmp(st.key, L"DlssQuality") && dlssOn) {   // what the chosen mode means in pixels
        const float scale = iScale >= 0 ? (float)_wtof(g_set.draft[iScale].c_str()) : 1.0f, r = kQualityRatio[qual >= 0 && qual <= 5 ? qual : 0];
        char t[256];
        if (qual <= 0) snprintf(t, sizeof t, "Render quality above sets the headset picture. DLAA renders it at that size and smooths it (%.0f%% of the headset's pixels).", scale * scale * 100);
        else snprintf(t, sizeof t, "Render quality above sets the headset picture; this mode renders %.0f%% of its width and height (%.0f%% of the headset's pixels) and DLSS rebuilds full detail. Lower modes run faster and soften the picture. AFW is not available with upscaling.",
                      r * 100, scale * scale * r * r * 100);
        theme::Wrapped(t, theme::Faded());
    }
    if (!wcscmp(st.key, L"Afw") && disabled) theme::Wrapped("Set Upscaler quality to DLAA to use AFW.", theme::Warn());
    ImGui::PopID();
    if (disabled) ImGui::EndDisabled();
}
static void JackalSettings(HWND hwnd) {
    theme::Section("Jackal Fix");
    ImGui::BeginDisabled(g_app.running || g_app.busy || !g_app.state.installed);
    if (theme::Checkbox("Jackal Fix graphics and gameplay fixes", &g_app.jackalEnabled,
                        "Turn off if performance dropped after 1.2.2. Your settings are kept. Takes effect on the next game start.")) {
        const bool saved = SetJackalEnabled(g_app.game, g_app.jackalEnabled, g_app.notice);
        if (saved) g_app.notice = "Jackal Fix setting saved for next launch.";
        else g_app.jackalEnabled = !g_app.jackalEnabled;
        g_app.noticeCol = saved ? theme::Good() : theme::Bad();
    }
    if (theme::Button("Use lighter Jackal Fix settings") &&
        MessageBoxW(hwnd, L"Restore the original geometry and terrain draw distances?\n\n"
                    L"All other settings, including the Jackal Fix switch, will stay as they are.",
                    L"Use lighter Jackal Fix settings", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES) {
        const bool saved = UseLighterJackalSettings(g_app.game, g_app.notice);
        if (saved) g_app.notice = "Original geometry and terrain distances restored.";
        g_app.noticeCol = saved ? theme::Good() : theme::Bad();
    }
    ImGui::EndDisabled();
}
static void PageSettingsDraw(HWND hwnd) {
    theme::PageHeader("Startup settings", "Graphics and performance changes apply on the next launch.");
    if (!g_app.state.iniExists) { theme::Wrapped("Install the VR mod first (Overview).", theme::Faded()); return; }
    if (!g_set.loaded) LoadSettings();
    NotebookSettingsNotice();
    if (theme::Checkbox("Launch the original FarCry2.exe", &g_app.launch.originalExe, "Use this if your store or other mods expect the original executable name.")) SavePrefs();
    JackalSettings(hwnd);
    g_set.tab=0;
    if (g_set.tab == 0) {   // render quality presets, as the Dishonored VR launcher has them
        theme::Section("Render quality");
        static const struct { const char* n; const char* sub; const wchar_t* v; } q[] = { { "Performance", "75% pixels", L"0.87" }, { "Balanced", "100% pixels", L"1.0" }, { "Quality", "120% pixels", L"1.1" }, { "Ultra", "150% pixels", L"1.22" } };
        float w = (ImGui::GetContentRegionAvail().x - 3 * ImGui::GetStyle().ItemSpacing.x) / 4;
        for (int k = 0; k < 4; ++k) {
            if (k) ImGui::SameLine();
            bool sel = std::abs(_wtof(g_set.draft[0].c_str()) - _wtof(q[k].v)) < 0.005;
            if (sel) { ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.80f, 0.66f, 0.44f, 1)); ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.14f, 0.10f, 0.07f, 1)); ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.86f, 0.72f, 0.50f, 1)); }
            char lbl[64]; snprintf(lbl, sizeof lbl, "%s\n%s", q[k].n, q[k].sub);
            if (ImGui::Button(lbl, ImVec2(w, ImGui::GetFrameHeight() * 2.0f))) g_set.draft[0] = q[k].v;
            if (sel) ImGui::PopStyleColor(3);
        }
    }
    const char* cur = nullptr;
    for (int i = 0; i < kNumSettings; ++i) {
        if (kSettings[i].tab != g_set.tab) continue;
        if (!cur || strcmp(cur, kSettings[i].section)) { cur = kSettings[i].section; if (strcmp(cur, "Picture")) theme::Section(cur); }
        SettingRow(i);
    }
    ImGui::Dummy(ImVec2(1, 6));
    if (theme::Button("Reset startup settings")) for (int i = 0; i < kNumSettings; ++i) if (kSettings[i].tab == g_set.tab) g_set.draft[i] = Widen(kSettings[i].def);
    ImGui::SameLine(); if (theme::Button("Open fc2vr.ini")) ShellExecuteW(nullptr, L"open", IniPath(g_app.game).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    if(theme::Button("Re-enable OpenXR add-ons"))ResetLayers(g_app.game);
    ImGui::SameLine(); theme::Wrapped("Advanced recovery: edit fc2vr.ini.", theme::Faded());
}
static void PageOptionalDraw() {
    theme::PageHeader("Bonus content", "Unlocks apply on the next launch.");
    if (!g_app.state.iniExists) { theme::Wrapped("Install the VR mod first (Overview).", theme::Faded()); return; }
    if (DrawV234(g_v234Game, (int)(sizeof g_v234Game / sizeof g_v234Game[0]))) {
        g_app.notice="Saved. Applies next launch.";g_app.noticeCol=theme::Good();
    }
}
static void PageBindingsDraw() {
    std::wstring snap = g_app.state.iniExists ? IniGet(g_app.game, L"SnapTurn", L"0") : L"0";
    char turn[96]; int deg = _wtoi(snap.c_str());
    if (deg > 0) snprintf(turn, sizeof turn, "Turn (snap %d degrees).", deg); else snprintf(turn, sizeof turn, "Turn (smooth).");
    page::Bindings(g_scale, turn, IniGet(g_app.game,L"MotionSteering",L"1")!=L"0",
        IniGet(g_app.game,L"DrivingHandbrakeOnA",L"1")!=L"0",IniGet(g_app.game,L"ArmSwingSprint",L"1")!=L"0",
        IniGet(g_app.game,L"LeftHanded",L"0")!=L"0");
}
static void PageCheatsDraw() {
    theme::PageHeader("Launch cheats", "Shared with VR Settings > Gameplay modifiers. Use that menu while playing.");
    theme::Section("Cheats");
    LaunchOptions& o = g_app.launch; bool c = false;
    const auto before=o;
    ImGui::BeginDisabled(g_app.running);
    c |= theme::Checkbox("God Mode", &o.godMode, "Protects your health from damage during normal gameplay.");
    c |= theme::Checkbox("Unlimited Ammo", &o.unlimitedAmmo, "Keeps the equipped weapon loaded without reloading.");
    c |= theme::Checkbox("No Gun Jam", &o.noJam, "Prevents jams even on worn pickups and stops further weapon wear.");
    c |= theme::Checkbox("Unlock All Weapons", &o.allWeapons, "Makes all weapons available for purchase at the gun shop in either act.");
    c |= theme::Checkbox("Unlimited Diamonds", &o.unlimitedDiamonds, "Refills your wallet to 99 diamonds. Higher balances are kept.");
    ImGui::EndDisabled();
    if(c && g_app.game.valid && g_app.state.iniExists) {
        std::vector<std::pair<std::string,std::string>> edits;
        for(auto item:sharedCheats)if(o.*item.field!=before.*item.field)
            edits.emplace_back(Narrow(item.key),o.*item.field?"1":"0");
        if(!edits.empty() && !SaveIniSettings(g_app.game,edits,g_app.notice)){
            o=before;c=false;g_app.noticeCol=theme::Bad();
        }
    }
    theme::Section("Startup");
    c |= theme::Checkbox("Skip intro movies", &o.skipIntro, "Go straight to the main menu.");
    if (c) SavePrefs();
}
static void PageHelpDraw() {
    theme::PageHeader("Help & about", nullptr);
    theme::Section("Need help?");
    theme::Wrapped("For a game report, turn on Record diagnostic logs in Startup settings, apply it and reproduce the issue. Then choose Collect logs. It gathers the mod's logs, settings and a short system summary (Windows, CPU, GPU, VR runtime) into one zip on your desktop. Nothing is uploaded.", theme::Faded());
    if (theme::Button("Collect logs", true)) {
        std::string err; std::wstring z = CollectLogs(g_app.game, err);
        if (!z.empty()) { g_app.notice = "Saved to your desktop: " + Narrow(z.substr(z.find_last_of(L'\\') + 1)); g_app.noticeCol = theme::Good(); std::wstring arg = L"/select,\"" + z + L"\""; ShellExecuteW(nullptr, L"open", L"explorer.exe", arg.c_str(), nullptr, SW_SHOWNORMAL); }
        else { g_app.notice = err; g_app.noticeCol = theme::Bad(); }
    }
    ImGui::SameLine();
    if (theme::Button("Open launcher log")) { std::wstring p = PrefsDir() + L"\\launcher.log"; ShellExecuteW(nullptr, L"open", p.c_str(), nullptr, nullptr, SW_SHOWNORMAL); }
    theme::Section("Credits");
    theme::Wrapped("Jackal Fix (MIT) by Joshhhuaaa and TGP482. Credits include Boggalog, scubrah, FoxAhead, ThirteenAG and miru. The plugin uses safetyhook and Zydis.",theme::Faded());
    ImGui::PushFont(theme::g_fonts.head); ImGui::TextUnformatted("Far Cry VR Mod by " FC2VR_AUTHORS); ImGui::PopFont();
    ImGui::Text("Version %s", kModVersion);
    ImGui::Dummy(ImVec2(1, 6));
    theme::Wrapped("Launcher design modelled on the Dishonored VR launcher by Pizza Parker (github.com/VR-Stereo-Hub/Dishonored-VR), used with his permission. Dishonored VR was originally created by GingasVR. This is a separate implementation for Far Cry 2.", theme::Faded());
    theme::Wrapped("Dear ImGui by Omar Cornut (MIT licence). OpenXR loader by the Khronos Group (Apache 2.0). NVIDIA DLSS (NVIDIA RTX SDK licence).", theme::Faded());
    theme::Wrapped("Far Cry is a trademark of Ubisoft Entertainment. This is an unofficial fan mod, not affiliated with or endorsed by Ubisoft.", theme::Faded());
}

static void DrawUI(HWND hwnd) {
    ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->Pos); ImGui::SetNextWindowSize(vp->Size);
    ImGui::Begin("##root", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollbar);
    theme::Backdrop();
    float footerH = 64 * g_scale, sideW = 190 * g_scale;
    float bodyH = ImGui::GetContentRegionAvail().y - footerH;
    // sidebar
    ImGui::BeginChild("##side", ImVec2(sideW, bodyH), 0, ImGuiWindowFlags_NoScrollbar);
    ImGui::PushFont(theme::g_fonts.page);
    ImGui::TextUnformatted("Far Cry 2");
    ImGui::PopFont();
    ImGui::PushFont(theme::g_fonts.small);
    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(theme::Ochre()), "VR %s", kModVersion);
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(1, 12 * g_scale));
    static const char* names[] = { "Overview", "Startup settings", "Bonus content", "Controls guide", "Launch cheats", "Help & about" };
    for (int i = 0; i < 6; ++i) if (theme::SidebarButton(names[i], g_app.page == i)) { g_app.page = (Page)i; g_app.notice.clear(); }
    // status under the navigation
    ImGui::SetCursorPosY(bodyH - ImGui::GetTextLineHeightWithSpacing() * 3.3f);
    ImGui::PushFont(theme::g_fonts.small); ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(theme::Faded()));
    if (g_app.game.valid) { ImGui::Text("Far Cry 2 - %s", StoreName(g_app.game.store)); ImGui::TextUnformatted(g_app.state.installed ? "VR installed" : "VR not installed"); ImGui::TextUnformatted(g_app.running ? "Game running" : "Settings apply at launch"); }
    else ImGui::TextUnformatted("Game not found");
    ImGui::PopStyleColor(); ImGui::PopFont();
    ImGui::EndChild();
    ImGui::SameLine();
    { ImVec2 c = ImGui::GetCursorScreenPos(); ImGui::GetWindowDrawList()->AddLine(ImVec2(c.x, c.y + 6), ImVec2(c.x, c.y + bodyH - 6), IM_COL32(150, 110, 60, 120), 1.5f * g_scale); ImGui::Dummy(ImVec2(14 * g_scale, 1)); ImGui::SameLine(); }
    // page (darkened panel for legibility over the backdrop)
    ImVec2 pc = ImGui::GetCursorScreenPos(); float pw = ImGui::GetContentRegionAvail().x;
    ImGui::GetWindowDrawList()->AddRectFilled(pc, ImVec2(pc.x + pw, pc.y + bodyH), IM_COL32(16, 11, 8, 150), 4 * g_scale);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(20 * g_scale, 14 * g_scale));
    ImGui::BeginChild("##page", ImVec2(pw, bodyH), ImGuiChildFlags_AlwaysUseWindowPadding);
    if (g_app.busy) { theme::PageHeader("Please wait", nullptr); ImGui::TextUnformatted(g_app.busyText.c_str()); float t = (float)ImGui::GetTime(); ImVec2 c = ImGui::GetCursorScreenPos(); float r = 12 * g_scale; ImGui::GetWindowDrawList()->PathArcTo(ImVec2(c.x + r, c.y + r + 6), r, t * 5, t * 5 + 4.2f, 24); ImGui::GetWindowDrawList()->PathStroke(theme::Ochre(), 0, 3 * g_scale); g_framesPending = 2; }
    else switch (g_app.page) {
        case PageOverview:
            if (g_banner)
                theme::ArtworkBanner(static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(g_banner.Get())),
                    g_bannerAspect, bodyH * 0.54f);
            PageOverviewDraw(hwnd);
            break;
        case PageSettings: PageSettingsDraw(hwnd); break;
        case PageOptional: PageOptionalDraw(); break;
        case PageBindings: PageBindingsDraw(); break;
        case PageCheats: PageCheatsDraw(); break;
        case PageHelp: PageHelpDraw(); break;
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
    // footer: notice on the left, Close and Play on the right
    ImGui::Dummy(ImVec2(1, 8 * g_scale));
    float bw = 130 * g_scale, by = ImGui::GetCursorPosY();
    if (!g_app.notice.empty()) { ImGui::SetCursorPosY(by + 8 * g_scale); ImGui::PushTextWrapPos(ImGui::GetContentRegionAvail().x - bw * 2 - 40 * g_scale); theme::Wrapped(g_app.notice.c_str(), g_app.noticeCol ? g_app.noticeCol : theme::Faded()); ImGui::PopTextWrapPos(); }
    float right = ImGui::GetWindowContentRegionMax().x;
    ImGui::SetCursorPos(ImVec2(right - bw * 2 - 10 * g_scale, by));
    bool dirty = SettingsDirty();
    if (dirty) {
        ImGui::SetCursorPos(ImVec2(right - bw * 3.4f - 20 * g_scale, by));
        if (theme::Button("Apply settings", false, true, bw * 1.4f)) ApplySettings();
        ImGui::SameLine();
        if (g_app.notice.empty()) { g_app.notice = "Unsaved settings. Apply before playing."; g_app.noticeCol = theme::Warn(); }
    } else if (g_app.notice == "Unsaved settings. Apply before playing.") g_app.notice.clear();
    ImGui::SetCursorPos(ImVec2(g_app.page == PageOverview ? right - bw : right - bw * 2 - 10 * g_scale, by));
    if (theme::Button("Close", false, true, bw)) PostMessageW(hwnd, WM_CLOSE, 0, 0);
    ImGui::SameLine();
    bool doPlay = false;
    // On the Overview page the big button does this; the other pages keep a small one.
    if (g_app.page != PageOverview && theme::Button(g_app.running ? "Running" : Starting() ? "Starting..." : "Play", true, g_app.game.valid && !g_app.busy && !g_app.running && !Starting(), bw)) g_app.wantPlay = true;
    if (g_app.wantPlay) { g_app.wantPlay = false; if (dirty) ImGui::OpenPopup("Unsaved settings"); else doPlay = true; }
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("Unsaved settings", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("You changed settings without applying them.");
        if (theme::Button("Apply and play", true)) { doPlay = ApplySettings(); ImGui::CloseCurrentPopup(); }
        ImGui::SameLine(); if (theme::Button("Play with saved settings")) { for (int i = 0; i < kNumSettings; ++i) g_set.draft[i] = g_set.saved[i]; doPlay = true; ImGui::CloseCurrentPopup(); }
        ImGui::SameLine(); if (theme::Button("Cancel")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    if (doPlay) g_app.playNow = true;
    ImGui::End();
}

// ---------------------------------------------------------------- window
static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wp, lp)) { g_framesPending = 3; return 1; }
    switch (msg) {
    case WM_ACTIVATEAPP: if (wp) { g_app.rtScanned = false; g_framesPending = 3; } break;
    case WM_CLOSE: if (g_app.busy) return 0; break;
    case WM_SIZE: if (wp != SIZE_MINIMIZED) { g_resizeW = LOWORD(lp); g_resizeH = HIWORD(lp); } g_framesPending = 3; return 0;
    case WM_GETMINMAXINFO: { MINMAXINFO* m = (MINMAXINFO*)lp; m->ptMinTrackSize = { (LONG)(820 * g_scale), (LONG)(600 * g_scale) }; return 0; }
    case WM_DPICHANGED: { g_scale = HIWORD(wp) / 96.0f; g_fontsDirty = true; g_framesPending = 3; RECT* r = (RECT*)lp; SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE); return 0; }
    case WM_SYSCOMMAND: if ((wp & 0xfff0) == SC_KEYMENU) return 0; break;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    if (msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST) g_framesPending = 3;
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show) {
    int argc = 0; wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    for (int i = 1; i < argc; ++i) if (!wcscmp(argv[i], L"--op")) { CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED); int r = ElevatedMain(argc, argv); LocalFree(argv); CoUninitialize(); return r; }
    const auto selection=target::Parse(argc,argv);LocalFree(argv);
    if(!selection.valid) { MessageBoxW(nullptr,L"Use --game followed by one Far Cry 2 folder.",L"Far Cry 2 VR",MB_ICONERROR);return 2; }
    if(selection.specified) {
        const DWORD count=GetFullPathNameW(selection.directory.c_str(),0,nullptr,nullptr);
        std::vector<wchar_t> path(count?count:1);
        if(count && GetFullPathNameW(selection.directory.c_str(),count,path.data(),nullptr))g_targetGame=Inspect(path.data());
        if(!g_targetGame.valid) {
            MessageBoxW(nullptr,L"This shortcut's Far Cry 2 folder is missing or invalid. No other installation was selected.",L"Far Cry 2 VR",MB_ICONERROR);return 2;
        }
        g_targetPinned=true;
    }
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const auto launchFolder = g_targetPinned ? g_targetGame.root : std::wstring{};
    if (updates::OpenUpdatedLauncher(launchFolder, show)) { CoUninitialize(); return 0; }
    if (g_targetPinned && !UseGameProfile(g_targetGame))
        g_app.notice = "Launcher preferences for this game can be kept for this session only.";
    Log("launcher %s started", kModVersion);
    const auto version = Widen(kModVersion);
    std::wstring title=L"Far Cry 2 VR " + version;
    if (g_targetPinned) title += L" - " + Widen(StoreName(g_targetGame.store));
    const auto mutex=L"Local\\FarCry2VR.Launcher." + version + (g_targetPinned ? L"." + target::ProfileId(g_targetGame.root) : L"");
    HANDLE single = CreateMutexW(nullptr, TRUE, mutex.c_str());
    if (GetLastError() == ERROR_ALREADY_EXISTS) { HWND o = FindWindowW(L"FarCry2VRLauncher",title.c_str()); if (o) { ShowWindow(o, SW_RESTORE); SetForegroundWindow(o); } if(single)CloseHandle(single);CoUninitialize();return 0; }

    WNDCLASSEXW wc{ sizeof wc }; wc.style = CS_CLASSDC; wc.lpfnWndProc = WndProc; wc.hInstance = inst; wc.lpszClassName = L"FarCry2VRLauncher";
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(IDI_APP)); wc.hIconSm = wc.hIcon; wc.hCursor = LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW);
    RegisterClassExW(&wc);
    POINT pt; GetCursorPos(&pt); HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{ sizeof mi }; GetMonitorInfoW(mon, &mi);
    UINT dpi = GetDpiForSystem(); { typedef HRESULT (WINAPI *GDFM)(HMONITOR, int, UINT*, UINT*); auto f = (GDFM)GetProcAddress(LoadLibraryW(L"shcore.dll"), "GetDpiForMonitor"); UINT y; if (f) f(mon, 0, &dpi, &y); }
    g_scale = dpi / 96.0f;
    RECT r{ 0, 0, (LONG)(1000 * g_scale), (LONG)(720 * g_scale) };
    AdjustWindowRectExForDpi(&r, WS_OVERLAPPEDWINDOW, FALSE, 0, dpi);
    int w = r.right - r.left, h = r.bottom - r.top;
    int x = mi.rcWork.left + ((mi.rcWork.right - mi.rcWork.left) - w) / 2, y = mi.rcWork.top + ((mi.rcWork.bottom - mi.rcWork.top) - h) / 2;
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, title.c_str(), WS_OVERLAPPEDWINDOW, x, y, w, h, nullptr, nullptr, inst, nullptr);
    { BOOL dark = TRUE; typedef HRESULT (WINAPI *DSWA)(HWND, DWORD, LPCVOID, DWORD); auto f = (DSWA)GetProcAddress(LoadLibraryW(L"dwmapi.dll"), "DwmSetWindowAttribute"); if (f) f(hwnd, 20, &dark, sizeof dark); }
    IMGUI_CHECKVERSION(); ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO(); io.IniFilename = nullptr; io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    if (!PrepareGraphics(hwnd)) {
        ImGui::DestroyContext();
        MessageBoxW(hwnd, L"Direct3D 11 couldn't initialize the launcher display.", L"Far Cry 2 VR", MB_ICONERROR);
        DestroyWindow(hwnd); UnregisterClassW(wc.lpszClassName, inst);
        if (single) CloseHandle(single);
        CoUninitialize();
        return 1;
    }
    ImGui_ImplWin32_Init(hwnd);
    ShowWindow(hwnd, show); UpdateWindow(hwnd);

    CheckForUpdate(); LoadPrefs(); Rescan(); g_app.running = GameRunning();
    double nextPoll = 0;
    bool done = false;
    while (!done) {
        DWORD wait = (g_framesPending > 0 || g_app.busy) && !g_graphicsRetryAt ? 16 : 1000;
        MsgWaitForMultipleObjectsEx(0, nullptr, wait, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        MSG msg; while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageW(&msg); if (msg.message == WM_QUIT) done = true; }
        if (done) break;
        if (IsIconic(hwnd)) continue;
        if (GetTickCount64() > nextPoll) { bool run = GameRunning(); if (run != g_app.running) { g_app.running = run; if (!run) { Refresh(); if (g_app.notice.rfind("Far Cry 2 is starting", 0) == 0) g_app.notice.clear(); } g_framesPending = 3; } if (g_app.startedAt) { g_framesPending = 3; if (run || !Starting()) g_app.startedAt = 0; } nextPoll = GetTickCount64() + 1000.0; }
        PollWorker(hwnd);
        if (g_framesPending <= 0 && !g_app.busy) continue;
        if (!PrepareGraphics(hwnd)) continue;
        --g_framesPending;
        ImGui_ImplDX11_NewFrame(); ImGui_ImplWin32_NewFrame(); ImGui::NewFrame();
        DrawUI(hwnd);
        ImGui::Render();
        const float clear[4] = { 0.07f, 0.05f, 0.04f, 1 };
        g_ctx->OMSetRenderTargets(1, &g_rtv, nullptr); g_ctx->ClearRenderTargetView(g_rtv, clear);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        HRESULT hr = g_swap->Present(1, 0);
        if (FAILED(hr)) RetryGraphics("present", hr);
        if (g_app.playNow) { const bool repaired = g_app.repaired; g_app.playNow = g_app.repaired = false; Play(hwnd, repaired); g_framesPending = 3; }   // outside the frame: it may ask something
    }
    ReleaseGraphics(); ImGui_ImplWin32_Shutdown(); ImGui::DestroyContext();
    DestroyWindow(hwnd); UnregisterClassW(wc.lpszClassName, inst);
    if (single) CloseHandle(single);
    CoUninitialize();
    return 0;
}
