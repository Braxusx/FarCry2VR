# Far Cry 2 VR 1.2.5

Steer the quad by hand, repair the barge in VR and let the launcher pick your OpenXR runtime.

## Hands on the handlebars

- Grab either end of the Fortune’s Pack quad handlebars, or use both hands. Push the left hand forward or pull the right hand back to turn right. Either stick can take over. **Steer by gripping wheel** is on by default under **VR Settings > Vehicles**.
- The quad seat is 9 cm higher. The bars follow your hands more directly and the grip pose stays steadier when you reach, draw or holster.
- Turn on **Driver sidearm and speed hold** under **Vehicles** to shoot from the quad. It starts off. Keep one hand on the bars, draw from the hip with the other and release the accelerator before firing. The game tries to hold your speed from the moment you drew. Brake to cancel.
- Fixed a car steering problem where changing hands and grabbing the wheel again could leave the car turning hard after both hands returned to centre.

## The barge and interaction prompts

- Look into the open engine hatch and press **Use** (normally **A**) or squeeze an empty grip with **Empty grip interacts** enabled. Seat the ratchet on the marker, make two sideways strokes and lift it clear. You can stay where you are while the mission continues.
- **Repair vehicles by hand** is on by default. Turn it off in **VR Settings > Vehicles** for the original repair sequence.
- Interaction icons follow your view and are visible on new installs. If yours are hidden, switch **Hide interaction icons** off in **HUD and notebook** and apply.
- Improved walking on the moving deck and reduced shirt stretching when reaching down. Kept the distant contrast adjustment active across more of the deck, including the forward crates.

## Rendering and Jackal Fix controls

- Reduced DLSS work outside the visible headset area on supported views. Improved recovery when a frame from the DLSS helper is late. Distant boats can still show some ghosting, and busy fights can still hitch.
- Jackal Fix remains on by default. Switch the whole package off or back on in launcher **Startup settings** or **VR Settings > Picture and capture**. Apply and restart the game. Your individual settings are kept.
- New installs use the original geometry and terrain draw distances. On an existing install, close the game and choose **Startup settings > Use lighter Jackal Fix settings** to lower just those two options.
- To keep Jackal Fix but use the original VR sun shadow filter, set `NativeShadowFilter=1` under `[JackalFix]` in `bin/fc2vr.ini` and restart. The default of `0` keeps Jackal’s Sharp or Soft choice.

## Easier startup and ten notebook languages

- **Overview > VR runtime** checks for a usable 32-bit OpenXR runtime again when you press **Play**. Connect your headset first. Automatic recognises running SteamVR and active Quest Link or Air Link sessions, and can follow the Windows default for VDXR. You can still choose a runtime for this game alone.
- VR Settings, play style setup and the button guide follow the game language, then Windows if the game has none set. English, French, German, Italian, Spanish, Czech, Hungarian, Polish, Russian and Simplified Chinese are supported. Restart after changing language. The desktop launcher stays in English.
- Added support for the known Buka Russian text and speech files and Russian instructions for the opening car repair. Russian and Simplified Chinese need matching game fonts. The notebook uses English on known Western files without those fonts. Some Central European letters use simpler spellings there.

## Updating from 1.2.2 or earlier

This release includes Braxus’s **1.2.3** integration of Jackal Fix V2, optional volumetric fog and clouds, nitro and GPS enemy alerts, plus the **1.2.4** colour and rim-lighting fixes. Volumetrics, nitro and GPS alerts are off by default. Keep standalone Jackal Fix out of the VR installation.

## Install or update on Steam and GOG

Close Far Cry 2. Open your usual launcher and click **Update to 1.2.5**, or download **FarCry2VR-Launcher_1.2.5.exe**, select the game folder and apply the update. Use **Install** for a new setup or **Reinstall** if you already have 1.2.5. Keep your settings, saved holds and custom music.

Steam Frame still needs confirmation on physical hardware. A live Ubisoft Connect session remains unverified.

Developed by Braxus and thefreemike. Thanks to Joshhhuaaa, TGP482 and the Jackal Fix contributors, and to everyone who sent saves, logs and feedback. This is our last planned Far Cry 2 VR update of 2026. Happy holidays!
