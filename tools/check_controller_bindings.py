"""Check a controller_bindings.cpp dump using a local Khronos OpenXR registry."""
import argparse
from collections import Counter
from pathlib import Path
from xml.etree import ElementTree


# Action indices follow fc2vr::controllers::Action. Keep independent of the
# model-specific bindings under test. The dump includes optional palm poses.
ACTION_TYPES = "ppffvbbbbhbvbbbpbb"
XR_TYPE = {
    "p": "XR_ACTION_TYPE_POSE_INPUT",
    "f": "XR_ACTION_TYPE_FLOAT_INPUT",
    "b": "XR_ACTION_TYPE_BOOLEAN_INPUT",
    "v": "XR_ACTION_TYPE_VECTOR2F_INPUT",
    "h": "XR_ACTION_TYPE_VIBRATION_OUTPUT",
}

# Valve's extension is documented separately from xr.xml.
# https://partner.steamgames.com/doc/steamhardware/steamframe/input?l=english
FRAME_COMMON = {
    "/input/grip/pose": "p", "/input/aim/pose": "p",
    "/input/trigger/value": "f", "/input/squeeze/value": "f",
    "/input/thumbstick": "v", "/input/thumbstick/click": "b",
    "/input/bumper/click": "b", "/output/haptic": "h",
}
FRAME_BUTTONS = {
    "left": ("view", "dpad_left", "dpad_right", "dpad_down", "dpad_up"),
    "right": ("menu", "a", "b", "x", "y"),
}


def supported(root, profile, extension, hand, path, kind):
    if profile == "/interaction_profiles/valve/frame_controller_valve":
        buttons = {f"/input/{key}/click": "b" for key in FRAME_BUTTONS[hand]}
        return (extension == "XR_VALVE_frame_controller_interaction"
                and (FRAME_COMMON | buttons).get(path) == kind)
    base = root.find(f"./interaction_profiles/interaction_profile[@name='{profile}']")
    if base is None:
        return False
    if extension != "core":
        declaration = (f"./extensions/extension[@name='{extension}']/require/"
                       f"interaction_profile[@name='{profile}']")
        if root.find(declaration) is None:
            return False
    if path == "/input/palm_ext/pose":
        nodes = root.findall("./extensions/extension/require/"
                             f"extend[@interaction_profile_path='{profile}']/component[@subpath='{path}']")
    else:
        nodes = base.findall(f"component[@subpath='{path}']")
    user = f"/user/hand/{hand}"
    return any(node.get("user_path", user) == user and node.get("system") != "true"
               and node.get("type") == XR_TYPE[kind] for node in nodes)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("registry", type=Path, help="OpenXR-Docs specification/registry/xr.xml")
    parser.add_argument("dump", type=Path, help="UTF-8 output of controller_bindings.exe dump")
    args = parser.parse_args()
    registry = ElementTree.parse(args.registry)
    seen = set()
    counts = Counter()
    for number, line in enumerate(args.dump.read_text(encoding="utf-8-sig").splitlines(), 1):
        profile, extension, hand, part, action = line.split()
        key = profile, hand, part
        if (key in seen or hand not in FRAME_BUTTONS or not 0 <= int(action) < len(ACTION_TYPES)
                or not supported(registry, profile, extension, hand, "/" + part, ACTION_TYPES[int(action)])):
            raise SystemExit(f"Invalid or repeated binding on line {number}: {line}")
        seen.add(key)
        counts[profile] += 1
    if not counts or any((profile, hand, "input/aim/pose") not in seen
                         for profile in counts for hand in FRAME_BUTTONS):
        raise SystemExit("Missing controller or aim bindings")
    print(f"Validated {len(seen)} paths across {len(counts)} profiles against Khronos and Valve")


if __name__ == "__main__":
    main()
