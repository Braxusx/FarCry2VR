// Production controller with synthetic native events, wall time and storage.
#include <windows.h>
#include "outposts.h"
#include "outpost_content.h"
#include "outposts_native.h"
#include "outposts_saves_native.h"
#include "outpost_storage.h"
#include "common/outpost_catalog.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>

namespace fixture {
namespace c = fc2vr::outposts::catalog;
using outpost_storage::Digest;
using outpost_storage::Snapshot;
using fc2vr::outposts::FourHoursMs;
uint64_t now = 10000;
int world = 1, queries = 0, hashes = 0, reads = 0, writes = 0;
bool uncontested = true, contentRequested = false, stockFiles = true, checking = false;
enum class WaitEvent { Finish, Reject, Timeout, Switch, Disable, Cycle };
WaitEvent waitEvent = WaitEvent::Finish;
unsigned waitCalls = 0;
void RestoreDelay(DWORD);
outposts_native::Callbacks actors;
outposts_saves_native::Callbacks saves;
std::map<std::string, Snapshot> sidecars;
std::map<Digest, std::string> names;
}
void LogWrite(const char*, ...) {}
volatile bool g_diagLog = false;

namespace outpost_content {
void SetEnabled(bool enabled) { fixture::contentRequested = enabled; }
bool Verified() { return fixture::contentRequested && fixture::stockFiles && !fixture::checking; }
Verification Status() {
    if (!fixture::contentRequested || !fixture::stockFiles) return Verification::Unavailable;
    return fixture::checking ? Verification::Pending : Verification::Verified;
}
}
namespace outposts_native {
bool Install(HMODULE, const Callbacks& value, PatchFn) { fixture::actors = value; return true; }
bool Ready() { return true; }
int QueryWorld() { ++fixture::queries; return fixture::world; }
}
namespace outposts_saves_native {
bool Install(HMODULE, const Callbacks& value, PatchFn) { fixture::saves = value; return true; }
bool Ready() { return true; }
bool WriteIsUncontested() { return fixture::uncontested; }
}
namespace outpost_storage {
bool Initialize(const char* path) { return !std::strcmp(path, "C:\\TestMod\\fc2vr_outposts"); }
bool HashSave(const char* path, Digest& hash) {
    ++fixture::hashes;
    if (!path || !std::strcmp(path, "unreadable")) return false;
    hash.fill(0);
    assert(std::strlen(path) < hash.size());
    std::memcpy(hash.data(), path, std::strlen(path));
    fixture::names[hash] = path;
    return true;
}
ReadResult Load(const Digest& hash, const Digest&, std::size_t, Snapshot& out) {
    ++fixture::reads;
    const auto& name = fixture::names.at(hash);
    if (name == "corrupt") return ReadResult::Invalid;
    const auto row = fixture::sidecars.find(name);
    if (row == fixture::sidecars.end()) return ReadResult::Missing;
    out = row->second;
    return ReadResult::Loaded;
}
bool Store(const Digest& hash, const Digest&, std::size_t count, const Snapshot& snapshot) {
    assert(count == fixture::c::kOutpostCount);
    fixture::sidecars[fixture::names.at(hash)] = snapshot;
    ++fixture::writes;
    return true;
}
}
// Keep time deterministic for production callbacks that sample time themselves.
#define GetTickCount64() fixture::now
#define Sleep(ms) fixture::RestoreDelay(ms)
#include "../src/outposts.cpp"
#undef GetTickCount64
#undef Sleep

namespace fixture {
uintptr_t nextFile = 10;
uint64_t Guard(size_t post, size_t ordinal = 0) { return c::kGuards[c::kOutposts[post].begin + ordinal].entityId; }
void Context(uint64_t elapsed = 0, bool playing = true, bool paused = false) {
    now += elapsed;
    outposts::PublishPlayContext(playing, now, 1234, 5);
    outposts::Tick(now, paused);
}
void Clear(size_t post) {
    world = c::kOutposts[post].world;
    Context();
    for (size_t i = 0; i < c::kOutposts[post].count; ++i) actors.died(world, Guard(post,i));
}
bool Suppressed(size_t post) { return actors.suppress(c::kOutposts[post].world, Guard(post)); }
bool Save(const char* path) {
    const auto file = nextFile++;
    const int before = writes;
    saves.capture(file);
    saves.completed(file, path, true);
    return writes != before;
}
void Load(const char* path, bool accepted = true) {
    const uint64_t token = saves.loading(path);
    saves.loadResult(token, accepted);
    outposts::ObserveCampaignLoading();
    Context();
}
void RestoreDelay(DWORD ms) {
    ++waitCalls;
    now += ms;
    // All of these reenter the production locks. The wait must hold neither.
    if (waitEvent == WaitEvent::Finish) checking = false;
    else if (waitEvent == WaitEvent::Reject) stockFiles = false;
    else if (waitEvent == WaitEvent::Timeout) now += 60000;
    else if (waitEvent == WaitEvent::Switch) Load("other");
    else {
        outposts::SetEnabled(false);
        if (waitEvent == WaitEvent::Cycle) outposts::SetEnabled(true);
    }
}
void New() {
    saves.newGame();
    outposts::ObserveCampaignLoading();
    Context();
}
}

