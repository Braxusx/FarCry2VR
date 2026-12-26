"""Stage the pinned Jackal Fix sources and apply the small VR build overlay."""
from pathlib import Path
import re
import shutil
import sys

repo = Path(__file__).resolve().parents[1]
vendor = repo / "third_party" / "FC2-JackalFix"
stage = Path(sys.argv[1]).resolve()
if stage == vendor.resolve() or stage.exists():
    raise SystemExit(f"Choose a new build directory: {stage}")
shutil.copytree(vendor, stage, ignore=shutil.ignore_patterns(".git"))
source = stage / "source"

omit = """display/borderless display/internalres display/fov display/maxfps
ui/settingspanel ui/hudfixes ui/menucursor gameplay/hudfadeout gameplay/hitindicator
input/controllerprompts input/custombinds input/gamepads input/inputdevice input/inputtoggles
input/keylabels input/looksensitivity input/mousespeed input/vibration
system/affinity system/focuspause system/largeaddressaware core/updatecheck core/framecapture
graphics/consolegamma graphics/rimlighting graphics/smaa graphics/shadowresolution content/jackaltapes content/bonuscontent""".split()

def edit(relative, fn):
    path = stage / relative
    before = path.read_text(encoding="utf-8-sig")
    after = fn(before)
    if before == after:
        raise ValueError(f"No change in {relative}")
    path.write_text(after, encoding="utf-8")

def replace(old, new):
    def transform(text):
        if text.count(old) != 1:
            raise ValueError(f"Expected a single match: {old[:120]}")
        return text.replace(old, new, 1)
    return transform

def strip_lines(text, snippets):
    for item in snippets:
        if item not in text:
            raise ValueError(item)
    return "".join(line for line in text.splitlines(keepends=True)
                   if not any(item in line for item in snippets))

for relative in omit:
    (source / (relative + ".ixx")).unlink()
for module, body in {
    "borderless": """
        export HWND JackalFixGameWindow() { return GetActiveWindow(); }
        """,
    "custombinds": """
        export bool IsBindJustCaptured() { return false; }
        """,
    "inputdevice": """
        export struct PadState { uint16_t nButtons; int16_t sThumbLX, sThumbLY; };
        export const PadState& GetPadState() { static constexpr PadState state{}; return state; }
        export bool IsPadActiveDevice() { return false; }
        export float PadThumbAxis(int16_t v) { return static_cast<float>(v)/32768.0f; }
        export void ForgetHeldRightButton() {}
        """,
    "shadowresolution": """
        static std::atomic<uint32_t> size{2048};
        export uint32_t JackalFixSunCascadeSize() { return size.load(); }
        export void SetVRCascadeSize(uint32_t value) { if (value >= 256 && value <= 2730) size.store(value); }
        """,
}.items():
    (source / f"vr_{module}.ixx").write_text(
        f"module;\n#include <Windows.h>\n#include <cstdint>\n#include <atomic>\nexport module {module};\n" + body,
        encoding="utf-8")

def project(text):
    text = text[:text.index('project "FC2JackalFix"')] + """
project "FC2JackalFix"
   targetname "FC2JackalFixVR"
   defines { "JACKALFIX_VR=1" }
"""
    text = re.sub(r'   files \{\n      "external/imgui/imgui.cpp",.*?\n   \}', "", text, flags=re.S)
    start = text.index("   -- SDL3 built static")
    end = text.index('   links { "winmm" }', start)
    text = text[:start] + text[end:]
    return text
edit("premake5.lua", project)
edit("source/resources/Versioninfo.rc", lambda t: "".join(
    line for line in t.splitlines(keepends=True) if "external" not in line or "smaa" not in line.lower()))

def entry(text):
    text = strip_lines(text, ["import " + Path(module).name + ";" for module in omit
                             if "import " + Path(module).name + ";" in text])
    text = text.replace("import glider;", "import glider;\nimport defencereversal;\nimport cinematichud;")
    return text[:text.index('extern "C"')] + """
import shadowresolution;

extern "C" __declspec(dllexport) BOOL __cdecl FC2JackalFixVR_InitializeWithOptions(
    unsigned cascade, BOOL useNpcFix, void (__cdecl* shaderHook)(void**), const void* optionsSite)
{
    if (!GetModuleHandleW(L"Dunia.dll"))
        return FALSE;
    static std::once_flag init;
    std::call_once(init, [=]() {
        SetVRCascadeSize(cascade);
        SetVRShaderCreationHook(shaderHook);
        SetVROptionsHost(optionsSite);
        SetVRNpcFix(useNpcFix != FALSE);
        Init();
        InitDunia();
    });
    return TRUE;
}

BOOL APIENTRY DllMain(HMODULE, DWORD, LPVOID)
{
    return TRUE;
}
"""
edit("source/dllmain.cpp", entry)

def saturation_vr(text):
    text = replace("import settings;", "import settings;\nimport logging;")(text)
    text = replace("static std::atomic<float> fSaturation{ 0.5f };", """static std::atomic<float> fSaturation{ 0.5f };
using ColorFilterQuery = BOOL (__cdecl*)();
static std::atomic<ColorFilterQuery> colorFilterQuery{ nullptr };
using ColorFilterTrace = void (__cdecl*)(BOOL, float, float, float);
static std::atomic<ColorFilterTrace> colorFilterTrace{ nullptr };

extern "C" __declspec(dllexport) float __cdecl FC2JackalFixVR_GetSaturation()
{
    return fSaturation.load(std::memory_order_relaxed);
}

extern "C" __declspec(dllexport) void __cdecl FC2JackalFixVR_SetColorFilterQuery(ColorFilterQuery query)
{
    colorFilterQuery.store(query, std::memory_order_release);
}

extern "C" __declspec(dllexport) void __cdecl FC2JackalFixVR_SetColorFilterTrace(ColorFilterTrace trace)
{
    colorFilterTrace.store(trace, std::memory_order_release);
}""")(text)
    text = replace(
        "            if (!pBloom)\n                return;",
        '            if (!pBloom)\n            {\n                LogWarn("Colour trace: adaptive bloom signature missing");\n                return;\n            }')(text)
    text = replace(
        "                *reinterpret_cast<float*>(pSettings + nSettingsSaturation) = fSaturation.load(std::memory_order_relaxed);",
        """                const auto query = colorFilterQuery.load(std::memory_order_acquire);
                const BOOL overrideActive = query ? query() : FALSE;
                const float saved = fSaturation.load(std::memory_order_relaxed);
                const float effective = overrideActive ? 1.0f : saved;
                auto& saturation = *reinterpret_cast<float*>(pSettings + nSettingsSaturation);
                if (const auto trace = colorFilterTrace.load(std::memory_order_acquire))
                    trace(overrideActive, saturation, saved, effective);
                saturation = effective;""")(text)
    text = replace("            BindFloat(fSaturation, PREF_SATURATION);",
                   '            LogInfo("Colour trace: adaptive bloom hook installed={}", static_cast<bool>(SaturationHook));')(text)
    return replace("            // Adaptive bloom pass prologue;",
                   "            BindFloat(fSaturation, PREF_SATURATION);\n\n"
                   "            // Adaptive bloom pass prologue;")(text)

