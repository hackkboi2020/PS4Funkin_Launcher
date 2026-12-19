# Funkin' Native 1.0.1

## New
- **L2 / R2 as notes:** Options → Preferences → Left Trigger / Right Trigger (Off, Left, Down, Up, Right). The trigger
  presses the matching d-pad direction, so it follows the d-pad binds in Options → Controls.
- **Space button:** Options → Preferences → Space Button (Off, L1, R1, L2, R2, L3, R3, Touchpad). The button sends
  a real Space key press, for mods with Space mechanics (QT, Tricky and others). A trigger picked as the Space button
  is not also used as a note, and the button chosen for Space no longer does its normal job (the touch pad no longer
  resets the song when it is the Space button).
- Both settings apply right away, no restart needed.

## Fixed
- **Mods list could break when one mod was made for an older version.** A mod with `api_version` 0.6.x made the
  mod scan fail, so every mod showed as unavailable and none loaded. The mod list now reads each mod's
  `_polymod_meta.json` on its own; a broken or old mod only affects itself, and the Mods page shows which API version
  it was made for.
- **Crash when starting a song with incomplete game data** (`FlxBitmapFont.fromAngelCode`, Null Object Reference).
  It happened when `assets/fonts/vcr-bmp.png` or `vcr-bmp.fnt` did not reach the console. The game now checks the font
  files listed in `assets_index.txt` at startup and shows a "Game assets incomplete" screen with the missing files,
  instead of crashing later. The full list of missing files is written to `game_log.txt`.
- The asset tool and the startup check now require `vcr-bmp.png` and `vcr-bmp.fnt`.

## Changed
- USB keyboard and mouse are **off by default** on new installs. Most players use only the controller, and an idle
  keyboard session kept retrying in the background. Turn them on in Options → Preferences.

## Known issues
- Loading a song or a big mod can still pause for a few seconds while images are decoded and uploaded to the GPU.
- The log line `chdir(/data/FridayNative/) = -1, errno 1` is expected: the PS4 does not let the game change its
  working folder, and the game uses full paths everywhere, so nothing depends on it.
