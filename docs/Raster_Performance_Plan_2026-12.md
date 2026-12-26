# Raster performance plan (2026-12-24)

Status: **steps 1, 2 and 4 built, step 5 measured and dropped, steps 3 and 6 replaced by cheaper changes (see Results).** The goal of
120 FPS at the firing desk is **reached in some runs, not in all**: 118 and 122 on average (sixth round). Rule: the same picture for less work. Quality presets are an addition, not the way there.

## Results (evening of 2026-12-24)
RTX 3070, 2560 x 1392, Raster High (no ray tracing), Vulkan. Runs vary by 1-2 ms.

| Place | Before | Now |
|---|---|---|
| Firing desk, no upscaler | 46 FPS | 60-65 |
| Firing desk, DLSS Quality | 74 | 86-92 (fast model 99-102) |
| Desk from above, no upscaler | not measured | 63-66 |
| Desk from above, DLSS Quality | 78 | 97 (fast model 98-103) |
| Start, no upscaler | not measured | 110-118 |
| Bistro in Facerun, two views of the street, no upscaler | not measured | 46 and 59 |
| The same, DLSS Quality | not measured | 81 and 92 |

- **Step 1, lighting per kind of pixel:** built as two pipelines (plain / extended), not as sorted tiles.
- **Step 2, lamp shadows in two layers:** built. Measured with mobs walking through the light.
- **Step 3, taps only at edges:** only the "fully covered" way out was built; leaving out weak lights brought nothing.
- **Step 4, interface glow:** built, only over the pixels that hold interface.
- **Step 5, work beside each other:** fog and probe relighting on the compute queue brought nothing: the graphics card is already busy all
  the time. Dropped.
- **Step 6, one pass for occlusion and indirect light:** not built. GTAO and SSR run at half resolution instead (SSGI already did).
- **Added:** contact shadow steps by their length on screen (0.4-0.7 ms), fog cells by pixels (**Cell Size (Pixels)**), DLSS **Model**
  Best / Fast.
- **Tried, no gain, taken out:** one-tap normal variance in the G-buffer. The glass shader has no single expensive part.
- **DirectX 12:** works again, but is slower than Vulkan at the desk (66 against 86-92 FPS with DLSS Quality). Not looked into.

## Compared with Godot (2026-12-25)
The lab frozen at the firing desk (424 meshes, 41 lamps, 8 with shadows, without arms, rifle, scripts and interface), the same models, places,
lamps and camera in Godot 4.8 Forward+; RTX 3070, 2560 x 1392, Vulkan, no upscaler. `GameProjects/ClosingTimeGodot` (README there).

| GPU ms | Ours | Godot |
|---|---|---|
| Bare: models, textures, lamps, no shadows | 5.5 | 1.8 |
| Bare with shadows | 6.6 | 2.0 |
| All effects | 13.4 | 5.9 |

One effect alone costs about the same in both (ambient occlusion 0.3 / 0.45, reflections 1.0 / 1.0, bounce light 1.8 / 1.2, TAA 0.4 / 0.6). The
gap is the base: our G-buffer resolve (2.2) alone takes longer than Godot's whole bare frame; lamp shadow lookups 1.1 against 0.2; glass 0.9.
These three came next (below). Found on the way: lamp housings block their own lamps in our shadow maps (casters nearer than the near plane count).

### After the work on materials, lamps and glass (2026-12-25, the picture unchanged)

| GPU ms | Before | Now | Godot |
|---|---|---|---|
| Bare: models, textures, lamps, no shadows | 5.5 | 5.1 | 1.8 |
| Bare with shadows | 6.6 | 5.9 | 2.0 |
| All effects | 13.4 | 10.1-10.5 | 5.9 |
| Pass: deferred lighting (all effects) | 3.9 | 2.2 | |
| Pass: G-buffer resolve | 1.8 | 1.3 | |
| Pass: glass | 1.1 | 0.6 | |

- **The cause was registers, not arithmetic:** settings and instance data copied as a whole stay in registers from the first line of a shader
  to its last; the lighting used all 255, so few pixels ran at a time. Read through addresses (Vulkan), light loops flat, area light code
  only in frames with area lights, the material resolve in a plain and a rest draw, mip feedback in a compute pass of its own.