edit("source/graphics/saturation.ixx", saturation_vr)

def utilisation(text):
    start = text.index("            // CJobScheduler asking")
    end = text.index("            // Dequeue retry loop.", start)
    text = text[:start] + '            LogInfo("Utilisation: thread count and frame queue owned by VR");\n\n' + text[end:]
    start = text.index("            // Fence ring size check;")
    end = text.index("            // Limiter busy wait.", start)
    text = text[:start] + text[end:]
    return strip_lines(text, ["JackalFix::onFrameEndDX10Event() += [](void* pDevice, void*) { ApplyFrameLatencyDX10(pDevice); };"])
edit("source/system/utilisation.ixx", lambda t: utilisation(t.replace("import settings;", "import settings;\nimport logging;")))

def fps(text):
    text = text.replace("import settings;", "import settings;\nimport logging;")
    if "import logging;" not in text:
        text = text.replace("import dunia;", "import dunia;\nimport logging;")
    text = text.replace("class FpsFixes", """static bool vrNpcFix = true;
export void SetVRNpcFix(bool value) { vrNpcFix = value; }
extern "C" __declspec(dllexport) BOOL __cdecl FC2JackalFixVR_NpcFix()
{
    return static_cast<bool>(CheckSupportHook);
}

class FpsFixes""")
    text = text.replace("                CheckSupportHook = safetyhook::create_inline(p, CheckSupport);",
        '                if (vrNpcFix) CheckSupportHook = safetyhook::create_inline(p, CheckSupport);\n'
        '            LogInfo("FPS fixes: NPC support hook installed={}", static_cast<bool>(CheckSupportHook));')
    return text
edit("source/fixes/fpsfixes.ixx", fps)

def shadow(text):
    text = replace("import shadowresolution;", "import shadowresolution;\nimport volumetrics;")(text)
    position = text.index("static void DeviceCreated(SafetyHookContext& regs)")
    text = text[:position] + """static void (__cdecl* VRShaderCreationHook)(void**);
export void SetVRShaderCreationHook(void (__cdecl* hook)(void**)) { VRShaderCreationHook = hook; }

""" + text[position:]
    dx10, dx9 = text.split("// Direct3D 9\n", 1)
    dx10 = replace("    CreatePixelShaderHook = safetyhook::create_inline(ppVTable[nCreatePixelShaderSlot], CreatePixelShader);\n    bHooked = true;",
        "    SetVRVolumetricDX10();\n    if (VRShaderCreationHook) VRShaderCreationHook(ppVTable);\n    bHooked = true;")(dx10)
    text = dx10 + "// Direct3D 9\n" + dx9
    end = text.index("// Direct3D 9\n")
    text = text[:end] + """extern "C" __declspec(dllexport) SIZE_T __cdecl FC2JackalFixVR_ShadowReceiver(
    const void* code, SIZE_T length, void* output, SIZE_T capacity)
{
    if (!output || !capacity) return 0;
    std::vector<uint8_t> rewritten;
    if (!RewriteKernel(code, length, rewritten) || rewritten.size() > capacity) return 0;
    std::memcpy(output, rewritten.data(), rewritten.size());
    return rewritten.size();
}

""" + text[end:]
    return text
edit("source/graphics/shadowfilter.ixx", shadow)

def menu(text):
    text = re.sub(r'    Enumeration\(L"Shadow Resolution".*?ShadowResolutionValues, ShadowResolutionLabels\),\n', "", text, flags=re.S)
    text = re.sub(r'    Range  \(L"Mouse Look Sensitivity".*?L"%\.1f"\),\n', "", text, flags=re.S)
    text = replace('    { PREF_RIMLIGHTING,             1   },\n', '')(text)
    return strip_lines(text, ['Boolean(L"SMAA"', 'Boolean(L"Console Gamma"', 'Boolean(L"Rim Lighting"', 'Boolean(L"Mouse Speed Cap"',
        'BooleanFloat(L"Sprint Turn Modifier"', 'Boolean(L"Aim Toggle"', 'Boolean(L"Sprint Toggle"',
        'Boolean(L"Hit Indicators"', 'Boolean(L"Custom Binds"', 'Enumeration(L"HUD Fade Out"',
        'Enumeration(L"HUD Offsets"', 'Enumeration(L"CPU Affinity"', 'Boolean    (L"Large Address Aware"',
        'Boolean    (L"Pause On Focus Loss"', 'JACKALFIX_SECTION(L"Display"', 'JACKALFIX_SECTION(L"Field of View"',
        'JACKALFIX_SECTION(L"Content Unlocks"', 'JACKALFIX_SECTION(L"Controller"', 'JACKALFIX_SECTION(L"Debug"'])
edit("source/ui/jackalfixmenu.ixx", menu)

