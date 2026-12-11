# Far Cry 2 VR 1.2

Left-handed controls, controller pointing in menus, eight VR optics and more responsive driving lead this update. These notes cover all changes since 1.1.5.3, including the vehicle radio released in 1.1.5.4.

## Updating

Close Far Cry 2, open your usual VR launcher and click **Update to 1.2**. Launcher 1.1.3 and newer can download the update directly. Your control settings, controller fits, weapon holds and radio files carry over. If you play both store editions, update each game folder. For a fresh install or an older launcher, download the standalone Windows launcher. [Download 1.2 for GOG and Steam](https://github.com/Braxusx/FarCry2VR/releases/download/v1.2/FarCry2VR-Launcher_1.2.exe)

## Hands, menus and movement

- Choose **Left** or **Right** for your weapon hand during first-time setup, or change it in **VR Settings > Hands and interaction**. Drawing, support grips, reloading, tools and holsters follow that choice. Walking and turning stay on their usual sticks. Existing controller fits remain associated with the physical hand.
- Point a controller at notebook and pause menu items, then press the trigger to select. The pointer is smoothed for small wrist movements and reaches the last row and quit confirmations. Stick navigation remains available. On stock options pages, either grip jumps to the footer buttons.
- The title prompt accepts supported Touch controller input while pointed away from the panel. This includes a fallback for the Quest 2 Touch profile.
- Smooth stick turning keeps its walking response while sprinting. Movement resumes after leaving a vehicle even if the stick was already held. Climbing release, empty-hand interaction and body-mounted equipment also received fixes.
- Hand smoothing starts at **100%** and can be increased to **200%**. Map and weapon transitions automatically use settled poses. Idle hands stay steady through tracking loss, while a moving hand can use a brief tracking estimate. Fresh tracking is required for interaction.

## Weapons, sights and reloads

- **Magnified scope lenses** are on by default. Supported optics are the M1903, Dragunov, AS50, DLC crossbow, AR-16, dart rifle, Carl Gustaf and MGL-140. The AR-16 uses a green dot. Raising the optic keeps the surrounding tree line stable, and the ordinary aiming dot clears the sight picture. Scope visibility and support-hand placement also work through safehouse transitions.
- **Sights and scopes** groups the aiming dot, lens, reticle and two-hand sight preferences. An optional **Sniper virtual gunstock** steadies supported sniper rifles. The Desert Eagle's VR aiming reference follows its iron sights.
- On GOG and Steam, the DLC crossbow supports a single visible bolt and a manual pull from the front of the rail. An interrupted pull preserves the round. The seated bolt follows the weapon, uses material from your installed DLC and stays aligned through quick movement. The weapon test menu includes the crossbow where available. Installations missing the required DLC assets retain native reloading.
- The Ithaca keeps its ammunition state when drawn and can be pumped after the first shot. The Carl Gustaf has a more reliable rear grip during reloading, a stable close-up view and proper cleanup of the carried round. The reloading page and play-style presets cover individual weapon classes.
- Weapon-specific recoil now moves the wrist and held model while keeping the view stable. Successive shots blend together. Support-hand transitions and flamethrower alignment have also been corrected.
- Mounted weapons have revised grip, pivot, firing feedback and camera behavior on vehicles and fixed emplacements. Wrist counters and held equipment track their corresponding hand.

## Vehicles and the radio

- Grip anywhere around the steering wheel with either hand. Steering responds directly to hand movement and the cockpit wheel follows on supported vehicles. The game's speed-dependent steering limits still apply.
- **Vehicles > Driver sidearm and speed hold** is optional and defaults to **off**. Draw while driving to use the firing trigger and hold your current forward speed. Your other hand can steer. Your regular reload preference applies in the driver's seat. Holstering returns normal pedal control. In-car field notes explain the controls. Drawing and stowing keep the seated camera and wheel grip stable.
- **Repair vehicles by hand** covers cars and the fan boat. Use the game's repair prompt to put the ratchet in your hand. Seat it, release, re-grip and use short strokes. The Rover socket sits over the engine. The boat uses the same gesture at the exposed stern engine. With manual repair off, use the game's button interaction. The scripted mission barge hatch keeps its native interaction.
- **Vehicle speed boost** and **Vehicle damage reduction** are independent and default to **off**. Boost raises wheeled-vehicle gearing and the speed limiter by 30% while driving. Damage reduction cuts ordinary incoming vehicle damage by one third.
- Braxus's **vehicle radio** plays your music from `bin\Radio`. Flick the right stick straight down twice for power, or hold it straight up or down for the next or previous track. Dashboard controls sit by the GPS. Liberation Radio announcements play between tracks, and the game soundtrack fades back when playback stops. The first eligible drive introduces the radio. Both radio preferences are in **VR Settings > Vehicles**. [Radio music guide](https://github.com/Braxusx/FarCry2VR/blob/v1.2/docs/RADIO_MUSIC_GUIDE.md)

## Campaign, capture and installation

- **Gameplay modifiers > Outpost cooldown (4 hours)** is optional on the verified stock GOG and Steam campaigns. Fully clearing an eligible roadside post gives it four hours of active play before guards can return. Mission-linked posts and unsupported installations retain the game's respawn behavior. The option defaults to **off**.
- **Picture and capture > Clean HUD** hides gameplay overlays and preserves your individual choices for later. **Remove buddy rescue filter** clears rescue visual effects while retaining the transport fade. Both default to **off**. **Freecam** is a separate, default-off option under **Launch cheats** in the desktop launcher.
- Install and Update prepare supported vehicle data and generate poses, reload props and sounds from your own game files. Custom archives take precedence. Uninstall restores the vehicle archives the launcher owns. The launcher also recovers its interface after a graphics-device reset.

Far Cry 2 VR is developed by **Braxus and thefreemike**. Thanks to **WunderbarVR** for gameplay and capture ideas that helped shape this update.
