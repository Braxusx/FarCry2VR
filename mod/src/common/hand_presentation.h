#pragma once
namespace fc2vr::presentation {
enum class LeftHold { Native, Saved, Free, Map };
// The transient equipped-weapon pointer and sight-calibration state are not
// inputs: neither changes an independently tracked free hand's wrist basis.
inline LeftHold SelectLeftHold(bool steady,bool map,bool gripping,bool saved,bool free,bool mapHold=false,
    bool reloadSupport=false) {
    if(reloadSupport && !map && !gripping && free) return LeftHold::Free;
    if(!steady) return LeftHold::Native;
    // The map has its own readable hold. Empty hands are not a substitute for
    // it. Without a settled map calibration retain the original native pose.
    if(map) return mapHold?LeftHold::Map:LeftHold::Native;
    if(!gripping && free) return LeftHold::Free;
    return saved ? LeftHold::Saved : LeftHold::Native;
}
}
