# NPCs: definitions, rule files, managing by hand

How OMR acts on everyone but the player. The basics are in the [user guide](user-guide.md#underlayers-and-npcs-044--045).
Last checked against version 0.5.7.

What the player has and NPCs do not: fades (the material of an armour may be shared by everyone who wears it, so an NPC's
piece switches while the portal is open), texture sets, physics files and bone poses of a component, the entries of
`Underlayers/*.json`. Children are never touched. Outfit-management mods are not handled. A rule's `"mode": "real"` only hides; baskets
and scripts can really unequip ([below](#real-undressing-054)). The rule actions `textures`, `useBasket`, `bonePose` and `equip` are
reported as not available.

## Who is managed

```
armour definitions   rule files (when -> do)   your choices + the actor's own rules   basket / API session
            \                 |                              |                              /
                              claims, per actor  (omr/Claims.h)
                                        |
                executor: for every worn piece and every component, the highest claim wins
                                        |
                applied: cull / show shapes, skin and hair under hidden pieces (SkinRestore)
```

An actor is tracked while it has 3D near the player (the game's high-process list), is not a child and not dead, and
at least one of these holds:

1. it wears an armour that has a definition for it;
2. a rule file's `target` matches it;
3. you manage it by hand;
4. it has an undress session (basket or script).

`iActorLimit` (default 0 = none) cuts 1 and 2 to the nearest so many; 3 and 4 always count. Rules are evaluated five
times a second per actor, and at once when it puts something on or takes something off, dies or enters combat.

Tiers, highest first: **forced** (your choice for that actor), interrupt, basket, rule (the actor's own rules, then
rule files by `priority`), definition. A claim exists only while its reason holds. No previous look is stored.

## Armour definitions on NPCs

A definition acts on an NPC that wears its armour as it does on the player:

component: the user file's forced choice > its rules (first that matches) > its layer (forced > rules > default) > its default.

- The rules' conditions are evaluated **on that actor**. `IsSneaking` hides a layer on the NPC that sneaks.
- A choice made in the menu's Worn page or Workbench is stored in `User/<definition>.json` and is the definition's:
  it shows on the player and on every NPC. For one NPC only, use that NPC's own choices ([Managed by hand](#managed-by-hand)).
- Not copied from the player: layer hotkeys of this session, the player's basket and redressing.
- Management switched off for a definition (the "Enabled" switch) switches it off for everyone.

Top-level keys of a definition file:

| Key | Values | |
|---|---|---|
| `"appliesTo"` | `"all"` (default), `"player"`, `"npcs"` | who it acts on. With `"npcs"` the player's copy of the armour is left as the game shows it |
| `"actors"` | `{ "scope", "conditions" }` | narrows which **other** actors. Not written: all of them |

```json
"appliesTo": "npcs",
"actors": { "scope": "npcs", "conditions": [ { "condition": "IsInFaction", "Faction": { "pluginName": "Skyrim.esm", "formID": "267EA" } } ] }
```

### Meshes from other armours, as part of the definition

| Key | |
|---|---|
| `"underlayers"` | a list of entries as in `Underlayers/*.json`: `"nif"`, `"shapes"`, `"weights"`, `"conditions"`, `"enabled"`, `"id"`, plus `"layer"` (a layer id of this definition) |

```json
"underlayers": [ { "nif": "BlackthornArmorDynamic\\armor_1.nif", "shapes": [ "lace_suit", "lace_stockings" ], "layer": "layer1" } ]
```

Everyone the definition acts on wears the entry while an armour of the definition is drawn on them; with `"layer"`,
only while that layer is drawn (so a rule, a menu choice or a choice for one NPC that hides the layer takes the mesh
off with it). `"conditions"` are evaluated on the wearer. Each wearer gets its own clone with the weights of its own
body (`omr/Underlayer.cpp` keeps its state per actor). Example:
[DefinitionUnderlayers.example.json](examples/DefinitionUnderlayers.example.json).

In the menu: Workbench, step 1, "Meshes from other armours". It lists the definition's
entries (remove; worn "with the armour" or with one of its layers) and adds one in two ways: a copy of one of the
player's own underlayers ("Use one of your underlayers"), or "Add a mesh from a mod": the mods with armour (the
definition's own mod first), the mod's armours, the shapes of the armour's mesh files; the two lists each have a search
field. Written with Save, like the rest of the definition. A definition may also carry `"sources"` beside
`"underlayers"`, so a block pasted from an `Underlayers/*.json` file works as it is.

An underlayer of the player's own that an armour worn now carries itself (the same mesh file and a shape in common)
rests while that armour is worn: the player does not wear it twice after copying it into a definition.

- Making one costs time: measured once, 388 ms the first time in a session (the NIF is loaded), then 74 to 79 ms each
  time, for the player and for an NPC alike. For other actors one actor is made per frame, so a group in the same
  armour arrives over several frames. It is made again whenever the body under it changes.
- An entry is worn by everyone in the armour, a man in a woman's mesh included: `"conditions"` is the filter.
- `IsLayerShown` is now true or false for any actor (in 0.4.4: false for everyone but the player).

## Rule files

`Data/SKSE/Plugins/OpenMeshReplacer/Actors/*.json`, for groups of actors. See [Actors.example.json](examples/Actors.example.json)
(followers) and [Actors.Ysolda.example.json](examples/Actors.Ysolda.example.json) (one named NPC, by base form).

```json
{ "name": "...", "category": "follower", "priority": 10, "enabled": true,
  "target": { "scope": "followers", "conditions": [ ... ] },
  "rules": [ { "id": "town", "when": [ ...conditions... ], "delay": { "seconds": 3 }, "exclusive": false,
               "do": [ { "action": "hide", "pieces": { "parts": ["head"], "slots": [39], "keywords": ["ArmorHeavy"], "forms": [ ... ], "all": false } },
                       { "action": "layers", "definition": "Blackthorn.json", "set": { "plates": false } },
                       { "action": "components", "definition": "Blackthorn.json", "set": { "belt": false } } ] } ] }
```

- `scope`: `followers` (the player's teammates), `npcs` (everyone but the player), `all`, `player` (not acting yet).
- `when` is an ordinary condition list on the actor; `PLAYER` runs its children on the player.
- A piece is chosen when any selector in `pieces` fits.
- Keywords work today: `HasKeyword` in a target for a keyword on the NPC (what SPID distributes), `IsWornHasKeyword`
  for a keyword on a worn item (what KID distributes), `pieces.keywords` to pick pieces by the armour's keywords.
- Read at game start and by "Read files again" on the Actors page.

## Managed by hand

Menu, Actors page:

- **Who is near**: `Scan` lists the NPCs with 3D around you, the one under the crosshair first (the last NPC the
  activate prompt was on), then by distance, 40 at most. `Manage` adds one; `Stop managing` drops it with its choices.
- A managed actor is always tracked and shows, under its name: what it wears and which definition acts on each
  piece; **your choices** for it (each part, each layer and each component of the definitions it wears:
  *Rules decide* / *Hidden* / *Shown*); how many rules of its own it has; what is hidden now and who asked.
- A choice wins over every rule, basket and definition. A component choice wins over its layer's.

Stored in `Data/SKSE/Plugins/OpenMeshReplacer/User/Actors.json` (written by the menu; format and an example:
`omr/Managed.h`, [ManagedActors.example.json](examples/ManagedActors.example.json)). An actor's own rules go there by hand, under that
actor, as `"rules"`: the same as in a rule file, without `"target"`. They win over every rule file.

- By **reference** (plugin + id), not by base: two guards of one base are two entries.
- An NPC made by the game at run time (id `FFxxxxxx`: most soldiers, bandits, levelled guards) has no id that
  survives the session. It can be managed until the game closes or another save is loaded; it is not written.
- An entry whose plugin is not loaded is kept in the file and reported. A file that cannot be parsed is reported and
  never overwritten.
- The choices are per install, like the player's `User/` files, not per save.

## Baskets, script access

Sneak and activate a dropped Flower Basket to anchor it (`[BasketSpike] bBasketSpike = 1`). It is anchored only once its stored
position, which is what the game saves, is where it is drawn; otherwise it could hang in the air after a load.

| Who activates the anchored basket | Result |
|---|---|
| The player | undresses or gets dressed, unless an NPC's clothes are in it: refused with a notification |
| Any other actor, basket empty, `access: anyone` | undresses, becomes the occupant |
| The occupant | dressed again, the basket is free |
| Another actor while it is occupied | refused, event `OMR_BasketBusy` |
| A follower doing the player's command, empty unowned basket | becomes its owner and undresses |
| Not the owner, `access: owner` | refused |
| An actor whose clothes are in another basket | refused |

A session ends when its basket is used again, on `Redress`,
on combat or going down (unless the config's `"interrupt"` is `[]`), on death, when the 3D unloads, or when the anchor
is released. Sessions are not saved: after a load everyone is dressed. Configs: `Baskets/*.json` ([BasketConfig.example.json](examples/BasketConfig.example.json)); a
missing `undressMode` is `visual`. Per basket in the co-save (`BSK2` v4 since 0.5.4, v1 to v3 are read; one `BSKT` record per anchored basket): config, how you and how NPCs undress, owner, name, place, colour, group.
Since 0.5.1 a basket takes off layers and single components too, any number of baskets can be anchored, and without a
config the armour's own `"basket"` profile decides, on the NPC (`Actors.cpp`, `PickClaims`).

`papyrus/OMR.psc` (compile to `Data/Scripts/OMR.pex`): `UseBasket`, `Undress`, `Redress`, `IsUndressed`,
`GetUndressMode`, `AssignBasket`, `GetAssignedBasket`, `GetBasketOccupant`. Mod events `OMR_UndressStart`,
`OMR_Undressed`, `OMR_RedressStart`, `OMR_Redressed`, `OMR_BasketAssigned`, `OMR_BasketBusy`: `sender` = the actor,
`strArg` = the basket's form id as 8 hex digits, `numArg` = 0 visual / 1 real: what was done, not what was asked for (only `OMR_UndressStart` says what is planned).

### Laid into the basket by hand (0.5.6)

An NPC with a basket comes up to it first (`Carry::Come`, from `StepHost::Begin` in `Actors.cpp`), then carries each piece there and lays it down (`Carry::Begin`, `LetGo`). Where that is
not possible, the piece flies as before. Not with `[Actors] bActorAnimations = 0`. What it needs: [user guide](user-guide.md#by-hand-056).

### Real undressing (0.5.4)

Experimental. A basket set to it, or `OMR.Undress(actor, "real", parts)`, also unequips what an NPC takes off. What it means for players, with
the warning: [user guide](user-guide.md#real-undressing-053). How it works:

- What decides for a basket: its own choice, its group's, the file's `undressMode`, the armour's `"basket"` profile, else visual.
  `[BasketSpike] bRealUndressNpcs = 0` makes all of it visual.
- When the undress clips have ended, every item of which nothing is left to see is unequipped (`Actors.cpp`, `UnequipHidden`). One with a
  piece still on, or a quest item, stays equipped, and a message says why.
- Pieces named by a `keep` are the exception (0.5.5, for the player too): they do not hold their item. Their component ids go into the
  ledger, and `Underlayer::SyncKept` shows their shapes from the item's own NIF, with the body's weights, while the item's 3D is
  not on the actor. `[BasketSpike] bRealKeepPieces = 0` turns that off.
- Items stay in the inventory. Each is written into a ledger (form, slots, unique id, enchantment, tempering), which is saved
  (`LEDG`). Outfits are neither read nor changed.
- However the session ends, the items are given back: with the dress clips, else at once, and to an NPC that is not loaded when it is
  there again. An entry goes when its item is seen worn (`omr/Real.*`).
- An NPC that puts an item on by itself is undressed again, three times in a row at most. Then it keeps it.

## Portals and undress clips (0.5.0)

`omr/Timeline.h` decides when a piece goes; `Actors.cpp` does it (`Apply`,
`StepHost`). Not confirmed in game yet.

| What happens | On the NPC |
|---|---|
| a component switches by the definition's rules | its `onShow` / `onHide` portal, one per actor at a time; the piece switches at `revealAt` / `hideAt` (with art at least 0.333 s, when the summon portal is open). `delays` and `fSwitchDelay` count |
| an item of a definition is put on or taken off | `onEquip` / `onUnequip`, only for who has been near for 2 s (not who dresses while loading in) |
| a basket or `Undress` session starts | head, hands, feet, top, bottom (or the `undress` order of the armour): clip, the piece in the hand, then into the basket (`Undress`: onto the floor) |
| the session ends (basket used again, `Redress`) | the reverse order with the dress clips |
| the definition's `undress` block applies | the same steps; pieces go to the floor (`bUndressDrops`) |
| a fight, going down, a menu that pauses the game, first sight, a load | at once |

A clip plays only while the NPC stands free: no fight, no drawn weapon, not sitting, riding or swimming. It waits up to
1.5 s for the NPC to stop walking and holds it (`Actor::StopMoving`) while the clip runs. Without a clip the step goes on
in the same time. `OMR_Undressed` and `OMR_Redressed` are sent when the last step has ended. `bActorAnimations = 0`:
everything at once, as in 0.4.5.

## Settings and threads

`OpenMeshReplacer.ini`, section `[Actors]` (added to an existing INI on first start):

| Key | Default | |
|---|---|---|
| `bActors` | 1 | 0: only the player, as before 0.4.5 |
| `iActorLimit` | 0 | 0: no limit. A number: the nearest so many (managed by hand and undressed always count) |
| `bActorAnimations` | 1 | 0.5.0. Portals and undress / dress clips on NPCs. 0: they switch at once |
| `bActorSpikes` | 0 | 1: extra `[Actors][spike ...]` log lines for diagnosis |
| `sActorCategoriesOff` | | rule categories switched off, comma separated |

`Actors::Tick` runs in the player's update after `ArmorFade` and `Underlayer`, and in `ArmorFade`'s paused pass while
a menu pauses the game (so a click on the Actors page acts behind the menu; no time passes for rule delays there).
The activation hook, the Papyrus natives, the event sinks and the menu only push a command into one locked queue.
