# Underlayers

An underlayer is a mesh worn under armour that is not an item: it takes no equipment slot. OMR loads the NIF, attaches it to the
skeleton and, on request, writes where it overlaps the worn armour. Its shape is **not fitted** to the armour, and nothing in the
game's own geometry is written to. Meshes that belong to one armour, for everyone who wears it, go into that armour's
definition: see [npcs.md](npcs.md#meshes-from-other-armours-as-part-of-the-definition). Last checked against version 0.5.5.

Since 0.5.5 OMR also uses underlayers by itself, for pieces that stay on while their item is really unequipped: see the
[user guide](user-guide.md#real-undressing-053). Those are not listed in the menu.

## From the menu

The menu has an **Underlayers** tab. Left: every plugin that has armours (the search box filters). Pick one, then one
of its armours, then the shapes of its NIF to wear, and press *Wear ... as an underlayer*. OMR writes
`Underlayers/<name>.json` and attaches it at once. The armour the mesh comes from does not have to be worn or owned, and
nothing is stored about the armour you are wearing.

- *Worn now* lists every entry with what became of it (attached, or why not). Files the menu wrote have a switch and
  *Remove*; hand-written files are shown and only changed by editing them.
- *Write a report now* does what the report key does; the last report's totals are shown under it.
- An underlayer is its own entry, not a component of an armour's definition: the Workbench's layers and rules do not
  act on it. It has its own line for when it is worn (next section).
- *Body weights / Own* switches an entry between the body's weights and the weights of its mesh.
- *Worn: Always / Only under armour* and *conditions* decide when it is worn. *Edit conditions* opens the Workbench's
  condition editor on the entry, with three one-click choices in front: *While I wear...* (what is worn now), *While an
  OMR layer is shown...* (the layers of the loaded definitions) and *While I am in...* (where the player is now, from
  the room up to the hold). Nothing is written before *Save conditions*; a list OMR cannot read is refused and stays
  open.

## When it is worn

By default an underlayer is always on, whatever is worn, also nothing. Two things can narrow that, and both must hold:

- `"when": "armour"` (menu: *Only under armour*): only while an armour piece is drawn on the body, arms or legs. That is
  a worn armour (not the race skin) in slot 32, 33, 34, 37, 38, 44-49 or 52-60 with at least one shape of its own that
  is not culled. So the underlayer comes off when everything is unequipped, and also when OMR has hidden every shape
  of what is worn (rules, undress, basket). Headgear, jewellery, shields and tails do not count.
- `"conditions"`: a list of OMR conditions (`omr/Conditions.h`, the same JSON as in an armour definition's rules),
  evaluated on the player, all of them true. `IsWorn` (this armour), `IsInLocation` (this place or anything inside it),
  `IsWornInSlot`, `IsSneaking`, `GameCondition`, `OR` groups and the rest work as they do in rules.
- `IsLayerShown`: `{ "condition": "IsLayerShown", "Definition": "BlackthornDynamic.json", "Layer": "plates" }` is
  true while a shape of that layer's components is drawn on the player (`ArmorFade::LayerShown`); without `"Layer"`,
  any shape of the definition's components. It looks at what is drawn, not at the rules: a layer that is fading out
  counts until its shapes are culled. It is in the catalogue, so armour rules can use it too.

How it acts (`Decide` and `Tick` in `Underlayer.cpp`): the decision is made every 3 frames. An underlayer that is no
longer wanted is culled and stays attached, so showing it again costs nothing; it does not fade. One that is wanted is
put on at once: attached when it is not there, made again when it was made for another body (the body and the worn set
are looked at freshly at that moment). If the body still changes after that, a shown underlayer is made once more when things have settled. While
none of the shown underlayers needs it, a change of the body under them rebuilds nothing. The overlap report leaves
hidden underlayers out and says why.

While a menu pauses the game (`PausedPass` in `ArmorFade.cpp`, `bWhilePaused = 1` in `[Definitions]`): the game does not
call `PlayerCharacter::Update` then, but it still puts newly equipped armour on the player behind the inventory. A small thread notices that the player's update has stopped (100 ms) and asks for `PausedPass` as an
SKSE task, at most one at a time. The pass culls the shapes that arrived of components that were hidden before (or never
seen) and whose rules still hide them, and runs `Underlayer::Tick`. Fades, delays, the equip portal, undress steps, skin
under hidden pieces, physics files and textures wait for the game to run, as before. It does nothing during a loading
screen, in the main menu or in the race menu. In the log: `while a menu pauses the game: N shape(s) of hidden components
culled as they arrived`, and on the armour's `shape(s) managed` line `first seen N s after the player's last update`.

A condition names an armour or a place only because the player chose that for when to wear it. Nothing about how the
underlayer is fitted or weighted is per armour.

## The body's weights

With its own weights a lace suit followed the spine but not the breasts and the butt, which physics moves,
so the body came through it. `"weights": "body"` (the default) gives every underlayer vertex the weights of the body
surface under it (`src/omr/Reskin.h`): the closest point of the worn skin shapes at rest, the weights of that body
triangle's corners blended by where the point lies in it, the four heaviest kept, written as 2048ths so they add up to
exactly 1. A vertex with no body within 3 units keeps its authored weights. The shape then moves as the skin under it
moves, whatever moves the skin. Nothing is copied from the armour above, and no physics runs on the underlayer: physics
moves bones, and the underlayer is on the same bones as the skin.

- **Which body.** The skin shapes drawn now: the race skin, a worn armour's own body, the race skin OMR shows under a
  hidden armour. When that set changes and has stayed the same for 30 frames, the underlayers are taken off and made
  again for the new body, so an armour whose own body is rigid gives a rigid underlayer.
- **What is written.** Only data OMR builds itself, on a fresh clone before it is attached: a skin partition with its
  own vertex buffers (the old block with the twelve skinning bytes of each vertex replaced), skin data with the new bone
  list and new bone bounds, the two per-bone arrays of the skin instance. The cached model and what every clone of it
  shares are not touched. The clone gets its engine-made data back before it is released; OMR frees its blocks 30
  frames after the underlayer was taken off.
- **Bones.** The new list is the bones still used (old order), then the body's. It may be longer than the old one only
  if the engine has not yet sized this skin's matrix buffer on the fresh clone; otherwise the lightest bones are left
  out until it fits, and the log says how much weight that was. At most 80.
- **Opt out.** `"weights": "authored"` per underlayer, or *Own* on the menu page.
## Configuration

`Data/SKSE/Plugins/OpenMeshReplacer/Underlayers/*.json` (the folder is not read by the armour definitions):

```json
{
  "sources":     [ { "id": "blackthorn", "nif": "BlackthornArmorDynamic\\armor_1.nif" } ],
  "underlayers": [
    { "id": "stockings", "source": "blackthorn", "shapes": [ "lace_stockings", "lace_stockings_top" ] },
    { "id": "suit",      "source": "blackthorn", "shapes": [ "lace_suit" ], "enabled": false }
  ]
}
```

- `nif` is relative to `Data\meshes`. An entry may give `"nif"` itself instead of `"source"`.
- `shapes` are shown, every other shape of the NIF is hidden on the clone.
- `"weights"`: `"body"` (default) or `"authored"`, see above.
- `"when"`: `"always"` (default) or `"armour"`; `"conditions"`: a list of conditions. See "When it is worn". A list OMR
  cannot read keeps the underlayer off and is listed as a problem (the reason is in `OpenMeshReplacer.log`).
- The file is read again on the next report key press after it was edited; the underlayers are re-attached.

`OpenMeshReplacer.ini`, section `[Underlayer]` (added to an existing INI on first start):

| Key | Default | |
|---|---|---|
| `bUnderlayers` | 1 | 0: the folder is not read, nothing attached |
| `iOverlapReportKey` | 77 (Num6) | writes a report; 0: no key |
| `bOverlapReportOnChange` | 0 | 1: also a report about half a second after the worn equipment changed |

Logs: `OpenMeshReplacer.log` keeps `[Underlayer]` lines (what was loaded, attached, one line per report).
`OpenMeshReplacerOverlap.log`, next to it, holds the reports; it starts empty each game session.

## Reading a report

Per underlayer shape, each vertex gets an outward direction (the body surface within 2 units, else the shape's own
triangles) and two rays: 8 units outward, 3 units inward (inward stops at the skin, so armour buried in the body is not
counted).

| Side | Meaning |
|---|---|
| through | armour beneath, nothing outside: this vertex shows outside the armour. `depth` = distance to the armour beneath |
| enclosed | armour beneath and outside: lying over one armour layer, under another |
| tight | covered, gap to the armour outside under 0.05 |
| clear | covered, gap 0.05 or more |
| open | no armour within reach |

Then, independent of any direction: closest armour surface per vertex (min, percentiles, counts under 0.03 / 0.05 /
0.10 / 0.25), and the underlayer triangles that cross armour triangles with the total length of the crossing lines. A
table per armour shape, a table per bone (which part of the body), connected patches of `through`, and spread-out
samples (vertex or triangle number, position relative to the actor, bone, the armour triangle).

Positions: x across, y front (+) / back (-), z up from the feet, in Skyrim units.

## Limits

- The NIF is used as given: no weight-slider morph between `_0` and `_1`, no RaceMenu or BodySlide runtime morphs.
- A bone the skeleton lacks is hung on the skeleton bone named like its parent in the NIF. No physics runs on an underlayer.
- The report: the player in third person only. Shapes without a skin, dynamic shapes (faces) and strip partitions are left out.
  It runs on the game thread, so expect a short hitch on the key press.