def share_options(text):
    text = replace("import settings;","import settings;\nimport logging;")(text)
    text = replace(
        "static SafetyHookInline BuildEntriesHook{};",
        """static const void* OptionsHostSite;
export void SetVROptionsHost(const void* site) { OptionsHostSite = site; }

static SafetyHookInline BuildEntriesHook{};""")(text)
    text = replace(
        """static void __fastcall BuildEntries(void* pPage, void* pEdx)
{
    // After the original, so our row lands below Controls.
    BuildEntriesHook.fastcall(pPage, pEdx);

    // The row goes in either way; a missing page adds it greyed rather than skipping it.""",
        """static void AppendJackalFixEntry(void* pPage)
{
    // The row goes in either way; a missing page adds it greyed rather than skipping it.""")(text)
    text = replace(
        '    AddEntry(pPage, nullptr, L"Jackal Fix Options", pDelegate != nullptr, pDelegate);\n}',
        """    AddEntry(pPage, nullptr, L"Jackal Fix Options", pDelegate != nullptr, pDelegate);
    static bool logged = false;
    if (!logged || !pDelegate)
        LogInfo("Jackal Fix menu: Options row added; page bound={}", pDelegate != nullptr);
    logged = true;
}

extern "C" __declspec(dllexport) void __cdecl FC2JackalFixVR_AppendOptions(void* pPage)
{
    if (OptionsHostSite && pPage && PageCreatorHook)
        AppendJackalFixEntry(pPage);
}

static void __fastcall BuildEntries(void* pPage, void* pEdx)
{
    BuildEntriesHook.fastcall(pPage, pEdx);
    if (PageCreatorHook)
        AppendJackalFixEntry(pPage);
}""")(text)
    text = replace(
        """            auto buildPattern = dunia_pattern("83 EC 40 53 55 56 57 33 DB 53 6A 7C 8B F1 E8 ? ? ? ? 8B F8 83 C4 08 3B FB 74 23");
            if (buildPattern.empty())
                return;""",
        """            if (OptionsHostSite)
            {
                // The VR hook validated and replaced the first seven bytes. Match the
                // remaining stock instructions at that specific entry, since the tail recurs.
                auto tails = dunia_pattern("33 DB 53 6A 7C 8B F1 E8 ? ? ? ? 8B F8 83 C4 08 3B FB 74 23");
                for (size_t i = 0; i < tails.size(); ++i)
                    if (auto pEntry = tails.get(i).get<uint8_t>(-7); pEntry == OptionsHostSite)
                    {
                        pBuildEntries = pEntry;
                        break;
                    }
            }
            else
                pBuildEntries = static_cast<uint8_t*>(dunia_find(
                    "83 EC 40 53 55 56 57 33 DB 53 6A 7C 8B F1 E8 ? ? ? ? 8B F8 83 C4 08 3B FB 74 23"));

            if (!pBuildEntries)
            {
                LogInfo("Jackal Fix menu: Options builder signature did not match");
                return;
            }""")(text)
    text = replace("            pBuildEntries    = buildPattern.get_first<uint8_t>();\n", "")(text)
    text = replace("            BuildEntriesHook = safetyhook::create_inline(pBuildEntries, BuildEntries);\n\n", "")(text)
    text = replace(
        """            if (!ResolveCreator())
                return;

            PageCreatorHook = safetyhook::create_inline(pPageCreator, CreateGamePage);""",
        """            if (!ResolveCreator())
            {
                LogInfo("Jackal Fix menu: game Options page creator did not resolve");
                return;
            }

            PageCreatorHook = safetyhook::create_inline(pPageCreator, CreateGamePage);
            if (PageCreatorHook && !OptionsHostSite)
                BuildEntriesHook = safetyhook::create_inline(pBuildEntries, BuildEntries);
            LogInfo("Jackal Fix menu: page hook={}; reader hook={}; Options path={}",
                static_cast<bool>(PageCreatorHook), static_cast<bool>(ReaderReadHook),
                OptionsHostSite ? "shared with VR Settings" : BuildEntriesHook ? "standalone" : "unavailable");""")(text)
    for expr, label in (("rowPattern.empty()", "value row"),
                        ("multiPattern.empty()", "choice row"),
                        ("PageCreators.empty()", "page constructors")):
        text = replace(f"            if ({expr})\n                return;",
                       f'            if ({expr})\n            {{\n                LogInfo("Jackal Fix menu: {label} signature did not match");\n                return;\n            }}')(text)
    return text

edit("source/ui/jackalfixmenu.ixx", share_options)
for settings_file in ("source/core/settings.ixx", "source/ui/jackalfixmenu.ixx"):
    edit(settings_file, lambda t: t.replace('CIniReader iniReader("");',
        'CIniReader iniReader(GetThisModulePath() / L"FC2JackalFix.ini");'))
edit("source/core/logging.ixx", replace(
    'std::filesystem::path(asiPath).replace_extension(".ini").string()',
    '(GetThisModulePath() / L"FC2JackalFix.ini").string()'))

def defaults(text):
    for key, old, new in [("SprintAimBlur",1,0),("BeyondUltraGeometry",4,0),("BeyondUltraTerrain",3,0),("BeyondUltraShadows",1,0)]:
        text = replace(f'"{key}", {old},', f'"{key}", {new},')(text)
    return text
edit("source/core/settings.ixx", defaults)

def ini(text):
    for key, value in {"BeyondUltraGeometry":0,"BeyondUltraTerrain":0,"BeyondUltraShadows":0,"SprintAimBlur":0}.items():
        text, count = re.subn(rf"(?m)^({key}\s*=\s*)\d+", rf"\g<1>{value}", text)
        if count != 1:
            raise ValueError(key)
    return text
edit("data/bin/plugins/FC2JackalFix.ini", ini)

