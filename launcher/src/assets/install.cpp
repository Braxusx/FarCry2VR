#include "install.h"
#include "assets.h"
#include <windows.h>
#include <objbase.h>
#include <algorithm>
#include <charconv>
#include <fstream>
#include <limits>
#include <optional>
#include <sstream>
#include <system_error>

namespace fc2 {
namespace {
namespace fs = std::filesystem;
constexpr auto Ledger = L"fc2vr_assets.txt";
constexpr auto Original = L".fc2vr-original";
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
fs::path Backup(fs::path path, unsigned number) {
    path += Original;
    if (number)
        path += L"." + std::to_wstring(number);
    return path;
}
unsigned AvailableBackup(const fs::path& target) {
    unsigned number = 0;
    while (Present(Backup(target, number))) {
        if (number == std::numeric_limits<unsigned>::max())
            throw std::runtime_error("No available backup name for " + target.filename().string());
        ++number;
    }
    return number;
}
Owners ReadOwners(const fs::path& bin) {
    if (!Present(bin / Ledger))
        return {};
    std::ifstream file(bin / Ledger, std::ios::binary);
    std::string line;
    if (!std::getline(file, line) || line != "Far Cry 2 VR assets 1")
        throw std::runtime_error("Could not read fc2vr_assets.txt.");
    Owners result;
    while (std::getline(file, line)) {
        auto at = line.find(' ');
        if (at == std::string::npos)
            throw std::runtime_error("Invalid asset ownership record.");
        auto verb = line.substr(0, at), name = line.substr(at + 1);
        bool known = std::any_of(std::begin(assets::Outputs), std::end(assets::Outputs),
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
        throw std::runtime_error("Could not finish reading fc2vr_assets.txt.");
    return result;
}
void Write(const fs::path& path, const void* bytes, size_t size) {
    DWORD error = WriteAtomic(path.wstring(), bytes, size);
    if (error)
        throw std::system_error(error, std::system_category(), "Write " + path.filename().string());
}
void SaveOwners(const fs::path& bin, const Owners& owners) {
    std::string text = "Far Cry 2 VR assets 1\n";
    for (const auto& [name, backup] : owners) {
        std::string verb = backup ? "restore" : "created";
        if (backup && *backup)
            verb += "." + std::to_string(*backup);
        text += verb + " " + name + "\n";
    }
    Write(bin / Ledger, text.data(), text.size());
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
void Promote(const fs::path& bin, const Owners& owners, const Owners& originalOwners,
             const std::vector<const assets::AssetFile*>& missing, const assets::Files& files) {
    TemporaryFiles temporary;
    std::vector<Change> plan;
    for (const auto* file : missing) {
        auto target = bin / file->name;
        Change change{target, temporary.New(bin), {}, {}};
        const auto& data = files.at(file->name);
        Write(change.ready, data.data(), data.size());
        if (Present(target)) {
            change.previous = temporary.New(bin);
            if (!CopyFileW(target.c_str(), change.previous.c_str(), FALSE))
                LastError("Stage original game asset");
            if (auto number = owners.at(file->name)) {
                auto backup = Backup(target, *number);
                if (!Present(backup))
                    change.original = backup;
            }
        }
        plan.push_back(std::move(change));
    }
    // Staging and archive verification finish before the first replacement.
    // The durable ledger lets Repair or Uninstall recover after process exit.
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
        throw;
    }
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
        for (const auto& f : assets::Outputs)
            if (!assets::Matches(fs::path(game.bin) / f.name, f))
                return false;
        return true;
    } catch (const std::exception&) {
        return false;
    }
}
bool InstallGameAssets(const Game& game, Report& report) {
    try {
        fs::path bin = game.bin;
        auto owners = ReadOwners(bin), originalOwners = owners;
        std::vector<const assets::AssetFile*> missing;
        for (const auto& f : assets::Outputs) {
            fs::path path = bin / f.name;
            if (assets::Matches(path, f, false))
                continue;
            bool present = Present(path);
            if (!owners.count(f.name))
                owners.emplace(f.name, present ? std::optional<unsigned>{AvailableBackup(path)} : std::nullopt);
            if (present) {
                HANDLE handle =
                    CreateFileW(path.c_str(), DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
                if (handle == INVALID_HANDLE_VALUE)
                    LastError("Update " + std::string(f.name));
                CloseHandle(handle);
            }
            missing.push_back(&f);
        }
        if (missing.empty())
            return true;
        // Decode and verify the entire set before changing any installed file.
        auto files = assets::Generate(game.root);
        Promote(bin, owners, originalOwners, missing, files);
        report.lines.push_back("+ VR poses, props and sounds are ready");
        return true;
    } catch (const std::exception& e) {
        Fail(report, e);
        return false;
    }
}
bool RemoveGameAssets(const Game& game, Report& report) {
    try {
        fs::path bin = game.bin;
        const auto owners = ReadOwners(bin);
        for (const auto& f : assets::Outputs) {
            auto it = owners.find(f.name);
            if (it == owners.end())
                continue;
            auto target = bin / f.name;
            auto backup = it->second ? Backup(target, *it->second) : fs::path{};
            bool present = Present(target);
            if (it->second && !Present(backup))
                continue;
            if (present && !assets::Matches(target, f)) {
                report.lines.push_back(
                    std::string("! Kept your modified ") + f.name +
                    (it->second ? " and its backup " + backup.filename().string() : ""));
                continue;
            }
            if (it->second) {
                if (!MoveFileExW(backup.c_str(), target.c_str(),
                                 MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
                    LastError("Restore " + std::string(f.name));
            } else if (present && !DeleteFileW(target.c_str()))
                LastError("Remove " + std::string(f.name));
        }
        if (Present(bin / Ledger) && !DeleteFileW((bin / Ledger).c_str()))
            LastError("Remove fc2vr_assets.txt");
        return true;
    } catch (const std::exception& e) {
        Fail(report, e);
        return false;
    }
}
} // namespace fc2
