module;

#include <common.hxx>

export module fpsfixes;

import common;
import dunia;

// hkpCharacterInput.
static constexpr uint32_t nInputIsSupported = 0x31;
static constexpr uint32_t nInputUp = 0x10;
static constexpr uint32_t nInputSurfaceVelocity = 0x50;
static constexpr uint32_t nInputVelocity = 0x90;

// Upward m/s over the surface at which the character counts as rising; rest carries ~0.02 m/s of
// depenetration residual, a jump launches at 6.
static constexpr float fRisingVelocity = 0.5f;

// hkpStepInfo, as hkpCharacterRigidBody::checkSupport is handed it.
static constexpr uint32_t nStepInfoDeltaTime = 0x08;

// The frame time the movement constants were tuned against: the 30fps console target.
static constexpr float fReferenceDelta = 1.0f / 30.0f;

// Floor for the support probe's delta time; the probe travels 1 m/s, so also its reach, 33.3mm.
static constexpr float fSupportProbeMinDelta = fReferenceDelta;

// FUN_100ACD10 once it has stored the velocity, ESI still the owner: frame time and velocity out.
static constexpr uint32_t nRootMotionDeltaSlot = 0x28;
static constexpr uint32_t nRootMotionVelocitySlot = 0x2C;
static constexpr ptrdiff_t nRootMotionVelocityStored = 0x09;

// The owner's animation: the root it wants, the body's position it started from, and their
// difference, the root motion the engine divides by the frame time.
static constexpr uint32_t nOwnerAnimation = 0x14;
static constexpr uint32_t nAnimationRootOut = 0x1A60;
static constexpr uint32_t nAnimationRootIn = 0x1E30;
static constexpr uint32_t nAnimationRootMotion = 0x1EF0;

// The engine's own speed ceiling.
static constexpr float fRootMotionMaxSpeed = 20.0f;

// A wanted root this far from the last one is a placement, not a step.
static constexpr float fRootMotionPlacement = 2.0f;

// Longest an owner's last wanted root is kept after it last moved; only bounds the table.
static constexpr ULONGLONG nRootMotionForgetMs = 5000;

// Most AI movement ticks one frame may catch up on; past that a hitch is dropped.
static constexpr int nMaxMoveTicks = 3;

static constexpr float fTwoPi = 6.2831853f;

// Into the counter's step patterns: the TEST of the steps-left field, not the load ahead of it,
// whose write the trampoline would overwrite.
static constexpr ptrdiff_t nCounterStepTest = 0x0E;

// Into the GUI sound's pattern: the playable-id CMP, and the not-found value's absolute address.
static constexpr ptrdiff_t nGuiSoundCompare = 0x0B;
static constexpr ptrdiff_t nGuiSoundNotFound = 0x0D;

// hkpRigidBody.
static constexpr uint32_t nBodyWorld = 0x08;
static constexpr uint32_t nBodyMotion = 0xD0;
static constexpr uint32_t nBodyTransform = 0xE0;

// hkpWorld to its simulation, whose current time trails the last fixed step by the frame's remainder.
static constexpr uint32_t nWorldSimulation = 0x08;
static constexpr uint32_t nSimulationCurrentTime = 0x14;

// Into the ragdoll pose pattern: the LEA after the transform is pushed and the x87 stack is popped.
static constexpr ptrdiff_t nRagdollTransformPushed = 0x14;

// hkpMotion::approxTransformAt, callee cleans the time and the output.
using ApproxTransformAt_t = void(__fastcall*)(void* pMotion, void* pEdx, float fTime, float* pTransformOut);

static ApproxTransformAt_t ApproxTransformAt = nullptr;

// Per thread, as poses can be read from more than one job at once.
static thread_local float RagdollTransform[16];

static SafetyHookInline InAirChangeHook{};
static SafetyHookInline CheckSupportHook{};
static SafetyHookMid RootMotionVelocityHook{};
static SafetyHookInline AiMoveHook{};
static SafetyHookInline ApplyMoveHook{};
static SafetyHookMid GuiSoundHook{};
static SafetyHookMid CounterStepUpHook{};
static SafetyHookMid CounterStepDownHook{};
static SafetyHookMid RagdollTransformHook{};

// The id the fetch answers when there is no sound, read out of the compare.
static const int32_t* pGuiSoundNotFound = nullptr;

// Longest a key is remembered after it last came up; only bounds the tables.
static constexpr double fThrottleForget = 5.0;

