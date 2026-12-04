#include "install.h"
#include "assets.h"
#include "../payload_ids.h"
#include <windows.h>
#include <objbase.h>
#include <algorithm>
#include <charconv>
#include <fstream>
#include <limits>
#include <optional>
#include <sstream>
#include <set>
#include <string_view>
#include <system_error>

namespace fc2 {
namespace {
namespace fs = std::filesystem;
constexpr auto Ledger = L"fc2vr_assets.txt";
constexpr auto Original = L".fc2vr-original";
constexpr auto OpenXrName = "openxr_loader.dll";
constexpr assets::AssetFile RetiredFitAvatar{"fc2vr_fit_avatar.bin",293230,
    "959e2fc0797cd7e1299c5d4a5983c5eafcc8fc5704f6db94107f7a2e9d897213",""};
// No number means the launcher created the file. Zero names the original
// unnumbered backup used by existing installations.
using Owners = std::map<std::string, std::optional<unsigned>>;
void LastError(const std::string& operation) {
    throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), operation);
}
bool Present(const fs::path& path) {
    DWORD attr = GetFileAttributesW(path.c_str());
    if (attr != INVALID_FILE_ATTRIBUTES)
        return true;
    DWORD err = GetLastError();
    if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND)
        return false;
    LastError("Check " + path.filename().string());
    return false;
}
fs::path Backup(fs::path path, unsigned number, const wchar_t* suffix = Original) {
    path += suffix;
    if (number)
        path += L"." + std::to_wstring(number);
    return path;
}
unsigned AvailableBackup(const fs::path& target, const wchar_t* suffix = Original) {
    unsigned number = 0;
    while (Present(Backup(target, number, suffix))) {
        if (number == std::numeric_limits<unsigned>::max())
            throw std::runtime_error("No available backup name for " + target.filename().string());
        ++number;
    }
    return number;
}
Owners ReadOwners(const fs::path& bin, bool shared = false) {
    const fs::path ledger = bin / (shared ? SharedRuntimeLedger : Ledger);
    if (!Present(ledger))
        return {};
    std::ifstream file(ledger, std::ios::binary);
    std::string line;
    if (!std::getline(file, line) || line != "Far Cry 2 VR assets 1")
        throw std::runtime_error("Could not read " + ledger.filename().string());
    Owners result;
    while (std::getline(file, line)) {
        auto at = line.find(' ');
        if (at == std::string::npos)
            throw std::runtime_error("Invalid asset ownership record.");
        auto verb = line.substr(0, at), name = line.substr(at + 1);
        bool known = shared ? name == OpenXrName : name == RetiredFitAvatar.name || std::any_of(std::begin(assets::Outputs), std::end(assets::Outputs),
                                 [&](const auto& f) { return name == f.name; });
        std::optional<unsigned> backup;
        if (verb == "restore") {
            backup = 0;
        } else if (verb.compare(0, 8, "restore.") == 0) {
            unsigned number = 0;
            const char* end = verb.data() + verb.size();
            auto parsed = std::from_chars(verb.data() + 8, end, number);
            if (parsed.ec != std::errc{} || parsed.ptr != end || number == 0)
                throw std::runtime_error("Invalid asset backup number.");
            backup = number;
        } else if (verb != "created") {
            throw std::runtime_error("Invalid asset ownership record.");
        }
        if (!known || !result.emplace(name, backup).second)
            throw std::runtime_error("Invalid asset ownership record.");
    }
    if (!file.eof())
        throw std::runtime_error("Could not finish reading " + ledger.filename().string());
    return result;
}
void Write(const fs::path& path, const void* bytes, size_t size) {
    DWORD error = WriteAtomic(path.wstring(), bytes, size);
    if (error)
        throw std::system_error(error, std::system_category(), "Write " + path.filename().string());
}
std::string OwnershipRecord(const Owners& owners) {
    std::string text = "Far Cry 2 VR assets 1\n";
    for (const auto& [name, backup] : owners) {
        std::string verb = backup ? "restore" : "created";
        if (backup && *backup)
            verb += "." + std::to_string(*backup);
        text += verb + " " + name + "\n";
    }
    return text;
}
void SaveOwners(const fs::path& bin, const Owners& owners) {
    const auto text = OwnershipRecord(owners);
    Write(bin / Ledger, text.data(), text.size());
}
// Private fitting-room previews recorded this generated mesh in the normal asset ledger.
// Consume that record only after any original file has been restored or left in place.
void RetireFitAvatar(const fs::path& bin,Owners& owners,Report& report) {
    const auto record=owners.find(RetiredFitAvatar.name);
    if(record==owners.end())return;
    const auto target=bin/RetiredFitAvatar.name;
    const auto backup=record->second ? Backup(target,*record->second) : fs::path{};
    if(Present(target) && !assets::Matches(target,RetiredFitAvatar,false)) {
        report.lines.push_back("+ Kept your replacement calibration mesh and any saved original.");
    } else if(!backup.empty() && Present(backup)) {
        if(!MoveFileExW(backup.c_str(),target.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))
            LastError("Restore original calibration mesh");
    } else if(backup.empty() && Present(target) && !DeleteFileW(target.c_str())) {
        LastError("Remove retired calibration mesh");
    }
    owners.erase(record);
    SaveOwners(bin,owners);
}
class TemporaryFiles {
    std::vector<fs::path> paths;

