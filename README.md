# Far Cry 2 VR

A native stereo OpenXR mod for **Far Cry 2**, developed by **Braxus** and **[thefreemike](https://github.com/thefreemike31)**.

**[Download Far Cry 2 VR 1.2.5 for Steam and GOG](https://github.com/Braxusx/FarCry2VR/releases/download/v1.2.5/FarCry2VR-Launcher_1.2.5.exe)** | [What’s new in 1.2.5](docs/RELEASE_NOTES_1.2.5.md)

The game renders each eye itself through its own engine, with the headset's per-eye projection, so the image has correct depth and scale. It is not a 3D re-projection. Output goes through **OpenXR**. Development and testing used a Meta Quest 3 through Virtual Desktop (VDXR). Far Cry 2 is a 32-bit Windows game and needs a PC OpenXR runtime with 32-bit support.

**Already installed?** Close Far Cry 2, open your usual launcher and click **Update to 1.2.5**. The button is available in launcher 1.1.3 and newer. For a first install or an older launcher, use the download above.

**Controller compatibility.** The mod reads each hand's OpenXR profile independently. It uses Valve's Index handle offset only when the reported grip and aim poses match the Index geometry. Other controllers use the runtime's palm or grip position. Your saved hand fit takes priority. See [controller layouts](#controller-layouts) for Steam Frame and other controllers.

For recognized stock models the visible sights, aiming dot and game aim share the same reference line. Existing per-model adjustments still apply. The game's spread and recoil are unchanged.

**Optional fine-tuning.** Open **Options > VR Settings > Hands and interaction > Calibrate controllers**. From the main menu, the fitting room loads your campaign character. From the pause menu on foot, the game resumes and frees your hands. Hold **grip + trigger** to pin a hand, move the holographic controller until it sits comfortably in the palm, then release either input to save. Repeat for the other hand. Release both hands, then hold **both grips alone for one second** to finish.

On a fresh install, choose your weapon hand and select **Continue with hands-on controls**. Smooth turning and in-game tutorial cards are already enabled. When upgrading, **Continue** keeps your saved controls. Choose **Customize button controls** for button reloads and snap turning, or **Customize hands-on controls** to adjust the immersive preset. You can return to **Options > VR Settings > Play style setup** later.

Use **Reloading** for manual reloads by weapon class, shotgun pumps, the slide or bolt button, and clearing jams. **Hands and interaction > Hand smoothing (%)** starts at 100%. Raise it toward 200% for steadier small movements. **Sights and scopes > Sniper virtual gunstock** steadies supported sniper rifles when aiming with both hands. The map, free hand and held weapon use their settled poses in both play styles.

To play without weapon jams, open **Cheats** in the desktop launcher, enable **No Gun Jam**, then press **Play**. The launcher remembers this choice for future sessions.

## Features

- **Native stereo rendering:**
  - every eye is a real engine render with the headset's off-axis projection;
  - one wide culling camera shared by both eyes;
  - sun shadows shared between the eyes and binocular visibility checks for the Pala approach.
- **DLC crossbow on GOG and Steam** — With physical crossbow reload enabled, take one bolt from the ammo pouch with the support hand. Bring it to the front of the rail and pull back until it seats.
- **Smooth motion:** frame pacing (even movement steps at the headset's rate), steady arms and hands (float-precision fix, steadied shoulders, a hand stabiliser), and a steady view in cars, taxis and buses.
- **Head tracking** with recentering. Use the system recenter on Meta headsets, or hold both upper face buttons for two seconds on other controllers. F8 also recenters.
- **Room-scale walking (optional):** walking around your room moves you in the game; walls stop you, and leaning stays leaning.
- **Head-based movement (optional):** the left stick walks you where you look instead of where your body faces.
- **Motion controls:** tracked VR controllers drive the game's own gamepad input, so every menu, vehicle and button prompt works.
  - **Weapons in your hands:** each weapon has its own grip pose. Supporting it with your other hand uses its in-game aimed spread while standing or crouching. Raise it to your eye to use the sights or scope.
  - **Weapon alignment** is saved separately for each gun. Draw it and open **Options > VR Settings > Weapons and holsters > Weapon alignment** to adjust the gun or aiming dot. Choose **Adjust while aiming** for a live preview.
  - **Body holsters.** Separate shoulders and hips, adjustable reach and hip depth, and chest-mounted gear for your selected throwable and ammo.
  - **Physical machete swings.** The blade follows the controller grip.
  - **Grenades and Molotovs.** Reach to your left chest, squeeze either free hand, then swing and release. Release at your chest to put the item back. An optional mode offers an arc preview.
  - **Optional VR climbing and NPC grabbing.**
  - **Map and GPS** held in the hand, with health, syrettes and time along the map's lower edge.
  - **VR HUD** shows ammo beside your weapon and the grenade or Molotov count at the wrist that holds it. Native warnings, tutorials, objectives and subtitles still appear in view.
  - **Monocular:** open the map, hold your right hand in front of you, and squeeze the right grip clear of the holsters. Bring the monocular to your eye, then use the right trigger to tag points of interest. In Hold mode, release the grip to go back to the map. In Sticky mode, squeeze again.
  - **Mounted guns,** aimed with either stick.
  - **Tracking recovery.** An idle hand stays steady when tracking drops. A moving hand can follow a brief tracking estimate. Interaction resumes when fresh tracking returns.
  - **Flashlight:** In **VR Settings > Hands and interaction**, turn on **Flashlight gesture**. With the default bindings, raise your free hand to the temple on that side and squeeze its trigger. Use your left hand for right-handed play or your right hand for left-handed play. You can also assign **Flashlight** under **Button mapping**.
- **Menus and game messages** appear on floating panels. Point a controller at a menu item and squeeze the trigger to select it. Stick navigation is also available. On the stock options pages, squeeze either grip to jump to the **Back / Default / Apply** buttons, move between them with the left stick and press **A**; **B** or stick up returns to the list. The aiming dot follows the gun. Wrist and map counters are the default. Incoming hits briefly light the edge of the headset toward the attacker. You can select the original floating status HUD in settings.
- Interaction icons are visible by default. To restore them on an existing install, turn **Hide interaction icons** off under **Options > VR Settings > HUD and notebook** and select **Apply**. The icons follow your view, including the wrench when you look down at the barge engine. They also work with grip interaction turned off.
- For recording, turn on **Options > VR Settings > Picture and capture > Clean HUD** and select **Apply**. It hides gameplay overlays until you switch it off. Your individual HUD choices are saved, and you can still use the notebook, mission choices and scopes.
- On the same Picture page, enable **Remove buddy rescue filter** and select **Apply** for a clear view during buddy rescues. The fade to black during transport still plays. The switch defaults to off.
- To film with a detached camera, enable **Launch cheats > Freecam** in the desktop launcher and press **Play**. It defaults to off. Stand idle on foot and click both sticks together to enter flight or return to your character. The left stick moves, the right stick turns, the right and left grips raise and lower the camera, and the right and left triggers increase and decrease speed. Opening the pause menu or losing tracking returns the view to your character. Clear the launcher checkbox before your next session to restore ordinary stick-click timing.
- **DLSS / DLAA** (NVIDIA RTX) through a small 64-bit helper process, with per-eye history.
- **Vehicle radio:** your own music in any vehicle, with dashboard controls by the GPS and the game's Liberation Radio DJ between songs. See [Vehicle radio](#vehicle-radio).
- **Smooth or snap turning,** with an adjustable smooth-turn speed (Home key, then Left / Right arrows).
- **Optional graphics fixes:**
  - remove the brown colour filter;
  - remove rim lighting;
  - fix bouncing NPCs;
  - steady camera.
- **Launcher (ImGui):**
  - one-click install for the Steam or GOG game folder, with uninstall;
  - settings pages and a controls guide;
  - limits the game to 16 CPU cores, which the engine needs.

## Requirements

- Far Cry 2 (Steam or GOG) on Windows 10 or 11, **set to DirectX 10** (see below). The mod does not work in DirectX 9 mode.
- An OpenXR runtime: Virtual Desktop (VDXR), SteamVR, Meta Quest Link and others.
- For DLSS, an NVIDIA RTX GPU. Without one, the mod runs without DLSS.

## No picture in the headset? Check the OpenXR runtime (Pimax and others)

Far Cry 2 needs a **32-bit OpenXR runtime**. Connect your headset first, then open **Overview → VR runtime**. The launcher checks for a 32-bit runtime DLL without starting a VR session. **Check again** refreshes the preview. **Play** always checks again.

- **Automatic** uses a running SteamVR with 32-bit support, even if Windows only lists Meta Link. Start SteamVR and wait for the headset and controllers to appear before clicking **Play**. The launcher can find SteamVR in other Steam libraries. Installing SteamVR alone does not switch your runtime.
- Without a usable running SteamVR, Automatic can use an active Quest Link or Air Link session. A background Meta service alone leaves your 32-bit Windows default, such as Virtual Desktop (VDXR), in place. With Virtual Desktop, connect in the headset and choose VDXR in the Streamer.
- **Windows default** follows the Windows 32-bit OpenXR registration. To keep a particular runtime even while SteamVR is running, select it by name. Choices apply to Far Cry 2 only. Previously saved Meta Link selections become an Automatic fallback. Select **Meta Quest Link (Air Link / USB)** again to always use it. Other saved runtime choices carry over. If a saved runtime is unavailable, the launcher warns you and tries Automatic for this launch.
- An explicit, usable `XR_RUNTIME_JSON` from a tool or simulator takes priority in Automatic. For a SteamVR 64-bit manifest the launcher looks for its 32-bit counterpart.

If the headset stays dark, check the selected runtime on **Overview**. Some runtimes only install a 64-bit version. Use a version of SteamVR with 32-bit support (2.17 or later) for those headsets, including Pimax. If `fc2vr.log` shows `xrCreateInstance failed: -51`, OpenXR could not start a runtime. Use **Help & about → Collect logs** after the attempt. The launcher's log records the runtime it chose at Play, even if you closed the VR software afterward.

With Meta Quest Link, press **A** at the title screen. You can point the controller anywhere for this first press.

### Ubisoft Connect startup

If Ubisoft Connect hands off to the original game executable, **Overview** shows the last recorded startup on supported installations. A reading around 2047 MiB means that process had about 2 GB of address space. This is separate from how much RAM your PC has.

For a recognized Ubisoft Connect installation with the supported Steam engine layout, install or update the mod first. If the handoff is limited to 2 GB, open the launcher and select **Enable 4 GB for Ubisoft Connect**. Confirm only if you want to back up and change the original `FarCry2.exe`. The launcher verifies the backup and both executables. Standard installation leaves the original alone.

Use **Restore original EXE** before verifying game files or changing launchers. Uninstall also restores a verified backup. If the game or backup has changed, the launcher keeps both files for review. This option has been checked with a test executable. It does not guarantee that an OpenXR runtime will start.

## Set Far Cry 2 to DirectX 10 (required)

Far Cry 2 can run in DirectX 9 or DirectX 10. **The VR mod only works in DirectX 10.** If the game starts on the monitor but nothing appears in the headset, the game is most likely in DirectX 9 mode. Use any one of these ways to switch:

- **Steam:** when you press Play and Steam asks which version to launch, choose the **DirectX 10** entry. If you ticked "remember my choice" earlier, use the file method below instead.
- **In the game:** if your version shows a DirectX setting in the video/graphics options, set it to **DirectX 10** and restart the game.
- **Edit the profile (always works):** close the game. Open `Documents\My Games\Far Cry 2\GamerProfile.xml` in a text editor (Notepad is fine). Find the `<RenderProfile ...>` line and set `Platform="d3d10a"` (in DirectX 9 mode it reads `Platform="d3d9"`). Save the file and start the game.

**Check:** open `GamerProfile.xml` after playing. If the `<RenderProfile>` line shows `Platform="d3d10a"`, the game is in DirectX 10.

## Shaky picture while driving or moving? Check the frame rate

The game has to keep up with the headset's refresh rate (90 Hz on most headsets). Below it, frames reach the headset unevenly and everything that moves judders, most of all in vehicles. In **Startup settings**, turn on **Record diagnostic logs**, apply it and reproduce the issue. **Help & about > Collect logs** includes the `PACE` lines of `fc2vr.log` (fps vs. runtime refresh). If you can't hold the rate, set the headset to a lower refresh rate (72 or 80 Hz, e.g. in Pimax Play, the Oculus app, Virtual Desktop or `DisplayRefreshRate=72` in `fc2vr.ini`), lower the render resolution or use a lower DLSS quality mode.

## Frame rate capped at about 64-65 fps?

Version 1.0.1 fixes the most common cause: Windows 11 slows the game's timer while its window is in the background, which caps it at 64 fps. If the cap remains, check:

- **Anti-aliasing must be None** in the game's video options (`MultiSampleMode="0"` in `GamerProfile.xml`). MSAA turns DLSS off and costs a lot in VR; DLSS / DLAA already does the anti-aliasing.
- **No frame-rate limiter:** "Max Frame Rate" in the NVIDIA Control Panel / NVIDIA app (global or for FarCry2VR.exe), RivaTuner / MSI Afterburner, Lossless Scaling and similar tools.
- **Virtual Desktop:** frame rate set to 90 Hz (or the rate you want), and its performance overlay to see whether network or decoding is the limit.

For a support report, enable **Startup settings > Record diagnostic logs**, apply the setting, reproduce the issue, then select **Help & about > Collect logs**. The resulting ZIP includes the frame pacing, the headset refresh rate, NVIDIA driver settings and running overlay / limiter tools.

## Install

1. Close Far Cry 2. If you have launcher 1.1.3 or later, open it. For a first install, or if your old launcher says **Reinstall / update**, download the current launcher once. [GitHub release](https://github.com/Braxusx/FarCry2VR/releases/latest)
2. Select your Far Cry 2 folder or its `bin` folder. The launcher can find Steam, GOG and Ubisoft Connect installations. Use **Browse** for another location. Click the highlighted **Update** for an older installation or **Install VR mod** for a fresh install. Settings and saved weapon holds carry over.
3. Select **Create desktop shortcut** in the new launcher. It keeps its own copy and remembers the game folder. When a new release is available, open that shortcut and click the highlighted **Update to** button. It updates the selected game and reopens the new launcher, with the new version shown at the top. The same shortcut works for future updates. **Reinstall** repairs the version already installed in the selected folder.
4. Make sure the game is set to **DirectX 10** (see above). Start your OpenXR runtime, then start the game from the launcher.

Fresh installs use the immersive controls. Draw with your weapon-hand grip at a shoulder or hip and release to stow. For a weapon that stays in hand, choose **VR Settings > Weapons and holsters > Weapon grip > Sticky**. For button cycling from empty hands, combine **Sticky** with **Holster layout > Classic cycling**. The first holster field note explains the active controls and where to change them. Room-scale walking, head-directed movement, arm-swing sprint, grip interaction, motion steering and supported manual rifle reloads are enabled by default.

Install and Repair build hand poses, reload props, repair ratchet and reload sounds from your installed game files. If a modified archive lacks a source asset, the launcher installs the available features and lists what it skipped. **Reinstall** retries them. The launcher supplies calibrated grips, offsets and map poses. Upgrades add missing entries and preserve your own adjustments.

**VR Settings language.** The in-game notebook, play style setup and button guide support English, French, German, Italian, Spanish, Czech, Hungarian, Polish, Russian and Simplified Chinese. The desktop launcher stays in English.

At startup the notebook uses the game language override (`-Language` or `-GameProfile_Language`), then `language` under `[FC2_INIT]` in `bin\FC2Init.ini`. If neither sets a language, it follows the Windows display language. Unsupported languages use English. Voice-only settings do not change the notebook. Restart the game after changing languages. Your controls and saved settings carry over. The notebook uses the game's own fonts. On the stock Western edition, Czech, Hungarian and Polish use simplified spellings for letters the font cannot draw. Russian and Simplified Chinese need the corresponding game fonts. The notebook uses English for those two languages on the known Western files.

**Русский язык.** Откройте **Настройки > Настройки VR**. Язык меню VR выбирается при запуске игры. Если язык игры не задан, используется язык интерфейса Windows. После смены языка перезапустите игру. Настройки и назначения кнопок сохранятся.

If you own both editions, select and install to each game folder. Open **Options > VR Settings** in the game to adjust movement, hands, HUD, buttons and vehicles. Resolution and DLSS quality are in the desktop launcher. Turn on **VR Settings > Picture and capture > Desktop mirror** in game to show the headset view in the game window for recording. If your store client or another mod expects the original executable name, enable **Launch the original FarCry2.exe**.

## At the first safe house

The starter car can still be locked after you repair the engine. The opening mission also asks you to check your orders and use the paper map.

With **Empty grip interacts** enabled in VR Settings, face a door or usable object and squeeze either empty hand's grip within reach. The **Doors and objects** tutorial shows this once. With grip interaction off, press your **Use** button (**A** by default).

1. Use **Menu** or the [pause shortcut for your controllers](#controller-layouts). Your current objectives are on the first notebook page. Return here whenever you miss an update.
2. Press **B** to resume. When asked, press **Y** to take out the paper map. Tap **B** to cycle its scales until the game asks you to put it away, then press **Y** again. If you changed your on-foot bindings, use **Map**, **Reload**, then **Map**.
3. Press **A** on **Continue** when the sprint tip appears. Once the car is repaired and the map lesson is finished, wait for the phone tip. Press **A** on **OK**, then press **Map** to answer when it rings. The car becomes available when the call ends.

## Repairing the barge

During the barge mission, stand at the open hatch when the engine breaks down. Look into the hatch and press **Use** (**A** by default) or squeeze an empty grip with grip interaction enabled. With **VR Settings > Vehicles > Repair vehicles by hand** on, guide the ratchet to the marked spot, make two sideways strokes and lift it clear. The crew takes over again. Turn that option off to use the original repair sequence.

## Using the dealer's computer

At the weapon shop near Mike's Bar, face the computer and press your **Use** button (**A** by default). If the dealer's welcome message appears, press **A** on **OK**.

| At the computer | Quest controls |
|---|---|
| Browse merchandise | Move the **left stick up or down** to highlight an item. Move it **left or right** to change category. |
| Add or remove the highlighted item | Press **A**. You can mark several items before checking out. |
| Review your order | **Click the left stick** to open Checkout. |
| Change which items to buy | Highlight a cart row with the **left stick** and press **X** to toggle it. |
| Finish | Press **A** on the Checkout review to buy the checked items with diamonds. Press **B** to go back. |

Mission conversations and folders still use the normal **Use** action. If a mission asks whether to replace an existing job, use the **left stick** to highlight your choice, **A** to confirm or **B** to cancel.

## Vehicle radio

Play your own music while you drive. The mod ships no music: you add your own files, and Far Cry 2's own **Liberation Radio** DJ breaks in between songs.

**Add music:** put audio files in the `Radio` folder in Far Cry 2's `bin` folder (for example `...\Far Cry 2\bin\Radio`). The mod creates the folder the first time the game starts, or you can make it yourself. Subfolders are fine. Everything plays as one playlist in file-name order, so number the files if you want a set order. Supported formats are MP3, M4A (AAC or ALAC), AAC, FLAC and WAV. Looking for music you're allowed to use? See the [radio music guide](docs/RADIO_MUSIC_GUIDE.md).

With VR tutorials enabled, your first drive with an empty music folder shows where to add songs. Your first drive with music ready teaches the controls. These field notes wait for driving instructions and campaign prompts.

| In the driver's seat | Action |
|---|---|
| Flick the right stick straight down twice | Radio on / off |
| Hold the right stick straight up for 1 second | Next track (turns the radio on if it's off) |
| Hold the right stick straight down for 1 second | Previous track |

These shortcuts use the physical right stick in either handedness mode and are available with the driver sidearm holstered. A short controller pulse confirms a change. The radio recognizes the game's driving controls across vehicle models. The touch panel appears on vehicles where the mod can locate the dashboard GPS.

**Dashboard controls:** next to the vehicle's GPS you'll find a volume slider (touch the amber marker with your thumb and slide it), previous and next buttons, and a power button (green on, red off). The amber **R** below the GPS antenna folds the controls and the song title away, or brings them back. The song title shows above the GPS, taken from the file's title tag or its file name.

**While the radio plays:**
- the game's own soundtrack is muted, and comes back when the radio stops or you leave the vehicle;
- getting out pauses the song, and getting into any vehicle carries on where you left off;
- menus, loading screens and cutscenes pause it too;
- passengers and the vehicle's mounted gun hear the radio, but only the driver can change tracks with the stick.

**Liberation Radio announcements:** after every two complete songs, one of five original Liberation Radio DJ lines plays, in turn. The mod reads them straight from your installed game files and decodes them in memory; no game audio is included with the mod or written to disk. Changing tracks yourself restarts the two-song count. To add your own clips after the five, create `bin\Radio announcements` and put audio files in it.

**Settings:** **Options > VR Settings > Vehicles** has **Vehicle radio** (turns the radio, its controls and its dashboard off entirely) and **Radio dashboard** (hides the dashboard but keeps the stick controls). Both are on by default. In `bin\fc2vr.ini`:

| Key | Default | Meaning |
|---|---|---|
| `RadioAnnouncements` | 1 | 0 turns the Liberation Radio announcements off |
| `RadioAnnounceEvery` | 2 | Songs between announcements (0 = off) |
| `RadioVolume` | 0.6 | Starting volume, 0 to 1 |
| `RadioHoldMs` | 1000 | How long to hold the stick for next / previous track, in milliseconds |

## Controller layouts

The mod suggests these controls to OpenXR at startup. The runtime selects a profile for each connected controller. Custom SteamVR bindings can override the suggestions. The table uses the same A, B, X and Y names as the game.

| Reported layout | A and B | X and Y | Pause |
|---|---|---|---|
| Touch and similar layouts | Right A and B | Left X and Y | Left Menu |
| Index | Right A and B | Left A and B | Both A buttons together |
| Steam Frame | Right A and B | D-pad Down and Up | Right Menu |
| OpenXR Generic | Right primary and secondary | Left primary and secondary | Both primary buttons together |
| Vive wands | Right centre pad click and Menu | Left centre pad click and Menu | Both centre clicks together |
| Windows Mixed Reality and Odyssey | Click lower and upper right pad | Click lower and upper left pad | Either Menu |

**Steam Frame support is experimental.** The bindings have passed software checks. We still need confirmation from someone using physical Frame controllers. If you have a pair, please try the defaults, change one mapping, and tell us which inputs and aiming behaviour worked for you.

With the native **Steam Frame** profile, D-pad Left and Right select the primary and sidearm slots. Right X selects the special slot and right Y selects the machete. In hold-to-grab mode keep the weapon grip squeezed. The left bumper toggles the flashlight and the right bumper cycles throwable type. **View** starts unassigned. The stick clicks keep their usual functions.

[SteamVR](https://partner.steamgames.com/doc/steamhardware/steamframe/input) can also supply Generic or Touch compatibility bindings. If the runtime only exposes those controls, the mod cannot detect the extra Frame buttons separately.

On **Vive wands**, slide on the pads to move and turn. An outer click acts as a stick press. A click keeps its initial function until release. On SteamVR, pressing the two lower face buttons together (A and X in game terms) also pauses.

The mod also offers bindings for Vive Cosmos and Focus 3, HP, PICO Neo3, PICO 4 and Ultra, Varjo XR-4, OPPO and YVR when the runtime advertises them. Varjo uses A and B on each hand. Third-party controllers such as [Shiftall GripVR](https://support.shiftall.net/manual/en/grip-vr/) need their SteamVR driver and use the layout that driver exposes. A matching profile requires tracked grip and aim poses plus the corresponding physical inputs.

## Controls on foot

Choose **Weapon hand** on the first VR controls screen or later in **VR Settings → Hands and interaction**. The table below describes right-handed play. Choosing **Left** moves the weapon, firing trigger and tools to your left hand. Your right hand supports the weapon, reloads and reaches for ammunition. Shoulder and hip holsters switch sides. Movement stays on the left stick, turning stays on the right stick, and named face buttons keep their bindings.

At **Press any key to continue**, squeeze either trigger or press A, B, X, or Y. You can keep your hands at your sides. In a notebook menu, point with your selected weapon hand and squeeze its trigger to select the row under the dot. You can also use the stick and face buttons.

| Control | Action |
|---|---|
| Left stick | Move. Click to sprint. |
| Right stick | Turn. Push up to jump or down to crouch. In Sticky mode, tap the click to cycle your drawn weapon. To take or exchange a loose weapon, point your right hand or held gun at it and hold the click (0.4 seconds by default). The shoulder-cycling layout also supports tap-to-cycle. |
| Right trigger | Fire, use the held IED charge or remote, or tag through the monocular. Classic uses the trigger for the machete. With swing attacks enabled, swing the blade. |
| Left trigger | Switch between the IED charge and remote. In button-throw mode, use it to throw. At your left temple it toggles the flashlight when enabled. |
| A | Use the world object you are looking at, or take the loose weapon indicated by your controller. |
| B | Reload, clear a jam in button mode, or change scale with the map open. With the mortar planted, B changes the shell type. In manual mode, aim with the right stick and release the shell at the tube to fire. In button mode, B loads an empty tube and the right trigger fires. |
| X | Heal with a syrette. |
| Y | Open the map and GPS or answer a ringing phone. With manual mortar reloads, Y also changes the shell in your left hand. The map is available again after you lift or stow the mortar. |
| Left grip | Support a weapon or grab an object. |
| Right grip | Draw from a holster. Grip in front of you with the map open to take out the monocular. |
| Menu | Pause. See [controller layouts](#controller-layouts) for shortcuts. |

With **Grab to climb** enabled, touch a wall, tree, boulder or bridge, squeeze an empty hand and pull it down. Reach for another surface with your free hand to continue. Pull a low hold down to climb over a ledge.

With grip interaction enabled, squeeze either empty hand to open an offered door. At a car door, an empty grip or the regular Use button enters the seat the game offers. Once seated, use the wheel or boat lever as usual.

An **IED** replaces your sidearm. Draw it from your right hip. With controller aiming, touch the charge to the ground, a wall or a solid object and press the right trigger. You can press the side of the charge against the surface while pointing your hand along it. Pressing in open space tosses it. The left trigger switches between the charge and remote. With the remote in hand, press the right trigger to activate your placed charges.

With physical jam clearing active on a supported pistol or the Ithaca, tap the jammed gun with your open support hand or grip it with both hands and shake. Repeat until it clears. Each VR field note appears once for up to eight seconds. The mod remembers which notes you have seen across saves and restarts. If you remap **Cycle / swap weapon**, the swap lesson shows your chosen button. In safe houses you can draw from either shoulder, stow the gun and crouch as usual.

Point at a loose gun to see its name and the weapon it will replace. Press **Use** (A by default) to take it, or hold **Cycle / swap weapon**. With an empty hand, a quick squeeze on a nearby gun also takes it when **Grip interaction** is on. Hold the grip to carry the gun. Bring it to your chest to put it in its inventory slot, or release it away from your body to drop it. A launcher in the special slot replaces the flamethrower even while you are holding a primary shotgun. With grip interaction on, squeeze either empty hand when the use prompt appears on a door, save point or first-aid box.

**Driving**

| Control | Action |
|---|---|
| Right and left triggers | Accelerate and brake or reverse. |
| Either stick | Steer. With motion steering enabled, grip and turn the wheel or the quad's handlebars. |
| X | Exit the vehicle. |
| Y | Open the map. |
| B | Toggle headlights or change the scale of the open map. |
| Right stick click | Heal. |
| Right stick straight up / down, held 1 s | Next / previous radio track (see [Vehicle radio](#vehicle-radio)). |
| Right stick straight down twice, quickly | Radio on / off. |

The launcher's controls guide shows the handbrake and seat-change bindings for your steering layout.

With **VR Settings > Vehicles > Steer by gripping wheel** enabled, the latest turn of the physical wheel sets the steering target. Far Cry 2 controls how far the front tires turn at speed. The Datsun, Wrangler, Liberty, Rover, big truck and DLC utility truck also show the physical turn on the cockpit wheel.

On the Fortune's Pack quad, squeeze the grip at either end of the handlebars with the matching hand. Use one hand or both. To turn right, push the left grip forward or pull the right grip toward you. Reverse the motion for a left turn. Release both grips to stop steering by hand. Either stick can take over while you hold the bars. With direct steering enabled, the visible bars follow your hands up to 45° in either direction. The quad's seated view is 9 cm higher.

Turn on **VR Settings > Vehicles > Driver sidearm and speed hold** to use a sidearm in a car or on the quad. It starts off. Keep your steering hand on the bars and squeeze your weapon-hand grip at your hip to draw. Release the accelerator before pulling the trigger to fire. The game tries to hold your speed at the moment you drew. Brake to cancel speed hold and release the weapon grip to holster.

On the stock GOG and Steam campaigns, use **VR Settings > Gameplay modifiers > Outpost cooldown (4 hours)**. It defaults to off. Turn it on to delay guards returning to fully cleared, eligible roadside posts for four hours of active play. Mission-linked posts keep their original respawn behavior. The first load of a save with an active cooldown can take longer while the mod verifies the campaign files. The complete Buka v1.0 Russian text and voice pack is also recognized alongside the original archives. Unknown or incomplete campaign data keeps the original respawn behavior.

Other in-game options include **Vehicles > Driver sidearm and speed hold**, magnification and virtual gunstock preferences under **Sights and scopes**, and **Reloading > Manual crossbow reload**. Magnified scope lenses default to on. Physical crossbow reload follows the reload choice in play setup and can be changed separately. On supported installations, turn the driver sidearm on or off in VR and select **Apply changes**.

In **VR Settings > Vehicles**, **Vehicle speed boost** raises the gearing and speed limiter by 30% while you drive a wheeled vehicle. **Vehicle damage reduction** reduces ordinary incoming vehicle damage by one third. Both default to off. Use **Apply** to try either setting during the same drive.

**Keyboard:**

| Key | Action |
|---|---|
| F8 | Recenter |
| Home | Smooth turning speed |
| F9 | Stereo on/off |

### Remap a button

1. Open **VR Settings > Button mapping** in the notebook. Point at an action and squeeze the pointer trigger, or highlight the row and press A.
2. Release the control and centre the sticks. When **Press a button** appears, press the new button once. B works here too. An occupied button swaps the two assignments. If the selected action was Off, the old owner becomes Off.
3. Choose **Apply changes** to save in `bin/fc2vr.ini`. **Discard changes** restores the saved bindings. B leaves the page without saving.

While listening, squeeze the support grip to clear a row, or pull the pointer trigger again to cancel. Listening times out after ten seconds. The support trigger, both stick clicks and right-stick up/down are assignable. The pointer trigger, grips and pause stay reserved. Menu navigation, vehicle controls and physical gestures keep their own functions.

The same 15 actions are available on all layouts. A label starting with **Frame** on other controllers means that input needs the native Frame profile. On controllers with fewer buttons, check both rows after a swap so your most-used actions stay within reach.

The **Movement** and **Vehicles** pages include arm-swing sprint, steering range and the handbrake layout.

The supplied grips, sights and manual-reload poses are ready to play. The **Aiming dot** switch is under **Sights and scopes**.

## Building from source

To verify a controller change before release, run the packaged launcher through the Index and Quest 3 gameplay checks. [Controller compatibility replays](mod/tests/CONTROLLER_REPLAYS.md)

The build uses [llvm-mingw](https://github.com/mstorsjo/llvm-mingw) and runs on Linux or Windows (with MSYS2 or Git Bash).

```sh
# the mod (32-bit dinput8.dll proxy) and, with NGX set, the 64-bit DLSS helper
NOTEBOOK_ASSETS=/path/to/generated-notebook TC=/path/to/llvm-mingw/bin NGX=/path/to/ngx sh mod/build.sh

# Build the bundled Win32 loader from KhronosGroup/OpenXR-SDK release-1.1.53 on Windows.
python tools/build_openxr_loader.py /path/to/OpenXR-SDK launcher/payload/openxr_loader.dll
# Add the other six payload files to launcher/payload, pack them, then build.
python3 tools/pack_payload.py
TC=/path/to/llvm-mingw/bin sh launcher/build.sh
```

`NGX` points to a checkout of the [NVIDIA DLSS SDK](https://github.com/NVIDIA/DLSS/tree/v310.9.1) with its `include` and `lib` directories. It is not included here. Without `NGX`, only the mod DLL is built.

Generate the notebook headers using the [notebook build instructions](mod/assets/notebook/README.md).
Follow the [Jackal Fix VR build instructions](docs/JACKAL-FIX-VR.md) for the ASI and its matching INI.
Check all seven embedded files against the payload directory with the following command.

```sh
python3 tools/verify_launcher.py launcher/build/FarCry2VR-Launcher.exe --expected launcher/payload
```

**Source layout:**

| Path | Contents |
|---|---|
| `mod/src/main.cpp` | Engine hooks: stereo double render, eye cameras, culling, shadows, near pass, UI layers, settings |
| `mod/src/xr.cpp` | OpenXR session, swapchains and layers (projection, HUD/menu quads, scope, monocular ring) |
| `mod/src/controls.cpp` | Controllers → XInput gamepad, action-map tracking, gestures |
| `mod/src/arms.cpp` | Arms and weapons in the hands, holsters, machete, throwing, climbing, NPC grabbing, flashlight, monocular |
| `mod/src/dlss_*.cpp`, `mod/src/dlss_host/` | DLSS client (32-bit) and helper process (64-bit) |
| `mod/src/afw_fc2.cpp` | Alternate-frame warping (experimental, off by default) |
| `mod/src/gogmap.inc` | Steam → GOG address map (one DLL for both versions) |
| `launcher/` | ImGui launcher with an embedded, LZMA-compressed payload |

## Credits and license

Mod and launcher by **Braxus** and **[thefreemike](https://github.com/thefreemike31)**, developed with Claude (Anthropic).

Licensed under the **GNU GPL v3** (see `LICENSE`). Third-party components keep their own licenses; see `THIRD_PARTY_NOTICES.md`.

The DLSS helper program comes with an additional permission to link it with NVIDIA's DLSS SDK (see `LICENSE-NVIDIA-EXCEPTION.md`). NVIDIA's `nvngx_dlss.dll` is proprietary NVIDIA software, **not** covered by the GPL; it is redistributed only inside the releases, under the NVIDIA RTX SDKs License (copy: `docs/NVIDIA-RTX-SDKs-License.txt`).

This is an unofficial fan project, not affiliated with or endorsed by Ubisoft. Far Cry® is a trademark of Ubisoft Entertainment. No game files are included.

This product uses NVIDIA DLSS technology. NVIDIA and DLSS are trademarks of NVIDIA Corporation.

## Jackal Fix, nitro and GPS alerts

Jackal Fix is on by default. Switch the whole package off or back on under **Startup settings** in the launcher or **Options > VR Settings > Picture and capture** in game. In VR, select **Apply changes** and restart the game. While Jackal Fix is off, its **Options > Jackal Fix** page disappears and your settings are kept.

For the original VR sun shadow filter while keeping Jackal Fix enabled, follow the [shadow filter instructions](docs/JACKAL-FIX-VR.md#shadow-filtering-in-vr).

New installs use the original geometry and terrain draw distances. Updates keep your choices. To lower just those two settings, close the game and choose **Startup settings > Use lighter Jackal Fix settings** in the launcher.

Open **Options > Jackal Fix** for individual graphics and gameplay fixes, including optional volumetric fog and clouds. **Options > Nitro Boost** configures vehicle boosts. **Options > Enemy Alert Detection On GPS** shows pursuing vehicles and on-foot enemies on both GPS displays on Steam and GOG. Volumetrics, nitro and GPS alerts start off. See the [1.2.3 release notes](docs/RELEASE_NOTES_1.2.3.md) and the [Jackal Fix build guide](docs/JACKAL-FIX-VR.md).

Jackal Fix V2 is by Joshhhuaaa and TGP482, with contributions from Boggalog, scubrah, FoxAhead, ThirteenAG and miru. See the [third-party licenses](THIRD_PARTY_NOTICES.md).
