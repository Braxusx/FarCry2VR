// Steam-only diagnostics for the native CTaskVehicleChase.
namespace pursuit_trace {
constexpr uintptr_t updateAddress = 0x109eea50;
constexpr uintptr_t resolveAddress = 0x109f6b00;
constexpr uintptr_t selectTargetAddress = 0x1008e610;
constexpr uintptr_t chaseTableAddress = 0x10ed67e8;
constexpr uintptr_t destinationTableAddress = 0x10ec1304;

using Update = int (__fastcall *)(uint8_t*, void*, float);
using Resolve = bool (__fastcall *)(uint8_t*, void*, void*, float*);
using SelectTarget = bool (__fastcall *)(void*, void*, const void*, uint32_t*);
static SelectTarget nativeSelectTarget = nullptr;
static Update nativeUpdate = nullptr;
static Resolve nativeResolve = nullptr;

struct Sample {
    const uint8_t* task;
    const void* actor;
    const void* vehicleAI;
    float destination[3]{};
    uint32_t destinationKind = 0;
    uint32_t key[2]{};
    uint32_t targetId[2]{};
    bool selectedEntity = false;
    bool resolved = false;
};

static thread_local Sample* current = nullptr;
static thread_local bool resolvingChase = false;
static std::atomic<unsigned> lines{0};

static bool __fastcall TraceTarget(void* actor, void* edx, const void* selector, uint32_t* id) {
    const bool found = nativeSelectTarget(actor, edx, selector, id);
    if (found && resolvingChase && current && id) {
        memcpy(current->targetId, id, sizeof current->targetId);
        current->selectedEntity = true;
    }
    return found;
}

static bool __fastcall TraceDestination(uint8_t* destination, void* edx, void* actorData, float* point) {
    const bool isChaseDestination = current && destination == current->task + 0x38;
    const bool wasResolvingChase = resolvingChase;
    resolvingChase = wasResolvingChase || isChaseDestination;
    const bool resolved = nativeResolve(destination, edx, actorData, point);
    resolvingChase = wasResolvingChase;
    if (isChaseDestination && point) {
        current->resolved = resolved;
        current->destinationKind = *reinterpret_cast<const uint32_t*>(destination + 4);
        memcpy(current->key, destination + 0x24, sizeof current->key);
        if (resolved) memcpy(current->destination, point, sizeof current->destination);
    }
    return resolved;
}

static void Report(const Sample& sample, int result) {
    struct Recent {
        const uint8_t* task = nullptr;
        ULONGLONG tick = 0;
    };
    static thread_local Recent recent[32]{};
    const auto slot = (reinterpret_cast<uintptr_t>(sample.task) >> 4) % 32;
    auto& previous = recent[slot];
    const auto now = GetTickCount64();
    if (previous.task == sample.task && now - previous.tick < 600) return;
    previous = {sample.task, now};
    if (lines.fetch_add(1, std::memory_order_relaxed) >= 800) return;

    float player[3]{}, heading = 0.0f;
    const bool hasPlayer = PlayerState(player, &heading);
    const auto task = sample.task;
    const auto mode = controls::VehicleMode();
    uint32_t playerId[2]{};
    const auto playerEntity = g_playerEntR;
    if (playerEntity && !IsBadReadPtr(playerEntity + 8, sizeof playerId))
        memcpy(playerId, playerEntity + 8, sizeof playerId);
    LOG("GPS pursuit: tick=%llu task=%p actor=%p vehicleAI=%p state=%d seat=%d "
        "resolved=%d kind=%u key=%08x:%08x target=(%.2f,%.2f,%.2f) player=%d (%.2f,%.2f,%.2f) "
        "targetIdKnown=%d targetId=%08x:%08x playerId=%08x:%08x",
        static_cast<unsigned long long>(now), task, sample.actor, sample.vehicleAI, result, mode,
        sample.resolved, sample.destinationKind, sample.key[1], sample.key[0],
        sample.destination[0], sample.destination[1], sample.destination[2],
        hasPlayer, player[0], player[1], player[2], sample.selectedEntity,
        sample.targetId[1], sample.targetId[0], playerId[1], playerId[0]);
}

static int __fastcall TraceUpdate(uint8_t* task, void* edx, float delta) {
    if (!task || *reinterpret_cast<const uintptr_t*>(task) != A(chaseTableAddress))
        return nativeUpdate(task, edx, delta);
    Sample sample{task, *reinterpret_cast<void* const*>(task + 0xc),
        *reinterpret_cast<void* const*>(task + 0x34)};
    auto* previous = current;
    current = &sample;
    const int result = nativeUpdate(task, edx, delta);
    current = previous;
    Report(sample, result);
    return result;
}

static void Install(arms::PatchFn patch) {
    if (gameaddr::Detect() != gameaddr::Steam) return;
    constexpr uint8_t updatePrologue[]{0x81, 0xec, 0xa0, 0x01, 0x00, 0x00};
    constexpr uint8_t resolvePrologue[]{0x81, 0xec, 0x80, 0x00, 0x00, 0x00};
    constexpr uint8_t selectPrologue[]{0x8b, 0x44, 0x24, 0x04, 0x83, 0xec, 0x08};
    constexpr uintptr_t chaseUpdateSlot = 0x38;
    const auto update = A(updateAddress);
    const auto resolve = A(resolveAddress);
    const auto select = A(selectTargetAddress);
    const auto recordedUpdate = *reinterpret_cast<const uintptr_t*>(A(chaseTableAddress) + chaseUpdateSlot);
    const auto recordedResolve = *reinterpret_cast<const uintptr_t*>(A(destinationTableAddress));
    const bool updateBytes = !memcmp(reinterpret_cast<const void*>(update), updatePrologue, sizeof updatePrologue);
    const bool resolveBytes = !memcmp(reinterpret_cast<const void*>(resolve), resolvePrologue, sizeof resolvePrologue);
    const bool selectBytes = !memcmp(reinterpret_cast<const void*>(select), selectPrologue, sizeof selectPrologue);
    if (recordedUpdate != update || recordedResolve != resolve || !updateBytes || !resolveBytes || !selectBytes) {
        LOG("GPS pursuit: Steam task signature mismatch updateSlot=%08x/%08x destinationSlot=%08x/%08x bytes=%d/%d/%d",
            unsigned(recordedUpdate), unsigned(update), unsigned(recordedResolve), unsigned(resolve),
            updateBytes, resolveBytes, selectBytes);
        return;
    }
    const bool ready = patch(A(selectTargetAddress), selectPrologue, sizeof selectPrologue,
            reinterpret_cast<void*>(&TraceTarget), reinterpret_cast<void**>(&nativeSelectTarget))
        && patch(A(resolveAddress), resolvePrologue, sizeof resolvePrologue,
            reinterpret_cast<void*>(&TraceDestination), reinterpret_cast<void**>(&nativeResolve))
        && patch(A(updateAddress), updatePrologue, sizeof updatePrologue,
            reinterpret_cast<void*>(&TraceUpdate), reinterpret_cast<void**>(&nativeUpdate));
    LOG("GPS pursuit: diagnostic hooks installed=%d", ready);
}
}

