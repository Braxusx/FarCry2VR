# Far Cry 2 VR 1.2.6

This update adds prone movement, hands-on fan boat steering, a working wristwatch, a second map style and startup repair for the 32-bit ReShade OpenXR conflict. One launcher supports both Steam and GOG.

## Install or update

Close the game, run **FarCry2VR-Launcher_1.2.6.exe**, select the correct game folder in **Overview**, then choose **Install / Update**. Repeat for the other folder if you use both editions. Start your headset software and choose **Play**. Use DirectX 10 for VR.

In the game notebook, open **Options → Controls Guide**. Move the left stick left or right to browse, press **A** for the next page and **B** to return. The controls below use the default right-handed Quest layout. **VR Settings** is under **Options**.

## Movement, stealth and recovery

- **Go prone.** Enable **VR Settings → Comfort → Going Prone**. Push the right stick down and return it to center between presses. Starting from standing, each press cycles through crouching, prone, crouching and standing. Crawl with the left stick. Your body, map and holstered gear hide while prone so they stay out of view. You can still draw from the usual locations.
- **Hide your body in other stances.** Turn on **VR Settings → Comfort → Hide Body**. Leave this off if you want your body to reappear when you rise.
- **Move quietly.** Going prone reduces visibility to enemies. Quiet takedowns with the machete or supported weapons are less likely to alert nearby enemies who did not see the attack. These changes apply automatically.
- **Recover after a rollover.** Face forward, squeeze both grips and hold the left stick click for one second to reset your view, body orientation and standing height. **F8** also recenters the view. Taking a vehicle or boat seat now recenters automatically without a notification.

## Machete

Equip the machete and swing fast enough to hear the swoosh. Sweep across the stalks of cuttable plants. The reduced bending radius lets you get closer, and one swing can cut multiple stalks. Aim for thinner portions of thick plants. Some vegetation cannot be cut.

Strike breakable boards, crates and boxes with the blade. Slow contact still uses weapon collision, while a committed swing is less likely to push an object away before the blade reaches it. No menu setting is needed.

## Fan boats and Nitro Boost

- **Steer a fan boat.** Sit in the driver's seat, release the left grip, then squeeze and hold it to take the rudder stick. Move your hand forward and back to steer. Release the grip to let go. Use **X** to leave the seat. The new grip pose, arm alignment and direct steering are automatic.
- **Enable boost.** Open **Options → Nitro Boost**. Turn on **Land vehicle Nitro**, **Fan boat Nitro**, or both. Each has its own speed and duration settings. Fan boat speed ranges from +10% to +100% and duration from 5 to 30 seconds. The defaults are +50% and 10 seconds. The boat setting applies only to fan boats.
- **Trigger boost.** By default, hold the left stick down for one second. Under **Left stick activation**, you can instead choose two up or two down flicks within 1.2 seconds. Return to center between flicks. The land vehicle lift lasts about one second. Fan boats hold the lift through the boost. Both target about five degrees and settle back automatically.

## Wristwatch, map and GPS

- **Wait with the wristwatch.** Under **Options → Mods**, enable **Wristwatch** and select **Watch On Top** or **Watch On Bottom**. Free your right hand, hold the right grip near the watch on your left wrist and turn clockwise. Each step adds five minutes. Release and grip again to add more time, up to 12 game hours. Press **A** to wait.
- **Change the paper map.** Enable **Options → Mods → Map Alternative**. Press **Y** to open or close the map and **B** to change scale. Sharper district and sector artwork loads in the background. Your marker and compass stay available.
- **See enemy alerts.** Turn on **Options → Enemy Alert Detection On GPS → Enemy alert detection**. Green gun icons mean unaware, yellow means investigating and red means targeting you. Red car and boat icons identify pursuing vehicles on both handheld and vehicle GPS displays. The handheld display and icons now follow player heading as you look around.

## Radio, weapon alignment and cheats

- **Radio after exit.** Enable **VR Settings → Vehicles → Radio after exit**. In the driver's seat, holster your sidearm and flick the right stick down twice to toggle the radio. Hold it up for one second for the next track or down for the previous one. With the radio playing, press **X** to get out. Sound comes from the vehicle, fades with distance and stops if the vehicle is destroyed.
- **Weapon alignment.** Hold a gun on foot, close the map and press **F1**. Use the left stick or arrow keys to select the gun angle or reticle. Press **A** or **Enter** to edit, adjust with the right stick, then press **A** or **Enter** again to save. **B** cancels and **F1** closes the menu.
- **Single-player cheats.** The launcher's **Launch cheats** page and **VR Settings → Gameplay modifiers** share God Mode, Unlimited Ammo, No Gun Jam, Unlock All Weapons and Unlimited Diamonds. Keep Jackal Fix enabled for live changes. Unlocked weapons become available for purchase. Unlimited Diamonds refills the wallet to 99 without lowering a larger balance. Freecam has been removed from the launcher.

## Startup repair and compatibility

- If the startup check finds a repairable problem, select **FIX**, wait for confirmation, then launch again. Direct starts can close automatically to finish repairs. On a first run, let the game create its profile and exit normally if prompted.
- If the check detects ReShade's 32-bit OpenXR add-on, **FIX** disables that layer for Far Cry 2 VR only. Other games and the Windows registry are unchanged. This protection also works when starting directly from Steam or GOG.
- After a crash or interrupted OpenXR start, review the checked add-ons. **FIX** disables the checked entries. Uncheck any you want to keep, or choose **Keep them on** to retain all of them until another crash. The list identifies possible causes. If an add-on has no per-game switch, the prompt explains the manual option.
- To undo saved choices, use **Startup settings → Re-enable OpenXR add-ons** in the launcher. Known conflicts will be checked again. **Save logs** includes the layer list and saved choices if you need support.

## Other fixes

- Corrected road distortion at ground level and improved movement recovery after standing up, opening doors and leaving vehicles.
- Improved seated torso and elbow alignment, crossbow bolt visibility and ammunition handling.
- Fixed stretched arms during safehouse sleep and restored tracking afterward.
- Added startup hardware detection caching, precompiled equipment shaders and a 120 FPS loading-screen limit on supported builds. Gameplay still follows headset refresh.
- Retained the 1.2.5 sky and weather options. Sky Overhaul is separate.
