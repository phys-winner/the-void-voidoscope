# Voidoscope: The Void ESP

**Voidoscope** is a specialized internal DLL for *The Void* that injects into
the 32-bit Direct3D9 game, hooks the renderer, and draws an ImGui overlay from
the game's own live actor, camera, and evaluated-skeleton data. It is built as
a game-archaeology and reverse-engineering research tool rather than a
replacement for the game's content.

[**Download Latest Release**](https://github.com/phys-winner/the-void-voidoscope/releases)

## Features

- **Entity ESP**: memory-backed world-space markers with category colors,
  instance names, and distance readouts.
- **Color scanner**: sprouts, trees, veins, Lymph/Color pickups, hearts,
  Color points, and secrets.
- **Creature scanner**: live BAnim actors identified from skeleton
  fingerprints, with creature names and HP/Color reward data where available.
- **Skeleton ESP**: parent-child bone lines from the game's evaluated
  animation pose, with validation against stale or invalid actor data.
- **Filters and diagnostics**: Interactive-only mode, Show All actor classes,
  skeleton toggle, player/camera status, actor counts, and skeleton counts.
- **Safe runtime controls**: `INSERT` toggles the menu; `END` restores hooks and
  unloads the DLL cleanly.

## Compatibility

- *The Void* — Steam 32-bit build (`Game.exe` / `GameModule.dll`).
- Direct3D9 renderer; the game and DLL must both be x86.
- Offsets were reverse-engineered against the tested `GameModule.dll` build.
  Other builds may require re-deriving the offsets in `src/void_esp.h`.

## Build

The bundled dependencies are tracked as submodules. From a fresh checkout:

```bat
git submodule update --init --recursive
build.bat
```

`build.bat` requires a Visual Studio installation with the MSVC x86 toolchain.
The default `VsDevCmd.bat` path is configured near the top of the script; edit
`VS_DEV_CMD` if Visual Studio is installed elsewhere. The output is
`build\voidoscope.dll`.

## Run / inject

1. Launch *The Void* in its 32-bit `bin\win32` directory.
2. Copy `run_test.example.bat` to the ignored local name `run_test.bat` and
   set `GAME_DIR` and `INJECTOR`, or inject `build\voidoscope.dll` with a
   compatible x86 DLL injector.
3. Press `INSERT` to show or hide the menu. Press `END` before closing the game
   to restore the patched vtable and unload safely.

The repository does not include an injector or any game files.

## Screenshot

![Voidoscope screenshot](screenshot.jpg)

## Repository layout

- `src/` — runtime hook, ImGui integration, memory ESP, and generated creature
  fingerprints.
- `tools/` — offline VFS/scene extraction helpers and the creature database
  generator.
- `deps/` — Dear ImGui and MinHook submodules.
- `run_test.example.bat` — portable launch-and-inject template; local paths are
  intentionally not part of the repository.

The `re/` directory contains local game binaries, IDA databases, and extracted
game data used during reverse engineering. It is intentionally ignored and is
not required to build the checked-in runtime database.

## Credits

- [Dear ImGui](https://github.com/ocornut/imgui)
- [MinHook](https://github.com/TsudaKageyu/minhook)

## Disclaimer

This project is created strictly for educational, game-archaeology,
reverse-engineering, and engine-exploration purposes. It is not affiliated with
or endorsed by the game's developers or publisher. Do not use it in online or
competitive contexts.

## License

This project is licensed under the MIT License. See [LICENSE](LICENSE).
