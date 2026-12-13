# Controller compatibility replays

## Offline checks

Build `mod/tests/binding_capture.cpp`, `mod/tests/controller_bindings.cpp` and `mod/tests/model_sights.cpp` as separate C++17 executables with assertions enabled and include paths `mod/src` and `mod/third_party/openxr_include`. Run all three. The binding test accepts `dump` to export the profile, extension, side, component path and action index for comparison with [Khronos xr.xml](https://github.com/KhronosGroup/OpenXR-Docs/blob/main/specification/registry/xr.xml) and [Valve's Frame paths](https://partner.steamgames.com/doc/steamhardware/steamframe/input?l=english).

Run the path check from the repository root with a recent copy of the OpenXR registry and a UTF-8 dump.

```powershell
.\controller_bindings.exe dump | Set-Content -Encoding utf8 bindings.txt
python tools/check_controller_bindings.py xr.xml bindings.txt
python tools/check_button_layout.py
```

The projection test compares the virtual G3 model's two landmarks with the computed direction at 10 game metres, including mirrored poses and a second-hand turn. It checks the math for the supplied landmarks. It cannot verify where a particular player sees the sights in the headset.

The capture replay covers 15 actions, 16 inputs and Off. It exercises neutral rearming, both menu buttons, simultaneous presses, held inputs, connection gaps, timeout, clear, cancel and a staged swap. The layout check measures both authored canvases. Check actual text wrapping, focus, pointer hits and saving in the headset.

## Hardware checks for the controller test build

1. Start with default bindings and a private test configuration. Record runtime, headset, controller driver version and both reported interaction profiles from the log. For an Index profile, also record the `Valve grip geometry` result on each side.
2. Check title input, menu select/back, pause, movement, turning, trigger, grip, stick clicks and haptics. With native Frame, test all four face buttons, all D-pad directions, both bumpers, View and Menu. Repeat with left-handed play. Recover from an overlay and reconnect a controller with the buttons released.
3. In a stationary scene compare the visible sights, dot and centre of repeated in-game impacts with one hand and with support. Check after redrawing, switching models, rolling the wrist and changing hands. Capture both eyes and note the model, distance, and whether a saved sight or hand adjustment was active. Native spread can move individual impacts.
4. Repeat with existing personal settings. Verify that manual corrections still apply and remain saved across restarts.

## Gameplay replays

Use the Win32 game and an isolated simulator session with a private Documents folder. Keep saves, screenshots and logs outside the source tree. The gameplay runs use the DLL extracted from the candidate launcher. Keep a copy of the deployed INI, the SHA-256 of the deployed DLL in `proxy-sha256.txt`, and the simulator launch receipt or `pid.txt` beside the game log. Enable `DiagLog=1` and `ControllerDiagnostics=1` for the recording. Move any previous log into the evidence directory before starting.

Run the same native scenarios with the Valve Index profile and the Quest 3 Touch profile. The Index simulator profile should include the per-hand handle-to-grip and handle-to-aim transforms. Record the actual OpenXR profile for both hands. A headset name by itself only identifies the headset.

| Scenario | Evidence to capture |
| --- | --- |
| Title calibration | Start with an empty save list. Enter the room, move past its original boundary, align each hand independently, save both fits and return to the title. Review both eye captures for the native player and the correct controller meshes. |
| Physical crouch | On foot, start upright, lower the headset by 48 cm, hold for 16 seconds, and stand. Check both the game's requested and effective stance and the eye height relative to the player. |
| Boat gun | Use the parked boat save and hold the headset still. Enter the native mounted action map, hold both grips, change elevation, shift both handles sideways with fixed wrist orientation, measure the signed native heading in both directions, and dismount. The horizontal camera positions after the mount settles must fit within a world-space bounding box with a diagonal of 2.5 cm. Compare stationary scenery in both eyes at the ends of the sweep. |
| Wall release | Start beside an authored exterior wall. Grip it, lower the tracked hand enough to lift the character, and release while keeping the movement stick centered. Check that native descent starts when the last hand lets go. |
| Holster and map | Draw the sidearm from the right hip, bring the tracked hand forward, stow it, open the native map, and close it on foot. Capture the drawn weapon and the open map in stereo. |
| Desktop input | Keep the headset still on foot. Return focus to the game several times while moving the desktop pointer and record the native pose before and after. Check cursor use in the pause menu separately. |

From the repository root, drive an existing simulator session with `tools/replay_controller_inputs.ps1 -Scenario Crouch -SimulatorScripts <simulator scripts> -ControlDir <session> -GameLog <game log>`. Use -EvidenceDir with Boat and SteamPause. For SteamPause start the simulator profile with the runtimename SteamVR setting and use the xr-focus validator after the replay. The game then runs its SteamVR-specific button path. The simulator DLL remains the runtime. The Boat and Wall replays also check that the player starts at their recorded world coordinates. The Equipment replay needs a save with an occupied sidearm slot and the factory holster layout. For desktop focus run tools/tests/replay_desktop_focus.ps1 with the private run directory. The scripts use the normal controller actions and wait for simulator acknowledgement.

Validate a captured run with `python tools/check_controller_replay.py --launcher <candidate.exe> --dll <deployed DLL> --log <game log> --state <session/state.json> --profile index crouch mounted focus`. Choose the scenarios actually exercised. Use `--profile quest3` for the corresponding Quest run. The room check uses Python's Tk image reader to measure both native forearms in both eye captures. It is specific to the default Warren Clyde fixture, its fixed camera, room lighting, and blue-gray floor. The original culling failure at the outer position must fail this check. Review the eyes visually as well.

For a full two-profile run, use the same launcher and deployed DLL for each replay. Check both a boat save and an exterior-wall save for physical crouch, since a settling pawn can enter a different camera state. Validate each profile with `crouch mounted focus`, `crouch climb focus`, `room`, and `equipment`. The validator prints numerical measurements and exits nonzero when a scenario fails. Record the projectile/aim fit regression separately in `controller_fit.cpp`.

For a stationary gun with no identified carrier, repeat the same left/right sweep and run the `mounted-no-support` scenario. This requires the run to record a missing carrier, checks both directions and horizontal camera travel, and verifies dismount. On a moving vehicle, use its translation and rotation as the reference; the stationary world-space limit applies only to the parked fixture.

### Mounted gun coverage

The stock libraries on GOG and Steam contain 38 mounted-gun definitions across the two campaign districts, map editor, multiplayer maps and DLC. They use six meshes. The twelve fishing-boat and swamp-boat definitions share one tripod mesh. Six ground tripods and twelve sandbag definitions use the ground tripod and the three faction sandbag meshes. The remaining eight use the HummerMount rail, including the DLC M2 Unimog mount. The weapon name alone cannot determine traverse direction.

| Fixture | Single-run scenario | Motion and eye-height checks |
| --- | --- | --- |
| Armed Rover and DLC Unimog | `mounted-rail` | Sweep left, right and left again. The muzzle follows lateral hand travel. The seated operator recovers their standing eye height, including entry directly from the driver seat. |
| Fishing boat and swamp boat | `mounted` | A sweep moves the muzzle opposite the rear grips. Repeat on a parked hull to measure the view against the deck. |
| Tripod and sandbags | `mounted-emplacement` | Repeat the pivot sweep with and without an identified collision support. The parked headset basis stays stable. |

Keep the two-grip acquisition heading through the lateral sweep. If the operator turns around, sample displacement along the original handle axis in tracking space. For a rail run, record the same PID and the native yaw samples `left`, `right` and `left_again` in `rail-handle.json`. Pivot runs use `rear-handle.json`. Use a fresh log for each case. Exercise the M249, M2 and Mk19 wherever the stock library offers that combination, then dismount and enter a different mount. Keep player-triggered firing, stick aiming, one-hand tracking loss, pausing, and vehicle travel in the test pass. Record which fixtures ran in-game and which were checked from assets only.

For the Act 1 checkpoint behind the armed Unimog, approach from the rear and enter the truck's gunner seat through normal gameplay. Record the player's standing eye height on foot, the eye height above the gunner's feet after entry, both lateral sweeps, and a full up/down barrel sweep. In the 1.1.5.3 reproduction the eye settled 29 cm low and both sweeps were reversed.

Run the six mounted fixtures together with `--matrix mounted-runs.json --mounted-matrix`. For each controller profile the manifest keys are `rover`, `unimog`, `fishing-boat`, `swamp-boat`, `tripod`, and `sandbags`. Each points to its own run directory. Missing cases, reused recordings and mismatched carrier rigs fail the check.

Run the controller matrix with one command. The manifest has two top-level keys, index and quest3. Each maps the names wall, boat, room, and equipment to run directories relative to the manifest. Each run contains fc2vr.log, fc2vr.ini, the deployed hash receipt, and the simulator state under sim/state.json (state.json at the run root for a title room). Archive the room configuration after fitting as final-fc2vr.ini and start the equipment replay with those two saved fits. Archive the simulator log xrsim.log alongside state.json so the runtime and game instance timestamps can be cross-checked. The JSON result lists every failure and retains the measurements for passing cases.

    python tools/check_controller_replay.py --launcher candidate.exe --dll staged/dinput8.dll --matrix runs/matrix.json

The small Windows regression `controller_compatibility.cpp` exercises both directions of the rear handle pivot, support translation and rotation, manual crouch ownership, positional tracking loss, and buffered and immediate mouse input. Build it with a Win32 C++17 compiler and link `dxguid`.

Test the launcher's clean install and an upgrade from the current public launcher for both retail editions. Keep a saved controller fit and a weapon hold in the upgrade fixture and verify their values after reinstall. Record simulator, installer, and physical-headset results separately.

### Button mapping in the headset

- Pick Use with the pointer trigger. Keep holding it, then release and press B. Check that the page stays open and the Use and Reload labels trade places. Discard, repeat using A to select, then Apply and reopen after a restart.
- Rebind Sprint to a stick click and to a face button. Check movement, the displaced action and menu navigation. Cancel with the pointer trigger, clear with the support grip and leave a row listening for ten seconds. No input should leak through to the next page.
- With the native Frame profile, check D-pad Left and Right and right X and Y individually. Try the four slot shortcuts in Sticky and hold-to-grab modes. Verify that the bumpers toggle the light and cycle throwable type without also clicking the sticks. Assign View to a row. Check that Menu still pauses. Repeat after changing the weapon hand.
