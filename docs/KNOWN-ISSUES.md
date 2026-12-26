# Known issues

State of the PS Vita build as of 26 December 2026 (version 0.2.0). "Console" means
seen on a real PS Vita; "PC" means the Linux test build only.

## Open

| Issue | Where | Notes |
|---|---|---|
| Performance: 20 to 30 fps depending on the area | Console | Mostly 30 fps in the places played; the heaviest ones do not reach it. Options → Frame Rate decides what happens there: Locked 30/20 (default) holds a steady 20, Unlocked 30 runs anywhere from 30 to 20. The game keeps its speed down to 20 fps; below that it slows down, as the original does. High rendering resolutions make drops more likely. Loading spots drop briefly. |
| Some jitter below 30 fps | Console | Heather's movement can still look uneven between 20 and 30 fps, even after the pacing and animation fixes in 0.2.0. Locked 30/20 or a lower Rendering Resolution may help. Being worked on. |
| Lens flares not hidden by walls | Console | The port skips the game's flare visibility test (as the game's own `lensflare_ztest` setting does), so a light behind an obstacle may keep its flare. `SH3_LENSFORCE=0` in env.txt restores the test. |
| Movies at about 20 fps from the original `.000` files | Console | The game copies every frame into its 512x512 movie texture and the port re-uploads it each frame. Convert the movies to MP4 (README, Install): the hardware decoder plays them at 30 fps. |
| MP4 movies: fades drawn under the video | Console | Fades and overlays the game draws over a movie end up under the MP4 video. The MP4 player keeps 32 MB of video memory aside. |
| Jagged edges | Console | No anti-aliasing: everything is drawn into off-screen buffers without multisampling. |
| Room sound effects play "dry" | Console | Footsteps, doors and items play, but the DirectSound effect the game asks for on them is not emulated. |
| Most of the game | Console | Only the opening and the first areas have been played. Other movies, endings, later areas and long sessions are unconfirmed. |

## Confirmed on the console (15 November 2026)

- Movies at 30 fps through the MP4 path.
- The credits page before the opening movie, and the title menu without Exit.
- The Vita button layout described in the README.
- In-game sound effects (footsteps, doors, items).
- Saving and loading a game.

## Confirmed on the console (17 November 2026)

- The dark square over Heather's flashlight is gone (the flare's 1-pixel visibility point was drawn at an undefined size on the Vita).
- The map shows Heather's arrow and the page arrows again.

## Confirmed on the console (24 November 2026, after 0.0.2)

- Lens flares and light halos are drawn, in the flashlight cutscene.

## Confirmed on the console (8 December 2026, 0.1.0)

- Fades no longer slide or tear, the inventory's status picture is drawn, the pause screen shows the frozen scene at the right size.
- Options → Configuration: Rendering Resolution, Backgrounds and Frame Rate rows; the Frame Rate pacing switches between two and three refreshes per frame as designed.

## Confirmed on the console (22-26 December 2026, 0.2.0)

- Performance is much better than in 0.1.0: mostly 30 fps in the places played.
- The game keeps its speed during frame rate drops.
- Going from 960x544 back to 720x408 no longer leaves the game slow until a restart.
- Fades between menus and the game are no longer pixelated above 720x408.

## Things to know

- **Requirements:** a Vita with custom firmware, `ur0:data/libshacccg.suprx`, and the 2003 PC release of the game (`sh3.exe` SHA-256 `8ff8f748…0918`). The package sets the extended memory budget; without it the game runs out of memory.
- **Controls file:** if the game has written `ux0:data/sh3-vita/key.ini`, its bindings replace the port's layout. Delete it to get the default layout back.
- **Resolution:** the screen is always 960x544; Options → Configuration → Rendering Resolution sets the size the 3D scene is drawn at before it is stretched (720x408 by default).
- **First launch:** the shaders are compiled on the console the first time each one is needed, so the first minutes stutter more than later runs (the compiled shaders are kept in `ux0:data/sh3-vita/shc-r1`).
- **Logs:** `ux0:data/sh3-vita/sh3log.txt`. Include it when reporting a problem.
- **Vita3K:** the emulator is useful for some checks but does not behave like the console here; results from it are not console results.
