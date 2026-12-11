# Far Cry 2 VR 1.1.5.4

Adds a vehicle radio for your own music, with Liberation Radio between two songs. Also keeps your hands steady when a controller sits idle, adds grip navigation to the options buttons and smooths the switch between the game's music and the radio.

## Vehicle radio

- **Your own music in any vehicle.**
  - **Adding music:** put MP3, M4A (AAC or ALAC), AAC, FLAC or WAV files in Far Cry 2's `bin\Radio` folder. Subfolders are fine, and everything plays as one playlist in file-name order.
  - **Where to find music:** the [radio music guide](RADIO_MUSIC_GUIDE.md) points to a large free collection of African-style music that suits the game.
- **Driver's-seat stick controls:**
  - flick the right stick straight down twice to turn the radio on or off;
  - hold it straight up or down for a second for the next or previous track.

  Diagonal pushes and steering never change the track.
- **Dashboard controls by the GPS:** a volume slider you move with your thumb, previous and next buttons, and a power button. Above the GPS, the song title shows. The amber **R** folds the controls away.
- **Liberation Radio:** after every two songs, one of the game's five original Liberation Radio DJ lines plays. They are read straight from your installed game, so nothing extra is downloaded or copied. You can add your own clips in `bin\Radio announcements`.
- **The game's soundtrack:** it fades out while the radio plays and comes back when the radio stops or you leave the vehicle. Your Music setting is left as it is.
- **Pausing:** the radio pauses in menus, loading screens and cutscenes, and when you get out. It carries on in the next vehicle you enter.
- **Settings:** **Options > VR Settings > Radio** turns the display or the whole radio off. `fc2vr.ini` has `RadioAnnouncements`, `RadioAnnounceEvery`, `RadioVolume` and `RadioHoldMs`.

## Steady hands when idle

With **Hands and interaction > Hold hand on tracking loss** (on by default), a controller that sits idle and loses tracking now stays where it was, instead of letting the hand and arm drift away. A hand that briefly leaves the headset's view while moving, for example reaching behind your head, still follows its motion. While held, a hand can't trigger anything; live tracking takes over again as soon as it returns.

## Options buttons

On the game's options pages, squeeze either grip to jump to **Back**, **Default** and **Apply**. Move between them with the left stick and press **A**. **B** or stick up returns to the settings list.

## Updating

Close Far Cry 2, open your usual launcher and click **Update to 1.1.5.4**. Your saved controller fits, weapon holds and settings carry over. If you use both Steam and GOG, update each game folder.