  public:
    fs::path New(const fs::path& bin) {
        GUID id{};
        wchar_t name[40];
        if (FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id, name, 40))
            throw std::runtime_error("Could not allocate an asset staging file.");
        auto path = bin / (std::wstring(L".fc2vr-") + name + L".tmp");
        HANDLE h =
            CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE)
            LastError("Create an asset staging file");
        CloseHandle(h);
        paths.push_back(path);
        return path;
    }
    void Keep(const fs::path& path) {
        paths.erase(std::remove(paths.begin(), paths.end(), path), paths.end());
    }
    ~TemporaryFiles() {
        for (const auto& path : paths)
            DeleteFileW(path.c_str());
    }
};
struct Change {
    fs::path target, ready, previous, original;
    bool promoted = false;
};
bool KnownPreviousAsset(const fs::path& target, const assets::AssetFile& file) {
    static const assets::AssetFile mortarV1{"fc2vr_native_mortar_pose.bin", 1624,
        "7e9ad9b3a29dca3b8c2533ff6b48b54788deb06beceb066a59b31d1d2af256e7",
        "94b117b49b267e50f4886dd76a24ec2d626a9777febabc142b38d5135d5add67"};
    return assets::Matches(target, file)
        || (std::string_view(file.name) == mortarV1.name && assets::Matches(target, mortarV1));
}
fs::path ModifiedBackup(const fs::path& target) {
    constexpr auto suffix = L".fc2vr-modified";
    return Backup(target, AvailableBackup(target, suffix), suffix);
}
void CheckAccess(const fs::path& path, DWORD access) {
    HANDLE handle = CreateFileW(path.c_str(), access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) LastError("Access " + path.filename().string());
    CloseHandle(handle);
}
struct SharedLoader {
    Blob payload;
    Owners owners;
    bool hadLedger = false, present = false, current = false, known = false;
};
SharedLoader InspectLoader(const fs::path& bin) {
    SharedLoader loader;
    loader.payload = Payload(IDR_OPENXR);
    if (!loader.payload.data) throw std::runtime_error("The launcher has no OpenXR loader.");
    loader.hadLedger = Present(bin / SharedRuntimeLedger);
    loader.owners = ReadOwners(bin, true);
    const auto target = bin / OpenXrName;
    loader.present = Present(target);
    if (loader.present) {
        CheckAccess(target, GENERIC_READ);
        const auto digest = assets::Sha256(loader.payload.data, loader.payload.size);
        loader.current = assets::Matches(target, {OpenXrName, loader.payload.size, digest.c_str(), digest.c_str()});
        // 1.0.4 and 1.1 shipped these exact bytes. Their install receipts named
        // the dependency without recording a backup or the installed digest.
        static const assets::AssetFile released{OpenXrName, 1896448,
            "9d8ab7b42154e225f36393e0ad634120f75089b307f57bc35d14e37145c599bf", ""};
        loader.known = loader.current || assets::Matches(target, released, false);
    }
    if (!loader.hadLedger && (!loader.present || loader.known)) {
        std::ifstream old(bin / "fc2vr_install.txt");
        for (std::string line; std::getline(old, line);) {
            if (line == "file=openxr_loader.dll") {
                loader.owners.emplace(OpenXrName, std::nullopt);
                break;
            }
        }
    }
    return loader;
}
void Promote(const fs::path& bin, const Blob& proxy, bool foreignProxy, const Owners& owners,
             const Owners& originalOwners, const std::vector<const assets::AssetFile*>& missing,
             const assets::Files& files, Report& report) {
    TemporaryFiles temporary;
    std::vector<Change> plan;
    auto stage = [&](const fs::path& target, const void* data, size_t size, fs::path backup) {
        Change change{target, temporary.New(bin), {}, std::move(backup)};
        Write(change.ready, data, size);
        if (Present(target)) {
            CheckAccess(target, DELETE);
            change.previous = temporary.New(bin);
            if (!CopyFileW(target.c_str(), change.previous.c_str(), FALSE))
                LastError("Stage original " + target.filename().string());
        }
        plan.push_back(std::move(change));
    };
    auto loader = InspectLoader(bin);
    auto shared = loader.owners;
    const auto loaderPath = bin / OpenXrName;
    fs::path loaderBackup;
    if (!loader.current) {
        if (!loader.present) {
            shared.try_emplace(OpenXrName, std::nullopt);
        } else {
            auto owned = shared.find(OpenXrName);
            if (owned == shared.end() || (!loader.known && !owned->second))
                shared[OpenXrName] = AvailableBackup(loaderPath);
            const auto original = shared.at(OpenXrName);
            if (original && !Present(Backup(loaderPath, *original)))
                loaderBackup = Backup(loaderPath, *original);
            else if (!loader.known)
                loaderBackup = ModifiedBackup(loaderPath);
        }
    }
    // A separate receipt lets older launchers continue to read the asset ledger.
    // An empty shared receipt explicitly identifies a pre-existing identical loader.
    if (!loader.hadLedger || shared != loader.owners) {
        const auto record = OwnershipRecord(shared);
        stage(bin / SharedRuntimeLedger, record.data(), record.size(), {});
    }
    // If Windows stops the installer between replacements, the new DLL can
    // still use the prior pose format. The old DLL cannot use the new one.
    const fs::path dll = bin / "dinput8.dll";
    fs::path proxyBackup;
    if (foreignProxy)
        proxyBackup = Present(bin / ProxyBackup) ? ModifiedBackup(dll) : bin / ProxyBackup;
    stage(dll, proxy.data, proxy.size, proxyBackup);
    if (!loader.current) stage(loaderPath, loader.payload.data, loader.payload.size, loaderBackup);
    for (const auto* file : missing) {
        const auto target = bin / file->name;
        fs::path backup;
        if (Present(target)) {
            if (auto number = owners.at(file->name); number && !Present(Backup(target, *number)))
                backup = Backup(target, *number);
            else if (originalOwners.count(file->name) && !KnownPreviousAsset(target, *file))
                backup = ModifiedBackup(target);
        }
        const auto& bytes = files.at(file->name);
        stage(target, bytes.data(), bytes.size(), backup);
    }
    // Staging and archive verification finish before the first replacement.
    // The durable ledger lets Repair or Uninstall recover after process exit.
    const bool hadLedger = Present(bin / Ledger);
    if (owners != originalOwners)
        SaveOwners(bin, owners);
    try {
        for (auto& change : plan) {
            if (!change.original.empty()) {
                if (!MoveFileExW(change.previous.c_str(), change.original.c_str(), MOVEFILE_WRITE_THROUGH))
                    LastError("Preserve " + change.target.filename().string());
                change.previous = change.original;
            }
            DWORD flags = MOVEFILE_WRITE_THROUGH | (change.previous.empty() ? 0 : MOVEFILE_REPLACE_EXISTING);
            if (!MoveFileExW(change.ready.c_str(), change.target.c_str(), flags))
                LastError("Install " + change.target.filename().string());
            change.promoted = true;
        }
    } catch (...) {
        bool recovered = true;
        for (auto i = plan.rbegin(); i != plan.rend(); ++i) {
            if (!i->promoted)
                continue;
            if (i->previous.empty()) {
                if (!DeleteFileW(i->target.c_str()))
                    recovered = false;
            } else if (!MoveFileExW(i->previous.c_str(), i->target.c_str(),
                                    MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
                temporary.Keep(i->previous);
                recovered = false;
            }
        }
        if (!recovered)
            throw std::runtime_error("Windows could not restore every file. Close the game and run Repair.");
        if (owners != originalOwners) {
            if (hadLedger) SaveOwners(bin, originalOwners);
            else if (!DeleteFileW((bin / Ledger).c_str())) LastError("Restore asset ownership");
        }
        throw;
    }
    for (const auto& change : plan)
        if (!change.original.empty())
            report.lines.push_back("+ Preserved " + change.target.filename().string()
                                   + " as " + change.original.filename().string());
}
void Fail(Report& report, const std::exception& e) {
    report.ok = false;
    report.lines.push_back(std::string("x Could not prepare the local VR assets. ") + e.what());
    auto error = dynamic_cast<const std::system_error*>(&e);
    if (error && error->code().value() == ERROR_ACCESS_DENIED)
        report.accessDenied = true;
}
} // namespace
bool GameAssetsCurrent(const Game& game) {
    try {
        if (!InspectLoader(game.bin).current) return false;
        std::set<std::string> skipped;
        std::ifstream record(fs::path(game.bin) / "fc2vr_install.txt");
        for (std::string line; std::getline(record, line);)
            if (line.rfind("optional-skipped=", 0) == 0) skipped.insert(line.substr(17));
        for (const auto& f : assets::Outputs)
            if (!skipped.count(f.name) && !assets::Matches(fs::path(game.bin) / f.name, f))
                return false;
        return true;
    } catch (const std::exception&) {
        return false;
    }
}
bool InstallRuntimeAndAssets(const Game& game, const Blob& proxy, bool foreignProxy, Report& report) {
    try {
        fs::path bin = game.bin;
        auto owners = ReadOwners(bin), originalOwners = owners;
        std::vector<const assets::AssetFile*> missing;
        for (const auto& f : assets::Outputs) {
            fs::path path = bin / f.name;
            if (assets::Matches(path, f, false))
                continue;
            missing.push_back(&f);
        }
        auto files = missing.empty() ? assets::Files{} : assets::Generate(game.root, report.lines);
        std::vector<const assets::AssetFile*> ready;
        for (const auto* file : missing) {
            if (!files.count(file->name)) {
                report.skippedAssets.push_back(file->name);
                continue;
            }
            const fs::path path = bin / file->name;
            if (!owners.count(file->name))
                owners.emplace(file->name, Present(path) ? std::optional<unsigned>{AvailableBackup(path)} : std::nullopt);
            ready.push_back(file);
        }
        Promote(bin, proxy, foreignProxy, owners, originalOwners, ready, files, report);
        RetireFitAvatar(bin,owners,report);
        if (!ready.empty()) report.lines.push_back("+ Installed available VR poses, props and sounds");
        if (!report.skippedAssets.empty()) report.lines.push_back("! Some optional VR assets were unavailable in this copy. Reinstall can retry them.");
        return true;
    } catch (const std::exception& e) {
        Fail(report, e);
        return false;
    }
}
bool RemoveRuntimeAndAssets(const Game& game, bool removeProxy, Report& report) {
    try {
        const fs::path bin = game.bin;
        auto owners = ReadOwners(bin);
        RetireFitAvatar(bin,owners,report);
        struct Removal { fs::path target, backup; };
        std::vector<Removal> plan;
        auto queue = [&](fs::path target, fs::path backup = {}) {
            if (Present(target)) CheckAccess(target, DELETE);
            if (!backup.empty()) CheckAccess(backup, DELETE);
            plan.push_back({std::move(target), std::move(backup)});
        };
        if (removeProxy) queue(bin / "dinput8.dll");
        const auto loader = InspectLoader(bin);
        if (auto owner = loader.owners.find(OpenXrName); owner != loader.owners.end()) {
            const auto target = bin / OpenXrName;
            const auto original = owner->second ? Backup(target, *owner->second) : fs::path{};
            if (loader.present && !loader.known)
                report.lines.push_back("! Kept your replacement openxr_loader.dll and any saved original.");
            else if (owner->second && Present(original)) queue(target, original);
            else if (!owner->second && loader.present) queue(target);
        }
        for (const auto& f : assets::Outputs) {
            auto it = owners.find(f.name);
            if (it == owners.end()) continue;
            const auto target = bin / f.name;
            const auto backup = it->second ? Backup(target, *it->second) : fs::path{};
            const bool present = Present(target);
            if (it->second && !Present(backup)) continue;
            if (present) {
                CheckAccess(target, GENERIC_READ);
                if (!KnownPreviousAsset(target, f)) {
                    report.lines.push_back(std::string("! Kept your modified ") + f.name +
                        (it->second ? " and its backup " + backup.filename().string() : ""));
                    continue;
                }
            }
            if (present || it->second) queue(target, backup);
        }
        if (Present(bin / Ledger)) queue(bin / Ledger);
        // Check every owned file first. Remove the runtime before its poses and
        // keep the ownership record until all recoverable originals are back.
        for (const auto& item : plan) {
            if (!item.backup.empty()) {
                if (!MoveFileExW(item.backup.c_str(), item.target.c_str(),
                                 MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
                    LastError("Restore " + item.target.filename().string());
            } else if (!DeleteFileW(item.target.c_str())) {
                LastError("Remove " + item.target.filename().string());
            }
        }
        return true;
    } catch (const std::exception& e) {
        Fail(report, e);
        return false;
    }
}
} // namespace fc2