// Locked rather than assume the GUI update is the only thread here.
static std::mutex ThrottleMutex;

static bool ThrottleDue(std::map<uintptr_t, int64_t>& Table, uintptr_t nKey)
{
    LARGE_INTEGER counter{};
    LARGE_INTEGER frequency{};
    QueryPerformanceCounter(&counter);
    QueryPerformanceFrequency(&frequency);

    if (frequency.QuadPart == 0)
        return true;

    const auto nNow = counter.QuadPart;
    const auto nInterval = static_cast<int64_t>(static_cast<double>(frequency.QuadPart) * fReferenceDelta);

    std::scoped_lock lock(ThrottleMutex);

    auto entry = Table.find(nKey);
    if (entry != Table.end() && nNow - entry->second < nInterval)
        return false;

    if (entry != Table.end())
        entry->second = nNow;
    else
        Table.emplace(nKey, nNow);

    const auto nForget = static_cast<int64_t>(static_cast<double>(frequency.QuadPart) * fThrottleForget);
    for (auto it = Table.begin(); it != Table.end();)
        it = (nNow - it->second > nForget) ? Table.erase(it) : std::next(it);

    return true;
}

// Keyed on the sound id: two elements asking for the same sound in one frame is the case being cut.
static std::map<uintptr_t, int64_t> GuiSoundLast;

// Keyed on the element, so two counters rolling at once each keep their own rate.
static std::map<uintptr_t, int64_t> CounterStepLast;

// ESI holds the id the name lookup just answered; the branch that skips the play follows.
static void GuiSound(SafetyHookContext& regs)
{
    if (pGuiSoundNotFound == nullptr)
        return;

    const auto nSoundId = static_cast<int32_t>(regs.esi);

    // Already on its way to the skip. Nothing to hold an interval against.
    if (nSoundId == *pGuiSoundNotFound)
        return;

    if (!ThrottleDue(GuiSoundLast, static_cast<uintptr_t>(static_cast<uint32_t>(nSoundId))))
        regs.esi = static_cast<uintptr_t>(*pGuiSoundNotFound);
}

// TEST of the steps-left field; zero here withholds the step, ESI is the element. The roll's timer
// is decremented either way, so this does not stall it.
static void CounterStep(SafetyHookContext& regs)
{
    if (regs.eax == 0)
        return;

    if (!ThrottleDue(CounterStepLast, static_cast<uintptr_t>(regs.esi)))
        regs.eax = 0;
}

static float UpwardVelocity(uintptr_t nInput)
{
    const auto* pUp = reinterpret_cast<const float*>(nInput + nInputUp);
    const auto* pVelocity = reinterpret_cast<const float*>(nInput + nInputVelocity);
    const auto* pSurface = reinterpret_cast<const float*>(nInput + nInputSurfaceVelocity);

    return pUp[0] * (pVelocity[0] - pSurface[0])
        + pUp[1] * (pVelocity[1] - pSurface[1])
        + pUp[2] * (pVelocity[2] - pSurface[2]);
}

// hkpCharacterStateInAir::change. Entered __thiscall, so ECX is carried through the trampoline.
static void __fastcall InAirChange(void* pThis, void* pEdx, void* pContext, void* pInput,
    void* pOutput)
{
    auto* pSupported = reinterpret_cast<uint8_t*>(reinterpret_cast<uintptr_t>(pInput) + nInputIsSupported);
    const auto nSupported = *pSupported;

    if (nSupported != 0 && UpwardVelocity(reinterpret_cast<uintptr_t>(pInput)) > fRisingVelocity)
        *pSupported = 0;

    InAirChangeHook.fastcall(pThis, pEdx, pContext, pInput, pOutput);

    // Restored either way: the states at controller+0x64 and +0x68 read the flag again this frame.
    *pSupported = nSupported;
}

// hkpCharacterRigidBody::checkSupport. The step info is the input's own copy at input+0x70, so
// this writes input+0x78, hence the restore.
static void __fastcall CheckSupport(void* pThis, void* pEdx, uint8_t* pStepInfo, void* pSurface)
{
    auto* pDelta = reinterpret_cast<float*>(pStepInfo + nStepInfoDeltaTime);
    const auto fOriginal = *pDelta;

    if (fOriginal < fSupportProbeMinDelta)
        *pDelta = fSupportProbeMinDelta;

    CheckSupportHook.fastcall(pThis, pEdx, pStepInfo, pSurface);

    *pDelta = fOriginal;
}

