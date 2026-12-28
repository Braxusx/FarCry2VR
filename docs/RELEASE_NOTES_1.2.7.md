# Far Cry 2 VR 1.2.7

This update is about getting into VR without trouble. One click installs, repairs and starts the game, and most of what players had to set by hand is now done for them. It also fixes the short radio pause when getting into a vehicle. One launcher supports both Steam and GOG.

## Install or update

1. Close the game and run **FarCry2VR-Launcher_1.2.7.exe**.
2. Connect your headset to your PC (Virtual Desktop, SteamVR or Meta Quest Link).
3. Click the big orange button. It installs or updates the mod, and the game then starts by itself.

If you use both the Steam and the GOG version, select the other folder on the **Overview** page and click the button once more. Your settings and save games are kept.

## New launcher button

- The button is now large and sits right under the picture. It says what it will do: **INSTALL AND PLAY**, **UPDATE AND PLAY**, **FIX AND PLAY** or **PLAY**.
- If something needs fixing, one message lists it in plain words. Click **Fix and play** and the game starts by itself. You never have to press Play a second time.
- Missing or damaged mod files are noticed and put back, including the DLSS and Jackal Fix files.
- **Install without playing**, **Reinstall** and **Uninstall** are further down on the same page.

## No more game settings to change

- The mod now sets **DirectX 10**, **anti-aliasing off** and **V-Sync off** at every start. It doesn't matter what the game's own options say, and your settings file is not touched.
- This also works the very first time the game is started. You no longer have to start it once, save the video settings and quit.
- If Steam asks for DirectX 9 or DirectX 10, either choice works.

## Starting from Steam or GOG

- The same check runs here. After a fix, the game carries on in the same start.
- If the store starts FarCry2.exe, which can only use 2 GB of memory, the game goes on in FarCry2VR.exe by itself. That is the same game with 4 GB. (To switch this off, set `UseVrExe=0` in fc2vr.ini. Ubisoft Connect is left as it was.)

## Clear messages

- **Waiting for your headset:** if the headset isn't connected yet, a message says what to do. It closes by itself when VR starts, and the game doesn't have to be restarted.
- **No VR software found:** step-by-step help for Virtual Desktop, SteamVR and Meta Quest Link, with a **Check again** button.
- If Windows only has a 64-bit VR runtime set and a 32-bit one is installed, the mod uses the 32-bit one for this game.
- There are also messages for a game started as administrator, for add-ons from other programs that crash VR, and for VR that couldn't start.

## Radio after exit

With **VR Settings > Vehicles > Radio after exit** turned on, the music no longer stops for a second or two while you get into a vehicle. It plays on while you get in, get out, change seats or make a repair, until you turn the radio off or the vehicle is destroyed. It still fades with distance and pauses in the pause menu, on loading screens and in longer story scenes.

## Help & about

**Collect logs** now includes the list of files in the game's bin folder and the result of the start-up check.
