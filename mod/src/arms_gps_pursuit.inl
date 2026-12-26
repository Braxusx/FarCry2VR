// Drive-command target and current seat occupancy are tracked independently of short chase tasks.
namespace gps_pursuit {
static std::atomic<bool> ready{false}, enabled{false};
using Update = int (__fastcall *)(uint8_t*, void*, float);
using Resolve = bool (__fastcall *)(uint8_t*, void*, void*, float*);
using AgentTick = void (__fastcall *)(uint8_t*, void*, float);
static AgentTick nativeAgentTick, nativePawnTick;
using DrawMap = void (__fastcall *)(uint8_t*, void*, uint8_t*);
static Update nativeUpdate;
static Resolve nativeResolve;
static DrawMap nativeDrawMap;
constexpr uintptr_t ChaseVtable = 0x10ed67e8;
constexpr uintptr_t AgentVtable = 0x10ec40d0;
constexpr uintptr_t PawnAgentVtable = 0x10ec5078, PawnAgentTick = 0x10973490;
constexpr uintptr_t PawnInVehicle = 0x100e7410;
constexpr DWORD ContactFreshMs = 650;
constexpr DWORD ChaseGapMs = 2500;
constexpr DWORD AcquireMs = 180, TargetGapMs = 500, ControllerGapMs = 500;

struct Destination {
    const uint8_t* task;
    float point[3]{};
    bool resolved = false;
};
static thread_local Destination* current;

struct Contact {
    uint64_t vehicle = 0, driver = 0;
    DWORD updated = 0, lastChase = 0, firstPositive = 0, lastControl = 0, lastTarget = 0;
    bool visible = false, reportedUnknownSeat = false, boat = false;
    float position[3]{};
};
static Contact contacts[16];

struct FootContact {
    fc2vr::gps::FootAlert alert{};
    uint64_t id = 0;
    DWORD updated = 0;
    float position[3]{};
    bool visible = false, alerted = false, yellow = false;
};
static FootContact footContacts[fc2vr::gps::MaxFootContacts];

struct Display {
    DWORD tick = 0;
    uint8_t* graphics = nullptr;
    M4 inverseReference{}, bone{};
    float mapWidth = 0, mapHeight = 0;
    float screenWidth = 0, screenHeight = 0, screenDepth = 0;
};
static Display displays[2];

static bool HandheldMapActive() {
    return controls::MapPresentation() && !controls::MonocularOut() && !controls::PhoneOut();
}

static int DisplayMode() {
    if (HandheldMapActive() && GpsGfx()) return 0;
    return controls::VehicleMode() == 1 ? 1 : -1;
}

static bool FinitePoint(const float* p) {
    return std::isfinite(p[0]) && std::isfinite(p[1]) && std::isfinite(p[2]);
}

static bool __fastcall ResolveDestination(uint8_t* destination, void* edx, void* actorData, float* point) {
    const bool resolved = nativeResolve(destination, edx, actorData, point);
    if (current && destination == current->task + 0x38) {
        current->resolved = resolved && point && *reinterpret_cast<const uint32_t*>(destination + 4) == 17;
        if (current->resolved) memcpy(current->point, point, sizeof current->point);
    }
    return resolved;
}

struct OccupiedCar {
    uint64_t vehicle = 0;
    uint64_t driver = 0;
    const uint8_t* entity = nullptr;
    bool seatKnown = false, controller = false, boat = false;
};

static OccupiedCar ReadCar(const uint8_t* actor, const uint8_t* player) {
    OccupiedCar car;
    const auto* handle = *reinterpret_cast<Handle* const*>(actor + 4);
    if (!handle || IsBadReadPtr(handle, sizeof(Handle))) return car;
    car.entity = handle->ent;
    if (!car.entity || car.entity == player || IsBadReadPtr(car.entity + 8, 0x64)) return {};
    car.vehicle = (uint64_t(handle->idHi) << 32) | handle->idLo;
    uint64_t entityId = 0;
    memcpy(&entityId, car.entity + 8, sizeof entityId);
    if (!car.vehicle || car.vehicle == UINT64_MAX || car.vehicle != entityId) return {};

    const auto* vehicle = *reinterpret_cast<uint8_t* const*>(actor + 0x210);
    const auto* controller = *reinterpret_cast<uint8_t* const*>(actor + 0x220);
    car.controller = controller != nullptr;
    if (!vehicle || IsBadReadPtr(vehicle, 0x1c)) return car;
    const auto* vehicleHandle = *reinterpret_cast<Handle* const*>(vehicle + 8);
    if (!vehicleHandle || IsBadReadPtr(vehicleHandle, sizeof(Handle))
        || vehicleHandle->ent != car.entity || vehicleHandle->idHi != handle->idHi
        || vehicleHandle->idLo != handle->idLo) return car;
    car.boat = *reinterpret_cast<const int*>(vehicle + 0x14) == 1;

    const auto* data = *reinterpret_cast<uint8_t* const*>(vehicle + 0x10);
    if (!data || IsBadReadPtr(data, 0x14)) return car;
    const auto* seats = *reinterpret_cast<uint8_t* const*>(data + 0xc);
    const unsigned count = *reinterpret_cast<const unsigned*>(data + 0x10);
    if (!seats || count == 0 || count > 32 || IsBadReadPtr(seats, count * 0x50)) return car;

    using Driver = uint32_t* (__fastcall *)(const uint8_t*, void*, uint32_t*, int);
    uint32_t id[2]{UINT32_MAX, UINT32_MAX};
    reinterpret_cast<Driver>(A(0x100d88e0))(vehicle, nullptr, id, 0);
    car.seatKnown = true;
    const uint64_t driver = (uint64_t(id[1]) << 32) | id[0];
    uint64_t playerId = 0;
    memcpy(&playerId, player + 8, sizeof playerId);
    if (driver != UINT64_MAX && driver != playerId) car.driver = driver;
    return car;
}

using fc2vr::gps::CombatTarget;

static CombatTarget ReadCombatTarget(const uint8_t* actor, const uint8_t* player) {
    using ReadActorKey = bool (__fastcall *)(void*, void*, const void*, uint32_t*);
    const auto* key = reinterpret_cast<const uint32_t*>(A(0x10f9f7dc));
    auto* blackboard = *reinterpret_cast<void* const*>(actor + 0x68);
    auto* registry = *reinterpret_cast<void* const*>(A(0x11607608));
    if (!blackboard || IsBadReadPtr(blackboard, 0x1c) || !registry || !*key) return CombatTarget::Missing;
    uint32_t targetKey = UINT32_MAX;
    if (!reinterpret_cast<ReadActorKey>(A(0x1093f390))(blackboard, nullptr, key, &targetKey)
        || targetKey == UINT32_MAX) return CombatTarget::Missing;
    using FindTarget = const uint8_t* (__fastcall *)(void*, void*, uint32_t);
    const auto* target = reinterpret_cast<FindTarget>(A(0x10311d00))(registry, nullptr, targetKey);
    if (!target || IsBadReadPtr(target, 8)) return CombatTarget::Missing;

    const auto* table = *reinterpret_cast<const uintptr_t* const*>(target);
    if (!table || IsBadReadPtr(table, 0x58) || table[0x54 / 4] != A(0x103107e0)) return CombatTarget::Missing;
    const auto* handle = *reinterpret_cast<Handle* const*>(target + 4);
    if (!handle || IsBadReadPtr(handle, sizeof(Handle)) || !handle->ent) return CombatTarget::Missing;
    return handle->ent == player ? CombatTarget::Player : CombatTarget::Other;
}

static void UpdateContact(const OccupiedCar& car, CombatTarget target, bool chaseConfirmed) {
    if (!car.vehicle) return;
    const DWORD now = GetTickCount();
    float point[3]{};
    memcpy(point, car.entity + 0x60, sizeof point);
    if (!FinitePoint(point)) return;
    const bool positive = car.driver && car.controller && (chaseConfirmed || target == CombatTarget::Player);

    Lock();
    Contact* entry = nullptr;
    Contact* available = nullptr;
    for (auto& contact : contacts) {
        if (contact.vehicle == car.vehicle) { entry = &contact; break; }
        if (!available && (!contact.vehicle || now - contact.updated >= ContactFreshMs)) available = &contact;
    }
    if (!entry && positive) entry = available;
    const char* reason = nullptr;
    if (entry) {
        const bool fresh = entry->vehicle == car.vehicle && now - entry->updated < ContactFreshMs;
        const bool previous = fresh && entry->visible;
        const bool sameDriver = fresh && car.driver && entry->driver == car.driver;
        if (!car.seatKnown && previous) {
            if (!entry->reportedUnknownSeat) reason = "holding last position: seat state unavailable";
            entry->reportedUnknownSeat = true;
        } else if (positive || sameDriver) {
            if (!sameDriver) {
                *entry = {};
                entry->vehicle = car.vehicle;
                entry->driver = car.driver;
                entry->firstPositive = now;
            }
            entry->boat = car.boat;
            entry->reportedUnknownSeat = false;
            if (car.controller) entry->lastControl = now;
            if (positive) entry->lastTarget = now;
            if (chaseConfirmed) entry->lastChase = now;

            const bool controlRecent = car.controller || now - entry->lastControl < ControllerGapMs;
            const bool targetRecent = target == CombatTarget::Missing
                && ((entry->lastChase && now - entry->lastChase < ChaseGapMs)
                    || now - entry->lastTarget < TargetGapMs);
            const bool continuePursuit = controlRecent && (positive
                || (entry->visible && (target == CombatTarget::Player || targetRecent)));
            if (continuePursuit) {
                entry->updated = now;
                memcpy(entry->position, point, sizeof point);
                if (!entry->visible && (chaseConfirmed || now - entry->firstPositive >= AcquireMs)) {
                    entry->visible = true;
                    reason = chaseConfirmed ? "acquired: chase task" : "acquired: combat target";
                }
            } else {
                if (previous) reason = !controlRecent ? "removed: controller inactive"
                    : target == CombatTarget::Other ? "removed: target changed" : "removed: pursuit ended";
                *entry = {};
            }
        } else if (entry->vehicle == car.vehicle) {
            if (previous) reason = !car.driver ? "removed: driver seat empty or player controlled"
                : "removed: driver changed";
            *entry = {};
        }
    }
    Unlock();
    if (reason) {
        static std::atomic<unsigned> reports{0};
        if (reports.fetch_add(1, std::memory_order_relaxed) < 240)
            LOG("GPS pursuit: %s %s=%016llx driver=%016llx", reason, car.boat?"boat":"vehicle",
                static_cast<unsigned long long>(car.vehicle), static_cast<unsigned long long>(car.driver));
    }
}

static const uint8_t* LocalPlayer() {
    if (!g_csInit || controls::LoadingControls() || controls::MenuControls()) return nullptr;
    const auto* player = g_playerEntR;
    return player && !IsBadReadPtr(player + 8, 8) ? player : nullptr;
}

static void __fastcall TickVehicleAgent(uint8_t* actor, void* edx, float delta) {
    nativeAgentTick(actor, edx, delta);
    if(!GpsPursuitEnabled()) return;
    const auto* player = LocalPlayer();
    if (!player || !actor || *reinterpret_cast<const uintptr_t*>(actor) != A(AgentVtable)) return;

    struct Check { const void* actor; DWORD tick; };
    static thread_local Check checks[128]{};
    const DWORD now = GetTickCount();
    const auto slot = (reinterpret_cast<uintptr_t>(actor) >> 4) % 128;
    auto& check = checks[slot];
    if (check.actor == actor && now - check.tick < 90) return;
    check = {actor, now};

    const OccupiedCar car = ReadCar(actor, player);
    if (car.vehicle)
        UpdateContact(car, car.driver ? ReadCombatTarget(actor, player) : CombatTarget::Missing, false);
}

// CPawnAgent +0x268 is the CPawn passed to the game's own occupancy check
// in 10962DE0. Its IsDead flag is published as the native property at +0x244.
static void __fastcall TickPawnAgent(uint8_t* actor, void* edx, float delta) {
    nativePawnTick(actor, edx, delta);
    stealth::Observe(actor);
    if (!GpsPursuitEnabled() || !actor || *reinterpret_cast<const uintptr_t*>(actor) != A(PawnAgentVtable)) return;
    const auto* player = LocalPlayer();
    const auto* handle = *reinterpret_cast<Handle* const*>(actor + 4);
    if (!player || !handle || IsBadReadPtr(handle, sizeof(Handle))) return;
    const auto* entity = handle->ent;
    if (!entity || entity == player || IsBadReadPtr(entity + 8, 0x64)) return;
    uint64_t id = 0;
    memcpy(&id, entity + 8, sizeof id);
    if (!id || id == UINT64_MAX || id != ((uint64_t(handle->idHi) << 32) | handle->idLo)) return;

    const DWORD now = GetTickCount();
    struct Check { uint64_t id; DWORD tick; };
    static thread_local Check checks[128]{};
    auto& check = checks[(id ^ (id >> 32)) % 128];
    if (check.id == id && now - check.tick < 90) return;
    check = {id, now};

    auto* pawn = *reinterpret_cast<uint8_t* const*>(actor + 0x268);
    const auto* pawnHandle = pawn && !IsBadReadPtr(pawn, 0x14)
        ? *reinterpret_cast<Handle* const*>(pawn + 8) : nullptr;
    const auto* table = pawnHandle ? *reinterpret_cast<const uintptr_t* const*>(pawn) : nullptr;
    const bool ownedPawn = pawnHandle && !IsBadReadPtr(pawnHandle, sizeof(Handle))
        && pawnHandle->ent == entity && pawnHandle->idLo == handle->idLo && pawnHandle->idHi == handle->idHi
        && table && !IsBadReadPtr(table, 0x80) && !IsBadCodePtr(reinterpret_cast<FARPROC>(table[0x7c / 4]));
    using InVehicle = int (__cdecl *)(uint8_t*);
    const bool onFoot = ownedPawn && !actor[0x244]
        && !reinterpret_cast<InVehicle>(A(PawnInVehicle))(pawn);
    const CombatTarget target = onFoot ? ReadCombatTarget(actor, player) : CombatTarget::Other;
    float position[3]{};
    memcpy(position, entity + 0x60, sizeof position);
    using fc2vr::gps::Gun;
    unsigned army = ~0u, state = ~0u, flags = 0;
    if (onFoot && FinitePoint(position) && !IsBadReadPtr(actor + 0x26c, 12)) {
        // Low word of CGameAgent's 64-bit flags on both verified retail layouts.
        memcpy(&flags, actor + 0x190, sizeof flags);
        memcpy(&army, actor + 0x26c, sizeof army);
        memcpy(&state, actor + 0x274, sizeof state);
    }

    Lock();
    FootContact *entry = nullptr, *available = nullptr, *quiet = nullptr;
    for (auto& contact : footContacts) {
        if (contact.id == id) { entry = &contact; break; }
        if (!available && (!contact.id || now - contact.updated >= ContactFreshMs)) available = &contact;
        if (!contact.alerted && (!quiet || now - contact.updated > now - quiet->updated)) quiet = &contact;
    }
    const bool fresh = entry && now - entry->updated < ContactFreshMs;
    auto alert = fresh ? entry->alert : fc2vr::gps::FootAlert{};
    const bool previousInvestigation = alert.investigating;
    const Gun gun = alert.Update(army, state, target, flags, now);
    bool report = false;
    if (gun == Gun::Hidden) {
        if (entry) *entry = {};
    } else {
        if (!entry) entry = available ? available : (gun == Gun::Red ? quiet : nullptr);
        if (entry) {
            report = previousInvestigation != alert.investigating || (fresh && entry->yellow) != (gun == Gun::Yellow) ||
                     (fresh ? entry->alerted : false) != (gun == Gun::Red);
            entry->alert = alert;
            entry->id = id;
            entry->updated = now;
            entry->visible = true;
            entry->alerted = gun == Gun::Red;
            entry->yellow = gun == Gun::Yellow;
            memcpy(entry->position, position, sizeof position);
        }
    }
    Unlock();
    if (report) {
        static std::atomic<unsigned> changes{0};
        if (changes.fetch_add(1, std::memory_order_relaxed) < 200)
            LOG("GPS alert: pawn=%016llx state=%u investigation=%d combat=%d icon=%s",
                (unsigned long long)id, state, int(alert.investigating), int(alert.combat),
                gun == Gun::Red ? "red" : gun == Gun::Yellow ? "yellow" : "green");
    }
}

static int __fastcall UpdateChase(uint8_t* task, void* edx, float delta) {
    if (!GpsPursuitEnabled() || !task || *reinterpret_cast<const uintptr_t*>(task) != A(ChaseVtable))
        return nativeUpdate(task, edx, delta);
    auto* actor = *reinterpret_cast<uint8_t* const*>(task + 0xc);
    auto* vehicleAI = *reinterpret_cast<uint8_t* const*>(task + 0x34);
    Destination sample{task};
    auto* previous = current;
    current = &sample;
    const int result = nativeUpdate(task, edx, delta);
    current = previous;

    float playerPosition[3]{}, heading = 0.0f;
    const auto* player = LocalPlayer();
    if (!player || result != 0 || !actor || actor != vehicleAI
        || *reinterpret_cast<const uintptr_t*>(actor) != A(AgentVtable)
        || !sample.resolved || !FinitePoint(sample.point) || !PlayerState(playerPosition, &heading)) return result;
    if (std::hypot(playerPosition[0] - sample.point[0], playerPosition[1] - sample.point[1]) < .75f
        && std::abs(playerPosition[2] - sample.point[2]) < 1.35f) {
        const OccupiedCar car = ReadCar(actor, player);
        if (car.driver && ReadCombatTarget(actor, player) != CombatTarget::Other)
            UpdateContact(car, CombatTarget::Player, true);
    }
    return result;
}

static void CaptureDisplay(const uint8_t* compass, uint8_t* graphics, const fc2vr::gps_heading::Draw& draw) {
    if (!graphics || !g_csInit || controls::MenuControls() || controls::LoadingControls()
        || IsBadReadPtr(compass, 0xfc) || IsBadReadPtr(graphics, 0x1b0)) return;

    const bool handMap = HandheldMapActive();
    const bool driving = controls::VehicleMode() == 1;
    const DWORD now = GetTickCount();
    int seat = -1;
    Lock();
    if (handMap && graphics == g_gpsGfx && g_gpsTick && now - g_gpsTick < 200) seat = 0;
    else if (driving && graphics == dashboardGpsGraphics && dashboardTick && now - dashboardTick < 150) seat = 1;
    Unlock();
    if (seat < 0) return;

    const auto* anchor = *reinterpret_cast<uint8_t* const*>(compass + 0xe8);
    const auto* entity = anchor && !IsBadReadPtr(anchor + 0xc, 4)
        ? *reinterpret_cast<uint8_t* const*>(anchor + 0xc) : nullptr;
    if (!entity || IsBadReadPtr(entity + 0x30, sizeof(M4))) return;

    Display display;
    display.tick = now;
    display.graphics = graphics;
    display.mapWidth = *reinterpret_cast<const float*>(compass + 0x20);
    display.mapHeight = *reinterpret_cast<const float*>(compass + 0x24);
    display.screenWidth = *reinterpret_cast<const float*>(compass + 0xb8);
    display.screenHeight = *reinterpret_cast<const float*>(compass + 0xbc);
    display.screenDepth = *reinterpret_cast<const float*>(compass + 0xd0);
    if (!(display.mapWidth > 1.f && display.mapWidth < 10000.f
        && display.mapHeight > 1.f && display.mapHeight < 10000.f
        && display.screenWidth > .005f && display.screenWidth < .6f
        && display.screenHeight > .005f && display.screenHeight < .6f
        && std::abs(display.screenDepth) < .1f)) return;

    M4 reference;
    memcpy(reference.m, entity + 0x30, sizeof reference.m);
    reference.m[0][3] = reference.m[1][3] = reference.m[2][3] = 0;
    reference.m[3][3] = 1;
    if (seat==0) draw.AlignMarkers(entity,reference.m);
    if (!Inv(reference, display.inverseReference)) return;

    const int bone = *reinterpret_cast<const int*>(compass + 0x30);
    display.bone = M4{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
    if (bone != -1) {
        auto* container = graphics + 0xe0;
        const unsigned count = *reinterpret_cast<const unsigned*>(container + 0x2c);
        const auto* bones = *reinterpret_cast<const Bone* const*>(container + 0x20);
        if (bone < 0 || unsigned(bone) >= count || count > 256 || !bones
            || IsBadReadPtr(bones + bone, sizeof(Bone))) return;
        memcpy(display.bone.m, bones[bone].model, sizeof display.bone.m);
    }

    Lock();
    const bool first = !displays[seat].tick;
    displays[seat] = display;
    Unlock();
    if (first) LOG("GPS pursuit: %s map %.1fx%.1f screen %.4fx%.4f bone=%d",
        seat ? "dashboard" : "handheld", display.mapWidth, display.mapHeight,
        display.screenWidth, display.screenHeight, bone);
}

// Only the compass tile draw gets a corrected stack-local Euler triplet.
static thread_local fc2vr::gps_heading::Draw currentDraw{};
static bool headingReady=false;
// Native icon projection runs separately from the tile draw. Only use a
// recently identified handheld anchor, and never modify the entity itself.
static std::atomic<const void*> handheldAnchor{nullptr};
static std::atomic<DWORD> handheldAt{0};
static std::atomic<unsigned> iconReads{0};
static const M4* __fastcall IconReference(uint8_t* entity,void*) {
    auto* native=reinterpret_cast<const M4*>(entity+0x30);
    if(entity!=handheldAnchor.load() || GetTickCount()-handheldAt.load()>200
        || controls::VehicleMode() || !HandheldMapActive() || controls::MenuControls()
        || controls::LoadingControls() || !GpsGfx())return native;
    fc2vr::gps_heading::Draw draw{entity,AppliedBodyYaw()};
    if(!std::isfinite(draw.transferred))return native;
    alignas(16) static thread_local M4 copy;
    memcpy(&copy,native,sizeof copy);
    draw.used=true;
    draw.AlignMarkers(entity,copy.m);
    ++iconReads;
    return &copy;
}
using ReadAngles=float* (__fastcall*)(uint8_t*,void*,float*);
static float* __fastcall MapAngles(uint8_t* entity,void* edx,float* out) {
    auto* result=reinterpret_cast<ReadAngles>(g_base+gameaddr::LocalRva(0x4d20c0))(entity,edx,out);
    currentDraw.Apply(entity,result,out);
    return result;
}
static void __fastcall DrawCompass(uint8_t* compass, void* edx, uint8_t* graphics) {
    const auto saved=currentDraw;
    currentDraw={};
    if (headingReady && graphics && !controls::VehicleMode() && !controls::MenuControls()
        && !controls::LoadingControls() && HandheldMapActive() && graphics==GpsGfx()
        && compass && !IsBadReadPtr(compass,0xfc)) {
        const auto* anchor=*reinterpret_cast<uint8_t* const*>(compass+0xe8);
        if(anchor && !IsBadReadPtr(anchor+0xc,4)){
            currentDraw.anchor=*reinterpret_cast<uint8_t* const*>(anchor+0xc);
            currentDraw.transferred=AppliedBodyYaw();
            handheldAnchor.store(currentDraw.anchor);
            handheldAt.store(GetTickCount());
        }
    }
    nativeDrawMap(compass, edx, graphics);
    const auto draw=currentDraw;
    currentDraw=saved;
    if(GpsPursuitEnabled()) CaptureDisplay(compass, graphics,draw);
    static thread_local DWORD last=0;
    if(draw.anchor && GetTickCount()-last>=1000){
        last=GetTickCount();
        DLOG("handheld GPS used=%d native=%.3f transferred=%.3f shown=%.3f icons=%u",
            draw.used,draw.raw,draw.transferred,draw.corrected,iconReads.exchange(0));
    }
}

static void Install(PatchFn patch) {
    if (!gameaddr::Verified() || !patch) return;
    const bool steam = gameaddr::Detect() == gameaddr::Steam;
    constexpr uintptr_t update = 0x109eea50, resolve = 0x109f6b00, compass = 0x1008a9b0;
    constexpr uintptr_t agent = 0x10955aa0, entityHandle = 0x103107e0;
    constexpr uint8_t updateBytes[]{0x81, 0xec, 0xa0, 0x01, 0x00, 0x00};
    constexpr uint8_t resolveBytes[]{0x81, 0xec, 0x80, 0x00, 0x00, 0x00};
    constexpr uint8_t agentBytes[]{0x83, 0xec, 0x0c, 0x56, 0x8b, 0xf1};
    constexpr uint8_t findBytes[]{0x51, 0x56, 0x57, 0x8b, 0x79, 0x54};
    constexpr uint8_t keyBytes[]{0x8b, 0x44, 0x24, 0x04, 0x56, 0x8b, 0xf1};
    constexpr uint8_t seatBytes[]{0x8b, 0x44, 0x24, 0x08, 0x8b, 0x49, 0x10};
    constexpr uint8_t compassBytes[]{0x55, 0x8b, 0xec, 0x83, 0xe4, 0xf0};
    const auto match = [](uintptr_t site, const auto& bytes) {
        const auto* code = reinterpret_cast<const void*>(A(site));
        return code && !IsBadReadPtr(code, sizeof bytes) && !memcmp(code, bytes, sizeof bytes);
    };
    const auto pointsTo = [](uintptr_t table, size_t offset, uintptr_t target) {
        const auto base = A(table), expected = A(target);
        const auto* slot = reinterpret_cast<const uintptr_t*>(base + offset);
        return base && expected && !IsBadReadPtr(slot, sizeof *slot) && *slot == expected;
    };
    const auto readableGlobal = [](uintptr_t address) {
        const auto* global = reinterpret_cast<const void*>(A(address));
        return global && !IsBadReadPtr(global, sizeof(uint32_t));
    };
    if (!pointsTo(ChaseVtable, 0x38, update)
        || !pointsTo(0x10ec1304, 0, resolve)
        || !match(update, updateBytes) || !match(resolve, resolveBytes)
        || !pointsTo(AgentVtable, 0xb0, agent)
        || !pointsTo(AgentVtable, 0x54, entityHandle)
        || !match(agent, agentBytes) || !match(0x10311d00, findBytes)
        || !match(0x1093f390, keyBytes) || !match(0x100d88e0, seatBytes)
        || !match(compass, compassBytes)
        || !readableGlobal(0x10f9f7dc) || !readableGlobal(0x11607608)) {
        LOG("GPS pursuit: marker hooks refused a mismatched engine signature (%s)", gameaddr::Name());
        return;
    }
    constexpr uint8_t mountBytes[]{0x83, 0xec, 0x08, 0x8b, 0x4c, 0x24, 0x0c, 0x8b, 0x01, 0x8b, 0x50, 0x7c};
    // The pawn trampoline begins with a load of the relocated engine clock.
    const uint32_t clockAddress = uint32_t(A(0x11606360));
    uint8_t pawnBytes[]{0x83, 0xec, 0x14, 0xa1, 0, 0, 0, 0};
    memcpy(pawnBytes + 4, &clockAddress, sizeof clockAddress);
    const bool pawnVerified = clockAddress
        && pointsTo(PawnAgentVtable, 0xb0, PawnAgentTick)
        && pointsTo(PawnAgentVtable, 4, 0x10909690)
        && pointsTo(PawnAgentVtable, 0x54, entityHandle)
        && match(PawnAgentTick, pawnBytes) && match(PawnInVehicle, mountBytes);
    if (!steam && !pawnVerified) {
        LOG("GPS pursuit: foot marker hooks refused a mismatched engine signature (%s)", gameaddr::Name());
        return;
    }

    const bool carsReady = patch(A(resolve), resolveBytes, sizeof resolveBytes,
            reinterpret_cast<void*>(&ResolveDestination), reinterpret_cast<void**>(&nativeResolve))
        && patch(A(update), updateBytes, sizeof updateBytes,
            reinterpret_cast<void*>(&UpdateChase), reinterpret_cast<void**>(&nativeUpdate))
        && patch(A(agent), agentBytes, sizeof agentBytes,
            reinterpret_cast<void*>(&TickVehicleAgent), reinterpret_cast<void**>(&nativeAgentTick))
        && patch(A(compass), compassBytes, sizeof compassBytes,
            reinterpret_cast<void*>(&DrawCompass), reinterpret_cast<void**>(&nativeDrawMap));
    const bool pawnReady = carsReady && pawnVerified && patch(A(PawnAgentTick), pawnBytes, sizeof pawnBytes,
        reinterpret_cast<void*>(&TickPawnAgent), reinterpret_cast<void**>(&nativePawnTick));
    // GOG exposes the option once both marker sources are installed. Steam
    // retains the established vehicle-only fallback if its pawn hook fails.
    if(carsReady && gameaddr::Verified()){
        const uint8_t site[]{0x8d,0x44,0x24,0x28,0x50,0x8b,0xcf,0xe8,uint8_t(steam?0x2b:0xeb),uint8_t(steam?0x55:0x89),uint8_t(steam?0x45:0x44),0,0xd9,0x40,8};
        headingReady=!memcmp(reinterpret_cast<const void*>(g_base+gameaddr::LocalRva(0x896c9)),site,sizeof site)
            && RedirectKnownCall(g_base+gameaddr::LocalRva(0x896c9)+7,g_base+gameaddr::LocalRva(0x4d20c0),(void*)&MapAngles,"handheld GPS");
        constexpr uint8_t getter[]{0x8d,0x41,0x30,0xc3};
        bool icons=headingReady && !memcmp(reinterpret_cast<void*>(g_base+gameaddr::LocalRva(0x86a200)),getter,sizeof getter);
        for(unsigned site:{gameaddr::LocalRva(0x87c22),gameaddr::LocalRva(0x88271)}){
            auto* code=reinterpret_cast<const uint8_t*>(g_base+site);
            icons=icons && code[0]==0xe8 && code[5]==0x8b &&
                g_base+site+5+*reinterpret_cast<const int32_t*>(code+1)==g_base+gameaddr::LocalRva(0x86a200);
        }
        if(icons)for(unsigned site:{gameaddr::LocalRva(0x87c22),gameaddr::LocalRva(0x88271)})
            icons=RedirectKnownCall(g_base+site,g_base+gameaddr::LocalRva(0x86a200),(void*)&IconReference,"GPS icons") && icons;
        LOG("handheld GPS installed=%d icons=%d",headingReady,icons);
    }
    stealth::Install(patch,pawnReady);
    ready.store(carsReady && (steam || pawnReady), std::memory_order_release);
    LOG("GPS pursuit: marker hooks installed=%d (%s)", carsReady, gameaddr::Name());
    LOG("GPS pursuit: foot marker hook installed=%d (%s)", pawnReady, gameaddr::Name());
}
}

bool GpsPursuitAvailable() { return gps_pursuit::ready.load(std::memory_order_acquire); }
bool GpsPursuitEnabled() { return gps_pursuit::enabled.load(std::memory_order_acquire); }
void SetGpsPursuitEnabled(bool enabled) {
    gps_pursuit::enabled.store(enabled && GpsPursuitAvailable(),std::memory_order_release);
    if(!enabled && g_csInit) {
        Lock();
        for(auto& contact:gps_pursuit::contacts) contact={};
        for(auto& contact:gps_pursuit::footContacts) contact={};
        for(auto& display:gps_pursuit::displays) display={};
        Unlock();
    }
}

bool GpsPursuitDepthNeeded() {
    if (!GpsPursuitEnabled() || !g_csInit) return false;
    const int mode = gps_pursuit::DisplayMode();
    if (mode < 0) return false;
    const DWORD now = GetTickCount();
    bool needed = false;
    Lock();
    for (const auto& contact : gps_pursuit::contacts) {
        if (contact.visible && now - contact.updated < gps_pursuit::ContactFreshMs) {
            needed = true;
            break;
        }
    }
    if (!needed) {
        for (const auto& contact : gps_pursuit::footContacts)
            if (contact.visible && now - contact.updated < gps_pursuit::ContactFreshMs) {
                needed = true;
                break;
            }
    }
    Unlock();
    return needed;
}

unsigned GpsPursuitMarkers(const fc2vr::tracking::BodyPose& seat, GpsPursuitMarker* output, unsigned capacity, bool firstEye, int captureEye) {
    if (!GpsPursuitEnabled() || !g_csInit || !output || !capacity
        || controls::LoadingControls() || controls::MenuControls() || controls::PhoneOut()) return 0;
    struct StereoContacts {
        gps_pursuit::Display display;
        fc2vr::gps::ContactPosition active[fc2vr::gps::MaxContacts];
        unsigned count = 0, projected = 0, shifted = 0;
        float iconFraction = 0;
        fc2vr::gps::MarkerPoint points[fc2vr::gps::MaxMarkers]{};
        int mode = -1;
        bool fresh = false;
    };
    static thread_local StereoContacts snapshot;
    struct DisplayLayout {
        fc2vr::gps::MarkerLayout markers;
        fc2vr::gps::ContactMotion motion;
        const void* graphics = nullptr;
        DWORD time = 0;
        float iconFraction = 0.f;
    };
    static thread_local DisplayLayout layouts[2];
    if (firstEye) {
        snapshot.projected = 0;
        snapshot.shifted = 0;
        snapshot.mode = gps_pursuit::DisplayMode();
        snapshot.count = 0;
        snapshot.fresh = false;
        if (snapshot.mode >= 0) {
            const DWORD now = GetTickCount();
            Lock();
            snapshot.display = gps_pursuit::displays[snapshot.mode];
            const auto* graphics = snapshot.mode ? dashboardGpsGraphics : g_gpsGfx;
            snapshot.fresh = graphics && graphics == snapshot.display.graphics && snapshot.display.tick
                && now - snapshot.display.tick < 180;
            const auto add = [&](uint64_t id, const float* position, bool onFoot, bool alerted, bool yellow = false, bool boat = false) {
                auto& entry = snapshot.active[snapshot.count++];
                entry.id = id;
                memcpy(entry.world, position, sizeof entry.world);
                entry.onFoot = onFoot; entry.boat = boat;
                entry.alerted = alerted; entry.yellow = yellow;
            };
            for (const auto& contact : gps_pursuit::contacts)
                if (contact.visible && now - contact.updated < gps_pursuit::ContactFreshMs)
                    add(contact.vehicle, contact.position, false, true, false, contact.boat);
            // Reserve the limited display slots for pursuit and active threats first.
            for (int priority : {2, 1, 0})
                for (const auto& contact : gps_pursuit::footContacts)
                    if ((contact.alerted ? 2 : contact.yellow ? 1 : 0) == priority && contact.visible && now - contact.updated < gps_pursuit::ContactFreshMs)
                        add(contact.id, contact.position, true, contact.alerted, contact.yellow);
            Unlock();
            if (snapshot.fresh) {
                const auto& display = snapshot.display;
                auto& layout = layouts[snapshot.mode];
                const DWORD elapsed = now - layout.time;
                const bool reset = layout.graphics != display.graphics || !layout.time || elapsed > 150;
                if (reset) {
                    layout.markers = {};
                    layout.motion = {};
                }
                layout.motion.Update(snapshot.active, snapshot.count, elapsed);
                const unsigned limit = std::min(capacity, fc2vr::gps::MaxMarkers);
                for (unsigned i = 0; i < snapshot.count && snapshot.projected < limit; ++i) {
                    const auto& contact = snapshot.active[i];
                    float local[3];
                    XformPt(display.inverseReference, contact.world, local);
                    const float x = local[0] / display.mapWidth, y = local[1] / display.mapHeight;
                    if (std::abs(x) <= .5f && std::abs(y) <= .5f)
                        snapshot.points[snapshot.projected++] = {contact.id, x, y, x, y, contact.onFoot, contact.alerted, contact.yellow, contact.boat};
                }
                const float desired = snapshot.projected > 1 ? .095f : .13f;
                if (reset) {
                    layout.iconFraction = desired;
                } else {
                    const float blend = 1.f - std::exp(-float(elapsed) / 65.f);
                    layout.iconFraction += blend * (desired - layout.iconFraction);
                }
                layout.graphics = display.graphics;
                layout.time = now;
                snapshot.iconFraction = layout.iconFraction;
                const float height = snapshot.iconFraction * .75f * display.screenWidth / display.screenHeight;
                snapshot.shifted = layout.markers.Update(snapshot.points, snapshot.projected,
                    snapshot.iconFraction, height, elapsed);
            }
        }
    }
    const int mode = snapshot.mode;
    if (mode < 0) return 0;
    const auto& display = snapshot.display;
    const unsigned count = snapshot.count;
    static const char* previousReason[2]{};
    static unsigned previousCount[2]{}, previousShifted[2]{}, previousFoot[2]{};
    const auto report = [&](const char* reason, unsigned visible, unsigned shifted = 0, unsigned foot = 0) {
        if (firstEye && (previousReason[mode] != reason || previousCount[mode] != visible
            || previousFoot[mode] != foot || previousShifted[mode] != shifted)) {
            previousReason[mode] = reason;
            previousCount[mode] = visible;
            previousShifted[mode] = shifted;
            previousFoot[mode] = foot;
            static unsigned budget = 160;
            if (budget) {
                --budget;
                LOG("GPS pursuit: %s %s contacts=%u visible=%u separated=%u foot=%u",
                    mode ? "dashboard" : "handheld", reason, count, visible, shifted, foot);
            }
        }
    };
    if (!snapshot.fresh) {
        report("awaiting map transform", 0);
        return 0;
    }
    if (!count) {
        report("no active contact", 0);
        return 0;
    }

    M4 screen{};
    bool worldDepth=false;
    if (mode == 1) {
        M4 model;
        if (!DashboardGpsMatrix(seat, &model.m[0][0])) {
            report("awaiting seat pose", 0);
            return 0;
        }
        screen = Mul(display.bone, model);
    } else {
        const auto entity = reinterpret_cast<uintptr_t>(late::Entity(display.graphics));
        const late::EyeMapScreen* submitted = nullptr;
        for (const auto& entry : late::eyeMapScreens) {
            if (entity && entry.entity == entity) { submitted = &entry; break; }
        }
        if (submitted) {
            memcpy(screen.m, submitted->world.data(), sizeof screen.m);
            worldDepth=submitted->worldDepth;
            static bool logged[2]{};
            const bool corrected=submitted->corrected;
            if (captureEye>=0 || !logged[corrected]) {
                logged[corrected]=true;
                LOG("GPS pursuit: handheld tile=%s captureEye=%d",
                    corrected ? "late-corrected" : "native", captureEye);
            }
        } else {
            if(captureEye>=0) LOG("GPS pursuit: handheld tile=unavailable captureEye=%d",captureEye);
            report("awaiting submitted GPS tile", 0);
            return 0;
        }
    }
    unsigned visible = 0, visibleFoot = 0;
    for (unsigned i = 0; i < snapshot.projected; ++i) {
        const auto& point = snapshot.points[i];
        auto& marker = output[visible];
        marker.handheld = mode == 0;
        marker.onFoot = point.onFoot; marker.boat = point.boat;
        marker.alerted = point.alerted; marker.yellow = point.yellow;
        marker.worldDepth = worldDepth;
        const auto normal=Read3(screen.m[2]);
        const float length=std::sqrt(DotProduct(normal,normal));
        const float lift=worldDepth && length>1e-6f ? late::HandheldMarkerLift/length : 0.f;
        const float surface[]{point.iconX * display.screenWidth, point.iconY * display.screenHeight, display.screenDepth+lift};
        XformPt(screen, surface, marker.center);
        memcpy(marker.right, screen.m[0], sizeof marker.right);
        memcpy(marker.up, screen.m[1], sizeof marker.up);
        marker.width = display.screenWidth * snapshot.iconFraction
            * std::sqrt(marker.right[0]*marker.right[0] + marker.right[1]*marker.right[1] + marker.right[2]*marker.right[2]);
        if (gps_pursuit::FinitePoint(marker.center) && gps_pursuit::FinitePoint(marker.up)
            && marker.width > .0005f && marker.width < .25f) {
            ++visible;
            if (point.onFoot) ++visibleFoot;
        }
    }
    report(visible ? "projected" : "outside map bounds", visible, snapshot.shifted, visibleFoot);
    return visible;
}