struct Vector3
{
    float x;
    float y;
    float z;
};

static Vector3 ReadVector(uintptr_t nAddress)
{
    const auto* p = reinterpret_cast<const float*>(nAddress);
    return { p[0], p[1], p[2] };
}

static float Length(const Vector3& v)
{
    return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
}

struct RootMotionHistory
{
    Vector3 LastRootOut;
    ULONGLONG nLastSeen;
};

static std::mutex RootMotionMutex;
static std::map<uintptr_t, RootMotionHistory> RootMotionHistories;
static ULONGLONG nRootMotionLastPrune = 0;

// The wanted root from the owner's previous step, or false the first time and after a placement.
static bool SwapLastRootOut(uintptr_t nOwner, const Vector3& rootOut, Vector3& lastRootOut)
{
    const auto nNow = GetTickCount64();

    std::scoped_lock lock(RootMotionMutex);

    auto [it, bNew] = RootMotionHistories.try_emplace(nOwner, RootMotionHistory{ rootOut, nNow });
    lastRootOut = it->second.LastRootOut;
    it->second.LastRootOut = rootOut;
    it->second.nLastSeen = nNow;

    if (nNow - nRootMotionLastPrune > nRootMotionForgetMs)
    {
        nRootMotionLastPrune = nNow;
        for (auto old = RootMotionHistories.begin(); old != RootMotionHistories.end();)
        {
            const auto bStale = nNow - old->second.nLastSeen > nRootMotionForgetMs;
            old = bStale ? RootMotionHistories.erase(old) : std::next(old);
        }
    }

    const Vector3 step{ rootOut.x - lastRootOut.x, rootOut.y - lastRootOut.y, rootOut.z - lastRootOut.z };
    return !bNew && Length(step) < fRootMotionPlacement;
}

// The engine divides root motion, wanted root minus body, by the frame time. Its step since the last
// wanted root is per frame, but the gap the body left behind persists, and correcting that per frame
// drives a blocked body ten times harder at 300fps. The gap is closed at the 30fps rate instead. AI
// arrives here on its 30Hz tick, so this is left with the player's scripted scenes.
static void RootMotionVelocity(SafetyHookContext& regs)
{
    const auto nOwner = regs.esi;
    if (nOwner == 0)
        return;

    const auto nAnimation = *reinterpret_cast<uintptr_t*>(nOwner + nOwnerAnimation);
    if (nAnimation == 0)
        return;

    const auto rootOut = ReadVector(nAnimation + nAnimationRootOut);
    const auto rootIn = ReadVector(nAnimation + nAnimationRootIn);

    // Kept every step, so the history is current whenever the frame rate climbs.
    Vector3 lastRootOut{};
    if (!SwapLastRootOut(nOwner, rootOut, lastRootOut))
        lastRootOut = rootIn;

    // At 30fps or below, and with no root motion, the engine's own answer is the 30fps one.
    const auto fDelta = *reinterpret_cast<float*>(regs.esp + nRootMotionDeltaSlot);
    if (fDelta <= 0.0f || fDelta >= fReferenceDelta)
        return;

    if (Length(ReadVector(nAnimation + nAnimationRootMotion)) <= 0.0f)
        return;

    Vector3 velocity{
        (rootOut.x - lastRootOut.x) / fDelta + (lastRootOut.x - rootIn.x) / fReferenceDelta,
        (rootOut.y - lastRootOut.y) / fDelta + (lastRootOut.y - rootIn.y) / fReferenceDelta,
        (rootOut.z - lastRootOut.z) / fDelta + (lastRootOut.z - rootIn.z) / fReferenceDelta,
    };

    const auto fSpeed = Length(velocity);
    if (fSpeed > fRootMotionMaxSpeed)
    {
        const auto fScale = fRootMotionMaxSpeed / fSpeed;
        velocity = { velocity.x * fScale, velocity.y * fScale, velocity.z * fScale };
    }

    auto* pVelocity = *reinterpret_cast<float**>(regs.esp + nRootMotionVelocitySlot);
    pVelocity[0] = velocity.x;
    pVelocity[1] = velocity.y;
    pVelocity[2] = velocity.z;
}

// An AI pawn's movement on 30Hz ticks: the velocity a tick decides is held until the next, as at
// 30fps, and the heading is interpolated between the last two so turning stays smooth.
struct AiMoveState
{
    float fCarry = 0.0f;
    float Velocity[3]{};
    float fYawFrom = 0.0f;
    float fYawTo = 0.0f;
    bool bTicked = false;
    ULONGLONG nLastSeen = 0;
};

