#pragma once
// Per-launch OpenXR selection. Detection reads metadata only. Never load a runtime
// in the launcher or change ActiveRuntime for other programs.
#include "../../mod/src/common/xr_runtime_probe.h"
#include <cwchar>
#include <utility>

namespace fc2::vr {

using xrprobe::Runtime;
inline bool Usable(const Runtime& r) { return r.bits == xrprobe::Bits32 && !r.json.empty(); }
inline bool Same(std::wstring a, std::wstring b) {
    for (auto& c : a) if (c == L'/') c = L'\\';
    for (auto& c : b) if (c == L'/') c = L'\\';
    return !_wcsicmp(a.c_str(), b.c_str());
}
inline bool Named(const std::wstring& path, const wchar_t* name) {
    auto i = path.find_last_of(L"\\/");
    return !_wcsicmp(path.c_str() + (i == std::wstring::npos ? 0 : i + 1), name);
}
inline std::wstring Parent(const std::wstring& path) {
    const auto i = path.find_last_of(L"\\/");
    return i == std::wstring::npos || i <= 2 ? L"" : path.substr(0, i);
}
inline bool Steam(const Runtime& r) { return Named(r.json, L"steamxr_win32.json"); }
inline bool Desktop(const Runtime& r) { return Named(r.json, L"virtualdesktop-openxr-32.json"); }

enum class Mode { Auto, System, Manual };
struct Preference {
    Mode mode = Mode::Auto;
    std::wstring json;
};

// Older launchers only stored a manifest. Keep custom paths (including VDXR)
// pinned. A previous Link pick is an Auto fallback until the player picks again.
inline Preference Decode(const std::wstring& mode, const std::wstring& path) {
    if (mode == L"system") return {Mode::System, {}};
    if (mode == L"auto" || path.empty()) return {};
    if (mode.empty() && Named(path, L"oculus_openxr_32.json")) return {Mode::Auto, path};
    return {Mode::Manual, path};
}

struct Scan {
    bool steamRunning = false, linkActive = false;
    Runtime saved, inherited, system, steam, link, inheritedSibling, systemSibling;
    std::vector<Runtime> options;

    Runtime Add(std::wstring json) {
        if (json.empty()) return {};
        for (auto& c : json) if (c == L'/') c = L'\\';
        for (const auto& r : options) if (Same(r.json, json)) return r;
        auto r = xrprobe::Inspect(json);
        if (Usable(r)) options.push_back(r);
        return r;
    }
    Runtime Sibling(const Runtime& r) {
        auto root = Parent(r.json);
        if (root.empty() || !Named(r.json, L"steamxr_win64.json")) return {};
        return Add(root + L"\\steamxr_win32.json");
    }
    // Use the running installation first. A background OVRServer service is
    // useful for locating a manifest, but does not mean a headset is on Link.
    void Observe(const std::wstring& name, const std::wstring& exe) {
        if (Same(name, L"vrserver.exe") || Same(name, L"vrcompositor.exe")) {
            steamRunning = true;
            if (Usable(steam)) return;
            // A library needn't be under Steam's default folder. Search only
            // within the installation, never arbitrary parents of the EXE.
            auto dir = Parent(exe);
            for (int n = 0; n < 6 && !dir.empty(); ++n, dir = Parent(dir)) {
                const bool bin = Named(dir, L"bin");
                if (!bin && !Named(dir, L"SteamVR")) continue;
                const auto root = bin ? Parent(dir) : dir;
                if (!root.empty()) {
                    auto r = Add(root + L"\\steamxr_win32.json");
                    if (Usable(r)) { steam = r; break; }
                }
            }
        } else if (Same(name, L"OculusDash.exe")) {
            linkActive = true;
            auto dir = Parent(exe);
            for (int n = 0; n < 5 && !dir.empty(); ++n, dir = Parent(dir)) {
                if (!Named(dir, L"Support")) continue;
                auto r = Add(dir + L"\\oculus-runtime\\oculus_openxr_32.json");
                if (Usable(r)) link = r;
                break;
            }
        } else if (Same(name, L"OVRServer_x64.exe") && !Usable(link)) {
            auto dir = Parent(exe);
            if (!dir.empty()) link = Add(dir + L"\\oculus_openxr_32.json");
        }
    }
    void FindFallbacks() {
        if (!Usable(steam) && Usable(systemSibling)) steam = systemSibling;
        for (const auto& r : options) {
            if (!Usable(steam) && Steam(r)) steam = r;
            if (!Usable(link) && xrprobe::IsMetaLink(r)) link = r;
        }
    }
};

struct Decision {
    Runtime selected;
    const char* reason;
    std::string warning;
};

// Same decision for the Overview preview, Play and Collect logs. Never switch
// to an idle Steam installation solely because its files exist.
inline Decision Choose(const Preference& pref, const Scan& s) {
    if (pref.mode == Mode::System)
        return {s.system, "Windows default", {}};
    const bool saved = Usable(s.saved) && Same(pref.json, s.saved.json);
    if (pref.mode == Mode::Manual && saved)
        return {s.saved, "manual selection", {}};

    std::string warning;
    if (pref.mode == Mode::Manual)
        warning = "Saved runtime unavailable. Using Automatic for this launch. ";
    if (Usable(s.inherited)) return {s.inherited, "XR_RUNTIME_JSON", warning};
    if (Usable(s.inheritedSibling)) return {s.inheritedSibling, "32-bit match for inherited SteamVR", warning};
    if (!s.inherited.json.empty()) warning += "Ignoring an unusable XR_RUNTIME_JSON. ";
    if (s.steamRunning) {
        if (Usable(s.steam)) return {s.steam, "SteamVR is running", warning};
        warning += "SteamVR is running but its 32-bit runtime was not found. ";
    }
    if (pref.mode == Mode::Auto && saved)
        return {s.saved, "previous Link selection", warning};
    if (s.linkActive && Usable(s.link)) return {s.link, "Quest Link is active", warning};
    if (Usable(s.system)) return {s.system, "Windows default", warning};
    if (Usable(s.systemSibling)) return {s.systemSibling, "32-bit match for SteamVR default", warning};
    return {{}, "no verified 32-bit runtime", warning};
}

inline const char* ModeName(Mode mode) {
    return mode == Mode::Manual ? "Manual" : mode == Mode::System ? "Windows default" : "Automatic";
}
Preference LoadPreference();
void SavePreference(const Preference& pref);
Scan Discover(const Preference& pref);

} // namespace fc2::vr
