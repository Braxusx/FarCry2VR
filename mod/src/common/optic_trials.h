#pragma once
#include <atomic>
#include <cstdint>

namespace optic_trials {
inline std::atomic<bool> physicalScopes{false}, sniperGunstock{false};
inline void SetPhysicalScopes(bool value) { physicalScopes.store(value,std::memory_order_relaxed); }
inline std::atomic<std::uint32_t> correctionGeneration{0};
inline void SetGunstock(bool value) {
    if(sniperGunstock.exchange(value,std::memory_order_relaxed)!=value)++correctionGeneration;
}
inline std::uint32_t CorrectionGeneration(){return correctionGeneration.load(std::memory_order_relaxed);}
inline std::atomic<bool> observeLens{false};
inline bool ObserveLens() { return observeLens.load(std::memory_order_relaxed); }
inline bool PhysicalScopes() { return physicalScopes.load(std::memory_order_relaxed); }
inline bool Gunstock() { return sniperGunstock.load(std::memory_order_relaxed); }
inline bool Stabilization() { return Gunstock(); }
}