static std::mutex AiMoveMutex;
static std::map<uintptr_t, AiMoveState> AiMoveStates;
static ULONGLONG nAiMoveLastPrune = 0;

// The tick in flight on this thread, and what it handed the controller.
static thread_local void* pTickingPawn = nullptr;
static thread_local bool bTickApplied = false;
static thread_local float TickVelocity[3]{};
static thread_local float fTickYaw = 0.0f;

// Map nodes stay put, and only states idle for seconds are pruned, so the reference outlives the lock.
static AiMoveState& AiMoveStateFor(void* pPawn)
{
    const auto nNow = GetTickCount64();

    std::scoped_lock lock(AiMoveMutex);

    if (nNow - nAiMoveLastPrune > nRootMotionForgetMs)
    {
        nAiMoveLastPrune = nNow;
        for (auto it = AiMoveStates.begin(); it != AiMoveStates.end();)
        {
            const auto bStale = nNow - it->second.nLastSeen > nRootMotionForgetMs;
            it = bStale ? AiMoveStates.erase(it) : std::next(it);
        }
    }

    auto& state = AiMoveStates[reinterpret_cast<uintptr_t>(pPawn)];
    state.nLastSeen = nNow;
    return state;
}

static float LerpAngle(float fFrom, float fTo, float fWeight)
{
    return fFrom + std::remainder(fTo - fFrom, fTwoPi) * fWeight;
}

// The beautifier's hand off of velocity and heading to the character controller, __thiscall.
static void __fastcall ApplyMove(void* pThis, void* pEdx, float* pVelocity, float* pYaw)
{
    if (pThis == pTickingPawn)
    {
        std::copy_n(pVelocity, 3, TickVelocity);
        fTickYaw = *pYaw;
        bTickApplied = true;
    }

    ApplyMoveHook.fastcall(pThis, pEdx, pVelocity, pYaw);
}

static void TickAiMove(void* pThis, void* pEdx, AiMoveState& state)
{
    pTickingPawn = pThis;
    bTickApplied = false;

    AiMoveHook.fastcall(pThis, pEdx, fReferenceDelta);

    pTickingPawn = nullptr;

    if (!bTickApplied)
        return;

    std::copy_n(TickVelocity, 3, state.Velocity);
    state.fYawFrom = state.bTicked ? state.fYawTo : fTickYaw;
    state.fYawTo = fTickYaw;
    state.bTicked = true;
}

// CPawnBeautifierThird's movement update, __thiscall with the frame time. At 30fps or below the
// engine's own frame is the tick.
static void __fastcall AiMove(void* pThis, void* pEdx, float fDelta)
{
    if (fDelta <= 0.0f || fDelta >= fReferenceDelta)
    {
        AiMoveHook.fastcall(pThis, pEdx, fDelta);
        return;
    }

    auto& state = AiMoveStateFor(pThis);

    // A new pawn ticks at once, so it is never left a frame without orders.
    state.fCarry += state.bTicked ? fDelta : fReferenceDelta;

    for (int nTick = 0; nTick < nMaxMoveTicks && state.fCarry >= fReferenceDelta; nTick++)
    {
        state.fCarry -= fReferenceDelta;
        TickAiMove(pThis, pEdx, state);
    }

    if (state.fCarry >= fReferenceDelta)
        state.fCarry = 0.0f;

    if (!state.bTicked)
        return;

    auto fYaw = LerpAngle(state.fYawFrom, state.fYawTo, state.fCarry / fReferenceDelta);
    ApplyMoveHook.fastcall(pThis, pEdx, state.Velocity, &fYaw);
}

// The ragdoll's world pose read hands each bone its body's last fixed step. Every other body is drawn
// at the world's current time instead, so the bone gets that transform too.
static void RagdollTransformAt(SafetyHookContext& regs)
{
    auto* pPushed = reinterpret_cast<uintptr_t*>(regs.esp);
    const auto nBody = *pPushed - nBodyTransform;
    const auto nWorld = *reinterpret_cast<uintptr_t*>(nBody + nBodyWorld);

    if (nWorld == 0)
        return;

    const auto nSimulation = *reinterpret_cast<uintptr_t*>(nWorld + nWorldSimulation);
    const auto fTime = *reinterpret_cast<float*>(nSimulation + nSimulationCurrentTime);
    auto* pMotion = reinterpret_cast<void*>(nBody + nBodyMotion);

    ApproxTransformAt(pMotion, nullptr, fTime, RagdollTransform);
    *pPushed = reinterpret_cast<uintptr_t>(RagdollTransform);
}