def volumetrics_vr(text):
    text = replace("import settings;", "import settings;\nimport logging;")(text)
    text = replace(
        "static uintptr_t nEnvironment = 0;",
        """static uintptr_t nEnvironment = 0;

export void SetVRVolumetricDX10()
{
    eRenderer = Renderer::DX10;
    LogInfo("Volumetrics: Direct3D 10 device confirmed by VR hook");
}

// Each blocked stage is reported once per session, even if one eye retries it.
void LogVolumetricStage(unsigned stage, const char* detail)
{
    static unsigned seen = 0;
    const unsigned bit = 1u << stage;
    if (!(seen & bit))
    {
        seen |= bit;
        LogInfo("Volumetrics: {}", detail);
    }
}""")(text)
    text = replace("    if (!pDevice || !Readable(nProvider, nProviderSize))\n        return;",
        """    if (!pDevice || !Readable(nProvider, nProviderSize))
    {
        if (bClouds) LogVolumetricStage(0, pDevice ? "viewport provider unavailable" : "renderer unavailable");
        nEnvironment = 0;
        return;
    }""")(text)
    text = replace(
        "    if (!nSceneTarget || !nDepthTexture || !pDevice->Begin(nSceneTarget, nDepthTexture))\n        return;",
        """    if (!nSceneTarget || !nDepthTexture || !pDevice->Begin(nSceneTarget, nDepthTexture))
    {
        if (bClouds) LogVolumetricStage(1, "scene device or depth setup failed");
        nEnvironment = 0;
        return;
    }""")(text)
    text = replace(
        "            RunVolumetricClouds(*pDevice, constants, nEnvironment);",
        """        {
            switch (RunVolumetricClouds(*pDevice, constants, nEnvironment))
            {
            case VRCloudResult::NoisePending: LogVolumetricStage(2, "cloud noise preparation pending"); break;
            case VRCloudResult::EnvironmentMissing: LogVolumetricStage(3, "sky environment missing"); break;
            case VRCloudResult::ClearWeather: LogVolumetricStage(4, "stock weather reports zero cloud coverage"); break;
            case VRCloudResult::TargetsUnavailable: LogVolumetricStage(5, "cloud targets or noise upload unavailable"); break;
            case VRCloudResult::Submitted: LogVolumetricStage(6, "cloud march and composite submitted"); break;
            }
        }""")(text)
    text = replace(
        "    }\n\n    pDevice->End();\n}",
        """    }
    else if (bClouds)
        LogVolumetricStage(7, "camera constants unavailable");

    nEnvironment = 0;
    pDevice->End();
}""")(text)
    text = replace(
        "            if (!pSkyEnvironment || !pGameplayBlended || !pResolveBlended)\n                return;",
        """            if (!pSkyEnvironment || !pGameplayBlended || !pResolveBlended)
            {
                LogWarn("Volumetrics: signatures sky={} gameplay={} resolve={}",
                        pSkyEnvironment != nullptr, pGameplayBlended != nullptr, pResolveBlended != nullptr);
                return;
            }""")(text)
    text = replace(
        "            // BlendedAfterWater just run",
        """            LogInfo("Volumetrics: scene hooks sky={} gameplay={} resolve={}",
                    static_cast<bool>(SkyEnvironmentHook), static_cast<bool>(GameplayBlendedHook),
                    static_cast<bool>(ResolveBlendedHook));

            // BlendedAfterWater just run""")(text)
    return text

edit("source/graphics/volumetrics.ixx", volumetrics_vr)

def clouds_vr(text):
    text = replace(
        "export void RunVolumetricClouds(VolumetricDevice& device, VolConstants constants, uintptr_t nEnvironment)",
        """export enum class VRCloudResult { NoisePending, EnvironmentMissing, ClearWeather, TargetsUnavailable, Submitted };

export VRCloudResult RunVolumetricClouds(VolumetricDevice& device, VolConstants constants, uintptr_t nEnvironment)""")(text)
    text = replace(
        """    if (!bNoiseReady || !Readable(nEnvironment, nEnvironmentSize) || Coverage(nEnvironment) <= 0.0f)
    {
        History.bValid = false;
        return;
    }""",
        """    if (!bNoiseReady)
        return VRCloudResult::NoisePending;
    if (!Readable(nEnvironment, nEnvironmentSize))
        return VRCloudResult::EnvironmentMissing;
    if (Coverage(nEnvironment) <= 0.0f)
        return VRCloudResult::ClearWeather;""")(text)
    start = text.index("    const auto scene = device.SceneSize();")
    end = text.index("\nclass VolumetricClouds", start)
    text = text[:start] + """    const auto scene = device.SceneSize();
    if (!device.EnsureNoise(vNoise, nNoiseSide) || !device.EnsureTarget(VolTexture::CloudsA, scene))
        return VRCloudResult::TargetsUnavailable;

    UpdateDrift(CloudSeconds());
    // A single history shared between eyes smears as the view alternates. The
    // diagnostic uses a fixed sample phase and reads no previous eye image.
    ApplyCloudConstants(constants, nEnvironment, scene, false);
    device.Draw({ VolShader::CloudMarch, VolTexture::None, VolTexture::CloudsA, VolBlend::Replace }, constants);
    device.Draw({ VolShader::CloudComposite, VolTexture::CloudsA, VolTexture::None, VolBlend::Over }, constants);
    return VRCloudResult::Submitted;
}
""" + text[end:]
    start = text.index("            // FUN_103DC3C0, the cloud layer's parameter fill and draw.")
    end = text.index("            // The weather manager", start)
    text = text[:start] + """            // Keep the stock sky layer while validating the volumetric pass in VR.
""" + text[end:]
    start = text.index("            auto* pJump = pCloudLayer + nLayersOffJump;")
    end = text.index("            BindBool", start)
    return text[:start] + text[end:]

edit("source/graphics/volumetricclouds.ixx", clouds_vr)

def volumetric_compiler_vr(text):
    text = replace("import volumetricshaders;", "import volumetricshaders;\nimport logging;")(text)
    return replace("    SafeRelease(pErrors);\n    SafeRelease(pCode);",
        """    if (FAILED(hr))
        LogWarn("Volumetrics: shader {} {} failed (0x{:08X}){}", szEntry, szProfile,
                static_cast<uint32_t>(hr), pErrors ? static_cast<const char*>(pErrors->GetBufferPointer()) : "");

    SafeRelease(pErrors);
    SafeRelease(pCode);""")(text)

edit("source/graphics/volumetricdevice.ixx", volumetric_compiler_vr)


