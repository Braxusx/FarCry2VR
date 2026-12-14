# Far Cry 2: Jackal Fix
<img width="2000" height="877" alt="image (2)" src="https://github.com/user-attachments/assets/2d9357dc-5c84-432a-b452-7413448e9937" />

## Installation
The latest version of [Far Cry 2: Jackal Fix](https://github.com/TGP482/FC2JackalFix/releases) can be found in the Releases page.

### Game Setup
- After downloading Far Cry 2: Jackal Fix, extract the contents to your Far Cry 2 directory and overwrite all existing files when prompted.
- Jackal Fix Options can be adjusted in the in-game options menu while the game is running, or through the Settings overlay, which is opened with <kbd>F10</kbd> by default. They can also be adjusted inside `FC2JackalFix.ini` located in the `bin\Plugins` folder.
<img width="1920" height="1080" alt="Far Cry 2 Screenshot 2026 08 22 - 19 41 10 68" src="https://github.com/user-attachments/assets/a186c60a-e1f1-4c69-a694-2119ba6bd70e" />

> [!NOTE]
> Linux / Steam Deck will need the following command to launch the game:
```
WINEDLLOVERRIDES="dinput8=n,b" %command%
```



## Features

### Display
- **Display Type** - Allows you to change between Fullscreen, Borderless and Windowed modes.
- **FPS Limiter** - Caps the game's frame rate using the built-in engine limiter, either at your monitor's refresh rate automatically or at a value you pick.
- **Internal Resolution** - Added the option to change the internal resolution to a custom value, to allow for supersampling and downscaling.
- **Scaling Filter** - Sets the internal resolution scaling filter.
- **FPS Counter** - Shows the engine's built-in frame rate counter.

### Graphics
- **Improved Utilisation** - Improves GPU and CPU utilisation, increasing performance across the board.
<div align="center">
  <table>
    <tr>
      <td width="50%"><img style="width:100%" src="https://github.com/user-attachments/assets/aad65d76-2e53-43bd-b389-902ebd843700"></td>
      <td width="50%"><img style="width:100%" src="https://github.com/user-attachments/assets/eed3b612-2a68-42bb-83ec-4ad895dc37e4"></td>
    </tr>
    <tr>
      <td align="center">Improved Utilisation Off</td>
      <td align="center">Improved Utilisation On</td>
    </tr>
  </table>
</div>

- **Subpixel Morphological Antialiasing (SMAA)** - Enables SMAA to smooth jagged edges across the whole frame with a softer image. SMAA also smooths alpha-tested edges such as fences and foliage, and can be combined with MSAA.
- **Anisotropic Filtering** - Forces the selected anisotropic filtering level on all textures instead of using the game's inconsistent defaults.
- **Shadow Filtering** - Choose between Soft, the game's own shadow edges, or Sharp.
- **Rim Lighting** - Toggles the rim lighting glow on the edges of characters, mainly visible at night.
- **Sprint And Aim Blur** - Toggles the screen blur while sprinting and while aiming down sights.
- **Saturation** - Adjust the saturation levels from the game's 0.5 default, range: 0.0 - 1.0.
- **Console Gamma** - Restores the Xbox 360's darker gamma curve, making the image less washed out.
- **Volumetric Fog** - Adds volumetric height fog lit by the sun and moon, following the game's fog, weather and day and night cycle.
- **Volumetric Clouds** - Adds ray marched volumetric clouds.
<div align="center">
  <table>
    <tr>
      <td width="50%"><img style="width:100%" src="https://github.com/user-attachments/assets/2589b734-f14b-47ae-83fa-23828b967887"></td>
      <td width="50%"><img style="width:100%" src="https://github.com/user-attachments/assets/9da9cd49-67fa-4040-bfdc-41f464db5535"></td>
    </tr>
    <tr>
      <td align="center">Off</td>
      <td align="center">Volumetric Fog + Clouds On</td>
    </tr>
  </table>
</div>

### Beyond Ultra
- **Beyond Ultra Geometry** - Increases past the Ultra High geometry values: (0) default, (1) 2x, (2) 4x, (3) 6x, (4) max draw distance.
<div align="center">
  <table>
    <tr>
      <td width="50%"><img style="width:100%" src="https://github.com/user-attachments/assets/f235d786-f826-46a6-a2d2-6aa5cb4c88b1"></td>
      <td width="50%"><img style="width:100%" src="https://github.com/user-attachments/assets/995a1abf-d978-4b69-8f9e-75e8b640b155"></td>
    </tr>
    <tr>
      <td align="center">Default</td>
      <td align="center">Max</td>
    </tr>
  </table>
</div>

- **Beyond Ultra Shadows** - Increases past the Ultra High shadow values: (0) default, (1) max draw distance.
- **Beyond Ultra Shadow Resolution** - Increases the sun shadow resolution past Ultra High: 2048x2048 (Ultra High), 3072x3072 or 4096x4096.
- **Beyond Ultra Terrain** - Increases past the Ultra High terrain values: (0) default, (1) 2x, (2) 4x, (3) max draw distance.

### Gameplay
- **Mouse Speed Cap** - Toggles the engine's mouse movement speed limit.
- **Mouse Look Sensitivity** - Adjusts mouse look sensitivity beyond the in-game slider.
- **Sprint Turn Modifier** - Controls how much horizontal look speed is reduced while sprinting.
- **Aim Toggle** - Toggles aiming down sights with a tap instead of requiring the button to be held.
- **Sprint Toggle** - Toggles sprinting with a tap instead of requiring the button to be held.
- **Limited Saving** - Enables console-style saving by removing Save Game from the pause menu and disabling F5/F9 quick save/load.
- **Console Autosaves** - Displays the save box after mission completion, matching the console versions.
<img width="400" height="224" alt="ConsoleAutosave" src="https://github.com/user-attachments/assets/0be95623-8b88-4a51-b09b-c5683d450228" />

- **Blinking Items** - Toggles the flashing on weapons, ammo, health boxes, diamond cases, beds, and other interactables.
- **Hit Indicators** - Toggles the directional hit indicators.
- **Custom Binds** - Adds Inspect Weapon, Holster Weapon, Walk and Look Back binds to the Controls page. Hold reload to inspect, hold a weapon switch button to holster on controller.
- **HUD Fade Out** - Sets how many seconds the health, ammo and equipment counters stay up before fading out, or keeps them always visible, or always hidden.
- **HUD Offsets** - Places the HUD at the Xbox 360 positions (Console) or the original PC positions (PC).

### Field of View
- **Field of View** - Adjusts the base gameplay field of view.
- **Viewmodel Field of View** - Adjusts the first-person weapon and arms field of view.
- **Ironsight Field of View** - Adjusts the field of view while aiming down sights without affecting magnified scopes.
- **Vehicle Field of View** - Adjusts the field of view while driving vehicles.

### Controller
- **Controller** - Controller with SDL3 support and additional features.
- **Controller Look Sensitivity** - Adjusts controller look sensitivity beyond the in-game slider.
- **Aim Assist** - Enables or disables controller aim assist.
- **Vibration** - Restores controller vibration support, with its strength adjustable from 0% to 200%.
- **Prompts** - Restored Xbox 360 button prompts.

### Jackal Fixes
- Fixed an issue where jump height was reduced at high FPS.
- Fixed an issue where NPCs would bounce at high FPS without disabling rigid characters.
- Fixed an issue where sound effects stuttered or went silent at high FPS.
- Fixed an issue where the diamond counter rolled up faster at high FPS.
- Fixed an issue where ragdolls moved at 30 FPS and looked jittery at high FPS, ragdolls are now interpolated so they move smoothly while keeping the original physics.
- Fixed an issue where character's hair, glasses and water rendered over certain smoke, dust and other 2D effects.
- Fixed an issue where road textures would break when increasing the LodScale config.
- Fixed an issue where foliage flickered in and out of existence at higher geometry draw distances.
- Fixed an issue where grass was shorter and missing its seed heads in DX10.
- Fixed an issue where sun shadows had a harsh cut off between shadow cascades, the edge of each cascade now blends smoothly into the next.
- Fixed various HUD and menu UI elements being stretched in widescreen and ultrawide, in addition to restoring console HUD offsets.
<div align="center">
  <table>
    <tr>
      <td width="50%"><img style="width:100%" src="https://github.com/user-attachments/assets/02534c2b-4d37-4821-be98-a760605a6907"></td>
      <td width="50%"><img style="width:100%" src="https://github.com/user-attachments/assets/a4c76b3e-8e56-40ad-8390-f4d5a96ab1e5"></td>
    </tr>
    <tr>
      <td align="center">Before</td>
      <td align="center">After</td>
    </tr>
  </table>
</div>

- Fixed an issue where leaving a mounted weapon stayed on E instead of following the rebound interact key.
- Fixed an issue where the "press any key to bind it" prompt had no way out, escape now closes the prompt.
- Fixed an issue where the game could crash when changing the resolution at the main menu.
- Fixed an issue where alt tabbing out of exclusive fullscreen returned to the game windowed and at a lower resolution.
- Fixed an issue where borderless did not fill the screen at resolutions below the desktop, shrinking the window into the top left corner.
### Community Fixes
- Fixed an issue with hang gliders falling out of the sky when shot.
- Fixed an issue gliders bouncing on water.
- Fixed an issue with bug truck sounds being silent.
- Fixed an issue with the MAC-10 not being heard by enemies while shooting.
- Fixed an issue with player not walking slower when using ironsights with the M79.
- Fixed an issue where the GPS was misaligned in vehicles.
- Fixed an issue with assassination targets having the same vision as snipers, allowing them to see you further than regular enemies.
- Fixed an issue where small scattered objects and vegetation would draw without casting a shadow.
- Fixed an issue where road textures broke up at higher geometry LOD scales.
- Fixed an issue where the DLC ATV and Utility Truck only ever spawned in one colour, while their multiplayer counterparts came in the full range.
- Fixed a case where the player could no longer save their game after completing certain missions.
- Fixed an issue where buddies were not considered missing if the player helped Father Maliya at the church.
- Fixed an issue with tape 9 repeating. 
### Content Unlocks
- **Predecessor Tapes Unlock** - Unlocks the seven Predecessor Tape missions, which were originally bonus content available through Ubisoft's servers.
- **Machetes Unlock** - Unlocks the Primitive and Homemade machete skins, which were originally bonus content available through Ubisoft's servers.

### General
- **Skip Intros** - Skips the Ubisoft, Dunia, and rating screens.
- **Skip Title Screen** - Skips the "Press any key" title screen and boots straight to the main menu.
- **Skip Tutorials** - Skips tutorial messages: (0) default, (1) the pop-ups that interrupt gameplay, (2) also the floating on-screen hints
- **CPU Affinity** - Limits the game to the first logical processor (may improve performance on systems with many CPU cores).
- **High Precision Timer** - Forces 1ms timer resolution in Window, so the loading screen reaches the proper 30 FPS.
- **Skip System Detection** - Skips redundant hardware detection, making game startup up much faster.
- **Large Address Aware** - Patches the executable to increase the memory limit from 2 GB to 4 GB (may improve stability).
- **Pause On Focus Loss** - Pauses the game and its sound while the window is in the background or minimized.
 
### Debug
- **Debug Options** - Apply these to FC2JackalFix.ini beneath the [Debug] section:
```
[Debug]
Invincibility = 0
InfiniteAmmo = 0
UnlockAllWeapons = 0
Diamonds = 0
Noclip = 0
NoclipKey = F1
Freecam = 0
FreecamKey = F2
CaptureKey = F3
```

### Credits
- [Boggalog](https://www.nexusmods.com/profile/Boggalog) - Various fixes and [An Almost Complete Guide to Far Cry 2 Modding](https://www.nexusmods.com/farcry2/mods/299)
- [scubrah](https://www.nexusmods.com/profile/scubrah) - Various fixes
- [ThirteenAG](https://github.com/ThirteenAG) - [Ultimate ASI Loader](https://github.com/ThirteenAG/Ultimate-ASI-Loader)
- [FoxAhead](https://github.com/FoxAhead) - Various [Far Cry 2 Multi Fixer](https://github.com/FoxAhead/Far-Cry-2-Multi-Fixer) improvements
