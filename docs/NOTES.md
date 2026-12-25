# Development notes

Newest findings are in the last sections; earlier numbers and values may be superseded.

## What it does

1. **World only.** Solid draws that use the game camera and go to the main world target are ray traced. Everything else is wrapped in an occlusion query, which makes Remix leave it to the game's own renderer.
2. **Instancing.** The game draws many copies of an object in one call. Remix only stores one copy, so each is drawn separately with its real world matrix, read from the instance stream.
3. **Textures.** Slot 0 is usually the normal map. The pixel shader is analysed to find the colour texture, which is moved to slot 0 for that draw.
4. **Texture coordinates.** The vertex shader is patched so the real UVs are in the first TEXCOORD output, where Remix looks.
5. **HUD.** A dummy orthographic draw makes Remix output its image just before the HUD, so the HUD lands on top.
6. **Lamps.** The game's light draws carry each lamp's position, range and colour. They are passed to Remix as real lights and remembered while off screen.

## Lighting settings

- lamp_scale in DI-camera.ini: lamp brightness. Edits apply within 3 seconds, no restart.
- rtx.conf (needs a restart): off-screen objects are kept in the scene, auto exposure is off, and Remix's fake sun is replaced by a dim, even light at the camera. rtx.tonemap.exposureBias changes overall brightness, rtx.fallbackLightRadiance the dim light.

## Keys

- F9: original look <-> ray tracing. The game starts in the original look (start_mode in DI-camera.ini).
- F8: HUD on top on/off (on by default)
- F7: write one frame of draw data and shaders to DI-dump, for debugging

## Known gaps

- Glass, particles, screens and sky are not ray traced. Overlays (blood, emblem, signs) are, since the third round.
- Cut-out shapes can show as solid (fixed for the ones that use texture alpha).
- Outdoor sunlight is not passed to Remix yet, only lamps and spotlights. Outdoors is untested.
- A lamp that is hidden behind a wall is forgotten after about a second and comes back when the game draws it again.
- Only tested in the opening hotel room and its cutscene.
- Remix itself can crash during level load, seen when the window lost focus (null pointer in D3D9DeviceEx::ConsiderFlush). The same crash happened before this plugin existed.


## Flicker (2026-12-24)
Measured by filming the game window and tracing each flickering pixel back to the recorded triangles (F7 writes `DI-dump\geo.txt`).

- **Walls flicker standing still.** Whole panels jumped between two lighting states. The flickering pieces were almost all in draws that
  stamp several copies of one mesh at different angles; single copies were steady. Remix turns captured normals by the copy's world matrix
  but stores them once for all copies. Setting: `rtx.useVertexCapturedNormals = False` (normals come from the triangles).
  Cost: rounded objects look faceted. Still capture with the final settings: 0.7% of cells changing (swaying plants), walls steady; before, 28-38% (different views).
- **Surfaces flash while turning or moving.** Suspected, not proven: `rtx.uniqueObjectDistance` was 300 and panels repeat every ~290 units, so a
  new copy can take over its neighbour's history. Now 30. Four of five test turns in the living room settled within a frame,
  one took ~6 frames. The bathroom floor, where it was seen, has not been re-tested.
- Off-screen objects (`rtx.antiCulling.object.enable`) made no difference to the still flicker (32% with it off), so it is on again: things
  behind the player keep casting shadows.
- Ruled out: lamp list changes, lamps not sent, objects vanishing, holding objects 12 frames, RTXDI sampling.
- Fixed on the way: unused light slots were sent as black lights, which Remix turns into 0/0. They are now switched off.

## Other settings
- `rtx.suppressLightKeeping = True`: lamps go out at once (flashlight used to linger).
- Flashlight: rebuilt as a spotlight beside the camera; `flashlight_scale`, `flashlight_cone`. It dims with the game's battery colour.
- Test switches in `DI-camera.ini`: `lamp_repeat`, `lamp_freeze`, `lamp_from`, `lamp_to`, `lamp_log`, `obj_log`.
- Texture mods need `rtx.enableReplacementAssets = True` in `user.conf` (it was False).

