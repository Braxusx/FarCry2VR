// Runtime-selected calibration. Never writes back into the user's base settings.
#pragma once
#include <string_view>

namespace fc2vr::controllers {
inline constexpr char LegacyTouch[] = "/interaction_profiles/oculus/touch_controller";
struct TouchProfile { const char* path; int outline; };
inline constexpr TouchProfile LinkTouchProfiles[] = {
    {"/interaction_profiles/meta/touch_controller_quest_1_rift_s", 2},
    {"/interaction_profiles/meta/touch_controller_quest_2", 1},
    {"/interaction_profiles/meta/touch_plus_controller", 0},
    {"/interaction_profiles/meta/touch_pro_controller", 3}
};
inline int LinkTouchOutline(std::string_view path) {
    for (const auto& profile : LinkTouchProfiles) if (path == profile.path) return profile.outline;
    return -1;
}
inline bool EqualName(std::string_view a, std::string_view b) {
    if (a.size()!=b.size()) return false;
    for (size_t i=0;i<a.size();++i) {
        const auto lower=[](char c) { return c>='A' && c<='Z' ? char(c-'A'+'a') : c; };
        if (lower(a[i])!=lower(b[i])) return false;
    }
    return true;
}
inline bool QuestSystem(std::string_view name) {
    // systemName is runtime-provided text, not a standardized hardware ID.
    // Recognize explicit Quest model names; generic Oculus/Meta/SteamVR names
    // and future/unknown models keep the base calibration.
    constexpr std::string_view names[]={
        "Oculus Quest", "Oculus Quest 2", "Oculus Quest2", "Oculus Quest Pro",
        "Meta Quest", "Meta Quest 2", "Meta Quest Pro", "Meta Quest 3", "Meta Quest 3S",
        "Quest", "Quest 2", "Quest Pro", "Quest 3", "Quest 3S"
    };
    for (auto candidate:names) if (EqualName(name,candidate)) return true;
    return false;
}
class Detection {
    bool quest_=false, meta_=false, touch_[2]{};
public:
    void ClearProfiles() { touch_[0]=touch_[1]=false; }
    void System(std::string_view name, bool querySucceeded) {
        quest_=querySucceeded && QuestSystem(name);
        meta_=quest_ || (querySucceeded && (EqualName(name,"SteamVR/OpenXR : oculus")
            || EqualName(name,"Oculus") || EqualName(name,"Oculus Rift") || EqualName(name,"Oculus Rift S")));
        ClearProfiles();
    }
    bool QuestHeadset() const { return quest_; }
    bool SystemRecenter() const { return meta_; }
    void Profile(int side, std::string_view path, bool querySucceeded) {
        if (side<0 || side>1) return;
        // This is the Touch profile the mod supplies bindings for. OpenXR may
        // emulate it, so it is insufficient without the headset check above.
        touch_[side]=querySucceeded && (path==LegacyTouch || LinkTouchOutline(path)>=0);
    }
    bool QuestTouch(int side,bool forceTouch=false) const { return side>=0 && side<2 && (quest_ || forceTouch) && touch_[side]; }
};
struct Alignment {
    bool freePalm=false, weaponPalm=false;
    float macheteRoll=0;
};
struct QuestPreset {
    bool automatic=true, freePalm=true, weaponPalm=true;
    float macheteRollOffset=30;
};
inline Alignment Resolve(const Alignment& base, const QuestPreset& quest, bool questTouch,
                         bool otherControllerPalms=false) {
    if (!questTouch) return otherControllerPalms ? Alignment{true,true,base.macheteRoll} : base;
    if (!quest.automatic) return base;
    return {quest.freePalm,quest.weaponPalm,base.macheteRoll+quest.macheteRollOffset};
}
} // namespace fc2vr::controllers
