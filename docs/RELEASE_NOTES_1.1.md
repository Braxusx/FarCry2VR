# Far Cry 2 VR 1.1

Original mod by Braxus, updates by thefreemike. These notes cover changes since the public [1.0.4 release](https://github.com/Braxusx/FarCry2VR/releases/tag/v1.0.4).

## Installation and upgrades

- One Windows launcher supports Steam and GOG 1.03. Choose the game folder and select **Install**. If you own both editions, repeat for the second folder.
- Fresh installs include the immersive gameplay profile, 51 grip, offset, axis and map calibration entries, and five sight calibrations. Upgrades add missing entries and preserve existing settings and poses.
- The supplied calibrations are ready to play. Draw a gun and open **Options > VR Settings > Weapons > Weapon alignment** to adjust its gun and dot angles. **Adjust while aiming** gives you a live view with the controllers. B closes the live editor and keeps the magazine in the gun. A fresh press of your reload button starts a reload. The **Aiming dot** HUD setting follows the drawn firearm even when the original screen crosshair is hidden.
- Install and Repair automatically build all 18 hand-pose, prop and sound files from your own GOG or Steam installation. Repair recreates missing or damaged files. Uninstall restores pre-existing files that the launcher replaced and keeps later player edits.
- If you edit a generated file that already had a backup, you can uninstall and reinstall again. The launcher keeps each earlier version in a numbered backup as needed.
- Use DirectX 10 and an active 32-bit OpenXR runtime. Open **Options > VR Settings** in the game for live settings. Resolution, DLSS quality and startup patches are in the desktop launcher.

## First-time VR setup

On first launch, including an upgrade from 1.0.4, the title notebook offers two starting points. **Immersive** starts with body holsters, manual reloads and physical interactions. **Classic** starts with sticky weapons, click-to-cycle, button reloads and stick steering. Select a style with **A** to preview it. On the opening page, **B** keeps your current settings.

| Page | Choices |
|---|---|
| Weapons and hands | Draw by cycling, using sticky holsters or holding the grip. Choose button or hand reloads, how to clear jams, button or grip interaction, and trigger or swing attacks with the machete. |
| Movement and comfort | Choose seated or standing play, smooth or snap turning, thumbstick or wheel steering, grip climbing, arm-swing sprinting and how to view scripted scenes. |

Move the left stick up or down to choose a row and left or right to change its value. **B** takes you back with your edits still in preview. **Save and finish** applies your choices. For example, Classic can use hand reloads while keeping button controls for everything else. Immersive can use thumbstick steering and keep physical reloads, repair and climbing.

Seated play brings hip holsters closer. Standing enables room-scale walking. Both body holster choices enable the chest throwable grab. To revisit setup, open **Options > VR Settings > Play style setup**. Individual settings and weapon calibrations are available in the same notebook.

## Frame rate and body motion

- Pala's buildings can now hide geometry occluded from both eyes. Thin gaps and objects visible to either eye remain eligible to draw.
- Identical visibility queries can be reused between eyes. Ordinary gameplay, the paper map and the lowered monocular use the optimized stereo path. Raising the optic still engages the game's zoom view.
- General rendering work can use additional workers while physics keeps its single-worker correction for bouncing characters.
- Revised the engine timing handoff and reduced diagnostic and loading work on the frame path. Repeated camera updates use the body pose associated with the queued scene.
- Arms, weapons, the map and the monocular follow the tracked view between simulation updates. This addresses the case where the world looked smooth at 90 Hz while the arms stepped sideways during a physical turn or stick movement.
- Camera recoil, animated shoulders and weapon transitions receive separate handling. A supporting hand keeps its contact on the weapon while the player turns.
- On one native-rendering Quest 3 walk, the GOG recorder measured 89.92 app FPS over the 40-metre entrance to Pala. The player saw a low of 89 going in and back. Steam's captured 36 metres averaged 87.79, with 89.86 over the final five seconds after warm-up. Both used 3090 × 3600 per eye. These measurements describe this route and setup.

## NVIDIA DLSS and DLAA

- Animated characters supply per-eye motion from their previous and current skeletal poses. A moving arm or leg can carry different motion from the torso or the buildings behind it.
- The motion pass follows the material and alpha test used by the game. The final depth check rejects a character's vector where another object has covered it.
- Newly visible characters, changes of mesh and invalid previous projections favor current image detail. Fast limb movement also reduces the contribution of old detail.
- Pala's binocular occlusion works with DLSS and DLAA. Choose the upscaling quality in the launcher and restart the game after changing the startup renderer. DLAA uses native input resolution.
- On an RTX 5070 Ti with DLSS Quality, the previous GOG build averaged 64.9 app FPS in a settled ten-second sample just inside Pala. Replaying the same timed walk and heading, 1.1 averaged 89.9 there on GOG and Steam. Separate simulator runs that approached and watched characters inside town ranged from 86.1–90.2 on GOG and 81.4–87.2 on Steam. In a headset check with DLSS Quality, moving NPCs looked correct in Pala. Headset, traffic and camera direction affect frame rate.
- Alternate-eye warping is a separate experimental option. Standard stereo and the Pala headset measurements above use two engine-rendered eyes.

## HUD, map and monocular

- **Status display** defaults to **Wrist and map**. The weapon counters show clip and reserve ammo, a held grenade or Molotov shows its count, and the map carries health, syrettes and time.
- Choose **Original floating HUD** in the launcher, or **Original floating** in **Options > VR Settings > HUD and notebook**, to restore the game's screen counters. The individual wrist and map settings stay saved when switching modes.
- With **Wrist and map**, a short pulse at the edge of each eye shows where a hit came from. Front and rear hits light the upper and lower edges respectively. The cue follows the attacker's bearing as you turn. Damage without a known direction gives a softer pulse around the edges. **Hide damage feedback** in **VR Settings > HUD and notebook** mutes either HUD mode.
- Wrist and map hides the original ammo widget on draw and the floating health bar and syrettes when you take damage. Warnings, objectives, subtitles and story prompts retain their own visibility.
- Both wrist counters use each eye’s scene depth. A hand, gun or held throwable can cover the digits as the wrist turns.
- The paper map retains its own calibrated angle. The GPS screen has world occlusion and map zoom uses the native controls.
- To use the monocular, open the map, extend the right hand clear of a holster and squeeze the grip. Bring the optic to the eye and use the trigger to tag. Lower it to look around at normal scale.
- The free left hand now has its own wrist alignment and relaxed fingers while the right holds the monocular. Hold mode returns to the map on release. Sticky mode uses a second squeeze.
- Each VR field note appears once for up to eight seconds. The mod remembers it across saves, control changes and restarts. Cards can be switched off in the notebook.

## Holsters and throwables

- When your hand passes slightly into a trunk, the IED checks for the near face of the bark. Place it against a solid part of the trunk.
- Fresh installs use Hold to grab and separate shoulders. Choose Sticky for a weapon that stays in hand, or combine Sticky with Classic cycling to select a weapon by button. The first field note points to **VR Settings > Weapons** and follows the current selection. Adjust body-relative reach, hip depth and haptic feedback to suit your build.
- Sticky grip retains a drawn weapon after a squeeze. Hold grip draws on a deliberate grab and puts the weapon away on release.
- The holster owner now reconciles automatic equip requests during save loading, leaving a seat, leaving a turret and returning to land. With VR holstering enabled, both grip modes return empty-handed. A deliberate holster grab or weapon selection brings the gun and its appropriate lesson back.
- Holstered weapons use their body sockets with normal occlusion. An unwanted draw can be hidden before the native equip animation has finished.
- The stowed grenade or Molotov and the reload pouch attach to the chest of the animated player model. Both sit just clear of the vest. Looking down or sideways keeps them on the same spots on the vest, including after a recenter. A saved pouch adjustment still applies.
- A native inventory refresh during a grip now keeps the grenade or Molotov in your hand and its count on your wrist. A long frame keeps the item in your hand and clears the old motion samples before the next throw. Throw direction and velocity follow the tracked hand. The game owns the inventory, ammunition and actual release. Traditional button throwing and the arc preview remain available.

## Reloads and weapon handling

- The IED uses the secondary slot at your right hip in the default holster layout. With controller aiming, press the charge against a solid surface and squeeze the right trigger. It fits to the surface angle, including sideways contact with an object or contact with the ground. Your hands and nearby scenery occlude the charge. Pressing the trigger in open space tosses it. The left trigger switches between charge and remote. When the remote appears, press the right trigger to activate the charges you placed. The **IED and remote** field note explains both controls.
- To take or exchange a loose weapon, point the right controller or the held gun at it and hold **Cycle / swap weapon** (right stick click, 0.4 seconds by default). In Sticky mode, a short click cycles your drawn weapon, even with a pickup in view. The preview names the pickup and the gun it will replace in the native inventory slot, including when you are holding a different gun. The one-time swap lesson shows your binding. A missed swap leaves nearby doors alone. Either empty grip can use doors with grip interaction enabled. With Grab to climb enabled, a grip at the selected door opens it. A hand against a nearby climbable face takes a hold, and a hand already climbing keeps its grip through the next reach. You can enter a safe house empty-handed, draw or stow your own gun and crouch to reach a floor pickup.
- The **Clear a jam** lesson explains the physical gestures on supported pistols and the Ithaca. Tap with your open support hand or grip the gun with both hands and shake. Repeat until the jam clears.
- The machete sits 12.5 degrees farther left in the controller-following grip.
- Pistol magazine removal, pouch pickup, insertion and charging have distinct contacts. The off hand blends into the magazine grip and back to its supporting hold.
- Two-handed pistol alignment follows the support palm. Released support hands settle back to their own calibrated pose.
- Shotguns accept individual shells from the pouch. Separate Ithaca and SPAS-12 pump settings cover their different actions, including spent-shell and pump feedback.
- Manual rifle and SMG handling includes magazine removal and seating, charging and recovery from a partially completed reload. Supported manual rifle reloads are on by default.
- Native inventory accounts for clip and reserve transfers. Interrupted transfers, tracking gaps and weapon switches have explicit recovery paths.
- The M1903 has a bolt cycle. Scoped weapons retain sight alignment through entering and leaving the optic.
- The M79 and Carl G use their opening and closing actions and accept a separate round. The RPG has its own loading path. Special rounds follow the off hand from the pouch to the weapon.
- The manual mortar path covers planting the base, aiming, selecting and placing a shell, and sending the native shot along the previewed direction. Shell orientation is consistent between types.
- The PKM and M249 have an ammo-box and belt sequence. The MGL-140 and flare gun have separate ammo handling.
- The ammo pouch can be repositioned. Charging input and physical jam clearing are distinct from firing or accidentally grabbing another item. The launcher supplies the matching hand poses and separate props during installation.

## Movement, driving and interaction

- Room-scale movement follows the neck pivot. At a wall, a diagonal step can continue along a clear direction. The camera uses the position the game's collision system actually accepted.
- By default, physical body turning brings the torso and holsters around with the player. Looking down retains neck freedom. Head-relative stick input follows the applied body heading.
- Optional arm-swing sprint returns to walking when the arms stop, even with the movement stick still held forward.
- Swimming has tracked hand poses and explicit surface and shoreline transitions. Returning to land restores on-foot controls.
- Optional steering has adjustable wheel range and direct response. Grip changes preserve the wheel through short tracking interruptions. The handbrake layout is configurable.
- Boats give steering and throttle separate hand roles. The free hand retains its wrist and forearm pose while the other hand operates the lever.
- Turret entry and exit follow the current seat position and heading. The camera eases into the live view while native mounting and dismounting continue.
- Physical vehicle repair covers reaching a supported hood and working the ratchet on the engine. Damage, eligibility, completion events and tool sounds use the game's vehicle. Both editions install the grip pose and ratchet automatically.
- Native contacts remain authoritative for pickups, stashing and interaction. Quest controller alignment, grip reach and hand contact received separate calibration.

## Notebook and launcher

- Twelve native notebook pages include comfort, hands and interaction, HUD, shadows, button mapping and help, movement, vehicles, weapons, picture and gameplay.
- Players can remap controls and review the button guide in VR. Most gameplay changes apply in the current session.
- Shadow settings include distance and coverage controls. Shared rendering work respects both eyes' visibility.
- Picture settings expose the colour filter, character rim lighting, grass stability while turning and the desktop mirror.
- Optional gameplay settings cover timed malaria attacks, unlimited pills and protection for the dune buggy, hang glider and ATV. Fresh installs retain the game's malaria and vehicle damage rules.
- SteamVR users can open the pause menu by pressing A and X together. Single presses still use their mapped actions.
- The launcher identifies this version as **1.1** and credits **Braxus and thefreemike** together.
- Game and DLSS diagnostic logs, profiling, the developer console and freeze dumps are off on fresh installs. For a support report, turn on **Startup settings > Record diagnostic logs**, apply it, reproduce the issue, then use **Help & about > Collect logs**.
