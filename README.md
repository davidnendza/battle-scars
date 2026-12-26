# Battle Scars

![Banner (an illustration, not a screenshot): the name Battle Scars on a ship's side, bent and shot full of holes](marketing/battle_scars_banner_small.jpg)

Vehicle blocks dent as they take damage. When a block has taken enough, it disappears and you can look through the hole
at whatever is behind it. Weld the block and it comes back.

An SWML mod (Stormworks Mod Loader) for Stormworks.

## Install

In the SWML launcher open the **Community** tab, find Battle Scars and install it, then start the game through SWML.

Or download `battle_scars-<version>.zip` from the [releases](https://github.com/davidnendza/battle-scars/releases). In
the SWML window click **Add Mods...** and pick the zip, then start the game through SWML.

## What it does

- **It only changes what you see.** You still bump into a block that has disappeared. Weight, floating and flooding are
  the game's own.
- It works on blocks, wedges, pyramids, pipes and windows. A big slope or window has one damage count, so it
  disappears whole.
- Machines, tyres and portholes stay as they are, and blocks don't dent where they touch one.
- Windows bigger than one block don't dent, they only disappear.
- When two vehicles collide, each hull takes the shape of what hit it. The ships still bump into each other where the hull used to be.
- A dock or the ground presses a round dent into the hull.
- Blocks that a collision bent don't disappear until gunfire has damaged them as much as it takes for a whole block.
- The game saves the damage itself, so the dents and holes are there again when you load. The mod remembers the shape of a collision for each save, in its own `data` folder. It never changes your saves. You see holes instead of the bent shape if
  you copy a save to another PC, edit its `scene.xml` by hand, or go back to an old backup from outside the game's `saves` folder.
- In someone else's game the shape is kept until you leave.

<img src="marketing/battle_scars_poster_small.jpg" width="480" alt="Poster (an illustration, not a screenshot): the name Battle Scars painted on a ship's side, bent by a ramming bow and shot full of holes">

## Multiplayer

Only you need it. Each player who wants to see the dents and holes installs it, and everyone else sees the normal hull.
The dents and holes from damage have been played in multiplayer with only one player having it. Collision dents have only been tried in single
player so far. Each PC works them out for itself, so they can look a little different for each player. Dedicated servers don't need it.

## Settings

Change them in the SWML window. Restart the game afterwards.

- `damage`: how much damage makes a block disappear, 1 to 50, default 25. The game counts damage from 0 to 50 for each
  part, and most gun hits add 1.
- `dent`: how far blocks dent before that, 0 to 100 percent, default 100 (up to 10 cm in each direction). 0 turns denting off.
- `ram`: how deep a collision can press the hull in, in cm, 0 to 200, default 100. 0 turns collision dents off.

## Known limits

- Next to a big slope you may see a thin gap, where a small block's corner moved and the long side of the slope did not.
- Damage to a very thick, solid part of a hull can cause a short hitch while the game builds that part again.

## Game updates

Made for Stormworks v1.15.33 (build `6b21ad68`). On any other version it switches itself off and says so in the SWML
window, so it needs an update after each game update. It also checks the game code it uses before it changes anything.

## Building from source

- `src/`: the mod (C++, built against the [SWML](https://github.com/kiVts/swml) SDK).
- `build.bat`: set `SWML_SDK_DIR` to the SDK folder and `VCVARS` to your `vcvars64.bat`; needs Python with
  `pip install cmake ninja`.
- `tools/package.py`: builds the release zip in `dist/` (`--install` also installs it locally).
- `test/run.bat <stormworks64.exe>`: runs the mesh code against the game's own functions, without starting the game.

## Something wrong?

Its log is `battle_scars.log` in `%LOCALAPPDATA%\swml\logs\mods`, or use **Open logs** in the SWML window.

## Licence

MIT. See [LICENSE](LICENSE).
