// Included by main.cpp and the native-thunk harness. Ordinary world draws do
// not need capture argument decoding or the UI policy's large stack frame.
// Keep the complete slow path for every possibly active UI/capture/cleanup case.
static __declspec(noinline) int SlowDrawThunk(uintptr_t* sp, int slot) {
    NoteDraw(sp, g_vtDev);
    cbcap::OnDraw(0x200 | slot, (uint32_t)sp[2], (uint32_t)sp[3], slot == 9 ? 0 : (uint32_t)sp[4], slot >= 14 ? (uint32_t)sp[5] : 0, slot == 14 ? (uint32_t)sp[6] : 0, g_capRTV0, g_inEye ? g_capEye : 3);
    const int skip = g_drawPolicy(sp, slot);
    g_drawSkipFlag = skip;
    return skip;
}
extern "C" int __cdecl OnDrawThunk(uintptr_t* sp, int slot) {
    if (!g_traceDraws && !cbcap::CaptureActive() && !g_uiShift && !DrawCleanupPending()) {
        // The generated native thunk consumes this flag, not our return value.
        // A previous suppressed UI draw must never suppress a later world draw.
        g_drawSkipFlag = 0;
        return 0;
    }
    return SlowDrawThunk(sp, slot);
}