- **Tried, no gain, left out:** separate glass shaders for simple glass. They used fewer registers and were slower (1.0-1.6 against 0.6 ms).
- **What is left of 10.3 ms:** lighting 2.2, SSGI 1.4, G-buffer 1.3, SSR 0.6, glass 0.6, GTAO 0.5, light probe capture 0.4 while they fill.
- **Forward+ instead? No (measured 2026-12-25).** The bare lab without soft shadows takes 3.96 ms. The same passes and render targets with almost
  no shader work in them: visibility 0.30, material resolve 0.27 (of 1.22), lighting 0.16 (of 1.20). So the design costs about 0.7 ms, the code
  in the two shaders about 2 ms. (Not in the floor: fetching and interpolating the triangle.) John Hable measured the same way on an RTX 3070 at
  1080p: big triangles forward 2.4 / visibility buffer 3.0 ms, triangles of about 10 pixels 5.2 / 4.2, of one pixel 15.0 / 8.9.
  `GameProjects/ClosingTimeGodot/tools/exp_floor.py`, `exp_floor2.py`. Next: leaner material and lighting shaders for plain surfaces.
- **Where the material resolve's 1.22 ms go (bare lab, cut off after each part):** passes and targets 0.27, finding the triangle and its UVs about
  0.05, colour + roughness 0.2, everything after 0.7: the normal map, its two extra reads for specular anti-aliasing, occlusion, emission. Virtual
  textures are 0.2 of it (without them 1.02; the floor is one, from 4096 x 4096 texels up). Anisotropic filtering (16x) is 0.2. Debug views, vertex colours and
  specular-glossiness cost nothing measurable. Tried, no gain, left out: a draw of its own for plain pixels with a virtual texture (1.16;
  with all effects 1.45 against 1.34). Next: fewer reads per virtual texture (each of five reads filters two mips by hand), a smaller G-buffer (56 bytes a
  pixel, 16 of them lobes a plain pixel has not).
- **Godot with 16x anisotropic materials** (`--aniso`; imported materials do not ask for it): 2.05 instead of 1.98 ms. The comparison stands.
- **Unreal 5.9, the same lab** (`GameProjects/ClosingTimeUnreal`, not in git; same models, lamps, camera, 2560 x 1392, no upscaler, run uncooked with
  `-game` on DirectX 12), GPU ms in one sitting:

  | | Godot 4.8 | Unreal 5.9 | Nox (Vulkan) |
  |---|---|---|---|
  | bare, with shadows | 2.05 | 5.37 | 5.68 |
  | bare, no shadows | 1.86 | 3.68 | 4.82 (about 4.2 once the light probes have filled) |
  | visibility + materials | - | 1.56 | 1.53 |
  | lighting, no shadows | - | 1.00 | 1.33 (with contact shadows) |
  | all effects | - | 15.0 a frame, 67 FPS (Lumen, fog, TAA) | 10.0, 100 FPS (SSGI, SSR, GTAO, probes, fog, TAA) |

  So the visibility buffer + G-buffer costs what it costs in Unreal; Godot's forward renderer is the cheap one in a small scene. "All effects" are
  different techniques, not the same picture. Our "bare" had contact shadows on, and its light
  probes were still filling, which the other two had not: the earlier gap to Godot was overstated by that.
- **The light probes (irradiance volume) already rest:** they capture only while they fill after a start (lab: 2720 probes, 120 a second, 23 s; all
  measurements above were taken in that time) and where the scene changes. Average 0.7 ms while they fill, 0.12 ms afterwards (the relight), 0.18 ms in the
  running lab with its mobs, none waiting. Nothing to win; measure 25 s after a start. The same view 25 s after a start: 10.4 ms on average.
- **Single frames mislead:** about 0.5 ms wanders from pass to pass (Forward 3D 0.02 or 0.67, SSGI 0.82 or 1.55), most likely other programs' work on the
  graphics card. Compare averages (`tools/series.sh` in ClosingTimeGodot takes them several times in one start).
- **Did the pictures skew the measurements? (checked, yes a little)** The lamps sat in their housings and lit less than Unreal's and Godot's (their housings
  let the light through): with the light in the housing's opening, as the game has it now, deferred lighting takes 2.99 ms instead of 2.2 and the firing
  desk 10.6 ms (94 FPS). The earlier comparison flatters ours by about 0.8 ms. Raster High also forced Auto Exposure on: other brightness, not other
  work (0.07 ms). Old files in `shader_cache` (3.9 GB) cost disk space only: a binary is found by its name, not by a search. TAA without its flicker:
  0.33 ms (0.29).
