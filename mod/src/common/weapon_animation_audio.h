#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace fc2vr::weapons {

// CSoundEvent::Play: Steam 10526660 / GOG 105187A0, thiscall, ret 8.
// The original consumes the incoming entity handle even when sndSound is invalid.
inline constexpr unsigned char SoundEventPlayPrologue[] = {0x56,0x8B,0xF1,0x8B,0x46,0x30};
inline constexpr std::uint32_t InvalidAnimationSound = UINT32_MAX;
inline constexpr std::uint32_t IthacaWeaponKey = 0x29630135;
inline constexpr std::size_t SoundEventSize = 0x40;
inline constexpr std::uint32_t ManualPumpCueId(bool rear) {
    // Distinct native reload-start/end CUE wrappers. Play2D requires cue
    // payloads; the underlying class-20000000 audio leaf IDs cannot be played
    // through that interface. These select separate rear/closed recordings.
    return rear ? 0x004B27D2u : 0x004B27D1u;
}

struct AnimationAudioContext {
    // The caller validates gameplay mode, feature setting and the owned weapon/rig.
    bool enabled = false;
    std::uint32_t weaponKey = 0;
    std::uintptr_t playerEntity = 0;
    std::uintptr_t heldWeaponEntity = 0;
    std::uintptr_t weaponIdentity = 0;
    bool jamKnown = false;
    bool jammed = false;
    bool manualPump = false;
};

enum class AnimationSoundAction { Mute, Original, BriefClear };

// State contains no native pointers to dereference and retains no sound event or
// handle. The caller serializes Observe/Decide; native dispatch happens afterward.
struct JamCueState {
    std::uintptr_t weaponIdentity = 0;
    bool jammed = false;
    bool observedJam = false;
    bool entryPlayed = false;
    bool clearPlayed = false;
    bool pendingClear = false;

    void Reset() { *this = {}; }

    void Observe(std::uintptr_t weapon, bool known, bool isJammed) {
        if (!weapon || !known) { Reset(); return; }
        if (weapon != weaponIdentity) { Reset(); weaponIdentity = weapon; }
        if (isJammed && !jammed) {
            observedJam = true;
            entryPlayed = false;
            clearPlayed = false;
            pendingClear = false;
        }
        jammed = isJammed;
    }

    AnimationSoundAction Decide(std::uintptr_t weapon, std::uint32_t sound) {
        if (!weapon || weapon != weaponIdentity || !observedJam)
            return AnimationSoundAction::Mute;
        if (sound == 0x0045C2CF && jammed && !entryPlayed) {
            entryPlayed = true;
            return AnimationSoundAction::Original;
        }
        if (sound == 0x004E8237 && !clearPlayed) {
            if (jammed) {
                // Retain only the native success request, never its consumed
                // handle or event. The game-thread observer confirms clearance.
                pendingClear = true;
            } else {
                clearPlayed = true;
                pendingClear = false;
                return AnimationSoundAction::BriefClear;
            }
        }
        return AnimationSoundAction::Mute;
    }

    bool TakePendingClear(std::uintptr_t weapon) {
        if (!weapon || weapon != weaponIdentity || !observedJam || jammed
            || !pendingClear || clearPlayed) return false;
        pendingClear = false;
        clearPlayed = true;
        return true;
    }
};

inline bool IsIthacaJamSound(std::uint32_t id) {
    switch (id) {
    case 0x004B6811: // jammedidle
    case 0x0045C2CF: // gungetjammed
    case 0x004B28E5: // gungetjammed
    case 0x0045C1AB: // unjammingtryloop
    case 0x004E8237: // unjammedsuccesfully
        return true;
    default:
        return false;
    }
}

inline bool MatchesIthacaJamSound(std::uint32_t id, std::uint32_t type,
                                  unsigned char assignedToEntity) {
    // Exact sndSound/sndtpType/bAssignOnEntity triples from both editions' clips.
    switch (id) {
    case 0x004B6811: return type == 8 && assignedToEntity == 0;
    case 0x0045C2CF:
    case 0x004B28E5: return type == 9 && assignedToEntity == 1;
    case 0x0045C1AB: return type == 8 && assignedToEntity == 1;
    case 0x004E8237: return type == 15 && assignedToEntity == 0;
    default: return false;
    }
}

