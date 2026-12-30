# Snapshot

A troubleshooting snapshot for bug reports, by tonycubed2: hold L for 8 seconds in game and it writes a report of the game's state and copies the newest saves and all logs. This folder is the Skyrim SE/AE version (SKSE).

## Pictures and the picture test (new in 19)

Every snapshot folder gets a picture of the screen (`00 normal.png`), as the monitor shows it: ENB, ReShade and overlays included. Needs borderless or windowed mode and a screen that is not in HDR.

**Picture test** (off by default; F1 > Snapshot > Settings, or `bPictureTest=1`): for when something LOOKS wrong. The game stands still for about half a minute while ENB's effects are switched off one by one through ENB's own interface, with a picture of each; then the "casts a shadow" flag is switched on for the solid meshes in front of you that have it off, for one picture. Everything is put back; ENB's files are not touched. Section **PICTURES** of the report says how much each switch changed the ground, per mesh, against how much the view changes on its own.

19 also corrects three things in the ground section of 18: ground pieces called NOT IN THE WORLD that were there, distant land called visible where the game lowers it, and texture sizes shown as 0 x 0.

## The ground and objects near you (new in 18)

Section **GROUND AND OBJECTS NEAR YOU**, read from the running game's 3D scene: the landscape of the cells around you (loaded, shown, which plugins, which ground textures, water height), what is straight under your feet, what 42 spots of the screen really hit, and for each of those meshes the plugin that placed it, the model file, the shader and every texture (loaded or not, its size against its file). WHAT LOOKS WRONG sums up missing pictures, hidden or missing ground, distant land drawn inside the loaded area, water above the ground and flat sheets nobody placed. For graphics problems, face the bad spot when you take the snapshot.

## Undone mod changes and Last session (new in 8)

Ideas inspired by BlackBox; all code is written from scratch.

- **Undone mod changes in the current cell**: every plugin that edits the cell you are in, and its references, is read from its file and compared field by field. REVERTED = the winning plugin puts back the original value after another mod changed it; OUTDATED = the winner carries an older mod's value over a newer mod's change. Each is rated major (marked `<--`) or minor. Occlusion, DynDOLOD and Synthesis output is skipped; a Bashed / Smashed / merged patch winner gets "rerun the tool".
- **Last session**: how the previous session ended (with Quit, or without it: crash, freeze, killed), the errors the game kept running through grouped by DLL, and the newest crash log of the last 7 days. The Watcher 17's LastSession.txt is included when present.
- Both are in the text report and the HTML report.

## Worn gear vs drawn (new in 6, fixed in 7)

For the player and followers: what the inventory says is worn per slot against every biped slot actually drawn (3rd and 1st person), with DRAWN BUT NOT WORN, WORN BUT NOT DRAWN, CHANGE NOT APPLIED YET and NO HANDS marks.

## Snapshot Live (new in 5)

SnapshotLive.exe shows live game data in a window for a second monitor (or an iPad, with bAllowNetwork=1 in SnapshotLive.ini), followers' AI package history (last 50 changes each), and Fix Animations. Snapshot.dll serves the data on 127.0.0.1 ([Live] in Snapshot.ini).

## Other games

