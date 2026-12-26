#pragma once
#include <cstdint>
#include <string>
// Vehicle radio: plays the player's own music from the "Radio" folder next to the mod
// (subfolders included), one track after another in file-name order.
// Decoding is Windows Media Foundation (MP3, AAC/ALAC in .m4a, FLAC, WAV); output is a
// shared-mode WASAPI stream on the default device. All audio work runs on its own thread.
namespace radio {
struct Settings {
    bool enabled = true;
    float volume = .6f;         // 0..1
    uint32_t announceEvery = 2; // zero disables both built-in and player announcements
    uint32_t holdMs = 1000;     // right stick held straight up/down this long: next / previous track
};
void Init(const char* modDir, const Settings&);   // starts the audio thread (no-op when disabled)
void Shutdown();
enum class Action { Previous, Power, Next };
int Activate(Action action);
bool ControlsEnabled();
void SetControlsEnabled(bool enabled);
bool Powered();
void SetAfterExit(bool);
bool TrackVehicle();
void PublishVehicle(float metres,const float* position);
void UpdateListener(const float* head,const float* right,const float* forward);
void ClearVehicle(bool destroyed=false);
// The worker requests priority only after it has audio buffered. The game
// thread acknowledges that the native music gain has been lowered.
bool MusicPriorityRequested();
void SetMusicPriorityStatus(bool available, bool suppressed);
std::wstring CurrentTrackTitle();
float Volume();
void SetVolume(float value);
int TrackCount();  // Negative while unavailable or scanning. Zero means the scan found no music.
// Called from the input poll. seatMode: 0 on foot, 1 driver, 2 other seat / mounted gun.
// vehicleSeat: the action map is a driver or passenger seat. paused: menu, loading or cutscene.
// stickAllowed: the right stick belongs to the radio gesture now (driver seat, live input).
// Returns 1 next track, -1 previous track, 2 radio on, 3 radio off (for haptics), 0 otherwise.
int Update(int seatMode, bool vehicleSeat, bool paused, bool stickAllowed, float stickX, float stickY, uint64_t nowMs, bool transition=false);
bool StickClaimed();                               // a radio hold is in progress (keep the stick off steering)
}
