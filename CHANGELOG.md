# Changelog

## 0.2.0 — pre-release (2026-12-26)

Performance and smooth motion: the game runs at 30 fps in most of the places played on
a real Vita, and it stays at its right speed when it cannot.

- **Frame Rate** has three new values, each with its own description: Locked 30/20 (30, or a steady 20 in heavy scenes; back to
  30 about a second after the scene fits again, instead of 2 to 9 seconds),
  Unlocked 30 (anywhere from 30 to 20) and Unlocked 60 (anywhere from 60 to 20). They replace 30 Smooth, 30 Exact and Uncapped.
- Every frame now moves by the time it stays on screen, against rubber-banding when the frame rate is under its limit.
- Character animation moves by the time of its own frame, not the one before: less jitter in Heather's run between 20 and
  30 fps. Some is still visible on the Vita.
- The game keeps its speed when the graphics side, not the game code, is what makes frames late.
- Changing the resolution to a lower one no longer leaves the picture buffers in slow memory until a restart.
- Fades between menus and the game sample their copy in the middle of each pixel, against pixelation above 720x408.
- Flashlight shadows, collision, particles and some C runtime functions run as native
  code; the audio and helper threads stay off the game thread's core.

## 0.1.0 — pre-release (2026-12-08)

All of the game's visual effects are drawn on the PS Vita, and the port has its own
options menu. Played on a real Vita through the opening and the first areas.
Performance is the next priority: 30 fps in lighter areas, 20 in the heaviest.

- **Effects:** lens flares and light halos are drawn on the console (the game's flare
  visibility test is skipped, so a light behind a wall may keep its flare); fades no
  longer slide or tear; the inventory's status picture is no longer black; the map
  fills the screen.
- **Options → Configuration**, all saved in `sh3port.ini`:
  - **Frame Rate** (replaces Gamma Correction): 30 Smooth (default), 30 Exact or
    Uncapped. The game now waits for whole display refreshes instead of fighting
    the port's 30 fps cap, which removes the periodic 50 ms waits and the 20 fps lock
    after a single slow frame; 30 Smooth also stops motion jolting back and forth
    when frames run late.
  - **Rendering Resolution**: the size the 3D scene is drawn at, 512x512 to
    960x544 (720x408 by default); the pause screen's frozen scene follows it.
  - **Textures** and **Fog**: Low / Medium / High.
  - **Backgrounds** (replaces Lensflare Quality): menu backdrops in 4:3 or 16:9.
- **Speed:** texture uploads go through the render queue instead of waiting, fog and
  particles are drawn at half size, shaders compile in the background, a lighter
  screen filter in two heavy hospital rooms, and the D3DX math functions skip their
  CPU check.
- Credits page before the content warning, drawn in the warning screen's letters.
- Issue templates for bug reports and suggestions.

## 0.0.2 — pre-release (2026-11-17)

- The map shows Heather's arrow and the page arrows again.
- No more dark square over Heather's flashlight (the flare's visibility point had an
  undefined size on the Vita); lens flares themselves were still missing.

## 0.0.1 — development snapshot (2026-11-13)

First tagged state of the Silent Hill 3 port, spun off from the SH4 Vita port
(sh4vita). **Host-tested only: PC (Docker, Mesa software GL, dummy audio) and the
Vita3K+ emulator. Nothing has been confirmed on a real PS Vita.**

- Recompiler `--target sh3`, SIMD outside the CRI codec translated (J0/J1).
- Linked startup on the PC host: logos, content warning, title menu, New Game,
  in-engine intro and the first playable room (`tpf1`) with walking and wall
  collision (J2). Spotlight cube maps and wrapping stencil ops follow D3D8
  behaviour.
- Data formats documented and re-checked by `tools/j3_check_all.py` (J3).
- ADX/AIX/AFS decoders and the `.000` movie demangler, bit-exact on the host (J5
  groundwork; only the demangler is used by the runtime).
- Options → Configuration → **Textures** (Performance / Balanced / High, saved in
  `sh3port.ini`); Options → Resolution lists real modes.
- Credits page before the title screen and the version in the title menu's
  bottom-left corner, taken from `VERSION` (VPK `APP_VER` 00.01).
- Vita build: VPK title ID `SILH00003`, data in `ux0:data/sh3/`. Boots in
  Vita3K+ but showed a black screen at the last check; a Vita file-read-offset
  fix and texture-upload/timer churn reductions are in the source, not re-run.
- Release documentation: README, `THIRD_PARTY_NOTICES.md`, `LICENSES/`. Known
  gaps are listed in the notices (missing zlib/newlib/libgcc/taiHEN texts,
  LiveArea artwork origin, SceShaccCgExt GPL question).

Not in this snapshot's commits: the in-game opening movie (`op.000`), which plays
on the PC build in an uncommitted working-tree change.