class FpsFixes
{
public:
    FpsFixes()
    {
        JackalFix::onDuniaInitEvent() += []()
        {
            // Matched from entry through the m_isSupported test and the setState it guards.
            if (auto* p = dunia_find("8B 44 24 08 80 78 31 00 74 14 8B 4C 24 0C 51 8B 4C 24 08 50 6A 00 E8 ? ? ? ? C2 0C 00 80 78 30 00"))
                InAirChangeHook = safetyhook::create_inline(p, InAirChange);

            // Unique from the this-pointer save on; the prologue's absolutes are wildcarded.
            if (auto* p = dunia_find("55 8B EC 83 E4 F0 81 EC 14 01 00 00 A1 ? ? ? ? 53 8B 1D ? ? ? ? 56 57 8B F1 50 89 74 24 4C FF D3 8B C8 8B 79 04"))
                CheckSupportHook = safetyhook::create_inline(p, CheckSupport);

            // CPawnBeautifierThird's movement update, matched from entry through its minimum delta load,
            // and the beautifiers' velocity and heading hand off, from entry through its first call.
            auto* pAiMove = dunia_find("83 EC 74 53 55 C7 44 24 20 00 00 00 00 F3 0F 10 05");
            auto* pApplyMove = dunia_find("83 EC 24 55 56 57 8B F9 8B 77 08 8B 6E 0C 83 46 08 01 8B CD E8");
            if (pAiMove != nullptr && pApplyMove != nullptr)
            {
                ApplyMoveHook = safetyhook::create_inline(pApplyMove, ApplyMove);
                AiMoveHook = safetyhook::create_inline(pAiMove, AiMove);
            }

            // Root motion to desired velocity, at the store of the velocity's last component.
            if (auto* p = dunia_find("F3 0F 59 D8 F3 0F 11 58 08 8B 76 08 83 46 08 01 57", nRootMotionVelocityStored))
                RootMotionVelocityHook = safetyhook::create_mid(p, RootMotionVelocity);

            // The GUI element's play, matched from the id fetch through the call.
            auto guiSoundPattern = dunia_pattern("56 E8 ? ? ? ? 8B F0 83 C4 04 3B 35 ? ? ? ? 74 1C E8 ? ? ? ? D9 EE 8B 10 51 D9 1C 24 6A 00 6A 0C 8B C8 8B 82 9C 00 00 00 56 FF D0 5E 83 C4 20 C2 04 00");
            if (!guiSoundPattern.empty())
            {
                pGuiSoundNotFound = *guiSoundPattern.get_first<const int32_t*>(nGuiSoundNotFound);
                GuiSoundHook = safetyhook::create_mid(guiSoundPattern.get_first(nGuiSoundCompare), GuiSound);
            }

            // The counter's two step sites, parting only on the sign of the ADD, the last byte of each.
            if (auto* p = dunia_find("F3 0F 10 86 B8 02 00 00 8B 86 C0 02 00 00 85 C0 F3 0F 5C 44 24 28 F3 0F 11 86 B8 02 00 00 76 50 83 86 CC 02 00 00 01", nCounterStepTest))
                CounterStepUpHook = safetyhook::create_mid(p, CounterStep);

            if (auto* p = dunia_find("F3 0F 10 86 B8 02 00 00 8B 86 C0 02 00 00 85 C0 F3 0F 5C 44 24 28 F3 0F 11 86 B8 02 00 00 76 50 83 86 CC 02 00 00 FF", nCounterStepTest))
                CounterStepDownHook = safetyhook::create_mid(p, CounterStep);

            ApproxTransformAt = reinterpret_cast<ApproxTransformAt_t>(
                dunia_find("8B 44 24 08 D9 44 24 04 50 51 83 C1 50 D9 1C 24 E8"));

            // The pose read's bone with a body, matched from the body lookup through the transform call.
            auto* pRagdollTransform = dunia_find("8B 56 08 8B 04 82 85 C0 74 2C 05 E0 00 00 00 DD D9 50 DD D8 8D 4F D8 E8",
                nRagdollTransformPushed);
            if (ApproxTransformAt != nullptr && pRagdollTransform != nullptr)
                RagdollTransformHook = safetyhook::create_mid(pRagdollTransform, RagdollTransformAt);
        };
    }
} FpsFixes;
