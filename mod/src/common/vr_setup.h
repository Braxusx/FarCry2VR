#pragma once
// vr_setup.h - what Far Cry 2 needs before VR can work, and the words to explain it (1.2.7). One copy for the launcher, the
// start-up helper (FC2VRCheck.exe) and the mod, so they never disagree. Looking changes nothing.
//
// The game's own video settings aren't in here on purpose. RunGame builds its settings from GamerProfile.xml and then from the
// command line (-Section_Name value, Dunia 0x10661950; applied last, 0x1003CA50). The mod adds DirectX 10, MSAA off and V-Sync off
// there at every start (vr_startup_worker.inl), so a wrong file, or none on the first start, no longer keeps VR from working.
#include <windows.h>
#include <shlobj.h>
#include <string>
#include <vector>
#include "xr_runtime_probe.h"

namespace vrsetup {
using W = std::wstring;
constexpr wchar_t Title[] = L"Far Cry 2 VR";

inline bool FileThere(const W& p) { DWORD a = GetFileAttributesW(p.c_str()); return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY); }
inline W ProfilePath() {   // the game's own settings file
    PWSTR docs = nullptr; if (FAILED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &docs))) return {};
    W out = W(docs) + L"\\My Games\\Far Cry 2\\GamerProfile.xml"; CoTaskMemFree(docs); return out;
}
inline bool ReadAt(HANDLE h, DWORD at, void* to, DWORD n) {
    DWORD got = 0; LARGE_INTEGER p; p.QuadPart = at;
    return SetFilePointerEx(h, p, nullptr, FILE_BEGIN) && ReadFile(h, to, n, &got, nullptr) && got == n;
}
// A program file of the right kind that isn't cut short (an interrupted copy, a cleaned-out file of an antivirus program).
inline bool WholeProgram(const W& path, xrprobe::Bits bits) {
    if (xrprobe::DllBits(path) != bits) return false;
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    IMAGE_DOS_HEADER dos; DWORD sig = 0; IMAGE_FILE_HEADER fh; LARGE_INTEGER size{};
    bool ok = GetFileSizeEx(h, &size) && ReadAt(h, 0, &dos, sizeof dos) && ReadAt(h, dos.e_lfanew, &sig, 4) && ReadAt(h, dos.e_lfanew + 4, &fh, sizeof fh) && fh.NumberOfSections <= 96;
    for (WORD i = 0; ok && i < fh.NumberOfSections; ++i) {
        IMAGE_SECTION_HEADER s;
        ok = ReadAt(h, dos.e_lfanew + 4 + DWORD(sizeof fh) + fh.SizeOfOptionalHeader + i * DWORD(sizeof s), &s, sizeof s) && (LONGLONG)s.PointerToRawData + s.SizeOfRawData <= size.QuadPart;
    }
    CloseHandle(h);
    return ok;
}
inline bool LargeAddress(const W& exe) {
    HANDLE h = CreateFileW(exe.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    IMAGE_DOS_HEADER dos; IMAGE_FILE_HEADER fh{};
    const bool ok = ReadAt(h, 0, &dos, sizeof dos) && ReadAt(h, dos.e_lfanew + 4, &fh, sizeof fh);
    CloseHandle(h);
    return ok && (fh.Characteristics & IMAGE_FILE_LARGE_ADDRESS_AWARE);
}
inline bool Elevated() {
    HANDLE t; TOKEN_ELEVATION e{}; DWORD n = 0; bool r = false;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &t)) { if (GetTokenInformation(t, TokenElevation, &e, sizeof e, &n)) r = e.TokenIsElevated != 0; CloseHandle(t); }
    return r;
}
inline int IniInt(const W& bin, const wchar_t* section, const wchar_t* key, int def) { return (int)GetPrivateProfileIntW(section, key, def, (bin + L"\\fc2vr.ini").c_str()); }