def cloud_sampling(text):
    text = replace("#include <cstddef>", "#include <cstddef>\n#include <cstdint>")(text)
    text = replace(
        "// One source for both renderers.",
        """// Scene pixels per cloud sample along each axis.
export constexpr uint32_t VolCloudBlockSize = 2;

// One source for both renderers.""")(text)
    text = replace(
        "float4 g_Frame REG(16);      // frame, ray offset in the 4x4 block, history weight (0 without one)",
        "float4 g_Frame REG(16);      // cloud frame, scene pixels per cloud sample, unused, history weight")(text)
    text = replace(
        """// One ray per 4x4 block through this frame's pixel of it, blended into last frame's history seen
// through the block centre. Blocks with nothing past the layer's entry hold a below 0.""",
        """// Trace through the centre of each low-resolution cell. A partial cell at the
// scene boundary samples the centre of the pixels it actually covers.""")(text)
    text = replace(
        """    float2 block = q * 4.0;
    float3 centre = RayDir(block + 2.0);
    float farthest = 0.0;
    [unroll] for (int i = 0; i < 4; i++)
        farthest = max(farthest, SceneDepth((block + float2(i % 2, i / 2) * 2.0 + 1.0) / g_Size.xy));

    float2 v = ViewSlope((block + 2.0) / g_Size.xy);
    if (!(farthest * sqrt(1.0 + dot(v, v)) >= LayerHit(centre).x))
        return float4(0.0, 0.0, 0.0, -1.0);

    float3 dir = RayDir(block + g_Frame.yz + 0.5);
    float2 t = LayerHit(dir);
    float jitter = frac(Noise(q) + g_Frame.x * 0.618034);
    float4 cur = t.x < t.y ? March(dir, t, jitter) : float4(0.0, 0.0, 0.0, 1.0);""",
        """    float2 block = q * g_Frame.y;
    float2 extent = min(g_Frame.y, g_Size.xy - block);
    float2 centrePixel = block + 0.5 * extent;
    float3 centre = RayDir(centrePixel);
    float2 t = LayerHit(centre);
    if (t.x >= t.y)
        return float4(0.0, 0.0, 0.0, -1.0);

    float farthest = 0.0;
    [unroll] for (int i = 0; i < 4; i++)
    {
        float2 corner = float2(i % 2, i / 2);
        float2 samplePixel = block + 0.5 + corner * (extent - 1.0);
        farthest = max(farthest, SceneDepth(samplePixel / g_Size.xy));
    }

    float2 v = ViewSlope(centrePixel / g_Size.xy);
    if (!(farthest * sqrt(1.0 + dot(v, v)) >= t.x))
        return float4(0.0, 0.0, 0.0, -1.0);

    float jitter = frac(Noise(q) + g_Frame.x * 0.618034);
    float4 cur = March(centre, t, jitter);""")(text)
    text = replace(
        """    float2 q = uv * g_Size.zw - 0.5;
    float2 base = floor(q);
    float2 f = q - base;
    float4 sum = 0.0;
    float weight = 0.0;
    [unroll] for (int i = 0; i < 4; i++)
    {
        float2 o = float2(i % 2, i / 2);
        float4 c = Fetch(g_Input, (base + o + 0.5) / g_Size.zw);
        float2 bw = lerp(1.0 - f, f, o);
        float w = c.a >= 0.0 ? bw.x * bw.y + 1e-4 : 0.0;
        sum += c * w;
        weight += w;
    }
    return weight > 0.0 ? sum / weight : float4(0.0, 0.0, 0.0, 1.0);""",
        """    float2 pixel = uv * g_Size.xy;
    float2 base = floor(pixel / g_Frame.y - 0.5);
    float2 a = clamp(base, 0.0, g_Size.zw - 1.0);
    float2 b = clamp(base + 1.0, 0.0, g_Size.zw - 1.0);
    float2 beginA = a * g_Frame.y;
    float2 beginB = b * g_Frame.y;
    float2 centreA = beginA + 0.5 * min(g_Frame.y, g_Size.xy - beginA);
    float2 centreB = beginB + 0.5 * min(g_Frame.y, g_Size.xy - beginB);
    float2 f = saturate((pixel - centreA) / max(centreB - centreA, 1e-4));
    float4 sum = 0.0;
    [unroll] for (int i = 0; i < 4; i++)
    {
        float2 o = float2(i % 2, i / 2);
        float4 c = Fetch(g_Input, (lerp(a, b, o) + 0.5) / g_Size.zw);
        float2 bw = lerp(1.0 - f, f, o);
        // An empty cell contributes transparent sky. Redistributing its weight
        // stretches a neighbouring cloud across the edge of that cell.
        sum += (c.a >= 0.0 && Finite(c) ? c : float4(0.0, 0.0, 0.0, 1.0)) * bw.x * bw.y;
    }
    return sum;""")(text)
    return text

edit("source/graphics/volumetricshaders.ixx", cloud_sampling)
edit("source/graphics/volumetricdevice.ixx", replace(
    "        return { (scene.w + 3) / 4, (scene.h + 3) / 4 };",
    "        return { (scene.w + VolCloudBlockSize - 1) / VolCloudBlockSize,\n"
    "                 (scene.h + VolCloudBlockSize - 1) / VolCloudBlockSize };"))
edit("source/graphics/volumetricclouds.ixx", replace(
    """    const uint32_t nRay = Bayer[History.nFrame & 15];

    c[kRegSize][2] = float((scene.w + 3) / 4);
    c[kRegSize][3] = float((scene.h + 3) / 4);

    const float frame[4] = { float(History.nFrame & 255), float(nRay & 3), float(nRay >> 2),
                             bHistory ? fHistoryBlend : 0.0f };""",
    """    c[kRegSize][2] = float((scene.w + VolCloudBlockSize - 1) / VolCloudBlockSize);
    c[kRegSize][3] = float((scene.h + VolCloudBlockSize - 1) / VolCloudBlockSize);

    const float frame[4] = { 0.0f, float(VolCloudBlockSize), 0.0f, 0.0f };"""))


edit("source/graphics/volumetricshaders.ixx", replace(
    "    float jitter = frac(Noise(q) + g_Frame.x * 0.618034);\n    float4 cur = March(centre, t, jitter);",
    """    // A pixel-index phase can make fine stripes visible under strong backlighting.
    // A smoothly varying phase in the cloud's world coordinates matches across views.
    float2 entry = g_Eye.xy + centre.xy * t.x + g_CloudShift.xy;
    float jitter = lerp(0.3, 0.7, Noise3(float3(entry / kWeatherTile, 0.5)).r);
    float4 cur = March(centre, t, jitter);"""))