- **Packing the G-buffer tighter? Measured, not worth it.** A throwaway build with 36 instead of 56 bytes a pixel (normal 10 bit, emission 8 bit, lobes and
  motion half): the pass that writes it 1.30 instead of 1.34 ms, deferred lighting the same 2.98 (firing desk, 2560 x 1392, RTX 3070). The best case is
  under 0.1 ms and would cost banding in reflections and dim lamps' light. The time is in the shaders' work, not in the bytes.
- **SSGI's rays read a smaller depth (built):** steps further apart than 4 pixels read SSR's closest-depth pyramid, a level smaller than the step is long
  (at most a sixteenth of the size). Fastest frames: 0.81 to 0.55 ms at the firing desk. Pictures 27 s after the start: 0.37 of 255 apart on
  average, two unchanged runs 0.31. Always a quarter of the size was as fast and further off (0.41). Without SSR the pass builds a pyramid of its own.
  Compare a pass's fastest frames (`tools/exp.py` prints them): averages moved by 0.2 ms from start to start.
- **Lamps inside their housings** are dark in Unreal too: not a bug of our shadows alone. Usual there: the housing casts no shadow.
- **DirectX 12** is still much slower than Vulkan: 19-21 ms in the same place. It still copies the settings and instance data. Not looked into.

## Target
RTX 3070, 2560 x 1392, Raster High, the slowest place of the lab (the firing desk). Now: 74 FPS with DLSS Quality (13.5 ms), 46 without
DLSS (21.6 ms), Raster Medium 90 (11.1 ms).