| Folder | Game | Built with |
|---|---|---|
| [skyrimle/](skyrimle) | Skyrim Legendary Edition 1.9.32.0 (SKSE 1.7.3, 32-bit) | CMake; needs SKSE 1.7.3's source in `extern\skse` (not included here) |
| [fallout4/](fallout4) | Fallout 4 1.11.x (F4SE) | xmake; needs [CommonLibF4](https://github.com/libxse/commonlibf4) in `lib\commonlibf4` (not included here) |
| [starfield/](starfield) | Starfield 1.16.244 (SFSE) | xmake; needs [CommonLibSF](https://github.com/libxse/commonlibsf) in `lib\commonlibsf` (not included here) |

Each folder's README.txt lists what that game's report contains and anything it cannot include.

Troubleshooting snapshot for bug reports. Hold L for 8 seconds in game; when it is done a message box
says "Data Collected" and shows the folder it wrote.

Requires: SKSE, Address Library for SKSE Plugins. Skyrim SE 1.5.97 and AE.
Optional: SKSE Menu Framework (needed for the F1 > Snapshot pages: Take Snapshot, Settings, Progress Journal).

## F1 menu and HTML report (new in 4)

**F1 > Snapshot > Take Snapshot**: take a snapshot with one click, or take one and open it in your web browser.
Below that, your snapshots newest first, each with **View in browser** and **Open folder** (View also works for
older snapshots: it makes their HTML report when clicked). Plus buttons to open the Snapshot folder and refresh the list.

**F1 > Snapshot > Settings**: every Snapshot.ini setting with a key list, sliders and checkboxes, written to
Snapshot.ini at once, plus Reset all to defaults. CombatWatch turns on and off there at once (no restart);
the Progress Journal on/off takes effect at the next game start.

**HTML report** (`Snapshot report.html`, next to the text report): a sidebar (Overview / Characters / Quests /
Game data / Setup / Logs and files), one search box over everything, a collapsible card per NPC and quest, stats as
tables (values that differ from base highlighted), the Overview with game time, weather, where you are, counts, and
the warnings found (floating NPCs, face data mismatch, ghost flag on you or a follower), the newest lines of the
GhostWatch / CombatWatch / Progress Journal logs, and links to every log and save copied.

Every snapshot now also holds Snapshot's own logs (GhostWatch.log, CombatWatch.log, ProgressJournal.txt) in `Logs\Snapshot`.

## Why does the player sometimes deal no damage? CombatWatch (new in 2, off by default since 3)

Turn it on only when a bug report asks for it: tick **CombatWatch on** in F1 > Snapshot > Settings (takes effect at once), or in `Data\SKSE\Plugins\Snapshot.ini` set `bEnabled=1` under `[CombatWatch]`, then restart the game.

Built to find out why the player sometimes deals zero damage while followers are fine. Everything goes into
one timeline file, `Documents\My Games\Skyrim Special Edition\SKSE\Snapshot\CombatWatch.log`:
- **COMBAT START / END** for the player and every follower, teammate and summon, each with the combat actor
  values (weapon speed, attack damage, melee and unarmed damage, critical chance, speed, paralysis,
  invisibility, aggression, confidence, health, stamina), ghost flag, weapon drawn, attacking, knock,
  blocking, equipped weapons and every active magic effect with the plugin it came from
- **HIT LANDED / HIT TAKEN**: every hit the player or a follower lands or takes. At COMBAT END it logs how
  many hits that actor landed during the fight, and flags **NOTHING REGISTERED** when it is zero
- **GLOBAL**: the moment any global variable changes value (checked every 500 ms), tagged `[MOD]` when a mod
  plugin made it; game clock globals are skipped and a global that keeps changing is muted after 40 changes

The report also has a **GLOBAL VARIABLES** section: every global with its value, form id and plugin, mod-made first.

## GhostWatch (new in 2)

Checks every loaded actor twice a second and logs the exact moment one turns into a ghost (invulnerable), with
the actor and every active magic effect on it, to `SKSE\Snapshot\GhostWatch.log`.

## Floating / hovering NPCs (new in 1.2.0)

For every loaded NPC the report also shows why it may look like it floats while it really stands on the
ground:
- **body**: how high its bones, feet and head are drawn above its real position, with a
  "BOTH FEET OFF THE GROUND" flag
- **skeleton**: every node from the 3D root down to the skeleton with its own offset and scale (a high-heel
  lift sits on the "NPC" node)
- **extra data** mods put on those nodes
- **physics**: ragdoll, knock state, in the air, flying, and the movement-controller state and flags
- **graph** variables and the **animation** clips each behaviour graph is playing right now

## Progress Journal (new in 1.1.0)

A crash-safe running record of your progress. Every change is written to disk the moment it happens:
items and gold gained or lost, quest stages reached, skills / level / XP / perk points, perks taken,
spells learned, enemies killed, books read, locations discovered, and where you and each follower
stand (checked every 5 seconds, written when moved). Every save and every load is a checkpoint.

When you load a save and the journal holds progress made after it that was never saved (a crash, or a
quit without saving), a message box says so. Open **F1 > Snapshot > Progress Journal**, tick what you
want, and press **Restore selected**:
  - items and gold are added / removed again
  - quest stages are replayed one by one, in the order they happened, with the quest's own SetStage,
    so every stage's script runs (quests it starts, items it gives, changes it makes); stages already
    done are skipped, and items a stage's script gave are not added twice
  - skills, level, XP, perk points and health/magicka/stamina are raised to the recorded values
  - perks and spells are added again
  - you, and each follower, are moved back to where you were

Not restored (listed for information): enemies killed, books read, locations discovered, and anything
a mod script was in the middle of. **Dismiss** leaves the save as it is. If you saved again after the
save you load, nothing is offered (loading an older save on purpose).

Journal file: `Documents\My Games\Skyrim Special Edition\SKSE\Snapshot\ProgressJournal.txt`

## What it collects
Snapshot report.txt:
  - game date/time, weather, open menus, game version
  - PLAYER: position, cell, worldspace, location chain, every actor value (current/base/permanent),
    factions with rank, perks, spells, active magic effects, equipped items, bounties, full inventory
  - FOLLOWERS (teammates, CurrentFollowerFaction, summons): same detail plus current AI package,
    all AI packages on the NPC, distance from player
  - NEARBY NPCs: indoors every NPC in the same interior, outdoors every NPC within 10,000 units;
    same detail as followers (position, stats, factions, packages, current package, spells, effects)
  - RUNNING QUESTS: stage, running/starting/stopping/completed/journal flags, every objective and
    its state, scenes playing, every alias and who fills it (with that ref's location)
  - COMPLETED QUESTS: name and final stage
  - EVERY NPC IN MEMORY: location, dead/disabled, factions with rank
  - LOAD ORDER (with ESL indexes) and every DLL in Data\SKSE\Plugins
Logs\SKSE\  : copy of everything in Documents\My Games\Skyrim Special Edition\SKSE (all SKSE and plugin logs, crash logs)
Logs\Logs\  : copy of Documents\My Games\Skyrim Special Edition\Logs (Papyrus script logs)
Saves\      : the 3 newest saves with their .skse co-saves
copy_errors.txt : only if some file could not be copied

Output folder:
  Documents\My Games\Skyrim Special Edition\SKSE\Snapshot\Snapshot_<date>_<time>\
Plugin log:
  Documents\My Games\Skyrim Special Edition\SKSE\Snapshot.log

## Settings

Data\SKSE\Plugins\Snapshot.ini (or in game: F1 > Snapshot > Settings)
  - [General]: key, hold time, number of saves, outdoor radius
  - [Report]: HTML report on/off (on by default), open it in the web browser when done (off by default)
  - [Journal]: Progress Journal on/off, position check interval (default 5 s), minimum move before a position is written (default 256 units)
  - [CombatWatch]: on/off (off by default)

## Build

Output: build\Release\Snapshot.dll and .pdb

Developer Command Prompt for VS 2022, one line at a time:
  cd /d C:\dllmaker\Snapshot
  cmake --preset vs2022-windows
  cmake --build build --config Release

## Install (its own MO2 mod)
  SKSE\Plugins\Snapshot.dll
  SKSE\Plugins\Snapshot.pdb
  SKSE\Plugins\Snapshot.ini

## How AI was used

Snapshot was made by tonycubed2 working together with Anthropic's Claude (an AI assistant). tonycubed2
decided what the mod should do, set the requirements, built every DLL on his own PC and tested it in
his own heavily modded game. Claude wrote the C++ source code to those requirements, checked how the
game works against the game's own code and the CommonLibSSE NG headers, and fixed the build errors
tonycubed2 reported back.

## License

Copyright (C) 2026 tonycubed2

This program is free software: you can redistribute it and/or modify it under the terms of the GNU
General Public License as published by the Free Software Foundation, either version 3 of the License,
or (at your option) any later version. This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A
PARTICULAR PURPOSE. See [LICENSE](LICENSE) (the GNU General Public License v3) for details.

The Skyrim SE/AE version links [CommonLibSSE NG](https://github.com/alandtse/CommonLibVR/tree/ng), licensed
GPL-3.0-or-later WITH the Modding Exception AND the GPL-3.0 Linking Exception (with Corresponding Source).
Because it links CommonLibSSE NG, Snapshot is released under the GPL-3.0-or-later, and its complete
source code is in this repository. `src/SKSEMenuFramework.h` is the SKSE Menu Framework API header,
included unchanged so the source builds as is.

<!-- gpl-notice -->
## License and copyright

Copyright (C) 2026 tonycubed2

Snapshot is free software: you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, either version 3 of the License, or (at your option) any later version.

It is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for more details: `LICENSE` in this repository, or https://www.gnu.org/licenses/gpl-3.0.html.

It is built with CommonLibSSE NG, which is licensed under GPL-3.0-or-later WITH the Modding Exception AND the GPL-3.0 Linking Exception (with Corresponding Source), so the plugin is distributed under GPL-3.0. Its complete source code is this repository: https://github.com/Tonycubed2/Snapshot
