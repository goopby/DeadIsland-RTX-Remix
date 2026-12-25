# Dead Island GOTY + NVIDIA RTX Remix (work in progress)

A translation layer that lets [RTX Remix](https://github.com/NVIDIAGameWorks/rtx-remix) ray trace Dead Island (2011/GOTY, 32-bit, Direct3D 9).
Remix expects old fixed-function games. Dead Island draws everything with its own shaders and deferred lighting, so on its own Remix cannot tell
walls, lamps, shadow passes and HUD apart. This `d3d9.dll` sits between the two and translates.

**Status: a proof of concept looking for a developer to take over.** The opening hotel room looks close to the original. Everything past it is
mostly untested. There are no plans for further updates by the original poster: fork it, fix it, publish it.

## Install
You need your own copy of the game and the RTX Remix runtime (developed against a build that reports `remix-main+5a7eec84`).

1. Back up the game folder.
2. Copy the Remix runtime into the folder with `DeadIslandGame.exe`: its `.trex` folder and its 32-bit `d3d9.dll` (the bridge).
3. Rename that bridge `d3d9.dll` to **`di_remix.dll`**.
4. Copy the three files from `install/` next to it.
5. Start the game. It opens in the original look; **F9** turns ray tracing on.

Remove: delete `d3d9.dll`, `di_remix.dll`, `DI-camera.ini`, `rtx.conf` and `.trex`, or restore the backup.

| Key | |
|---|---|
| F9 | original look / ray tracing |
| F8 | HUD on top of the ray traced picture |
| F7 | record one frame (draws, shaders, textures, geometry) to `DI-dump` |

`DI-camera.ini` explains its settings. Most edits apply within 3 seconds, `rtx.conf` needs a restart.

## What works (hotel room)
- World geometry with the right textures, UVs and tints, including instanced copies
- The game's lamps as real lights, flashlight, glowing lampshades and window panes
- Blood, signs and floor emblems, HUD on top
- Flicker standing still: 0 to 0.38% of the picture in 8 directions
- Average brightness about 0.9 to 1.1x the original, measured before the last changes to the shipped settings

## What does not
- **Outdoors, sun, bathroom, hallway and the rest of the game**: untested or not re-tested
- Glass, particles, screens and sky are not ray traced
- `beam1`/`beam2` in the ini are aimed by hand for the hotel room; other window lights only get an automatic trim
- The striped window light is missing: Remix lights cannot project the game's cookie textures
- Leaves are too dark, dark corners too light, pillows look faceted (smooth normals are off because they caused wall flicker)
- With ray tracing *off* the picture still goes through Remix, which turns lampshades and some clothes green
- Remix can crash if the window loses focus while a level loads
- Developed on one PC, at 2560x1440 only
- No bump maps are included, because they come from the game's own files (see below)

## Where to go next
1. **Match lamps by measurement instead of by eye.** Remix can be made fully linear (`rtx.tonemappingMode = 0`, `rtx.tonemap.tonemappingEnabled = False`,
   grading and bloom off), so light adds up. The DLL has the switches: `lamp_from`/`lamp_to` or `solo=x,y,z` show single lamps, and
   `[lamps] l1=x,y,z,r,g,b` multiplies one lamp's colour. `tools/lampshots.py` takes the photos and `tools/solve.py` fits the strengths. The solver passes its
   own synthetic test, but the photo script has **never completed a run in the game**. Allow about 2.5 s after each change, and keep
   `rtx.suppressLightKeeping = True`, or Remix keeps showing the old lamps.
2. Pass the outdoor sun to Remix.
3. End lights at the game's range. Remix light never stops, which is the main reason for wrong light on far walls.
4. Fix smooth normals for instanced copies.

## Source
- `src/camera.cpp`: the proxy: filtering, instancing, lamps, overlays, HUD, recording
- `src/material.inc`: runs the game's pixel shaders on the CPU to find colour textures and tints
- `src/normals.inc`: smooth normals (off by default)
- `src/gen.py`: writes the COM forwarding code from the Windows SDK's `d3d9.h`
- `docs/NOTES.md`: how each problem was found and fixed, and what was ruled out

Build: Visual Studio with C++ (x86) and the Windows SDK, plus Python 3 on the path, then run `src/build.cmd`. `tests/run.py` then tries the DLL
without the game, on a small test scene.

## Tools (Python 3 with numpy and Pillow)
Press F7 in the game, copy `DI-dump` somewhere, then:
- `shader_dis.py DUMP` disassembles the recorded shaders (needed by `bumpmaps.py`)
- `pick.py DUMP` draws a map of which draw and shader each object is
- `whichlamp.py LOG DUMP x,y ...` lists the lamps that reach a pixel (log with `lamp_log=1`)
- `bumpmaps.py OUT texhash.exe LOG DUMP ...` makes a Remix mod with the game's bump maps from your own copy (log with `paint_log=1`; build
  `texhash.exe` with `build_texhash.cmd`). Do not share its output, it contains game content.
- `around.py NAME` measures flicker in 8 directions. It, `turn.py` and `lampshots.py` move the mouse and need the game in front.
  `lampshots.py` needs the game folder in the environment variable `DI_GAME`.

## Credits and licence
MIT, see `LICENSE`. `src/xxhash.h` is by Yann Collet (BSD 2-Clause, text in the file). Written largely with AI assistance (ChatGPT and Claude), so review the
code before relying on it. Not affiliated with or endorsed by Techland, Deep Silver or NVIDIA. No game or NVIDIA files are included.