def trace_volumetric_toggles(text):
    text = replace(
        """// Each blocked stage is reported once per session, even if one eye retries it.
void LogVolumetricStage(unsigned stage, const char* detail)
{
    static unsigned seen = 0;
    const unsigned bit = 1u << stage;
    if (!(seen & bit))
    {
        seen |= bit;
        LogInfo("Volumetrics: {}", detail);
    }
}""",
        """static unsigned nLoggedStages = 0;

static void LogVolumetricStage(unsigned stage, const char* detail)
{
    const unsigned bit = 1u << stage;
    if (!(nLoggedStages & bit))
    {
        nLoggedStages |= bit;
        LogInfo("Volumetrics: {}", detail);
    }
}""")(text)
    text = replace(
        """    if (!bFog && !bClouds)
        return;

    if (!dunia_world_loaded())
        return;""",
        """    if (!dunia_world_loaded())
        return;

    static int nLastMode = -1;
    const int nMode = int(bFog) | (int(bClouds) << 1);
    if (nMode != nLastMode)
    {
        nLastMode = nMode;
        nLoggedStages = 0;
        LogInfo("Volumetrics: settings fog={} clouds={}; cloud grid={}x{}; world-space ray phase",
                bFog, bClouds, VolCloudBlockSize, VolCloudBlockSize);
    }
    if (!bFog && !bClouds)
        return;""")(text)
    text = replace(
        """static void RunFog(VolumetricDevice& device, VolConstants constants)
{
    const auto scene = device.SceneSize();
    if (!device.EnsureTarget(VolTexture::FogA, scene) || !device.EnsureTarget(VolTexture::FogB, scene))
        return;""",
        """static bool RunFog(VolumetricDevice& device, VolConstants constants)
{
    const auto scene = device.SceneSize();
    if (!device.EnsureTarget(VolTexture::FogA, scene) || !device.EnsureTarget(VolTexture::FogB, scene))
        return false;""")(text)
    text = replace(
        "    device.Draw({ VolShader::FogComposite, VolTexture::FogA, VolTexture::None, VolBlend::Over }, constants);\n}",
        "    device.Draw({ VolShader::FogComposite, VolTexture::FogA, VolTexture::None, VolBlend::Over }, constants);\n    return true;\n}")(text)
    return replace(
        """        if (bFog)
        {
            RunFog(*pDevice, constants);
            Water = { true, nSceneTarget, nDepthTexture, constants };
        }""",
        """        if (bFog)
        {
            if (RunFog(*pDevice, constants))
            {
                Water = { true, nSceneTarget, nDepthTexture, constants };
                LogVolumetricStage(8, "fog march and composite submitted");
            }
            else
                LogVolumetricStage(9, "fog targets unavailable");
        }""")(text)

edit("source/graphics/volumetrics.ixx", trace_volumetric_toggles)


def refine_cloud_integration(text):
    text = replace(
        "static const int kSteps = 40;",
        """static const int kMinCloudSteps = 40;
static const int kMaxCloudSteps = 112;
static const float kCloudStepMetres = 72.0;""")(text)
    text = replace(
        "    float ds = (t.y - t.x) / kSteps;",
        """    float span = t.y - t.x;
    int nSteps = clamp(int(ceil(span / kCloudStepMetres)), kMinCloudSteps, kMaxCloudSteps);
    float ds = span / nSteps;""")(text)
    return replace(
        """    [loop] for (int i = 0; i < kSteps && trans > 0.03; i++)
    {
        float3 c = start + dir * (t.x + (i + jitter) * ds);""",
        """    [loop] for (int i = 0; i < nSteps && trans > 0.03; i++)
    {
        // Stagger successive strata so long rays do not all sample the same
        // parallel sheets of density. The starting phase is world-relative.
        float phase = 0.10 + 0.80 * frac(jitter + float(i) * 0.61803398875);
        float3 c = start + dir * (t.x + (float(i) + phase) * ds);""")(text)

edit("source/graphics/volumetricshaders.ixx", refine_cloud_integration)

def cloud_stage_capture(text):
    text = replace("#include <array>", "#include <array>\n#include <fstream>")(text)
    text = replace("import logging;", "import logging;\nimport common;")(text)
    start = text.index("    bool bSetupFailed = false;", text.index("static DXGI_FORMAT DepthViewFormat"))
    text = text[:start] + """    bool bCaptureKeyDown = false;
    uint64_t nCloudCapture = 0;

    // Keep native texels for diagnosing stripes. Cropping the middle half in both
    // axes gives matching scene and cloud crops without writing full eye buffers.
    bool WriteCloudCapture(ID3D10Texture2D* source, const wchar_t* stage)
    {
        if (!source)
            return false;
        D3D10_TEXTURE2D_DESC desc{};
        source->GetDesc(&desc);
        uint32_t bytesPerPixel = 0;
        switch (desc.Format)
        {
        case DXGI_FORMAT_R8G8B8A8_UNORM:
        case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
        case DXGI_FORMAT_B8G8R8A8_UNORM:
        case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
        case DXGI_FORMAT_R10G10B10A2_UNORM:
        case DXGI_FORMAT_R11G11B10_FLOAT:
            bytesPerPixel = 4;
            break;
        case DXGI_FORMAT_R16G16B16A16_FLOAT:
        case DXGI_FORMAT_R16G16B16A16_UNORM:
            bytesPerPixel = 8;
            break;
        case DXGI_FORMAT_R32G32B32A32_FLOAT:
            bytesPerPixel = 16;
            break;
        default:
            return false;
        }
        if (desc.SampleDesc.Count != 1 || desc.Width < 4 || desc.Height < 4)
            return false;
        const UINT x = desc.Width / 4, y = desc.Height / 4;
        desc.Width /= 2;
        desc.Height /= 2;
        const D3D10_BOX region{x, y, 0, x + desc.Width, y + desc.Height, 1};
        desc.ArraySize = 1;
        desc.MipLevels = 1;
        desc.Usage = D3D10_USAGE_STAGING;
        desc.BindFlags = 0;
        desc.CPUAccessFlags = D3D10_CPU_ACCESS_READ;
        desc.MiscFlags = 0;

        ID3D10Texture2D* staging = nullptr;
        if (FAILED(pDevice->CreateTexture2D(&desc, nullptr, &staging)))
            return false;
        pDevice->CopySubresourceRegion(staging, 0, 0, 0, 0, source, 0, &region);
        D3D10_MAPPED_TEXTURE2D map{};
        bool written = false;
        if (SUCCEEDED(staging->Map(0, D3D10_MAP_READ, 0, &map)))
        {
            const uint32_t rowBytes = desc.Width * bytesPerPixel;
            uint32_t header[37]{};
            header[0] = 0x20534444; // DDS
            header[1] = 124;
            header[2] = 0x100F; // caps, height, width, pitch, format
            header[3] = desc.Height;
            header[4] = desc.Width;
            header[5] = rowBytes;
            header[19] = 32;
            header[20] = 4; // FourCC
            header[21] = 0x30315844; // DX10 extension
            header[27] = 0x1000; // texture
            header[32] = desc.Format;
            header[33] = D3D10_RESOURCE_DIMENSION_TEXTURE2D;
            header[35] = 1;
            const auto path = GetThisModulePath() /
                (L"cloud_" + std::to_wstring(nCloudCapture) + L"_" + stage + L".dds");
            std::ofstream file(path, std::ios::binary);
            file.write(reinterpret_cast<const char*>(header), sizeof header);
            const auto* data = static_cast<const char*>(map.pData);
            for (UINT row = 0; row < desc.Height; ++row)
                file.write(data + size_t(row) * map.RowPitch, rowBytes);
            file.close();
            written = !file.fail();
            staging->Unmap(0);
        }
        staging->Release();
        return written;
    }

    bool CaptureScene(const wchar_t* stage)
    {
        ID3D10Resource* resource = nullptr;
        ID3D10Texture2D* texture = nullptr;
        pScene->GetResource(&resource);
        if (resource)
            resource->QueryInterface(__uuidof(ID3D10Texture2D), reinterpret_cast<void**>(&texture));
        const bool written = WriteCloudCapture(texture, stage);
        SafeRelease(texture);
        SafeRelease(resource);
        return written;
    }

""" + text[start:]
    return replace(
        """        pDevice->PSSetShader(pShaders[static_cast<size_t>(draw.eShader)]);
        pDevice->Draw(3, 0);
    }""",
        """        pDevice->PSSetShader(pShaders[static_cast<size_t>(draw.eShader)]);
        if (draw.eShader == VolShader::CloudMarch)
        {
            const bool down = (GetAsyncKeyState(VK_CONTROL) & 0x8000) &&
                              (GetAsyncKeyState(VK_F6) & 0x8000);
            if (down && !bCaptureKeyDown)
            {
                DWORD process = 0;
                GetWindowThreadProcessId(GetForegroundWindow(), &process);
                if (process == GetCurrentProcessId())
                {
                    nCloudCapture = GetTickCount64();
                    LogInfo("Cloud capture {}: scene before={}", nCloudCapture, CaptureScene(L"before"));
                }
            }
            bCaptureKeyDown = down;
        }
        pDevice->Draw(3, 0);
        if (nCloudCapture && draw.eShader == VolShader::CloudComposite)
        {
            const bool rays = WriteCloudCapture(Targets[static_cast<size_t>(draw.eInput)].pTex, L"rays");
            const bool scene = CaptureScene(L"after");
            LogInfo("Cloud capture {}: ray buffer={} scene after={}", nCloudCapture, rays, scene);
            nCloudCapture = 0;
        }
    }""")(text)

