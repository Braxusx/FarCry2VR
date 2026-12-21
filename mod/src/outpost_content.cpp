#include "outpost_content.h"
#include "driver_graph.h"
#include "log.h"
#include <bcrypt.h>
#include <array>
#include <atomic>
#include <cwchar>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <new>

namespace outpost_content {
namespace {
namespace fs = std::filesystem;

struct StockFile {
    const wchar_t* path;
    uint64_t size;
    const char* sha256;
};
// The two retail campaigns share these files except for the patch pair below.
// Every archive index is checked. Sound, localized
// audio and compiled shader data can only supply names from their stock indices.
constexpr StockFile retail[] = {
    {LR"(common.dat)", 104581293ull, "32bcc281f88687e58a665df6a05c0d88b1b83d72584976f20da6ff0a2de0d2f9"},
    {LR"(common.fat)", 54868ull, "7550de6dadaea85123f1e9cc055d103472f4c68dc53514defae4bb8901d62c01"},
};
constexpr StockFile files[] = {
    {LR"(downloadcontent\dlc1\dlc1.dat)", 75280883ull, "7f30ad9f6ca959ce49917322792efdb578f9c7a608a2daa5bb56662628fc3a4b"},
    {LR"(downloadcontent\dlc1\dlc1.fat)", 63092ull, "7958fbf1facbf4c8cab458f1a23e4d7722a97c1853f1dc70c30b9db8c9ccbb52"},
    {LR"(downloadcontent\dlc1\dominos.dat)", 4050ull, "2d0ad037d01d07fa5f58314ec47923c7612b798436ac411fc65d5d2cd1ddf0bf"},
    {LR"(downloadcontent\dlc1\dominos.fat)", 68ull, "ce0d93d4c1d607da21584c6a6c8b4d26e573007b7fa1f666a34d408e088aceb4"},
    {LR"(downloadcontent\dlc1\entitylibrary.dat)", 20143750ull, "a3d34a0a2c86d3593fe2c3bdf52d3bfbd4c470051ee2c32da07581d65098cc78"},
    {LR"(downloadcontent\dlc1\entitylibrary.fat)", 6804ull, "399ff7ba5b5d8ea0421e199c8d9d0c53b12b45e6ff6802e373083960745cf22a"},
    {LR"(downloadcontent\dlc1\menus.dat)", 277766ull, "cfca53415f7101c945a0e0ab0ffd2d384e5d480ac6e88e5eb70c78be58768ab1"},
    {LR"(downloadcontent\dlc1\menus.fat)", 116ull, "4c578f70f18e2518067abe0259a4f39a1c25b9f79178e8a904d681a8a6c1d84e"},
    {LR"(downloadcontent\dlc1\toc.rml)", 1605ull, "427cdc6a4847bf828cea46c1c16a3e2fe7376e78674fe6c58887db834a79e18f"},
    {LR"(downloadcontent\dlc_jungle\dlc_jungle.dat)", 24614099ull, "631f77b12e8414fdba3080d6d89a48063c7059162f885fe421ddc51b80730885"},
    {LR"(downloadcontent\dlc_jungle\dlc_jungle.fat)", 16388ull, "9927194a719a3fee51528874ace5fb7138f5825cacc2e690df74ab5d7a9ed688"},
    {LR"(downloadcontent\dlc_jungle\menus.dat)", 146295ull, "94de21416e5727634902e725339d295797ab184a98f2368f6e408bf084ae26c5"},
    {LR"(downloadcontent\dlc_jungle\menus.fat)", 52ull, "0c623ec3ff217abeeed8a94cf0bccec87ce425493213818f6844c66ed5cb7cf7"},
    {LR"(downloadcontent\dlc_jungle\toc.rml)", 434ull, "195b0cffaa9603d91b21a3ac4c909069f013037757bd3bd980bb0d94b0ac0fcb"},
    {LR"(patch.dat)", 9305468ull, "9d96e203c61b50cf646c5b30a740ae3022ac646f291da63a485666134afc8b38"},
    {LR"(patch.fat)", 3460ull, "550fa0c114a8210eea176f40e83f4a3b16e5e44f79e04c4e81650b87d2bd83ce"},
    {LR"(shadersobj.dat)", 261706488ull, ""},
    {LR"(shadersobj.fat)", 906532ull, "c1d7985fe37c2519e1b39552804385d9fe9b958ba678bf00dcb037898088472b"},
    {LR"(sound.dat)", 163399286ull, ""},
    {LR"(sound.fat)", 2804ull, "c296bc011e5211aca6d12957e3f7578d876bbf3293fe696ae96f360452a988a0"},
    {LR"(sound_english.dat)", 122927003ull, ""},
    {LR"(sound_english.fat)", 65220ull, "2685e9d8346a34d7d4ab752c61e043d66450d66827e7fb4cb740c1ab7a152ecb"},
    {LR"(soundbinary\dare.ini)", 198ull, ""},
    {LR"(ui\video\ending.bik)", 9670616ull, ""},
    {LR"(worlds\worlds.dat)", 2577673815ull, "96ff05cd9774b0457decfdee7cfd8142b065a48fcd39b0aa6a3a624742e2f2c9"},
    {LR"(worlds\worlds.fat)", 2277924ull, "910696fb97a549f60c3666c30d1dcada6a4eab1e5f7ea3519e82fc5919a3b8a0"},
    {LR"(worlds\worlds_english.dat)", 113458141ull, ""},
    {LR"(worlds\worlds_english.fat)", 55668ull, "c0f527de69a16f72247e651d28f1c91f34492a7b5fc96c28fdbf83f550b405ea"},
};
// Buka text and speech v1.0 replaces both common files and adds two
// localized pairs. Require the complete set, including the original banks.
constexpr StockFile buka[] = {
    {LR"(common.dat)", 101588437ull, "65e1e666eaa7d0a114c37adca54c73e8a9613398b6ce2f36cba088a5e769f199"},
    {LR"(common.fat)", 42036ull, "8aa5326a13ff573ae0e9e4dd53d1c80863c621170129099f1534e408725d16c3"},
    {LR"(sound_russian.dat)", 135773716ull, "0a2bc4ea66a7c9c3b7d02a0f216b50e568467f419dff410d1171c87cc1614131"},
    {LR"(sound_russian.fat)", 65220ull, "91116d9eae53dbd9291a99bb10e9ded6d877a0de9f50d529941cf5f66247b780"},
    {LR"(worlds\worlds_russian.dat)", 124067000ull, "0cfc2d0b7c88ba6c1c468acf21205c895ee5378dc9a3b86351f900ccadfc4f38"},
    {LR"(worlds\worlds_russian.fat)", 55668ull, "14f2cc0e5b444ce41ca3eb1ec861d03f6079636107363d918bd17f66197a590f"},
};
struct Run {
    HMODULE engine = nullptr;
    HMODULE self = nullptr;
    HANDLE stop = nullptr;
    HANDLE changed = INVALID_HANDLE_VALUE;
};
SRWLOCK lock = SRWLOCK_INIT;
HMODULE engineModule = nullptr;
Run* active = nullptr;
bool requested = false;
std::atomic<bool> verified{false};

bool Stopped(const Run& run) {
    return WaitForSingleObject(run.stop, 0) != WAIT_TIMEOUT;
}
bool Changed(const Run& run) {
    return WaitForSingleObject(run.changed, 0) != WAIT_TIMEOUT;
}
struct File {
    HANDLE value = INVALID_HANDLE_VALUE;
    ~File() { if (value != INVALID_HANDLE_VALUE) CloseHandle(value); }
};
struct Algorithm {
    BCRYPT_ALG_HANDLE value = nullptr;
    ~Algorithm() { if (value) BCryptCloseAlgorithmProvider(value, 0); }
};
struct Hash {
    BCRYPT_HASH_HANDLE value = nullptr;
    ~Hash() { if (value) BCryptDestroyHash(value); }
};
bool MatchFile(const fs::path& path, const StockFile& stock, const Run& run,
               BCRYPT_ALG_HANDLE algorithm, unsigned char* chunk, DWORD capacity) {
    File file{CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                          nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr)};
    LARGE_INTEGER size{};
    if (file.value == INVALID_HANDLE_VALUE || !GetFileSizeEx(file.value, &size)
        || size.QuadPart < 0 || uint64_t(size.QuadPart) != stock.size) return false;
    if (!*stock.sha256) return true;
    Hash hash;
    if (BCryptCreateHash(algorithm, &hash.value, nullptr, 0, nullptr, 0, 0) < 0) return false;
    uint64_t remaining = stock.size;
    while (remaining) {
        if (Stopped(run) || Changed(run)) return false;
        DWORD bytes = 0;
        const auto wanted = remaining < capacity ? DWORD(remaining) : capacity;
        if (!ReadFile(file.value, chunk, wanted, &bytes, nullptr) || bytes != wanted
            || BCryptHashData(hash.value, chunk, bytes, 0) < 0) return false;
        remaining -= bytes;
    }
    unsigned char digest[32]{};
    if (BCryptFinishHash(hash.value, digest, sizeof digest, 0) < 0) return false;
    constexpr char hex[] = "0123456789abcdef";
    for (unsigned i = 0; i < sizeof digest; ++i) {
        if (hex[digest[i] >> 4] != stock.sha256[2*i] || hex[digest[i] & 15] != stock.sha256[2*i+1])
            return false;
    }
    return true;
}

bool Verify(Run& run) {
    wchar_t modulePath[MAX_PATH]{};
    const auto length = GetModuleFileNameW(run.engine, modulePath, MAX_PATH);
    if (!length || length >= MAX_PATH) return false;
    const fs::path root = fs::path(modulePath).parent_path().parent_path() / L"Data_Win32";
    const auto rootAttributes = GetFileAttributesW(root.c_str());
    if (rootAttributes == INVALID_FILE_ATTRIBUTES || !(rootAttributes & FILE_ATTRIBUTE_DIRECTORY)
        || rootAttributes & FILE_ATTRIBUTE_REPARSE_POINT) return false;
    run.changed = FindFirstChangeNotificationW(root.c_str(), TRUE,
        FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE);
    if (run.changed == INVALID_HANDLE_VALUE) return false;

    // Reject loose overrides, new archive names and unreadable/reparse trees.
    const bool russian = fs::file_size(root / L"common.fat") == buka[1].size;
    std::array<bool, std::size(files) + std::size(buka)> found{};
    const auto count = std::size(files) + (russian ? std::size(buka) : std::size(retail));
    const auto expected = [russian](size_t i) -> const StockFile& {
        if (i < std::size(files)) return files[i];
        i -= std::size(files);
        return russian ? buka[i] : retail[i];
    };
    unsigned visited = 0;
    for (const auto& entry : fs::recursive_directory_iterator(root)) {
        if (Stopped(run) || Changed(run) || ++visited > 256) return false;
        const auto attributes = GetFileAttributesW(entry.path().c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES || attributes & FILE_ATTRIBUTE_REPARSE_POINT) return false;
        if (attributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        const auto relative = entry.path().lexically_relative(root).native();
        size_t index = 0;
        while (index < count && _wcsicmp(relative.c_str(), expected(index).path)) ++index;
        if (index == count || found[index]) return false;
        found[index] = true;
    }
    Algorithm algorithm;
    if (BCryptOpenAlgorithmProvider(&algorithm.value, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0) return false;
    constexpr DWORD capacity = 256 * 1024;
    std::unique_ptr<unsigned char[]> chunk(new (std::nothrow) unsigned char[capacity]);
    if (!chunk) return false;
    // A stock Steam index and a modified GOG index happen to have the same
    // size. Identify the archive pair together before verifying both digests.
    const auto dataSize = fs::file_size(root / L"patch.dat");
    const auto indexSize = fs::file_size(root / L"patch.fat");
    const driver_graph::ArchivePair* patch = nullptr;
    bool driver = false;
    for (const auto* pair : {&driver_graph::Gog, &driver_graph::Steam}) {
        driver = dataSize == pair->data.driverSize && indexSize == pair->index.driverSize;
        if (driver || (dataSize == pair->data.retailSize && indexSize == pair->index.retailSize)) {
            patch = pair;
            break;
        }
    }
    if (!patch) return false;
    for (size_t i = 0; i < count; ++i) {
        StockFile file=expected(i);
        for (const auto* member : {&patch->index, &patch->data}) {
            if (!_wcsicmp(file.path,member->live)) {
                file = {member->live, driver ? member->driverSize : member->retailSize,
                        driver ? member->driverHash : member->retailHash};
                break;
            }
        }
        if (!found[i] || !MatchFile(root / file.path, file, run, algorithm.value, chunk.get(), capacity))
            return false;
    }
    return !Stopped(run) && !Changed(run);
}

DWORD WINAPI Check(void* argument) {
    auto* run = static_cast<Run*>(argument);
    SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);
    bool success = false;
    try { success = Verify(*run); } catch (...) { success = false; }
    AcquireSRWLockExclusive(&lock);
    success = success && active == run && !Stopped(*run) && !Changed(*run);
    if (success) verified.store(true, std::memory_order_release);
    ReleaseSRWLockExclusive(&lock);
    if (!Stopped(*run)) {
        LOG("outposts: stock campaign content %s", success ? "verified; cooldown available" : "unverified; native respawns retained");
    }
    if (success) {
        const HANDLE handles[] = {run->stop, run->changed};
        const auto result = WaitForMultipleObjects(2, handles, FALSE, INFINITE);
        if (result != WAIT_OBJECT_0) LOG("outposts: campaign data changed; native respawns restored");
    }
    AcquireSRWLockExclusive(&lock);
    if (active == run) {
        verified.store(false, std::memory_order_release);
        active = nullptr;
    }
    ReleaseSRWLockExclusive(&lock);
    if (run->changed != INVALID_HANDLE_VALUE) FindCloseChangeNotification(run->changed);
    CloseHandle(run->stop);
    const HMODULE self = run->self;
    delete run;
    FreeLibraryAndExitThread(self, 0);
}
}

void Configure(HMODULE engine) {
    AcquireSRWLockExclusive(&lock);
    engineModule = engine;
    ReleaseSRWLockExclusive(&lock);
}
void SetEnabled(bool enabled) {
    AcquireSRWLockExclusive(&lock);
    if (requested == enabled || (enabled && !engineModule)) {
        ReleaseSRWLockExclusive(&lock);
        return;
    }
    requested = enabled;
    verified.store(false, std::memory_order_release);
    if (active) {
        SetEvent(active->stop);
        active = nullptr;
    }
    if (enabled) {
        auto* run = new (std::nothrow) Run;
        if (run) {
            run->engine = engineModule;
            run->stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            if (run->stop && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                    reinterpret_cast<LPCWSTR>(&Check), &run->self)) {
                active = run;
                const auto thread = CreateThread(nullptr, 0, &Check, run, 0, nullptr);
                if (thread) {
                    CloseHandle(thread);
                } else {
                    active = nullptr;
                    FreeLibrary(run->self);
                }
            }
            if (!active) {
                if (run->stop) CloseHandle(run->stop);
                delete run;
            }
        }
        LOG("outposts: stock campaign verification %s", active ? "started" : "unavailable");
    }
    ReleaseSRWLockExclusive(&lock);
}
Verification Status() {
    AcquireSRWLockShared(&lock);
    Verification result = Verification::Unavailable;
    if (active) {
        if (!verified.load(std::memory_order_relaxed)) result = Verification::Pending;
        else if (!Changed(*active)) result = Verification::Verified;
    }
    ReleaseSRWLockShared(&lock);
    return result;
}
bool Verified() {
    if (!verified.load(std::memory_order_acquire)) return false;
    AcquireSRWLockShared(&lock);
    const bool ok = verified.load(std::memory_order_relaxed) && active && !Changed(*active);
    ReleaseSRWLockShared(&lock);
    return ok;
}
}