## Colours, textures and brightness (2026-12-24, second round)
- **Missing pieces**: the filter dropped every draw of two triangles. Flat pieces that write depth and have a colour texture now pass (ceiling strip).
- **Colours** (`material.inc`, ini `tints`): the plugin runs the game's pixel shader over 16x16 copies of its textures, then picks the one texture and
  tint that come closest. It is handed over as texture x vertex colour x TEXTUREFACTOR with the pixel shader unbound, which makes Remix use its
  fixed-function path. The original texture is still what Remix sees, so texture replacements keep working. `paint_log=1` logs every choice.
- `rtx.vertexColorIsBakedLighting = False`: vertex colours here are paint, not baked light.
- `rtx.useVertexCapturedTexcoords = True`: some meshes store coordinates x4096 and Remix read them raw (flat bamboo).
- **Glow** (ini `glows`): the additive second pass of light fittings is passed on; strength `rtx.emissiveBlendOverrideEmissiveIntensity = 20`.
- **Lamps**: game lamps stop at their range, Remix's do not, so tiny bulbs of strength 92 lit whole rooms. Strength is capped by `lamp_cap` (round) and
  `spot_cap` (spotlights). `lamp_scale` went from 6 to 2.5, fitted in the hotel living room only. Clean scan at 2: median 8/6/3 against 11/7/4 with RTX off;
  another spot at 2: mean 9.4/8.6/6.4 against 8.8/7.3/5.5.
- `lamp_box` (turn a lamp away from a box side right next to it) never triggered in the lamps listed so far.
- Still flicker after this: 0.2% of cells.

## Third round (2026-12-25), judged against photos of the unmodded game
"RTX off" still runs through Remix and turns light-passing materials (lampshades, some clothes) green. That is a Remix fault, not the game's look.

- **Materials**: the alpha of the second render target holds a material number. Group 1 lets light through (leaves, cloth, blinds, shades), group 2 glows (window panes).
- **Finished pictures** (ini `full_colours`): surfaces coloured only in parts (bed, clothes) cannot be one texture x one tint. The game's shader is run over the
  whole picture once and Remix gets the result. Identical ones share a texture, 96 MB at most. These have new texture IDs, so replacements made for the
  original texture do not reach them. All other textures keep their IDs.
- **Leaves** (`leaf_pale`, `leaf_bright`): the game lights leaves from both sides without shadows, so ray traced ones came out dark and too green.
- **Overlays** (`decals`): blood, floor emblem, signs. Also as triangle strips and without an index buffer. Small white blurs (painted soft shadows) are left out.
- **Window beams**: Remix light does not stop at the lamp's range. A slanted beam is trimmed so it ends at the floor. `beam1`, `beam2`... aim one by hand:
  lamp x,y,z, direction, cone angle, new place, strength. The two in the ini are for the opening hotel room; other places only get the automatic trim.
- **Blinds** (`blinds_pass_light`): cloth-like surfaces right in front of a window lamp cast no shadow, as in the game.
- **Lampshades**: lit ones are drawn without shadow plus a glowing layer (`shade_glow`, `shade_white`). Bedside lamps are off in the real game.
- **Lamps behind slabs** (`lamp_drop`): spotlights inside a ceiling are moved past it. `round_gain`, `spot_gain`, `window_gain` scale each kind.
- **Tone**: the game's last pass mixes 30% grey into the picture: `rtx.tonemap.saturation = 0.7` with colour grading on. `rtx.localtonemap.shadows = 0`,
  because the default lifts dark areas about 4x.
- **Bump maps**: `tools/bumpmaps.py` writes the Remix mod from recordings (F7) and a log with `paint_log=1`. Remix wants octahedral normals; the game
  keeps x in alpha and y in green. Texture ID = XXH3-64 of the top level. 74 textures, 59 with bumps, all from the hotel room.
- **Smooth normals** (`smooth_normals`): the maths checks out, but it stays off because captured normals caused the wall flicker.

Results, hotel room only: mean brightness 0.90-1.07x of RTX off over the views measured (before: 1.9x). Flicker standing still in 8 directions: 0 to 0.38%, no walls.

## Known wrong
- Pillows and other round things look faceted (smooth normals are off).
- Very dark corners are lighter than in the original (median about 1.7x). The wall by the bedside lamp is yellower and lacks its bright cold streak.
- Carpet stripes from the window light are missing: Remix lights cannot project the game's stripe picture. Bed and couch highlights are weaker.
- The leaves are still darker than the original's.
- A glowing slit between the window blinds flickers.
- Not re-tested: bathroom floor, hallway, the rest of the game, outdoors.
