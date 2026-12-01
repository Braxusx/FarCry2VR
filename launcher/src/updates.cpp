#include "updates.h"
#include "assets/assets.h"
#include "launch_target.h"
#include <windows.h>
#include <winhttp.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <memory>

namespace fc2::updates {
namespace {
struct CloseHttp { void operator()(void* h) const { WinHttpCloseHandle(h); } };
using Http = std::unique_ptr<void, CloseHttp>;
bool Fetch(bool asset, const std::string& path, size_t limit, std::string& body, std::string& error) {
    body.clear();
    error = "Couldn't reach GitHub. Check your connection and try again.";
    Http session(WinHttpOpen(L"FarCry2VR-Launcher", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session || !WinHttpSetTimeouts(session.get(), 3000, 5000, 5000, asset ? 30000 : 8000)) return false;
    Http connection(WinHttpConnect(session.get(), asset ? L"github.com" : L"api.github.com", INTERNET_DEFAULT_HTTPS_PORT, 0));
    if (!connection) return false;
    Http request(WinHttpOpenRequest(connection.get(), L"GET", Widen(path).c_str(), nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
    if (!request) return false;
    DWORD policy = asset ? WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP : WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    if (!WinHttpSetOption(request.get(), WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof policy)) return false;
    const wchar_t* headers = asset ? L"Accept: application/octet-stream\r\n" : L"Accept: application/vnd.github+json\r\n";
    if (!WinHttpSendRequest(request.get(), headers, DWORD(-1), nullptr, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.get(), nullptr)) return false;
    DWORD status = 0, length = sizeof status;
    if (!WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &status, &length, WINHTTP_NO_HEADER_INDEX)) return false;
    if (status != 200) {
        error = "GitHub returned HTTP " + std::to_string(status) + ". Try again later.";
        return false;
    }
    if (asset) body.reserve(limit);
    char buffer[32768];
    for (;;) {
        DWORD count = 0;
        if (!WinHttpReadData(request.get(), buffer, sizeof buffer, &count)) return false;
        if (!count) return true;
        if (count > limit - body.size()) { error = "The GitHub response exceeded its expected size."; return false; }
        body.append(buffer, count);
    }
}
bool Lookup(const std::string& endpoint, Release& release, std::string& json, std::string& error) {
    if (!Fetch(false, "/repos" + std::string(Repo) + "/releases/" + endpoint, MaxMetadata, json, error)) return false;
    if (!ParseRelease(json, release)) { error = "The release is missing a verifiable Far Cry 2 VR launcher."; return false; }
    error.clear();
    return true;
}

struct File {
    HANDLE h;
    explicit File(HANDLE handle) : h(handle) {}
    File(const File&) = delete;
    ~File() { if (h != INVALID_HANDLE_VALUE) CloseHandle(h); }
    bool Read(size_t limit, std::string& data) const {
        LARGE_INTEGER size;
        if (h == INVALID_HANDLE_VALUE || !GetFileSizeEx(h, &size) || size.QuadPart <= 0 ||
            static_cast<std::uint64_t>(size.QuadPart) > limit) return false;
        data.resize(static_cast<size_t>(size.QuadPart));
        DWORD read = 0;
        return ReadFile(h, data.data(), DWORD(data.size()), &read, nullptr) && read == data.size();
    }
};
HANDLE OpenRead(const std::wstring& path) {
    return CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
}
bool Store(const std::wstring& path, const std::string& bytes, const std::wstring& source = {}) {
    // Per-process staging keeps simultaneous Steam and GOG downloads independent.
    auto tmp = path + L"." + std::to_wstring(GetCurrentProcessId()) + L"." + std::to_wstring(GetCurrentThreadId());
    if (!source.empty()) tmp += L".exe";
    if (WriteAtomic(tmp, bytes.data(), bytes.size())) return false;
    if (!source.empty()) {
        IAttachmentExecute* attachment = nullptr;
        HRESULT status = CoCreateInstance(CLSID_AttachmentServices, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&attachment));
        if (SUCCEEDED(status)) {
            status = attachment->SetLocalPath(tmp.c_str());
            if (SUCCEEDED(status)) status = attachment->SetSource(source.c_str());
            if (SUCCEEDED(status)) status = attachment->Save();
            attachment->Release();
        }
        if (FAILED(status)) { DeleteFileW(tmp.c_str()); return false; }
    }
    if (MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
    const DWORD error = GetLastError();
    DeleteFileW(tmp.c_str());
    // Another launcher can already hold the destination open. The caller still
    // verifies that exact file before use, after our own attachment check passed.
    return !source.empty() && (error == ERROR_SHARING_VIOLATION || error == ERROR_ACCESS_DENIED);
}
bool Matches(const std::string& bytes, const Release& release) {
    return bytes.size() == release.size && assets::Sha256(bytes.data(), bytes.size()) == release.digest;
}
Report Failure(const std::string& reason) { return {false, false, {"x " + reason}}; }
bool ReadReceipt(const std::wstring& path, const std::string& version, Release& release) {
    std::string json;
    return File(OpenRead(path)).Read(MaxMetadata, json) && ParseRelease(json, release) && release.version == version;
}
std::unique_ptr<File> VerifiedPackage(const std::wstring& path, const Release& release) {
    auto file = std::make_unique<File>(OpenRead(path));
    std::string bytes;
    return file->Read(release.size, bytes) && Matches(bytes, release) ? std::move(file) : nullptr;
}
bool HasProductVersion(const std::wstring& path, const std::string& version) {
    const auto size = GetFileVersionInfoSizeW(path.c_str(), nullptr);
    std::vector<BYTE> info(size);
    VS_FIXEDFILEINFO* fixed = nullptr;
    UINT length = 0;
    if (!size || !GetFileVersionInfoW(path.c_str(), 0, size, info.data()) ||
        !VerQueryValueW(info.data(), L"\\", reinterpret_cast<void**>(&fixed), &length) ||
        length < sizeof(*fixed) || fixed->dwSignature != VS_FFI_SIGNATURE) return false;
    const auto major = fixed->dwProductVersionMS, minor = fixed->dwProductVersionLS;
    const auto resource = std::to_string(HIWORD(major)) + "." + std::to_string(LOWORD(major)) + "." +
        std::to_string(HIWORD(minor)) + "." + std::to_string(LOWORD(minor));
    return !Newer(resource, version) && !Newer(version, resource);
}
}

bool CheckLatest(Release& release, std::string& error) {
    std::string json;
    return Lookup("latest", release, json, error);
}

bool OpenUpdatedLauncher(const std::wstring& gameFolder, int show, void* parentWindow) {
    const auto base = LauncherDataDir();
    if (base.empty()) return false;
    const auto prefix = base + L"\\updates\\FarCry2VR-";
    WIN32_FIND_DATAW entry{};
    HANDLE search = FindFirstFileW((prefix + L"*.json").c_str(), &entry);
    if (search == INVALID_HANDLE_VALUE) return false;
    std::string newest = kModVersion;
    do {
        const std::string name = Narrow(entry.cFileName);
        const std::string stem = "FarCry2VR-";
        if (!(entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && name.size() > stem.size() + 5 &&
            name.compare(0, stem.size(), stem) == 0 && name.compare(name.size() - 5, 5, ".json") == 0) {
            const auto version = name.substr(stem.size(), name.size() - stem.size() - 5);
            if (Newer(version, newest)) newest = version;
        }
    } while (FindNextFileW(search, &entry));
    FindClose(search);
    if (newest == kModVersion) return false;
    const auto releasePath = prefix + Widen(newest);
    Release release;
    if (!ReadReceipt(releasePath + L".json", newest, release)) return false;
    // Never use a per-user receipt as the authority for an elevated process.
    if (IsUserAnAdmin()) {
        Release official;
        std::string json, error;
        if (!Lookup("tags/v" + newest, official, json, error) || official.version != newest ||
            official.digest != release.digest || official.size != release.size) return false;
    }
    const auto package = releasePath + L"-" + Widen(release.digest) + L".exe";
    const auto lease = VerifiedPackage(package, release);
    if (!lease || !HasProductVersion(package, newest)) return false;
    const auto args = gameFolder.empty() ? std::wstring{} : target::ShortcutArguments(gameFolder);
    const auto dir = package.substr(0, package.find_last_of(L"\\"));
    SHELLEXECUTEINFOW open{sizeof(open)};
    open.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    open.hwnd = static_cast<HWND>(parentWindow);
    open.lpVerb = L"open"; open.lpFile = package.c_str(); open.lpParameters = args.c_str();
    open.lpDirectory = dir.c_str(); open.nShow = show;
    return ShellExecuteExW(&open) != FALSE;
}

Report InstallVersion(const Game& game, const std::string& version, const Release& latest) {
    if (!game.valid || !ValidVersion(version)) return Failure("Couldn't identify the requested version.");
    if (GameRunning()) return Failure("Close Far Cry 2 before changing the installation.");
    const State state = Check(game);
    if (Newer(state.installedVersion, version)) return Failure("A newer version is already installed in this game folder.");
    if (version == kModVersion) return RunOperation(game, "install", false);
    const auto base = LauncherDataDir();
    if (base.empty()) return Failure("Couldn't find the launcher download folder.");
    const auto dir = base + L"\\updates";
    if (!CreateDirectoryW(dir.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS)
        return Failure("Couldn't create the launcher download folder.");
    const auto prefix = dir + L"\\FarCry2VR-" + Widen(version);
    const auto receipt = prefix + L".json";
    Release release;
    std::string json, error;
    const bool online = latest.version == version;
    bool trusted = online;
    if (online) release = latest;
    else if (state.needsElevation || IsUserAnAdmin() || !ReadReceipt(receipt, version, release)) {
        if (!Lookup("tags/v" + version, release, json, error)) return Failure(error);
        trusted = true;
    }
    if (release.version != version) return Failure("The release tag doesn't match the selected version.");
    const auto package = prefix + L"-" + Widen(release.digest) + L".exe";
    // Hold a read-only lease from verification through child exit.
    auto file = VerifiedPackage(package, release);
    if (!file) {
        // An offline receipt alone never authorizes a new download.
        if (!trusted) {
            Release official;
            if (!Lookup("tags/v" + version, official, json, error)) return Failure(error);
            if (official.version != version || official.digest != release.digest || official.size != release.size)
                return Failure("The cached release details differ from GitHub. Check for updates again.");
            trusted = true;
        }
        std::string bytes;
        if (!Fetch(true, AssetPath(version), release.size, bytes, error)) return Failure(error);
        if (!Matches(bytes, release)) return Failure("The download failed its SHA-256 check. Try Update again.");
        // A second launcher may already have installed the same verified package in the cache.
        const auto url = Widen("https://github.com" + AssetPath(version));
        if (!Store(package, bytes, url))
            return Failure("Couldn't save the update. Check free disk space and Windows Security > Protection history, then retry Update.");
        file = VerifiedPackage(package, release);
        if (!file) return Failure("The downloaded installer is missing or changed. Check Windows Security > Protection history, then retry Update.");
    }
    if (!HasProductVersion(package, version)) return Failure("The downloaded launcher's version doesn't match its release.");
    if (Newer(Check(game).installedVersion, version)) return Failure("A newer version is already installed in this game folder.");
    auto report = RunPackageInstaller(game, package, state.needsElevation);
    if (report.accessDenied && !state.needsElevation && !IsUserAnAdmin()) {
        if (!trusted) {
            Release official;
            if (!Lookup("tags/v" + version, official, json, error)) return Failure(error);
            if (official.version != version || official.digest != release.digest || official.size != release.size)
                return Failure("Couldn't verify the package for administrator installation.");
        }
        report = RunPackageInstaller(game, package, true);
    }
    if (report.ok) {
        const auto installed = Check(game);
        if (!installed.installed || installed.installedVersion != version)
            return Failure("The installer finished but the selected game folder could not be verified.");
        // Publish the per-version receipt only after a successful installation.
        // Keeping one per release prevents simultaneous Steam/GOG updates from rolling back the launcher.
        Release saved;
        if ((trusted && Store(receipt, release.metadata)) ||
            (ReadReceipt(receipt, version, saved) && saved.digest == release.digest && saved.size == release.size)) {
            report.reopenLauncher = Newer(version, kModVersion);
        } else {
            report.lines.push_back("! The mod is installed. Click Update again to finish updating the launcher.");
        }
    }
    return report;
}
}