int main() {
    using namespace fixture;
    const size_t post = 0;
    const auto count = c::kOutposts[post].count;
    world = c::kOutposts[post].world;
    assert(count >= 2);
    assert(!outposts::Ready() && !outposts::Enabled());
    outposts::SetEnabled(true);
    assert(!outposts::Enabled());
    outposts::SetEnabled(false);
    assert(outposts::Install(reinterpret_cast<HMODULE>(1), "C:\\TestMod", nullptr));
    assert(!outposts::Ready());
    outposts::SetTimerHookReady(true);
    assert(outposts::Ready() && !outposts::Enabled());
    assert(!actors.enabled() && !saves.observing());
    Load("stock");
    Clear(post);
    assert(!Suppressed(post) && !Save("off") && !hashes && !reads && !writes && !queries);

    // Enabling mid-campaign starts clean. Only a complete current roster counts.
    outposts::SetEnabled(true);
    Context();
    assert(!Suppressed(post) && actors.enabled() && saves.observing());
    actors.died(world, Guard(post));
    actors.died(world, Guard(post));
    assert(!Suppressed(post));
    assert(Save("partial") && !sidecars.at("partial")[post].dead);
    actors.spawning(world, Guard(post));
    for (size_t i=1; i<count; ++i) actors.died(world, Guard(post,i));
    assert(!Suppressed(post));
    actors.died(world, Guard(post));
    assert(Suppressed(post) && Save("cleared") && sidecars.at("cleared")[post].remainingMs == FourHoursMs);
    actors.died(world, Guard(post));
    Context(100);
    assert(Save("duplicate") && sidecars.at("duplicate")[post].remainingMs == FourHoursMs - 100);
    assert(!actors.suppress(0, Guard(post)) && !actors.suppress(3 - world, Guard(post)));
    assert(!actors.suppress(world, UINT64_MAX));

    // Capture time, safe expiration and game-time independence.
    saves.capture(101);
    Context(100);
    saves.completed(101, "point-in-time", true);
    assert(sidecars.at("point-in-time")[post].remainingMs == FourHoursMs - 100);
    uint64_t left = FourHoursMs - 201;
    while (left) {
        const auto step = left < 1000 ? left : 1000;
        Context(step);
        left -= step;
    }
    assert(Suppressed(post));
    Context(1);
    assert(!Suppressed(post) && Save("expired") && !sidecars.at("expired")[post].remainingMs);

    // A queued or rejected load cannot use its selected ledger in the old scene.
    const auto token = saves.loading("cleared");
    Context();
    assert(!Suppressed(post) && !Save("before-result"));
    saves.loadResult(token,true);
    Context();
    assert(!Suppressed(post) && !Save("before-loading"));
    outposts::ObserveCampaignLoading();
    assert(Suppressed(post) && Save("before-play") && sidecars.at("before-play")[post].remainingMs == FourHoursMs);
    Context();
    assert(Suppressed(post));
    Context(500, true, true);
    assert(Suppressed(post));
    Context(600000, true, true);
    Context();
    assert(Suppressed(post) && Save("paused") && sidecars.at("paused")[post].remainingMs == FourHoursMs);
    Context(86400000, false);
    assert(Suppressed(post));
    Context();
    assert(Save("closed") && sidecars.at("closed")[post].remainingMs == FourHoursMs);
    now += 251;
    assert(Suppressed(post));
    actors.spawning(world, Guard(post));
    Context();
    assert(Suppressed(post)); // A racing candidate cannot cancel a completed timer.
    outposts::SetSceneExcluded(true);
    assert(!Suppressed(post) && !Save("excluded"));
    outposts::SetSceneExcluded(false);
    assert(Suppressed(post));
    Load("stock");
    Context(100, true, true);
    for(size_t i=0; i<count; ++i) actors.died(world, Guard(post,i));
    Context();
    assert(!Suppressed(post));
    outposts::SetSceneExcluded(true);
    Clear(post);
    assert(!Save("fit"));
    outposts::SetSceneExcluded(false);
    Context();
    assert(!Suppressed(post));

    // A startup verification only holds a selected load with real saved timers.
    checking = true;
    Load("other");
    assert(!waitCalls && !Suppressed(post));
    Load("cleared");
    assert(waitCalls == 1 && !checking && Suppressed(post));
    for (const auto event : {WaitEvent::Reject, WaitEvent::Timeout, WaitEvent::Switch,
                             WaitEvent::Disable, WaitEvent::Cycle}) {
        checking = true;
        waitEvent = event;
        const auto before = waitCalls;
        Load("cleared");
        assert(waitCalls == before + 1 && !Suppressed(post));
        stockFiles = true;
        checking = false;
        outposts::SetEnabled(true);
        Context();
        // A failed/abandoned restore must never poison or overwrite its source.
        assert(sidecars.at("cleared")[post].remainingMs == FourHoursMs);
        if (event == WaitEvent::Reject || event == WaitEvent::Timeout)
            assert(!Save("unverified-restore"));
        Load("cleared");
        assert(Suppressed(post) && waitCalls == before + 1);
    }
    waitEvent = WaitEvent::Finish;
    // Loads, invalid save metadata and toggles invalidate pending snapshots.
    Clear(post);
    saves.capture(102);
    Load("other");
    saves.completed(102,"late",true);
    assert(!sidecars.count("late") && !Suppressed(post));
    Load("cleared");
    assert(Suppressed(post));
    Load("cleared", false);
    assert(!Suppressed(post) && !Save("rejected"));
    for (const char* bad : {static_cast<const char*>(nullptr), "unreadable", "corrupt"}) {
        Load(bad);
        Clear(post);
        assert(!Suppressed(post) && !Save("bad"));
    }
    sidecars["bad-ledger"] = sidecars.at("cleared");
    sidecars["bad-ledger"][post].remainingMs = FourHoursMs + 1;
    Load("bad-ledger");
    assert(!Suppressed(post) && !Save("malformed"));
    Load("partial");
    for(size_t i=1; i<count; ++i) actors.died(world, Guard(post,i));
    assert(!Suppressed(post));
    const auto earlyLoading = saves.loading("cleared");
    outposts::ObserveCampaignLoading();
    Context();
    assert(!Suppressed(post));
    saves.loadResult(earlyLoading,true);
    assert(Suppressed(post));
    Context();
    assert(Suppressed(post));
    const auto old = saves.loading("cleared");
    const auto newer = saves.loading("other");
    outposts::ObserveCampaignLoading();
    saves.loadResult(newer,true);
    saves.loadResult(old,false);
    Context();
    assert(!Suppressed(post) && Save("newer"));
    New();
    Clear(post);
    saves.capture(103);
    outposts::SetEnabled(false);
    const int hashBefore = hashes, readBefore = reads, writeBefore = writes, queryBefore = queries;
    saves.completed(103,"disabled-late",true);
    Load("cleared");
    Clear(post);
    assert(!Suppressed(post) && !Save("disabled"));
    assert(hashes == hashBefore && reads == readBefore && writes == writeBefore && queries == queryBefore);
    outposts::SetEnabled(true);
    Context();
    assert(!Suppressed(post));
    Load("cleared");
    assert(Suppressed(post));
    // A concurrent save or failed native worker never publishes this capture.
    saves.capture(104);
    uncontested = false;
    saves.completed(104,"contested",true);
    uncontested = true;
    saves.completed(104,"retry",true);
    saves.capture(105);
    saves.completed(105,"failed",false);
    assert(!sidecars.count("contested") && !sidecars.count("retry") && !sidecars.count("failed"));
    New();
    stockFiles = false;
    Clear(post);
    assert(!Suppressed(post) && !Save("unknown-content"));
    stockFiles = true;
    Clear(post);
    assert(Suppressed(post));
    stockFiles = false;
    assert(!Suppressed(post));
    outposts::SetEnabled(false);
    assert(!contentRequested);
    std::printf("PASS outpost runtime: %zu rosters, live settings, full-clear/expiry, loading/branch/slot, native fallback and disabled I/O\n",
        c::kOutpostCount);
}