edit("source/graphics/volumetricdevice.ixx", cloud_stage_capture)


def refine_cloud_lighting(text):
    text = replace(
        "float4 g_Frame REG(16);      // cloud frame, scene pixels per cloud sample, unused, history weight",
        "float4 g_Frame REG(16);      // cloud frame, pixels per sample, lighting capture mode, history weight")(text)
    text = replace(
        """// Optical depth toward the light over 30, 60, 120 and 240 m steps, cheap density.
float LightDepth(float3 c, float3 toLight, float thick, float cov)""",
        """// The original sparse endpoint quadrature is retained for same-frame comparison.
float ReferenceLightDepth(float3 c, float3 toLight, float thick, float cov)""")(text)
    text = replace(
        "// Horizon haze: low clouds take the fog colour",
        """// Integrate the same shadow length with evenly spaced midpoint samples.
float LightDepth(float3 c, float3 toLight, float thick)
{
    const int nLightSamples = 8;
    const float ds = 450.0 / nLightSamples;
    float depth = 0.0;
    [unroll] for (int i = 0; i < nLightSamples; ++i)
    {
        float3 samplePoint = c + toLight * ((float(i) + 0.5) * ds);
        float h = samplePoint.z / thick;
        if (h > 0.0 && h < 1.0)
            depth += Shape(samplePoint, h, Coverage(samplePoint.xy));
    }
    return depth * ds * kSigma;
}

// Horizon haze: low clouds take the fog colour""")(text)
    return replace(
        """        if (lit)
        {
            float depth = LightDepth(c, toLight, thick, cov);""",
        """        if (lit && g_Frame.z != 1.0)
        {
            float depth = g_Frame.z == 2.0 ? ReferenceLightDepth(c, toLight, thick, cov)
                                          : LightDepth(c, toLight, thick);""")(text)

edit("source/graphics/volumetricshaders.ixx", refine_cloud_lighting)

def capture_cloud_lighting(text):
    text = replace(
        "        if (draw.eShader == VolShader::CloudMarch)\n        {\n            const bool down",
        "        if (draw.eShader == VolShader::CloudMarch && constants.c[kRegFrame][2] == 0.0f)\n"
        "        {\n            const bool down")(text)
    return replace(
        """            const bool rays = WriteCloudCapture(Targets[static_cast<size_t>(draw.eInput)].pTex, L"rays");
            const bool scene = CaptureScene(L"after");
            LogInfo("Cloud capture {}: ray buffer={} scene after={}", nCloudCapture, rays, scene);""",
        """            auto* buffer = Targets[static_cast<size_t>(draw.eInput)].pTex;
            const bool rays = WriteCloudCapture(buffer, L"rays");
            const bool scene = CaptureScene(L"after");
            // The displayed composite has already consumed the original ray buffer.
            // Replay only into that buffer, changing illumination without changing opacity.
            VolConstants replay = constants;
            const VolDraw march{VolShader::CloudMarch, VolTexture::None, draw.eInput, VolBlend::Replace};
            replay.c[kRegFrame][2] = 1.0f;
            Draw(march, replay);
            const bool ambient = WriteCloudCapture(buffer, L"ambient");
            replay.c[kRegFrame][2] = 2.0f;
            Draw(march, replay);
            const bool reference = WriteCloudCapture(buffer, L"reference");
            LogInfo("Cloud capture {}: ray buffer={} scene after={} ambient={} reference={}",
                    nCloudCapture, rays, scene, ambient, reference);""")(text)

edit("source/graphics/volumetricdevice.ixx", capture_cloud_lighting)


