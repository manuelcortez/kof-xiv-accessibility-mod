# KOF XIV Accessibility Mod

An accessibility mod for **THE KING OF FIGHTERS XIV Steam Edition (PC, v1.26)** that makes menus and
most game text readable by screen readers (NVDA, JAWS, etc. through Tolk, with SAPI5 as fallback).

The mod is injected as an `SDL2.dll` proxy and hooks the game's Scaleform/GFx interfaces
(`TranslatorImpl`, `ExternalInterface`, `Invoke`, screen loading). It does not modify the original
game files: the original `SDL2.dll` is kept as `SDL2_orig.dll`.

## Status

Tested with the Steam **v1.26** executable (`kofxiv.exe` verified by SHA-256). Works offline for
menus and offline game modes.

Implemented:

- Main menu, startup/legal notice, title screen, mode selection and modal dialogs.
- **VERSUS / STORY / TRAINING / TUTORIAL / MISSION**:
  - Member select with character names.
  - Customization: color selection (with arrows) and clothing selection.
  - Order select: both teams (including shared characters), button guide `1/2/3` and
    first/second/third member confirmation.
  - Controller select in VERSUS (Player 1 / Player 2 / CPU).
  - Handicap selection with its five levels.
  - Stage select, BGM and pause/training menus.
  - Training command list and move list.
  - Tutorial and mission texts, system messages, telop/subtitles.
  - Result screen: winner, Story score table (bonuses, total, rank).
  - Confirm dialogs and post-match transition menu (rematch, order, member, main menu, replay).
  - **Continue** countdown prompt (press F2) and **Service menu** options.
  - **Options**: all six tabs (System, Game, Sound, Display, Graphics, Control), numeric/percentage
    values, "Apply settings", "Restore default settings", Control tab and button configuration.
  - **My Ranking**: Story entries with rank, team and score; empty tabs announced as no records.

Known limitations:

- **Online** and **Gallery** are not fully covered yet.
- Live battle HUD (health bars, timer, combo counter) is not read in real time; only events such as
  winner, mission/tutorial texts and telop/subtitles are announced.
- Designed for PC v1.26; other versions may need hook adjustments (`ForceHooks=1` in the INI is
  experimental).

## Installation

Default Steam game folder:

```
C:\Program Files (x86)\Steam\steamapps\common\THE KING OF FIGHTERS XIV
```

Release ZIP contents:

- `SDL2.dll` — the accessibility mod proxy.
- Tolk x64 DLLs (`Tolk.dll`, `nvdaControllerClient64.dll`, `SAAPI64.dll`, `ZDSRAPI_x64.dll`,
  `BoyCtrl-x64.dll`) for direct screen reader output (NVDA, JAWS, etc.). Without Tolk the mod
  falls back to Windows SAPI5.
- `README.md`, `LICENSE`, `CHANGELOG.md` and `licenses/`.

Steps:

1. Close THE KING OF FIGHTERS XIV.
2. Open the game folder.
3. Rename the existing `SDL2.dll` to `SDL2_orig.dll`.
4. Extract all files from the release ZIP into the game folder (overwrite if updating an existing
   installation).
5. Start the game. On first launch the mod creates `kofxiv_a11y.ini` next to `kofxiv.exe`.

### Uninstall

1. Close the game.
2. Delete `SDL2.dll`, `Tolk.dll`, `nvdaControllerClient64.dll`, `SAAPI64.dll`, `ZDSRAPI_x64.dll`,
   `BoyCtrl-x64.dll` and any `LICENSE`/`README.md`/`CHANGELOG.md`/`licenses` copied from the ZIP.
3. Rename `SDL2_orig.dll` back to `SDL2.dll`.
4. Optionally delete `kofxiv_a11y.ini` and `kofxiv_a11y.log`.

## Configuration

`kofxiv_a11y.ini` is created automatically in the game folder. Main settings:

- `[General] Enabled=1/0`, `Log=1/0`.
- `[Speech] Backend=auto|tolk|sapi`, `Language=auto|es|en`, `SapiRate`, `SapiVolume`,
  `EnableBraille`, `DedupeMs`.
- `[Reader] DebounceMs`, `BatchQuietMs`, `BurstWindowMs`, `BatchSuppressMs`, `DialogMs`.
- `[Hotkeys] Status=F1`, `Repeat=F6`, `Mute=F12` (or `none`); `Ctrl` silences current speech.
- `[Debug] ForceHooks=0/1`.

The log is written to `kofxiv_a11y.log` next to the executable.

## Development / Building

Requires Windows x64, Visual Studio Build Tools with C++ x64 tools (`vcvars64.bat`), LLVM/Clang
(`clang-cl` and `lld-link`) in `PATH` or `C:\Program Files\LLVM\bin`, and PowerShell 5+.

Download Tolk (both x64 and Win32 variants; the x64 DLLs are copied into `stage\`):

```powershell
powershell -ExecutionPolicy Bypass -File scripts\get_tolk.ps1
```

Use `-Version "v1.0.0+20240609"` to fetch the older tagged upstream build instead of `dev-latest`.
You can also provide the Tolk x64 DLLs manually in `stage\` (`Tolk.dll`,
`nvdaControllerClient64.dll`, `SAAPI64.dll`, `ZDSRAPI_x64.dll`, `BoyCtrl-x64.dll`). Then run:

```bat
build.bat
```

This generates `build\SDL2.dll` and copies it to `stage\SDL2.dll`.

Run unit tests (pure helpers: formatting, text cleanup, ranking decode/rank, key helpers, safe readers):

```bat
test.bat
```

Developer install/uninstall scripts (not intended for end users):

```powershell
powershell -ExecutionPolicy Bypass -File scripts\install.ps1
powershell -ExecutionPolicy Bypass -File scripts\uninstall.ps1
```

Both accept `-GameDir "..."`.

To prepare the release ZIP locally (includes the mod DLL, Tolk x64 DLLs, docs and licenses):

```powershell
powershell -ExecutionPolicy Bypass -File scripts\package.ps1 -Version "v0.1.0"
```

Releases are generated automatically by GitHub Actions when a `v*` tag is pushed, using the
matching `## [tag]` section from `CHANGELOG.md` as release notes.

## Repository layout

```
src/sdl2_proxy.cpp    DLL entry point, SDL2 proxy exports and worker loop
src/core.*            Win32 helpers, logging, safe memory access and shared state
src/config.*          INI configuration
src/text.*            i18n, character names, text cleanup and rank helpers
src/speech.*          Tolk/SAPI output queue
src/readers.*         Per-screen accessibility readers and speech assembly
src/hooks.*           Game version check, Scaleform hooks and maintenance
src/sdl2_proxy.def    Exports forwarded to SDL2_orig.dll
tests/                Unit tests
build.bat             Build script (clang-cl + lld-link)
test.bat              Unit test build + runner
.github/workflows/    GitHub Actions release workflow
scripts/              Developer install/uninstall/package/get_tolk scripts
licenses/             Third-party licenses (Tolk / NVDA)
CHANGELOG.md          Release notes per version tag
```

Game files (WAD, executable, extracted assets) and third-party binaries are not included in this
repository. Release binaries are built locally from `stage\`.

## Credits and licenses

- Mod code: MIT License (see `LICENSE`).
- **Tolk** and screen reader client DLLs are third-party components with their own licenses (see
  `licenses/`). This project is not affiliated with SNK, Atlus, Deep Silver or the owners of
  THE KING OF FIGHTERS XIV.
- A legal copy of the game is required. This project does not distribute or promote distribution of
  game files.
