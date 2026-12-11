# LiD Tower Layout

Choose the Tower of Barbs layout in LET IT DIE (Steam, offline), and change it
in the game with **F7**. The Four Forcemen floors every day, not only on
Wednesdays and Sundays - or any of the other four layouts.

- **Tower Layout** (`mods/Tower Layout`): the mod for the LET IT DIE DB Mod
  Manager - the layout the game starts on.
- **lid-towerlayout.dll** (`dll/`): a plugin for the
  [LiD Plugin Loader](https://github.com/NicoMullin/LiD-Plugin-Loader) that
  puts that layout in the game's code, and changes it when you press F7.

## What you get

Set it in the manager, on the Tower Layout mod's **Configuration** tab:

| Setting                    | Default       | You can choose                            |
|----------------------------|---------------|-------------------------------------------|
| Layout at the game's start | Four Forcemen | Layout A, B, C, D, or the game's own week |

In the game, **F7** steps to the next layout: Four Forcemen, A, B, C, D, the
game's own day, and round again. A line at the top of the screen names it.

- In the Waiting Room it comes in a moment later, once you can move and no
  menu is open, and the pause map's tower map shows it.
- In the tower the climb you are on keeps its layout; the new one comes in
  when you are back in the Waiting Room.
- Each time the game starts, it starts on the Configuration choice again.

The game's own week (a game day turns at 10:00 UTC):

| Day       | Layout        |
|-----------|---------------|
| Monday    | D             |
| Tuesday   | C             |
| Wednesday | Four Forcemen |
| Thursday  | B             |
| Friday    | A             |
| Saturday  | C             |
| Sunday    | Four Forcemen |

## How it works

The game has a schedule of layouts in `masters.db`
(`master_area_template_term`), but its built-in offline server does not read
it: it takes the weekday and picks the layout in code, with a switch that
starts `lea eax,[rsi-1]` (esi = the weekday). The plugin puts
`push N / pop rax` in those 3 bytes, so the switch takes the weekday whose
layout you chose. The mod writes the choice to `master_const_int`
`LID_TOWER_LAYOUT` (1 = A, 2 = B, 3 = C, 4 = D, 5 = Four Forcemen, 0 = the
game's own week), which the plugin reads once, as the game starts.

The switch only runs when the Waiting Room starts - the game's StartHub
request, sent as it loads the Waiting Room or as you come back from the tower.
After F7 in the Waiting Room the plugin sends that same request again, as the
game does on a plain load into the Waiting Room, and then drops the pause
map's saved copy of the old layout (what closing the map does), so the map
shows the new one. Each game day keeps its own term, so a new day still starts
as the game starts it: on a Four Forcemen day, the Forcemen reset.

Safety:

- Every piece of game code is found by its exact bytes, exactly once. Without
  the switch nothing changes; without the code the key needs, the
  Configuration choice still works and the key does not. `lid-towerlayout.log`
  says which.
- Changed in the game: 3 bytes, the frame loop's GetForegroundWindow import
  (to run once a frame) and the HUD status panel's drawing slot (for the line).
- `masters.db` is opened read-only. No network, no registry. It writes only
  `lid-towerlayout.log` and `lid-towerlayout.ini` next to itself.
- Delete `lid-towerlayout.dll` and the game is stock again.

## Settings file

`lid-towerlayout.ini`, next to the plugin:

| Key      | Default  | What it does                                 |
|----------|----------|----------------------------------------------|
| `key`    | 7        | The F-key that changes the layout (0 = none) |
| `x`, `y` | 960, 120 | Where the line goes, in 1920 x 1080 pixels   |
| `size`   | 110      | The line's size, in % of the HUD's text      |

## Install

Easiest: in the LET IT DIE DB Mod Manager, **Get mods**, then **Tower
Layout**. It installs the mod, the plugin and the Plugin Loader.

By hand, from a release's `LiD-Tower-Layout.zip`: `lid-plugins/` goes in the
game's `Binaries\Win64` (with the Plugin Loader's `dinput8.dll` there), the
mod folder in the manager's `mods` folder.

## Build

Needs Python 3 and Zig (`py -3 -m pip install ziglang==0.16.0`).

    py -3 build.py --test
    py -3 build.py --test --exe "PATH\TO\BrgGame-Steam.exe"   # also check it against the real game
    py -3 build.py --package                                  # out/LiD-Tower-Layout.zip

A tag `vX.Y.Z` matching `dll/version.h` publishes a release.

## Credit

By KSFA.
