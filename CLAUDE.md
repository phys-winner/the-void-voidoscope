# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## What this is

A Direct3D9 overlay DLL injected into the Steam game **The Void** (`Game.exe`, 32-bit). It hooks `IDirect3DDevice9::EndScene` and draws an ImGui menu on top of the game's rendering. The menu drives a **memory-based ESP**: it reads the game's own actor list, camera transform, and evaluated skeletons straight from RAM (not from intercepted DirectX calls) and draws boxes + bone lines on items/creatures through walls, labelled with type and Color/health stats mined from the game's data files. Part of a series of sibling projects under `D:\project_sec\` (`00_dll_injector`, `01_ss2`, etc.).

## Build

```bat
build.bat
```

Requires Visual Studio 2022 (the public build script initializes `VsDevCmd.bat` from `C:\Program Files\Microsoft Visual Studio\18\Community\...` — edit `VS_DEV_CMD` if your VS install differs). One `cl.exe` invocation compiles `src/` (`dllmain.cpp` + `d3d9_hook.cpp`; the `.h` files are header-only) + bundled MinHook (`deps/minhook`) + ImGui with the DX9/Win32 backends (`deps/imgui`) into `build\voidoscope.dll`. 32-bit (`win32`) — game and DLL must match architecture.

No test suite, linter, or package manager. `*.obj` / `*.exp` / `*.lib` / `*.log` / `*.txt` scratch files in the repo root are stale build/debug artifacts.

## Run / inject

```bat
"D:\project_sec\00_dll_injector\AeroInject.exe" "D:\project_sec\02_the_void\build\voidoscope.dll" <PID>
```

