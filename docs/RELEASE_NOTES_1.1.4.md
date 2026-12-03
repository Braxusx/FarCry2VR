# Far Cry 2 VR 1.1.4

December 3, 2026 · Braxus and thefreemike

## New in 1.1.4

- **Two-handed accuracy.** Supporting a gun with your other hand now uses Far Cry 2's own aimed spread, standing or crouching. Your weapon and sights stay visible. One-handed shooting keeps its usual spread. We checked both the pistol and the AK-47 in the headset.
- **Phone calls.** Answering the phone with empty hands could put it away while the other person was still talking. The game now controls when the call ends, and your wrist rests naturally while you hold the phone to your ear.
- **Game and recording compatibility.** The launcher recognizes compatible 32-bit game installations with different storefront layouts or timestamps. If a modified game archive is missing an optional asset, the launcher installs what it can and tells you which feature it skipped. You can now enable **Desktop mirror** for recording or **Launch the original FarCry2.exe** for tools that expect that process name. A missing or incompatible optional OpenXR layer can now be skipped at startup while compatible layers, including capture tools, stay active.

## Three quiet hotfixes included here

| Version | What changed |
| --- | --- |
| 1.1.3.1 | If the DLSS or DLAA helper stops responding, the game falls back to regular VR rendering for that session. Your saved graphics setting returns on the next launch. |
| 1.1.3.2 | Fixed a case where the headset showed gameplay on a small flat screen even though OpenXR had valid views for both eyes. |
| 1.1.3.3 | Fixed a regression that could leave both in-game hands frozen while the controllers were tracking. |

## Catching up from 1.1

- **1.1.3 — First safe house.** The starter-car repair no longer crashes on Steam or GOG, and the mission waits until the smoke and hissing clear before calling. Grip gives wall medkits, save points and table weapons priority over the surface behind them. You can carry a loose weapon from where you touched it and bring it to your chest to stow it. Looking at the table takes less work, and the opening prompts are smaller and farther away.
- **1.1.3 — Controls and HUD.** Both mortar shell types load smoothly, and the next round can fire while the last is still in flight. Mounted guns accept thumbstick turning. Climbing checks the player's path near walls and ledges. The stock grenade counter follows your HUD setting. This release also added optional **No Gun Jam**, a Quest Touch alignment override, a two-button recenter on non-Meta controllers, and one-click launcher updates. [Full 1.1.3 notes](https://github.com/Braxusx/FarCry2VR/releases/tag/v1.1.3)
- **1.1.2 — Driving and climbing.** Reduced the rendering cost of driving into Pala, improved handholds on walls, rocks and rails, and made vehicle doors easier to reach while keeping the hood available for repairs. [Full 1.1.2 notes](https://github.com/Braxusx/FarCry2VR/releases/tag/v1.1.2)
- **1.1.1 — Dealer and objectives.** Controllers can browse the dealer catalogue, review the cart and confirm mission choices. Opening hints explain the notebook, map, repair and phone sequence. This update also improved wrist HUD messages, physical mortar handling, and recovery from delayed stereo frames. [Full 1.1.1 notes](https://github.com/Braxusx/FarCry2VR/releases/tag/v1.1.1)

## How to update

Close Far Cry 2. If you have launcher **1.1.3 or newer**, open your usual shortcut and click **Update to 1.1.4**. It updates the selected game and reopens as **1.1.4**. Your settings and saved weapon adjustments carry over. If you play both Steam and GOG, update each game folder.

For a first install or an older launcher, download the new launcher once and select your game folder. [Download Far Cry 2 VR 1.1.4](https://github.com/Braxusx/FarCry2VR/releases/download/v1.1.4/FarCry2VR-Launcher_1.1.4.exe)

Thank you for the saves, logs and especially the time you spent replaying that first safe house. Several of these fixes started with someone noticing exactly when a hand froze, a call cut off or a pickup grabbed the table. We really appreciate it.
