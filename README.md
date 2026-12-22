<h1 align="center">sh3-vita: Silent Hill 3 for PlayStation Vita</h1>

<p align="center">
  An experimental static-recompilation port of the 2003 PC game.<br>
  Bring your own copy of the game.
</p>

<p align="center">
  <img alt="Platform: PS Vita" src="https://img.shields.io/badge/platform-PS%20Vita-2f5da8?style=flat-square">
  <a href="LICENSE"><img alt="License: GPLv3" src="https://img.shields.io/badge/license-GPLv3-5b7083?style=flat-square"></a>
  <img alt="Version 0.1.0 pre-release" src="https://img.shields.io/badge/version-0.1.0%20pre--release-c98a2b?style=flat-square">
</p>

sh3-vita runs Silent Hill 3 from the PC version's own data. Unlike [sh2-vita](https://github.com/AngeloGalav/sh2-vita), which is a native port that rebuilds Silent Hill 2 as native code on the Vita's CPU and GPU, this is a static recompilation: a recompiler translates the game's `sh3.exe` (x86) to C, and a Win32 / Direct3D 8 / DirectInput / DirectSound compatibility layer runs it over [vitaGL](https://github.com/Rinnegatamante/vitaGL) on the Vita. It is built on [sh4vita](https://github.com/vallfrr/sh4vita) by vallfrr, the Silent Hill 4 port that came first, and uses [sh3-nx](https://github.com/cutarev/sh3-nx) by cutarev as its rendering reference.

**sh3-vita contains no game data.** You need your own copy of the 2003 PC game.

> [!WARNING]
> Version 0.1.0 is a pre-release. All of the game's visual effects are drawn, but performance still has to be improved: depending on the area the game runs between 20 and 30 fps. It has been played on a real PS Vita through the opening and the first areas. See [docs/KNOWN-ISSUES.md](docs/KNOWN-ISSUES.md) before trying it.

## What it does

On a real PS Vita (December 2026, extended memory budget, `libshacccg.suprx` installed):

