# Far Cry 2 VR 1.2.3

## Jackal Fix built in

Open **Options > Jackal Fix** in the pause menu. It has its own settings file at `bin/plugins/FC2JackalFix.ini`.

- The integration adds 16× anisotropic filtering, softer sun shadows, small-object shadows, **Beyond Ultra** geometry and terrain options, and the road texture fix.
- Grass seed heads render in DirectX 10. Hair, glasses and water layer correctly around smoke. The build also includes the high-frame-rate fixes and community fixes for vehicles, gliders and other game objects.
- The F10 overlay, SMAA, console gamma and desktop display options are left out because Far Cry 2 VR manages the headset image, rendering and controls.
- Keep the standalone Jackal Fix out of your VR install. The launcher detects an overlapping installation.

Jackal Fix is by Joshhhuaaa and TGP482, with contributions from Boggalog, scubrah, FoxAhead, ThirteenAG, miru and the community.

## Volumetric fog and clouds

Turn either effect on under **Options > Jackal Fix > Graphics**. Both default to Off and can be demanding on the GPU. Some bright sunset clouds can show stripes or block patterns, which can also appear in standalone Jackal Fix V2.

## Nitro boost

Open **Options > Nitro Boost** to enable it and choose a left-stick gesture. Nitro defaults to Off. When enabled, the defaults are a 50% increase over the vehicle's speed limit, a 10-second burst, a 30-second cooldown and 120% cue volume.

Hold Down is the default gesture. Hold the stick downward for one second to start a boost. You can also choose Up Up or Down Down and flick twice with a return to neutral between flicks. The installer makes the start sound from your own game files.

## Enemy alerts on the GPS

Turn on **Options > Enemy Alert Detection On GPS** on Steam or GOG. It defaults to Off. A moving red car marks a pursuing vehicle. A moving red handgun marks an enemy on foot targeting you. Both markers appear on the dashboard and handheld GPS.

## Fixes

- Fixed the green screen and green edge on the handheld GPS and seated the player, quest and other markers on its display.
- With **World Body Occlusion** enabled, the handheld GPS can cover the clock and health and syringe meters. The paper map can cover the entire GPS, including the display. The setting defaults to On in new profiles.
- Adjusted the left-hand paper-map grip and steadied both arms while walking or sprinting. The right hand keeps its GPS grip through controller idle time.
- Corrected distant tree trunks darkening when viewed head-on with **Ultra High** shadows.
- The dashboard radio buttons and volume slider work with the index fingertip as well as the thumb.

## Colour and rim lighting in VR

- **Remove brown colour filter** and Jackal Fix **Saturation** now work in both eyes with Bloom on or off. The VR renderer applies colour grading when the game skips its native pass.
- To remove the brown filter, enable **Options > VR Settings > Picture and capture > Remove brown colour filter**. To use your saved saturation again, turn that toggle off and adjust **Options > Jackal Fix > Graphics > Saturation** as desired. Close the pause menu and return to gameplay after each change to see the result. Leave Bloom at your preferred setting.
- **Remove character rim light** is now the single rim-lighting control. Find it under **Options > VR Settings > Picture and capture**.

## Launcher and updating

The launcher has a new banner and a **Monocular** section in the **Controls guide**. Press the right grip with the map open and bring the monocular close to your eye.

Close the game and run **FarCry2VR-Launcher_1.2.3.exe** from this release. Select your Steam or GOG game folder. Click **Reinstall** if you already have 1.2.3 installed, **Update to 1.2.3** if the launcher offers an update, or **Install** for a fresh setup. Settings, saved holds and custom music carry over.

Steam Frame support remains experimental pending a physical headset check. The Ubisoft Connect preparation and restore steps were tested with a fixture. A live Ubisoft Connect session remains unverified.

Developed by Braxus and thefreemike.
