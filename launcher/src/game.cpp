// game.cpp - see game.h
#include "game.h"
#include "updates.h"
#include "assets/install.h"
#include "assets/driver_install.h"
#include "assets/assets.h"
#include "launch_target.h"
#include "../../mod/src/notebook_persistence.h"
#include "../../mod/src/common/xr_runtime_probe.h"
#include "../../mod/src/vr_startup.h"
#include "zip.h"
#include "payload_ids.h"
extern "C" {
#include "lzma/LzmaDec.h"
}
#include <map>
#include <mutex>
#include <windows.h>
#include <shlobj.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include <dxgi.h>
#include <cstdio>
#include <cstdarg>
#include <cwchar>
#include <algorithm>

namespace fc2 {

const char* kModVersion = FC2VR_VERSION;

// ---------------------------------------------------------------- strings, logging
std::string Narrow(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0'); WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &s[0], n, nullptr, nullptr); return s;
}
std::wstring Widen(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0'); MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n); return w;
}
static std::wstring Lower(std::wstring s) { for (auto& c : s) c = (wchar_t)towlower(c); return s; }
static bool Exists(const std::wstring& p) { DWORD a = GetFileAttributesW(p.c_str()); return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY); }
static bool DirExists(const std::wstring& p) { DWORD a = GetFileAttributesW(p.c_str()); return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY); }
static std::wstring Join(const std::wstring& a, const std::wstring& b) { return a.empty() ? b : (a.back() == L'\\' || a.back() == L'/') ? a + b : a + L"\\" + b; }

static std::wstring g_profileDir;
static std::map<std::pair<std::wstring, std::wstring>, std::wstring> g_sessionPrefs;
static bool g_sessionOnly = false;
std::wstring LauncherDataDir() {
    wchar_t* p = nullptr; std::wstring d;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &p))) d = Join(p, L"FarCry2VR");
    CoTaskMemFree(p);
    if (!d.empty() && (DirExists(d) || CreateDirectoryW(d.c_str(), nullptr))) return d;
    wchar_t fallback[32768];
    const auto count = GetEnvironmentVariableW(L"LOCALAPPDATA", fallback, 32768);
    if (!count || count >= 32768) return {};
    d = Join(fallback, L"FarCry2VR");
    return DirExists(d) || CreateDirectoryW(d.c_str(), nullptr) ? d : std::wstring{};
}
std::wstring PrefsDir() { return g_profileDir.empty() ? LauncherDataDir() : g_profileDir; }
bool UseGameProfile(const Game& g) {
    if (!g.valid) return false;
    const auto base = LauncherDataDir();
    // A pinned game remains playable if the optional per-game preferences cannot be saved.
    g_sessionOnly = true;
    g_sessionPrefs[{L"Game", L"Directory"}] = g.root;
    if (base.empty()) return false;
    const auto parent = Join(base, L"profiles");
    g_profileDir = Join(parent, target::ProfileId(g.root));
    if ((!DirExists(parent) && !CreateDirectoryW(parent.c_str(), nullptr)) ||
        (!DirExists(g_profileDir) && !CreateDirectoryW(g_profileDir.c_str(), nullptr))) return false;
    const auto original = Join(base, L"launcher.ini"), prefs = Join(g_profileDir, L"launcher.ini");
    if (Exists(original) && !Exists(prefs)) CopyFileW(original.c_str(), prefs.c_str(), TRUE);
    if (!WritePrivateProfileStringW(L"Game", L"Directory", g.root.c_str(), prefs.c_str())) return false;
    g_sessionOnly = false;
    g_sessionPrefs.clear();
    return true;
}
void Log(const char* fmt, ...) {
    const auto dir = PrefsDir();
    if (dir.empty()) return;
    const std::wstring path = Join(dir, L"launcher.log");
    char buf[2048]; va_list a; va_start(a, fmt); vsnprintf(buf, sizeof buf, fmt, a); va_end(a);
    SYSTEMTIME st; GetLocalTime(&st);
    char line[2200]; int n = snprintf(line, sizeof line, "[%04d-%02d-%02d %02d:%02d:%02d] %s\r\n", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, buf);
    HANDLE h = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) { DWORD w; WriteFile(h, line, (DWORD)n, &w, nullptr); CloseHandle(h); }
}

// ---------------------------------------------------------------- preferences / ini
std::wstring GetPref(const wchar_t* section, const wchar_t* key, const wchar_t* def) {
    const auto override = g_sessionPrefs.find({section, key});
    if (override != g_sessionPrefs.end()) return override->second;
    const auto dir = PrefsDir();
    if (dir.empty()) return def;
    wchar_t buf[1024]; GetPrivateProfileStringW(section, key, def, buf, 1024, Join(dir, L"launcher.ini").c_str()); return buf;
}
void SetPref(const wchar_t* section, const wchar_t* key, const std::wstring& value) {
    const auto dir = PrefsDir();
    if (g_sessionOnly || dir.empty() || !WritePrivateProfileStringW(section, key, value.c_str(), Join(dir, L"launcher.ini").c_str()))
        g_sessionPrefs[{section, key}] = value;
    else
        g_sessionPrefs.erase({section, key});
}
std::wstring IniPath(const Game& g) { return Join(g.bin, L"fc2vr.ini"); }
std::wstring IniGet(const Game& g, const wchar_t* key, const wchar_t* def) {
    wchar_t buf[1024]; GetPrivateProfileStringW(L"VR", key, def, buf, 1024, IniPath(g).c_str());
    std::wstring s = buf; size_t c = s.find(L';'); if (c != std::wstring::npos) s = s.substr(0, c);   // trailing comments
    while (!s.empty() && (s.back() == L' ' || s.back() == L'\t')) s.pop_back();
    return s;
}


// ---------------------------------------------------------------- payload
// payload files are stored LZMA-compressed (.lzma "alone" format: 5 bytes properties, 8 bytes size, stream);
// unpacked on first use and kept for the launcher's lifetime
static void* LzAlloc(ISzAllocPtr, size_t n) { return malloc(n); }
static void LzFree(ISzAllocPtr, void* p) { free(p); }
Blob Payload(int id) {
    static std::mutex mx; static std::map<int, std::string> cache;
    std::lock_guard<std::mutex> lock(mx);
    auto it = cache.find(id); if (it != cache.end()) return { it->second.data(), it->second.size() };
    HRSRC r = FindResourceW(nullptr, MAKEINTRESOURCEW(id), (LPCWSTR)RT_RCDATA);
    if (!r) return {};
    HGLOBAL g = LoadResource(nullptr, r); const uint8_t* src = g ? (const uint8_t*)LockResource(g) : nullptr; size_t srcLen = g ? SizeofResource(nullptr, r) : 0;
    if (!src || srcLen < 13) return {};
    uint64_t size = 0; memcpy(&size, src + 5, 8);
    if (size > 512ull * 1024 * 1024) return {};
    std::string out((size_t)size, '\0');
    SizeT dl = (SizeT)size, sl = srcLen - 13; ELzmaStatus st; ISzAlloc al = { LzAlloc, LzFree };
    SRes res = LzmaDecode((Byte*)&out[0], &dl, src + 13, &sl, src, LZMA_PROPS_SIZE, LZMA_FINISH_ANY, &st, &al);
    if (res != SZ_OK || dl != size) { Log("payload %d: unpack failed (%d, %u of %u bytes)", id, (int)res, (unsigned)dl, (unsigned)size); return {}; }
    auto& slot = cache[id]; slot.swap(out);
    return { slot.data(), slot.size() };
}

