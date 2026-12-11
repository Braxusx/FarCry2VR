#pragma once
#include <cstddef>
#include <cstdint>

namespace notebook_package {
constexpr std::uint32_t kEngineSingleton = 0x00f32878;
using PatchFn = bool (*)(uintptr_t, const uint8_t*, size_t, void*, void**);

// Supports the explicitly guarded GOG and Steam Dunia builds. Load is
// synchronous and must run on the native UI thread, from the Options page.
bool Install(uintptr_t base, PatchFn patch);
bool Load();
bool DisplayIsWide(bool& wide);
const char* PageName();
}
