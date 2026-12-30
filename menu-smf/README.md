# OMR Menu for SKSE Menu Framework

Open Mesh Replacer's in-game menu for players who do not use PrismaUI. It adds pages to the **Mod Control Panel** of
[SKSE Menu Framework](https://www.nexusmods.com/skyrimspecialedition/mods/120352).

**Version 1.0.7.** If something is off, report it with `OMR-Menu-SMF.log`.

## Install

1. Open Mesh Replacer 0.5.2 or newer (0.5.7 for the page Wear).
2. SKSE Menu Framework, and what it requires.
3. This add-on, with your mod manager. It is one DLL (`SKSE/Plugins/OMR-Menu-SMF.dll`) and has no options.

Nothing else: no INI, no ESP. The same DLL works on every game version SKSE Menu Framework supports. It can be
installed next to PrismaUI; both menus then work.

## Use

Open the Mod Control Panel (SKSE Menu Framework's key, **F1** unless you changed it) and pick **Open Mesh Replacer**:

| Page | What it does |
|---|---|
| Worn armour | For each worn armour with a definition: Enabled, helmets and hoods, automatic undress, size in a basket; every layer and piece on Auto / Show / Hide with the reason; rules on and off; texture sets and found texture variants; clear the layer hotkeys |
| All definitions | The same for every loaded definition, worn or not; **Reload JSON files** |
| Workbench | Make a definition from what you wear, edit one a menu wrote, or copy and edit any other. Tabs: armour and shapes (with the plugin's other armours), layers, pieces (rename, layer, merge, split), rules with conditions (ready-made, any OMR condition with its fields, AND / OR groups, NOT, one condition as JSON), save. Also the whole document as JSON, for keys the editor has no fields for |
| Underlayers | Every underlayer and its state; for the ones a menu wrote: on / off, weights, when worn, conditions, remove. Add one: mod, armour, shapes. Write a report |
| Actors | People near you and those you manage; manage / stop managing; per person show or hide by body part, layer and piece; what they wear, what is hidden and by which rule; the rule files and their problems |
| Baskets | Every anchored basket: name, colour, group, what comes off, how NPCs undress, owner, let go. Groups. Basket files: new (empty, or from the plan of an armour you wear; also for one basket or group at once), edit (parts, layers, pieces: comes off / stays on), delete |
| Body | Tails: side, up, curl, held bones, single bones, reset. Built-in bodies: the armour's body, yours or none, and its meshes one by one |
| Wear | How worn armour looks: full, simple or off, who decides it, tears and their colour, workbench recipes for modded armour; "dev" opens a test panel |
| Settings | The values of `OpenMeshReplacer.ini`. Written at once; "(restart)" ones apply after a game restart |
| About | Versions |

Load a save first: at the main menu there is nothing to show.

It sends the commands OMR's own page sends and draws the state OMR's own page draws, so a change made in one menu
shows in the other. Unsaved work in an editor (a definition, a basket file, an underlayer's conditions) belongs to the
menu it was typed in until it is saved.

**Only in OMR's own (PrismaUI) menu:** the tail's drag pad (here: sliders), drag and drop, the search box, the
one-click conditions of an underlayer ("what I wear now", "where I am now"), the window's own layout and zoom.
**In neither menu:** NPC rule files and the keep list are written by hand.

## When it does not show up

`Documents/My Games/Skyrim Special Edition/SKSE/OMR-Menu-SMF.log` says what happened:

| Line | Meaning |
|---|---|
| `nine pages added to the Mod Control Panel` | all is well |
| `SKSEMenuFramework.dll is not installed` | install SKSE Menu Framework |
| `Open Mesh Replacer's API was not found` | OpenMeshReplacer.dll is missing or older than 0.5.2 |
| no log at all | SKSE did not load the DLL: look for it in `skse64.log` |

## Build

The source is in `source.zip` next to this file (or the folder `menu-smf` of OMR's source).

`build.bat` in this folder (MSVC and xmake, as for the main mod). It writes
`../dist/release/OMR-Menu-SMF-<version>.zip`. It is not part of the main build and needs no CommonLibSSE. By hand:
`xmake f -P . -m release -a x64 -y` and `xmake build -P .`; without `-P .` xmake configures and builds the main project
above this folder instead.

Sources: `src/main.cpp` (SKSE plugin, OMR's API, Worn / All definitions / Wear / Settings / About), `src/editor.inl` (text
fields, the conditions editor, the Workbench), `src/pages.inl` (Underlayers, Actors, Baskets, Body). One translation unit.

## How it works

It talks to OMR only through `../src/OMR_API.h`: the menu's state as JSON, commands as JSON, the same ones OMR's own
page uses. It decides nothing itself: a definition is edited as a JSON document and handed to OMR, which checks, writes
and loads it. It reads no game memory. So it needs no update when the game or OMR's internals change, only when that API
does. Licences: `licenses/THIRD-PARTY.md`.
