# Building

Last checked against version 0.5.7.

## What you need

- Windows 10 1803 or newer (its own `curl` and `tar` are used)
- [xmake](https://xmake.io) 3.0.1 or newer, on `PATH`
- Visual Studio 2022 or its Build Tools, with "Desktop development with C++"
- Python 3, only for the zip of the SKSE Menu Framework add-on

Used by the author: MSVC 14.44.35207, Windows SDK 10.0.26100.0. The code is compiled as C++23 (`/std:c++latest`), so a much newer
or older compiler may need changes.

## Build

Run `build.bat`. The first run

1. downloads [CommonLibSSE-NG](https://github.com/alandtse/CommonLibVR) at commit
   `539d4ce50969e8d23f4d507a7bc3dd955a4de93f` into `lib/commonlibsse-ng`,
2. lets xmake install the packages named in `xmake-requires.lock` (spdlog, DirectXMath, DirectXTK and their build tools),
3. builds the library and the plugin. The library takes several minutes; later builds only compile what changed.

| Result | |
|---|---|
| `build\windows\x64\release\OpenMeshReplacer.dll` | the plugin |
| `dist\OpenMeshReplacer\` | the plugin with the menu, the keep list and the examples, in the `Data` layout |

`build.bat --no-pause` does not wait for a key at the end.

### Skyrim 1.7

`build_1.7.bat` builds the DLL for Skyrim 1.7.99 and newer from the same sources. It downloads
[CommonLibSSE-GG](https://github.com/eddoursul/CommonLibSSE-GG) at commit `5507da62fef3853b15e6285f9a758b17c58f95b7` into `lib/commonlibsse-gg`,
corrects two things in it (a virtual function too many in `TESObjectREFR`, a pointer mask in `hkStringPtr`), and writes
`build-1.7\out\OpenMeshReplacer\SKSE\Plugins\OpenMeshReplacer.dll`. Only the DLL: the menu and data files are the ones of the 1.6 build.

`OMR_SKYRIM_17` marks the code that differs: `src/compat/Skyrim17.h`, `src/omr/Compat.h` and a few places without a message box. The author
plays on 1.6.1170 and has not tested this DLL. On an older game it says so in its log and does nothing.

### The add-on for SKSE Menu Framework

`menu-smf\build.bat` builds `OMR-Menu-SMF.dll` and its zip in `dist\release`. It needs no CommonLibSSE: it talks to OMR through
`src/OMR_API.h`. More: [menu-smf/README.md](../menu-smf/README.md).

### Building into a mod folder

`build.bat` never installs into the game or a mod manager. To do that, run it once, set `XSE_TES5_MODS_PATH` to your mods folder
(or `XSE_TES5_GAME_PATH` to the game) and use xmake directly. The files go to `<mods folder>\OpenMeshReplacer` and **replace what
is there**.

```bat
set XSE_TES5_MODS_PATH=C:\path\to\mods
xmake f -P . -m release
xmake build -P .
```

Keep the `-P .`: without it xmake builds the outermost `xmake.lua` it finds above the current folder.

## Dependencies

- **CommonLibSSE-NG is pinned on purpose.** This revision is under the MIT license; later ones are GPL-3.0. Check the license of
  the exact commit before you change it. A new revision can also change structure layouts.
- To download it again, delete `lib\commonlibsse-ng` (1.7: `lib\commonlibsse-gg`).
- `extern/nlohmann` holds nlohmann/json 3.11.3, unchanged.
- The lock file fixes the package versions, not the compiler. A build works the same but is not byte for byte identical.

## Not part of this repository

The mod manager installer and the undress animations. `papyrus/OMR.psc` is a script source: compile
it with the Creation Kit to `Data/Scripts/OMR.pex` if you need the script functions.

## A new version

The version is written in two places: `set_version` in `xmake.lua` and `VERSION` in `src/plugin.h`. The 1.7 build reads the first one.
The add-on has its own: `set_version` in `menu-smf/xmake.lua` and `OMR_MENU_VERSION_*` in `menu-smf/src/main.cpp`.
