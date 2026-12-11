#pragma once
#include <cstring>

namespace fc2vr::input {
struct Context { bool interaction=false, locomotion=false; };
inline bool MortarMap(const char* name) {return name && !std::strcmp(name,"mortar");}
inline bool IedMap(const char* name) {return name && !std::strcmp(name,"ied");}
// These peaceful maps allow walking and using objects. The separate dialogue
// and map screens own the player's posture and equipment.
inline bool WalkingBriefing(const char* name) {
    return name && (!std::strcmp(name,"briefing") || !std::strcmp(name,"briefing_no_map"));
}
// Free-camera eligibility follows playable world control, not weapon authority.
// Safehouses, mission rooms and shop interiors use the peaceful walking maps.
// Gadget screens, dialogue without movement, scripted camera sequences and
// unknown maps remain outside this policy; they can own the native viewpoint.
inline bool FreecamWorld(const char* name) {
    return name && (!std::strcmp(name,"default") || !std::strcmp(name,"gameplay") || WalkingBriefing(name));
}
// Verified against Config\InputActionMapSingle.xml and Common.xml (GOG 1.03).
// Briefing imports use/look/move, but not weapons. Keep this distinct from
// NormalControls: treating all scripted maps as ordinary gameplay enables fire,
// weapon holsters and other actions during sequences which prohibit them.
inline Context OnFootContext(const char* name) {
    if (!name) return {};
    if (!std::strcmp(name,"default") || !std::strcmp(name,"gameplay") || MortarMap(name) || IedMap(name)
        || WalkingBriefing(name)
        || !std::strcmp(name,"map_briefing")) return {true,true};
    if (!std::strcmp(name,"briefinginteraction")) return {true,false};
    // mapcompass imports default -> gameplay -> move in the native XML. The
    // carried map must not suspend physical locomotion. Keep VR interaction
    // targeting separate so the map's trigger/monocular bindings stay native.
    if (!std::strcmp(name,"mapcompass")) return {false,true};
    return {};
}
// Visual hand placement is also valid in peaceful on-foot areas. This is not
// permission to fire, learn a weapon's sights, or synthesize weapon actions.
inline bool HandPresentation(const char* name) {
    return name && (!std::strcmp(name,"default") || !std::strcmp(name,"gameplay") || MortarMap(name) || IedMap(name)
        || WalkingBriefing(name)
        || !std::strcmp(name,"briefinginteraction"));
}
}
