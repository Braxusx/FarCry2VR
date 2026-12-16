module;

#include <common.hxx>

export module grassdepthpass;

import common;
import dunia;

/*
  The D3D10 depth pass builder leaves out everything drawn with the grass technique, but the grass
  renderer still files alpha tested grass (the seed heads) in the bucket that colours with an EQUAL
  test against that depth, so it never draws. The engine's partial depth pass already has a skip
  flag for meshes left out of the depth pass, so D3D10 alpha tested grass gets it. D3D9 keeps grass
  in its depth pass and is left alone.
*/

static constexpr uint32_t nBucketAlphaTest = 0x1;
static constexpr uint32_t nBucketSkipDepthPass = 0x8;

static constexpr uint32_t nPlatformD3D10 = 1;

// Read through the engine's own platform getter, which is a single MOV EAX,[global].
static const uint32_t* pPlatform = nullptr;

static SafetyHookMid SkipDepthHook{};

// ECX and [ESP+2Ch] both hold the bucket here; the code after may OR in the skip flag itself.
static void SkipDepthPassForAlphaGrass(SafetyHookContext& regs)
{
    if (pPlatform == nullptr || *pPlatform != nPlatformD3D10 || (regs.ecx & nBucketAlphaTest) == 0)
        return;

    regs.ecx |= nBucketSkipDepthPass;
    *reinterpret_cast<uint32_t*>(regs.esp + 0x2C) = regs.ecx;
}

class GrassDepthPass
{
public:
    GrassDepthPass()
    {
        JackalFix::onDuniaInitEvent() += []()
        {
            // The CALL to the platform getter in the grass branch of the material setup.
            if (auto* pCall = dunia_find("89 47 4C E8 ? ? ? ? 83 F8 01 75 44", 3))
                pPlatform = *reinterpret_cast<const uint32_t* const*>(dunia_call_target(pCall) + 1);

            // Main view branch of the grass job submit, opaque buckets only, at the partial depth pass LOD compare.
            if (auto* p = dunia_find("8B 54 24 1C 8B 7C 24 3C 39 57 14 7E 2D 80 78 48 00 74 27 83 C9 08"))
                SkipDepthHook = safetyhook::create_mid(p, SkipDepthPassForAlphaGrass);
        };
    }
} GrassDepthPass;
