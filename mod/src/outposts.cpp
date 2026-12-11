#include "outposts.h"
#include "outpost_content.h"
#include "outposts_native.h"
#include "outposts_saves_native.h"
#include "outpost_storage.h"
#include "common/outpost_catalog.h"
#include "common/outpost_cooldown.h"
#include "log.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>

namespace outposts {
namespace {
namespace model = fc2vr::outposts;
namespace catalog = model::catalog;

SRWLOCK stateLock = SRWLOCK_INIT;
SRWLOCK storageLock = SRWLOCK_INIT;
struct Lock {
    SRWLOCK& lock;
    explicit Lock(SRWLOCK& value) : lock(value) { AcquireSRWLockExclusive(&lock); }
    ~Lock() { ReleaseSRWLockExclusive(&lock); }
    Lock(const Lock&) = delete;
    Lock& operator=(const Lock&) = delete;
};
model::Policy policy;
model::PlayClock clock;
outpost_storage::Digest catalogHash{};
std::atomic<bool> initialized{false}, timerReady{false}, requested{false}, excluded{false};
bool attempted = false, contentRequested = false;

struct Campaign {
    uint64_t token = 0;
    bool identified = false, accepted = false, sawLoading = false, sawGameplay = false;
} campaign;
std::atomic<bool> awaitingLoading{false};
struct Context {
    bool active = false;
    uint64_t stamp = 0;
    uintptr_t pawn = 0;
    uint64_t space = 0;
} context;
int timerWorld = 0;
uint64_t timerStamp = 0;
bool paused = true;
struct Pending {
    uintptr_t file = 0;
    uint64_t order = 0;
    model::Snapshot snapshot{};
};
std::array<Pending, 16> pending{};
std::array<bool, model::MaxPosts> reportedSuppression{};
uint64_t captureOrder = 0;

void ResetSamples() {
    clock.Reset();
    context = {};
    paused = true;
    timerWorld = 0;
    timerStamp = 0;
}
void ResetLedger() {
    policy.Reset();
    pending = {};
    reportedSuppression = {};
    campaign.sawGameplay = false;
    ResetSamples();
}
uint64_t BeginCampaign() {
    ResetLedger();
    const uint64_t next = campaign.token + 1;
    campaign = {};
    campaign.token = next ? next : 1;
    awaitingLoading.store(true, std::memory_order_release);
    return campaign.token;
}
bool Fresh(uint64_t now, uint64_t stamp) {
    return now >= stamp && now - stamp <= 250;
}
bool VerifiedOption() { return Enabled() && outpost_content::Verified(); }
bool CampaignActive() {
    return VerifiedOption() && campaign.identified && campaign.accepted && campaign.sawLoading
        && !excluded.load(std::memory_order_relaxed);
}
bool Live(int world, uint64_t now) {
    return CampaignActive() && (world == 1 || world == 2) && world == timerWorld
        && !paused && context.active && context.pawn && context.space
        && Fresh(now, context.stamp) && Fresh(now, timerStamp);
}
bool Suppress(int world, uint64_t id) {
    const char* first = nullptr;
    {
        Lock lock(stateLock);
        if (!Live(world, GetTickCount64()) || !policy.Suppress(static_cast<uint8_t>(world), id)) return false;
        const auto index = policy.PostIndex(static_cast<uint8_t>(world), id);
        if (!reportedSuppression[index]) {
            reportedSuppression[index] = true;
            first = catalog::kOutposts[index].name;
        }
    }
    if (first) LOG("outposts: delayed guard spawn at %s (world %d)", first, world);
    return true;
}
void Spawning(int world, uint64_t id) {
    Lock lock(stateLock);
    // A candidate that the native limiter admits can be alive. Cancel any
    // contradictory clear even if its spawn happened during a pause or stall.
    if (CampaignActive() && (world == 1 || world == 2))
        policy.Spawning(static_cast<uint8_t>(world), id);
}
void Died(int world, uint64_t id) {
    const char* cleared = nullptr;
    {
        Lock lock(stateLock);
        if (Live(world, GetTickCount64()) && policy.Died(static_cast<uint8_t>(world), id)) {
            const auto index = policy.PostIndex(static_cast<uint8_t>(world), id);
            reportedSuppression[index] = false;
            cleared = catalog::kOutposts[index].name;
        }
    }
    if (cleared) LOG("outposts: confirmed clear at %s (world %d); cooldown=4 active hours", cleared, world);
}

void Capture(uintptr_t file) {
    if (!file) return;
    Lock lock(stateLock);
    for (auto& row : pending) if (row.file == file) row = {};
    if (!CampaignActive() || !campaign.sawGameplay) return;
    auto row = std::find_if(pending.begin(), pending.end(), [](const Pending& p) { return !p.file; });
    if (row == pending.end())
        row = std::min_element(pending.begin(), pending.end(),
            [](const Pending& a, const Pending& b) { return a.order < b.order; });
    *row = {file, ++captureOrder, policy.CompletedClears()};
}
void Completed(uintptr_t file, const char* path, bool success) {
    // Save I/O is serialized with option/branch changes. Render and gameplay
    // callbacks never acquire storageLock or wait for the filesystem.
    Lock io(storageLock);
    model::Snapshot snapshot{};
    {
        Lock lock(stateLock);
        const auto row = std::find_if(pending.begin(), pending.end(),
            [file](const Pending& p) { return file && file == p.file; });
        if (row == pending.end()) return;
        snapshot = row->snapshot;
        *row = {};
        if (!success || !path || !CampaignActive() || !campaign.sawGameplay) return;
    }
    try {
        outpost_storage::Digest hash{};
        if (!outpost_storage::HashSave(path, hash) || !outposts_saves_native::WriteIsUncontested()
            || !outpost_storage::Store(hash, catalogHash, catalog::kOutpostCount, snapshot))
            LOG("outposts: could not persist cooldown metadata");
    } catch (...) { LOG("outposts: cooldown metadata save failed"); }
}
uint64_t Loading(const char* path) {
    Lock io(storageLock);
    uint64_t token;
    {
        Lock lock(stateLock);
        token = BeginCampaign();
        if (!path || !*path || !Ready()) return token;
        if (!Enabled()) {
            // Keep only knowledge of the native campaign, without opening it.
            campaign.identified = true;
            return token;
        }
    }
    try {
        outpost_storage::Digest hash{};
        if (!outpost_storage::HashSave(path, hash)) return token;
        model::Snapshot snapshot{};
        const auto result = outpost_storage::Load(hash, catalogHash, catalog::kOutpostCount, snapshot);
        if (result == outpost_storage::ReadResult::Missing || result == outpost_storage::ReadResult::Loaded) {
            Lock lock(stateLock);
            campaign.identified = policy.Restore(snapshot);
            if (campaign.identified) policy.ForgetPartial();
        } else {
            LOG("outposts: unreadable cooldown metadata; using native respawns");
        }
    } catch (...) { LOG("outposts: cooldown metadata load failed"); }
    return token;
}
void LoadResult(uint64_t token, bool accepted) {
    Lock lock(stateLock);
    if (token != campaign.token || !token) return;
    campaign.accepted = accepted;
    ResetSamples();
    if (!accepted) {
        campaign.identified = false;
        awaitingLoading.store(false, std::memory_order_release);
        ResetLedger();
    }
}
void NewGame() {
    Lock io(storageLock);
    Lock lock(stateLock);
    BeginCampaign();
    campaign.accepted = campaign.identified = Ready();
}
bool Configure() {
    std::array<std::array<uint64_t, model::MaxGuards>, model::MaxPosts> ids{};
    std::array<model::Roster, model::MaxPosts> roster{};
    if (catalog::kOutpostCount > model::MaxPosts) return false;
    for (size_t i = 0; i < catalog::kOutpostCount; ++i) {
        const auto& post = catalog::kOutposts[i];
        if (!post.count || post.count > model::MaxGuards
            || size_t(post.begin) + post.count > catalog::kGuardCount) return false;
        for (size_t j = 0; j < post.count; ++j) {
            const auto& guard = catalog::kGuards[post.begin + j];
            if (guard.world != post.world || guard.outpost != i) return false;
            ids[i][j] = guard.entityId;
        }
        roster[i] = {post.world, post.name, ids[i].data(), post.count};
    }
    std::copy(std::begin(catalog::kLogicalSha256), std::end(catalog::kLogicalSha256), catalogHash.begin());
    return policy.Configure(roster.data(), catalog::kOutpostCount);
}
}

bool Ready() { return initialized.load(std::memory_order_acquire) && timerReady.load(std::memory_order_acquire); }
bool Enabled() { return requested.load(std::memory_order_acquire) && Ready(); }

bool Install(HMODULE module, const char* directory, PatchFn patch) {
    if (attempted) return initialized.load();
    attempted = true;
    try {
        if (!directory || !*directory) return false;
        const size_t len = std::strlen(directory);
        char path[MAX_PATH]{};
        const int written = std::snprintf(path, sizeof path, "%s%sfc2vr_outposts", directory,
            directory[len - 1] == '\\' || directory[len - 1] == '/' ? "" : "\\");
        if (written <= 0 || size_t(written) >= sizeof path || !Configure()
            || !outpost_storage::Initialize(path)) return false;
        const bool entities = outposts_native::Install(module, {Suppress, Spawning, Died, VerifiedOption}, patch);
        const bool saves = entities && outposts_saves_native::Install(module,
            {Capture, Completed, Loading, LoadResult, NewGame, VerifiedOption}, patch);
        initialized.store(entities && saves, std::memory_order_release);
        LOG("outposts: native entities=%d save lifecycle=%d; catalog=%u posts, %u guards",
            entities, saves, unsigned(catalog::kOutpostCount), unsigned(catalog::kGuardCount));
        return initialized.load();
    } catch (...) { LOG("outposts: initialization failed"); return false; }
}
void SetEnabled(bool value) {
    if (requested.load(std::memory_order_acquire) == value) return;
    Lock io(storageLock);
    Lock lock(stateLock);
    if (requested.load(std::memory_order_relaxed) == value) return;
    ResetLedger();
    requested.store(value, std::memory_order_release);
    if (!value && contentRequested) {
        contentRequested = false;
        outpost_content::SetEnabled(false);
    }
}
void SetTimerHookReady(bool ready) { timerReady.store(ready, std::memory_order_release); }
void SetSceneExcluded(bool value) {
    if (excluded.load(std::memory_order_acquire) == value) return;
    Lock lock(stateLock);
    if (excluded.exchange(value, std::memory_order_acq_rel) != value) {
        policy.ForgetPartial();
        ResetSamples();
    }
}
void ObserveCampaignLoading() {
    if (!awaitingLoading.load(std::memory_order_acquire)) return;
    Lock lock(stateLock);
    if (awaitingLoading.exchange(false, std::memory_order_acq_rel)) {
        campaign.sawLoading = true;
        ResetSamples();
    }
}
void PublishPlayContext(bool active, uint64_t now, uintptr_t pawn, uint64_t space) {
    if (!Enabled()) return;
    Lock lock(stateLock);
    if (context.pawn != pawn || context.space != space || !active) clock.Reset();
    context = {active, now, pawn, space};
}
void Tick(uint64_t now, bool nativePaused) {
    if (!Enabled()) return;
    Lock lock(stateLock);
    if (!Enabled()) return;
    // The startup preference is read during DLL initialization. Start archive
    // verification from a game tick only after the player opts in.
    if (!contentRequested) {
        contentRequested = true;
        outpost_content::SetEnabled(true);
    }
    if (!outpost_content::Verified()) {
        clock.Reset();
        return;
    }
    const int world = outposts_native::QueryWorld();
    if (world != timerWorld) {
        if (timerWorld) policy.ForgetPartial();
        clock.Reset();
    }
    timerStamp = now;
    timerWorld = world;
    paused = nativePaused;
    const bool active = Live(world, now);
    if (active) campaign.sawGameplay = true;
    policy.Advance(clock.Sample(now, active));
}
}
