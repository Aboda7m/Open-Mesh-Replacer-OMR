# Architecture

Last checked against version 0.5.7.

## In short

OMR hooks `PlayerCharacter::Update`. Every frame it looks at what the player wears, decides for every component of a defined armor
whether it should be shown, and culls or shows the shapes in the armor's own 3D. Nothing is equipped or unequipped for that, and
no mesh file is changed. The one exception is real undressing into a basket (`omr/Real.*`), which has to be chosen.

There are two paths, and a change to visibility usually concerns both:

```
PLAYER                                       EVERYONE ELSE
omr/ArmorFade.cpp, every frame               omr/Actors.cpp, five times a second or when something changes
  forced > basket > redressed > own rules      claims (omr/Claims.h):
  > layer > default                            forced > interrupt > basket > rule file > definition
  fades, texture sets, physics, bone poses     culled or shown at once; portals and clips (omr/Timeline.h)
                 \                             /
        shared: Definitions, Conditions, SkinRestore, Underlayer, Effects, Drop, Baskets, BasketSpike
```

## Per frame

In the hook, in this order:

1. the original game function
2. `ArmorFade::Tick`: worn pieces, shapes grouped by component, the wanted state, waits and fades, undress steps, hair and skin,
   bone poses, physics files
3. `Underlayer::Tick`: the player's underlayers and the overlap report
4. `Actors::Tick`: the command queue, who is tracked, claims, what is culled, then the underlayers of each tracked actor

`PlayerCharacter::Update` does not run while a menu pauses the game. A small thread notices that and queues a reduced pass as an SKSE
task, so armor put on in the inventory looks right at once (`bWhilePaused`).

Other hooks: `TESObjectDOOR::Activate` (only with `bDoorWarning = 1`), and two `TESObjectMISC` functions for the baskets (only with
`bBasketSpike = 1`). With `bBasketCarry = 1` and baskets or NPC support switched on, or with `bUndressAnimations = 1` and `iUndressMotion` not 1, also the five calls that copy an animation's final pose into the
skeleton (`omr/PoseHook.cpp`). Their addresses are known for 1.6.1170; on another 1.6 version nothing is hooked there and pieces fly into the basket.

## Rules the code follows

- **Nothing is stored in order to be restored.** A wanted state exists while its reason holds. When the reason goes, the shape is
  shown again.
- **Hiding is culling** (`SetAppCulled`) the shape in that actor's own 3D, so physics keeps running and nothing is re-equipped.
- **State is per actor**, found by form ID; handles, never stored actor pointers.
- **Other threads only queue.** Activation hooks run on worker threads, SKSE tasks can run on job threads, and Papyrus answers and
  event sinks come from elsewhere. They put a command into a locked queue that the update empties.
- **Logic without game types lives in headers** (`Claims.h`, `Baskets.h`, `Timeline.h`, `Reskin.h`, ...), so it can be tested without the
  game. The `.cpp` files gather facts from the engine and apply decisions.
- **Author files are never written.** The player's choices go to `User/`.
- **NPC pieces do not fade.** A material can be shared by everyone in the same armor.

## Files

| In `src/` | What it does |
|---|---|
| `main.cpp` | SKSE entry point |
| `OMR_API.h` | the API for other SKSE plugins |
| `PrismaUI_API.h` | third-party: the PrismaUI interface |
| `omr/ArmorFade.*` | the player's armor: hook, visibility, fades, undress and redress, the menu's state and commands |
| `omr/Definitions.*`, `Target.h`, `UserFile.h` | definition files, bundles, templates, the player's `User/` files |
| `omr/Conditions.*` | the condition registry, the parser, `GameCondition` |
| `omr/Actors.*`, `Claims.h`, `Managed.h`, `Timeline.h` | NPCs: who is tracked, rule files, claims, basket sessions, Papyrus functions |
| `omr/SkinRestore.*`, `HairCover.h`, `Headgear.h` | skin, head and hair under hidden pieces |
| `omr/Bodies.*`, `BodyChoice.h` | the player's choice for bodies built into armors |
| `omr/Textures.*` | texture sets |
| `omr/Physics.*` | SMP physics files; the only place that calls Faster HDT-SMP |
| `omr/BonePose.*` | bone chains, for example SMP tails |
| `omr/Effects.*` | the art and animation event of a transition |
| `omr/Drop.*`, `BasketFit.h` | the visible pieces in the hand, on the floor and in a basket |
| `omr/Carry.*`, `motion/Carry.h` | laying a piece into a basket by hand, the way there, and the undress and dress motions played live; the motion itself has no game types |
| `motion/Clips.h` | the key tables of those ten motions (generated) |
| `omr/PoseHook.*`, `motion/Rig.*`, `motion/Math.h` | the pose of a running animation changed on its way to the skeleton, and the solver for arms, trunk and legs. Copied from [Procedural Furniture Animations](https://github.com/Aboda7m/Procedural-Furniture-Animations-PFA) (same author, GPL-3.0-or-later) |
| `omr/BasketSpike.*`, `Baskets.h` | anchoring and activating baskets, the co-save; basket configs, groups and who may use one |
| `omr/Real.*` | real undressing of the player and of NPCs: unequips, with a record of what to put back on |
| `omr/Keeper.*`, `Keep.h` | the keep list |
| `omr/Underlayer.*`, `Reskin.h`, `Overlap.h`, `ProbeFormat.h` | underlayers, pieces kept on without their item, the body's weights, the overlap report, vertex layout helpers |
| `omr/WearDrive.*`, `wear/Drive.h` | how worn each of the player's items is, and who says so: other mods, the durability mod, the test panel |
| `omr/WearLook.*`, `wear/Filter.h` | worn armour drawn: a pixel shader run once per texture into render targets of OMR's own, on a private copy of the material |
| `wear/Open.h`, `omr/WearMesh.*`, `wear/Cache.h` | where tears may be openings (a background thread), tears in the mesh of shapes whose texture repeats, and what is kept on disk of both |
| `omr/WearRules.*`, `omr/WearRecipes.*`, `wear/Recipe.h` | what authors say in `Wear/*.json`; workbench recipes for modded armour that has none |
| `omr/Menu.*`, `PrismaKeys.*` | the PrismaUI view, input, and the API for other plugins |
| `omr/Hotkeys.*` | keyboard keys to actions |
| `omr/TypingGuard.h` | keeps keys typed into a text field of the menu from other mods |
| `omr/Settings.*`, `Compat.h` | the INI; access that depends on the CommonLibSSE version |
| `compat/Skyrim17.h` | the 1.7 build only: names that differ in its library |

The menu page is `view/OpenMeshReplacer/index.html` (`classic.html` is the older one): one ES5 file without a framework. It gets the
state as JSON and sends commands as JSON; `ArmorFade::ApplyMenuCommands` and `Actors` handle them.

## Engine facts worth knowing

- `TESObjectREFR::ApplyArtObject` returns 1 on 1.6.1170, not a pointer, whatever the header declares. `Effects.cpp` finds the effect
  by its art and target.
- A copy of a worn piece must not have the skeleton's bone names inside the actor's 3D: Faster HDT-SMP binds it. `Drop.cpp` renames
  the bones and keeps the copy in the cell's 3D.
- A keyframed reference's stored position is what the game saves, and it can differ from where the 3D is drawn. A basket is only
  anchored once the two agree.
- `small`, `near`, `far` and `interface` are macros in the Windows headers.