`AeroInject.exe <dll> <PID|exe-path>` — numeric arg attaches to a running PID, otherwise launch-and-inject. `run_test.bat` is the local launch-and-inject variant (cwd'd into the Steam `bin\win32` dir) and is intentionally ignored; use `run_test.example.bat` as the public template. Re-injecting the same DLL path is a safe no-op (LoadLibrary returns the existing handle). **Unload cleanly with the END key or the menu button** — it restores the patched game vtable slot before `FreeLibrary`; killing it any other way leaves the game calling into freed thunk memory.

## Architecture

Own code is `src/` (4 files) + `tools/` (offline data pipeline). Everything else is vendored deps.

### Runtime DLL (`src/`)

- **`dllmain.cpp`** — entry point, all D3D/Win32 hook logic.
  - `DllMain` (PROCESS_ATTACH) spins up `MainThread` off the loader lock.
  - `MainThread` grabs real `EndScene` (vtable idx 42) + `Reset` (idx 16) via `GetD3D9VTableFunction`, hooks them + WinAPI `SetCursorPos` with MinHook, allocates a debug console (close button removed — closing an AllocConsole window can kill the host), then idles until unload.
  - `Hooked_EndScene` does one-time ImGui init on first call, rebuilds the context if the device pointer changes (level reload can recreate the device), skips rendering while the device is lost (`TestCooperativeLevel`), then calls `tv::RenderEsp` + draws the menu. Draw submission is SEH-guarded (`SafeRenderDrawData`).
  - `Hooked_Reset` invalidates/recreates ImGui's `D3DPOOL_DEFAULT` objects around the game's device reset.
  - `WndProc` (subclassed) toggles the menu on `VK_INSERT`, requests unload on `VK_END`, feeds input to ImGui, and swallows mouse/keyboard messages when "Block Game Input" is on.
  - `Hooked_SetCursorPos` freezes the cursor while the menu is open and input-blocking is on.
  - Unload is a two-thread handshake: `WndProc`/menu sets `g_Unload`; `Hooked_EndScene` tears down render-thread-owned state once (incl. `tv::RemovePlayerHook`) and sets `g_Cleaned`; `MainThread` then removes hooks and `FreeLibraryAndExitThread`.
- **`d3d9_hook.cpp` / `.h`** — `GetD3D9VTableFunction(index)`: spins up a throwaway D3D9 device on a dummy window to read real function addresses from its vtable (idx 42 = `EndScene`, 16 = `Reset`).
- **`void_esp.h`** — the memory ESP (header-only, `tv::` namespace). All game reads go through the SEH-guarded `Rd<T>`, so a stale/null pointer can never crash the host. Offsets are specific to this `GameModule.dll` build. Exports `tv_player` and `tv_diag` (`extern "C" __declspec(dllexport)`) so Cheat Engine can watch them live as `hook.tv_player` / `hook.tv_diag`.
- **`creature_db.h`** — GENERATED (`tools/gen_creatures.py`); do not hand-edit. Maps a skeleton fingerprint `(bone count, FNV-1a of short bone names)` → creature label + hp/Color-reward stats + a `sister` (friendly) flag.

### ESP resolution chain (all live-verified; the `void_esp.h` header comment is authoritative)

- **Player capture — NOT heap scanning.** `CActorPlayer`'s vtable is at a static RVA (`GameModule + kPlayerVtblRVA` = `0x24A184`, `.rdata`) and only the player instance dispatches through it. `InstallPlayerHook` patches one vtable entry (slot 39) with a naked thunk (`PlayerCaptureThunk`) that records `ecx` (this) into `tv_player` and tail-jumps to the original. The game hands us the live player every frame it exists; in menu/global-map/mid-load nothing fires, the last capture goes stale, `PlayerChainSane` rejects it, ESP stays off. `RemovePlayerHook` must run before unload.
- **Object graph:** `CWorld = [player+0x14]`, `CScene = [player+0x18]`. Actors = the `CActor*[]` in `[ [CWorld+0x68] .. [CWorld+0x6C] )`.
- **Camera:** `CScene+0xA8 → CSceneView+0x0C → CRootSceneView`. Stored as world→view rotation `R` (3×3 row-major, columns = right/up/fwd) `@+0x2C` + translation `T` `@+0x50`, proj scales `m00 @+0x5C` / `m11 @+0x70` (`clip.w == view.z`). **`T` is NOT the eye** — `view = worldPos·R + T`, real eye = `-R·T` (used for the distance readout only).
- **Actor world position is class-dependent** (no single offset): `Rigid` (props/sprouts) = render-node world matrix `[actor+0x3C]+0x80` (its `+0x40` is a `CPhysActor*`, not floats); `BAnim` (creatures) = `actor+0x60`; `Generic` (scripted) = `actor+0x40`. All-zero = uninit → skipped.
- **Actor identity:** RTTI class label via `vtable→COL→typedescriptor` (`ActorLabel`); per-instance authored name in an interned-string object at `actor+0x10` (`ActorName`, layout `{u32 refcount; u32 len; char[len+1]}`). `ClassifyActor` buckets by instance-name keyword (bush/vein/limfa/tree/…) + RTTI (all enemies are `BAnim`).
- **Creature ID by skeleton fingerprint:** a `CActorBAnim`'s bone-descriptor array at `actor+0xB4` (stride `0x38`, `{name-node*, parent idx, bind pose}`); the walk self-terminates on tree-order (`root parent == 0xFFFFFFFF`, then `parent < index`). `LookupCreature` hashes the bone names and matches `creature_db.h`; `CreatureFor` caches per actor pointer. Navmesh presence (`actor+0xA4`) only distinguishes a placed enemy from the companion Sister — the navmesh *name* mislabels creatures, don't use it for type.
- **Skeletal overlay** (`ReadBoneWorld` / `DrawSkeleton`): reads the game's own per-frame evaluated bones — count `@+0xB0`, eval records `@+0xB8` (stride `0x88`, model translation `@+0x64`), model→world `scale @+0x44` / `R @+0x74` / `T @+0x98`. Self-validating: bad layout fails the count/scale/rotation/position sanity checks and the overlay is silently skipped for that actor.
- **Stat tables** (baked from the game's data files): `kSproutLimfa` / `kVeinLimfa` (Color yield ranges) and `kTreeLimfa` (per-instance tree MaxLimfa, only the 6 scenes that ship as XML — compiled `.s` scenes keep a plain "Tree" label).

### Offline data pipeline (`tools/`, `re/`)

Python scripts that mine the game's own files to bake the runtime tables. `re/extracted/` holds the unpacked game data (`Properties/`, `Scenes/`, `Scripts/`, `scene_refs.json`); `re/*.i64` and `GameModule.dll.i64` are IDA databases (use the `ida` MCP server; `GameModule.dll` is the primary target, `re/Engine.dll` + `re/RendererD3D.dll` for engine internals).

- **`vfs_extract.py`** — extractor for The Void's **LP2C** VFS archives (`data/*.vfs`), format fully reverse-engineered (see its docstring). `python vfs_extract.py <archive.vfs> list|extract`.
- **`scene_refs.py`** — builds the actor-reference DB from `Scenes.vfs`: every scene `.xml` `<Actor>` → `{type, script, category, prefab, interactive}` keyed by the instance name the live ESP reads. The Limfa* Properties *schema* / script classify an object; the model/prefab can't (many share a category).
- **`gen_creatures.py`** — regenerates `src/creature_db.h` from `re/extracted/Properties/Actors/*.xml` (skeleton ground truth) + `World/monster|predator|animal.xml` (stats). Rerun after re-extracting game data.

### Key facts for editing

- The ImGui menu UI lives inline in `Hooked_EndScene` (`ImGui::Begin("Voidoscope - The Void ESP")`). ESP logic is in `src/void_esp.h` (`tv::RenderEsp`).
- Menu toggles are plain globals in `dllmain.cpp`: `g_ShowMenu`, `g_ESP`, `g_ShowAll` (every actor class), `g_Interactive` (Color sources + creatures only), `g_Skeleton` (bone overlay), `g_BlockInput`, `g_Unload`.
- `RenderEsp(dl, W, H, showAll, interactiveOnly, skeleton)` writes live counts to `tv_diag` (player/camera OK flags, actor/drawn/skeleton counts, eye pos) shown in the menu and watchable in Cheat Engine.
- Hooking is MinHook (`MH_Initialize`/`MH_CreateHook`/`MH_EnableHook`); ImGui is the bundled DX9 immediate-mode renderer.