inline bool MatchesAutomaticPumpSound(std::uint32_t id,std::uint32_t type,
                                      unsigned char assignedToEntity) {
    return id == 0x0045C2CE && type == 8 && assignedToEntity == 0;
}

// Reader(address, destination, size) must fail safely for inaccessible memory.
// Original(event, ownerHandle, emitter) is the native callback/trampoline.
// Always invoke it exactly once, preserving native handle ownership and return.
// Decide(id, context) runs only for a fully validated selected event/owner/copy.
// It may briefly lock JamCueState. Its lock must be released before it returns.
template<class Reader, class Decide, class Original>
std::uint32_t DispatchAnimationSound(void* event, void* ownerHandle, void* emitter,
                                    const AnimationAudioContext& context,
                                    Reader read, Decide decide, Original original) {
    const auto eventAddress = reinterpret_cast<std::uintptr_t>(event);
    const auto ownerAddress = reinterpret_cast<std::uintptr_t>(ownerHandle);
    if (context.enabled && context.weaponKey == IthacaWeaponKey
        && context.playerEntity && context.heldWeaponEntity
        && eventAddress && eventAddress <= UINTPTR_MAX - SoundEventSize
        && ownerAddress && ownerAddress <= UINTPTR_MAX - 0x10) {
        std::uint32_t id = 0;
        // Unrelated sounds cost one small read; do not inspect their owner or copy.
        if (read(eventAddress + 0x30, &id, sizeof id)
            && (IsIthacaJamSound(id) || (context.manualPump && id == 0x0045C2CE))) {
            std::array<unsigned char, 5> properties{};
            std::uint32_t type = 0;
            if (read(eventAddress + 0x34, properties.data(), properties.size())) {
                std::memcpy(&type, properties.data(), sizeof type);
                if (MatchesIthacaJamSound(id, type, properties[4])
                    || (context.manualPump && MatchesAutomaticPumpSound(id,type,properties[4]))) {
                    std::uint32_t ownerEntity = 0;
                    if (read(ownerAddress + 0x0C, &ownerEntity, sizeof ownerEntity)
                        && (ownerEntity == context.playerEntity
                            || ownerEntity == context.heldWeaponEntity)) {
                        alignas(16) std::array<unsigned char, SoundEventSize> copy{};
                        if (read(eventAddress, copy.data(), copy.size())) {
                            std::uint32_t copiedId = 0, copiedType = 0;
                            std::memcpy(&copiedId, copy.data() + 0x30, sizeof copiedId);
                            std::memcpy(&copiedType, copy.data() + 0x34, sizeof copiedType);
                            const bool automaticPump=context.manualPump
                                && MatchesAutomaticPumpSound(copiedId,copiedType,copy[0x38]);
                            if (MatchesIthacaJamSound(copiedId, copiedType, copy[0x38]) || automaticPump) {
                                // Manual rear/front edges play distinct native
                                // leaves. Suppress this full automatic bundle
                                // without touching jam-episode decisions.
                                const auto action = automaticPump ? AnimationSoundAction::Mute : decide(copiedId, context);
                                if (action == AnimationSoundAction::Original)
                                    return original(event, ownerHandle, emitter);
                                if (action == AnimationSoundAction::BriefClear) {
                                    // Verified native pump cue: 0.934s container,
                                    // about 0.30s of substantial mechanical sound.
                                    constexpr std::uint32_t pump = 0x0045C2CE, type = 8;
                                    std::memcpy(copy.data() + 0x30, &pump, sizeof pump);
                                    std::memcpy(copy.data() + 0x34, &type, sizeof type);
                                    copy[0x38] = 0;
                                } else {
                                    std::memcpy(copy.data() + 0x30, &InvalidAnimationSound,
                                                sizeof InvalidAnimationSound);
                                }
                                return original(copy.data(), ownerHandle, emitter);
                            }
                        }
                    }
                }
            }
        }
    }
    return original(event, ownerHandle, emitter);
}

// Stateless suppression remains available for callers without verified state.
template<class Reader, class Original>
std::uint32_t DispatchAnimationSound(void* event, void* ownerHandle, void* emitter,
                                    const AnimationAudioContext& context,
                                    Reader read, Original original) {
    return DispatchAnimationSound(event, ownerHandle, emitter, context, read,
        [](std::uint32_t, const AnimationAudioContext&) { return AnimationSoundAction::Mute; }, original);
}

} // namespace fc2vr::weapons
