#pragma once
#include <cstdint>
// Vehicle radio: plays the player's own music from the "Radio" folder next to the mod.
// Each subfolder is a station (files directly in "Radio" form one more station).
// Decoding is Windows Media Foundation (MP3, AAC/ALAC in .m4a, FLAC, WAV); output is a
// shared-mode WASAPI stream on the default device. All audio work runs on its own thread.
namespace radio {
struct Settings {
    bool enabled = true;
    float volume = .6f;         // 0..1
    uint32_t holdMs = 1000;     // right stick held straight up/down this long changes station
};
void Init(const char* modDir, const Settings&);   // starts the audio thread (no-op when disabled)
void Shutdown();
int StationCount();                                // -1 while the library is still being scanned
// Called from the input poll. seatMode: 0 on foot, 1 driver, 2 other seat / mounted gun.
// vehicleSeat: the action map is a driver or passenger seat. paused: menu, loading or cutscene.
// stickAllowed: the right stick belongs to the radio gesture now (driver seat, live input).
// Returns +1 / -1 when the dial moved (for a haptic tick), 0 otherwise.
int Update(int seatMode, bool vehicleSeat, bool paused, bool stickAllowed, float stickX, float stickY, uint64_t nowMs);
bool StickClaimed();                               // a radio hold is in progress (keep the stick off steering)
}
