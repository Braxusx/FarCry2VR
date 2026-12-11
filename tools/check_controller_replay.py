"""Verify controller scenarios from the exact packaged DLL and an OpenXR sim run.

python tools/check_controller_replay.py --launcher candidate.exe --dll staged/dinput8.dll \
    --state run/sim/state.json --log run/fc2vr.log --profile index crouch focus
Enable DiagLog=1 and ControllerDiagnostics=1 in the isolated profile before recording.
"""
import argparse
import configparser
import hashlib
import json
import math
from pathlib import Path
import re
import statistics
from verify_launcher import resources


def settings(raw):
    ini = configparser.ConfigParser(interpolation=None, strict=False)
    ini.read_string(raw.decode("utf-8-sig"))
    return ini["VR"]


def check(condition, detail):
    if not condition:
        raise ValueError(detail)


def trace_rows(log):
    rows = []
    for line in log.splitlines():
        if "controller trace: " not in line:
            continue
        clock = re.match(r"\[(\d\d):(\d\d):([\d.]+)\]", line)
        check(clock, "Missing trace timestamp")
        hour, minute, second = map(float, clock.groups())
        row = dict(item.split("=", 1) for item in line.split("controller trace: ", 1)[1].split())
        row["t"] = hour * 3600 + minute * 60 + second
        if rows and row["t"] < rows[0]["t"]:
            row["t"] += 86400
        row["feet"] = tuple(map(float, row["feet"].split(",")))
        for field in ("headDrop", "nativeZ", "viewZ", "eyeCorrection", "mounted", "stick", "pitch", "climbing"):
            if field in row:
                row[field] = float(row[field])
                check(math.isfinite(row[field]), f"Invalid {field}")
        rows.append(row)
    return rows


def sustained(samples, duration, label):
    groups = []
    for row in samples:
        if not groups or row["t"] - groups[-1][-1]["t"] > 1:
            groups.append([])
        groups[-1].append(row)
    for group in groups:
        if group[-1]["t"] - group[0]["t"] >= duration:
            return group
    raise ValueError(label)


def crouch(rows, log):
    held = sustained([r for r in rows if r["headDrop"] > .30 and r["stance"] == "1/1"], 10,
                     "Missing a sustained physical and native crouch of at least ten seconds")
    standing = [r for r in rows if r["t"] < held[0]["t"] and r["stance"] == "0/0" and abs(r["headDrop"]) < .1]
    check(standing, "Missing neutral standing reference")
    baseline = statistics.median(r["viewZ"]-r["feet"][2] for r in standing[-5:])
    error = max(abs(r["viewZ"] - r["feet"][2] - baseline) for r in held[2:])
    check(error < .14, f"Native crouch lowered the VR view twice ({error:.3f} m)")
    check(any(r["t"] > held[-1]["t"] and abs(r["headDrop"]) < .12 and r["stance"] == "0/0" for r in rows),
          "Standing did not restore native stance")
    check(re.search(r"room-scale crouch: .*stance=0 requested=1", log) and
          re.search(r"room-scale crouch: .*stance=1 requested=0", log), "Missing owned native stance transitions")
    return {"seconds_held":round(held[-1]["t"]-held[0]["t"], 2), "physical_drop_m":max(r["headDrop"] for r in held),
            "maximum_extra_eye_drop_m":round(error, 4)}


def stationary_mount_xy(samples):
    # The boat in this save is parked. The operator's feet swing around the
    # pivot, so measuring from the feet would subtract the bug we want to see.
    positions = []
    for row in samples:
        fields = row.get("viewXY", "").split(",")
        check(len(fields) == 2, "Missing horizontal camera position")
        xy = tuple(map(float, fields))
        check(all(map(math.isfinite, xy)), "Non-finite horizontal camera position")
        positions.append(xy)
    check(len(positions) >= 2, "Missing stationary mounted camera samples")
    x, y = zip(*positions)
    span = math.hypot(max(x) - min(x), max(y) - min(y))
    check(span <= .025, f"Horizontal camera travel on the stationary mount exceeded 2.5 cm ({span:.3f} m bounding-box diagonal)")
    return span


