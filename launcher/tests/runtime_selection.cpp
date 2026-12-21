// Build as a Win32 C++17 console executable. No game, headset or registry writes.
#include "../src/runtime_selection.h"
#include <cassert>
#include <cstdio>

using namespace fc2::vr;

int main() {
    const Runtime steam{L"S:\\SteamVR\\steamxr_win32.json", L"vrclient.dll", "", xrprobe::Bits32};
    const Runtime meta{L"M:\\oculus_openxr_32.json", L"LibOVRRTImpl32_1.dll", "", xrprobe::Bits32};
    const Runtime vd{L"V:\\virtualdesktop-openxr-32.json", L"vd.dll", "", xrprobe::Bits32};
    const Runtime sim{L"T:\\custom.json", L"test.dll", "", xrprobe::Bits32};
    const Runtime x64{L"S:\\SteamVR\\steamxr_win64.json", L"vrclient_x64.dll", "", xrprobe::Bits64};
    const Runtime gone{L"C:\\missing.json", {}, {}, xrprobe::BitsMissing};
    auto oldLink = Decode(L"", meta.json);
    auto manualLink = Decode(L"manual", meta.json);
    auto system = Decode(L"system", L"");
    assert(Decode(L"", L"").mode == Mode::Auto);
    assert(Decode(L"auto", meta.json).json.empty());
    assert(Decode(L"", vd.json).mode == Mode::Manual);
    assert(Decode(L"", sim.json).mode == Mode::Manual);
    assert(oldLink.mode == Mode::Auto && manualLink.mode == Mode::Manual);
    assert(Steam(steam) && !Steam(x64) && Desktop(vd));
    assert(!Usable(gone) && !Usable(x64));

    Scan s;
    assert(!Usable(Choose({}, s).selected));
    s.options = {steam, meta, vd};
    s.system = vd;
    s.Observe(L"OVRServer_x64.exe", L"");
    s.FindFallbacks();
    assert(!s.linkActive && Choose({}, s).selected.json == vd.json);
    s.Observe(L"OCULUSDASH.exe", L"");
    assert(Choose({}, s).selected.json == meta.json);
    s.Observe(L"VRCompositor.exe", L""); // process image query unavailable
    assert(Choose({}, s).selected.json == steam.json);
    s.saved = meta;
    assert(Choose(oldLink, s).selected.json == steam.json);
    assert(Choose(manualLink, s).selected.json == meta.json);
    assert(Choose(system, s).selected.json == vd.json);
    s.saved = vd;
    assert(Choose(Decode(L"", vd.json), s).selected.json == vd.json);

    s.inherited = sim;
    assert(Choose({}, s).selected.json == sim.json);
    assert(Choose(system, s).selected.json == vd.json);
    s.saved = meta;
    assert(Choose(manualLink, s).selected.json == meta.json);
    s.inherited = x64;
    s.inheritedSibling = steam;
    s.steamRunning = false;
    assert(Choose({}, s).selected.json == steam.json);
    s.inheritedSibling = {};
    assert(Choose({}, s).selected.json == meta.json);
    assert(!Choose({}, s).warning.empty());
    s.inherited = {};
    s.linkActive = false;
    assert(Choose(oldLink, s).selected.json == meta.json);
    assert(Choose({}, s).selected.json == vd.json);

    s.saved = gone;
    s.steamRunning = true;
    assert(!Choose(Decode(L"manual", gone.json), s).warning.empty());
    assert(Choose(Decode(L"manual", gone.json), s).selected.json == steam.json);
    s.steam = x64;
    assert(!Choose({}, s).warning.empty());
    assert(Choose({}, s).selected.json == vd.json);
    s.system = x64;
    assert(!Usable(Choose({}, s).selected));
    s.systemSibling = steam;
    assert(Choose({}, s).selected.json == steam.json);
    std::puts("Runtime preference, migration, transport, fallback and override checks passed");
}
