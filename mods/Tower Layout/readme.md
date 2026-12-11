# Tower Layout

The Tower of Barbs has five layouts, and the game normally changes between
them each day. This mod makes every day use the one you choose.

The default is the **Four Forcemen** layout, so the Four Forcemen floors are
there every day instead of only on Wednesdays and Sundays.

## Settings

| Setting                    | What it does                                       | Default       |
|----------------------------|----------------------------------------------------|---------------|
| Layout at the game's start | The tower layout each game day uses from the start | Four Forcemen |

It can also be **The game's own week**, to keep the game's layouts and change
them only with F7.

## Changing it in the game: F7

Press **F7** in the game to step to the next layout: Four Forcemen, A, B, C,
D, the game's own day, and round again. A line at the top of the screen says
which one it is.

- **In the Waiting Room** it comes in a moment later, once you can move and
  no menu is open: the plugin asks the game's offline server for the Waiting
  Room again, the way the game does when it loads it, and the tower and the
  pause map's tower map follow at once ("Tower layout: Four Forcemen - in").
- **In the tower** the climb you are on keeps its layout. The new one comes
  in when you are next back in the Waiting Room.
- The game starts on the layout set in Configuration again each time.
- The key is set in `lid-towerlayout.ini` next to the plugin, in the game's
  `Binaries\Win64\lid-plugins` folder: `key=7` is F7, `key=0` switches the
  key off. `x`, `y` and `size` move and size the line - or, with the LiD
  HUD plugin (0.13.0 or newer) on, its layout mode (F8) does it in the game.

## The game's own week

The game day changes at 10:00 UTC.

| Day       | Layout        |
|-----------|---------------|
| Monday    | D             |
| Tuesday   | C             |
| Wednesday | Four Forcemen |
| Thursday  | B             |
| Friday    | A             |
| Saturday  | C             |
| Sunday    | Four Forcemen |

The Four Forcemen layout has the Forcemen floors:

| Stage     | Floors        |
|-----------|---------------|
| Metro     | 4F, 5F, 8F    |
| Arcade    | 12F, 14F, 17F |
| Amusement | 22F, 26F, 30F |
| Rooftop   | 32F, 35F, 38F |

## Notes

- Needs the **lid-towerlayout.dll** plugin (and the LiD Plugin Loader). The
  game works out each day's layout from the weekday in its own code, not from
  masters.db, so the plugin changes that one spot when the game starts. The
  mod tells it which layout to use.
- The game reads the Configuration choice when it starts: change it with the
  game closed, or use F7.
- The new layout takes effect the next time you take the elevator up from
  the Waiting Room. A climb that is already under way keeps its layout.
- The shops that only show up on one layout follow the layout too.
- Each new game day still clears the Forcemen the way a normal Wednesday or
  Sunday does.
- Switching the mod off puts the game's own week back.
