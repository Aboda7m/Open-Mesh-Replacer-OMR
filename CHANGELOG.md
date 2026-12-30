# Changelog

Releases are on [Nexus Mods](https://www.nexusmods.com/skyrimspecialedition/mods/203962). Parts that are not in this repository are mentioned too: the add-on for SKSE
Menu Framework, the installer, the undress animations and omrconvert.

## 0.5.7

- New: your armour shows how worn it is. Metal loses its shine, rusts, gets scratches and dents. Leather dries out, scuffs and cracks. Cloth fades, stains and tears. There are four stages: Used, Worn, Damaged and Ruined. Repaired, it is clean again.
- OMR only shows wear, another mod decides it. Equipment Durability System NG works out of the box: get hit and your armour looks it. Without such a mod your armour stays clean. OMR changes no stats.
- It is worked out in the game from each armour's own textures. No patches, no extra textures, and any armour works. Each time an armour wears out it looks different.
- Tears are real openings: you see the skin or the layer below. The chest and hips stay covered unless you switch that off. In first person, and where nothing lies behind, tears are painted.
- Prefer no see-through? Let tears be painted instead, in a colour of your own. You pick it in the menu and see it change on your character.
- New: a simple look for slower systems. Only the colour changes: the more worn, the closer to rust, dust or a colour you choose.
- New: modded armour that cannot be improved at the workbench gets a recipe for it, because Equipment Durability System NG only wears out what has one. This also lets you repair it. It is done in memory at each start; no plugin is changed. For clothes too, or not at all: Wear page (restart).
- New page "Wear" in both menus, with all of this. The small "dev" button opens a test panel to try the stages.
- For now this is for you only, not for followers and NPCs.
- Good to know: after loading a save, the rust and tears can sit in other places than before. The first time you wear an outfit it takes some seconds until its tears open; after that it is remembered (OpenMeshReplacer/Cache, safe to delete).
- For armour authors: a small file in OpenMeshReplacer/Wear can name a part's material, a colour it moves towards as it wears, the colour of its tears, or no tears. No definition needed. Guide, "Wear".
- For modders: other mods can send how worn an armour is, by SKSE plugin (OMR_API.h: SetArmorWear, SetArmorWearStage), by the script OMR, or by a mod event (OMR_SetWear, OMR_SetWearStage).
- Add-on for SKSE Menu Framework 1.0.7: the Wear page. Older versions still work, without it.

## 0.5.6

- New: clothes are laid into the basket by hand. Both hands carry each piece to the basket, fold it on the way, bend down and put it on the pile. Before, it flew there. For you and for NPCs.
- New: getting dressed works the same way back. The hands take each piece out of the basket, it unfolds on the way, and is put on. Before, it just disappeared from the basket.
- It is worked out live, so the hands go to where your basket really stands. It works together with the undress animations, and also without them.
- New: undressing and dressing animations without Pandora. OMR can now work out the same motions in the game. New setting "Which animations" ([Definitions] iUndressMotion): Automatic (the premade ones if Pandora has them, else procedural), Premade, or Procedural.
- Too far from the basket, or too close? You take a few steps to it first, if nothing is in the way. Much farther away, in first person, with a weapon drawn or in a fight, pieces fly into the basket as before.
- Better pile: a new piece lies on top, and clothes keep more of their size. Boots and gloves no longer end up on top of a tower.
- Works on Skyrim 1.6.1170 and 1.7.99 or later. On other versions pieces fly as before.
- New setting: "Put clothes in and take them out by hand" ([BasketSpike] bBasketCarry). Turning it on needs a restart.
- Add-on for SKSE Menu Framework 1.0.5: the same new settings. Older versions still work, without them.

## 0.5.5

- New: undress for real and keep the pieces you like. Pieces marked "Stays on" (a lace layer, for example) no longer hold the whole armour: the item is really unequipped, and those pieces stay visible until you or the NPC get dressed again. For you and for NPCs, in any basket set to "Really".
- Good to know: kept pieces move with the body, but have no physics of their own, no recolouring, and do not show in first person. With RaceMenu body sliders they may not fit exactly.
- New setting: "Really: pieces you keep on stay visible without their item" ([BasketSpike] bRealKeepPieces). Off: such an item stays equipped, as before.
- Add-on for SKSE Menu Framework 1.0.4: the same new setting. Version 1.0.3 still works, without it.
- Going back to 0.5.4 or older: get dressed first. The older version does not know which items you really took off; they are safe in the inventory.

## 0.5.4

- New: NPCs can really undress (experimental). Until now a basket only hid what an NPC took off. Set to "Really", it also unequips the items, so other mods see an undressed NPC. This helps with bathing mods, for example. It is off until you choose it for a basket.
  - Items never leave the NPC's inventory. OMR remembers each one and puts the same ones back on.
  - NPCs get dressed again when they use their basket again, when you leave the place, in a fight, and after loading a save.
  - WARNING: outfit managers, follower mods and the game's own AI may dress NPCs again or get confused. Save first. If someone stays undressed: menu, Baskets, "Dress all NPCs".
  - Do not want it at all? Settings, "Real undressing: NPCs", or [BasketSpike] bRealUndressNpcs = 0.
- New: one clear choice, "How they undress". Pick "Visually" (hidden, still equipped) or "Really" (unequipped too), for everyone, or for you and NPCs separately. It is on every basket, basket group and basket file.
- Fix: the old "Undress" option looked like it was for followers, but it only changed you. "How they undress" replaces it. Your old choices are kept and still apply only to you.
- Going back to 0.5.3 or older: get all NPCs dressed first. Baskets lose their names, owners, groups and choices in the older version.
- For armour and basket authors: "undressMode" can now be { "everyone": "real" } or { "player": "real", "npcs": "visual" }. "real" alone still means the player only.
- For modders: OMR.Undress(actor, "real", parts) now really unequips. GetUndressMode and the OMR_* events tell what was really done; only OMR_UndressStart tells what is planned.
- Add-on for SKSE Menu Framework 1.0.3: the same choices as in the PrismaUI menu. It still works with OMR 0.5.3.

## 0.5.3

- New: real undressing, for you. A basket can now also unequip what you take off, so mods that look at worn slots see you undressed. Menu, Baskets, "Undress: Really"; off unless you choose it. The items stay in your inventory and stay off (also after leaving the place or loading) until you get dressed from that basket. Putting one on from the inventory is stopped with a message ([BasketSpike] bRealBlockWear = 0: it is taken out of the basket instead). Items with a part still on stay equipped. "Get everything back" in the menu helps when a basket is lost. NPCs are still undressed visually.
- Fix: key handling refactored, so it interferes less with other mods. While you type in a search or text field of the menu (PrismaUI), other mods no longer get those key presses: Backspace or a letter does not trigger their hotkeys. Mods that read the keyboard in a way of their own can still see them. Escape still works, and outside text fields nothing changes.
- For modders: the script OMR (IsUndressed, GetUndressMode) and the OMR_* mod events also tell about the player's baskets.
- Add-on for SKSE Menu Framework 1.0.2: the new choice and settings; saving a basket file shows why it failed; basket files with comments or conditions can be edited, and started from an armour's plan.

## 0.5.2

- New: a menu without PrismaUI. The separate add-on "OMR Menu for SKSE Menu Framework" puts Open Mesh Replacer into SKSE Menu Framework's Mod Control Panel, with the pages of OMR's own menu: Worn armour, All definitions, Workbench (make and edit definitions, rules and conditions), Underlayers, Actors, Baskets, Body, Settings. Both menus can be installed together; a change in one shows in the other. Only in the PrismaUI menu: the tail's drag pad (sliders instead), drag and drop, search.
- New: your basket also takes armour that has no OMR definition. Each such item comes off whole, by its body slots: what is on the head first, then hands, feet, body, legs. An outfit in one item that covers the feet plays the boots animation first. Off: [Definitions] bUndressUndefined = 0. NPCs already undressed such items.
- New: the keep list. Files in Data/SKSE/Plugins/OpenMeshReplacer/Keep name what undressing never takes off, for you and for NPCs: a wig, ears, a piercing. OMR ships one (Keep/OMR.json): items tagged SexLabNoStrip, dxWearWhenStripped or WearHair, five wig packs, and effect items. Add your own file next to it: by keyword, item, plugin, slot, body part, layer or piece. README, "The keep list". Off: [Keep] bKeepFiles = 0.
- For modders: an API for other SKSE plugins (src/OMR_API.h). A plugin gets the menu's state, sends the menu's commands and gets their answers as JSON, without PrismaUI. The add-on above is built on it.
- Menu (PrismaUI): Settings has the three new switches under Basket.

## 0.5.1

- Fix: crash when the first portal of a session played (on you or on an NPC), with the size of the portals other than 1.
- New: Baskets page in the menu. Anchor as many Flower Baskets as you like, name them, and choose for each one what comes off: everything, the armour's own plan, or a JSON file. Make and edit those files in the menu: whole layers (only the plates, for example), body parts, or single pieces, and what always stays on. The same choice works for you and for NPCs.
- Fix: clothes in the basket are big enough to see. They were shrunk to about a tenth; now they lie folded on a pile, each as big as the basket allows. Still not right for one armour or basket? Set the size in the menu, or in the JSON ("basketSize" in the armour's, "size" in the basket's; the armour's wins).
- Fix: an NPC whose gloves came off while a lace part of them stayed on had no hands.
- New: colour tags and groups for baskets. Every basket can use its own JSON, also side by side; baskets in a group share one choice, set once. The name you gave a basket shows when you look at it.
- NPCs at a basket no longer take off everything by default: the armour's own basket plan decides, as it does for you.
- Basket files made by hand are read again with "Read files again" on the Baskets page. How to write them: README, "Baskets".
- New: bodies built into armours (Menu, Body). OMR lists every worn armour that brings a body mesh of its own, with or without a definition, and marks one that looks like another body than yours (CBBE 3BA on BHUNP, for example). Per armour: keep it, show your own body instead, or hide it; single meshes can be switched off too. Kept in User/Bodies.json.
- New: the box for anchoring a basket has a third button, "Take it" ("Steal it" when it belongs to someone), so a basket can still be picked up or stolen while sneaking.
- Installer: a last page says which features are off by default and how to turn them on, and shows the key numbers for the INI. The picture is installed too (KeyCodes.jpg).

## 0.5.0

- New: omrconvert, a tool outside the game that converts an armour from the CBBE / CBBE 3BA body to BHUNP. It takes the armour's BodySlide source mesh and BodySlide's own "CBBE SE to BHUNP" conversion reference (BHUNP Bodyslider Modder's Resources) and writes a complete BHUNP BodySlide project: the armour reshaped for BHUNP, the old body replaced by the BHUNP body, weights that follow the BHUNP body where the armour followed the old one, and every BHUNP slider conformed to the armour. Build it in BodySlide with your own preset. It can also build the meshes with a preset itself (no RaceMenu morphs that way).
- The original files are never changed: everything is written to a folder you name.
- It refuses what it cannot convert and says why: a mesh that already has the BHUNP body, a mesh built with a preset.
- Checked on the written files only. Not tested in game yet, and the result has not been opened in BodySlide yet. Hands, feet and heads are not converted.
- Fix: no bald head while a hood appears or disappears. The hair now stays until the hood is fully there, and is back as soon as the hood starts to go. Also when a hood is taken off in the inventory: the hair returns at once, not when the menu closes.
- New: leave helmets, hoods and circlets to another mod. For every armour: Settings, "Helmets and hoods" ([Definitions] bManageHeadgear = 0). For one armour: its own "Helmets and hoods" switch in Worn or Library. OMR then does not touch them or the hair; the rest of the armour works as before. On by default (OMR manages them). For authors: "manageHeadgear": false.
- New: NPCs play the conjuration portal of an armour, and undress and dress with the animations: a follower at the basket takes the pieces off one after another, puts them into it, and dresses again from it. NPC pieces do not fade, they change inside the portal. The clips need the Pandora run, as yours do. Settings, "Portals and undress animations on NPCs" ([Actors] bActorAnimations).
- New: the size of the portals. Settings, "Size of the portals" ([Definitions] fEffectScale). They are now drawn at 60%; 1 is the old size. For authors: "scale" on a transition.
- Fix: hidden headgear filled the log while the inventory was open.
- Menu: two panels instead of one large window. Tabs and the list on the left, the details on the right, your character between them. Each panel is moved, resized and remembered on its own, and the details can be hidden. "One window" at the bottom left (or in Settings) brings the old arrangement back.
- Menu: the window fits its contents at every size. Tabs have a row of their own; search, zoom and Close can no longer end up outside the window or under the lace; columns and rows rearrange when the window is small; pick lists stay inside the page. The window keeps its place and share of the screen when the game's resolution changes.

## 0.4.5

- NPCs: an armour definition now works on everyone who wears the armour, not only on you. What you choose for the armour in the menu shows on NPCs too, and each NPC follows the rules by its own state (it sneaks, it fights, it is in town). On NPCs a piece is hidden or shown at once: no fades, delays, texture sets or physics files yet. On by default; [Actors] bActors = 0 switches it off. Children are never touched.
- For authors: "appliesTo": "player" keeps a definition to the player, "npcs" to everyone else. "actors" narrows which NPCs.
- Meshes from other mods as part of an armour (Workbench, step 1, "Meshes from other armours"): pick shapes from any mod's armour, with a search field, or copy one of your underlayers. Everyone who wears the armour wears them, each with the weights of their own body. They can be tied to a layer and go when the layer is hidden. JSON key "underlayers"; example: Examples/DefinitionUnderlayers.example.json.
- New "Actors" tab: who OMR acts on now and why. "Scan" lists who is near, the one under your crosshair first. "Manage" gives one NPC its own switch per body part, layer and component (kept in OpenMeshReplacer/User/Actors.json).
- Rule files for groups of NPCs: OpenMeshReplacer/Actors/*.json (a target and when / do rules; SPID and KID keywords work as selectors). Examples: Actors.example.json, Actors.Ysolda.example.json. Not tested in game yet.
- Basket (test, bBasketSpike = 1): a follower you send to the anchored basket with the command key undresses into it and becomes its owner; sent again, they get dressed. Visual only: nothing is ever unequipped or removed from an NPC. Basket configs: OpenMeshReplacer/Baskets/*.json.
- For scripters: Papyrus script OMR (UseBasket, Undress, Redress, IsUndressed, ...) and OMR_* mod events. Not tested in game yet.
- The condition "IsLayerShown" now answers for any actor.
- Fix: an anchored basket could hang in the air after loading a save. A basket is now anchored only once it has come to rest. One that was already saved in the air: release it and anchor it again.

## 0.4.4

- Underlayers (test): wear a mesh from any mod under whatever armour you have on, lace under a cuirass for example. It is not an item and takes no slot. New "Underlayers" tab: pick the mod, the armour and the shapes. It takes the weights of your body, so it moves as your skin does. "Always" or "only under armour", plus conditions. Its shape is not fitted to the armour over it yet.
- Overlap report for underlayers (key Num6 or the menu): writes where an underlayer and the armour clash to SKSE/OpenMeshReplacerOverlap.log.
- New condition "IsLayerShown": a layer of an armour definition is drawn now.
- Changes now also apply while a menu pauses the game: hidden pieces of an armour you equip in the inventory are hidden before you see them, and underlayers follow ([Definitions] bWhilePaused).
- Menu: typing in text fields works where PrismaUI delivered no keys.
- Fix: dead buttons in the definition editor (Add a layer, Add a rule, Save).
- Fix: bald head after unequipping headgear.
- Fix: fields and buttons of the Workbench rule editor lay over each other.

## 0.4.3

- Experimental: body mesh handling. A new "Body" tab in the menu can adjust body parts, not only armour. For example, bending an SMP tail (Inari tails). Needs PrismaUI and Faster HDT-SMP 4.1 or newer.
- For authors: new component key "bonePose", see Examples/BonePose.example.json.
- Includes the 0.4.2 test changes.

## 0.4.1

- Basket (test feature, off by default: [BasketSpike] bBasketSpike = 1). Sneak and activate a dropped Flower Basket to anchor it. It stays in place, cannot be picked up and is scaled up (fBasketScale). On Skyrim 1.7 there is no confirmation box; it anchors at once.
- Activate the anchored basket to undress into it: the normal undress steps and animations, and each piece goes into the basket folded and scaled down. Pieces with no room left stay on. Activate it again to get dressed from it. The basket cannot be released while it holds clothes.
- "basket" profiles in a definition: what comes off depends on where you are (take / keep by layer, piece or body part). Example: Examples/Basket.example.json.
- Menu: "Enabled" switch per definition (was "Managed by OMR"), with overlap status when two files cover the same armour.
- Menu: per-armour switch for the automatic undress (Author / On / Off), kept in your user file. Author files need no change; an author can ship it off with "undress": { "enabled": false }.
- Menu: the Settings page now writes OpenMeshReplacer.ini. Values marked "restart" apply after a game restart.
- New delay option "onlyWhenUndressing": the wait applies only before the automatic undress, so other switches (for example the sneak swap at home) are instant.
- New component key "coversBody": false. Lace, sheer and fishnet pieces are detected by name: the body is shown under a sheer piece left on (no more missing hands under a lace glove).
- Fix: redressing no longer plays the "onShow" portal effect for every piece.
- Fix: redressing no longer skips the waits of other pieces of the same armour.
- Door warning is now off by default (bDoorWarning = 0).

## 0.4.0

- Redressing: pieces taken off by an undress are put back on in reverse order, with dress animations (OMR animation pack).
- Door warning (optional, Skyrim 1.6): leaving the cell while undressed asks first; "Get dressed" walks you back to the pile.
