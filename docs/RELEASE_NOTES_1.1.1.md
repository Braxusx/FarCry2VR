# Far Cry 2 VR 1.1.1

December 1, 2026 · Steam and GOG

This update brings controller navigation to the dealer's computer, explains the opening safe-house objectives in VR, and fixes the manual mortar reload. The same launcher supports both editions of Far Cry 2 1.03. [Download the 1.1.1 launcher](https://github.com/Braxusx/FarCry2VR/releases/download/v1.1.1/FarCry2VR-Launcher_1.1.1.exe)

## The dealer and mission choices

- Face the dealer's computer and press **Use** (**A** by default). At the catalogue, move the **left stick up or down** to browse and **left or right** to change category. **A** adds or removes the highlighted item.
- **Click the left stick** to review your cart. In Checkout, **X** toggles an item, **A** buys the checked items and **B** goes back. Backing out of the catalogue cancels the order. Opening the terminal or holding the checkout shortcut across a page change cannot spend your diamonds.
- A button guide appears beneath the catalogue and changes when you reach Checkout. It supports all ten stock menu languages. Press **A** to dismiss the dealer's first-visit message.
- When a mission asks whether to replace your current objective, move the **left stick** to your choice and press **A**. **B** cancels even with **Accept** highlighted.

## The first safe house

- Campaign hints and the **Objective Updated** banner are easier to read with the wrist and map HUD. VR field notes give the game's instructions priority.
- The English opening prompts now explain the repair, notebook, paper map and phone steps. After repairing the starter car, finish the map lesson and answer the phone to unlock the car. Other game languages receive the improved layout with their original mission text.
- A one-time **Doors and objects** lesson shows how to use either empty grip when **Empty grip interacts** and VR tutorial cards are enabled. The pickup hints show your configured **Use** button when grip interaction is off.

## Mortar and hand controls

- Grabbing a shell from the left shoulder works while its in-game model is still loading. A brief tracking interruption preserves the shell you're holding. A longer interruption lets you make a fresh grab without spending ammo.
- With the mortar planted and a shell in your hand, tap **Y** to change its type in manual mode. The **Reload** binding (**B** by default) also changes shells. The paper map becomes available again when you lift or stow the mortar. Manual and button reloads each have a short field note.
- The right glove, forearm and wrist ammo display stay on the planted handle while the other hand loads. The launcher generates the updated pose from your installed game files.
- Holsters, the map and hand reloads work with world-object grabbing turned off. During a reload, an occupied hand follows the controller even with free-hand tracking or arm IK disabled. Chest holsters also respect your holster vibration switch and strength.

## Rendering and launcher fixes

- DLSS calibrates depth once it identifies the game's depth target, avoiding repeated readbacks during the opening frames. The optional alternate-frame DLAA path keeps a separate character-motion history for each eye.
- Stereo and HUD layers recover from a delayed OpenXR image or Direct3D texture handoff. A scope-layer allocation failure can retain the working reticle.
- The launcher keeps Steam and GOG shortcuts separate. Repeated graphics repairs preserve the first video backup, and upgrades protect edited poses, existing proxy DLLs and third-party OpenXR loaders.
- First-run setup can continue with current settings if Windows blocks saving. Settings updates support UTF-16 configuration files, and the launcher reports a failed save. The controls guide reflects the active machete controls, and graphics reset selects the factory DLSS preset J.

## Updating from 1.1

Close Far Cry 2, open **FarCry2VR-Launcher_1.1.1.exe**, select the game folder and choose **Reinstall / update**. Use **Install VR mod** for a fresh copy. If you play both editions, update each folder once. Your settings and personal weapon adjustments carry over. The 1.1 factory gameplay settings and calibrations still apply.

For the earlier Pala, DLSS, play-style and physical-interaction update, see the [1.1 release notes](RELEASE_NOTES_1.1.md).