// ---------------------------------------------------------------- files
static bool ReadFileAll(const std::wstring& p, std::string& out) {
    HANDLE h = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz; GetFileSizeEx(h, &sz);
    if (sz.QuadPart > 200ll * 1024 * 1024) { CloseHandle(h); return false; }
    out.resize((size_t)sz.QuadPart); DWORD rd = 0;
    bool ok = sz.QuadPart == 0 || (ReadFile(h, &out[0], (DWORD)sz.QuadPart, &rd, nullptr) && rd == sz.QuadPart);
    CloseHandle(h); return ok;
}
bool SaveShortcutLauncher(const std::wstring& source, std::wstring& target) {
    const auto base = LauncherDataDir();
    if (base.empty()) return false;
    const auto dir = Join(base, L"launchers");
    if (!CreateDirectoryW(dir.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) return false;
    target = Join(dir, L"FarCry2VR-Launcher_" + Widen(kModVersion) + L".exe");
    if (!_wcsicmp(source.c_str(), target.c_str())) return true;
    std::string original, copy;
    if (!ReadFileAll(source, original) || original.empty()) return false;
    if (ReadFileAll(target, copy) && copy == original) return true;
    const auto stage = target + L"." + std::to_wstring(GetCurrentProcessId()) + L".exe";
    // CopyFile also carries the original download's Windows security information.
    bool ok = CopyFileW(source.c_str(), stage.c_str(), FALSE)
        && ReadFileAll(stage, copy) && copy == original
        && MoveFileExW(stage.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    if (!ok) DeleteFileW(stage.c_str());
    return ReadFileAll(target, copy) && copy == original;
}
// writes to path.tmp, flushes, then replaces path
DWORD WriteAtomic(const std::wstring& p, const void* data, size_t n) {
    std::wstring tmp = p + L".fc2vr-tmp";
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return GetLastError();
    DWORD written = 0;
    DWORD error = ERROR_SUCCESS;
    if (!WriteFile(h, data, static_cast<DWORD>(n), &written, nullptr)) error = GetLastError();
    else if (written != n) error = ERROR_WRITE_FAULT;
    else if (!FlushFileBuffers(h)) error = GetLastError();
    CloseHandle(h);
    if (error) { DeleteFileW(tmp.c_str()); return error; }
    if (!MoveFileExW(tmp.c_str(), p.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) { DWORD e = GetLastError(); DeleteFileW(tmp.c_str()); return e; }
    return 0;
}
static bool CanWrite(const std::wstring& dir, bool& denied) {
    std::wstring p = Join(dir, L".fc2vr-write-probe.tmp");
    HANDLE h = CreateFileW(p.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (h == INVALID_HANDLE_VALUE) { denied = GetLastError() == ERROR_ACCESS_DENIED; return false; }
    CloseHandle(h); denied = false; return true;
}
static bool IsElevated() {
    HANDLE t; TOKEN_ELEVATION e{}; DWORD n = 0; bool r = false;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &t)) { if (GetTokenInformation(t, TokenElevation, &e, sizeof e, &n)) r = e.TokenIsElevated != 0; CloseHandle(t); }
    return r;
}

// ---------------------------------------------------------------- discovery
static std::wstring RegString(HKEY root, const wchar_t* path, const wchar_t* value, REGSAM view) {
    HKEY k; if (RegOpenKeyExW(root, path, 0, KEY_READ | view, &k) != ERROR_SUCCESS) return {};
    wchar_t buf[1024]; DWORD n = sizeof buf, type = 0; std::wstring r;
    if (RegQueryValueExW(k, value, nullptr, &type, (BYTE*)buf, &n) == ERROR_SUCCESS && (type == REG_SZ || type == REG_EXPAND_SZ)) { buf[std::min<DWORD>(n / 2, 1023)] = 0; r = buf; }
    RegCloseKey(k); return r;
}
static Build DuniaBuild(const std::wstring& bin) {
    HANDLE h = CreateFileW(Join(bin, L"Dunia.dll").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return BuildUnknown;
    uint8_t hdr[0x400]; DWORD rd = 0; ReadFile(h, hdr, sizeof hdr, &rd, nullptr); CloseHandle(h);
    if (rd < 0x100) return BuildUnknown;
    uint32_t pe = *(uint32_t*)(hdr + 0x3C); if (pe > rd - 0x60 || memcmp(hdr + pe, "PE\0\0", 4)) return BuildUnknown;
    uint32_t ts = *(uint32_t*)(hdr + pe + 8), size = *(uint32_t*)(hdr + pe + 24 + 56);
    if (ts == 0x4AAE9636 || size == 0x019E8000) return BuildSteam;
    if (ts == 0x49FB4BF6 || size == 0x0192A000) return BuildGog;
    return BuildUnknown;
}
Game Inspect(const std::wstring& dirIn) {
    Game g; std::wstring d = dirIn;
    for (auto& c : d) if (c == L'/') c = L'\\';
    while (!d.empty() && (d.back() == L'\\' || d.back() == L'/')) d.pop_back();
    if (Lower(d).size() > 4 && Lower(d).substr(Lower(d).size() - 4) == L"\\bin") { g.bin = d; g.root = d.substr(0, d.size() - 4); }
    else { g.root = d; g.bin = Join(d, L"bin"); }
    g.valid = Exists(Join(g.bin, L"FarCry2.exe")) && Exists(Join(g.bin, L"Dunia.dll"));
    if (!g.valid) return g;
    g.build = DuniaBuild(g.bin);
    std::wstring l = Lower(g.root);
    if (l.find(L"steamapps\\common") != std::wstring::npos) g.store = StoreSteam;
    else {
        WIN32_FIND_DATAW fd; HANDLE f = FindFirstFileW(Join(g.bin, L"goggame-*.dll").c_str(), &fd);
        if (f == INVALID_HANDLE_VALUE) f = FindFirstFileW(Join(g.root, L"goggame-*.info").c_str(), &fd);
        if (f != INVALID_HANDLE_VALUE) { g.store = StoreGog; FindClose(f); }
        else if (l.find(L"ubisoft game launcher\\games\\") != std::wstring::npos) g.store = StoreUbisoft;
    }
    return g;
}
static std::vector<std::wstring> SteamLibraries() {
    // Steam: every library folder
    std::vector<std::wstring> steam;
    for (REGSAM v : { KEY_WOW64_32KEY, KEY_WOW64_64KEY }) {
        std::wstring a = RegString(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath", v); if (!a.empty()) steam.push_back(a);
        std::wstring b = RegString(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Valve\\Steam", L"InstallPath", v); if (!b.empty()) steam.push_back(b);
    }
    std::vector<std::wstring> libs;
    for (auto& s : steam) {
        std::wstring p = s; for (auto& c : p) if (c == L'/') c = L'\\';
        libs.push_back(p);
        std::string vdf; if (!ReadFileAll(Join(p, L"steamapps\\libraryfolders.vdf"), vdf)) continue;
        size_t pos = 0;
        while ((pos = vdf.find("\"path\"", pos)) != std::string::npos) {
            size_t a = vdf.find('"', pos + 6); if (a == std::string::npos) break;
            size_t b = vdf.find('"', a + 1); if (b == std::string::npos) break;
            std::string v = vdf.substr(a + 1, b - a - 1), u;
            for (size_t i = 0; i < v.size(); ++i) { if (v[i] == '\\' && i + 1 < v.size() && v[i + 1] == '\\') ++i; u += v[i]; }
            libs.push_back(Widen(u)); pos = b + 1;
        }
    }
    return libs;
}
std::vector<Game> FindGames() {
    std::vector<std::wstring> dirs;
    for (const auto& l : SteamLibraries()) {
        std::wstring dir = Join(l, L"steamapps\\common\\Far Cry 2");
        std::string acf;
        if (ReadFileAll(Join(l, L"steamapps\\appmanifest_19900.acf"), acf)) {
            size_t p = acf.find("\"installdir\"");
            if (p != std::string::npos) { size_t a = acf.find('"', p + 12), b = a == std::string::npos ? a : acf.find('"', a + 1); if (b != std::string::npos) dir = Join(l, L"steamapps\\common\\" + Widen(acf.substr(a + 1, b - a - 1))); }
        }
        dirs.push_back(dir);
    }
    // GOG: Galaxy / installer registry entries
    for (REGSAM v : { KEY_WOW64_32KEY, KEY_WOW64_64KEY })
        for (HKEY root : { HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER }) {
            HKEY k; if (RegOpenKeyExW(root, L"SOFTWARE\\GOG.com\\Games", 0, KEY_READ | v, &k) != ERROR_SUCCESS) continue;
            wchar_t name[256];
            for (DWORD i = 0; ; ++i) {
                DWORD n = 256; if (RegEnumKeyExW(k, i, name, &n, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
                std::wstring sub = std::wstring(L"SOFTWARE\\GOG.com\\Games\\") + name;
                std::wstring gn = Lower(RegString(root, sub.c_str(), L"gameName", v));
                if (gn.find(L"far cry 2") != std::wstring::npos || wcscmp(name, L"1207659042") == 0) { std::wstring p = RegString(root, sub.c_str(), L"path", v); if (!p.empty()) dirs.push_back(p); }
            }
            RegCloseKey(k);
        }
    // Ubisoft Connect records an install directory per title. Inspect the actual
    // game files, so language and edition-specific product IDs need no list.
    std::vector<std::wstring> ubisoftBins;
    constexpr auto installs = L"SOFTWARE\\Ubisoft\\Launcher\\Installs";
    for (HKEY root : {HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER}) {
        for (REGSAM view : {KEY_WOW64_32KEY, KEY_WOW64_64KEY}) {
            HKEY key;
            if (RegOpenKeyExW(root, installs, 0, KEY_READ | view, &key) != ERROR_SUCCESS) continue;
            for (DWORD i = 0;; ++i) {
                wchar_t id[256]; DWORD length = 256;
                if (RegEnumKeyExW(key, i, id, &length, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
                auto sub = std::wstring(installs) + L"\\" + id;
                auto path = RegString(root, sub.c_str(), L"InstallDir", view);
                if (path.empty()) continue;
                Game game = Inspect(path);
                if (game.valid) { dirs.push_back(game.root); ubisoftBins.push_back(Lower(game.bin)); }
            }
            RegCloseKey(key);
        }
    }
    // uninstall entries (retail, Ubisoft, other installers)
    for (REGSAM v : { KEY_WOW64_32KEY, KEY_WOW64_64KEY }) {
        HKEY k; if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall", 0, KEY_READ | v, &k) != ERROR_SUCCESS) continue;
        wchar_t name[256];
        for (DWORD i = 0; ; ++i) {
            DWORD n = 256; if (RegEnumKeyExW(k, i, name, &n, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
            std::wstring sub = std::wstring(L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\") + name;
            std::wstring dn = Lower(RegString(HKEY_LOCAL_MACHINE, sub.c_str(), L"DisplayName", v));
            if (dn.find(L"far cry 2") != std::wstring::npos) { std::wstring p = RegString(HKEY_LOCAL_MACHINE, sub.c_str(), L"InstallLocation", v); if (!p.empty()) dirs.push_back(p); }
        }
        RegCloseKey(k);
    }
    std::wstring last = GetPref(L"Game", L"Directory", L""); if (!last.empty()) dirs.insert(dirs.begin(), last);
    std::vector<Game> out;
    for (auto& d : dirs) {
        Game g = Inspect(d); if (!g.valid) continue;
        for (const auto& bin : ubisoftBins) if (bin == Lower(g.bin)) g.store = StoreUbisoft;
        bool dup = false; for (auto& o : out) dup |= Lower(o.bin) == Lower(g.bin);
        if (!dup) out.push_back(g);
    }
    return out;
}

// ---------------------------------------------------------------- state
static const wchar_t* kRecord = L"fc2vr_install.txt";
static std::string RecordValue(const std::string& record, const std::string& key) {
    const std::string prefix = key + "=";
    for (size_t at = 0; at < record.size();) {
        const size_t end = record.find_first_of("\r\n", at);
        if (record.compare(at, prefix.size(), prefix) == 0)
            return record.substr(at + prefix.size(), end == std::string::npos ? end : end - at - prefix.size());
        if (end == std::string::npos) break;
        at = record.find_first_not_of("\r\n", end);
    }
    return {};
}
// Release installers through 1.1 recorded a version and file names without
// a digest. These SHA-256 values identify their exact published proxy bytes.
static const char* LegacyVersion(const std::string& digest) {
    static constexpr struct { const char* digest; const char* version; } releases[] = {
        {"9ac86129f1b6a4ae25ee3bc3cdb87bdcdd4c56fdddb6a89a47eea2ba85586852", "1.0.0"},
        {"f15cd71986caace00f9ca546ea0a057321c4f151afb78446e90dcbf81ae2b220", "1.0.1"},
        {"505516963e026c7688517be6b51b008d9f554d043d3917c0c85716e96ac5708e", "1.0.2"},
        {"deca50b8a9a19cb4d8f95b23b79e9758539da77e3d65790c16434056ef0e94a6", "1.0.3"},
        {"26161345431bf1ecd99823355b3d96e65508b48d41dcc732dd3272e7edcce362", "1.0.3.1"},
        {"bf54e1cc8dbfbb6addc89f6afdc79e3a30ae7ac964322d89befae4facc7cf558", "1.0.4"},
        {"d154af16bffcbb14e8d6db9e68ace27df8ee48627b6746f31d943329c9cc5a17", "1.1"},
    };
    for (const auto& release : releases) if (digest == release.digest) return release.version;
    return nullptr;
}
static void ReadUbisoftState(const Game& g, State& s);
State Check(const Game& g) {
    State s;
    if (!g.valid) return s;
    ReadUbisoftState(g, s);
    s.driverPatch = InspectDriverPatch(g);
    std::string rec, bytes;
    ReadFileAll(Join(g.bin, kRecord), rec);
    s.installedVersion = RecordValue(rec, "version");
    s.useOriginalExe = RecordValue(rec, "launch-exe") == "original";
    const auto path = Join(g.bin, L"dinput8.dll");
    const bool dll = Exists(path);
    const bool readable = dll && ReadFileAll(path, bytes);
    const auto payload = Payload(IDR_DINPUT8);
    const bool matchesPayload = readable && payload.data && bytes.size() == payload.size
        && !memcmp(bytes.data(), payload.data, bytes.size());
    s.ready4GB = s.ready4GB && matchesPayload;
    bool ours = matchesPayload;
    if (readable && !ours) {
        try {
            const auto digest = assets::Sha256(bytes.data(), bytes.size());
            const auto legacy = LegacyVersion(digest);
            ours = digest == RecordValue(rec, "proxy-sha256") || legacy;
            if (legacy && s.installedVersion.empty()) s.installedVersion = legacy;
        } catch (const std::exception&) {
            // An unidentified proxy is preserved as foreign.
        }
    }
    s.installed = ours;
    s.outdated = ours && !matchesPayload;
    // Two releases can contain the same proxy. Use the recorded package version
    // when its hash matches, and identify a manually replaced proxy by its bytes.
    if (matchesPayload) {
        const auto recorded = RecordValue(rec, "proxy-sha256");
        if (recorded.empty() || s.installedVersion.empty() || assets::Sha256(bytes.data(), bytes.size()) != recorded)
            s.installedVersion = kModVersion;
    }
    s.unreadableDinput = dll && !readable;
    s.foreignDinput = readable && !ours;
    if (s.foreignDinput && bytes.find("IsUltimateASILoader")!=std::string::npos)
        Log("Ultimate ASI Loader detected in dinput8.dll; confirmation and backup required");
    s.backupPresent = Exists(Join(g.bin, ProxyBackup));
    s.iniExists = Exists(IniPath(g));
    auto suspects=xrlayers::crashed(xrlayers::bytes(xrlayers::session(g.bin)));
    if(!suspects.empty())s.layerWarning="Last start: VR crashed while loading OpenXR add-ons "+xrlayers::join(suspects);
    s.vrExe = Exists(Join(g.bin, L"FarCry2VR.exe"));
    bool denied = false; if (!CanWrite(g.bin, denied) && denied && !IsElevated()) s.needsElevation = true;
    return s;
}
bool GameRunning() {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0); if (snap == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W pe{ sizeof pe }; bool r = false;
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe))
        if (!_wcsicmp(pe.szExeFile, L"FarCry2.exe") || !_wcsicmp(pe.szExeFile, L"FarCry2VR.exe")) { r = true; break; }
    CloseHandle(snap); return r;
}

// ---------------------------------------------------------------- install / uninstall
struct PayloadFile { int id; const wchar_t* rel; };
static const PayloadFile kFiles[] = {
    { IDR_DINPUT8, L"dinput8.dll" }, { IDR_OPENXR, L"openxr_loader.dll" },
    { IDR_VRCHECK, L"FC2VRCheck.exe" },
    { IDR_JACKAL, L"plugins\\FC2JackalFixVR.asi" },
    { IDR_DLSS_HOST, L"fc2vr_dlss\\fc2vr_dlss_host64.exe" }, { IDR_NGX_DLSS, L"fc2vr_dlss\\nvngx_dlss.dll" },
};
static void Add(Report& r, char kind, const std::string& text) { r.lines.push_back(std::string(1, kind) + " " + text); Log("%c %s", kind, text.c_str()); if (kind == 'x') r.ok = false; }
static std::string ErrText(DWORD e) {
    wchar_t* m = nullptr; FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, e, 0, (LPWSTR)&m, 0, nullptr);
    std::string s = m ? Narrow(m) : "error " + std::to_string(e); LocalFree(m);
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == '.')) s.pop_back();
    return s;
}
bool SaveIniSettings(const Game& g, const std::vector<std::pair<std::string,std::string>>& edits, std::string& error) {
    DWORD reason=ERROR_SUCCESS;
    if(notebook_persistence::Save(IniPath(g).c_str(),edits,reason)) return true;
    error="Couldn't save fc2vr.ini: "+ErrText(reason);
    return false;
}
bool SetJackalEnabled(const Game& g, bool enabled, std::string& error) {
    if (GameRunning()) { error="Close Far Cry 2 first."; return false; }
    return SaveIniSettings(g,{{"JackalFix.Enabled",enabled?"1":"0"}},error);
}
bool UseLighterJackalSettings(const Game& g, std::string& error) {
    if (GameRunning()) { error="Close Far Cry 2 first."; return false; }
    DWORD reason=ERROR_SUCCESS;
    const auto path=Join(g.bin,L"plugins\\FC2JackalFix.ini");
    if (notebook_persistence::Save(path.c_str(),
        {{"BeyondUltra.BeyondUltraGeometry","0"},{"BeyondUltra.BeyondUltraTerrain","0"}},reason)) return true;
    error="Couldn't save FC2JackalFix.ini: "+ErrText(reason);
    return false;
}
// Prepare both names identically, including the PE checksum. Already large-aware
// originals stay byte-for-byte intact, even when they have no checksum.
static bool PrepareLargeAddress(std::string& exe) {
    if (exe.size() < 0x200 || exe.compare(0, 2, "MZ")) return false;
    uint32_t pe;
    memcpy(&pe, &exe[0x3c], sizeof(pe));
    if (pe < 64 || pe > exe.size() - sizeof(IMAGE_NT_HEADERS32)) return false;
    IMAGE_NT_HEADERS32 nt;
    memcpy(&nt, &exe[pe], sizeof(nt));
    if (nt.Signature != IMAGE_NT_SIGNATURE || nt.FileHeader.Machine != IMAGE_FILE_MACHINE_I386 ||
        nt.FileHeader.SizeOfOptionalHeader < sizeof(IMAGE_OPTIONAL_HEADER32) ||
        nt.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC ||
        !(nt.FileHeader.Characteristics & IMAGE_FILE_EXECUTABLE_IMAGE) ||
        (nt.FileHeader.Characteristics & IMAGE_FILE_DLL)) return false;
    if (nt.FileHeader.Characteristics & IMAGE_FILE_LARGE_ADDRESS_AWARE) return true;
    nt.FileHeader.Characteristics |= IMAGE_FILE_LARGE_ADDRESS_AWARE;
    nt.OptionalHeader.CheckSum = 0;
    memcpy(&exe[pe], &nt, sizeof(nt));
    uint32_t sum = 0;
    for (size_t i = 0; i < exe.size(); i += 2) {
        sum += uint8_t(exe[i]);
        if (i+1 < exe.size()) sum += uint32_t(uint8_t(exe[i+1])) << 8;
        sum = (sum & 0xffff) + (sum >> 16);
    }
    nt.OptionalHeader.CheckSum = (sum & 0xffff) + (sum >> 16) + uint32_t(exe.size());
    memcpy(&exe[pe], &nt, sizeof(nt));
    return true;
}
static bool Matches(const std::wstring& path, const std::string& expected) {
    std::string actual;
    return ReadFileAll(path, actual) && actual == expected;
}
static DWORD MakeVrExe(const Game& g) {
    std::string exe;
    if (!ReadFileAll(Join(g.bin, L"FarCry2.exe"), exe)) return ERROR_READ_FAULT;
    if (!PrepareLargeAddress(exe)) return ERROR_BAD_FORMAT;
    const auto path = Join(g.bin, L"FarCry2VR.exe");
    const auto error = WriteAtomic(path, exe.data(), exe.size());
    if (error) return error;
    return Matches(path, exe) ? ERROR_SUCCESS : ERROR_CRC;
}

// A backup's filename records its original SHA-256. Never replace a different
// game update or remove an unrelated backup, even after an interrupted install.
struct UbisoftExe {
    std::wstring path, backup;
    std::string live, original, prepared;
    bool ready() const { return !prepared.empty() && live == prepared; }

    std::string InspectFiles(const Game& g) {
        path = Join(g.bin, L"FarCry2.exe");
        const auto prefix = path + L".fc2vr-4gb-";
        WIN32_FIND_DATAW fd{};
        HANDLE h = FindFirstFileW((prefix + L"*.bak").c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE) {
            backup = Join(g.bin, fd.cFileName);
            const bool ambiguous = FindNextFileW(h, &fd) || GetLastError() != ERROR_NO_MORE_FILES;
            FindClose(h);
            if (ambiguous) return "Multiple 4 GB backups found. No file was selected.";
        } else if (GetLastError() != ERROR_FILE_NOT_FOUND) return "Unable to check for a 4 GB backup.";
        if (!ReadFileAll(path, live)) return "Couldn't read FarCry2.exe.";
        if (backup.empty()) original = live;
        else if (!ReadFileAll(backup, original) || original.empty()) return "Can't read the original FarCry2.exe backup.";
        try {
            if (!backup.empty() && backup != prefix + Widen(assets::Sha256(original.data(), original.size())) + L".bak")
                return "The FarCry2.exe backup failed verification. Both files were kept.";
        } catch (const std::exception&) { return "Could not verify the FarCry2.exe backup."; }
        prepared = original;
        if (!PrepareLargeAddress(prepared)) return "FarCry2.exe isn't a supported 32-bit game executable.";
        if (!backup.empty() && original == prepared) return "Unexpected 4 GB backup. Both files were kept.";
        if (live != original && live != prepared) return "FarCry2.exe has changed since the backup. Both files were kept.";
        return {};
    }
    // Stage on the same volume, verify all bytes, then replace just the selected filename.
    std::string Replace(const std::wstring& source, const std::string& expected) {
        const auto stage = path + L".fc2vr-stage-" + std::to_wstring(GetCurrentProcessId());
        if (!CopyFileW(source.c_str(), stage.c_str(), TRUE)) return "Couldn't stage FarCry2.exe. " + ErrText(GetLastError());
        if (!Matches(stage, expected) || !Matches(path, live) || !Matches(backup, original) || GameRunning()) {
            DeleteFileW(stage.c_str());
            return "The game files changed or are in use. The backup was kept.";
        }
        if (!MoveFileExW(stage.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            const auto error = GetLastError();
            DeleteFileW(stage.c_str());
            return "Couldn't replace FarCry2.exe. " + ErrText(error);
        }
        if (!Matches(path, expected)) return "FarCry2.exe failed verification. The backup was kept.";
        return {};
    }
    std::string Apply(const Game& g) {
        const auto vr = Join(g.bin, L"FarCry2VR.exe");
        if (!Matches(vr, prepared) || !Matches(path, live)) return "The two game files don't match. Please reinstall.";
        if (ready()) return {};
        if (backup.empty()) {
            try { backup = path + L".fc2vr-4gb-" + Widen(assets::Sha256(original.data(), original.size())) + L".bak"; }
            catch (const std::exception&) { return "Could not verify the original game file."; }
            if (!CopyFileW(path.c_str(), backup.c_str(), TRUE) || !Matches(backup, original))
                return "Couldn't create a verified backup. FarCry2.exe was left alone.";
        }
        return Replace(vr, prepared);
    }
    std::string Restore() {
        if (backup.empty()) return {};
        if (live != original) {
            const auto error = Replace(backup, original);
            if (!error.empty()) return error;
        }
        if (!Matches(path, original) || !Matches(backup, original) || !DeleteFileW(backup.c_str()))
            return "Could not finish verifying and retiring the backup. Check the game folder.";
        return {};
    }
};
static void ReadUbisoftState(const Game& g, State& s) {
    if (!SupportsUbisoft4GB(g)) return;
    UbisoftExe files;
    s.error4GB = files.InspectFiles(g);
    s.backup4GB = !files.backup.empty();
    s.ready4GB = s.error4GB.empty() && files.ready() && Matches(Join(g.bin,L"FarCry2VR.exe"),files.prepared);
    char name[32]{}, line[80]{};
    unsigned flag = 0, total = 0;
    const auto result = Join(g.bin, L"fc2vr_4gb.txt");
    if (FILE* f = _wfopen(result.c_str(), L"r")) {
        const bool read = fgets(line, sizeof(line), f) != nullptr;
        fclose(f);
        if (read && sscanf(line,"%31s %u %u",name,&flag,&total) == 3 &&
            (!_stricmp(name,"FarCry2.exe") || !_stricmp(name,"FarCry2VR.exe")) && flag <= 1 && total > 0 && total <= 4096) {
            char when[48]{};
            WIN32_FILE_ATTRIBUTE_DATA attr{};
            FILETIME local{};
            SYSTEMTIME time{};
            if (GetFileAttributesExW(result.c_str(), GetFileExInfoStandard, &attr) &&
                FileTimeToLocalFileTime(&attr.ftLastWriteTime, &local) && FileTimeToSystemTime(&local, &time))
                snprintf(when, sizeof(when), " at %02u:%02u:%02u", time.wHour, time.wMinute, time.wSecond);
            s.lastStartup = std::string("Last recorded startup") + when + " - " + name + " had " + std::to_string(total)
                + " MiB of address space (4 GB flag " + (flag ? "on)." : "off).");
            s.lastStartupLarge = total >= 4000 && flag;
        }
    }
}
// adds keys the user's ini doesn't have yet (new options) without touching their values
static int MergeIniDefaults(const std::wstring& path, const Blob& b) {
    std::string s((const char*)b.data, b.size); std::wstring section; int added = 0; size_t p = 0;
    while (p < s.size()) {
        size_t e = s.find('\n', p); if (e == std::string::npos) e = s.size();
        std::string line = s.substr(p, e - p); p = e + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (line.empty() || line[0] == ';') continue;
        if (line[0] == '[') { size_t c = line.find(']'); section = Widen(line.substr(1, c == std::string::npos ? std::string::npos : c - 1)); continue; }
        size_t eq = line.find('='); if (eq == std::string::npos || section.empty()) continue;
        auto keyText=line.substr(0,eq);
        while (!keyText.empty() && (keyText.back()==' ' || keyText.back()=='\t')) keyText.pop_back();
        std::wstring key=Widen(keyText), val=Widen(line.substr(eq+1));
        wchar_t buf[8]; GetPrivateProfileStringW(section.c_str(), key.c_str(), L"\x01", buf, 8, path.c_str());
        if (buf[0] == 1) {
            if (!WritePrivateProfileStringW(section.c_str(), key.c_str(), val.c_str(), path.c_str())) return -1;
            ++added;
        }
    }
    return added;
}
// Serialize Install, Repair and Uninstall for this game, including elevated copies.
class InstallLock {
    HANDLE handle = INVALID_HANDLE_VALUE;
public:
    bool Acquire(const Game& g, Report& r) {
        handle = CreateFileW(Join(g.bin, L".fc2vr-install.lock").c_str(), GENERIC_WRITE | DELETE,
                             0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_HIDDEN | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        if (handle != INVALID_HANDLE_VALUE) return true;
        DWORD error = GetLastError();
        r.accessDenied = error == ERROR_ACCESS_DENIED;
        Add(r, 'x', error == ERROR_SHARING_VIOLATION ? "Another launcher is updating this game."
            : "Couldn't lock this game for installation: " + ErrText(error));
        return false;
    }
    ~InstallLock() { if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle); }
};
Report Install(const Game& g, bool prepareUbisoft) {
    Report r;
    Log("install %s (%s build) version %s", Narrow(g.root).c_str(), g.build == BuildSteam ? "Steam" : g.build == BuildGog ? "GOG" : "unknown", kModVersion);
    if (!g.valid) { Add(r, 'x', "Far Cry 2 wasn't found in that folder (bin\\FarCry2.exe and bin\\Dunia.dll)."); return r; }
    if (GameRunning()) { Add(r, 'x', "Far Cry 2 is running. Close the game first."); return r; }
    InstallLock lock;
    if (!lock.Acquire(g, r)) return r;
    UbisoftExe files;
    if (prepareUbisoft) {
        if (!SupportsUbisoft4GB(g)) { Add(r, 'x', "This option needs the Ubisoft Connect edition with the supported engine layout."); return r; }
        const auto error = files.InspectFiles(g);
        if (!error.empty()) { Add(r, 'x', error); return r; }
    }
    if (g.build == BuildUnknown) Add(r, '!', "This copy uses a different engine header. The mod will check the available features when the game starts.");
    for (const auto& f : kFiles) if (!Payload(f.id).data) { Add(r, 'x', "The launcher is incomplete (missing " + Narrow(f.rel) + ")."); return r; }
    State s = Check(g);
    if (s.unreadableDinput) { Add(r, 'x', "Couldn't read dinput8.dll. Close applications using it and retry."); return r; }
    const Blob proxy = Payload(IDR_DINPUT8);
    std::string proxyHash;
    try { proxyHash = assets::Sha256(proxy.data, proxy.size); }
    catch (const std::exception& e) { Add(r, 'x', e.what()); return r; }
    if (!InstallRuntimeAndAssets(g, proxy, s.foreignDinput, r)) return r;
    if (s.driverPatch == DriverPatch::Stock || s.driverPatch == DriverPatch::Recovery) {
        if (!ChangeDriverPatch(g, DriverOperation::ModInstall, r)) return r;
    } else if (s.driverPatch == DriverPatch::Unsupported || s.driverPatch == DriverPatch::Overridden) {
        Add(r, '!', "Driver sidearm unavailable with the current vehicle files.");
    }
    CreateDirectoryW(Join(g.bin, L"fc2vr_dlss").c_str(), nullptr);
    CreateDirectoryW(Join(g.bin, L"plugins").c_str(), nullptr);
    const auto jackalIni=Join(g.bin,L"plugins\\FC2JackalFix.ini");
    const auto jackalDefaults=Payload(IDR_JACKALINI);
    if (!jackalDefaults.data) { Add(r,'x',"Missing Jackal Fix settings payload."); return r; }
    if (Exists(jackalIni) ? MergeIniDefaults(jackalIni,jackalDefaults)<0 :
        WriteAtomic(jackalIni,jackalDefaults.data,jackalDefaults.size)!=ERROR_SUCCESS) {
        Add(r,'x',"Could not merge Jackal Fix settings.");
        return r;
    }
    for (const auto& f : kFiles) {
        if (f.id == IDR_DINPUT8 || f.id == IDR_OPENXR) continue;
        Blob b = Payload(f.id);
        DWORD e = WriteAtomic(Join(g.bin, f.rel), b.data, b.size);
        if (e) { Add(r, 'x', "Couldn't write " + Narrow(f.rel) + ": " + ErrText(e)); r.accessDenied |= e == ERROR_ACCESS_DENIED; return r; }
    }
    Add(r, '+', "Mod files installed (dinput8.dll, openxr_loader.dll, fc2vr_dlss)");
    Blob ini = Payload(IDR_INI);
    if (!Exists(IniPath(g))) {
        DWORD e = WriteAtomic(IniPath(g), ini.data, ini.size);
        if (e) { Add(r, 'x', "Couldn't write fc2vr.ini: " + ErrText(e)); return r; }
        Add(r, '+', "Settings file created (fc2vr.ini)");
    } else {
        int n = MergeIniDefaults(IniPath(g), ini);
        if (n < 0) { DWORD e=GetLastError(); Add(r, 'x', "Couldn't update fc2vr.ini: " + ErrText(e)); r.accessDenied=e==ERROR_ACCESS_DENIED; return r; }
        Add(r, '+', n ? "Your settings were kept; " + std::to_string(n) + " new option(s) added to fc2vr.ini" : std::string("Your settings in fc2vr.ini were kept"));
    }
    DWORD e = MakeVrExe(g);
    const bool originalLaunch = e != ERROR_SUCCESS;
    if (originalLaunch && prepareUbisoft) Add(r, 'x', "Couldn't verify FarCry2VR.exe. " + ErrText(e));
    else if (originalLaunch) Add(r, '!', "The VR executable copy could not be prepared. Play will use your original FarCry2.exe. " + ErrText(e));
    else Add(r, '+', "FarCry2VR.exe created (the game with 4 GB memory access)");
    std::string rec = std::string("version=") + kModVersion + "\r\nbuild=" + (g.build == BuildSteam ? "steam" : g.build == BuildGog ? "gog" : "unknown") + "\r\n";
    if (SupportsUbisoft4GB(g)) rec += "ubisoft-startup=1\r\n";
    rec += "proxy-sha256=" + proxyHash + "\r\n";
    for (const auto& f : kFiles) rec += "file=" + Narrow(f.rel) + "\r\n";
    rec += originalLaunch ? "launch-exe=original\r\n" : "file=FarCry2VR.exe\r\n";
    for (const auto& name : r.skippedAssets) rec += "optional-skipped=" + name + "\r\n";
    e=WriteAtomic(Join(g.bin, kRecord), rec.data(), rec.size());
    if (e) { Add(r, 'x', "Couldn't write the installation record: " + ErrText(e)); r.accessDenied=e==ERROR_ACCESS_DENIED; return r; }
    if (prepareUbisoft) {
        if (originalLaunch) return r;
        const auto error = files.Apply(g);
        if (!error.empty()) { Add(r, 'x', error); return r; }
        Add(r, '+', "Verified the 4 GB flag on both FarCry2.exe and FarCry2VR.exe.");
    }
    Add(r, '+', std::string("Far Cry 2 VR ") + kModVersion + " is installed");
    return r;
}
// Caller holds the installation lock, including during uninstall.
static bool RestoreUbisoftExe(const Game& g, Report& r) {
    UbisoftExe files;
    auto error = files.InspectFiles(g);
    if (error.empty()) error = files.Restore();
    if (!error.empty()) { Add(r, 'x', error); return false; }
    Add(r, '+', files.backup.empty() ? "No 4 GB backup needs restoring." : "Restored and verified your original FarCry2.exe.");
    return true;
}
Report Uninstall(const Game& g, bool deleteIni) {
    Report r;
    Log("uninstall %s (delete ini %d)", Narrow(g.root).c_str(), deleteIni);
    if (!g.valid) { Add(r, 'x', "Select a Far Cry 2 installation first."); return r; }
    if (GameRunning()) { Add(r, 'x', "Far Cry 2 is running. Close the game first."); return r; }
    InstallLock lock;
    if (!lock.Acquire(g, r)) return r;
    const State s = Check(g);
    if (s.unreadableDinput) { Add(r, 'x', "Couldn't read dinput8.dll. Close applications using it and retry."); return r; }
    if (SupportsUbisoft4GB(g) && (s.backup4GB || !s.error4GB.empty()) && !RestoreUbisoftExe(g, r)) return r;
    if (!ChangeDriverPatch(g,DriverOperation::ModUninstall,r)) return r;
    if (!s.installed && !s.backupPresent && !Exists(Join(g.bin, kRecord)) && !Exists(Join(g.bin, L"fc2vr_assets.txt")) && !Exists(Join(g.bin, SharedRuntimeLedger))) {
        Add(r, '+', "No Far Cry 2 VR installation was found to remove.");
        return r;
    }
    if (!RemoveRuntimeAndAssets(g, s.installed, r)) return r;
    auto del = [&](const std::wstring& rel) -> bool {
        std::wstring p = Join(g.bin, rel);
        if (!Exists(p)) return true;
        if (DeleteFileW(p.c_str())) return true;
        DWORD e = GetLastError(); Add(r, 'x', "Couldn't remove " + Narrow(rel) + ": " + ErrText(e)); r.accessDenied |= e == ERROR_ACCESS_DENIED; return false;
    };
    if (s.foreignDinput) Add(r, '!', "dinput8.dll belongs to another mod and was left in place");
    for (const auto& f : kFiles) if (f.id != IDR_DINPUT8 && f.id != IDR_OPENXR && !del(f.rel)) return r;
    if (SupportsUbisoft4GB(g) && !s.lastStartup.empty() && !del(L"fc2vr_4gb.txt")) return r;
    if (!s.useOriginalExe && !del(L"FarCry2VR.exe")) return r;
    for (const wchar_t* f : { L"fc2vr_dlss\\dlss_host.log", L"fc2vr_dlss\\dlss_host.prev.log", L"fc2vr.log", L"fc2vr_prev.log" }) if (!del(f)) return r;
    { WIN32_FIND_DATAW fd; HANDLE h = FindFirstFileW(Join(g.bin, L"fc2vr_hang_*.txt").c_str(), &fd);
      if (h != INVALID_HANDLE_VALUE) { do del(fd.cFileName); while (FindNextFileW(h, &fd)); FindClose(h); } }
    RemoveDirectoryW(Join(g.bin, L"fc2vr_dlss").c_str());   // only if empty
    Add(r, '+', "Mod files removed");
    if (s.backupPresent) {
        if (s.foreignDinput)
            Add(r, '!', "Kept the current dinput8.dll and the earlier dinput8.dll.fc2vr-backup.");
        else if (MoveFileExW(Join(g.bin, ProxyBackup).c_str(), Join(g.bin, L"dinput8.dll").c_str(), MOVEFILE_WRITE_THROUGH))
            Add(r, '+', "The other mod's dinput8.dll was put back");
        else { Add(r, 'x', "Couldn't restore dinput8.dll.fc2vr-backup: " + ErrText(GetLastError())); return r; }
    }
    if (deleteIni) { if (!del(L"fc2vr.ini")) return r; Add(r, '+', "Settings file removed"); }
    else if (Exists(IniPath(g))) Add(r, '+', "fc2vr.ini was kept (your settings for a later reinstall)");
    // The shared-loader receipt may deliberately mark an identical pre-existing
    // DLL as unowned. Keep that information until the legacy file list is gone.
    if (!del(kRecord) || !del(SharedRuntimeLedger)) return r;
    Add(r, '+', "Far Cry 2 VR is uninstalled. Your save games weren't touched.");
    return r;
}

// result file of an elevated run: "ok=1 denied=0", then one report line per line
static void WriteResult(const std::wstring& path, const Report& r) {
    std::string s = "ok=" + std::to_string(r.ok) + " denied=" + std::to_string(r.accessDenied) + "\n";
    for (auto& l : r.lines) s += l + "\n";
    WriteAtomic(path, s.data(), s.size());
}
static bool ReadResult(const std::wstring& path, Report& r) {
    std::string s; if (!ReadFileAll(path, s) || s.size() < 4) return false;
    r = Report{}; r.ok = s.find("ok=1") == 0; r.accessDenied = s.find("denied=1") != std::string::npos;
    size_t p = s.find('\n'); while (p != std::string::npos && p + 1 < s.size()) { size_t e = s.find('\n', p + 1); r.lines.push_back(s.substr(p + 1, e == std::string::npos ? std::string::npos : e - p - 1)); p = e; }
    return true;
}
static Report Dispatch(const Game& game,const std::string& operation,bool deleteIni) {
    if(operation=="install") return Install(game);
    if(operation=="install-ubi4gb") return Install(game, true);
    if(operation=="restore-ubi4gb") {
        Report r;
        InstallLock lock;
        if (!SupportsUbisoft4GB(game)) Add(r, 'x', "Select your Ubisoft Connect installation.");
        else if (GameRunning()) Add(r, 'x', "Close Far Cry 2 first.");
        else if (lock.Acquire(game, r)) RestoreUbisoftExe(game, r);
        return r;
    }
    if(operation=="uninstall") return Uninstall(game,deleteIni);
    Report result;
    if(operation!="driver-on" && operation!="driver-off") { Add(result,'x',"Unknown launcher operation."); return result; }
    if(!game.valid) { Add(result,'x',"Select a Far Cry 2 installation first."); return result; }
    if(GameRunning()) { Add(result,'x',"Close Far Cry 2 before changing driver sidearm support."); return result; }
    InstallLock lock;
    if(lock.Acquire(game,result))
        ChangeDriverPatch(game,operation=="driver-on" ? DriverOperation::Enable : DriverOperation::Restore,result);
    return result;
}
int ElevatedMain(int argc, wchar_t** argv);   // used by main.cpp
int ElevatedMain(int argc, wchar_t** argv) {
    std::wstring op, game, result; bool delIni = false;
    for (int i = 1; i < argc; ++i) {
        if (!wcscmp(argv[i], L"--op") && i + 1 < argc) op = argv[++i];
        else if (!wcscmp(argv[i], L"--game") && i + 1 < argc) game = argv[++i];
        else if (!wcscmp(argv[i], L"--result") && i + 1 < argc) result = argv[++i];
        else if (!wcscmp(argv[i], L"--delete-ini")) delIni = true;
    }
    Game g = Inspect(game);
    bool savedPrefs = !g.valid || UseGameProfile(g);
    Report r = Dispatch(g,Narrow(op),delIni);
    if (!savedPrefs) r.lines.push_back("! Launcher preferences for this game are available for this session only.");
    if (!result.empty()) WriteResult(result, r);
    return r.ok ? 0 : r.accessDenied ? 3 : 2;
}
static Report RunChild(const Game& g, const std::wstring& exe, const char* op, bool deleteIni, bool elevate) {
    wchar_t tmp[MAX_PATH], result[MAX_PATH];
    const DWORD length = GetTempPathW(MAX_PATH, tmp);
    if (!length || length >= MAX_PATH || !GetTempFileNameW(tmp, L"fc2", 0, result))
        return {false, false, {"x Couldn't create an installer result file."}};
    std::wstring params = L"--op " + Widen(op) + L" " + target::ShortcutArguments(g.root) + L" --result \"" + result + L"\"";
    if (deleteIni) params += L" --delete-ini";
    HANDLE process = nullptr;
    if (elevate) {
        SHELLEXECUTEINFOW sei{ sizeof sei };
        sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
        sei.lpVerb = L"runas"; sei.lpFile = exe.c_str(); sei.lpParameters = params.c_str(); sei.nShow = SW_HIDE;
        if (ShellExecuteExW(&sei)) process = sei.hProcess;
    } else {
        STARTUPINFOW si{sizeof si}; PROCESS_INFORMATION pi{};
        std::wstring command = L"\"" + exe + L"\" " + params;
        if (CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
            CloseHandle(pi.hThread); process = pi.hProcess;
        }
    }
    if (!process) {
        const auto error = GetLastError();
        DeleteFileW(result);
        if (error == ERROR_VIRUS_INFECTED || error == ERROR_VIRUS_DELETED || error == ERROR_ACCESS_DISABLED_BY_POLICY)
            return {false, false, {"x Windows blocked the installer. Check Windows Security > Protection history or your organization's security policy."}};
        return {false, false, {error == ERROR_CANCELLED ? "x Administrator rights were declined." : "x Couldn't start the installer: " + ErrText(error)}};
    }
    DWORD code = 1;
    if (WaitForSingleObject(process, INFINITE) == WAIT_OBJECT_0) GetExitCodeProcess(process, &code);
    CloseHandle(process);
    Report r;
    if (!ReadResult(result, r)) r = {false, false, {"x The installer closed without a result."}};
    else if (code && r.ok) r = {false, false, {"x The installer exited with an error."}};
    DeleteFileW(result);
    return r;
}
Report RunPackageInstaller(const Game& game, const std::wstring& package, bool elevate) {
    return RunChild(game, package, "install", false, elevate);
}
Report RunOperation(const Game& g, const char* op, bool deleteIni) {
    if (!Check(g).needsElevation) {
        Report r = Dispatch(g,op,deleteIni);
        if (!(r.accessDenied && !IsElevated())) return r;
    }
    wchar_t self[MAX_PATH];
    if (!GetModuleFileNameW(nullptr, self, MAX_PATH)) return {false, false, {"x Couldn't locate the installer."}};
    return RunChild(g, self, op, deleteIni, true);
}

// ------------------------------------------------------------ OpenXR discovery
namespace vr {
Preference LoadPreference() {
    return Decode(GetPref(L"Launch", L"XrRuntimeMode", L""), GetPref(L"Launch", L"XrRuntime", L""));
}
void SavePreference(const Preference& pref) {
    SetPref(L"Launch", L"XrRuntime", pref.mode == Mode::Manual ? pref.json : L"");
    SetPref(L"Launch", L"XrRuntimeMode", pref.mode == Mode::Manual ? L"manual" :
            pref.mode == Mode::System ? L"system" : L"auto");
}

static void RunningRuntimes(Scan& scan) {
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return;
    PROCESSENTRY32W entry{sizeof entry};
    for (BOOL more = Process32FirstW(snapshot, &entry); more; more = Process32NextW(snapshot, &entry)) {
        const auto* name = entry.szExeFile;
        if (_wcsicmp(name, L"vrserver.exe") && _wcsicmp(name, L"vrcompositor.exe") &&
            _wcsicmp(name, L"OculusDash.exe") && _wcsicmp(name, L"OVRServer_x64.exe")) continue;
        std::wstring path;
        HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID);
        if (process) {
            wchar_t image[32768];
            DWORD n = _countof(image);
            if (QueryFullProcessImageNameW(process, 0, image, &n)) path.assign(image, n);
            CloseHandle(process);
        }
        // A process can be visible even when its path isn't. In that case
        // keep the signal and look for a registered or installed manifest.
        scan.Observe(name, path);
    }
    CloseHandle(snapshot);
}

Scan Discover(const Preference& pref) {
    Scan scan;
    RunningRuntimes(scan);
    scan.saved = scan.Add(pref.json);
    wchar_t inherited[32768];
    DWORD n = GetEnvironmentVariableW(L"XR_RUNTIME_JSON", inherited, _countof(inherited));
    if (n && n < _countof(inherited)) scan.inherited = scan.Add(inherited);
    scan.inheritedSibling = scan.Sibling(scan.inherited);
    scan.system = scan.Add(xrprobe::RegStr(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Khronos\\OpenXR\\1",
                                          L"ActiveRuntime", KEY_WOW64_32KEY));
    scan.systemSibling = scan.Sibling(scan.system);
    if (!Usable(scan.systemSibling)) scan.systemSibling = scan.Sibling(xrprobe::Active64());
    for (const auto& r : xrprobe::Installed()) {
        if (Usable(r)) scan.Add(r.json);
        else if (Named(r.json, L"steamxr_win64.json")) scan.Sibling(r);
    }
    scan.FindFallbacks();
    if (!Usable(scan.steam)) {
        for (const auto& lib : SteamLibraries()) {
            auto r = scan.Add(Join(lib, L"steamapps\\common\\SteamVR\\steamxr_win32.json"));
            if (Usable(r)) { scan.steam = r; break; }
        }
    }
    if (!Usable(scan.link)) {
        for (REGSAM view : {REGSAM(KEY_WOW64_32KEY), REGSAM(KEY_WOW64_64KEY)}) {
            auto base = xrprobe::RegStr(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Oculus VR, LLC\\Oculus", L"Base", view);
            if (base.empty()) continue;
            auto r = scan.Add(Join(base, L"Support\\oculus-runtime\\oculus_openxr_32.json"));
            if (Usable(r)) { scan.link = r; break; }
        }
    }
    return scan;
}
} // namespace vr

// ---------------------------------------------------------------- launch
bool Launch(const Game& g, const LaunchOptions& o, std::string& err) {
    std::wstring exe = Join(g.bin, L"FarCry2VR.exe");
    std::string receipt;
    ReadFileAll(Join(g.bin, kRecord), receipt);
    if (SupportsUbisoft4GB(g)) {
        UbisoftExe files;
        err = files.InspectFiles(g);
        if (!err.empty()) return false;
        // Only select the original name automatically after an explicit opt-in.
        if (!files.backup.empty()) {
            if (!files.ready() || !Matches(exe, files.prepared)) {
                err = "The Ubisoft 4 GB files no longer match. Reinstall or restore the original EXE first.";
                return false;
            }
            exe = files.path;
            Log("Ubisoft Connect: verified 4 GB access on both launch names");
        }
    }
    if (o.originalExe || RecordValue(receipt, "launch-exe") == "original" || !Exists(exe)) exe = Join(g.bin, L"FarCry2.exe");
    std::wstring cmd = L"\"" + exe + L"\"";
    if (o.skipIntro) cmd += L" -GameProfile_SkipIntroMovies 1";
    if (o.godMode) cmd += L" -GameProfile_GodMode 1";
    if (o.unlimitedAmmo) cmd += L" -GameProfile_UnlimitedAmmo 1";
    if (o.noJam) cmd += L" -GameProfile_UnlimitedReliability 1";
    if (o.allWeapons) cmd += L" -GameProfile_AllWeaponsUnlock 1";
    STARTUPINFOW si{ sizeof si }; PROCESS_INFORMATION pi{};
    std::vector<wchar_t> buf(cmd.begin(), cmd.end()); buf.push_back(0);
    Log("launch: %s (core limit %d)", Narrow(cmd).c_str(), o.coreLimit);
    std::vector<wchar_t> environment;
    // Refresh at Play, including launches from a pinned shortcut. Do not reuse
    // the Overview snapshot if SteamVR started while the launcher was open.
    const auto scan = vr::Discover(o.runtime);
    const auto choice = vr::Choose(o.runtime, scan);
    const bool overrideRuntime = vr::Usable(choice.selected);
    Log("OpenXR: mode=%s SteamVR running=%d Win32=%d Link active=%d saved=%s inherited=%s",
        vr::ModeName(o.runtime.mode), scan.steamRunning, vr::Usable(scan.steam), scan.linkActive,
        Narrow(o.runtime.json).c_str(), Narrow(scan.inherited.json).c_str());
    if (!choice.warning.empty()) Log("OpenXR: %s", choice.warning.c_str());
    Log("launch: OpenXR runtime %s (%s)", overrideRuntime ? Narrow(choice.selected.json).c_str() :
        "Windows loader default, no verified 32-bit selection", choice.reason);
    {
        const auto inherited = GetEnvironmentStringsW();
        if (!inherited) { err = ErrText(GetLastError()); return false; }
        std::vector<std::wstring> entries;
        constexpr wchar_t diamondsKey[] = L"FC2VR_DIAMONDS=";
        for (auto* p = inherited; *p; p += wcslen(p) + 1) {
            if (!_wcsnicmp(p, L"FC2VR_PREFLIGHT_OK=", 19) || !_wcsnicmp(p, L"FC2VR_FLAT=", 11) || !_wcsnicmp(p, L"FC2VR_CONTINUES=", 16)) continue;
            if (!_wcsnicmp(p, diamondsKey, _countof(diamondsKey)-1)) continue;
            if (!_wcsnicmp(p, L"XR_RUNTIME_JSON=", 16)) continue;
            entries.emplace_back(p);
        }
        FreeEnvironmentStringsW(inherited);
        entries.emplace_back(L"FC2VR_PREFLIGHT_OK=1");   // checked here; the mod doesn't ask again
        if (o.flat) entries.emplace_back(L"FC2VR_FLAT=1");
        if (o.unlimitedDiamonds) entries.emplace_back(L"FC2VR_DIAMONDS=1");
        if (overrideRuntime) entries.emplace_back(L"XR_RUNTIME_JSON=" + choice.selected.json);
        std::sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) { return _wcsicmp(a.c_str(), b.c_str()) < 0; });
        for (const auto& entry : entries) environment.insert(environment.end(), entry.c_str(), entry.c_str() + entry.size() + 1);
        if (entries.empty()) environment.push_back(0);
        environment.push_back(0);
    }
    BOOL created = CreateProcessW(exe.c_str(), buf.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT,
                                  environment.empty() ? nullptr : environment.data(), g.bin.c_str(), &si, &pi);
    DWORD cerr = GetLastError();
    if (!created) { err = "Couldn't start the game: " + ErrText(cerr); Log("%s", err.c_str()); return false; }
    // the game doesn't start on more than 16 logical processors: keep it to the first coreLimit of them
    DWORD_PTR procMask = 0, sysMask = 0;
    if (o.coreLimit > 0 && GetProcessAffinityMask(pi.hProcess, &procMask, &sysMask)) {
        DWORD_PTR m = 0; int n = 0;
        for (int b = 0; b < (int)(sizeof(DWORD_PTR) * 8) && n < o.coreLimit; ++b) if (procMask & ((DWORD_PTR)1 << b)) { m |= (DWORD_PTR)1 << b; ++n; }
        if (m && m != procMask) SetProcessAffinityMask(pi.hProcess, m);
    }
    ResumeThread(pi.hThread); CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    return true;
}

// ---------------------------------------------------------------- log collection
std::wstring CollectLogs(const Game& g, std::string& err) {
    wchar_t* desk = nullptr; std::wstring dir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Desktop, 0, nullptr, &desk))) dir = desk;
    CoTaskMemFree(desk);
    if (dir.empty()) { err = "The desktop folder wasn't found."; return {}; }
    SYSTEMTIME st; GetLocalTime(&st);
    wchar_t name[96]; swprintf(name, 96, L"FC2VR-Logs-%04d%02d%02d-%02d%02d%02d.zip", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    std::wstring zipPath = Join(dir, name);
    ZipWriter z; if (!z.Open(zipPath)) { err = "Couldn't create " + Narrow(zipPath); return {}; }
    // system summary
    std::string info = "Far Cry 2 VR launcher " + std::string(kModVersion) + "\r\n";
    { typedef LONG (WINAPI *RtlGetVersion_t)(OSVERSIONINFOW*); OSVERSIONINFOW v{ sizeof v };
      auto f = (RtlGetVersion_t)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion");
      if (f && !f(&v)) info += "Windows " + std::to_string(v.dwMajorVersion) + "." + std::to_string(v.dwMinorVersion) + " build " + std::to_string(v.dwBuildNumber) + "\r\n"; }
    { SYSTEM_INFO si; GetNativeSystemInfo(&si); info += "Logical processors: " + std::to_string(si.dwNumberOfProcessors) + "\r\n";
      MEMORYSTATUSEX ms{ sizeof ms }; GlobalMemoryStatusEx(&ms); info += "RAM: " + std::to_string((unsigned)(ms.ullTotalPhys >> 20)) + " MB\r\n"; }
    { IDXGIFactory1* f = nullptr;
      if (SUCCEEDED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&f))) {
          IDXGIAdapter1* a = nullptr;
          for (UINT i = 0; f->EnumAdapters1(i, &a) == S_OK; ++i) { DXGI_ADAPTER_DESC1 d; a->GetDesc1(&d); info += "GPU " + std::to_string(i) + ": " + Narrow(d.Description) + " (" + std::to_string((unsigned)(d.DedicatedVideoMemory >> 20)) + " MB)\r\n"; a->Release(); }
          f->Release(); } }
    info += "Windows OpenXR default (64-bit registry): " + Narrow(RegString(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Khronos\\OpenXR\\1", L"ActiveRuntime", KEY_WOW64_64KEY)) + "\r\n";
    {
        const auto pref = vr::LoadPreference();
        const auto scan = vr::Discover(pref);
        const auto pick = vr::Choose(pref, scan);
        info += "Windows OpenXR default (32-bit registry): " + Narrow(scan.system.json) + "\r\n";
        info += "Inherited XR_RUNTIME_JSON: " + Narrow(scan.inherited.json) + "\r\n";
        for (const auto& r : xrprobe::Installed()) info += "  registered: " + Narrow(r.json) + " (" + xrprobe::BitsText(r.bits) + ")\r\n";
        for (const auto& r : scan.options) info += "  available for 32-bit: " + Narrow(r.json) + "\r\n";
        info += "Launcher OpenXR preference: " + std::string(vr::ModeName(pref.mode)) + " " + Narrow(pref.json) + "\r\n";
        info += "OpenXR at collection time (see launcher.log for Play): SteamVR running=" +
                std::to_string(scan.steamRunning) + " Link active=" + std::to_string(scan.linkActive) + "\r\n";
        info += "  " + pick.warning + pick.reason + " -> " +
                (vr::Usable(pick.selected) ? Narrow(pick.selected.json) : "(no verified 32-bit runtime)") + "\r\n";
    }
    xrlayers::Choices prefs(g.bin);
    for(const auto& layer:xrlayers::scan())info+=layer.describe(prefs)+"\r\n";
    info+="[XR]\r\nDisabledLayers="+xrlayers::join(prefs.off)+"\r\nKeptLayers="+xrlayers::join(prefs.kept)+"\r\n";
    info += "Game: " + Narrow(g.root) + " (" + (g.store == StoreSteam ? "Steam" : g.store == StoreGog ? "GOG" : g.store == StoreUbisoft ? "Ubisoft Connect" : "retail/custom") + ", Dunia " + (g.build == BuildSteam ? "Steam" : g.build == BuildGog ? "GOG" : "unknown") + ")\r\n";
    State s = Check(g);
    info += "Mod installed: " + std::string(s.installed ? "yes " + s.installedVersion : "no") + ", FarCry2VR.exe: " + (s.vrExe ? "yes" : "no") + ", other dinput8: " + (s.foreignDinput ? "yes" : "no") + "\r\n";
    info += "Launcher run as administrator: " + std::string(IsElevated() ? "yes" : "no") + "\r\n";
    if (g.valid) {
        for (const wchar_t* n : { L"FarCry2.exe", L"FarCry2VR.exe" }) if (Exists(Join(g.bin, n))) info += Narrow(n) + ": " + (vrsetup::LargeAddress(Join(g.bin, n)) ? "4 GB" : "2 GB") + "\r\n";
        LaunchOptions o; o.runtime = vr::LoadPreference();
        const auto needs = FindNeeds(g, s, o);
        info += "Start-up check: " + std::string(needs.lines.empty() ? "ok" : "") + "\r\n";
        for (const auto& l : needs.lines) info += "  - " + l + "\r\n";
        for (const auto& f : needs.files) info += "      " + f + "\r\n";
        std::string list;
        for (const wchar_t* sub : { L"", L"plugins\\", L"fc2vr_dlss\\" }) {
            WIN32_FIND_DATAW fd; HANDLE h = FindFirstFileW(Join(g.bin, std::wstring(sub) + L"*").c_str(), &fd);
            if (h == INVALID_HANDLE_VALUE) continue;
            do {
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
                FILETIME lt{}; SYSTEMTIME t{}; FileTimeToLocalFileTime(&fd.ftLastWriteTime, &lt); FileTimeToSystemTime(&lt, &t);
                char row[96]; snprintf(row, sizeof row, "%12llu  %04d-%02d-%02d %02d:%02d  ", (unsigned long long)fd.nFileSizeHigh << 32 | fd.nFileSizeLow, t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute);
                list += row + Narrow(std::wstring(sub) + fd.cFileName) + "\r\n";
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
        z.Add("files-in-bin.txt", list.data(), list.size());
    }
    info += SystemReport();
    z.Add("system-info.txt", info.data(), info.size());
    int n = 0;
    auto addFile = [&](const std::wstring& path, const std::string& name) { std::string d; if (ReadFileAll(path, d)) { z.Add(name, d.data(), d.size()); ++n; } };
    if (g.valid) {
        for (const wchar_t* f : { L"fc2vr.log", L"fc2vr_prev.log", L"fc2vr_session.txt", L"fc2vr_4gb.txt", L"fc2vr.ini", L"fc2vr_install.txt" }) addFile(Join(g.bin, f), Narrow(f));
        addFile(Join(g.bin, L"fc2vr_dlss\\dlss_host.log"), "dlss_host.log"); addFile(Join(g.bin, L"fc2vr_dlss\\dlss_host.prev.log"), "dlss_host.prev.log");
        WIN32_FIND_DATAW fd; HANDLE h = FindFirstFileW(Join(g.bin, L"fc2vr_hang_*.txt").c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE) { do addFile(Join(g.bin, fd.cFileName), Narrow(fd.cFileName)); while (FindNextFileW(h, &fd)); FindClose(h); }
    }
    addFile(Join(PrefsDir(), L"launcher.log"), "launcher.log");
    wchar_t* docs = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &docs))) addFile(Join(docs, L"My Games\\Far Cry 2\\GamerProfile.xml"), "GamerProfile.xml");
    CoTaskMemFree(docs);
    if (!z.Close()) { err = "Writing the zip failed."; return {}; }
    Log("logs collected: %s (%d files)", Narrow(zipPath).c_str(), n);
    return zipPath;
}

// ---------------------------------------------------------------- the check behind the big button
// The game's own video settings aren't in here: the mod sets them at every start (mod/src/common/vr_setup.h).
void ResetLayers(const Game& g){
    startup::Settings settings;settings.inspect(g.bin);
    settings.plan.layers={};settings.plan.layers.reset=true;
    std::wstring error;
    if(!settings.apply(error))startup::notify(L"The add-ons couldn't be switched on again",error);
    else startup::notify(L"Done",L"All VR add-ons of other programs are on again for Far Cry 2. If one is known to cause trouble, you are asked about it at the next start.");
}
static bool ForgetRuntime(const LaunchOptions& o,const vr::Scan& scan){
    return o.runtime.mode==vr::Mode::Manual && !vr::Usable(scan.saved) && vr::Usable(vr::Choose({},scan).selected);
}
Needs FindNeeds(const Game& g,const State& s,const LaunchOptions& o){
    Needs n;
    if(!g.valid)return n;
    if(!s.installed && s.installedVersion.empty()){n.install=true;return n;}
    if(s.installed && updates::Newer(kModVersion,s.installedVersion)){n.update=true;return n;}
    if(!s.installed)n.files.push_back("dinput8.dll");
    if(!vrsetup::WholeProgram(Join(g.bin,L"FC2VRCheck.exe"),xrprobe::Bits32))n.files.push_back("FC2VRCheck.exe");
    const auto files=vrsetup::CheckFiles(g.bin);
    for(const auto* list:{&files.needed,&files.dlss,&files.fixes})for(const auto& f:*list)n.files.push_back(Narrow(f));
    if(!s.useOriginalExe && !s.vrExe)n.files.push_back("FarCry2VR.exe");
    if(!n.files.empty())n.lines.push_back("Some of the VR mod's files are missing or damaged.");
    // A newer version than this launcher's is left alone. The same version with other contents is an interrupted or mixed install.
    const bool other=s.outdated && s.installedVersion==kModVersion;
    if(other)n.lines.push_back("The VR mod in the game folder isn't the one from this launcher.");
    n.repair=other||!n.files.empty();
    startup::Settings settings;settings.inspect(g.bin);
    std::string text=Narrow(settings.plan.fixes);
    for(size_t at=0,end;at<text.size();at=end+1){   // "bullet, two spaces, text" per line
        end=text.find('\n',at);if(end==std::string::npos)end=text.size();
        auto line=text.substr(at,end-at);
        if(line.compare(0,3,"\xe2\x80\xa2")==0)line.erase(0,line.find_first_not_of(' ',3));
        if(!line.empty())n.lines.push_back(line);
    }
    if(ForgetRuntime(o,vr::Discover(o.runtime)))n.lines.push_back("The VR program you picked in this launcher is gone. The right one is chosen automatically again.");
    n.settings=!text.empty()||(!n.lines.empty()&&!n.repair);
    return n;
}
Ready StartupCheck(void* window,const Game& game,LaunchOptions& o,bool repaired){
    HWND hwnd=static_cast<HWND>(window);
    o.flat=false;
    auto g=Inspect(game.root);
    if(!g.valid || g.build==BuildUnknown || GameRunning()){
        if(!g.valid)startup::notify(L"Far Cry 2 wasn't found",L"The game isn't in this folder any more. On the Overview page, click Browse and choose the Far Cry 2 folder (the one with the bin folder in it).",hwnd);
        else if(GameRunning())startup::notify(L"Far Cry 2 is already running",L"Close the game first, then click the button again.\n\nIf you can't see it, restart the PC.",hwnd);
        else startup::notify(L"This version of Far Cry 2 isn't supported",L"The VR mod needs the current Steam, GOG or Ubisoft Connect version of the game.\n\nWhat to do:\n\n1.  Let your store repair the game:\n"
            L"      \x2022  Steam: right-click Far Cry 2, Properties, Installed Files, Verify integrity of game files\n      \x2022  GOG Galaxy: the settings button next to Play, Manage installation, Verify / Repair\n\n2.  Click the big orange button again.",hwnd);
        return Ready::Stop;
    }
    const auto state=Check(g);
    const startup::Words words{L"Fix and play",L"Play anyway",L"Cancel"};
    auto log=[](const char* what){Log("play: %s",what);};
    // ---- files and settings, in one question
    const auto needs=FindNeeds(g,state,o);
    for(const auto& l:needs.lines)Log("play: found: %s",l.c_str());
    std::wstring extra;
    if(needs.repair){
        std::wstring list;for(const auto& f:needs.files)list+=L"        "+Widen(f)+L"\n";
        if(repaired){
            if(startup::askAgain(hwnd,L"Some of the VR mod's files are missing again",L"The files were just installed, but these are gone or damaged:\n\n"+list+
                L"\nMost likely your antivirus program removed them.\n\nWhat to do:\n\n1.  Open your antivirus program (Windows Security: Virus & threat protection, Protection history).\n\n"
                L"2.  Allow or restore the files, and allow the folder:\n      "+g.bin+L"\n\n3.  Click the big orange button again."))
                {Log("play: files missing after the install, player goes on");}
            else return Ready::Stop;
        }else{
            if(!needs.files.empty())extra+=L"\x2022  Some of the VR mod's files are missing or damaged:\n"+list;
            else extra+=L"\x2022  The VR mod in the game folder isn't the one from this launcher.\n";
            if(state.needsElevation)extra+=L"    (Windows will ask for permission once: click Yes.)\n";
        }
    }
    auto scan=vr::Discover(o.runtime);
    const bool forget=ForgetRuntime(o,scan);
    if(forget)extra+=L"\x2022  The VR program you picked in this launcher is gone. The right one is chosen automatically again.\n";
    const auto answer=startup::resolve(g.bin,hwnd,false,words,extra,log);
    if(answer==startup::Answer::Cancel)return Ready::Stop;
    if(answer==startup::Answer::Fixed){
        if(forget){o.runtime={};vr::SavePreference(o.runtime);}
        if(needs.repair&&!repaired)return Ready::Repair;
    }
    // ---- the program that connects the headset
    if(vrsetup::IniInt(g.bin,L"VR",L"Enable",1)){
        bool flat=false;
        if(!startup::runtimeReady(hwnd,words,[&]{scan=vr::Discover(o.runtime);return vr::Usable(vr::Choose(o.runtime,scan).selected);},flat)){Log("play: no 32-bit OpenXR runtime, cancelled");return Ready::Stop;}
        o.flat=flat;
        const auto choice=vr::Choose(o.runtime,scan);
        // The OpenXR loader ignores XR_RUNTIME_JSON in a program run as administrator: only Windows' own 32-bit setting counts then.
        if(!flat&&IsElevated()&&!vr::Same(choice.selected.json,scan.system.json)){
            Log("play: run as administrator, %s can't be chosen for the game",Narrow(choice.selected.json).c_str());
            if(!startup::askAgain(hwnd,L"Please don't run the launcher as administrator",vrsetup::AdminSteps(true)))return Ready::Stop;
        }
    }
    // ---- the player's own choice of the original program, which may only get 2 GB
    const auto vrExe=Join(g.bin,L"FarCry2VR.exe"),original=Join(g.bin,L"FarCry2.exe");
    if(o.originalExe&&Exists(vrExe)&&!vrsetup::LargeAddress(original)){
        int a=askbox::Ask(hwnd,nullptr,vrsetup::Title,L"The original FarCry2.exe can run out of memory in VR",
            L"In Startup settings, \"Launch the original FarCry2.exe\" is on. That program can only use 2 GB of memory, so the game may crash in VR.\n\n"
            L"FarCry2VR.exe is the same game with 4 GB. Your save games and settings are the same.",
            {{startup::BtnFix,L"Use the 4 GB version"},{startup::BtnStart,L"Play anyway"},{startup::BtnQuit,L"Cancel"}},startup::BtnFix,startup::BtnQuit);
        if(a==startup::BtnQuit)return Ready::Stop;
        if(a==startup::BtnFix)o.originalExe=false;
    }
    Log("play: ready%s",o.flat?", without VR":"");
    return Ready::Go;
}
} // namespace fc2