A production game for comparison: Call of Duty: Black Ops 6, 2560 x 1440, Extreme, no upscaling (TechPowerUp's review): RTX 3070 62 FPS,
RTX 3090 92. Other settings and another scene, so an orientation, not a benchmark against us.

| Preset | Now | Target |
|---|---|---|
| Raster Medium, DLSS Quality | 90 | **120** |
| Raster High, DLSS Quality | 74 | **100 with steps 1-5, 120 with step 6** |
| Raster High, no DLSS | 46 | **62 (Black Ops 6 Extreme)** |

## Where the 13.5 ms go
About 5.9 ms do not depend on the resolution (DLSS 1.5, local shadow maps 1.0, light probes 0.6, interface 0.5, ...), 7.5 ms do.
The render graph runs all 61 passes one after another: their sum (13.45) is the frame (13.51), and no raster pass uses the compute queue.

Deferred lighting, by taking parts of the shader out (the same place, one run):

| Shader | ms |
|---|---|
| as it is | 2.80 |
| without debug views and the shading models and paths the lab does not use | 2.10 |
| the same, without local shadow lookups | 1.06 |
| the same, without lights | 0.67 |

So 0.7 ms are paid for code that no pixel here runs, and about 1.0 ms for looking up lamp shadows (up to 16 taps, plus the blocker search).

## Steps (the savings are estimates except where "measured" is written)
1. **One lighting shader per kind of pixel** (as Unreal classifies screen tiles by shading model): a compute pass sorts 8 x 8 tiles into
   plain / extended (clear coat, sheen, skin, toon) and draws each list with its own variant; debug views become a variant too.
   0.7 ms measured, less the sorting. Picture: must be identical.
2. **Lamp shadows in two layers** (as DOOM does since 2016): what stands still is kept in a map of its own, copied, and only what moves is
   drawn over it. 1.0 -> about 0.3 ms. Picture: must be identical. The sun's cascades already do this for voxels.
3. **Shadow taps only at shadow edges**: a small map per tile says "all lit" or "all dark" where that is certain; only the rest takes the
   full filter. About 0.4 ms of the 1.0. Picture: must be identical.
4. **Interface**: glow and visor effect only over the pixels that hold interface, the glow kept until it changes. 0.5 -> about 0.15 ms.
5. **Work beside each other**: GTAO, SSGI, fog and skinning (2.2 ms) become compute passes on the compute queue, next to shadow maps and
   G-buffer. About 0.8 ms; the least certain step, so a prototype with one pass is measured first. Light probe captures get a time budget
   (about 0.4 ms).
6. **One pass for occlusion and indirect light**: GTAO and SSGI walk the same depth buffer twice (1.6 ms with their filters); one horizon
   search gives both. About 0.6 ms. The picture changes a little, so before / after pictures go to the user before it stays.

Steps 1-5: about 3.4 ms, 13.5 -> about 10 ms (100 FPS). Step 6: about 9.5 ms. The rest to 8.3 ms (120 FPS) has to come from the G-buffer
(1.25), glass (1.0) and DLSS (1.5), and is measured again after step 5; DLSS Balanced instead of Quality is worth about 1 ms.

## Lighting pass (2026-12-25)
The frozen lab at the firing desk, Raster High, no upscaler: **2.95 -> 2.57 ms**, the same picture (mean difference 0.2 of 255).

| Part | ms |
|---|---|
| Contact shadows | 0.7 before, about 0.35 now |
| Lamp shadow maps (edge taps, soft edge search) | 0.6-0.7 |
| Light from the probe volume | 0.55 |
| The loop over the lamps itself | about 0.5 |
| Everything else | 0.4 |

- **Built:** the contact shadow ray in even steps on screen (Unreal's screen space ray: an addition a step, no division), four depths read at
  a time.
- **Tried, no gain, taken out:** the lamp shadow taps read in groups (2.59), only the edge taps grouped (2.58), only the search grouped
  (2.56), four reads a probe instead of seven (2.56).
- **Left to the settings, they change the picture:** fewer edge taps, no soft edge search (0.3 ms), contact shadows off (Unreal's default
  for a lamp).

## Fourth round: fewer pixels, fewer reads (2026-12-25)
The frozen lab at the firing desk, Raster High, Vulkan, 2560 x 1392, no upscaler; average (fastest frame) of the GPU in ms. The picture against the
one before: mean difference 0.27 of 255, which is what two unchanged runs differ by; brightness the same.

| Step | GPU ms |
|---|---|
| Before | 10.50 (10.03) |
| Specular anti-aliasing from the neighbours' normals (two texture reads fewer), effects read a small depth | 10.14 (9.31) |
| No lobe writes for plain pixels, motion vectors at half the bytes | 9.84 (9.18) |
| Light probes gathered for one pixel of 2 x 2 (0.55 to 0.17 + lookup), TAA reads its neighbourhood once (0.33 to 0.27) | 9.70-9.84 (8.87-9.04) |
| Small depths made before the G-buffer instead of between the effects (0.24 to 0.04) | 9.63 (8.8) |
| Ambient occlusion filter at half resolution (0.24 to 0.07) | 9.2-9.65 (8.8) |

The goal, 120 FPS (8.33 ms) at this place, is **not reached**: 104 to 108.

**Godot 4.8 and ours taken turns** (`GameProjects/ClosingTimeGodot/tools/both.sh`, four rounds, averages, the browser open for both and mostly idle; both with 16x
anisotropic filtering):

| | Godot | Ours |
|---|---|---|
| Lamp shadows, soft shadows, ambient occlusion, reflections, bounce light, bloom, fog, TAA, contrast + saturation | 6.0-6.3 | 8.5-8.7 |
| The same with light from all sides (Godot: SDFGI; ours: light probes) and our contact shadows | 7.2-7.5 | 9.2-9.6 |

Not the same in both: ours also has film grain, sharpening and vignette (Post Process 0.22 in all); each effect is the engine's own technique and
quality; Godot has no contact shadows; Godot's SDFGI and our light probes are different techniques.

- **Tried, no gain, left out:** fog, probe relight and reflection history on the compute queue; the ambient occlusion filter with grouped reads;
  no clear of the unused lobe targets; skipping lamps that add almost nothing (0.07 ms).
- **Open:** glass 0.75, lighting 2.3, SSGI 0.95 with its filters, the first pass after the G-buffer waits about 0.25 ms.

## Fifth round: code a pixel does not need (2026-12-25, evening)
The same place and settings as the fourth round. Averages (fastest frame); a video was playing in the browser next to it, which takes 4 to 8 %
of the graphics card.

| Step | GPU ms | FPS |
|---|---|---|
| Before | 9.2-9.6 | 104-108 |
| SSGI: what a ray hit is read after its loop (0.56 to 0.40) | | |
| The lamps' shadows looked up for one pixel of 2 x 2 first (lighting 2.33 to 1.93 + 0.28) | 8.93 (8.46) | 112 |
| ... in passes of their own (lighting 1.05, Lamp Shadow Check 0.31, Lamp Shadows 0.45) | 8.60 (8.11) | 116 |
| Lighting without water, clouds, sky haze, voxel world and ray traced inputs, picked by itself (0.95) | 8.49 (7.89) | 118 |
| Corners on another surface do not send a pixel to look again (0.45 to 0.38), reflection history in 4 bytes a pixel, no copy of depth and IDs without an upscaler (0.09), SSGI's depth in 4 bytes | 8.51 (7.70) | 117 |

The picture against the one before the round: mean difference 0.22 of 255, two unchanged runs differ by 0.27. **120 FPS on average is just missed**
(113 to 118 over the runs); frames nothing else interrupts take 7.7 to 7.9 ms (about 128 FPS).

**What was learned:** a graphics card reserves registers for the longest way through a shader, for every pixel. The shadow lookup's code in the
lighting shader cost 0.34 ms even where it was not used. Rare or heavy code belongs in a pass or a shader of its own. It does not hold
everywhere: the glass shader without its rare parts became up to four times **slower** (0.75 to 2.9 ms, measured again after a fresh start), so
every such split is measured.

**Waiting, not work:** ambient occlusion (0.22 or 0.6), the SSGI denoiser (0.20 or 0.5) and other small passes have two speeds; the large ones do
not. The settings (parallel recording, async compute) make no difference to it.

**Read for this round:**
- Variable rate compute shading, DOOM: The Dark Ages
  (https://developer.microsoft.com/en-us/games/articles/2026/04/variable-rate-compute-shaders-doom-the-dark-ages/): smooth areas shaded for
  several pixels at once, about 0.8 ms of its lighting. The nearest next step; it needs the lighting as a compute shader. Call of Duty does the
  same in software (https://research.activision.com/publications/2020-09/software-based-variable-rate-shading-in-call-of-duty--modern-war).
- Radiance cascades in 3D (https://odr.chalmers.se/items/9e42007a-bb60-440f-ba28-04410822758f): 2 ms at the lowest, 6 at medium, 26 at high
  quality. Our bounce light takes about 0.9: not taken.
- MegaLights (https://www.advances.realtimerendering.com/s2025/content/MegaLights_Stochastic_Direct_Lighting_2025.pdf): for ray tracing.

- **Tried, no gain, left out:** glass that looks a shadow up only where its lamp can be seen (0.75 to 0.81); glass and G-buffer without virtual
  textures, debug views, Custom Lit and the specular-glossiness materials (0.04-0.05); a wider or narrower rule for which pixels look again;
  render targets without storage use.

## Sixth round: smooth areas share their light (2026-12-25, night)
**Variable Rate Lighting**, a setting of its own (Renderer Settings > Raster GI, Fog and Probes), on with the raster presets. The idea of DOOM:
The Dark Ages and Call of Duty: neighbouring pixels of one smooth surface with the same shadows light one of two or of four.

| Same place and settings, off and on in turns | Lighting ms | GPU ms | FPS |
|---|---|---|---|
| Off | 0.96 | 8.80 | 113 |
| On (Lighting Rate 0.15 + Deferred Lighting 0.52) | 0.67 | 8.45 | 118 |
| Direct3D 12, off / on | 1.06 / 0.41 | 10.16 / 9.41 | |

- Running the lighting as a compute shader without sharing gains nothing (1.02 + 0.09 ms): the gain is the sharing.
- **Picture:** on against off 0.75-0.8 of 255, off against off 0.56-0.6 (lamps flicker, film grain); standing still it does not flicker more;
  no pattern with TAA off either.
- **Looser rules are not worth it:** any normal, colour, shadow or roughness allowed saves at most 0.04 ms more. The rules stay strict.
- Other scenes: animation test 0.37 to 0.31, voxel world 0.34 to 0.23, lighting showcase 1.02 to about 0.7 ms.
- **120 FPS on average is right at the edge:** 118 (114 to 120) in one start, 122 (120 to 124) in a later one.
- **With DLSS Quality** (1707 x 928 drawn, no Ray Reconstruction), in turns with no DLSS (122 FPS): model Best 150 FPS (6.7 ms, DLSS itself
  1.65), model Fast 175 FPS (5.7 ms, DLSS 0.8).

## Checked after every step
The desk, the mobs and the view from above (FPS and pass times, before and after), a picture compared pixel by pixel, NoxToolsTest, both
back ends.

## Not chosen
- Shorter lamps, fewer lamps, lower resolution as the default: they change the look.
- Going back to forward rendering: the visibility buffer and G-buffer cost 1.5 ms together and are not the problem.
