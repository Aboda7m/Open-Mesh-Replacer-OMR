# Building

Last checked against version 0.5.7.

## What you need

- Windows 10 1803 or newer (its own `curl` and `tar` are used)
- [xmake](https://xmake.io) 3.0.1 or newer, on `PATH`
- Visual Studio 2022 or its Build Tools, with "Desktop development with C++"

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
- To download it again, delete `lib\commonlibsse-ng`.
- `extern/nlohmann` holds nlohmann/json 3.11.3, unchanged.
- The lock file fixes the package versions, not the compiler. A build works the same but is not byte for byte identical.

## Not part of this repository

The mod manager installer, the undress animations and the add-on for SKSE Menu Framework. `papyrus/OMR.psc` is a script source: compile
it with the Creation Kit to `Data/Scripts/OMR.pex` if you need the script functions.

## A new version

The version is written in two places: `set_version` in `xmake.lua` and `VERSION` in `src/plugin.h`.
