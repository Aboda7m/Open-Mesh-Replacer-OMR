# Open Mesh Replacer (OMR)

An SKSE plugin for Skyrim Special Edition that splits an armor into **layers** and **components** and shows, hides or swaps
them while you play, from a JSON file. Rules use **conditions** in the same format as Open Animation Replacer: weapon drawn,
sneaking, in a city, at home, a keyword, any vanilla condition function.

The armor stays equipped, so armor rating, enchantments and perks keep working. (Only a basket you set to "Really" unequips it.) Armor authors need no plugin
and no script of their own, and anyone can write the JSON for an existing armor.

**Download:** [Nexus Mods](https://www.nexusmods.com/skyrimspecialedition/mods/203962)

## What it does

- Layers, components and rules, with fades, delays and conjuration-style transitions
- Texture sets and SMP physics files per component
- The skin, head and hair under hidden pieces are shown again
- Undressing piece by piece, on the floor or into a basket, and dressing again. Clothes are laid into the basket and taken out
  by hand, with animations from Pandora or worked out in the game. A basket can also really unequip the items, for you and for NPCs
- Works on NPCs who wear the same armor
- Underlayers: a mesh from another mod worn under what you have on, without an equipment slot
- [Wear](docs/user-guide.md#wear-057): your armor shows its condition with rust, dents, stains and tears, or only a change of color on
  slower systems. Another mod decides how worn it is, for example Equipment Durability System NG. For the player only, for now
- An optional in-game menu for [PrismaUI](docs/user-guide.md#the-menu-needs-prismaui), with an editor for definitions. The add-on in
  [menu-smf](menu-smf) puts the same pages into SKSE Menu Framework
- An API for other SKSE plugins ([src/OMR_API.h](src/OMR_API.h)) and a Papyrus script ([papyrus/OMR.psc](papyrus/OMR.psc))

Some of these are experimental or off by default; the guide says which.

## Requirements

- Skyrim SE/AE 1.6.x (tested on 1.6.1170). The same DLL covers 1.5.97, untested. No VR.
- Skyrim 1.7.99 or newer needs a DLL of its own, which the author has not tested. The installer on Nexus has both
- SKSE64 and Address Library for SKSE Plugins
- Optional: PrismaUI or SKSE Menu Framework (menu), Faster HDT-SMP (physics files), Pandora (premade undress animations),
  Equipment Durability System NG (wear)

## Build

Windows, [xmake](https://xmake.io) 3.0.1 or newer, Visual Studio 2022 (or its Build Tools) with C++:

| Run | It builds |
|---|---|
| `build.bat` | the DLL for Skyrim 1.5.97 and 1.6, with the menu and data files, into `dist\OpenMeshReplacer` |
| `build_1.7.bat` | the DLL for Skyrim 1.7.99 and newer, into `build-1.7\out` |
| `menu-smf\build.bat` | the add-on for SKSE Menu Framework, as a zip in `dist\release` (needs Python 3) |

Each one stands alone. The first two download the library they need once, at a pinned revision.
Details: [docs/building.md](docs/building.md).

## Documentation

| | |
|---|---|
| [User and author guide](docs/user-guide.md) | installing, the definition format, conditions, the menu, baskets, wear, INI settings, troubleshooting |
| [NPCs](docs/npcs.md) | definitions on NPCs, rule files, managing one NPC, baskets, scripts |
| [Underlayers](docs/underlayers.md) | configuration, when they are worn, the overlap report |
| [Examples](docs/examples) | commented JSON files to copy from |
| [SKSE Menu Framework add-on](menu-smf/README.md) | installing, its pages, how it uses the API |
| [Building](docs/building.md) | what the build needs and does |
| [Architecture](docs/architecture.md) | how the source is laid out and how it works |
| [Changelog](CHANGELOG.md) | |

## Contributing

Bug reports, suggestions and pull requests are welcome. See [CONTRIBUTING.md](CONTRIBUTING.md).

## License

Copyright (C) 2026 Aboda7m

Open Mesh Replacer is licensed under the GNU General Public License, version 3 or (at your option) any later version
(GPL-3.0-or-later). The full text is in [LICENSE](LICENSE). Third-party parts are listed in [THIRD-PARTY.md](THIRD-PARTY.md).

If you build on this project, a link back to it is appreciated. Please give a fork its own name, so users can tell it apart from
the official Open Mesh Replacer.