- Boots through the Konami logo, the port's credits page and the content warning, then plays the opening movie at 30 fps with picture and sound from a converted `op.mp4` (see Install; about 20 fps from the original `op.000`) and reaches the title menu (New Game / Load / Options, no Exit)
- New Game: the intro at Lakeside Amusement Park and the first areas, with music, cutscene audio and in-game sound effects (footsteps, doors, items)
- The Vita button layout below
- Saving and loading a game
- All of the game's effects: lens flares and light halos, the flashlight's spotlight, fog and particles, the hospital's screen filter, fades
- Widescreen on the Vita's 960x544 screen, the map filling the whole screen
- 30 fps by default, with a smooth pacing that keeps motion steady when a frame runs late; a steady 20 fps in the heaviest spots, or anything between 20 and 30 if you prefer
- An in-game options menu for the Vita (Options → Configuration, pages switchable with L / R): Frame Rate, Rendering Resolution, Textures, Fog and Backgrounds, all saved between sessions (see [Options](#options))

## Known issues

- Performance is the main work ahead: depending on the area the game runs between 20 and 30 fps.
- A light behind a wall may keep its lens flare (the game's flare visibility test is skipped).

More detail, and what has not been tested yet: [docs/KNOWN-ISSUES.md](docs/KNOWN-ISSUES.md).

## Controls

| Button | In game | In menus |
|---|---|---|
| Cross | Action / examine; with R held: attack | Confirm |
| Circle | Flashlight on / off | Back |
| Square | Run (with R held: guard) | |
| Triangle | Map | |
| L | Camera behind Heather | Previous Options page |
| R | Ready the weapon (aim) | Next Options page |
| START | Inventory | Skip a movie (Cross skips too) |
| SELECT | Pause menu | |
| Left stick / d-pad | Move | Move the cursor |
| Right stick | Camera | |

Checked on a real Vita. These are the game's own pad defaults, rearranged for the Vita. If the game has written a `key.ini` to `ux0:data/sh3-vita/`, that file wins: delete it to get this layout back.

## Install

You need:

- a PS Vita with custom firmware, VitaShell, and `ur0:data/libshacccg.suprx` (the system's shader compiler, which the port compiles its shaders with; this project neither supplies nor links to it)
- the 2003 PC release of Silent Hill 3: `sh3.exe` (SHA-256 `8ff8f74806f55843b9bc277508b17c8926999f292c65dbe7949325087d460918`) and its `data` folder. Other builds are not supported
- for the movies (recommended) and for building the VPK yourself: Python 3 and ffmpeg/ffprobe on your PC

### 1. Install the VPK

1. Download `sh3.vpk` from the [latest release](https://github.com/AngeloGalav/sh3-vita/releases), copy it to the Vita (for example to `ux0:data/` with VitaShell's FTP) and install it from VitaShell.
2. Copy `sh3.exe` and the `data` folder from your game to `ux0:data/sh3-vita/` on the Vita. If either is missing, the port shows a "GAME FILES NOT FOUND" screen.
3. Launch the game. The first minutes stutter more than later runs: the shaders are compiled on the console the first time each one is needed.

#### Or build it yourself

You also need Docker and [Ghidra](https://ghidra-sre.org/) 12.x with JDK 21 (once, to list the exe's functions). From the repository root:

1. List the executable's functions with Ghidra (once; a few minutes):
   `"$GHIDRA_INSTALL_DIR/support/analyzeHeadless" /tmp/sh3-ghidra sh3 -import <your sh3.exe> -scriptPath re/ghidra -postScript ExportFunctions.java re/out/functions-sh3.json -deleteProject`
2. Apply the port's byte patches (widescreen, title menu without Exit) to a copy of the executable:
   `python3 tools/patch_exe.py <your sh3.exe> game/sh3.exe re/out/functions-sh3.json`
   It checks every site against the original bytes and adds the one extra function the patches call to `functions-sh3.json`. Run it on an unpatched copy.
3. Generate the C code from the patched copy: `python3 recomp/x86rec.py --target sh3` (reads `game/sh3.exe` and `re/out/functions-sh3.json`, writes `port/gen-sh3/`; a minute or two).
4. Build the package: `docker/build-vita.sh`. The first run builds the Vita SDK image (5–10 minutes); the result is `build/sh3.vpk` (title ID `SILH00003`).
5. Install `build/sh3.vpk` and copy the game files as above.

`game/`, `re/out/` and `port/gen-sh3/` are derived from the game: they are ignored by Git and must never be shared.

### 2. Convert the movies (recommended)

The original `.000` movies play at about 20 fps on the Vita. Converted to MP4, they play with the Vita's hardware video decoder at a steady 30 fps:

1. Make sure `ffmpeg` and `ffprobe` are on your PATH.
2. Run `python3 tools/convert_movies.py "<your game>/data/movie"`. It decodes each `.000` with the verified reference algorithm and writes `<name>.mp4` next to it (H.264 High level 3.1, yuv420p, AAC-LC 48 kHz stereo; the duration is checked against the source). All seven movies take a few minutes. `--only op` converts one movie, `--out <folder>` writes elsewhere, `--check` only verifies the sources.
3. Copy the `.mp4` files to `ux0:data/sh3-vita/data/movie/` on the Vita, next to the `.000` files. Once a movie has its `.mp4` there, its `.000` can be deleted to save space (the port stands the `.mp4` in for the game's own file checks).

Without the `.mp4` files the built-in decoder plays the `.000` files unchanged. The converted files are derived from game data: never commit them, never share them.

Logs go to `ux0:data/sh3-vita/sh3log.txt` (earlier runs are kept as numbered copies).

With FTP on the console (VitaShell: SELECT once its SELECT button is set to FTP, or the vitacompanion plugin), `tools/vita.sh` does the round trip from the computer: `tools/vita.sh ip <address>` once, then `tools/vita.sh vpk` (upload `sh3.vpk` to `ux0:data/`), `tools/vita.sh install` (replace only the eboot after a rebuild), `tools/vita.sh pull` (logs, `env.txt`, screenshots and a list of crash dumps into `build/console/`), `tools/vita.sh rmdisp` (clear the game's "crashed last time" marker). For a crash, `tools/vita.sh diag on` before the run uploads `tools/env-diag.txt` as `env.txt`: the log is written line by line (`SH3_LOGSYNC=1`, slower) so it keeps its last lines, with stats every 2 s and large VRAM drops; `diag off` removes it. This project provides no download of game files or of any Sony module.

## Options

The game renders at the Vita's native 960x544 (a port of ThirteenAG's SilentHill3.WidescreenFix, GPL-3.0, following sh3-nx's approach): gameplay is Hor+, the interface stays in a centred 4:3 area. The pad's L and R change the Options pages.

**Options → Configuration**, reached from the title menu, has the port's own settings in place of the PC rows that mean nothing on a Vita. Every choice is applied when you confirm and saved in `sh3port.ini` in the game folder (`ux0:data/sh3-vita/` on the Vita). The Western menus show the new labels; the Japanese, Korean and Chinese menus keep the original ones.

| Row | Choices (default in bold) | Replaces the PC row |
|---|---|---|
| Fog | Low / **Medium** / High | Resolution |
| Textures | Low / **Medium** / High | Screen Mode |
| Rendering Resolution | 512x512 / 640x368 / **720x408** / 848x480 / 960x544 | (the PC list of sizes) |
| Frame Rate | **Locked 30/20** / Unlocked 30 / Unlocked 60 | Gamma Correction |
| Backgrounds | **4:3** / 16:9 | Lensflare Quality |
| Real-Time Shadow | the game's own row | |

Each one in detail:

**Textures** selects the texture storage quality.

| Setting | Meaning |
|---|---|
| Low | Smallest storage: large A8R8G8B8 textures stored as RGBA4444 (visible colour speckle). |
| **Medium** (default) | RGB565 only for fully opaque textures, RGBA8 otherwise. |
| High | RGBA8 everywhere. |

Saved as `textures=0|1|2`. Its VRAM and speed cost on a Vita is not measured.

**Fog** selects the size the long runs of fog and particle sprites are drawn at; everything else keeps its size.
Saved as `fog=0|1|2`.

| Setting | Meaning |
|---|---|
| Low | A quarter of the width and height. |
| **Medium** (default) | Half. |
| High | Full size. |

Its speed on a Vita is not measured. `SH3_FOG_HALF=0|2|4` (full, half, quarter) wins over the saved choice.

**Rendering Resolution** is the size the 3D scene is drawn at before it is stretched over
the screen: 512x512 (the PC game's default), 640x368, **720x408** (default), 848x480 or 960x544 (native). Saved in
`sh3port.ini`. The bigger sizes cost GPU time and video memory; not measured on a Vita.

**Backgrounds**: the title, warning and load/save
backdrops in their own **4:3** (default), or stretched to 16:9. The map always fills the screen.

**Frame Rate** (the gamma stays as it was saved): what a scene too heavy for 30 fps does. **Locked 30/20** (default) drops to
a steady 20 fps and returns to 30 about a second after the scene fits again; motion stays even, and a late frame is a small
hitch. **Unlocked 30** never holds the game at 20: it runs as fast as the Vita manages, up to 30, at the right speed, but
movement and effects are less even under 30 fps. **Unlocked 60** is the same without the limit at 30: up to 60 fps in light
scenes, so the frame rate changes a lot from place to place.

## Status

Version 0.1.0, played on a real PS Vita (December 2026) through the opening and the first areas:

- **Working on the console:** boot, credits and content warning, the opening movie (30 fps from MP4), the title menu, New Game, the first areas, saving and loading, the Vita controls, music, cutscene audio and sound effects, widescreen, the options menu, and all of the game's visual effects.
- **Performance:** 30 fps in lighter areas, 20 fps in the heaviest ones (35–47 ms of game code per frame). Making the game faster is the next priority.
- **Not confirmed yet:** the other movies and the endings, anything past the first areas, long sessions, and the video memory cost of the bigger texture and rendering sizes.

It needs the extended memory budget (set in the package) and `libshacccg.suprx`. Open problems: [docs/KNOWN-ISSUES.md](docs/KNOWN-ISSUES.md).

## Building and working on it

The Vita toolchain runs in Docker (`docker/build-vita.sh`); the PC test image is `docker/host-build.sh` (`port/Makefile.linux`). Several names are inherited from the SH4 port and not renamed: the CMake target `sh4` and the `SH4_*` variables and options. `-DSH3=OFF` builds the inherited SH4 layout, which is not maintained here.

| Path | What's in it |
| --- | --- |
| `recomp/x86rec.py` | x86 to C recompiler (`--target sh3`) |
| `re/` | Ghidra export script and PE import lister |
| `port/` | Win32 / DX shim (`src/win32`, `src/dx`, `src/d3d8`), runtime (`src/rt`), Vita, PC and port-specific layers (`src/vita`, `src/pc`, `src/host`), vitaGL patches |
| `docker/` | VitaSDK image, `build-vita.sh`, `smoke.sh`, `host-build.sh` |
| `docs/` | Study and tracking documents |

## Debug environment switches

For development. They are read with `getenv`. On the Vita, put one `KEY=VALUE`
line per variable in `ux0:data/sh3-vita/env.txt` (read at startup, before vitaGL
initialises). On the PC, export them as ordinary environment variables. Defaults
are what the code does with the variable unset.

| Variable | Effect |
|---|---|
| `SH3_NO_MOVIE=1` | Movies unavailable: the movie graph cannot be created and the game moves on. For scripted runs. |
| `SH3_MV_MP4=0` | Vita: do not play `<name>.mp4` next to a `.000` with sceAvPlayer; always use the software decoder. Default: the MP4 is used when present (see "Preparation"). |
| `SH3_MV_FEED=0` | Vita, MP4 playback: stop feeding the game's own movie renderer black samples (default on: without them the game's movie loop runs at 10 fps). |
| `SH3_MV_TEX=phy` / `SH3_MV_APPUTIL=0` / `SH4_CDRAM_KEEP_MB=N` | Vita, MP4 playback: decoder frame memory in phycont instead of cdram / skip `sceAppUtilInit` / cdram left free for the decoder (default 32 MB). Defaults are the console-tested setup. |
| `SH3_MV_PRIO=0xA0` | Vita, MP4 playback: base priority of the sceAvPlayer threads (a thread priority, 0-255). |
| `SH3_NO_CREDITS=1` | Skips the port's credits page before the content warning (scripted runs). |
| `SH3_PACE=0\|1\|2\|3` | Wins over Options → Frame Rate: 0 the game's own limiter with the 30 fps cap (the older builds), 1 Locked 30/20, 2 Unlocked 30, 3 Unlocked 60. |
| `SH3_RES=WxH` | Forces one of the rendering resolutions over `sh3port.ini`. |
| `SH3_FPS=60` | Vita, with `SH3_PACE=0` only: turns the old 30 fps cap off. Options → Frame Rate → Unlocked 60 does it without the old pacing. |
| `SH4_INTERP=1` | Vita: turns on the frame interpolation inherited from SH4 (adds blended frames; off for SH3 because it undid the 30 fps cap). |
| `SH3_NATVERIFY=1` | Runs the recompiled originals of the native functions too and logs any mismatch (`[nat]`, `[natcheck]`). |
| `SH3_PERFNAT=0` | Runs the recompiled originals of the shadow, collision, particle and C runtime functions instead of the native ones. |
| `SH3_CORES=0` | Vita: lets the audio and helper threads run on the game thread's core again. |
| `SH3_TEXSUB=0` | Goes back to a full `glTexImage2D` for every texture upload. Default for SH3: in-place `glTexSubImage2D` when storage of the same size and format exists. |
| `SH3_CUBE=0` | Binds the spotlight cube-map stage as NULL, as before 2026-11-13: the warm cone of light on walls and characters disappears. Default: cube maps bound. |
| `SH3_TEXQ=0\|1\|2` | Forces the texture quality (Low / Medium / High) over `sh3port.ini`. |
| `SH3_TEXFREE=1` | Opt-in: frees guest-side texture copies after upload (PC: used guest memory 67.0 → 46.0 MB in the first room). Off by default; effect on a Vita not measured. |

PC-only: `SH3_GAME_DIR` (game folder), `SH3_SAVE_DIR` (write overlay so the game
folder stays read-only), `SH3_SHOTS=f1,f2` (PPM screenshots of the back
buffer), `SH3_TRACE`, `SH3_SYNCLOG`, `SH3_FILELOG`, `SH3_READLOG`,
`SH3_TRACE_SHADER`, `SH3_MEMCRC`, and `SH4_INPUT="frame:DIK[:duration],..."` for
scripted keyboard input.

## Thanks

The in-game credits page lists the first four:

- [sh4vita](https://github.com/vallfrr/sh4vita) by vallfrr, which this port is based on
- [sh3-nx](https://github.com/cutarev/sh3-nx) by cutarev, the rendering reference
- [vitaGL](https://github.com/Rinnegatamante/vitaGL) by Rinnegatamante, the OpenGL layer the port draws with (and vitaShaRK, its shader compiler bridge)
- [SilentHill3.WidescreenFix](https://github.com/ThirteenAG/WidescreenFixesPack) by ThirteenAG, ported for the widescreen
- [sh3vita](https://github.com/vallfrr/sh3vita) by vallfrr (lens flare switch, hospital filter)
- Silent Hill 3 Enhanced Edition for PS Vita by matfsouza: https://github.com/matfsouza/sh3vita (queued texture uploads, half-resolution fog, background shader compilation, native versions of the shadow, collision and particle code)
- [sh2-vita](https://github.com/AngeloGalav/sh2-vita) by AngeloGalav, the [VitaSDK](https://vitasdk.org/) team and [pl_mpeg](https://github.com/phoboslab/pl_mpeg) by Dominic Szablewski

AI-assisted port by [AngeloGalav](https://github.com/AngeloGalav). Third-party code compiled into the port is listed in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md), with texts in [LICENSES/](LICENSES/).

## License

The repository's [LICENSE](LICENSE) is the GNU General Public License v3.0; the third-party notices record which licensing questions are still open. Bundled third-party code keeps its own license.

This is a fan project, not affiliated with or endorsed by Konami or Sony. *Silent Hill* is a trademark of Konami Digital Entertainment and PlayStation Vita is a trademark of Sony Interactive Entertainment. Silent Hill 3 and its assets are not part of this project.

## AI disclosure

Most of this port's code, documentation and commit messages was written with AI coding agents (Qwen Flash Next, a local model, Claude Sonnet and Claude Opus), under direction from a person. Expect mistakes, and treat every claim as "checked on PC only" unless it says it was seen on a console. The approach and much of the runtime come from sh4vita.
