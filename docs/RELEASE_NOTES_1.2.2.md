# Far Cry 2 VR 1.2.2

**Steam Frame support is experimental.** We added a native controller layout and checked the bindings in software. We still need someone with a physical Steam Frame to confirm recognition, aiming and button placement. If you have one, please try the defaults first, then remap a button and tell us how it went in the Far Cry 2 discussion channel.

## Press a button to remap it

Open **Options > VR Settings > Button mapping**. Select a row with the pointer trigger or A, release it, then press the button you want. If another action already uses it, the two assignments swap. Choose **Apply changes** to save. The new controls work immediately.

- While listening, squeeze the support grip to clear a row or pull the pointer trigger again to cancel. B is assignable while listening. Outside that step, B leaves without saving.
- There are now 15 on-foot actions. The seven additions are sprint, four direct inventory slots, flashlight and throwable type. Menu and vehicle controls remain separate.
- The native Frame layout puts the primary and sidearm slots on D-pad Left and Right. Right X and Y select the special slot and machete. Keep your grip squeezed in hold-to-grab mode. The bumpers toggle the flashlight and cycle throwable type independently of stick clicks. View starts unassigned and Menu pauses.
- If SteamVR exposes only a Generic or Touch layout, some extra Frame buttons may be unavailable. See the [controller layout guide](https://github.com/Braxusx/FarCry2VR/blob/v1.2.2/README.md#controller-layouts).

## Controller fit and aiming

Each hand uses the profile reported by OpenXR. Controllers that present themselves as Index controllers now get the Index handle offset only when their tracked poses match that geometry. The mod also aligns the aiming dot and game aim to the sights on recognized models. Existing hand calibration and per-model adjustments carry over.

## Native stereo performance

The mod sends less unused image data to the headset and reduces waiting between frames. Native stereo still renders the full overscan area, with the same field of view, resolution and shadow settings. This is automatic. Upscaled and reconstructed images, scopes and fallback paths retain full copies. Results depend on the scene, GPU and runtime.

## Startup and installation

- **Meta Quest Link** is easier to find under **Overview > VR runtime** for Air Link and USB. The game tries the newer Touch profiles on Link and can fall back to its earlier OpenXR path. A saved runtime that cannot run 32-bit apps falls back to the 32-bit default. Restart the game after changing runtimes.
- **Ubisoft Connect** has an optional 4 GB setting for supported Steam-layout installations where the store starts the original executable with a 2 GB limit. Normal installation leaves that file alone. The optional change asks before modifying it and verifies a backup. Use **Restore original EXE** before verifying game files or changing launchers. We checked preparation and restore with a test executable. A live Ubisoft Connect session is still unverified. [Read the startup instructions](https://github.com/Braxusx/FarCry2VR/blob/v1.2.2/README.md#ubisoft-connect-startup).
- **Steam and GOG** use the same launcher. Close the game and click **Update to 1.2.2** in your usual launcher, or download **FarCry2VR-Launcher_1.2.2.exe** below and select your game folder. Your settings, saved holds and custom music carry over.

Developed by Braxus and thefreemike.
