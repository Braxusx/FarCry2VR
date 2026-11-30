// Included by main.cpp and the Win32 adapter harness. Only the established
// right-eye sun-sharing decision may skip native setup/traversal.
typedef void (__fastcall *CullSetup_t)(void* self, void* edx, uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e, uint32_t f, uint32_t g);
typedef void (__fastcall *CullRun_t)(void* self, void* edx, uint32_t a, uint32_t b);
static CullSetup_t o_ShCullSetup = nullptr;
static CullRun_t o_ShCullRun = nullptr;
static bool g_shNativeLightVerified = false, g_pwCullTimed = false;
static double g_pwCull0 = 0;
static void __fastcall ShCullSetup(void* self, void* edx, uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e, uint32_t f, uint32_t g) {
    g_pwCullTimed = g_cfg.profile && g_renderEye >= 0;
    if (g_pwCullTimed) g_pwCull0 = NowMs();
    g_shSkipCull = false;
    if (ShRightShares()) {
        uint8_t* args = (uint8_t*)__builtin_frame_address(0) + 8;
        uint8_t* light = *(uint8_t**)(args + 0x1C + 0x2C);
        // In the exact verified Steam/GOG caller, this is its live light at
        // [esp+2Ch], already dereferenced at +4 before the seven argument pushes.
        // It remains native-owned across this synchronous call. Keep reading
        // the current type; never cache dynamic light identity or visibility.
        // Unverified images retain the original VirtualQuery protection.
        if (light && (g_shNativeLightVerified || Readable(light + 4, 4)) && *(int*)(light + 4) == 0) {
            g_shSkipCull = true; InterlockedIncrement(&g_shCullSkipped); return;
        }
    }
    o_ShCullSetup(self, edx, a, b, c, d, e, f, g);
}
static void __fastcall ShCullRun(void* self, void* edx, uint32_t a, uint32_t b) {
    if (!g_shSkipCull) o_ShCullRun(self, edx, a, b);
    g_shSkipCull = false;
    if (g_pwCullTimed && g_renderEye >= 0) g_pwShT[PwEye()][0] += NowMs() - g_pwCull0;
    g_pwCullTimed = false;
}
