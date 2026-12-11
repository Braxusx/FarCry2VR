#pragma once
#include <windows.h>
#include <cstddef>
#include <cstdint>

namespace outposts {
using PatchFn = bool(*)(uintptr_t, const uint8_t*, size_t, void*, void**);
bool Install(HMODULE, const char* modDirectory, PatchFn);
bool Ready();
bool Enabled();
void SetEnabled(bool enabled);
void SetTimerHookReady(bool ready);
void SetSceneExcluded(bool excluded);
void ObserveCampaignLoading();
void PublishPlayContext(bool active, uint64_t now, uintptr_t pawn, uint64_t space);
void Tick(uint64_t now, bool nativePaused);
}