def mounted(rows, log, expect_support=True, rail=False):
    samples = sustained([r for r in rows if r["mounted"]], 2, "Mounted action map never settled")
    samples = samples[2:]
    check(max(r["pitch"] for r in samples)-min(r["pitch"] for r in samples) > .12,
          "The native barrel never moved far enough to test stabilization")
    def angular_span(values):
        steps = [0.0]
        for previous, current in zip(values, values[1:]):
            steps.append(steps[-1] + math.remainder(current - previous, 2*math.pi))
        return max(steps)-min(steps)

    frames = [r for r in samples if "nativeYaw" in r]
    check(len(frames) >= 6, "Missing native and presented headings")
    native_span = angular_span([float(r["nativeYaw"]) for r in frames])
    directions = [tuple(map(float, r["forward"].split(","))) for r in frames]
    headset_span = angular_span([math.atan2(y, x) for x, y in directions])
    check(native_span > .08 and headset_span < .06, "Mounted replay did not show independent barrel traverse and headset heading")
    horizontal_span = stationary_mount_xy(samples)
    height = [r["viewZ"]-r["feet"][2] for r in samples]
    check(max(height)-min(height) < .075, "Mounted camera moved vertically against the player")
    check("turret: motion aim grips=" in log, "Missing native grip-controlled turret")
    check(any(r["t"] > samples[-1]["t"] and not r["mounted"] for r in rows), "Missing dismount")
    supports = re.findall(r"mounted height: active=1 [^\n]*?support=([0-9a-fA-F]+)", log)
    check(supports, "Missing mounted support diagnostics")
    if expect_support is not None:
        check(any(int(value, 16) for value in supports) == expect_support,
              "Mounted support diagnostics do not match the fixture")
    if rail:
        standing = [float(v) for v in re.findall(r"mounted height: active=1 [^\n]*?rail=1 [^\n]*?standing=([0-9.]+)", log)]
        check(standing, "The native gunner never acquired a rail seat")
        reference = sorted(standing)[len(standing)//2]
        check(all(abs(z-reference)<.10 for z in height), "The gunner never settled at standing eye height")
    else:
        check(not re.search(r"mounted height: active=1 [^\n]*?rail=1", log), "A pivot mount was classified as a rail")
    return {"native_yaw_degrees":round(math.degrees(native_span),2),
            "stationary_camera_xy_bound_m":round(horizontal_span,4),
            "headset_basis_yaw_degrees":round(math.degrees(headset_span),2),
            "native_height_span_m":round(max(r["nativeZ"] for r in frames)-min(r["nativeZ"] for r in frames),4),
            "headset_height_span_above_feet_m":round(max(height)-min(height),4)}



def climb(rows, log):
    check("climb: holding on (mode 2" in log, "No physical wall hold disabled the native character")
    for i, row in enumerate(rows):
        if i == 0 or row.get("climbing") or not rows[i - 1].get("climbing"):
            continue
        after = [r for r in rows[i:] if r["t"]-row["t"] <= 2]
        if len(after) >= 3 and all(r["stick"] < .1 for r in after):
            descent = max(r["feet"][2] for r in rows[max(0,i-3):i])-min(r["feet"][2] for r in after)
            if descent > .12:
                return {"descent_m":round(descent, 3), "maximum_stick":max(r["stick"] for r in after)}
    raise ValueError("Missing an airborne release and descent with the movement stick neutral")


def room_visibility(folder):
    # This fixed-camera fixture uses Warren Clyde and a blue-gray calibration
    # room. The broad brown regions on each side are the two native forearms.
    # The thin controller outlines alone also render when the avatar is culled.
    import tkinter as tk
    root = tk.Tk()
    root.withdraw()
    coverage = {}
    try:
        for shot in ("entry", "outside-down"):
            capture = json.loads((folder / (shot + ".json")).read_bytes())
            check(any(layer["type"] == "projection" and layer["viewCount"] == 2 for layer in capture["layers"]),
                  f"{shot} contains no stereo world")
            if shot == "outside-down":
                check(capture["head"]["pos"][2] < -2 and capture["head"]["ypr"][1] < -25,
                      "The camera never left the original room boundary")
            for eye in ("left", "right"):
                image = tk.PhotoImage(master=root, file=str(folder / f"{shot}_{eye}.png")).subsample(8, 8)
                w, h = image.width(), image.height()
                for half in range(2):
                    samples = [image.get(x, y) for y in range(int(.58*h), h)
                               for x in range(half*w//2, (half+1)*w//2)]
                    body = sum(9 < r-g < 95 and g-b > 4 and r < 225 and b > 8 for r,g,b in samples)
                    fraction = body / len(samples)
                    key = f"{shot}/{eye}/{('left','right')[half]}"
                    check(fraction > .045, f"Native arm missing in {key} ({fraction:.1%} coverage)")
                    coverage[key] = round(fraction, 4)
    finally:
        root.destroy()
    return coverage


def instance_time(text, marker):
    clock = re.search(r"^\[(\d\d):(\d\d):([\d.]+)\] " + re.escape(marker), text, re.M)
    check(clock, f"Missing runtime startup event {marker}")
    hour, minute, second = map(float, clock.groups())
    return 3600*hour + 60*minute + second


def verify_run(payload, digest, profile_name, log_path, state_path, scenarios):
    packaged = payload["dinput8.dll"]
    receipt = log_path.parent / "proxy-sha256.txt"
    check(receipt.read_text().strip().lower() == digest, "This recorded run used a different DLL")
    installed = settings((log_path.parent / "fc2vr.ini").read_bytes())
    factory = settings(payload["fc2vr.ini"])
    for key in ("RoomScale", "SteadyCamera", "ClimbMode", "TurretMotionAim",
                "WeaponTesting", "WeaponGripMode", "HolsterLayout", "ControllerPalmAlignment"):
        check(installed[key] == factory[key], f"{key} differs from the packaged factory setting")
    log = log_path.read_text(errors="replace")
    loaded = re.search(r"FC2VR loaded \([^\r\n,]+, module=", log)
    check(loaded and loaded.group(0).encode() in packaged, "The runtime log was written by a different build")
    state = json.loads(state_path.read_bytes())
    runtime_log = state_path.with_name("xrsim.log").read_text(errors="replace")
    claimed_runtime = state["runtime"]
    check(claimed_runtime in ("xrsim","SteamVR"), "Unsupported simulator runtime identity")
    sim_manifest = json.loads(state_path.with_name("xrsim.json").read_bytes())
    check(Path(sim_manifest["runtime"]["library_path"]).name.lower() == "xrsim.dll",
          "Replay manifest does not select the private simulator")
    game_start = instance_time(log, f"XR: runtime {claimed_runtime} ")
    sim_start = instance_time(runtime_log, "xrsim: instance created for app 'FarCry2VR'")
    check(abs(math.remainder(game_start-sim_start, 86400)) < 2, "Runtime and game logs came from different launches")
    check(state.get("startupProfile") and state["startupProfile"] in runtime_log, "Runtime log belongs to a different control directory")
    launch = log_path.parent / "launch.json"
    pid = json.loads(launch.read_bytes())["Pid"] if launch.exists() else int((log_path.parent / "pid.txt").read_text())
    check(pid == state["pid"], "Simulator state belongs to a different game process")
    actual = "index" if profile_name == "index" else "touch"
    check(state["reportedProfile"] == actual and state["endFrames"] > 100,
          "Wrong runtime, profile, or incomplete frame stream")
    if profile_name == "quest3":
        check(re.search(r"quest\s*3", state["system"], re.I), "The touch profile alone cannot identify Quest 3")
    check(state["endsOutOfOrder"] == 0, "Invalid OpenXR frame ordering")
    profile = "/valve/index_controller" if actual == "index" else "/oculus/touch_controller"
    for hand in ("left", "right"):
        check(f"alignment {hand} profile=/interaction_profiles{profile}" in log, f"Missing {hand} controller binding")
    rows = trace_rows(log)
    metrics = {}
    for scenario in scenarios:
        if scenario == "focus":
            events = json.loads((log_path.parent / "focus.json").read_bytes())
            check(events["pid"] == pid and events["cycles"] >= 3 and len(events["initial"]) == len(events["final"]) == 6,
                  "Missing window reactivation replay on this game process")
            check(max(abs(a-b) for a,b in zip(events["initial"],events["final"]))<.08,
                  "Window reactivation displaced the headset basis")
            check("VR mouse: discarded desktop look in gameplay" in log, "No desktop movement reached the gameplay filter")
            metrics["desktop_focus_cycles"] = events["cycles"]
        elif scenario == "xr-focus":
            receipt = json.loads((log_path.parent / "steam-behaviour.json").read_bytes())
            check(claimed_runtime == "SteamVR" and receipt["pid"] == pid and "SteamVR pause menu on A+X" in log,
                  "Missing the SteamVR runtime branch on this simulator PID")
            check(receipt["pause"] == "notebook" and receipt["resume"] == "projection",
                  "Missing controller-chord pause and return to stereo gameplay")
            check(max(abs(a-b) for a,b in zip(receipt["before"],receipt["after"])) < .08,
                  "View basis moved across OpenXR focus loss/reacquisition")
            check(re.search(r"action map pausemenu.*?action map default",log,re.S),
                  "Missing native pause-menu and resume transitions")
            check(re.search(r"XR: session state 5.*?XR: session state 4.*?XR: session state 5",log,re.S),
                  "Missing OpenXR focused-visible-focused transition")
        elif scenario == "runtime-palm":
            for hand in ("left","right"):
                check(f"{hand} runtime palm relative to grip" in log, f"Missing runtime palm anchor for {hand}")
        elif scenario == "equipment":
            draw = re.search(r"holster draw requested at right hip, native slot 1", log)
            check(draw, "Missing right hip holster draw")
            check(re.search(r"equipped weapon: (?!0+ kind=)[0-9A-Fa-f]+ kind=[1-9]", log[draw.end():]),
                  "Dunia did not equip a weapon after the grip")
            check(re.search(r"map button \(out\).*?map controls up \d+ ms after the button - the map.*?map button \(away\)",
                            log[draw.end():], re.S), "Missing native map open/close after the draw")
        elif scenario == "room":
            model = "INDEX" if actual == "index" else "QUEST 3 / 3S"
            folder = log_path.parent
            for hand in ("left","right"):
                check(f"{hand} detected={model} reference={model} source=automatic" in log, f"Automatic {hand} mesh missing")
                check((folder / f"outside-down_{hand}.png").is_file(), f"Missing {hand} eye room capture")
            transition = json.loads((folder / "transition.json").read_bytes())
            check(transition["layers"] and all(layer["type"] == "quad" for layer in transition["layers"]),
                  "The native loading world was visible during the room transition")
            check(max(transition["stats"]["nonBlackPctL"],transition["stats"]["nonBlackPctR"]) < 5,
                  "Expected the dark loading cover in both eyes")
            metrics["native_arm_fraction"] = room_visibility(folder)
            check((folder / "passed.txt").is_file(), "Missing return-to-title and empty-save-list receipt")
            check(all(marker in log for marker in ("native template floor at","saved HandFitL_", "saved HandFitR_",
                                                   "native scene return to title")), "Incomplete two-hand calibration scene")
        elif scenario in ("mounted", "mounted-no-support", "mounted-rail", "mounted-emplacement"):
            rail = scenario == "mounted-rail"
            expect_support = None if scenario == "mounted-emplacement" else scenario != "mounted-no-support"
            metrics[scenario] = mounted(rows, log, expect_support, rail)
            receipt_name = "rail-handle.json" if rail else "rear-handle.json"
            receipt = json.loads((log_path.parent / receipt_name).read_bytes())
            check(receipt["pid"] == pid, "Lateral handle samples came from a different game")
            yaw = receipt["yaw"]
            left_turn = math.degrees(math.remainder(yaw["right"] - yaw["left"], 2*math.pi))
            right_turn = math.degrees(math.remainder(yaw["left_again"] - yaw["right"], 2*math.pi))
            if rail:
                check(left_turn < -3 and right_turn > 3, "Rail muzzle must follow hand travel in both directions")
                metrics[scenario].update(handles_right_muzzle_right_degrees=round(-left_turn, 2),
                                         handles_left_muzzle_left_degrees=round(right_turn, 2))
            else:
                check(left_turn > 3 and right_turn < -3, "Pivot muzzle must oppose hand travel in both directions")
                metrics[scenario].update(handles_right_muzzle_left_degrees=round(left_turn, 2),
                                         handles_left_muzzle_right_degrees=round(-right_turn, 2))
        else:
            metrics[scenario] = {"climb":climb,"crouch":crouch}[scenario](rows,log)
    return {"profile":profile_name,"passed":scenarios,"dll_sha256":digest,
            "frames":state["endFrames"],"measurements":metrics}


CASES = {"wall": ["crouch","climb","focus"], "boat": ["crouch","mounted","focus"],
         "room": ["room"], "equipment": ["equipment"]}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--launcher", type=Path, required=True)
    parser.add_argument("--dll", type=Path, required=True)
    parser.add_argument("--matrix", type=Path, help="JSON mapping of both profiles and their four run directories")
    parser.add_argument("--mounted-matrix", action="store_true",
                        help="use the six mounted fixtures for each profile in --matrix")
    parser.add_argument("--state", type=Path)
    parser.add_argument("--log", type=Path)
    parser.add_argument("--profile", choices=("index","quest3"))
    parser.add_argument("scenario", nargs="*")
    args = parser.parse_args()
    payload = resources(args.launcher)
    check(payload["dinput8.dll"] == args.dll.read_bytes(), "The staged DLL differs from the launcher payload")
    digest = hashlib.sha256(payload["dinput8.dll"]).hexdigest()
    if args.mounted_matrix and not args.matrix:
        parser.error("--mounted-matrix requires --matrix")
    if not args.matrix:
        valid = {"xr-focus","runtime-palm","mounted-no-support","mounted-rail","mounted-emplacement"}.union(*CASES.values())
        if not all((args.state, args.log, args.profile, args.scenario)) or set(args.scenario)-valid:
            parser.error("a single replay needs --state, --log, --profile and valid scenario names")
        print(json.dumps(verify_run(payload,digest,args.profile,args.log,args.state,args.scenario)))
        return

    if args.state or args.log or args.profile or args.scenario:
        parser.error("--matrix reads each run and scenario from the manifest")
    manifest = json.loads(args.matrix.read_bytes())
    passed = {}
    failures = {}
    cases = CASES
    if args.mounted_matrix:
        cases = {"rover": ["mounted-rail"], "unimog": ["mounted-rail"],
                 "fishing-boat": ["mounted"], "swamp-boat": ["mounted"],
                 "tripod": ["mounted-emplacement"], "sandbags": ["mounted-emplacement"]}
    # CRC32 of the retail carrier root bone. This distinguishes two boat runs
    # on the same model even when their weapon and controller profile match.
    carrier_rigs = {"rover": "114917f3", "unimog": "8887d5e0",
                    "fishing-boat": "7ba06b8f", "swamp-boat": "3222b9e6"}
    seen = set()
    for profile in ("index","quest3"):
        for name, scenarios in cases.items():
            key = profile + "/" + name
            try:
                folder = args.matrix.parent / manifest[profile][name]
                if args.mounted_matrix:
                    raw_log = (folder / "fc2vr.log").read_bytes()
                    recording = hashlib.sha256(raw_log).digest()
                    check(recording not in seen, "Each mounted fixture requires a separate recording")
                    seen.add(recording)
                    log = raw_log.decode(errors="replace")
                    owners = re.findall(r"mounted camera: candidate source=vehicle [^\n]*?rig=([0-9a-fA-F]+)", log)
                    if name in carrier_rigs:
                        check({v.lower() for v in owners if int(v,16)} == {carrier_rigs[name]},
                              f"The mounted carrier rig did not match {name}")
                    else:
                        check(not owners, f"A vehicle gun cannot qualify as {name}")
                state = folder / ("state.json" if name == "room" else "sim/state.json")
                passed[key] = verify_run(payload,digest,profile,folder / "fc2vr.log",state,scenarios)
            except (ValueError, OSError, KeyError) as err:
                failures[key] = str(err)
        if profile + "/room" in passed and profile + "/equipment" in passed:
            key = profile + "/calibration_transfer"
            try:
                room = args.matrix.parent / manifest[profile]["room"]
                gear = args.matrix.parent / manifest[profile]["equipment"]
                saved = settings((room / "final-fc2vr.ini").read_bytes())
                equipped = settings((gear / "fc2vr.ini").read_bytes())
                # The game keys each fit by runtime, system name and interaction profile.
                # The presence of a fit for another headset in the INI proves nothing.
                state = json.loads((gear / "sim/state.json").read_bytes())
                path = "/interaction_profiles/" + ("valve/index_controller" if profile == "index" else "oculus/touch_controller")
                identity = 14695981039346656037
                for part in (state["runtime"], state["system"], path):
                    for byte in part.encode() + bytes([255]):
                        identity = (identity ^ byte) * 1099511628211 & 0xffffffffffffffff
                records = {key: saved[key] for key in (f"handfitl_{identity:016x}", f"handfitr_{identity:016x}")}
                room_log = (room / "fc2vr.log").read_text(errors="replace").lower()
                for k, v in records.items():
                    check(f"saved {k} = {v}" in room_log and equipped.get(k) == v,
                          f"Saved {k} differs from the in-game replay")
                passed[profile + "/equipment"]["measurements"]["persisted_fits"] = sorted(records)
            except (ValueError, OSError, KeyError) as err:
                failures[key] = str(err)
    print(json.dumps({"dll_sha256": digest, "passed": passed, "failed": failures}, indent=2))
    if failures:
        raise SystemExit(1)


if __name__ == "__main__":
    main()
