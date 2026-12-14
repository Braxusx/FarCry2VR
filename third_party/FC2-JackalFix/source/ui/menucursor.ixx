module;

#include <common.hxx>

export module menucursor;

import common;
import dunia;

static float fResidualX = 0.0f;
static float fResidualY = 0.0f;

// Cursor movement inherits the gamepad stick path's per-frame truncation, so carry the remainder.
static float CarryRemainder(float delta, float& residual)
{
    auto total = delta + residual;
    residual = total - std::trunc(total);
    return total;
}

// The pointer finds its widget by walking areas, entering a container only when the container's own
// rect holds the point. The pause menu's list runs a row past its container's rect, the PC only Quit,
// so that row never sees the pointer. A container is also entered when one of its children holds it.

// magma area walk: thiscall(container, point, user), returns the area hit.
using FindArea_t    = void* (__fastcall*)(void* pContainer, void* pEdx, const int16_t* pPoint, uint32_t nUser);
using IsA_t         = void* (__fastcall*)(void* pObject, void* pEdx, const void* pType);
using StateOrigin_t = void  (__fastcall*)(void* pState, void* pEdx, int16_t* pOrigin);

static constexpr ptrdiff_t nAreaWidget       = 0x14;
static constexpr ptrdiff_t nWidgetState      = 0x08;
static constexpr ptrdiff_t nContainerAreas   = 0x3C;
static constexpr size_t    nIsASlot          = 2;
static constexpr size_t    nStateOriginSlot  = 18; // +48h

static constexpr ptrdiff_t nContainsResult   = 0x5E; // test al, al after the rect test
static constexpr ptrdiff_t nContainerTypeRef = 0x89; // mov eax, [container type]

static FindArea_t FindArea = nullptr;
static const void* const* ppContainerType = nullptr;

template<typename T>
static T VirtualSlot(void* pObject, size_t nSlot)
{
    return reinterpret_cast<T>((*reinterpret_cast<uintptr_t**>(pObject))[nSlot]);
}

static bool ChildHoldsPoint(uint8_t* pArea, const int16_t* pPoint, uint32_t nUser)
{
    auto pWidget = *reinterpret_cast<uint8_t**>(pArea + nAreaWidget);
    if (pWidget == nullptr)
        return false;

    auto pContainer = static_cast<uint8_t*>(VirtualSlot<IsA_t>(pWidget, nIsASlot)(pWidget, nullptr, *ppContainerType));
    auto pState = *reinterpret_cast<void**>(pWidget + nWidgetState);
    if (pContainer == nullptr || pState == nullptr)
        return false;

    auto pAreas = *reinterpret_cast<void**>(pContainer + nContainerAreas);
    if (pAreas == nullptr)
        return false;

    // Children are placed from the container's origin, as the walk itself does it.
    int16_t Origin[2]{};
    VirtualSlot<StateOrigin_t>(pState, nStateOriginSlot)(pState, nullptr, Origin);

    const int16_t Local[2]{ static_cast<int16_t>(pPoint[0] - Origin[0]), static_cast<int16_t>(pPoint[1] - Origin[1]) };
    return FindArea(pAreas, nullptr, Local, nUser) != nullptr;
}

class MenuCursor
{
public:
    MenuCursor()
    {
        JackalFix::onDuniaInitEvent() += []()
        {
            auto* pCursorDeltaX = dunia_find("F3 0F 10 86 88 00 00 00 0F 28 E0 F3 0F 59 E2 F3 0F 59 E3 F3 0F 2C CC", 19);
            if (!pCursorDeltaX)
                return;

            static auto CursorDeltaXHook = safetyhook::create_mid(pCursorDeltaX, [](SafetyHookContext& regs)
            {
                regs.xmm4.f32[0] = CarryRemainder(regs.xmm4.f32[0], fResidualX);
            });

            auto* pCursorDeltaY = dunia_find("F3 0F 59 C1 F3 0F 59 C3 C1 E8 10 F3 0F 2C D0 66 2B C2", 11);
            if (!pCursorDeltaY)
                return;

            static auto CursorDeltaYHook = safetyhook::create_mid(pCursorDeltaY, [](SafetyHookContext& regs)
            {
                regs.xmm0.f32[0] = CarryRemainder(regs.xmm0.f32[0], fResidualY);
            });
        };

        JackalFix::onDuniaInitEvent() += []()
        {
            auto* pFindArea = static_cast<uint8_t*>(dunia_find("55 8B EC 83 E4 F8 83 EC 14 53 56 57 51 8D 4C 24 1C E8 ? ? ? ? 8D 4C 24 18 C7 44 24 14 00 00 00 00"));
            if (!pFindArea || pFindArea[nContainsResult] != 0x84 || pFindArea[nContainerTypeRef - 1] != 0xA1)
                return;

            FindArea = reinterpret_cast<FindArea_t>(pFindArea);
            ppContainerType = *reinterpret_cast<const void* const**>(pFindArea + nContainerTypeRef);

            // AL is the container's own rect test; ESI the area, EBX the point, the user at [EBP+0Ch].
            static auto ContainerHitHook = safetyhook::create_mid(pFindArea + nContainsResult, [](SafetyHookContext& regs)
            {
                if ((regs.eax & 0xFF) != 0)
                    return;

                const auto nUser = *reinterpret_cast<uint32_t*>(regs.ebp + 0xC);
                if (ChildHoldsPoint(reinterpret_cast<uint8_t*>(regs.esi), reinterpret_cast<const int16_t*>(regs.ebx), nUser))
                    regs.eax = (regs.eax & ~0xFFu) | 1;
            });
        };
    }
} MenuCursor;