def refine_cloud_density(text):
    text = replace(
        "// In scatter in rgb, transmittance in a, along the unit ray dir over [t.x, t.y].",
        """// Sample extinction before applying any lighting. Keep the original density
// function so the capture isolates how the ray integrates it.
float CloudDensity(float3 samplePosition, float thick, float detail)
{
    float h = samplePosition.z / thick;
    float coverage = Coverage(samplePosition.xy);
    float shape = coverage > 0.0 ? Shape(samplePosition, h, coverage) : 0.0;
    return shape > 0.0 ? Erode(shape, samplePosition, h, detail) : 0.0;
}

// In scatter in rgb, transmittance in a, along the unit ray dir over [t.x, t.y].""")(text)
    text = replace(
        """    int nSteps = clamp(int(ceil(span / kCloudStepMetres)), kMinCloudSteps, kMaxCloudSteps);
    float ds = span / nSteps;""",
        """    const bool singleDensitySample = g_Frame.z == 3.0;
    int nSteps = clamp(int(ceil(span / kCloudStepMetres)), kMinCloudSteps, kMaxCloudSteps);
    float ds = span / nSteps;""")(text)
    text = replace(
        """        // Stagger successive strata so long rays do not all sample the same
        // parallel sheets of density. The starting phase is world-relative.
        float phase = 0.10 + 0.80 * frac(jitter + float(i) * 0.61803398875);
        float3 c = start + dir * (t.x + (float(i) + phase) * ds);
        float hf = c.z / thick;
        float cov = Coverage(c.xy);
        float d = cov > 0.0 ? Shape(c, hf, cov) : 0.0;
        if (d <= 0.0)
            continue;
        d = Erode(d, c, hf, detail);
        if (d <= 0.0)
            continue;
        float sigma = d * kSigma;""",
        """        float phase = frac(jitter + float(i) * 0.61803398875);
        float phaseA = singleDensitySample ? 0.10 + 0.80 * phase : 0.05 + 0.40 * phase;
        float3 a = start + dir * (t.x + (float(i) + phaseA) * ds);
        float d = CloudDensity(a, thick, detail);
        float3 c = a;
        if (!singleDensitySample)
        {
            float3 b = a + dir * (0.50 * ds);
            float dB = CloudDensity(b, thick, detail);
            // Integrate both extinction samples and evaluate lighting once,
            // at the density-weighted position within this interval.
            c = lerp(a, b, dB / max(d + dB, 1e-6));
            d = 0.50 * (d + dB);
        }
        if (d <= 0.0)
            continue;
        float hf = c.z / thick;
        float sigma = d * kSigma;""")(text)
    return replace("ReferenceLightDepth(c, toLight, thick, cov)",
                   "ReferenceLightDepth(c, toLight, thick, Coverage(c.xy))")(text)

edit("source/graphics/volumetricshaders.ixx", refine_cloud_density)
edit("source/graphics/volumetricdevice.ixx", replace(
    """            LogInfo("Cloud capture {}: ray buffer={} scene after={} ambient={} reference={}",
                    nCloudCapture, rays, scene, ambient, reference);""",
    """            replay.c[kRegFrame][2] = 3.0f;
            Draw(march, replay);
            const bool oldDensity = WriteCloudCapture(buffer, L"density_reference");
            LogInfo("Cloud capture {}: ray buffer={} scene after={} ambient={} reference={} prior density={}",
                    nCloudCapture, rays, scene, ambient, reference, oldDensity);"""))


def selective_cloud_density(text):
    text = replace("float Shape(float3 c, float hf, float cov)\n{",
                   "float ShapeWithMargin(float3 c, float hf, float cov, out float margin)\n{")(text)
    text = replace(
        "    return saturate(Remap(shape, 1.0 - cov, 1.0, 0.0, 1.0)) * cov;\n}",
        """    margin = shape - (1.0 - cov);
    return saturate(Remap(shape, 1.0 - cov, 1.0, 0.0, 1.0)) * cov;
}

float Shape(float3 c, float hf, float cov)
{
    float margin;
    return ShapeWithMargin(c, hf, cov, margin);
}""")(text)
    text = replace(
        "float CloudDensity(float3 samplePosition, float thick, float detail)",
        "float CloudDensity(float3 samplePosition, float thick, float detail, out float margin)")(text)
    text = replace(
        "    float shape = coverage > 0.0 ? Shape(samplePosition, h, coverage) : 0.0;",
        """    margin = -1.0;
    if (coverage <= 0.0)
        return 0.0;
    float shape = ShapeWithMargin(samplePosition, h, coverage, margin);""")(text)
    text = replace(
        "    float trans = 1.0;\n    [loop] for (int i = 0; i < nSteps",
        """    float trans = 1.0;
    float previousMargin = -1.0;
    const bool fullDensityReference = g_Frame.z == 4.0;
    [loop] for (int i = 0; i < nSteps""")(text)
    return replace(
        """        float d = CloudDensity(a, thick, detail);
        float3 c = a;
        if (!singleDensitySample)
        {
            float3 b = a + dir * (0.50 * ds);
            float dB = CloudDensity(b, thick, detail);""",
        """        float margin;
        float d = CloudDensity(a, thick, detail, margin);
        float3 c = a;
        // Check the current and preceding sample's distance from the cloud
        // threshold. Once little light gets through, a second tap matters less.
        bool refine = fullDensityReference ||
                      (!singleDensitySample && trans > 0.12 && max(margin, previousMargin) > -0.06);
        previousMargin = margin;
        if (refine)
        {
            float3 b = a + dir * (0.50 * ds);
            float unusedMargin;
            float dB = CloudDensity(b, thick, detail, unusedMargin);""")(text)

edit("source/graphics/volumetricshaders.ixx", selective_cloud_density)
edit("source/graphics/volumetricdevice.ixx", replace(
    """            LogInfo("Cloud capture {}: ray buffer={} scene after={} ambient={} reference={} prior density={}",
                    nCloudCapture, rays, scene, ambient, reference, oldDensity);""",
    """            replay.c[kRegFrame][2] = 4.0f;
            Draw(march, replay);
            const bool fullDensity = WriteCloudCapture(buffer, L"density_full");
            LogInfo("Cloud capture {}: ray buffer={} scene after={} ambient={} reference={} prior density={} full density={}",
                    nCloudCapture, rays, scene, ambient, reference, oldDensity, fullDensity);"""))
edit("source/graphics/volumetrics.ixx", replace(
    "cloud grid={}x{}; world-space ray phase", "cloud grid={}x{}; selective density sampling"))

# Use the VR cheat bridge in the staged plugin only.
shutil.copyfile(repo / "tools/vr_cheats.ixx", source / "core/debug.ixx")