// ---------------------------------------------------------------- the mod's own files
struct Files {
    std::vector<W> needed, dlss, fixes;   // no VR without them / no DLSS / no Jackal Fix
    bool Ok() const { return needed.empty() && dlss.empty() && fixes.empty(); }
    W Bullets() const {
        W t;
        for (const auto& f : needed) t += L"\x2022  " + f + L" (VR can't start without it)\n";
        for (const auto& f : dlss) t += L"\x2022  " + f + L" (DLSS won't work, so the picture will be less smooth)\n";
        for (const auto& f : fixes) t += L"\x2022  " + f + L" (the built-in game fixes won't work)\n";
        return t;
    }
};
inline Files CheckFiles(const W& bin) {
    Files f; const W d = bin + L"\\";
    if (!WholeProgram(d + L"openxr_loader.dll", xrprobe::Bits32)) f.needed.push_back(L"openxr_loader.dll");
    if (IniInt(bin, L"VR", L"Dlss", 1)) for (const wchar_t* n : { L"fc2vr_dlss\\fc2vr_dlss_host64.exe", L"fc2vr_dlss\\nvngx_dlss.dll" }) if (!WholeProgram(d + n, xrprobe::Bits64)) f.dlss.push_back(n);
    if (IniInt(bin, L"JackalFix", L"Enabled", 1) && !WholeProgram(d + L"plugins\\FC2JackalFixVR.asi", xrprobe::Bits32)) f.fixes.push_back(L"plugins\\FC2JackalFixVR.asi");
    return f;
}

// ---------------------------------------------------------------- the OpenXR runtime this 32-bit game gets
// Many PCs have the 64-bit half set and the 32-bit half not (or pointing nowhere). Then the matching 32-bit one next to it, or
// another installed one, is offered in "use": XR_RUNTIME_JSON for this game alone cures it.
struct RuntimeState { bool ok = false; xrprobe::Runtime active, use; };
inline RuntimeState CheckRuntime() {
    RuntimeState r; r.active = xrprobe::Active32();
    auto good = [](const xrprobe::Runtime& x) { return x.bits == xrprobe::Bits32; };
    if (good(r.active)) { r.ok = true; return r; }
    std::vector<W> tries; W j = xrprobe::Active64().json;
    auto swap = [&](const wchar_t* a, const wchar_t* b) { size_t s = j.find_last_of(L"\\/"), p = j.rfind(a); if (p != W::npos && (s == W::npos || p > s)) tries.push_back(j.substr(0, p) + b + j.substr(p + wcslen(a))); };
    if (!j.empty()) { swap(L"64", L"32"); swap(L".json", L"-32.json"); swap(L".json", L"_32.json"); }
    for (const auto& t : tries) { auto x = xrprobe::Inspect(t); if (good(x)) { r.use = x; return r; } }
    for (const auto& x : xrprobe::Installed()) if (good(x)) { r.use = x; return r; }
    return r;
}
inline const wchar_t* RuntimeProgram(const W& json) {   // the name of the program behind a runtime, or null
    W l = json; for (auto& c : l) c = (wchar_t)towlower(c);
    return l.find(L"virtualdesktop") != W::npos ? L"Virtual Desktop" : l.find(L"steam") != W::npos ? L"SteamVR" : l.find(L"oculus") != W::npos || l.find(L"meta") != W::npos ? L"Meta Quest Link" : nullptr;
}

// ---------------------------------------------------------------- words (written for someone who has never used a VR mod)
inline W RuntimeSteps() {
    return L"1.  On this PC, open the program that connects your headset: Virtual Desktop Streamer, SteamVR or Meta Quest Link.\n\n"
           L"2.  In that program's settings, find \"OpenXR runtime\" and choose that program:\n"
           L"      \x2022  Virtual Desktop Streamer: Options, OpenXR Runtime, VDXR\n"
           L"      \x2022  SteamVR: Settings, OpenXR, Set SteamVR as OpenXR runtime\n"
           L"      \x2022  Meta Quest Link: Settings, General, OpenXR Runtime, Set as active\n\n"
           L"3.  Come back to this message and click \"Check again\".\n\n"
           L"Other headsets (Pimax and others) work through SteamVR. Install or update SteamVR first.";
}
inline W ReinstallSteps() {
    return L"1.  Click \"Quit\" below.\n\n2.  Open the Far Cry 2 VR launcher (the program you installed the mod with).\n\n"
           L"3.  Click the big orange button. It puts the files back and starts the game. Your settings and save games are kept.\n\n"
           L"If a file is missing again afterwards, your antivirus program may have removed it.";
}
inline W AdminSteps(bool launcher) {
    return W(L"The ") + (launcher ? L"launcher" : L"game") + L" was started \"as administrator\". That keeps the game from finding your VR headset.\n\nWhat to do:\n\n"
           L"1.  Click \"" + (launcher ? L"Cancel" : L"Quit") + L"\" below.\n\n2.  Close Steam, GOG Galaxy and the Far Cry 2 VR launcher if they are open. Then start them again with a normal double-click, not with \"Run as administrator\".\n\n"
           L"3.  Start the game again.\n\nIf this message comes back: right-click FarCry2.exe and FarCry2VR.exe in the game's bin folder, choose Properties, Compatibility, and remove the tick at \"Run this program as an administrator\".";
}
} // namespace vrsetup
