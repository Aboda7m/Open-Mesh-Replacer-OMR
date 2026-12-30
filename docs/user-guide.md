# Open Mesh Replacer: user and author guide

For players, and for armor authors who write definitions. Last checked against version 0.5.7.

- [What it does](#what-it-does)
- [Requirements](#requirements)
- [Installation](#installation)
- [Folders and files](#folders-and-files)
- [Quick start for an armor author](#quick-start-for-an-armor-author)
- [Definition file reference](#definition-file-reference)
- [How visibility is decided](#how-visibility-is-decided)
- [Conditions](#conditions)
- [Delays: wait before switching (e.g. at home)](#delays-wait-before-switching-eg-at-home)
- [Undress sequence (e.g. at home)](#undress-sequence-eg-at-home)
- [Transitions (conjuration portal)](#transitions-conjuration-portal)
- [Bundles: one worn item for a many-piece outfit](#bundles-one-worn-item-for-a-many-piece-outfit)
- [Texture sets (runtime)](#texture-sets-runtime)
- [Physics files per component](#physics-files-per-component)
- [User overrides and the PrismaUI menu](#user-overrides-and-the-prismaui-menu)
- [Underlayers and NPCs (0.4.4 / 0.4.5)](#underlayers-and-npcs-044--045)
- [Baskets (0.5.1)](#baskets-051)
- [Wear (0.5.7)](#wear-057)
- [Hotkeys](#hotkeys)
- [INI settings](#ini-settings)
- [Head, hands, feet and body under hidden armor](#head-hands-feet-and-body-under-hidden-armor)
- [Compatibility](#compatibility)
- [Troubleshooting](#troubleshooting)
- [Known limits](#known-limits)

---

## What it does

- **Layers.** An author groups the armor's shapes into layers (for example 1 lace, 2 leather corset and skirt,
  3 metal plates). Whole layers turn on and off together.
- **Components.** Each layer holds components (corset, skirt, boots, hood...). A component normally follows its
  layer, but it can have its own rules or ignore its layer (boots stay on in town even when the plates go).
- **Conditions.** Rules hide or show a layer or component when conditions are true: weapon drawn, sneaking,
  swimming, in a city, in a house, wearing a keyword, a faction, a weather, the time of day... OAR's condition names
  and JSON keys are used as-is, and **every vanilla condition function** is available through `GameCondition`.
- **Mesh swaps.** Put two variants of a part into separate components (gold plates / dark plates) and let a rule,
  or the player in the menu, pick one. Forced on/off ignores conditions, so a swap can be permanent.
- **Fading.** Changes fade the material alpha out and in instead of popping.
- **Body underneath.** While pieces are hidden, OMR restores the head, hands, feet and body skin the game would
  normally not draw under armor.
- **Optional menu.** With PrismaUI installed, a panel (Num5) shows the worn OMR armor and lets the player set each
  layer and component to Auto / Show / Hide and switch single rules off. Without PrismaUI everything else works the same.

## Requirements

- Skyrim SE/AE **1.6.x** (tested on 1.6.1170) or 1.5.97 (same DLL, untested). Not VR.
- SKSE64 for your game version.
- Address Library for SKSE Plugins.
- Optional: **PrismaUI** for the in-game menu; **Faster HDT-SMP** with its `DynamicHDT` script for per-component physics files.
- Optional, instead of or next to PrismaUI (0.5.2): **SKSE Menu Framework** with the separate add-on **OMR Menu for SKSE Menu
  Framework**, the same pages in its Mod Control Panel ([Menu without PrismaUI](#menu-without-prismaui-skse-menu-framework-052)).
- OAR is **not** required. OMR reads the same condition format itself.

## Installation

Install the release from [Nexus Mods](https://www.nexusmods.com/skyrimspecialedition/mods/203962) with a mod manager (MO2,
Vortex). Its installer offers the in-game menu (the PrismaUI page; unused without PrismaUI) and the undress animations
(optional; they need a Pandora run). To build it yourself, see [building.md](building.md).

It installs:

```
Data/
  SKSE/Plugins/
    OpenMeshReplacer.dll
    OpenMeshReplacer/
      KeyCodes.jpg                  the number of every key, for the INI
      Examples/
        Blackthorn.omr.json         full example armor definition
        Conditions.examples.json    one example of every condition style
  PrismaUI/views/OpenMeshReplacer/
    index.html                      menu page (optional; ignored without PrismaUI)
```

**Off by default:** [baskets](#baskets-051) (`bBasketSpike`), the door warning (`bDoorWarning`) and the layer hotkeys
(`bLayerHotkeys`). Turn them on in the menu under **Settings**, or in the INI, and restart the game.

**Num5 does not open the menu, or there is no numpad?** Look up another key in `KeyCodes.jpg` (installed next to `Examples`), write
its number as `iMenuKey` in the INI, for example `iMenuKey = 68` for F10, and restart the game.

No INI is shipped: `OpenMeshReplacer.ini` is written on first start and gains new settings by itself on later starts, so
an update never replaces your settings.

The `Examples` folder is **not loaded** (OMR only reads `.json` files directly inside `OpenMeshReplacer/`). Copy an
example up one folder to try it, and change its plugin name and form IDs to a real armor.

## Folders and files

All paths are under `Data/SKSE/Plugins/`.

| Path | Who writes it | Purpose |
|---|---|---|
| `OpenMeshReplacer.dll` | mod | the plugin |
| `OpenMeshReplacer.ini` | OMR (first start), then you | settings, hotkeys |
| `OpenMeshReplacer/*.json` | armor authors | **definitions**, loaded at data load and on menu Reload |
| `OpenMeshReplacer/User/<same name>.json` | the menu | the player's overrides on top of a definition |
| `OpenMeshReplacer/Generated/<plugin>_<id>.json` | OMR | starting template for worn armor that has no definition |
| `OpenMeshReplacer/Generated/OMRConditions.json` | OMR, every start | every built-in condition and its fields |
| `OpenMeshReplacer/Generated/GameConditions.json` | OMR, every start | every vanilla condition function of your game, with parameter types |
| `OpenMeshReplacer/Underlayers/*.json` | the menu (Underlayers page), or you | meshes you wear under any armor (0.4.4); yours alone |
| `OpenMeshReplacer/Actors/*.json` | you / authors | rules for groups of NPCs (0.4.5), read at game start and by "Read files again" |
| `OpenMeshReplacer/Baskets/*.json` | the menu (Baskets page), or you | what a basket takes off ([Baskets](#baskets-051)) |
| `OpenMeshReplacer/Keep/*.json` | mod (`OMR.json`), you, armour authors | what undressing never takes off ([The keep list](#the-keep-list-what-never-comes-off)) |
| `OpenMeshReplacer/User/Actors.json` | the menu (Actors page) | the NPCs you manage by hand, with your choices for each (0.4.5) |
| `OpenMeshReplacer/Examples/` | mod | examples, never loaded |
| `SKSE/OpenMeshReplacer.log` (My Games) | OMR | log |

Author files are never written to. Deleting a `User/` file restores the author's defaults.

## Quick start for an armor author

1. Install OMR and equip your armor in game (with `bWriteTemplates = 1`, the default).
2. OMR writes `Generated/<YourPlugin.esp>_<formID>.json`. It already has the right plugin name and form ID, and one
   component per shape found in the armor's 3D. Shapes that are body skin are listed under
   `skinShapesNotManaged` and should be left alone.
3. Copy it to `OpenMeshReplacer/`, then:
   - add your layers,
   - group shapes into components and give each a `layer`,
   - add rules (see the examples).
4. Add the other pieces of the set (gauntlets, boots, helmet) to `armors` in the same file so they share the layers.
   Any subset of them can be worn: components whose shapes are on items that are not worn are simply skipped.
5. In game, open the menu and press **Reload**, or restart. Check the log for warnings.

Shape names can also be read from NifSkope or Outfit Studio. The shape name is the name of the `BSTriShape` /
`NiTriShape` node, matched without regard to case.

Tip: the generated template plus `Generated/OMRConditions.json` and `Generated/GameConditions.json` are a good
input for a tool that writes the real definition.

## Definition file reference

A definition is a JSON file. `//` and `/* */` comments are allowed. Example: `Examples/Blackthorn.omr.json`.

### Top level

| Key | Type | Default | Meaning |
|---|---|---|---|
| `omrVersion` | number | | format version, currently `1` |
| `name` | string | file name | shown in the menu and log |
| `author` | string | | informational |
| `requires` | array of plugin names | `[]` | the file is skipped (logged) when any of these is not loaded |
| `priority` | number | `0` | when two files define the same armor, the higher one wins |
| `replaceArmorSkin` | bool | `true` | `false`: never swap this armor's own body for the race skin (see [Head, hands, feet and body](#head-hands-feet-and-body-under-hidden-armor)) |
| `manageHeadgear` | bool | `true` | 0.5.0. `false`: OMR leaves the helmets, hoods and circlets of this definition alone (see [Helmets left to other mods](#helmets-left-to-other-mods)) |
| `armors` | array | | the armor records this definition applies to |
| `layers` | array | | layer list |
| `layerRules` | array | | rules for layers, kept apart from the layer list for readability |
| `components` | array | | component list |
| `appliesTo` | `"all"`, `"player"`, `"npcs"` | `"all"` | 0.4.5: who the definition acts on. `"player"` is the behaviour before 0.4.5 |
| `actors` | `{ "scope", "conditions" }` | | 0.4.5: narrows which NPCs it acts on (not written: all who wear the armor) |
| `underlayers` | array | | 0.4.5: meshes from other NIFs that belong to this armor, worn by everyone who wears it. Written by the menu (Workbench, step 1) |

### `armors[]`

```json
{ "form": { "pluginName": "MyArmor.esp", "formID": "81A" }, "comment": "cuirass" }
```

`formID` is hex, the **local** ID without the load-order byte (`FE04E81A` is `81A` for an ESL, `0A012345` is
`012345`). An `editorID` works too: `{ "editorID": "MyArmorCuirass" }`, but only when the editor ID is kept
in game (it often is not for armor; prefer plugin + formID).

### `layers[]`

| Key | Type | Default | Meaning |
|---|---|---|---|
| `id` | string | | unique in the file, used by components and rules |
| `name` | string | `id` | display name |
| `order` | number | position in list | layer number; also the hotkey number (`iLayerKey<order>`) |
| `visible` | bool | `true` | state when no rule matches |
| `rules` | array of rules | `[]` | same as `layerRules` entries for this layer |

### `layerRules[]`

A rule (see below) plus `"layer": "<layer id>"`.

### `components[]`

| Key | Type | Default | Meaning |
|---|---|---|---|
| `id` | string | | unique in the file |
| `layer` | string | none | layer this component belongs to |
| `shapes` | array of strings | | shape names, case-insensitive; `*` and `?` wildcards (`"skirt_*"`) |
| `followLayer` | bool | `true` if `layer` is set | when no own rule matches, be visible exactly when the layer is |
| `visible` | bool | `true` | state when no own rule matches and not following a layer |
| `rules` | array of rules | `[]` | the component's own rules |
| `manageSkin` | bool | `false` | may take body-skin shapes (`BaseShape`...), which are otherwise never touched. A definition with such a component never has its body replaced |
| `physics` | object | none | `{ "file": "SKSE/Plugins/hdtSkinnedMeshConfigs/x.xml", "priority": 10 }`: SMP physics file while this component is shown (see [Physics files per component](#physics-files-per-component)) |
| `coversHair` | bool | auto | does this component cover the hair? Auto: yes if one of its shapes is on a hair partition (31 / 41, also written 131 / 141). `true` for a hood on other partitions, `false` for an open piece (a diadem on slot 31). `"hidesHair": true` (0.2.4) means the same as `true` |

A shape is managed by the **first** component whose pattern matches it. Shapes matched by no component are left
untouched (always visible). Body-skin shapes are only matched by `manageSkin` components.

### Rules

```json
{
  "effect": "hidden",
  "priority": 10,
  "comment": "plates off in town while sheathed",
  "conditions": [ ... ]
}
```

| Key | Type | Default | Meaning |
|---|---|---|---|
| `effect` | `"hidden"` or `"visible"` | `"hidden"` | what happens when the conditions are true |
| `priority` | number | `0` | rules are tried highest first; equal priority keeps file order |
| `conditions` | array of conditions | `[]` | all must be true (AND). An empty list is always true |
| `comment` | string | | shown in the menu |

Rule ids are given automatically for the user file: `layer:<layerId>#<n>` and `<componentId>#<n>`, counted in
file order. Reordering rules in a definition changes the ids, so a player's disabled rules may move.

## How visibility is decided

For each **layer**, the first that applies wins:

1. a layer hotkey toggle (until the reset key),
2. the player's forced setting from the menu / user file (On or Off),
3. the first matching enabled rule, by priority,
4. the layer's `visible` default.

For each **component**:

1. the player's forced setting (On or Off),
2. the first matching enabled own rule, by priority,
3. if `followLayer`: the layer's result,
4. the component's `visible` default.

So a component's own rule beats its layer. In the Blackthorn example the boots belong to the plates layer but have
`"followLayer": false`, so they stay on in town when the plates go, and their own rule hides them at home.

A new state must hold for `fSwitchDelay` seconds before it fades, so quick flickers (bumping sneak) do not flash
the armor.

## Conditions

### Format

The format is OAR's, key for key, so conditions can be copied between OAR config files and OMR files:

```json
{ "condition": "IsSneaking", "negated": true, "requiredVersion": "1.0.0.0", "disabled": false, "comment": "..." }
```

- `negated`: invert the result.
- `disabled`: skip this condition (treated as true).
- `requiredVersion`: accepted and ignored.
- Form fields: `{ "pluginName": "Skyrim.esm", "formID": "13746" }` or `{ "editorID": "ActorTypeNPC" }`.
- Numeric fields: `"Comparison"` (`==`, `!=`, `>`, `>=`, `<`, `<=`) and `"Numeric value"`:
  `{ "value": 20 }`, `{ "form": <a global> }` or `{ "actorValue": "Health", "actorValueType": "Base" }`.

A condition OMR cannot read (unknown name, missing form, bad field) switches that **rule** off and logs why. It
never makes the whole file fail.

### Built-in (OAR names)

State: `IsWeaponDrawn`, `IsSneaking`, `IsInCombat`, `IsRunning`, `IsSprinting`, `IsSwimming`, `IsInAir`,
`IsAttacking`, `IsBlocking`, `IsOnMount`, `IsBeingRidden`, `IsOverEncumbered`, `IsTrespassing`, `IsGhost`,
`IsSummoned`, `IsGuard`, `IsPlayerTeammate`, `IsChild`, `IsFemale`, `IsUnique`, `IsInInterior`.

Forms: `IsForm`, `IsActorBase`, `IsRace`, `IsClass`, `IsVoiceType`, `IsInFaction`, `HasPerk`, `HasSpell`,
`HasMagicEffect`, `HasMagicEffectWithKeyword`, `HasKeyword`, `IsWorn`, `IsWornHasKeyword`, `IsEquipped`,
`IsEquippedHasKeyword`, `IsWornInSlot`.

Places and world: `IsInLocation` (also counts parent locations, like OAR), `IsParentCell`, `IsWorldSpace`,
`LocationHasKeyword` (current location only, like OAR), `LocationTreeHasKeyword` (**OMR only**: current location or
any parent; use it for "anywhere in a city", including inside its houses), `CurrentWeather`.

Numbers: `Level`, `Scale`, `Height`, `Weight`, `CurrentGameTime` (hours 0-24), `FactionRank`, `InventoryCount`,
`LifeState`, `SitSleepState`.

Other: `IsMenuOpen` (`"Menu name"`).

Logic: `AND`, `OR`, `XOR` (each with `"Conditions": [ ... ]`), and `PLAYER` (evaluate the inner list on the player).

The exact fields of each are written to `Generated/OMRConditions.json`.

### `GameCondition`: every vanilla condition function

Anything the Creation Kit can test (GetInCurrentLocType, GetActorValuePercent, IsInDialogueWithPlayer,
WornHasKeyword, GetQuestCompleted, GetStage...) works through `GameCondition`. The game itself evaluates it.

One-line text form, as written in the Creation Kit:

```json
{ "condition": "GameCondition", "text": "GetInCurrentLocType LocTypeDwelling == 1" }
{ "condition": "GameCondition", "text": "GetActorValuePercent Health < 0.3" }
```

Structured form:

```json
{ "condition": "GameCondition", "function": "GetIsID",
  "params": [ { "pluginName": "Skyrim.esm", "formID": "7" } ],
  "Comparison": "==", "Numeric value": { "value": 1 } }
```

- Without a comparison, `== 1` is assumed (the usual "is true" test).
- Parameters can be numbers, editor IDs, `{ pluginName, formID }`, actor value names (`Health`, `OneHanded`), or
  sex / axis words where the function expects them.
- `Generated/GameConditions.json` lists every function of **your** game version with its parameter names and types.

### Examples

`Examples/Conditions.examples.json` has one example of each style. A few common ones:

```jsonc
// weapon sheathed
{ "condition": "IsWeaponDrawn", "negated": true }

// anywhere in a city or town, including its houses and inns
{ "condition": "OR", "Conditions": [
  { "condition": "LocationTreeHasKeyword", "Keyword": { "editorID": "LocTypeCity" } },
  { "condition": "LocationTreeHasKeyword", "Keyword": { "editorID": "LocTypeTown" } }
] }

// inside a house, inn or dwelling
{ "condition": "OR", "Conditions": [
  { "condition": "GameCondition", "text": "GetInCurrentLocType LocTypeDwelling == 1" },
  { "condition": "GameCondition", "text": "GetInCurrentLocType LocTypeHouse == 1" },
  { "condition": "GameCondition", "text": "GetInCurrentLocType LocTypeInn == 1" }
] }

// at night (20:00 to 06:00)
{ "condition": "OR", "Conditions": [
  { "condition": "CurrentGameTime", "Comparison": ">=", "Numeric value": { "value": 20 } },
  { "condition": "CurrentGameTime", "Comparison": "<",  "Numeric value": { "value": 6 } }
] }
```

## Delays: wait before switching (e.g. at home)

A switch can wait a few seconds while conditions are true: enter your own house and the armor stays on for 5 s before its
layers fade away. Leave (or start a fight) before then and nothing changes. Delays are **added** to a definition: no
existing key changes meaning, and a file without them works as before.

Paste this into an existing definition (top level, next to `"layers"`):

```jsonc
"delays": [
  { "comment": "at home: keep the armor on for 5 s before undressing", "seconds": 5, "when": "hide",
    "conditions": [ { "condition": "LocationHasKeyword", "Keyword": { "editorID": "LocTypePlayerHouse" } } ] }
]
```

Or write `"delay"` straight on a layer or component: a number (`"delay": 3`: always) or the same object as above
(without `layers` / `components`, the owner is the filter):

```jsonc
{ "id": "plates", "name": "Metal plates", "order": 3,
  "delay": { "seconds": 8, "when": "hide",
             "conditions": [ { "condition": "LocationHasKeyword", "Keyword": { "editorID": "LocTypeInn" } } ] } }
```

| Key | Default | Meaning |
|---|---|---|
| `seconds` | 0 | how long the new state must hold before the component fades / transitions |
| `when` | `both` | `show`, `hide` or `both`: which direction waits (combat showing the plates stays instant with `hide`) |
| `conditions` | always | OAR-style conditions; the delay applies while they are true |
| `layers` | any | top-level entries only: only components of these layer ids |
| `components` | any | top-level entries only: only these component ids |
| `comment` | | shown in the log when the wait starts |

The first matching entry wins, checked in this order: components' `delay`, layers' `delay`, then `delays` in file order.
With no match the INI `fSwitchDelay` (0.15 s) applies. The menu shows `switching in Ns` on a waiting component. Delays decide
**when** a switch happens; rules still decide **what** is shown, so the "at home" rule that hides the layer stays as it is.
Transitions (portal, fade) play when the wait ends. Example: `Examples/Delays.example.json`.

## Undress sequence (e.g. at home)

With an `undress` block, components that turn hidden while its conditions are true come off **one part after another**
instead of all fading at once. Like `delays`, it is only **added** to a definition; nothing else changes.

Paste this into an existing definition (top level, next to `"delays"`):

```jsonc
"undress": {
  "conditions": [ { "condition": "LocationHasKeyword", "Keyword": { "editorID": "LocTypePlayerHouse" } } ]
}
```

That is all: your rules still decide **what** comes off (the layers your "at home" rules hide), `delays` decide **when**, and
`undress` decides **how**. Default order: `head` > `hands` > `feet` > `top` > `bottom`. A part only gets a step when
something of it turns hidden at that moment: a hood already hidden (e.g. by a city rule) gives no head step.

Each step:
1. sends its animation event (`OMR_UndressHead`, `OMR_UndressHands`, `OMR_UndressFeet`, `OMR_UndressTop`,
   `OMR_UndressBottom`) to the player;
2. fades its components at `take` seconds (the moment the hands take the piece);
3. lets the next step start after `duration` seconds.

**Animations are optional.** They come from OMR's "Extra animations" option (needs a Pandora run). If the event cannot play
(not installed, Pandora not run, first person, or the player cannot play it right now, e.g. sitting), the step
**fades only**, with the same timing, and the log says so once. Your JSON stays the same either way.

Which part a component belongs to: its `"undress"` key if written (`"head"`, `"hands"`, `"feet"`, `"top"`, `"bottom"`, a
custom part, or `false` / `"none"` to keep it out of the sequence), else guessed from its id and shape names (helm/hood/
diadem/mask -> head; glove/gauntlet/bracer -> hands; boot/shoe/greave -> feet; skirt/pants/legging/tasset/bustle -> bottom),
else from its slots, else `top`. The menu shows each component's part (`undress: top`). Write `"undress"` on a component
when the guess is wrong, e.g. a skirt shape named `cloth01`:

```jsonc
{ "id": "cloth01", "layer": "leather", "shapes": ["cloth01"], "undress": "bottom" }
```

Optional keys of the block:

```jsonc
"undress": {
  "conditions": [ ... ],                             // empty or missing: always
  "order": [ "head", "hands", "feet", "top", "bottom" ],
  "steps": {
    "top":    { "event": "OMR_UndressTop", "take": 1.2, "duration": 2.6, "fade": 0.2 },
    "skirt":  { "event": "MyMod_SkirtOff", "take": 1.0, "duration": 2.2 },   // a custom part (another mod's animation)
    "hands":  { "event": "" }                                                // "" = this part fades only
  }
}
```

Defaults (seconds): head 0.8 / 1.6, hands 0.9 / 1.8, feet 1.0 / 2.0, top 1.2 / 2.6, bottom 1.4 / 2.8 (`take` / `duration`),
fade 0.2-0.25. Components that turn hidden later (another delay) are queued after the steps already running. If a
component turns visible again mid-sequence (you leave, a fight starts), it stops waiting and its step's animation is not
started. Transitions (portal) do not play for components that come off in a sequence. INI: `[Definitions] bUndress`,
`bUndressAnimations`. Example: `Examples/Undress.example.json`.

**Pieces in the hand and on the floor (0.3.7, experimental, visual only).** When a step's animation played, what it takes off is held
in the right hand at `take` and dropped in front of you at `drop` (seconds into the step; defaults head 1.25, hands 1.2,
feet 1.35, top 1.6, bottom 1.9; missing or earlier than `take` = `take` + 0.45). What is shown, per component:

1. its `"groundModel"` (a NIF path as in the CK, relative to `meshes\`), if written;
2. else the item's own ground model (the ARMO world model) when the step takes the **whole** item off (every shown
   component of that item is in this step or already hidden);
3. else a **frozen copy** of exactly the step's shapes: they are copied at the pose of that moment, held in the hand, and
   fold while they fall (a top's sleeves across the chest, trousers folded at the hips) and lie down; head and feet pieces
   stay upright.

```jsonc
{ "id": "cape", "layer": "leather", "shapes": ["cape*"], "undress": "top", "groundModel": "Armor\\MyMod\\CapeGND.nif" }
```

Nothing is unequipped, placed or saved: the pile is a picture. It goes when those components are shown again, when you
change cell and on load. When a drop is made the worn piece goes at once (no fade); without an animation (fade-only
steps, first person) there is no drop. INI: `[Definitions] bUndressDrops`, `bUndressFrozenCopies`.

**Getting dressed again (0.4.0).** What an undress sequence took off can be put back on, piece by piece
in the reverse order (bottom, top, feet, hands, head), with the dressing animations (after a Pandora run; otherwise
each piece fades in). Only pieces the sequence took off come back; your own Always show / Always hide still wins.
Redressed pieces stay on while you stay in that cell; after you leave, the rules decide again as before.

- **At an exit door** (off by default: set `bDoorWarning = 1` in `OpenMeshReplacer.ini`, section `[Definitions]`;
  with 0 the doors are not hooked at all): while pieces you took off still lie in their pile, activating a
  load door asks first. **Get dressed**: walk back to the pile yourself and stand still
  within about 1.5 m; the dressing starts, then go back and use the door again. **Leave anyway**: the door opens as
  before and the rules decide outside. **Stay**: nothing happens. Without a pile (after a load, for example) the first
  choice is **Get dressed here**. Doors activated by scripts or other mods, and doors during combat, are not stopped.
- **Test key Num-** puts everything back on at once, wherever you stand (temporary, for testing).

**The OMR animations** (installer option "Undress animations (needs a Pandora run)"; not part of this repository):

1. Choose the option in the installer. It holds
   `meshes\actors\character\animations\OpenMeshReplacer\` with `FNIS_OpenMeshReplacer_List.txt`, the five clips
   `omr_undress_head/hands/feet/top/bottom.hkx` and (0.4.0) the five redressing clips
   `omr_dress_bottom/top/feet/hands/head.hkx` (one set for both sexes), and
   `meshes\actors\character\behaviors\FNIS_OpenMeshReplacer_Behavior.hkx`.
2. Run Pandora (or Nemesis / FNIS): it links `FNIS_OpenMeshReplacer_Behavior.hkx` into the character behavior, which
   registers `OMR_UndressHead`, `OMR_UndressHands`, `OMR_UndressFeet`, `OMR_UndressTop`, `OMR_UndressBottom` and (0.4.0)
   `OMR_DressBottom` ... `OMR_DressHead` as basic animations that play once and return to the idle. **Updating from
   0.3.x: run Pandora again**, or the redressing steps fade only (the undress clips keep working either way). Pandora's Engine.log must **not** say
   `Scan FNIS Animations > OpenMeshReplacer in defaultmale > FAILED` (that means the behavior file is missing).
3. In game the log says `[Undress] the player's behavior has all 10 OMR undress and dress animations`. A step whose event still does
   not play is logged once (with the reason) and fades only.

## Transitions (conjuration portal)

Nothing plays unless the definition has a `transitions` block (the log says `no "transitions" block` at load otherwise).
A definition, a layer or a component can play a **conjuration-style transition** when its armor appears or goes: a vanilla
(or your own) art object, such as the summon portal, plays around the character, and the armor's own material fades or
dissolves inside it. There is **no effect shader**: the armor is never tinted (not blue like a bound weapon).

```jsonc
"transitions": {
  "onShow":    { "art": { "pluginName": "Skyrim.esm", "formID": "3F811" }, "duration": 3.5, "revealAt": 0.333,
                 "dissolve": { "mode": "fade", "duration": 1.5 } },
  "onHide":    { "art": { "pluginName": "Skyrim.esm", "formID": "3F811" }, "hideAt": 0.2,
                 "dissolve": { "mode": "fade", "duration": 1.0 } },
  "onEquip":   { "art": { "pluginName": "Skyrim.esm", "formID": "3F811" }, "revealAt": 0.333 },
  "onUnequip": { "art": { "pluginName": "Skyrim.esm", "formID": "3F811" } }
}
```

| Event | When | Where it can be written |
|---|---|---|
| `onShow` (alias `onLayerOn`) | a component turns visible (its layer / rules / menu) | top level, a layer, a component |
| `onHide` (alias `onLayerOff`) | a component turns hidden | top level, a layer, a component |
| `onEquip` | an item of the definition is equipped; its shown components start hidden and appear inside the portal | top level only |
| `onUnequip` | an item of the definition is unequipped; the portal plays, the engine removes the item at once | top level only |

A component uses its own `onShow` / `onHide`, else its layer's, else the top level's. `"onShow": false` turns it off
there (nothing inherited).

| Key | Default | Meaning |
|---|---|---|
| `art` | none | art object (ARTO): `{ "pluginName", "formID" }` or an editor ID. Vanilla: `3F811` SummonTargetFX (portal, its sounds are in the NIF), `6DE87` SummonValorTargetFX (ghostly) |
| `duration` | 3.5 | seconds the art object lives |
| `scale` | 1.0 | 0.5.0. Size of the art, times the player's `fEffectScale`. Smaller, it is raised so that its middle stays at the same height (not with `attachNode`: it shrinks towards that node). Sounds and light are unchanged |
| `attachNode` | none | node of the character to attach the art to (e.g. `NPC Pelvis [Pelv]`); none = the character |
| `revealAt` (show) / `hideAt` (hide) | 0.333 with art, else 0 | seconds after the switch before the armor starts to fade (the portal opens first) |
| `dissolve.mode` | `fade` | `fade`: material alpha. `dissolve`: alpha test, the threshold rises from the shape's own value to 255, so pixels with low diffuse alpha go first (needs a noise pattern in the diffuse alpha and an alpha property on the shape; shapes without one fade instead) |
| `dissolve.duration` | INI `fFadeInSeconds` / `fFadeOutSeconds` | fade / dissolve time |
| `event` | none | animation graph event sent to the character when the transition starts (optional gesture) |

The same art object is not started twice within 0.5 s, so several components switching together get one portal. Physics
files switch when the transition starts. NPCs play them too since 0.5.0 (`[Actors] bActorAnimations`), without the fade. `[Definitions] bTransitions = 0` turns all transitions off (plain INI fade).
Example: `Examples/Transitions.example.json`.

## Bundles: one worn item for a many-piece outfit

The reverse of splitting one mesh: an outfit that ships as 10-20 separate items (helm, cape, pauldrons, belt, boots,
leggings, ...) becomes **one item to equip**, and OMR shows or hides each original piece by your rules. The outfit's mod is
not changed and needs no update; no ESP is needed.

```jsonc
"armors": [ { "form": { "pluginName": "CoolOutfit.esp", "formID": "801" }, "comment": "Cuirass: the carrier" } ],
"bundle": {
  "carrier": { "pluginName": "CoolOutfit.esp", "formID": "801" },   // optional: default the first of "armors"
  "members": [
    { "form": { "pluginName": "CoolOutfit.esp", "formID": "802" }, "component": "helm",  "layer": "combat" },
    { "form": { "pluginName": "CoolOutfit.esp", "formID": "803" }, "component": "cape",  "layer": "travel" },
    { "form": { "pluginName": "CoolOutfit.esp", "formID": "804" }, "component": "boots" }
  ],
  "stats": { "armorRating": "sum", "weight": "sum", "value": "carrier", "keywords": "merge" }
}
```

How it works: at game start OMR adds every member's own armor addons (ARMA) and biped slots to the carrier, exactly as an
outfit built as one item in the Creation Kit would have them. The engine then attaches every piece's mesh when the
carrier is equipped, each in its own slots, so SMP physics, first person, hair and the skin under hidden pieces all work
as for any armor. Members are no longer needed in the inventory.

- `members[].component` makes a component that covers **all meshes of that member** (no shape names needed); `layer`
  puts it on a layer. A component written in `components` with the same id wins. Any component can also use
  `"fromArmor": <form or list>` or `"addons": [<ARMA forms>]` instead of (or with) `shapes`. Shape names still work for
  finer parts inside a member.
- `stats`: `armorRating`, `weight`, `value`: `"carrier"` (default, the carrier's own) or `"sum"`. `keywords`: `"carrier"`
  (default) or `"merge"` (the members' keywords added, e.g. `ArmorHeavy`, `ClothingRich` for conditions and perks).
- The carrier now holds all the members' slots: equipping anything else in one of them takes the carrier off, as with any
  armor. Two members on the same slot are logged (`[Bundles] ... uses slot(s) ...`): one of the two meshes may not show.
- Form edits are made once at game start: after changing a `bundle`, restart the game (the menu's Reload does not redo them).
  `[Definitions] bBundles = 0` turns bundles off. Example: `Examples/Bundle.example.json`.

## Texture sets (runtime)

A component can switch its shapes to other textures at runtime: automatically by conditions, or by choice in the menu.
No ESP is needed. There are two ways to get texture sets, and an author's JSON always wins over detection.

### 1. Detected name variants (no JSON work)

OMR reads every shape's own textures at runtime and looks, **per shape and strictly by file name**, for variants next to
them. A shape whose diffuse is `<folder>\<name>[_d].dds` has the variant `black` when `<folder>\<name>_black[_d].dds`
exists:

| Shape | Its diffuse | Variant `black` uses | Variant `gold` uses |
|---|---|---|---|
| `breastplate` | `breastplate_d.dds` | `breastplate_black_d.dds` (+ `breastplate_black_n.dds`, `_m`, ... if they exist) | `breastplate_gold_d.dds` |
| `backplate` | `backplate_d.dds` | `backplate_black_d.dds` | (none: keeps its own) |
| `harness_buckles` | `buckles_d.dds` | (none: keeps its own) | (none: keeps its own) |

- Each map follows the same rule (`<name>_n` -> `<name>_black_n`); a map the variant lacks keeps the shape's own file.
- A shape with no variant diffuse is **never** given another shape's textures: it keeps its own.
- The menu lists a component's variants with how many of its shapes have them (`black (2/3 shapes)`). Click one to use it
  (saved in `User/<file>`).
- Found in the shapes' folders: loose files (Data\textures, MO2 mod folders included) and the paths of TXST records (which
  also finds variants packed in BSAs). Using a variant checks the files through the game's file system (loose and BSA).

### 2. Texture sets written in JSON (authors and patchers)

Write `textureSets` on a component. **When a component has its own `textureSets`, the menu shows only those** and no
detected variants (`"detectTextures": true` on the component shows both; top-level `"detectTextures": false` turns detection
off for the whole file). Three kinds of entry, mixed freely:

```jsonc
"textureSets": [
  // a) a name variant, per shape (rule above): the simplest for a mod that ships <name>_<colour> files
  { "id": "black", "name": "Black", "variant": "black" },

  // b) exact paths per slot; only the slots given change, the rest keep the shape's own. With "shapes" for one shape.
  { "id": "gold", "name": "Gold plates", "shapes": ["breastplate", "backplate"],
    "textures": { "diffuse": "BlackthornArmor\\breastplate_gold_d.dds", "normal": "BlackthornArmor\\breastplate_gold_n.dds" } },

  // c) a TXST record (all slots from it)
  { "id": "city", "name": "Dark in towns", "txst": { "pluginName": "Blackthorn.esp", "formID": "A40" },
    "priority": 10, "conditions": [ { "condition": "LocationTreeHasKeyword", "Keyword": { "editorID": "LocTypeCity" } } ] }
]
```

| Key | Meaning |
|---|---|
| `id`, `name` | id (menu, user file) and label |
| `variant` | per-shape name variant: `<name>_<variant>[_suffix].dds` for each shape and map (see 1) |
| `textures` | paths per slot. Slots in NifSkope order: `diffuse` (0), `normal` (1), `glow` / `subsurface` (2), `height` / `parallax` (3), `environment` / `cubemap` (4), `envMask` (5), `multilayer` / `inner` (6), `specular` / `backlight` (7), or `"0"`..`"7"`. Paths with or without `textures\`. Applies to every shape of the component unless `shapes` narrows it, so give per-shape paths with one entry per shape |
| `txst` | a TXST form |
| `shapes` | only these shapes of the component (patterns as in `components[].shapes`) |
| `conditions` | OAR-style conditions: used while true. Without `conditions` a set is used only when chosen in the menu / user file, or as `default` |
| `priority` | highest first among sets with conditions |
| `default` | used when no set with conditions matches (instead of the NIF's textures) |

Which set a component uses: the menu / user file choice (`own textures` = the NIF's, or a set), else the first set with
true conditions, else the `default` set, else the NIF's own textures. A change waits until the component is fully shown
or hidden (never mid-fade). Body skin shapes are never touched; other actors with the same armor keep theirs. A slot only
shows if the shape's shader uses it (a glow map needs the NIF's Glow Map flag): OMR changes textures, not shader flags.
`[Definitions] bTextureSets = 0` turns it all off. `Generated/` templates list each component's `currentTextures`, a
starting point for writing sets. Full example: `Examples/TextureSets.example.json`.

## Physics files per component

Needs Faster HDT-SMP with its `DynamicHDT` Papyrus script (`Scripts/DynamicHDT.pex`). Without it OMR logs one line
and the meshes keep the physics file their NIF names; layers work as usual.

For every worn addon (one NIF part) of an OMR armor, OMR looks at the components that have `physics` and own at least
one shape of that addon:

1. of those, the ones that are shown count (fading in or out counts as shown);
2. the highest `priority` names the wanted file; on a tie, the first in the file;
3. none shown: the addon's own file (the NIF's `HDT Skinned Mesh Physics Object`, read from the addon's model file, as
   Faster HDT-SMP does); if that cannot be found, the current file stays;
4. when the wanted file changes, OMR calls `DynamicHDT.ReloadPhysicsFile(player, addon, file, persist = false)`. Faster
   HDT-SMP carries bone poses with the same names over to the new system.

The switch happens once per change, never per frame, and again after every attach (equip, load). Nothing is stored in
the save. A missing file is logged once and the current file stays. Log lines start with `[Physics]`.

Example: the lace sets the bouncy file, the corset a held one, the plates a stiff one, with rising priorities, so
the outermost shown layer decides.

```json
{ "id": "lace_suit",    "layer": "lace",    "physics": { "file": "SKSE/Plugins/hdtSkinnedMeshConfigs/MyArmor_Lace.xml",    "priority": 10 }, "shapes": ["lace_*"] },
{ "id": "corset",       "layer": "leather", "physics": { "file": "SKSE/Plugins/hdtSkinnedMeshConfigs/MyArmor_Leather.xml", "priority": 20 }, "shapes": ["bodice"] },
{ "id": "chest_plates", "layer": "plates",  "physics": { "file": "SKSE/Plugins/hdtSkinnedMeshConfigs/MyArmor_Plate.xml",   "priority": 30 }, "shapes": ["breastplate"] }
```

The files should have the same bones, so the switch does not snap.

## User overrides and the PrismaUI menu

The author's file declares all its parts. The player's choices are saved separately in
`OpenMeshReplacer/User/<same file name>.json`, loaded on top of the author's file:

```json
{
  "layers":        { "plates": false },
  "components":    { "boots": true, "hood": false },
  "disabledRules": [ "layer:plates#2", "hood#1" ]
}
```

- `layers` / `components`: `true` = always on, `false` = always off, missing = Auto (rules decide).
- `disabledRules`: rule ids that are switched off.

You can edit this file by hand, or use the menu.

### The menu (needs PrismaUI)

Along the top:

- **Worn**: what you wear now. Each armour shows the Enabled switch (until 0.4.0: "Managed by OMR") and its layers with their pieces. Every
  row says shown or hidden and why (`your choice`, `rule: ...`, `layer Plates, ...`, `no rule applies`). Click a row
  to see Auto / Always show / Always hide explained, the reasons in order, the rules with a true / false dot per
  condition, and for a piece its texture choices. Worn items without a definition are listed with "create one".
- **Library**: every loaded definition file, with filters (worn, disabled, made here, needs attention), an Enabled
  switch per row, which file decides an armour when several list it (see below), your changes with **Reset my choices**, and Open / Edit / Copy and edit.
- **Workbench**: makes and edits definitions ([below](#create--edit-build-a-definition-in-game-038-experimental)).
- **Underlayers**, **Actors**, **Baskets** and **Body**: see [Underlayers and NPCs](#underlayers-and-npcs-044--045),
  [Baskets](#baskets-051) and [the body under hidden armor](#head-hands-feet-and-body-under-hidden-armor).
- **Settings**: the global values. Changes are written to `OpenMeshReplacer.ini`; those marked "restart" act after a restart.

The 0.3.8 menu is kept as `classic.html`: **Settings > Menu page > Classic** (or **New menu** in the classic menu)
chooses which one opens, from the next game start. With PrismaUI builds that offer its console interface, page
errors go to `OpenMeshReplacer.log`; the first time the menu opens it also logs a line `[Menu] {"cmd":"uiProbe",...}`
saying what this PrismaUI build could draw (transforms, PNG, fonts, SVG).

The rest of this section describes the classic menu.

- **Num5** (`iMenuKey`) opens and closes it; **Esc** closes it.
- A window you can move (title bar) and resize (edges and corners). **A− / A+** (or Ctrl + / Ctrl −) change the size of
  everything; the base size follows the screen height (1080p = 100 %, 1440p and 4K scale up). Position, size, zoom and
  the open sets are remembered in `OpenMeshReplacer/User/_menu.json`.
- Left: every loaded definition file (green dot: worn now). Right: one card per definition, like OAR's mod list; open
  as many as you like and edit them side by side. **Expand all / Collapse** and a **search** box (sets, layers,
  components, rule comments and conditions) help with many armors. **Worn only** hides components that are not on
  your worn items.
- Each layer: status dot (green shown, red hidden, yellow fading), its rules and, below them, its components. Each
  layer and component has an **Auto / Show / Hide** switch (Auto: the rules decide; Show / Hide: always, until you
  pick Auto again; in the `User/` file and in versions before 0.3.9 these are called on / off); each rule a switch, its
  effect and priority, a "true now" mark, and its conditions as a tree (OAR style).
- **Your own clicks act at once (0.3.9).** Show, Hide, Auto, a rule switched on or off, a layer hotkey and the Managed
  switch skip the waits that automatic changes have (`fSwitchDelay` and a definition's `delays`) and never start the
  piece-by-piece undress sequence. The fade, a portal or other effect and its timing still play. Afterwards the rules
  wait and undress again as configured. A click also ends a wait that was already running for that armor.
- **Why (0.3.9).** Next to each layer and component a small label says what decides its state now: `your choice`,
  `by hotkey`, `rule: <its comment>`, `layer <name>, ...` for a component that follows its layer, or `no rule applies`
  (the JSON's `visible` default). On worn armor, every condition of an opened rule has a dot: green true right now,
  red false, hollow for a disabled one; AND / OR groups have their own.
- **Reload JSON files** re-reads every definition and user file without restarting the game. **Clear layer hotkeys**
  shows only with `bLayerHotkeys = 1`. **Reset window** puts the window back in the middle.
- Changes apply at once and are saved to the `User/` file immediately.
- The menu also works while the game is paused (a message box or another menu is open): switches are saved at once,
  the armor itself changes when the game runs again. Menus underneath lose the mouse while it is open.

Without PrismaUI the log says `PrismaUI not installed: no menu`, and definitions, user files, rules and hotkeys work
the same.

### Enabled: switch a definition on or off (0.3.9; named "Managed by OMR" until 0.4.0)

Every definition file has its own **Enabled** switch (Library rows, the Worn card, the summary on the right; the classic
menu has it on each card). Switched off, OMR does not use that file: unless another enabled file lists the same armor
(below), everything it hid is shown again at once, the shapes get their own textures back, and the physics file goes back to the one the armor started
with (the one Faster HDT-SMP itself reports, or none). Your Auto / Show / Hide choices, switched-off rules and picked
textures stay in the `User/` file and apply again when you switch it back on; the rules then decide at once, without a
wait, and what they hide fades out with its usual effect. The switch is saved as `"managed": false` in `User/<file>`.

This is not the same as **Hide** on a layer or component: Hide means "always hidden", and OMR still manages the armor.

A **bundle** cannot be taken apart while the game runs: switched off, its pieces stay attached (all shown) until the game
restarts; after a restart it is the plain item. Switched on again in that state, it is put together at once, and shows
all of its pieces the next time it is equipped.

**Several files for the same armor.** Any number of files may list the same armors, for example `Conservative.json`
and `Skimpy.json` for one outfit, both installed, one enabled. Files are never merged. For each armor OMR uses exactly
one file:

1. only **enabled** files count;
2. the one with the highest top-level `"priority"` (default 0) wins;
3. on equal priority, the file that comes **first by file name**. OMR sorts the folder as `std::filesystem::path`
   does: character by character, so capital letters come before small ones (`Zeta.json` before `alpha.json`). The log
   says `armor ... is in A and B; using the higher priority (...)` at load. To make a choice that does not depend on
   names, give the files different priorities.

Switching the winner off hands the armor to the next one at once: what only the old file hid is given back on the next
frame, and the new file's rules decide. The Library shows, per file, `overridden by ...` or `partly overridden
(1 of 3)`, and the summary on the right names which file decides its armors and why (higher priority, or same
priority and first by name). Two files that are **bundles** for the same carrier item are a special case: only the
first one merged at game start is put together, and changing that needs a restart.

Since 0.3.9 the `User/` files are also no longer rewritten from scratch: choices for layers, components or rules that are
not in the definition at the moment (the author renamed something), and keys OMR does not know, stay in the file.

### Create / edit: build a definition in game (0.3.8, experimental)

The menu's second page, **Create / edit**, writes a definition file for you, so a first JSON no longer has to be typed
by hand. Wear the armor, open the menu, choose **Create / edit** and **New definition from the armor I am wearing**.
Five steps (the list on the left; jump between them freely):

1. **Armor and shapes.** Your worn items, grouped by plugin, each with the shapes of its 3D. Tick the items and the
   shapes to manage; unticked shapes are always shown. Body skin is listed but never managed. **Show the other armors
   of `<plugin>`** lists the plugin's other armors: tick variants that use the same shape names (colours, light / heavy)
   so they share the definition.
2. **Layers.** Add, name, reorder and delete layers, and choose whether a layer is shown when no rule matches.
3. **Components.** One per ticked shape to start with. Rename them, choose each one's layer, tick several to move them
   together or **merge** them into one piece, **split** a merged one, and switch off *follows its layer* for a piece
   that only obeys its own rules.
4. **Rules and conditions.** Add rules to a layer or to one component: *hide it* / *show it*, priority, a note, and the
   conditions. **Add a ready-made condition** has the common ones (weapon sheathed, sneaking, in combat, in a city or
   town, at home, indoors, at night...). **Add any condition** lists every OMR condition with its fields, AND / OR /
   XOR groups (conditions can be nested inside them) and `GameCondition` with a list of the game's functions. **NOT**
   is the tick box in front of a condition; **{ }** edits one condition as JSON.
   Forms are typed as an editor ID (`LocTypeCity`) or `Plugin.esp|FormID`.
5. **Save.** Name, file name and priority, a list of anything missing, and **Save and load it now**. The file is
   written to `Data/SKSE/Plugins/OpenMeshReplacer/` (with Mod Organizer 2: the overwrite folder) and loaded at once.
   Rules whose conditions OMR could not read are named. **Show the JSON** shows what will be written.

**Edit an existing file:** files made here have an **Edit** button and are saved over themselves. Any other file has
**Copy and edit**: it opens a copy that is saved under a new name with a higher priority, so an author's file is never
changed (comments are not copied). Keys the editor has no page for (`transitions`, `delays`, `undress`, `textureSets`,
`physics`, `bundle`...) are kept as they are; add those by hand.

Nothing is written before **Save**. Closing the menu keeps the unsaved work until the game is closed.

### Permanent mesh swap

Put each variant in its own component (for example `plates_gold` and `plates_dark`, both in the plates layer). Then:

- conditional: give `plates_gold` a `hidden` rule with `IsSneaking`; give `plates_dark` `"followLayer": false`,
  `"visible": false` and a `visible` rule with `IsSneaking`. Gold shows normally, dark replaces it while sneaking.
- permanent: in the menu set one to **Hide** and the other to **Show**.

Both variants must exist as shapes in the armor's NIF. OMR switches shapes; it does not load other NIFs. To change only
the textures of a shape, use [Texture sets](#texture-sets-runtime) instead of a second shape.

### Menu without PrismaUI (SKSE Menu Framework, 0.5.2)

A separate download, **OMR Menu for SKSE Menu Framework** (one DLL, no options),
adds Open Mesh Replacer to the Mod Control Panel of SKSE Menu Framework. Install OMR, SKSE Menu Framework and the add-on;
open the panel (F1 unless you changed it) and pick **Open Mesh Replacer**.

It has OMR's pages: **Worn armour**, **All definitions**, **Workbench** (make and edit definitions, with rules and
conditions), **Underlayers**, **Actors**, **Baskets**, **Body** and **Settings**. It sends the same commands and shows
the same state as the PrismaUI menu, so both can be installed and a change in one shows in the other. Only in the
PrismaUI menu: the tail's drag pad (the add-on has sliders), drag and drop, search, and an underlayer's one-click
conditions. The add-on is not part of this repository; its download contains its source.

### For other plugins: the API (0.5.2)

`OpenMeshReplacer.dll` exports one function, `OMR_RequestAPI`. The header `src/OMR_API.h` (copy it into your plugin; it
needs only the Windows headers) wraps it and says everything: another SKSE plugin gets the menu's **state** as JSON text
(every definition with its layers, pieces, rules and what is shown now and why, and the settings) and sends the menu's
**commands** as JSON text (`{ "cmd": "layer", "file": "...", "id": "...", "value": "on" }` and the others). Any thread,
caller-owned buffers, a version number. Answers ("reply") go only to the menu that sent the command. It works without
PrismaUI. The add-on above uses nothing else.

## Underlayers and NPCs (0.4.4 / 0.4.5)

Test features. More about them: [npcs.md](npcs.md) and [underlayers.md](underlayers.md). Examples: `Examples/Underlayers.example.json`, `DefinitionUnderlayers.example.json`,
`Actors.example.json`, `Actors.Ysolda.example.json`, `ManagedActors.example.json`, `BasketConfig.example.json`.

**Underlayers (0.4.4).** A mesh from any mod, worn under whatever you have on: it is not an item and takes no slot. OMR
loads the NIF, binds it to your skeleton and gives every vertex the weights of the body under it, so it moves as your
skin does. Menu: **Underlayers** (pick the mod, the armor, the shapes; "always" or "only under armour"; conditions).
Its shape is not fitted to the armor over it; `[Underlayer]` in the INI has an overlap report for that.

**Meshes from other armors, as part of an armor (0.4.5).** The same kind of mesh, but written in the armor's own
definition (`"underlayers"`), so everyone who wears that armor wears it: you and NPCs. Menu: **Workbench**, step 1,
"Meshes from other armours": copy one of your underlayers into the armor, or "Add a mesh from a mod" (mods, armors and
shapes, each list with a search field), and choose whether it is worn with the armor or only with one of its layers.

```json
"underlayers": [ { "nif": "BlackthornArmorDynamic\\armor_1.nif", "shapes": [ "lace_suit" ], "layer": "layer1",
                   "conditions": [ { "condition": "IsFemale" } ] } ]
```

**Definitions on NPCs (0.4.5).** An NPC that wears an armor with a definition gets the definition: your choices for the
armor in the menu, then its rules, layers and defaults, with the rules' conditions evaluated on that NPC. On NPCs a piece
is hidden or shown at once: no fades, delays, transitions, undress sequence, texture sets or physics files yet.
`"appliesTo": "player"` keeps a definition to you, `"npcs"` to everyone else. Children are never touched.

**Rules for groups of NPCs (0.4.5).** `OpenMeshReplacer/Actors/*.json`: a `target` (`scope`: `followers`, `npcs`,
`all`, plus conditions) and `when -> do` rules that hide or show whole worn pieces (by part, slot, keyword or form) or
layers and components of a definition. A rule acts only while its conditions hold. Keywords work as selectors: one on
the NPC (`HasKeyword`, what SPID distributes) or on a worn item (`IsWornHasKeyword`, what KID distributes).

**One NPC by hand (0.4.5).** Menu: **Actors**. "Scan" lists who is near, the one under your crosshair first; "Manage"
adds an NPC. A managed NPC gets its own switch per part, layer and component (Rules decide / Hidden / Shown), which wins
over everything else, and may have rules of its own (written by hand in `User/Actors.json`). An NPC the game made at run
time (id `FF...`) can only be managed until the game closes.

**Baskets.** Undressing into a Flower Basket, for you and for NPCs: see [Baskets](#baskets-051).

## Baskets (0.5.1)

Test feature, off by default. Drop a Flower Basket, anchor it, and you or an NPC can undress into it: the pieces are hidden
and a folded copy of each lies in the basket. The items stay equipped, unless a basket is set to undress you
[for real](#real-undressing-053). Nothing ever leaves an inventory.

### Set one up

1. Switch it on: menu, **Settings > Basket**, or `[BasketSpike] bBasketSpike = 1` in the INI. Restart the game. The page and
   the NPC part also need `[Actors] bActors = 1` (the default).
2. Drop a Flower Basket, sneak and activate it, and choose "Anchor basket". Anchor as many as you like. **Take it** (**Steal it**
   when it belongs to someone) picks it up instead, as the game does. Standing, activating it always takes it.
3. Activate the anchored basket to undress, and again to get dressed. Send a follower to it with the command key: it becomes
   the basket's owner and undresses; send it again and it gets dressed.
4. To let go of one: sneak and activate it, or **Release basket** on the Baskets page.

### What comes off

One choice per basket. It is the same for you and for every NPC that uses it, and counts from the next time it is used.

| Choice | What comes off |
|---|---|
| Automatic (default) | what the first JSON file with `"auto": true` that matches says; if there is none, the armour's own plan |
| The armour's own plan | the first [`"basket"` profile](#in-the-armours-own-definition) of the armour whose place fits; an armour without one: everything |
| Everything | every worn item |
| A JSON file | what that file says |

Each basket has its own choice, also when several stand next to each other: name them, or give them a colour, to tell them
apart. The name (or the group's) also shows in the game when you look at the basket.

The basket's name, colour, group, choice and owner are kept **in the save**. The JSON files are ordinary files: every save and
any number of baskets can use them.

### Groups

Baskets that should do the same go into a group: **Group > New group** on one basket's page, then pick that group on the
others, or add them on the group's own page. What comes off is then chosen once, in the group. A basket in it is set to **As
its group**; give one another choice and it does that instead, and stays in the group. A basket without a colour shows the
group's. Take a basket out, or delete the group, and it goes on doing what it did.

### By hand (0.5.6)

The steps to the basket and the procedural animations are the newest part and less tested than the rest. When the hands have taken a piece off, they carry it to the basket, folding it on the way, bend down and lay it on the pile. This is worked out while it
happens, from where the basket really stands, so it goes with the premade undress clips and also without them (no Pandora run needed for this part). For you and for NPCs.

- **Where to stand:** 30 to 52 units from the middle of the basket, farther from a big one (at scale 3 about 55 to 80, by its side). Up to about 130 you (or the NPC) step up to it first, or back from it when too near, once and only if nothing solid is in the way. Farther away, or
  with the basket on a table, the pieces fly into it as before.
- **It also flies** in first person, with a weapon drawn, while sneaking, sitting or fighting, and on other game versions than 1.6.1170 and 1.7.99 or later.
- Walk off or draw a weapon in the middle of it: the hands let go, and the piece still arrives.
- **Getting dressed** is the same in reverse: up to the basket, the hands take a piece out, it unfolds on the way up and is on the body when they get there. A piece that
  lies there as a ground model (an item without a definition, or after loading a save) does not unfold.
- Off: **Settings > Basket > Put clothes in and take them out by hand**, or `[BasketSpike] bBasketCarry = 0`.

### How big the pieces are

Worked out for you: the pieces lie folded on one pile, each as big as the width of the basket allows and never bigger than it is
worn. The pile may stand out over the rim. Since 0.5.6 a new piece always lies on top. When a piece goes, the others settle. A basket takes twelve steps (body
parts of one armour each).

When that is not right, give a number: 1 is as it fits, 1.5 half as big again, 0.7 smaller (0.25 to 4). The first of these that
is there counts:

1. your own setting for the armour: menu, **Library**, pick the armour, **In a basket**
2. `"basketSize": 1.2` at the top level of the armour's definition, for authors
3. `"size": 1.2` in the basket's JSON file, or **Size in the basket** in its editor

A change shows in a basket that is in use as soon as the menu is closed. A bigger basket holds bigger pieces: **Settings > Basket >
Anchored basket scale**, for baskets anchored from then on.

### With the menu

1. Open the menu and go to **Baskets**. The basket you last looked at is first in the list.
2. Give it a name if you like (Enter or a click elsewhere keeps it).
3. Under **What comes off** click a choice, or **New JSON for this basket**.
4. In the editor, type a name for the file and mark body parts, layers or single pieces:
   - **Comes off**: only what is marked so comes off. With nothing marked so, everything does.
   - **Stays on**: never comes off, also when its layer or body part does. This always wins.
   - **Not named**: the file says nothing about it.

   The line under the name says in words what the file will do.
5. **Save and use it for ...** writes the file and picks it for that basket.

Only the plates: mark the armour's plate layer "Comes off". Everything but the lace: mark the lace layer "Stays on" and nothing
else. **Copy** next to one of the armour's own profiles starts a file with that profile's choices.

"Use it for: Every basket on Automatic" makes the file the default for all baskets without a choice of their own.

### By hand

Put a file ending in `.json` into `Data/SKSE/Plugins/OpenMeshReplacer/Baskets/` (make the folder if it is not there), then click
**Read files again** on the Baskets page, or restart the game. Only the plates come off:

```json
{
  "name": "Plates only",
  "auto": false,
  "take": { "layers": ["plates"] }
}
```

Then pick it for a basket in the menu. To use it without the menu, write `"auto": true`: every basket you chose nothing for
uses it.

Everything but the lace and what is on the head:

```json
{
  "name": "Keep the lace",
  "auto": false,
  "keep": { "layers": ["lace"], "parts": ["head"] }
}
```

The plates without the shoulders, for every basket on Automatic, but only in a player home:

```json
{
  "name": "At home",
  "auto": true,
  "priority": 10,
  "match": {
    "conditions": [ { "condition": "LocationHasKeyword", "Keyword": { "editorID": "LocTypePlayerHouse" } } ]
  },
  "take": { "layers": ["plates"] },
  "keep": { "components": ["pauldrons"] }
}
```

| Key | Default | Meaning |
|---|---|---|
| `name` | the file's name | shown in the menu |
| `id` | the file's name | what a save remembers. Renaming the file changes it, unless you write one |
| `take` | everything | what comes off: any of the four lists below |
| `keep` | nothing | what stays on; wins over `take` |
| `auto` | `true` | `true`: baskets on Automatic may use it. `false`: only baskets you pick it for. Files made in the menu say `false` |
| `match` | every basket | for `auto`: `"conditions"` ([the usual ones](#conditions), asked of whoever uses the basket) and `"base"` (the basket's base form) |
| `priority` | 0 | for `auto`: the highest that matches is used |
| `access` | `"anyone"` | `"owner"`: of the NPCs only the basket's owner may use it. You always may |
| `interrupt` | `["combat"]` | NPCs get dressed when a fight starts. `[]`: they do not |
| `size` | 1 | how big the pieces lie in the basket, times [what fits](#how-big-the-pieces-are). An armour's own size wins |
| `undressMode` | `"visual"` | `{ "player": "real", "npcs": "visual" }` or `{ "everyone": "real" }`: the items are also unequipped ([Real undressing](#real-undressing-053)). `"real"` alone (the form of 0.5.3) is about you only. A choice in the menu, for the basket or its group, goes first |

`take` and `keep` hold any of these lists:

| List | Names | Where to find them |
|---|---|---|
| `layers` | layer ids of an armour's definition | the `"layers"` block of its JSON (`"id"`, not `"name"`) |
| `components` | component ids | its `"components"` block, or "Single pieces" in the menu's editor |
| `parts` | `head`, `hands`, `feet`, `top`, `bottom`, or a part an armour names itself | the component's `"undress"`, else guessed from its names |
| `slots` | biped slots, `32` | whole items by the slots they fill; only by hand |

- Ids differ between armours: `plates` in one can be `plate` in another. A file can name several; what an armour does not have is ignored.
- An item without an OMR definition has no layers. It goes as a whole, by `parts` or `slots`, or stays on
  ([Armour without a definition](#armour-without-a-definition)).
- Components with `"undress": false`, and those you set to "Always show" or "Always hide", are not taken by a file that names
  layers, components, parts or slots.
- Editing a hand-written file in the menu keeps the keys the editor does not show, but drops comments. The file as it was is kept
  as `<name>.json.bak`.
- Mod Organizer 2: files made in the menu land in *Overwrite*.

`Examples/BasketConfig.example.json` has every key with comments (`//` comments are allowed in these files).

### In the armour's own definition

For authors: a `"basket"` list in the armour's definition is the default for whoever wears it. The first profile whose
`conditions` hold is used; one without conditions fits everywhere, so it goes last. `take` and `keep` work as above, without
`slots`, and so does `"undressMode"` (0.5.3; for NPCs 0.5.4, same forms as in a basket file). NPCs use it too since 0.5.1; until then they took off everything.

```json
"basket": [
  { "id": "home", "name": "At home", "keep": { "layers": ["lace"] },
    "conditions": [ { "condition": "LocationHasKeyword", "Keyword": { "editorID": "LocTypePlayerHouse" } } ] },
  { "id": "elsewhere", "name": "Travelling", "take": { "layers": ["plates"] } }
]
```

More of these: `Examples/Basket.example.json`.

### Armour without a definition

Since 0.5.2, experimental. Until 0.5.1 your basket took only armour that has an OMR definition; NPCs
already undressed everything.

A worn item without a definition comes off as a **whole item**, with the body part its slots say: what is on the head
first, then the hands, the feet, the body, the legs. It is held, folded and laid into the basket like any other piece,
and put back on when you dress. Splitting one mesh into pieces still needs a definition.

- An outfit in one item that also covers the feet (slots 32 and 37): the boots clip plays first, then the whole outfit
  comes off with the top, as one piece.
- A basket's JSON reaches such items by `parts` and `slots`.
- Left alone: items [the keep list](#the-keep-list-what-never-comes-off) names, an armour whose definition you switched
  off ("Enabled"), and helmets and hoods with `bManageHeadgear = 0`.
- Outside a basket session nothing changes: OMR does not touch armour without a definition.
- Off: `[Definitions] bUndressUndefined = 0`.

### The keep list: what never comes off

Since 0.5.2, experimental. Some worn items are not clothes: a wig, ears, a piercing, an effect item.
The files in `Data/SKSE/Plugins/OpenMeshReplacer/Keep/` name them, and what they name **stays on** when you or an NPC
undress into a basket or by a script. It wins over every `take`. It does not change an armour's rules, and your own
"Always hide" in the menu still wins.

OMR ships `Keep/OMR.json`: items with the keyword `SexLabNoStrip`, `dxWearWhenStripped` or `WearHair`, five wig packs by
plugin name, and the slots 50, 51 and 61. Do not edit it (an update replaces it); put your own into a second file. All
files count together.

```jsonc
{
  "name": "Mine",
  "appliesTo": "all",                     // "all" (default), "player" or "npcs"
  "keep": {
    "keywords":   [ "SexLabNoStrip" ],    // an item with one of these keywords (editor id, or a form)
    "forms":      [ { "pluginName": "MyPiercings.esp", "formID": "801" } ],   // exactly this armour
    "plugins":    [ "KS Wigs.esp" ],      // every armour of this plugin
    "slots":      [ 35, 36 ],             // an item on ONE of these slots (31 would keep every helmet too)
    "parts":      [ "head" ],             // "head", "hands", "feet", "top", "bottom", or an armour's own part
    "layers":     [ "lace" ],             // armour with a definition: components in a layer of this id
    "components": [ "choker" ]            // armour with a definition: components of this id
  }
}
```

- `keywords`, `forms`, `plugins` and `slots` keep a **whole item**, with every component. `parts`, `layers` and
  `components` keep single components (and, by `parts`, whole items without a definition).
- A keyword, form or plugin your game does not have is skipped.
- To tag an item yourself, give it a keyword with Keyword Item Distributor (`Keyword = SexLabNoStrip|Armor|KS Wigs.esp`
  in a `<name>_KID.ini`), or name its plugin or form in a keep file, which needs nothing else.
- Read at game start and by **Read files again** / **Reload JSON files**. The log says why an item stays on:
  `[Keep] '...' stays on when you undress: keyword sexlabnostrip (OMR.json)`.
- Off: `[Keep] bKeepFiles = 0`; only the keywords: `bKeepKeywords = 0`.

`Examples/Keep.example.json` has every key with comments.

### Real undressing (0.5.3)

For **you** since 0.5.3, for **NPCs** since 0.5.4 (experimental). You choose it for each basket or group; nothing is unequipped otherwise.

A visual undress hides the armour but leaves it equipped, so another mod that looks at the slots still sees you dressed. A
basket can also take the items off for real: menu, **Baskets**, **How they undress**: **Really**, for everyone, or for you and
NPCs separately (or `"undressMode"` in the basket's file or in a profile of the armour's own `"basket"` plan). You see the
same sequence; when it has ended, the items are unequipped. What decides: the basket's own choice, its group's, the file's,
the armour's plan, else visually.

For you:

- **They stay in your inventory**, and favourites stay as they are. If OMR is ever removed, you just put them on again.
- **They stay off until you get dressed from that basket**: also after leaving the place, saving and loading. You can wear
  something else meanwhile, and undress that into another basket.
- **Wearing one from the inventory** is stopped with a message that names the basket. `[BasketSpike] bRealBlockWear = 0`: wearing
  it takes it out of the basket instead. A second copy of the same item can always be worn. If something keeps putting an item
  back on, OMR gives in after the third time.
- **Pieces you keep on (0.5.5).** Skyrim can only unequip whole items. Pieces named by "Stays on" (`keep`) or by the keep list no longer
  hold their item: it is unequipped, and OMR shows those pieces without it until you are dressed again. They move with the body, but
  have no physics of their own, no texture set, and are not seen in first person; with RaceMenu body sliders they may not fit exactly.
  An item with any *other* part still on stays equipped, and OMR says so. `[BasketSpike] bRealKeepPieces = 0`: a kept piece holds its
  item, as in 0.5.4.
- Quest items are never unequipped.
- **The basket is lost, or far away:** menu, **Baskets**, **Get everything back**. What has no free place is only freed for wearing.
- After a load or a cell change the pile in the basket is made of the items' ground models; an item without one lies there unseen.
- Off altogether: `[BasketSpike] bRealUndress = 0`.

For NPCs:

> **WARNING: this changes what NPCs really wear.** Outfit managers, follower mods and the game's own AI may dress them again, or get
> confused. Quests and scripts that look at their clothes see them undressed. It is your game and your choice: save first, on
> a save you can go back to.

- **Items never leave their inventory**, and outfits are neither read nor changed. What each NPC wore is written down item by item
  (also in the save), and exactly that goes back on.
- **They get dressed again** when they use their basket again, when you leave the place, in a fight (unless the file says otherwise),
  when the basket is released, and after loading a save. Who is not near is dressed when you meet again.
- **An NPC that dresses itself** is undressed again, three times in a row at most. Then it keeps the item on, and a message says so.
- **Pieces you keep on** stay visible, as for you. Quest items are never unequipped; children are never touched.
- **Someone stays undressed:** menu, **Baskets**, **Dress all NPCs**.
- A rule's `"mode": "real"` (`Actors/*.json`) still only hides.
- Off altogether: `[BasketSpike] bRealUndressNpcs = 0`.

Scripts are told about you as about NPCs: `OMR.IsUndressed(Game.GetPlayer())`, `OMR.GetUndressMode` and the mod events
`OMR_UndressStart`, `OMR_Undressed`, `OMR_RedressStart`, `OMR_Redressed` (for baskets, visual and real).

### When it does not do what you expect

| What you see | Look at |
|---|---|
| A wig, ears or a piercing comes off | name it in a keep file, or tag it: [The keep list](#the-keep-list-what-never-comes-off) |
| An item stays on that should come off | the log: `[Keep] '...' stays on ...` or `[Basket] ... stays on: the keep list, ...` names the entry and its file |
| Too much or too little comes off | the basket's choice on the Baskets page. On Automatic, "here" marks the armour's profile that fits where you stand |
| Only the boots (or a few pieces) come off | the plan or file names layers whose other pieces are hidden already, plates in a town for example. To undress down to one layer, name what stays instead: `"keep": { "layers": ["lace"] }` without a `"take"` |
| The pieces are too small, or stick out too far | [How big the pieces are](#how-big-the-pieces-are); the log line `[Drop] '...' into basket` says what each measures and its size |
| "OMR: nothing to take off." | what the file names is hidden already, or this armour has no layer of that id |
| The file is not in the list | click **Read files again**; a file that cannot be read is named with the reason on the page and in the log |
| "Its file is gone" | the file was deleted or renamed. The basket works as Automatic until you choose again |
| An armour's profile is never used | a warning in the log: one of its conditions names something that was not found |

`SKSE/OpenMeshReplacer.log`: `[Actors] basket ... config '...'` and `comes off:` for NPCs, `[Basket]` for you. Script access:
`papyrus/OMR.psc` and the `OMR_*` mod events.

## Wear (0.5.7)

Your armour can show how worn it is. OMR only shows it: another mod decides how worn an item is, and OMR changes no stats. For the player only, for now.

| Stage | From | What it looks like |
| --- | --- | --- |
| Used | 25 % | less shine, first scuffs and stains |
| Worn | 50 % | rust, dents, cracked leather, first tears |
| Damaged | 75 % | more of all of it |
| Ruined | 95 % | rust and tears all over |

**Who decides.** [Equipment Durability System NG](https://www.nexusmods.com/skyrimspecialedition/mods/109899) needs no patch. It wears items out slowly by default (a few hundred hits for one piece); its own settings make it faster. An item improved
above its normal condition shows nothing until it falls below it. That mod only counts what can be improved at the armour workbench, so OMR adds a recipe for modded armour that has none, in memory, when the game starts. The page Wear names what is
still left alone.

**Tears** are openings in cloth and leather where the skin or another layer lies behind. The last layer over the chest and hips stays whole, unless you switch **Keep the chest and hips covered** off. Metal, gems and buckles never tear.

**Simple look**: only the colour changes. For slower systems, or when you like it better.

Try it: the small **dev** button in the menu opens a test panel with the stages and damage over time. Nothing there is saved.

### For armor authors

A file in `Data/SKSE/Plugins/OpenMeshReplacer/Wear/`, any name ending in `.json`. No definition is needed, and every key of an entry may be left out:

```json
{
  "armors": [ { "pluginName": "MyArmor.esp", "formID": "800" } ],
  "wear": [
    { "shapes": [ "skirt*", "sleeve*" ], "material": "cloth", "colour": "#6B5A48", "strength": 0.6, "tearColour": "#C8B070" },
    { "shapes": [ "throat_*" ], "tears": false }
  ]
}
```

| Key | Meaning |
| --- | --- |
| `armors` | which armour; left out: every armour. Enchanted copies count as well |
| `shapes` | names of shapes, `*` and `?`; left out: all. The first entry that fits counts |
| `material` | `metal`, `leather`, `cloth` or `fur`, when OMR guesses wrong |
| `colour`, `strength` | the colour the surface moves towards as it wears, and how far (0 to 1, 0.6 if left out). Also used by the simple look |
| `tearColour` | threads and edges of tears |
| `tears` | `false`: never; `true`: also where OMR would not |

**Reload files** in the menu reads them again.

### For other mods

`SetArmorWear` (0 new to 1 ruined), `SetArmorWearStage` (0 to 4), `ClearArmorWear` and `GetArmorWear` in [src/OMR_API.h](../src/OMR_API.h) (ask `OMR_API::HasWear` first) and in the script `OMR`; or the mod events `OMR_SetWear`,
`OMR_SetWearStage` and `OMR_ClearWear`, sent from the armour, which need neither. Nothing is kept in the save: after a load OMR sends `OMR_WearAsk`, then send your values again.

## Hotkeys

OMR is automatic by default: the JSON rules alone decide, and the layer keys do nothing. Set `bLayerHotkeys = 1` in
`[Hotkeys]` to use them for manual testing (an INI from before 0.2.7 has no such line, so it stays automatic).

DirectX scan codes in `[Hotkeys]` of the INI; `0` turns a key off.

| Key | Default | Action |
|---|---|---|
| `bLayerHotkeys` | 0 | 1 = the layer and reset keys below work; 0 = automatic only |
| `iLayerKey1..3` | Num7, Num8, Num9 | toggle the layer with `"order": N` on all worn OMR armor (overrides its rules) |
| `iResetKey` | Num4 | clear the toggles; layers follow their rules again |
| `iMenuKey` | Num5 | open / close the PrismaUI menu |

Hotkey toggles are not saved; menu settings are.

## INI settings

`Data/SKSE/Plugins/OpenMeshReplacer.ini`, written with comments on first start. On every later start OMR adds any
setting your file lacks (a newer version's), with its default value and comment, at the end of its section. Your own
lines and values are never changed.

| Section / key | Default | Meaning |
|---|---|---|
| `[Test] bFade` | 1 | fade alpha instead of popping |
| `[Test] fFadeOutSeconds` | 1.0 | fade-out time |
| `[Test] fFadeInSeconds` | 0.5 | fade-in time |
| `[Test] bFirstPerson` | 1 | also apply to the first-person armor |
| `[Test] bReplaceArmorSkin` | 1 | while pieces are hidden, use the race skin body instead of the body shape inside the armor (no seams) |
| `[Test] bHideWhenSheathed` | 1 | test mode only: hide while sheathed |
| `[Test] bHideWhenSneaking` | 1 | test mode only: hide while sneaking |
| `[Test] fSneakDelay` | 0.15 | test mode only: sneak must be held this long |
| `[Definitions] bTestHideAll` | 0 | 1 = old 0.1 test mode: hide **every** worn armor while sheathed / sneaking, ignoring definitions |
| `[Definitions] bWriteTemplates` | 1 | write `Generated/` templates for worn armor without a definition |
| `[Definitions] bManageHeadgear` | 1 | 0.5.0. 0 = OMR leaves every helmet, hood and circlet alone, and the hair with them (see [Helmets left to other mods](#helmets-left-to-other-mods)) |
| `[Definitions] fSwitchDelay` | 0.15 | seconds a new state must hold before it fades (JSON `delays` can make it longer) |
| `[Definitions] bTransitions` | 1 | play the definitions' `transitions` (portal art object, delayed fade / dissolve) |
| `[Definitions] fEffectScale` | 0.6 | 0.5.0. Size of the transitions' art (portal). 1 = as the game made it, for a whole summoned creature |
| `[Definitions] bUndress` | 1 | `undress` blocks take pieces off one part after another |
| `[Definitions] bUndressAnimations` | 1 | undress steps send their animation events (0 = fade only) |
| `[Definitions] iUndressMotion` | 0 | 0.5.6. Which undress and dress animations: 0 automatic (premade when Pandora has them, else procedural), 1 premade only, 2 procedural (worked out in the game, no Pandora; Skyrim 1.6.1170 and 1.7.99 or later). Menu: **Undressing > Which animations**. A definition's own animation event is always played as it is. If you change 1 to another value, restart once |
| `[Definitions] bUndressDrops` | 1 | animated steps show the piece in the hand, then on the floor (visual only) |
| `[Definitions] bUndressFrozenCopies` | 1 | pieces with no ground model drop as a frozen, folded copy (0 = no drop for them) |
| `[Definitions] bUndressUndefined` | 1 | 0.5.2. Your basket also takes worn items without a definition, as whole items ([Armour without a definition](#armour-without-a-definition)). 0 = only armour with a definition, as up to 0.5.1 |
| `[Definitions] bBundles` | 1 | `bundle` blocks merge several armors into one worn item (at game start) |
| `[Definitions] bTextureSets` | 1 | components' `textureSets` and the menu's texture choices change textures at runtime |
| `[Hotkeys] ...` | | see [Hotkeys](#hotkeys) |
| `[Physics] bEnabled` | 1 | components with `physics` switch their mesh's SMP file (needs Faster HDT-SMP with `DynamicHDT`) |
| `[BasketSpike] bBasketSpike` | 0 | **test only (0.4.1)**: the Flower Basket. Sneak + activate a dropped Flower Basket to anchor it; activate the anchored basket to undress into it (the undress animations; the pieces lie in it folded, on one pile), activate it again to get dressed. See [Baskets](#baskets-051). 0 = nothing is hooked, baskets are vanilla |
| `[Underlayer] bUnderlayers` | 1 | 0.4.4: underlayers (your own, and since 0.4.5 an armor definition's). 0 = none is loaded or worn |
| `[Underlayer] iOverlapReportKey` | 77 | key that writes an overlap report to `SKSE/OpenMeshReplacerOverlap.log` (also a button on the Underlayers page). 0 = none |
| `[Underlayer] bOverlapReportOnChange` | 0 | 1 = a report after every change of what you wear |
| `[Actors] bActorAnimations` | 1 | 0.5.0. NPCs play the portals and the undress / dress animations too. A piece switches inside the portal, without a fade. 0 = at once |
| `[Actors] bActors` | 1 | 0.4.5: definitions, rule files, the actors you manage by hand and the basket act on NPCs. 0 = only you, as before 0.4.5. Restart |
| `[Actors] iActorLimit` | 0 | 0 = every NPC near you that something applies to. A number = only the nearest so many (an NPC you manage by hand, or one undressed by a basket, always counts) |
| `[Actors] bActorSpikes` | 0 | 1 = extra `[Actors][spike ...]` log lines for development |
| `[Actors] sActorCategoriesOff` | | rule-file categories that are switched off, comma separated |
| `[BasketSpike] fBasketScale` | 1.5 | test only: scale of an anchored basket (0.5 to 3.0) |
| `[BasketSpike] bRealUndress` | 1 | 0.5.3. Baskets set to it also unequip your items ([Real undressing](#real-undressing-053)). 0 = for you always visual |
| `[BasketSpike] bRealUndressNpcs` | 1 | 0.5.4. The same for NPCs, where a basket or a script asks for it. Read the warning there. 0 = for NPCs always visual |
| `[BasketSpike] bBasketCarry` | 1 | 0.5.6. Both hands lay each piece into the basket ([By hand](#by-hand-056)). 0 = it flies there. Switching it on needs a restart |
| `[BasketSpike] bRealKeepPieces` | 1 | 0.5.5. Pieces you keep on stay visible while their item is unequipped. Needs underlayers (`bUnderlayers = 1`). 0 = the item stays equipped |
| `[BasketSpike] bRealBlockWear` | 1 | 0.5.3. What really lies in a basket cannot be worn from the inventory. 0 = wearing it takes it out |
| `[Wear] bWear` | 1 | 0.5.7. Armour shows how worn it is ([Wear](#wear-057)). 0 = it always looks new |
| `[Wear] iWearStyle` | 0 | 0 the full look, 1 the simple one: only the colour changes |
| `[Wear] bWearDurability` | 1 | ask Equipment Durability System NG, when it is installed |
| `[Wear] iWearRecipes` | 1 | with that mod: modded items that cannot be improved at the armour workbench get a recipe. 0 none, 1 armour, 2 clothes as well. After a restart |
| `[Wear] bWearMods` | 1 | other mods may send how worn an item is |
| `[Wear] bWearHoles` | 1 | tears are openings; 0 = they are painted |
| `[Wear] bWearKeepCovered` | 1 | the last layer over the chest and hips never opens |
| `[Wear] sWearTearColour` | auto | colour of painted tears and torn edges: `auto`, or a code like `C8B070` |
| `[Wear] sWearSimpleColour` | auto | the simple look: the colour armour moves towards |
| `[Wear] iWearTextureSize` | 1024 | how large worn textures may be: 512, 1024 or 2048 |
| `[Keep] bKeepFiles` | 1 | 0.5.2. The files in `Keep/` name what undressing never takes off. 0 = none is read |
| `[Keep] bKeepKeywords` | 1 | 0.5.2. Their `keywords` lists are asked. 0 = keywords are ignored, the other lists still count |

## Head, hands, feet and body under hidden armor

The game does not build skin parts under slots that armor covers. When OMR hides pieces it:

- attaches the race's skin parts (body, hands, feet) for the covered slots, tinted to the player's skin,
- shows the body partitions the armor had hidden,
- un-hides the head and face when a hidden helmet or hood covered them, and hides them again when it is shown.

Slots are taken from the part each addon actually fills, not from the ARMO's whole slot list. One ARMO with several
addons (a body addon, a hood addon, a stealth set...) only gets skin restored for the slots of the addons that are
hidden, and never for a slot that a shown addon still fills.

**Replacing the armor's own body.** With `bReplaceArmorSkin = 1`, a hidden piece that carries its own body is drawn with
the race skin instead (no seams). This is skipped, and the armor's body kept, when:

- the definition says `"replaceArmorSkin": false`,
- a component of the definition has `"manageSkin": true`, or
- the armor's body is weighted to a bone the race skin does not use, for example a custom SMP chest node that only the
  armor NIF brings. The race skin would move on other bones (the skeleton's breast bones, CBPC) and poke through the
  clothing. The log says which shape and bone decided it.

Head, hands and feet are still restored in all three cases.

**Bodies built into visible armor (0.5.1).** Many armors carry a body inside their NIF, and the game draws that one instead of
yours: a CBBE 3BA body on a BHUNP character, for example. Menu, **Body**: every worn item that brings body skin is listed,
with or without a definition. Per armor:

- **Armour's body** (default): as the armor was made;
- **My body**: the armor's body is not drawn; your own body, hands or feet (your race's skin) are, under the armor. Forearms
  and calves that other worn items cover stay off, as in the game;
- **Hidden**: the armor's body is not drawn and nothing takes its place. When OMR hides the whole armor, your own body shows.

Single meshes of the armor's body can be switched off too. Saved in `User/Bodies.json` (`"body": "mine"` / `"hidden"`,
`"hide": [ "<shape>" ]`), for everyone who wears the armor. This choice wins over `replaceArmorSkin`. Your own body is the
race's full-weight model without RaceMenu body morphs, so it can differ in size from the armor's and poke through.

**Physics per layer state.** Put one copy of each chest shape per physics tier into the NIF (weighted to that tier's bones,
body skin included), give the body-skin copies `"manageSkin": true` components, and show the copies of the tier that
matches the state.

**Hair.** An item that holds the hair slot (31) makes the game hide the hair, even when OMR hides the hood: only the
hairline stays. OMR decides the hair from the hair-covering components (`coversHair`) of the worn OMR armor:

- one of them fully there: the real hair is hidden, so it cannot poke through the hood. While a hood waits for its
  portal, fades in or fades out the hair stays, so the head is never bald in between;
- all of them hidden: the real hair (hair head part and its extra parts) is shown, although the item still holds the slot;
- none worn, or a helmet OMR does not manage holds slot 31 / 41: the game decides, as without OMR.

This does not need Dynamic Helmet Hair. If DHH (or anything else) switches the hair off again, OMR shows it again and
logs it (`was hidden again by something else`).

When nothing is hidden, everything is put back to what the game made.

### Helmets left to other mods

0.5.0. For a mod that hides or toggles helmets itself. Three places, the first that says no wins:

1. every armor: menu, Settings, "Helmets and hoods", or `[Definitions] bManageHeadgear = 0`;
2. one armor, the player's choice: its "Helmets and hoods" switch in Worn or Library (kept in the user file). It wins over
   the author's choice, in both directions;
3. one armor, the author's choice: `"manageHeadgear": false` at the top of the definition.

Headgear is an item on slot 30, 31, 41 or 42 that does not also hold the body slot (32), and, inside an outfit that is one
item, the component that is its hood: `"coversHair": true`, `"undress": "head"`, or shapes on head partitions only.

OMR then does nothing to it: no hiding, fades, portals, undress steps, texture sets or physics files, and no hair changes
for it. The rest of the armor is managed as before. It works at once, on NPCs too. With `bManageHeadgear = 0` rule files,
baskets and choices on the Actors page hide no NPC helmet either; the switch of one definition only stops that definition.
Another definition that lists the same helmet, with its own switch on, takes it over. A hood inside a one-item outfit
simply stays shown. An underlayer tied to a layer of the headgear still follows whether the headgear is drawn.

## Compatibility

- **OAR**: not needed. OMR uses OAR's condition format but evaluates it itself; both can be installed.
- **Dynamic Helmet Hair (DHH)**: OMR hides a fully-hidden helmet by culling its root node, which is what DHH checks,
  so DHH sees the helmet as off and shows hair. OMR only re-shows nodes it hid itself.
- **SMP / CBPC physics**: shapes are hidden in place, not removed, so physics keeps running. Hide a physics shape in
  the same component as the parts it hangs from.
- **Body mods / skeleton mods**: skin parts come from the actor's own race, so they match your body mod.
- **Mods that hide armor nodes themselves**: OMR keeps re-showing its visible shapes for a few seconds after a
  change; a mod that hides them permanently will fight it. Report such cases with the log.

## Troubleshooting

Look in `Documents/My Games/Skyrim Special Edition/SKSE/OpenMeshReplacer.log`.

| Symptom | Check |
|---|---|
| Nothing happens | the file is directly in `OpenMeshReplacer/` (not `Examples/` or `Generated/`); the log line `[Definitions] loaded ...`; `requires` names a loaded plugin; formIDs are local hex IDs |
| A part never hides | its shape name is not in any component (log lists unmanaged shapes); or an earlier component's wildcard took it |
| A rule never fires | the log line for that rule (`switched off: ...`); in the menu its checkbox and highlight |
| Wrong rule wins | priorities: highest first, first matching wins; components' own rules beat the layer |
| Head / hands missing | send the log; the `[SkinRestore]` lines show what was attached |
| Armor stays hidden after re-equip | press the reset key, or re-equip; send the log |
| Menu does not open | PrismaUI installed? `PrismaUI/views/OpenMeshReplacer/index.html` present? log line from `[Menu]` |

## Known limits

Not there yet, or not confirmed:

- On NPCs: fades, delays, transitions, the undress sequence, texture sets, physics files and bone poses (a piece is
  hidden or shown at once). Real undressing by a rule file. With [real undressing](#real-undressing-053),
  an NPC that keeps dressing itself again keeps the item on; outfit-management mods are not handled.
- Fitting a mesh from another NIF to the armor over it (it follows the body, it is not reshaped). A cache for its
  weights: it is made per wearer, a fraction of a second each.
- A rule editor for NPC rules in the menu.
- Detecting variants that exist only inside a BSA and in no TXST record (name them with `variant` in JSON: using one does find BSA files).
- In-game testing of 0.3.4 bundles.
- Undress drops (0.3.7, experimental): tested in game twice. Hands, feet and top drop and lie well. The fix for the skirt
  sticking to the player and shapes stretching from the arm to the pile is in but not yet confirmed in game. No pile to pick
  up and dress from yet, nothing is saved, and the pile goes on a cell change (also when you walk into the next exterior cell).
- Unequip transitions that keep the armor visible while it dissolves (today the portal plays and the item goes at once).
- Saving hotkey toggles in the save game.
- Registering OMR conditions with OAR.
- In the SKSE Menu Framework add-on: the tail's drag pad, drag and drop, search (PrismaUI menu only).
