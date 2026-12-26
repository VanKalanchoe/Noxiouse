# Hybrid renderer, sky and VFX plan -- October 2026

> Future.md items 4 (hybrid renderer close to the path tracer, fallbacks, DLSS edge jitter, robust transparency /
> transmission), 6 (procedural sky) and 13 (VFX, particles, clouds). Companion to `RayTracing_Architecture_Plan_2026.md`
> (lighting techniques) and `Engine_Architecture_Plan_2026.md` (frame / memory / render graph). Same contract: the user
> builds and tests, each phase ends with a user test, nothing here is built yet unless it says so.

## 1. Where the hybrid renderer stands (checked in code, 2026-10-18)

| Part | Raster (hybrid) path today | Path tracer |
|---|---|---|
| Primary visibility | visibility buffer, meshlets, GPU culling, cluster LOD | ray traced |
| Direct light | analytic lights, RT shadow rays + NRD SIGMA, ReSTIR DI (RTXDI) for many lights | NEE / ReSTIR DI |
| Indirect diffuse | DDGI probes or ReSTIR GI, IBL fallback | multi-bounce |
| Reflections | RT reflections + NRD REBLUR/RELAX, IBL fallback | multi-bounce |
| AO | SSAO or RTAO | implicit |
| Transparency | **forward pass, unshadowed lights, IBL/DDGI ambient, plain alpha blend** (`Material_TransparentLit_Mesh.slang` header says it) | full BSDF |
| Transmission / refraction | **only lowers alpha** (`diffuseAlpha = baseColor.a * (1 - transmission)`), no refraction, no absorption | RTXPT BSDF: refraction, IOR, volume |
| Denoise / upscale | NRD per signal, DLSS / DLAA, DLSS-RR optional | DLSS-RR or NRD |

So the gap to the path tracer is mostly: transparent and transmissive surfaces, multi-bounce specular (glossy
inter-reflections), and the noise / lag of the single-bounce GI. The baseline the user asked for is "RT support
required, my modern rendering features required, no shadow maps", which matches the RT plan's baseline already.

## 2. The quality ladder (what "fallback" means here)

Every expensive feature gets one cheaper rung, all of them still ray traced (no shadow maps, no screen-space-only
paths as the *only* answer):

| Feature | High (target, near path tracer) | Fallback (lower-end RT GPUs) |
|---|---|---|
| Direct light | ReSTIR DI, 1 shadow ray per pixel, NRD SIGMA | RT shadow rays for the N strongest lights only, SIGMA |
| Indirect diffuse | ReSTIR GI (+ DDGI as a world-space cache for secondary hits) | DDGI only |
| Reflections | RT reflections, 1 ray, rough reflections fall back to DDGI/IBL above a roughness cut | RT reflections at half resolution, roughness cut lower |
| AO | RTAO | SSAO |
| Transparency | RT refraction ray for transmissive materials (§4) | raster refraction from the opaque scene color (screen-space) |
| Upscale | DLAA | DLSS Quality / Balanced |

Implementation: one `RenderQuality` preset struct in `Renderer` (today the toggles are individual Settings
checkboxes), applied as a whole and saved with the project; the Settings panel keeps the individual overrides.
Auto-detect picks the fallback preset on GPUs below a VRAM / shader-model threshold.

**Built (2026-10-18, untested):** `Renderer::RenderQuality` Low / Medium / High (+ Custom), Settings > **Render Quality**,
saved in the project file (`RenderQuality: Auto | Low | Medium | High | Custom`; the editor and NoxRuntime apply it when the
project opens). Auto picks by the GPU's memory budget: < 6.5 GB Low, < 10 GB Medium, else High.

| Preset | Shadows | Reflections | AO | Diffuse GI | Direct light | DLSS |
|---|---|---|---|---|---|---|
| Low (fallback) | RT + SIGMA (sun), a ray per light (others) | IBL | SSAO | screen probes, 24 px (§2c) | loop, every light shadowed | Performance |
| Medium | RT + SIGMA | RT + REBLUR | SSAO | screen probes, 16 px | loop, every light shadowed | Balanced |
| High (near the path tracer) | RT + SIGMA | RT + REBLUR | RTAO | screen probes, 16 px | loop, every light shadowed | Quality |

(Until 2026-10-19 the GI column was DDGI / DDGI / ReSTIR GI + REBLUR (§2c), and Medium / High used ReSTIR DI + REBLUR for
direct light -- the user found ReSTIR DI broken; it stays selectable. The loop already traces a shadow ray per light in range
per pixel, not only for light 0 as older notes said.) Glass refraction is on in all three. Changing one setting afterwards shows Custom for the session. Not yet: half-resolution
reflections and a roughness cut as their own rungs.

### 2b. DDGI fixed and made camera-following (2026-10-19, untested)

The user reported GI as "broken or slow". DDGI (the Low / Medium rungs, and what Auto picks on an 8 GB card) was broken in any
project not in meters: the probe grid was a fixed box at the origin in raw world units (22 x 10 x 14 probes 1.8 units apart --
40 cm wide in a centimeter project like Facerun's Bistro), and the distance moments clamped ray lengths at 100 world units (1 m),
so the visibility test rejected most probes and surfaces went dark. Now:

- **The volume follows the camera** (Settings > DDGI > Follow Camera, on): first 20 x 10 x 20 probes 2 x 1.5 x 2 m apart (about
  38 x 13.5 x 38 m around the camera; now cascades, below), spacing in meters scaled by the project's world unit, snapped to whole cells and scrolled with
  **toroidal addressing** (a probe's atlas slot is its world grid coordinate modulo the counts: `DDGICommon.slang`
  `ddgi_storage_index` / `ddgi_local_coord`), so probes keep their history while the camera moves; the probes that come in on a
  side start over (`ddgi_probe_entered`, from the per-frame shift in the uniforms). Off: the old fixed grid, now in world units.
- **The volume's faces blend into the environment's irradiance** over one cell, instead of the edge probes stretching over
  everything outside.
- **Unit-aware limits**: the distance moments clamp at 1.5 cells and are stored in meters (the atlas is 16-bit float: squared
  centimeters would overflow it), the Chebyshev variance floor is (2 cm)^2, the debug spheres' radius is in meters.
- **Probe classification**: rays that hit the back of single-sided geometry are marked (negative distance); a probe that sees more
  than a quarter back faces is inside something and is switched off (irradiance alpha 0, skipped when shading; dark red in the
  probe-sphere debug view), so walls no longer have dark probes behind them bleeding in.
- **Update budget** (Probe Updates: every probe / half / a quarter a frame, in turn; probes that scrolled in always update):
  half by default, a quarter on Low -- a quarter of the rays of tracing every probe each frame on Low.
- **Energy**: the probes hold irradiance / pi (as the lighting reads them); the second bounce inside DDGI and the ambient term of
  ray-hit shading (RT reflections, ray traced glass) divided by pi once more, which made multi-bounce light about three times too
  dark. Fixed.

- **Cascades (2026-10-19, after the user's test: "across the street in Bistro is already not lit by GI"):** the single
  camera-following volume (~38 x 13.5 x 38 m) was too small. Now Cascades (default 3, 2 on Low) nested volumes of 20 x 12 x 20
  probes, each Cascade Scale (3x) wider than the one inside: 2 m cells over ~38 x 22 x 38 m, 6 m over ~114 x 66 x 114 m, 18 m over
  ~342 x 198 x 342 m. Probes are stored cascade after cascade in the same atlases (`UniformBufferObject::ddgiCascades`, one
  `DDGICascade` per cascade: origin, spacing, toroidal scroll, shift). Shading uses the finest cascade around the point and
  hands over to the next coarser one over its last cell, then to the environment. Each further cascade updates half as often
  as the one inside it (so three cascades cost about 1.75x the probe updates of one, not 3x); debug spheres scale with their
  cascade.
- **Cheaper probe rays in many-light scenes:** a probe ray's hit used to trace a shadow ray to every light (Bistro has many).
  Up to 4 lights still get one each; with more, every light's unshadowed contribution is summed (no rays) and two lights are
  picked in proportion to it (weighted reservoir sampling) for the only two shadow rays -- unbiased, the noise averaged by the
  probes' temporal blend.

- **Smooth walls, no flicker (2026-10-19, after the user's test: "wiggly, not smooth across the board compared to the path
  tracer; some flickering on window edges and curtains"):** the shading now weights probes the way RTXGI does --
  - a flat **geometric normal** (rebuilt from the depth buffer in DeferredLighting, `ddgi_geometric_normal`: nearer-side
    neighbours, so silhouettes do not bend it) for the sample offset and the backface term; the normal-mapped normal only
    picks the irradiance direction. Weights that followed the normal map made the probes' light wiggle with every bump;
  - a **smooth backface term** ((cos + 1) / 2)^2 + 0.2 instead of dropping probes behind the tangent plane at once;
  - the sample point offset mostly **towards the viewer** (0.8 view + 0.2 normal, Normal Bias x 1.5 cells);
  - RTXGI's **gentler Chebyshev** (cubed, at least 0.05) instead of a remapped fourth power, and its **weight crushing**
    below 0.2.
  - **Classification blended over time** (the probe's alpha follows the same hysteresis as its light): probes near the
    back-face threshold (thin curtains, window frames) fade instead of flipping on and off -- the flicker.
  - **The sun always gets its own shadow ray** in probe-ray shading; only local lights are picked by reservoir sampling
    (a picked sun flickered).

Not done: probe relocation (moving probes out of geometry instead of switching them off) and a faster ReSTIR GI (half
resolution / checkerboard) for the High rung.

### 2c. Screen-probe GI: the default diffuse GI (2026-10-19, untested)

After the DDGI fixes the user still saw DDGI as broken ("make a modern solution, rewrite if needed, close to Lumen / Godot").
A probe grid in world space is the wrong tool for the final gather: its cells cut through walls, so a wall's light is an
interpolation of probes on both sides of it (leaks, wiggles, classification flicker), whatever the weighting. Lumen's answer is
to gather from probes **on the visible surfaces** and keep a world-space cache only for what those probes' rays hit. That is
now **Diffuse GI mode 3, "Screen Probes"**, the GI of every quality preset (DDGI and ReSTIR GI stay selectable):

| Pass (`ScreenProbe*.slang`, `Renderer::addScreenProbeGIPasses`, after DDGI) | Output |
|---|---|
| **Place**: one probe per tile (16 x 16 px at render resolution; 24 on Low, whose DLSS Performance renders at half size) on a pixel of the tile that is not sky, at an offset that moves every frame (R2 sequence), with the surface's flat normal from the depth buffer | probe positions (RGBA32F) and normals |
| **Trace**: 8 x 8 rays per probe, uniform over its hemisphere, stratified and rotated per frame. Hits: lights (sun always with its shadow ray, every light when there are up to 4, else two picked by weighted reservoir sampling), emission, and **the DDGI cascades as the world radiance cache** (second bounce and beyond). Misses: the sky. Glass and clear blended surfaces let rays through (light through windows), alpha masks cut out, the back of single-sided geometry is black | ray atlas (RGBA16F, radiance + hit distance) |
| **Irradiance**: per probe a world-space octahedral irradiance map (6 x 6 + border, like DDGI's), the clamped cosine of each direction over the rays: E/pi = 2/N sum L max(0, d.w) | irradiance atlas |
| **Filter** (x2 by default): each texel averaged with the same direction of the 3 x 3 neighbouring probes that lie on the same surface (plane distance relative to the view distance, normal agreement) | irradiance atlas (ping-pong) |
| **Integrate**: per pixel, the 4 probes around it (bilinear over the jittered grid) weighted by plane distance and normal, read towards the pixel's normal-mapped normal; none on its surface: the 4 x 4 around; still none: DDGI / environment. Then **temporal accumulation**: last frame's result reprojected with the motion vectors, accepted per tap against last frame's depth and normal, blended by 1 / frames (up to 24); a jump of 8x shortens the history | per-pixel irradiance / pi (history, ping-pong) |

The deferred lighting reads it like DDGI (ambient diffuse = it x diffuse color; the sky's specular is occluded by it). The
probes start on the surface they light, so no light comes through walls; every pixel reads the same few probes as its
neighbours on the same surface, so walls are smooth; the jittered placement and the temporal accumulation average over the
tile, so small objects and corners converge to their own light. DDGI keeps running underneath (a quarter of its probes a frame
in this mode) as the cache for the rays' hits, its artifacts averaged away by 64 rays x the filters x the history.

Settings > Diffuse Global Illumination > Screen Probes: Screen Probe Spacing (8 / 12 / 16 / 24 / 32 px), Spatial Filter Passes
(0-3), Temporal Frames (1-64), Reset Screen Probe History; the DDGI settings below it are the cache's. Debug view 16 (Indirect
Diffuse GI Only) shows the result. Cost at 1080p render resolution, 16 px: 8160 probes, ~520k rays + their shadow rays a frame.

Not done: Lumen's importance sampling of the probe rays (by last frame's light and the BRDF), its adaptive extra probes where
the interpolation fails (here the 4 x 4 search and the DDGI fallback), and a screen-space trace before the ray trace.

**Everything else lit by the same GI (2026-10-19, after the user's test: "decals have a light white background compared to the
path tracer; looking through windows the inside loses its color, with GI off it comes back"):**
- **The cause of the pale veil was transparency, not GI**: the forward shader (Material_TransparentLit_Mesh.slang) scaled a blended
  surface's diffuse light by its alpha but added its reflection (sky, sun highlights) whole, so a decal's clear parts and
  low-alpha window glass laid the sky's reflection over what is behind them. Alpha is coverage now, for all of it, as the path
  tracer takes it (it keeps a blended surface with probability alpha). With GI on the inside of the Bistro is darker (the
  sky's light no longer reaches it unoccluded), so the constant veil over the windows hid its colors -- hence "GI off brings
  the color back".
- **One GI for every shaded point** (`SceneGI.slang`): the screen-probe pass also writes each pixel's distance from the camera;
  a point shaded elsewhere -- a decal or glass in the forward pass, an RT reflection or refraction hit -- that is the surface the
  camera sees at its pixel takes that pixel's screen-probe GI (a decal gets exactly its wall's light, a reflected or refracted
  object on screen the light it has when seen directly); other points take DDGI, then the environment. RT reflections now run
  after the GI for that. Forward surfaces also get the deferred lighting's specular occlusion.
- **Thin glass is no longer traced** on the High rung: an unbent view ray only finds the surface right behind the pane, which
  the screen-space refraction source already holds fully lit (GI, reflections, shadows); the trace shaded it more simply. Glass
  with a volume (thickness) is still traced.
- **Rough reflections from the GI** (screen probes): the environment's reflection hands over to the GI times the BRDF's
  specular albedo from roughness 0.35 to 0.8 -- a rough metal indoors reflects the room, not the sky.

Ray tracing resolution: every RT pass runs at the render resolution, which the DLSS mode sets (DLAA 100 %, Quality 67 %,
Balanced 58 %, Performance 50 %, Ultra Performance 33 % per axis; Settings shows "Rendering W x H -> W x H"). Performance traces a
quarter of DLAA's rays for every effect. Per effect: Screen Probe Spacing (24 px: about half the GI rays of 16 px), DDGI Probe
Updates, RT reflections off on Low.

**Ray Tracing Resolution, independent of DLSS (2026-10-19, untested;** the user: "DLSS lowers the textures too, I need the ray
traced effects alone lower"): Settings > Enable Hybrid Ray Tracing > Ray Tracing Resolution, Full / Half. Half: RT reflections,
the RT sun shadow mask and RTAO render into a half-width, half-height target, each texel tracing one pixel of its 2 x 2 block
(`rt_trace_pixel`, shaderIO.h), a different one every frame (`UniformBufferObject::rtSubsample` / `rtSubsampleOffset`, the four
over four frames). `RTUpsample.slang` brings each back to the render resolution before its denoiser: every pixel takes the traced
samples of the 3 x 3 blocks around that lie on its surface (depth within a few percent, normal agreeing), the nearest weighing
most -- blended for reflections and AO (the hit distance from the best match), the best match alone for the shadow mask (its
penumbra distance does not average). NRD's temporal accumulation then sees every pixel over the frames. A quarter of those
passes' rays; the GI keeps its own setting, the deferred lighting's shadow rays for local lights stay per pixel.

## 3. DLSS edge jitter (Future.md: "when DLSS is enabled, edge detection jittering")

**Cause (found, see `Status_Audit_2026-10.md`):** `Renderer::addEntityDepthBlitPass` (`UpscalePasses.cpp`) copies the
jittered render-resolution `Entity` and `Depth` targets to display resolution with a nearest blit. Everything that reads
`EntityHi` / `DepthHi` (the selection outline's edge detection, picking, the 2D overlay's depth test for the grid, gizmo
lines and collider wireframes) therefore shifts by the camera's sub-pixel jitter every frame. DLSS off = no jitter = no
problem, which is exactly what the user sees.

**Fix (built 2026-10-18, untested): the outline reads a non-jittered selection mask.** `Renderer::addSelectionMaskPass`
(`PostPasses.cpp`) draws only the selected entities' instances again, at display resolution, with `nonJitteredProj`
(`SelectionMask.slang`; the task stage is the visibility pass's own `Material_PBR_MeshTask.slang`, one direct draw per
selected instance, its GPU scene slot read from a small per-frame list). `Outline.slang` finds its edges in that mask
instead of `EntityHi`; with no mask (nothing selected in the draw list) it falls back to the entity IDs. The mask covers
the selection's whole silhouette, hidden parts included (UE also outlines selected objects behind others).

Why not a "de-jittered blit" (shifting the nearest blit by the jitter, the first idea here): at DLAA (1:1) the nearest
jittered sample of a pixel is the same one with or without the shift, so it changes nothing; with upscaling it halves the
error but edges still move. Only geometry rendered without jitter holds still.

**Built (2026-10-18, untested): the rest.** With a jittered camera the editor no longer blits the jittered `Entity` /
`Depth` to display resolution: `Renderer::addStableEntityDepthPass` (`UpscalePasses.cpp`, `EditorStableDepth.slang`) draws the
camera's visible instances again at display resolution with `nonJitteredProj` (both culling phases; depth-writing buckets,
then the transparent ones for their entity IDs, depth tested), so the 2D overlay's depth test (grid, gizmo lines, collider
wireframes), picking and the measure tool's depth hold still. Settings > DLSS > **Stable Overlays** (on by default; a depth-only
pass of the scene, editor only).

## 4. Transparency and transmission that hold up

| Phase | What | Notes |
|---|---|---|
| H2 | **Shadowed transparent lighting**: the forward transparent pass traces its own shadow rays (ray query in the fragment shader, the TLAS is bound) for the directional light and the ReSTIR DI reservoir light of the pixel underneath | today every light is unshadowed on glass |
| H3 | **Refraction (high rung)**: transmissive materials (`TransmissionFactor > 0`) are drawn in a separate pass after the opaque lighting; each pixel traces one refraction ray (IOR, thickness / volume absorption from `KHR_materials_volume`, already imported) against the TLAS and shades the hit from the G-buffer-free hit shading the path tracer already has (`PathTracerHit.slang`) | the path tracer's BSDF code is the reference |
| H3b | **Refraction (fallback)**: sample the lit opaque scene color behind the surface with an offset from the normal and IOR (screen-space), rough glass = blurred mip of the scene color | what most raster engines ship |
| H4 | **Order-independent transparency**: weighted blended OIT for many overlapping layers (foliage cards, particles), sorting by object as today otherwise | **built 2026-10-20, untested:** `Renderer::setOITEnabled` (Settings: Order-Independent Transparency, off by default); transparent meshes and alpha-blended particles into an accumulation (RGBA16F) and a revealage (R16F) target, `OITComposite.slang` resolves them over the HDR scene; additive particles add after it; glass still refracts the scene copy |
| H5 | Denoising for the transparent signals (RT shadows on glass, refraction) through the existing NRD front end | |

**Built (2026-10-18, untested):**

- **H2:** `Material_TransparentLit_Mesh.slang` traces one hard shadow ray (ray query, `forwardShadowed`) for the four strongest
  lights of each pixel (by their unshadowed contribution; the rest stay unshadowed) while RT shadows are on. The ray forces
  non-opaque so every candidate is decided in the shader: blended and transmissive occluders let the light through (glass
  neither throws a black shadow nor shadows itself), alpha-masked ones are cut out. The forward passes declare the TLAS read.
  The editor's extra viewports use the same shader for all surfaces, so they get shadows too.
- **H3b:** with glass in view (a lit transparent draw whose material has transmission), `addForward3DPass` splits: Forward 3D
  (unlit, sky), then the HDR image is copied with a mip chain of 2x2 averages (`ColorPyramid.slang`, "Refraction Source"), then
  **Forward Transparent** draws the transparent buckets. Glass bends the view ray by its IOR through the volume's thickness
  (`KHR_materials_volume` thickness x model scale; 0 = thin-walled, no bending), offsets the lookup by the exit point's screen
  offset, reads the mip `log2(size) * roughness * clamp(2 ior - 2)` (the Khronos viewer's rule), tints by the base color and
  takes out the Fresnel reflectance; it covers what is behind it by its alpha alone. Settings > **Glass Refraction**. Without
  glass in view the frame is unchanged. Not yet: volume absorption (attenuation color / distance are not imported), OIT (H4),
  denoising of the forward shadows (H5).
- **H3 (2026-10-18, untested):** in the Forward Transparent pass, smooth glass (roughness up to 0.08, fading into H3b by 0.2)
  traces what is behind it (`tracedRefraction` in `Material_TransparentLit_Mesh.slang`, flag `MESHLET_RT_REFRACTION`). Thin-walled
  glass (thickness 0) passes the view ray on unbent; glass with a volume thickness bends it in at the surface and out at the
  mesh's own far side, found with a ray that accepts this instance or a solid surface inside the volume (TLAS custom index =
  the GPU scene instance slot = `drawID`; other glass is passed), with total internal reflection mirroring it; an open mesh
  falls back to the thickness slab. A solid surface inside (a bulb's filament) is shaded and seen through the front surface with
  the volume's absorption over the distance (2026-10-31: it used to be passed, so an emissive filament stayed dark).
  Total internal reflection inside the volume is followed (up to 6 traces, `TracedRefractionMaxInternalBounces`), as the path
  tracer does: one reflection that then went on as if outside passed the mesh's other sides (glass is skipped). Measured on
  DispersionTest's prism seen from the front (CPU ray casts on the mesh): rays followed correctly before / now 88 / 100% at
  IOR 1.33, 78 / 99.5% at 1.5, 9 / 99.5% at 1.76, 7 / 95% at 2.42 (2026-10-31). The ray then goes on
  through the scene past blended / transmissive surfaces (alpha-masked ones cut out) and the hit is shaded by `shadeRayHit`,
  the RT reflections' hit shading moved into `RayHitShading.slang` (base color, every light with a shadow ray, DDGI or
  irradiance, emission); a miss reads the environment. So glass shows what is off screen or hidden behind other objects, and
  solid glass bends like a lens. On in the High preset, Settings > **Ray Traced Glass** (under Glass Refraction).

## 5. Procedural sky (Future.md item 6: "hazemut or something")

The user means one of the analytic / physically based sky models. Options:

| Model | What it is | For us |
|---|---|---|
| Hosek-Wilkie (2012) | fitted analytic clear-sky radiance, sun + sky, cheap closed form | the likely meant "hazemut"; easy, but no ground-level haze, no sunset color beyond the fit, no space view |
| Preetham (1999) | older analytic model | superseded by Hosek-Wilkie |
| **Hillaire 2020 ("A Scalable and Production Ready Sky and Atmosphere Rendering Technique", UE's SkyAtmosphere)** | physically based: transmittance LUT, multi-scattering LUT, sky-view LUT, aerial-perspective froxels, all from Rayleigh + Mie + ozone parameters | **recommended**: matches UE, gives sunsets, haze, aerial perspective on distant geometry, and works from the ground to space |

**Plan (Hillaire):**

| Phase | What |
|---|---|
| S1 | `SkyAtmosphereComponent` (planet radius, Rayleigh / Mie / ozone coefficients, sun = the `DirectionalLightComponent`), selected instead of the HDR cubemap on the `EnvironmentLightComponent` (mode: HDR / Procedural) |
| S2 | Transmittance LUT (256x64) and multi-scattering LUT (32x32) compute passes, recomputed only when the parameters change |
| S3 | Sky-view LUT (192x108) per frame, `Skybox.slang` samples it instead of the cubemap; sun disc |
| S4 | IBL from the sky: the existing irradiance / prefilter passes run on a cubemap rendered from the sky-view LUT when the sun moves (the RT miss shaders sample the same cubemap, so path tracer and raster agree) |
| S5 | Aerial perspective: a 32x32x32 froxel volume of in-scattering / transmittance applied to the lit opaque scene (this is also the start of the RT plan's Phase 7 volumetrics) |

Exit test per phase: sun at noon / sunset / below the horizon looks right in raster and path tracer alike, and the
path tracer and raster agree on the sky color.

### 5b. Built (2026-10-18, untested): S1, S2, S4 and the sun disc

- **Use:** Environment Light component -> **Source: Procedural Sky** is all it takes: without a Directional Light the sky's
  own sun (~54 degrees up, intensity 10 -- a daylight sky at exposure 1) is drawn and also submitted as the scene's
  directional light (direct light, shadows); **Add Sun Light** in the panel turns it into a real "Sun" entity. With a
  Directional Light, the first one is the sun (its rotation, color and intensity; the panel warns when it is weak -- a
  sun of intensity 1 gives a dark navy sky at exposure 1). The panel shows that light and its
  **Sun Elevation / Sun Azimuth** (dragging them rotates the light; not for a light with a parent), and warns when the sun
  is low (below 8 degrees: a sunset sky, dark above and orange at the horizon -- a new Directional Light with rotation 0
  shines horizontally, which is exactly that). Atmosphere: Air (Rayleigh), Haze (Mie), Haze Forward (Mie anisotropy), Ozone
  (scales of Earth's values, 1 = Earth), Ground Albedo, Altitude (km). Radiance Scale scales the sky's light as for an HDR
  map (not the sun's disc). Saved in the scene file, undoable.
- **`SkyAtmosphere.slang`**, after the paper's reference implementation: transmittance LUT (256 x 64, Bruneton's
  parametrization), multiple-scattering LUT (32 x 32, the paper's Psi_ms), then the sky raymarched into every mip of the
  environment cubemap (32 samples per ray on quadratically growing segments, planet shadow, ground bounce below the
  horizon). Earth constants: radii 6360 / 6460 km, Rayleigh (5.802, 13.558, 33.1)e-3 / km over 8 km, Mie 3.996e-3
  scattering + 0.444e-3 absorption over 1.2 km, ozone (0.650, 1.881, 0.085)e-3 in a tent at 25 +- 15 km.
  `SkyAtmosphereCommon.slang` holds what the skybox shares (planet, transmittance lookup).
- **One environment for everything:** the cubemap goes through the same irradiance / prefilter shaders as an HDR map, so
  skybox, raster IBL, reflections, DDGI and the path tracer's misses all see the same sky.
- **Sun disc** (`Skybox.slang`): the directional light's direction and angular diameter, dimmed and reddened by the
  transmittance in front of it, limb-darkened, antialiased by the skybox's 16 directions per pixel, hidden behind the
  planet. Its radiance is the illuminance over the disc's solid angle, capped at 64x the illuminance (the real ~15000x only
  saturates harder, and those pixels would skew auto exposure). Not in the IBL (the directional light already lights the
  scene; it would count twice) nor in the path tracer's view of the sky.
- **Updates inside the frame** (`Renderer::addProceduralSkyPass`, first pass of the frame graph): while the sky is the
  environment its textures stay -- environment 256, irradiance 32, pre-filtered 128 per face (an HDR map gets 512 / 64 /
  512; the sky has no sharp detail) -- and a frame whose settings changed rewrites them with compute passes: the LUTs only
  when the atmosphere changed, then the cubemap's mips, then irradiance and prefilter. Estimated ~1-2 ms in that frame, no
  CPU wait; full barriers before (frames in flight still read the textures) and after (the uniforms' IBL slots are not
  tracked by the graph). A dragged sun updates the sky every frame. The path tracer's environment importance map and
  accumulation restart after an update. Switching to the sky creates its textures and pipelines once (a short wait).
  **2026-10-18 fix:** the first version rebuilt an HDR-sized IBL set (512 prefilter at 1024 samples, ~550 M texture reads)
  with a GPU wait per step and pipelines created each time, debounced 150 ms after the last change: the ~1 s freeze after
  letting go of the sun. The IBL filter pipelines are now created once, for HDR maps too.
- **Aerial perspective (S5, built 2026-10-18, untested):** the paper's camera volume -- 32 x 32 froxels x 32 depth
  slices (a 2D array texture: rgb scattered light, a mean transmittance), slice z ending at 32 km * ((z + 1) / 32)^2,
  marched every frame from the camera with 2 samples per slice (`SkyAtmosphere.slang aerialPerspectiveMain`, the same
  medium, phase functions and LUTs as the sky). `DeferredLighting.slang` applies `color * T + scattered` at the end of the
  lit result, looked up by the pixel's distance. The pass is declared right before deferred lighting and imported into the
  graph, so it runs only when deferred lighting does (not in path-traced views) and its read is ordered by the graph.
  **Aerial Perspective** on the component multiplies distances (UE's distance scale): 1 = real air -- a grey object
  takes a light blue haze at 10 km (T 0.81) and heads for the horizon color at 30 km (T 0.55), barely anything within
  a few hundred meters -- so small scenes use 10-100 for a visible effect, 0 turns it off. Not applied yet to forward
  passes (unlit and transparent surfaces).
- **Volumetric clouds (built 2026-10-18, untested; Future.md item 13's clouds, plan V4)**, Schneider 2015 / Hillaire
  2016: a cumulus layer (Cloud Bottom 1.5 km, Thickness 2 km) raymarched into the environment cubemap's top mip with the
  sky, so skybox, IBL, reflections, DDGI and path tracer misses all see the same clouds. Tiling noise made once on the
  GPU when the sky is created (`CloudNoise.slang`): 64^3 Perlin-Worley + Worley FBMs for the shapes, 32^3 Worley FBMs
  eroding the edges (wispy below, billowy above), a 128^2 weather map spreading the coverage; 3D textures stored as 2D
  arrays and filtered between layers by hand. Per texel: 64 steps through the layer (jittered), six steps towards the
  sun per cloud sample, Hillaire's three multiple-scattering octaves, a two-lobe phase (silver lining towards the sun),
  ambient light from the sky's multiple-scattering LUT, the air in front of the clouds (distant clouds fade into the
  haze). The lower mips are now averaged from the top one (`downsampleCubeMain`) instead of raymarched (clouds would
  alias). Controls: Coverage (0.35), Cloud Density, Bottom, Thickness, Size (8 km noise tile), Offset (move it over time
  for wind; each change re-renders the sky). On by default. Previewed with a numpy port of the noise and the march
  through the engine's tonemap: scattered white cumulus at noon, grey undersides and a warm glow round a low sun.
  Cost: only when the sky updates; estimated a few ms more than the sky alone. Not yet: cloud shadows on the scene,
  per-frame animated clouds (wind needs a time-sliced update), clouds seen from above at high altitude.
- **Exponential height fog (built 2026-10-18, untested)**, UE's Exponential Height Fog, as a **Height Fog** section of
  the Environment Light (either source): density(y) = Fog Density * exp(-Height Falloff * (y - Fog Height)), its optical
  depth along the view ray in closed form (`HeightFog.slang`, one exp per pixel), Start Distance, Max Opacity; the fog is
  lit by the environment (its irradiance cubemap above the view direction, so it takes the sky's or the HDR map's
  color) tinted by Fog Color, or Fog Color alone; plus a glow towards the sun (Sun Glow x the sun's illuminance,
  pow(cos, Sun Glow Size)). Applied after the aerial perspective in deferred lighting and on the skybox at "infinity"
  (thick at the horizon, thin overhead). Defaults: 0.5 / km, falloff 5 / km (halves every ~140 m): ~10 % at the zenith,
  a soft band at the horizon, ~10 % on a surface 200 m away. Off by default; its parameters ride in the frame uniforms
  (read through the pointer: natural layout, the same as C++).
- **Applied** only from `Scene::SetRenderer` (main thread, every frame); the Submit Lights system, which may run on a
  worker, only reads the scale.
- **2026-10-18 fix 2, the wrong colors** ("light yellow above, brown-green below, a black cut"): push constants compile
  with **std430** rules in the engine (`SlangCompiler` sets GLSLForceScalarLayout, which does not reach push constants),
  so a `vec3` member starts on 16 bytes; the C++ structs were packed (scalar). From the first `vec3` on, the sky pass read
  every field shifted: the sun's color as its direction, the ground albedo as the sun's color, and the Rayleigh / Mie /
  ozone scales and altitude past the end of what C++ pushed (zero or garbage: no blue, the black regions); the skybox read
  the disc's angular radius from the altitude (cos = 0: a "disc" over half the sky, with a hard edge). Both structs now
  put each `vec3` on a 16-byte boundary followed by a float, so std430 and C++ agree, with `static_assert`s on the C++
  offsets; checked against the SPIR-V of the engine's own compile path (whole module, same options). Rule for new push
  constants: no `vec3` unless 16-byte aligned and followed by a 4-byte member.
- **Checked here:** every entry point compiles with slangc; push-constant offsets of the engine's compile path match C++;
  a float32 port of the passes renders the expected panoramas through the engine's tonemap (UC2, exposure 1): sun 10 at
  54 degrees a blue sky with a bright horizon and a glow round the sun, at 20 degrees deeper blue, at 4 degrees an orange
  band at the horizon; a numpy port of the passes gives a blue zenith at noon (blue / red ~4.9), a red-orange horizon towards the sun
  at 2 degrees elevation and a dark sky after sunset; 32 quadratic steps stay within ~6 % of 512 steps; the sun controls'
  rotation round-trips through the Euler angles the transform stores (error < 1e-5).
- **Brightness:** the sky is physically relative to the sun: at noon the zenith is ~0.03 x the sun's illuminance in blue
  (~0.013 in luminance), a sunlit white wall ~20x brighter, as outside. Auto exposure (camera) or Radiance Scale bring the
  sky up when it reads too dark next to an exposure tuned for a bright HDR map.
- **Exposure (2026-10-31, Unreal's model):** auto exposure meters the frame's log-average luminance L as a reflected-light meter
  (EV100 = log2(L x 100 / 12.5)) and shows it at 1 / (1.2 x 2^EV100): L maps to 0.104 (`AutoExposureKey`). RTXPT's key, 0.042, put
  the average 2.3 stops lower: through the Hable UC2 tonemapper an average surface came out at sRGB ~49/255, daylight looked dim
  and a frame of sky alone (the sky's ~0.13 at noon is its average then) dark. Without auto exposure the camera's **Manual EV100**
  applies (default 2, the default sun's daylight; the old fixed exposure 1.0 was EV100 -0.3, blown out); the editor's slider is a
  compensation in stops on top. Asset previews and unlit views keep their own exposure.
- **Still open:** time-slicing the update over a few frames (UE's real-time sky capture) if 1-2 ms per changing frame
  shows; aerial perspective on forward-rendered (unlit / transparent) surfaces; night (no moon / stars, the sky just goes dark); the viewer's altitude comes from the
  component, not the camera; the sun disc in path-traced views. Found while here: the component's **Rotation** is drawn
  in the UI but no shader applies it (HDR maps too); the fix is to rotate the direction in the resample pass.

## 6. VFX, particles and clouds (Future.md item 13)

**How it works in real engines (the user's question):** effects are *authored inside the engine*, not imported --
UE's Niagara, Unity's VFX Graph / Shuriken and Godot's GPUParticles are node or module editors that run in the editor.
What comes from outside are the *assets* effects use: flipbook textures (smoke, fire, sparks) rendered in Houdini /
EmberGen / Blender, meshes for mesh particles, and sometimes baked simulations (VDB volumes, vertex animation textures).

**Plan:**

| Phase | What |
|---|---|
| V1 | GPU particle system: emitter component (spawn rate, burst, lifetime, initial velocity / size / color ranges), compute passes for spawn / update (gravity, drag, curl noise) / compaction, rendered as camera-facing quads (flipbook UVs) or mesh particles; sorting per emitter |
| V2 | Particles in the hybrid renderer: lit by the same direct light + DDGI as transparents (H2), soft particles from depth, OIT from H4 |
| V3 | Module editor: emitters as a stack of modules (UE Niagara-style), built on the existing node-graph core (`NodeGraph`, the canvas backend) instead of a new UI |
| V4 | Volumetric clouds: Hillaire-style raymarched cloud layer (weather map + 3D noise), lit by the sky atmosphere of §5 (needs S1-S4), temporal reprojection |
| V5 | Volumes from files (OpenVDB) for explosions / smoke, ray marched in the path tracer and the raster volumetric pass |

### 6b. Built (2026-10-18, untested): V1 and V2 (without OIT)

- **Particle Emitter** component (Add Component > Particle Emitter; `Components.h`): emission (rate, burst per loop, duration,
  looping, max particles), shape (point, sphere, box, cone with angle), motion (lifetime range, velocity + random per axis in the
  emitter's space, gravity in g, drag, spin range, local or world space), look (size and color + opacity over life, size random,
  intensity for HDR glow, additive or alpha blend, lit, soft with a distance, a flipbook texture of columns x rows at a frame rate
  or over each life). Lengths in meters, scaled by the project's world unit. Saved in the scene; Restart button and live count in
  the panel.
- **Simulation on the CPU** (`Scene/ParticleSystem.{h,cpp}`, the "Particles" update system after transform propagation): spawn,
  integrate, retire with swap-remove, xorshift random per emitter. It runs whenever the scene steps -- in Edit too, so effects
  preview while placed -- and Play / Simulate restart every emitter. Chosen over a GPU simulation for now: a few thousand
  particles per emitter cost little, the state is plain data scripts drive, and nothing reads back from the GPU; the GPU
  simulation (and GPU sorting) is the next step when effects need hundreds of thousands.
- **Rendering** (`Particles.slang`, `Renderer::SubmitParticles` / `addParticlePass`): the "Submit Particles" system hands each
  emitter's particles (position, size, color, rotation, flipbook frame) to the renderer, which sorts alpha-blended ones back to
  front, uploads all into a host-visible buffer per frame in flight, and draws them after the forward pass over the HDR scene
  (before DLSS, like transparent meshes): a mesh shader makes 32 camera-facing quads per workgroup, emitters far to near,
  additive or premultiplied-alpha blending per emitter. No depth attachment: each fragment reads the scene depth, hides behind
  geometry and, soft, fades over the last Soft Distance. **Lit** particles are shaded once per particle in the mesh stage: DDGI
  (or the irradiance cubemap) for the environment, the first 8 lights as a diffuse puff, the first directional light behind a
  shadow ray (ray query) while RT shadows are on.
- **Scripts:** `ParticleEmitterComponent.Play(restart)`, `Stop()`, `Emit(count)`, `IsEmitting`, `ParticleCount`.

Not yet: (OIT built 2026-10-20, H4: with it on, alpha-blended particles and transparent meshes blend in any order), GPU simulation,
collisions, mesh particles, color / size curves beyond start-end, the module editor (V3), particles in the editor's extra
viewports and in the path tracer, motion vectors for DLSS (fast particles can smear).

## 7. Order

H1 outline (built) -> H1 overlay depth -> S1-S4 (sky) -> H2/H3b (transparency) -> preset ladder (§2) -> H3 -> V1/V2 -> S5 + V4 -> V3, V5.

## 8. Lights (2026-10-19, untested)

After the user's night-time test ("the GI flashes with every light, rainbowy; fix all punctual lights; add rect area lights"):

**Punctual lights fixed** (one model for every shader: `shaderIO.h` `light_distance_attenuation`, `light_spot_attenuation`,
`sample_light_point`):
- **Unit-correct falloff.** The inverse square law ran in world units: in a centimeter project (Facerun) a light was 10 000
  times dimmer than the same light in a meter project -- a default point light (Intensity 5, 3 m away) gave 0.00006. The
  renderer now multiplies point / spot intensities by (units per meter)^2 (`Renderer::SubmitLight`), so the falloff is the one
  in meters everywhere, the shaders unchanged in form. **Lights in centimeter projects are much brighter now: lower intensities
  that were raised to compensate.**
- **Range follows the entity's scale**: a glTF light's range is in the file's meters while its node is scaled into the
  project's units -- it reached a hundredth as far in centimeters.
- **Held at the source radius** (at least 1 cm): exact for a sphere light, no blow-up on a lamp's shade right next to the bulb.
  The range window is Karis's smooth (1 - (d/r)^4)^2 everywhere (one shader had another).
- **The sun keeps its soft shadow.** The RT shadow mask (NRD SIGMA) took light 0, but the light buffer puts point / spot lights
  first (ReSTIR DI's regions): with any local light in the scene the sun got a hard shadow, a lamp the soft one, and SIGMA a zero
  light direction. It now takes the first directional light (`UniformBufferObject::shadowMaskLightIndex`); without one the pass
  is skipped and every light traces its own rays.
- **Every consumer the same**: deferred, transparent, particles, ray hits (reflections, refraction, screen probes, DDGI), both
  path tracers and ReSTIR DI / GI / PT (their six copies of the light sampler replaced by `sample_light_point`). ReSTIR DI / GI's
  shadow-ray offsets were 0.02 world units -- 0.2 mm in centimeters, shadow acne; now 2 cm in any unit.

**Night-time GI flashing** (`LightSelection.slang`): a probe ray's hit traced shadow rays for two lights picked at random among
all of them when there were more than four -- with dozens of colored street lamps every ray saw a different lamp, the colors
flickered. Now the strongest four at the hit (and every directional light) are traced exactly and one more, picked in
proportion to its light from the rest, stands for them: exact where a few lights dominate. GI rays take point / spot lights at
most at 10 cm (a ray grazing a lamp's own fixture is no firefly), and the screen-probe history no longer drops to 4 frames on a
large jump (one bright frame made it flash). Used by the screen probes, DDGI and RT reflection / refraction hits.

**Emissive light samples near a small lamp** (2026-10-31, `ScreenProbeTrace.slang` `screen_probe_emissive_sample`): the probes'
emissive triangle samples used the same 10 cm rule (a lamp nearer counted as 10 cm away). Inside AnisotropyBarnLamp's shade,
3-7 cm from the filament, that dropped 70% of its light (measured on the mesh: 29.5% kept) and the shade's white inside came out
gray in hybrid while raster and the path tracer showed it white. Now a sample credits its triangle with at most a hemisphere
(2 pi sr; `EmissiveLights::Sample::solidAngle`, area x cos / d^2): no triangle subtends more, so the bound only acts closer than
the triangle's own size -- where the 1/d^2 spike was -- and keeps 100% of the filament's light on the shade.

**AO with the screen-probe GI is short-range only** (2026-10-31, `ambient_occlusion_radius` in shaderIO.h, SSAO.slang, RTAO.slang,
`Renderer::ambientOcclusionShortRangePixels`): the deferred lighting multiplies the ambient diffuse by SSAO / RTAO and the material's
AO. The screen probes trace their rays, so their irradiance already holds the occlusion; RTAO's 0.5 m radius on top counted every
cavity twice. Measured on AnisotropyBarnLamp (its 20 cm shade, CPU ray casts against the mesh): the GI's sky visibility inside the
shade 0.345, RTAO there 0.409 -- the GI darkened to 0.41 of itself, with the material AO (0.64) to 0.26, gray where raster and the
path tracer are white. Unreal does not apply SSAO to Lumen (`r.Lumen.DiffuseIndirect.SSAO` 0) and has Lumen's own short-range AO
for what lies between its screen probes; so here, with the screen-probe GI running, SSAO / RTAO look only within the probe spacing
at each pixel (tile size x one pixel's width at the surface, at most the AO radius). Inside the shade: 1.0 close up (16 px = 3 mm),
0.95 from 2 m at 1080p (16 px = 3.4 cm). The material AO stays (Unreal applies it to Lumen's indirect light too). DDGI and the
irradiance cubemap keep the whole radius (no visibility below their probe spacing).

**Rect area lights** (Add Component > Rect Light: color, intensity = the radiance of its surface, width / height along the
entity's X / Y, range; it shines along -Z; an outline and direction stroke in the editor viewport):
- Deferred and transparent shading (`PBRLighting.slang` `evaluateRectLight`): **diffuse exact** (Lambert's polygon formula
  over the rectangle clipped to the surface's horizon), **specular from the representative point** (the rectangle's point
  nearest the reflected ray, energy normalized for the lobe the light's size widens -- Karis 2013). Not LTC (it needs fitted
  tables), close for diffuse, an approximation for sharp reflections of large lights.
- **Soft ray traced shadows**: 4 shadow rays per pixel to jittered points of the rectangle (deferred; one in the transparent
  pass), the grain smoothed by the temporal upscale.
- GI / reflection hits: the exact diffuse with a shadow ray to a random point; path tracers and ReSTIR: area sampling
  (radiance x area x cos / distance^2). Rect lights are not geometry: they are not seen directly or in mirrors (an emissive
  plane in front of one shows it).

## 9. Raster sun shadows: cascaded shadow maps (RS1, 2026-11-05, untested)

The first of the raster versions in `Backlog_2026.md` ("Raster versions of the RT features"): built to be measured against the RT
shadow mask, both selectable (Settings > Sun Shadows: Ray Traced / Shadow Maps; the project's Renderer map `SunShadows`). Every
preset stays Ray Traced until the two are measured side by side.

How it is built (UE5's directional light without virtual shadow maps; `Passes/ShadowMapPasses.cpp`, `ShadowMaps.slang`,
`ShadowMapResolve.slang`):
- **Stable cascades.** Up to 4 over the shadow distance (150 m), split by UE's cascade distribution exponent (3: 1/40, 4/40, 13/40,
  40/40). Each cascade is the bounding sphere of its slice of the view -- its size depends only on the slice's depths and the field
  of view, so turning the camera does not change it -- snapped to whole texels in the light's space counted from the world origin
  (not the render origin: no pop at a large-world rebase). Checked offline: the slice corners land within +-0.99 of each cascade,
  moving the camera moves a world point by whole texels only, a caster 5 m towards the sun reads back as 5.000 m of depth.
- **Depth.** Orthographic, reverse Z like the cameras, 2048^2 per cascade (1024-4096), depth clamp ("pancaking": casters in front of
  the near plane flatten onto it, so the depth range stays 100 m + the cascade), slope-scaled raster bias (new NRI
  `setDepthBias`; `depthClamp` / `depthBiasClamp` device features). Per cascade the camera's GPU instance culling (side planes
  only, so casters between the cascade and the sun stay) and the visibility pass's meshlet draws: opaque, masked (alpha tested)
  and unlit buckets, both faces -- what the RT shadow rays hit. The cluster LOD stays the camera's, so a surface shadows the
  triangles it is drawn with.
- **Lookup.** Bilinear 2x2 comparisons (a comparison sampler's PCF) on 16 Vogel-disk taps turned per pixel and frame (IGN), which
  TAA / DLSS average. PCSS (default): the casters' average depth in the widest penumbra, then the kernel sized by the distance to
  them x tan(sun angular radius) -- the same penumbra as the RT cone of rays, hard at contact. PCF: a fixed kernel. Receiver bias:
  a step towards the sun, a normal offset growing at grazing angles, and the receiver plane's rise over the kernel. The last 10% of
  each cascade dithers into the next; the last fades out.
- **Consumers.** The resolve writes the RT shadow mask's format into RawShadowMask (NRD does not run on it), so the deferred
  lighting shades the sun the same way whichever made it (`shadowMaskValid && (rtShadows || sunShadowMaps)`). The forward
  transparent and particle passes look the cascades up themselves (`UniformBufferObject::sunShadowCascadesReference`) instead of
  their sun shadow ray. The editor's extra views keep the RT rays (the cascades cover the camera's view). Other lights keep their RT
  shadow rays until the local-light shadow atlas (RS1's second half) exists.

To measure (Bistro, the streaming test world): GPU time of the "Sun Shadow Cascade n" + "Sun Shadow Map Resolve" passes vs "RT
Shadows" + "NRD Shadows", VRAM (4 x 16 MB at 2048^2), and the image (contact hardening, thin casters, foliage, acne / peter panning).

**First measurement (2026-11-05, the user's scene, 1211x620 render -> 1816x930, DLSS Quality + RR, hybrid on, 1 light):**
RT: RT Shadows 0.30 + NRD Shadows 0.34 = **0.64 ms**. Shadow maps (4 x 2048, PCSS): culling 0.15 + 0.16 + 0.19 + 0.11, depth
0.43 + 0.61 + 0.58 + 0.23, resolve 0.15 = **2.61 ms** of pass time. The passes overlap the async-compute screen probes (which
slowed 3.48 -> 3.76 ms), so the frame grew only 15.18 -> 15.44 ms: net about 0.26 + 0.64 = **0.9 ms** for the maps vs 0.64 ms for
RT. Transient VRAM +55 MB. Image: the user saw them "almost identical". **RT stays the default** for the sun. If the maps are to
compete: cache the far cascades (UE's static shadow caching / redraw only what moved), cheaper per-cascade culling (each 0.15 ms
for 2909 entries vs 0.09 for the camera), lower resolution for the far cascades.

**Local lights' shadow maps (RS1b, 2026-11-05, untested)** -- Settings > Local Light Shadows: Ray Traced / Shadow Maps (project
`LocalShadows`), off by default. UE5's local light shadows without virtual shadow maps (`addLocalShadowPasses`,
`local_light_shadow_map` in `ShadowMaps.slang`):
- **Which lights:** the local lights whose range the camera sees, by power / distance^2 (a rect / disc light's radiance x area), up
  to Shadowed Lights (8, at most 16); the others keep their RT shadow rays.
- **Views:** a spot light one perspective view over its outer cone; point, rect and disc lights a cube of six 90-degree faces (a
  rect / disc light without the faces wholly behind its front). Every view's field of view is widened by a border of texels (the
  filter's reach) so a kernel at a face's edge stays in its own tile. Infinite reverse-Z projections (depth = near / view depth),
  near 2 cm, depth clamp (casters nearer still cast).
- **Atlas:** one depth texture (4096^2 default); each light's tile follows its range on screen (power of two, 128 up to Max
  Resolution 1024); when they do not fit, the largest are halved, at 128 the least important lights dropped. Tiles are placed in
  Morton order from the largest, so each lands aligned to its own size (checked offline: no overlaps).
- **Drawing:** one culling dispatch per light (a spot light's cone; a cube's range in x / z, everything for an infinite range), then
  one depth pass for the whole atlas: per view its viewport and scissor (new NRI `setScissorRect`) and its copy of the uniforms; the
  task stage culls clusters per face. Same casters as the sun's maps.
- **Lookup:** the face by the direction from the light, the same bilinear PCF / PCSS as the sun (penumbra = light radius x
  (receiver - caster) / caster distance; a rect / disc light's mean half extent as its radius), receiver bias converted to the
  perspective depth. In the deferred lighting (point, spot, rect, disc), the forward transparent pass; particles keep the sun only.

**Contact shadows (RS2, 2026-11-05, untested)** -- Settings > Contact Shadows (project `ContactShadows`), off by default. UE5's
screen space contact shadows (`contact_shadow` in `ShadowMaps.slang`): per pixel a ray towards the light (0.3 m, 12 steps, the
start offset by the frame's noise) marched through the jittered depth buffer; something on screen in front of it within a
thickness (half the ray) shadows the pixel. Only on lights a shadow map shadowed (the sun with Shadow Maps, local lights with an
atlas view, rect / disc included): the RT shadows have that detail already. Perspective cameras only; what is off screen casts
nothing.

**GTAO (RS3, 2026-11-05, untested)** -- Settings > Ambient Occlusion: SSAO [Classic SSAO / GTAO] (project `SSAOMethod`), classic by
default; vs RTAO. Jimenez et al. 2016 in XeGTAO's formulation (`GTAO.slang`): per pixel 2 slices through the view direction
(turned per pixel and frame by IGN), 4 depth samples per side spread towards the radius, the highest horizon per side (fading out
over the radius' last 40%), the arc between them integrated cosine-weighted around the normal projected into the slice. View space;
the same radius / power / short-range rule (`ambient_occlusion_radius`) as SSAO and RTAO, the same raw target and blur. Checked
offline: an unoccluded surface integrates to exactly 1 at any tilt (0-85 degrees), so open ground is not darkened.

**Screen-space reflections (RS4a, 2026-11-05, untested)** -- Settings > Screen-Space Reflections (project `SSR`), off by default;
the RT reflections take precedence when they run. `SSR.slang` / `Passes/ReflectionPasses.cpp`: the mirror ray (up to 50 m, clipped
at the screen's edge and in front of the near plane) marched in screen space with perspective-correct depth (McGuire & Mara 2014),
steps = the pixels it crosses (at most 64, offset by IGN), a hit where it passes behind the depth buffer within a thickness (0.3 m, or
the step's own depth span), refined by 5 bisections, back faces rejected. The radiance at the hit is **last frame's lit scene**
reprojected through the previous camera: a two-slot history of the HDR scene (after the forward passes and particles) with a 2x2
blur mip chain (ColorPyramid.slang), sampled at the mip the GGX cone (2 x hit distance x alpha) covers at the hit. Confidence fades
at the screen edges (both frames), towards the camera, with roughness (up to 0.6) and near the ray's end; the deferred lighting
blends `ssr x (F0 x A + F90 x B)` over the environment by it. Perspective cameras only.

**Reflection probes (RS4b, 2026-11-05, untested)** -- Add Component > Reflection Probe (Extents, Blend Distance, Intensity,
Resolution 64-512, Recapture); Settings > Reflection Probes (on: nothing changes until probes are placed). UE5's box reflection
captures / Godot's ReflectionProbe (`Passes/ReflectionPasses.cpp`, `ReflectionProbe.slang`, `reflection_probe_radiance` in
PBRLighting.slang):
- **Capture** when a probe is new, moved, resized or asked to (one a frame): six 90-degree faces from its position, each culled
  and drawn as the editor's extra views draw a camera (opaque / masked lit in the fragment shader with the RT shadow rays, unlit,
  the sky), assembled into a cubemap per texel direction (the face its largest axis points at, through that face's projection --
  no face-orientation conventions to match), mipped, then prefiltered by PrefilterEnv.slang like the sky's map (roughness by mip).
  Captures not submitted for 120 frames are released.
- **Lookup** (deferred lighting's IBL specular): the probes whose boxes hold the point, the smallest boxes first, each box-projected
  (the reflection ray met with the box in its local space, the cubemap read from the capture point towards that hit) and fading in
  over the blend distance from the box's sides; the sky's map fills what they leave. SSR / RT reflections still go on top where they
  find something.

**Raster probe volume GI (RS5a, 2026-11-05, untested)** -- Diffuse GI mode 4 "Raster Probe Volume" (Settings > Raster GI, or the
Diffuse Global Illumination list; project `DiffuseGI` 4) with an Irradiance Volume entity (Extents, Probe Spacing, Intensity,
Recapture). UE's volumetric lightmap, updated at runtime (`Passes/IrradianceVolumePasses.cpp`, `IrradianceProbeSH.slang`,
`IrradianceVolumeCommon.slang`):
- **Grid** over the entity's box, Probe Spacing apart (at most 32 per axis); moved / resized / Recapture clears it and captures again.
- **Capture**, 8 probes a frame in turn (1-16): per probe six 16 x 16 faces drawn as the editor's extra views draw a camera (opaque lit
  in the fragment shader -- with the sun's / local lights' shadow maps when they run, else the RT shadow rays when those run --
  unlit, the sky), all of the frame's faces in one raster pass into an atlas (a viewport per face), one draw list for all of them (no
  instance culling; each face's task stage culls clusters). Reflection probe captures now use the shadow maps the same way.
- **SH**: each probe's faces projected onto L1 spherical harmonics of the radiance (texel solid angles); checked offline: a uniform
  sky of radiance 1 gives exactly 1.000 (irradiance / pi, as every GI term here stores it); a cosine lobe shows L1's ringing (12% low
  on its axis, slightly negative opposite, clamped) -- the same order as UE's L1 volumetric lightmap.
- **Lookup** (deferred): the eight probes around the point (offset a quarter cell along the normal), trilinear x a wrap term for
  probes behind the surface (DDGI's), evaluated as irradiance around the normal; fades into the environment over the outermost cell;
  holds back the sky's reflection by its luminance like the other GI terms. No visibility test: light can leak through walls thinner
  than a cell (place probes accordingly).

**Screen-space GI (RS5b, 2026-11-05, untested)** -- Settings > Raster GI > Screen-Space GI (project `SSGI`), off by default; with
Diffuse GI Off (environment) or Raster Probe Volume (the RT GI modes have their own). UE5's SSGI (`SSGI.slang`): 2 rays per pixel,
cosine-distributed around the normal (IGN + R2 per frame), 16 steps each (denser near the pixel) through the depth buffer as SSR
marches; a hit on a front face takes last frame's lit scene there (the SSR history, reprojected; mip 1). With cosine-distributed rays
the mean radiance is irradiance / pi: the pass writes sum(hits) / rays and the hit share; the deferred lighting adds the frame's
other ambient for the rest (`ssgi.rgb x diffuse + (1 - hits) x ambient`). Denoised by a 3x3 bilateral average (view depth within 2%,
normals alike) and temporal accumulation (90% history, reprojected through the previous camera, clamped to the neighbourhood's range
widened by itself). Multi-bounce over frames (the history holds last frame's GI too).

**Volumetric fog (RS6, 2026-11-05, untested)** -- Settings > Volumetric Fog (project `VolumetricFog`), off by default; needs the
Environment Light's Height Fog. UE5's volumetric fog (`VolumetricFog.slang`, `Passes/VolumetricFogPasses.cpp`):
- **Froxels:** 8 x 8 pixels a cell, 64 slices along the view ray out to 64 m (slice z ends at d x ((z + 1) / 64)^2, as the aerial
  perspective's), 2D-array textures of the renderer's own (the graph has no array textures; full barriers).
- **Lighting** per froxel at a depth that moves every frame inside it (golden-ratio sequence): the height fog's density there times
  Extinction Scale, Albedo for scattering; the sun (with its cascaded shadow maps when they run, else one ray when RT shadows run;
  the clouds' shadow), point / spot lights (their atlas shadow maps when they have them, unshadowed otherwise), Henyey-Greenstein
  phase (g 0.2), plus the sky's irradiance (isotropic). Blended 90% with last frame's froxel at the same place (reprojected through
  the previous camera).
- **Integration** front to back per column, energy-conserving per slice (Hillaire 2015: S (1 - T) / extinction).
- **Applied** by HeightFog.slang wherever the height fog is (the lit scene, the sky, glass, particles): in front of it, the height
  fog itself starting where the volume ends. Extra views and probe captures keep the analytic height fog (the volume is the camera's).

## 10. Post effects (PP1, 2026-11-05, untested)

Settings > Post Effects, every one off by default (bloom, depth of field and motion blur also as project settings). Before the
tonemapper, on the HDR image at the display resolution (`Passes/PostEffectPasses.cpp`, `PostEffects.slang`):
- **Depth of field**: a thin lens -- sharp at Focus Distance, the circle of confusion from the f-number and the focal length the
  camera's field of view gives on a 24 mm-tall sensor (A f |z - S| / (z S) over the sensor height); a 48-tap scatter-as-gather (a
  neighbour counts where its circle reaches the pixel; a farther one no blurrier than the pixel: no background halo over a sharp edge).
- **Motion blur**: 12 taps along the G-buffer's motion vectors times the shutter (0.5), at most 32 px; turning it on makes the G-buffer
  write motion vectors.
- **Bloom**: Call of Duty's (Jimenez 2014) -- six 13-tap downsamples from half size (the first with Karis' average against fireflies),
  then 3 x 3 tent upsamples, each mip averaged with the one below (so the chain keeps the image's energy); lerped into the image by
  Intensity (0.04), no threshold (as UE). Lens flares: the bloom mirrored through the centre at four scales (tinted ghosts) and a halo.
In the tonemap pass (`PostProcess.slang`): chromatic aberration (red / blue pulled apart radially), saturation and contrast (log
space around mid grey) before the tonemapper; after it CAS sharpening (FidelityFX's formula on the tonemapped cross of neighbours, its
change added), a colour grading LUT strip (UE's N slices of N x N, blue across the slices; loaded without sRGB decode or mips),
vignette and film grain (mid tones). The extra views stay neutral.

**Presets and the irradiance volume after the first measurement (2026-11-05).** The user's comparison (Bistro-like scene, 1211x620 ->
1816x930, DLSS Quality): baseline hybrid 20.4 ms; with the raster versions on (RT reflections still taking precedence) 30.8 ms --
13.7 ms of it "Irradiance Probe Capture", which kept re-capturing all 605 probes in turn after they were done. Without it ~17 ms: GTAO
0.17 ms vs RTAO 1.84, no screen-probe GI / DDGI (~7 ms); the shadow maps cost more than the RT shadows (sun ~2.1 ms, one local
light's cube 1.9 ms vs RT shadows + SIGMA 1.0 ms). Changes:
- The irradiance volume captures each probe once, again only when it changes or with Recapture (Settings > Raster GI); Continuous
  Update keeps cycling for changing light. Without an Irradiance Volume entity an automatic one covers the scene's bounds (whole
  meters; probes >= 2 m apart, <= 32 per axis), so Raster Probe Volume works by just turning it on.
- Presets set every feature on or off. New: **Ray Traced (All)** (High + every light shadowed, DLSS Ray Reconstruction, Auto
  Exposure) and **Raster (All)** (ray tracing off; shadow maps + contact shadows, GTAO, SSR + probes, raster probe volume + SSGI, DLSS
  Quality without RR, Auto Exposure). Low / Medium / High turn the raster versions off.

**Fixes after the second measurement (2026-11-05).** Raster (All) measured 22.0 ms vs Ray Traced (All) 19.4 ms, 13.5 ms of it the
irradiance volume still filling (an automatic volume over Bistro can reach ~5000 probes: 10+ s at 8 a frame) -- and probes not yet
captured were black (the "inverted" look the user saw until it finished). Now: each probe carries a captured flag (a fourth float4)
and the lookup leaves uncaptured probes out, the frame's other ambient showing there (no black while filling); the automatic volume is
capped at ~2048 probes. SSGI's noise came from its denoiser's neighbourhood clamp (too tight for a 2-ray signal: the history was
clamped away); it now keeps the history where last frame's view depth at the reprojected pixel matches (a second history: view depth,
frames accumulated), accumulates up to 32 frames (blend 1 / frames), after a 5 x 5 bilateral average. Without the fill, Raster (All)
is ~8.5 ms of GPU work vs ~19.4 ms for Ray Traced (All) in that view (the stats report now prints the raster pipeline's GI line).

**After the image comparison (2026-11-05).** Raster (All) measured 8.7 ms against Ray Traced (All) 19.4 ms once the volume was filled
(Continuous Update: 22.6 ms -- 13.8 ms of capture a frame, as expected). Indoors the raster image was brighter and the floor and walls
mirrored the sky: the automatic volume's probes (~7 m apart over Bistro) out in the sunlit street lit the interior through its walls,
and that bright irradiance did not hold the sky's reflection back. Now: each probe also stores L1 SH of the distance it sees and its
square, and the lookup weights a probe by DDGI's Chebyshev visibility (a point farther than the probe sees towards it is likely behind
a wall: weight^3, at least 0.02); SSGI's hit share holds the environment's reflection back (1 - 0.85 x hits), as the RT GI modes do
with their irradiance -- SSR then puts back what it really finds. OIT is on in both "(All)" presets.

**Toward 120 fps without continuous capture (2026-11-05).** The user asked whether moving needs Continuous Update (no: the probes are
in the world, captured once; only changing light or geometry needed it) and how engines reach 200 fps raster. Two changes, the way
those engines do it:
- **Cached sun cascades** (Settings > Sun Shadows > Cache Cascades, on): each cascade's map persists (graph history texture) with the
  view it was drawn with and is drawn again only when that view changes (snapped position, size, the sun), something inside its box
  changed (`GpuScene::TakeChangedBounds`: instances added, removed, moved, deformed or re-materialed; the box open towards the sun) or
  streamed geometry changed. The nearest cascade then draws at once, the farther ones at most one a frame (the second every other
  frame, the rest every fourth). A cascade not drawn is looked up through its own older view; where that no longer reaches a point
  the lookup takes the next cascade. A still camera and scene draw no cascade (was ~2.6 ms + 0.45 ms of culling every frame).
- **Relightable irradiance probes** (Enlighten / Frostbite: precomputed visibility, runtime lighting): a probe's capture is now an
  unlit G-buffer (albedo, emission, normal, depth; `captureFragMain`), each probe culling the draw list to what lies within its reach
  (8 cells, at least 30 m; was every instance for every face), packed into a surface cache of 8 x 8 texels a face (4 x 4 above 4096
  probes) plus the distance SH. Captured once, nearest the camera first, and again only for probes within two cells of a change in
  the scene. Every frame Relights per Frame probes (256) are lit again from their caches: the sun through the volume's own sun
  shadow map (one 2048^2 orthographic view over the whole box, cached like a cascade, redrawn at most every fourth frame while the
  sun moves), the local lights (their atlas shadow maps when they have one this frame), the sky (prefiltered environment), emission
  and the volume's own light at the surface (each relight adds a bounce). Time of day and moving lights no longer need a capture;
  Continuous Update is gone. To measure: "Irradiance Probe Relight", "Irradiance Volume Sun Shadow", the cascades with a still and a
  moving camera.

**Decals white with the raster probe volume; SSGI specks (2026-11-05).** The forward pass (decals, glass) knew only the RT GI terms
(screen probes, DDGI): with Raster Probe Volume a decal kept the bare sky's ambient and reflection over a wall lit by the volume --
white patches on every wall. It now takes the volume (and its sky-reflection hold-back), the reflection probes, and the SSGI of the
opaque surface right behind it (`UniformBufferObject::ssgiTextureIndex` / `ssgiDepthTextureIndex`, the same point along the pixel's
ray: a decal on its wall), as the deferred lighting does there. SSGI's specks around lamps were fireflies (one of two rays hitting a
small bright bulb): a ray now reads the lit scene at the mip its cone covers where it lands (UE's SSGI), a hit is held to 32 x middle
grey at the frame's exposure (as the path tracer's firefly filter), and the 5 x 5 denoise averages by brightness on screen (Karis).

**Frame drops for seconds (2026-11-05).** Measured: 5.9 ms (168 fps) with everything cached, then 20-25 ms for 3-4 s: 1501 probes
re-queued (12.9 ms of capture a frame at 8) and every cascade drawn. Cause: texture streaming re-packs the GPU materials whenever a
texture moves between slots, and every material update counted as a change of everything using it -- each streaming burst
invalidated the probes and cascades all over the scene. Now a material counts as changed only when its look does (anything but a
texture's slot; a texture appearing or going still counts). Captures are also budgeted for a steady frame rate (as engines
time-slice their probe updates): 2 a frame by default, each probe drawing only what lies within 4 cells (at least 20 m).

**SSR: shimmer when still, swimming when moving (2026-11-05).** Two causes. (1) The SSR / SSGI lookups into last frame's lit image
went through the previous camera without its jitter (that image was drawn jittered): up to half a pixel off in another direction
every frame -- sharp reflections shimmered on a still camera. `prev_frame_uv` (shaderIO.h) adds last frame's jitter
(`UniformBufferObject::prevJitterOffset`, now set). (2) SSR went to the deferred lighting raw, and DLSS reprojects the surface, not
what it reflects: a reflection moves as its mirror image behind the surface does, so the upscaler kept dragging it with the floor
and letting go. Now a temporal pass (UE's SSR temporal accumulation; `SSR.slang temporalMain`): the trace also writes its hit
distance; last frame's result is read where the reflection was (the mirror image: the hit distance further along the view ray; rough
reflections with the surface), clamped to this frame's 3 x 3 neighbourhood in YCoCg, blended 15 % new.
Measured after (video, same build): the awnings' reflection of the ivy wall still jumped between frames 1/30 s apart. SSR traced the
mirror direction alone: on glossy normal-mapped cloth the mirror direction swings with the slightest camera move, and the temporal
filter's min/max clamp of such an input could not hold a history. Now the ray samples the roughness' GGX lobe (visible normals, Heitz
2018; the grazing tail trimmed as UE's BRDF bias), a different direction every pixel and frame (UE's stochastic SSR), with only a
little cone blur on top; the temporal filter clips the history to the 5 x 5 neighbourhood's mean +- 1.5 sigma (variance clipping)
and blends 10 % of this frame (its spatial mean where the lobe is wide): the glossy reflection the RT reflections give, averaged.
Then stable when moving but grainy (the sampled lobe, one ray a pixel). Now the temporal pass first filters spatially as AMD FidelityFX
SSSR / Frostbite's stochastic SSR do: the 5 x 5 neighbours on the same surface (view depth within 2 %, normals alike), Gaussian
weighted with a width that follows the lobe (about a pixel for a near mirror, the whole 5 x 5 for a wide lobe); the variance clip uses
the same surface-weighted moments.
Reverted (2026-11-05): the Surface Cache hit lighting above -- the user's comparison showed interiors brighter and light leaking
around plants (the irradiance volume's probes ~7 m apart as the light around the hits, the sun through a 2048^2 map over the whole
scene); RT mode stays as it was.

**SSR still wrong (2026-11-05): it was not premultiplied.** SSR stored its light and its confidence apart; every filter (the spatial
filter, the temporal blend) then averaged a miss's black into the light, and the lighting applied the confidence to that again --
too dark and unstable wherever hits and misses mix (rough surfaces, the edges of what SSR finds), whatever the filtering. Now rgb is
light x confidence through every stage and the lighting blends once (environment x (1 - a) + rgb). The screen-edge fade is a
smoothstep over the outer 15 % (was linear over 8 %: a visible line where SSR handed over to the probes).
**SSR: back to a deterministic mirror ray (Godot's SSR), 2026-11-05.** The sampled lobe (stochastic SSR: UE4 / Frostbite /
FidelityFX) stayed grainy whatever the filter: it needs a dedicated denoiser to be clean, and UE4's own SSR is known for that noise.
Godot traces the mirror ray only and turns roughness into blur (cone-traced blurred mips of the screen). Now the same: one mirror ray
a pixel, the step offset fixed per pixel (no per-frame noise: a still camera gives the same result every frame), the roughness cone's
mip of the lit scene; the temporal pass (mirror-image reprojection, variance clip) and its surface-aware spatial filter stay, on a
noise-free input.
Then noise-free but the reflection swam again when moving: the mirror ray followed the awning's wavy normal map pixel by pixel. Now
Toksvig normal filtering (Toksvig 2004; roughness from normal variance as UE / Frostbite / Godot 4's roughness limiter): the ray
reflects off the mean normal of the 9 x 9 neighbours on the same surface (every other pixel, view depth within 2 %), and the mean's
shortening becomes roughness (sigma^2 ~ 2 (1 - |mean|)): a wavy glossy surface gets a steady, blurred reflection (or, past the SSR's
maximum roughness, the probes); flat glossy surfaces keep their mirror.
Then (user: hybrid's RT reflections fine, SSR's reflection moves): two errors in the SSR itself. (1) Its temporal pass reused last
frame's reflection reprojected through a blend of the surface's and the mirror image's positions -- neither for a medium roughness:
the history came from the wrong place and the reflection trailed the camera. With the trace now noise-free, there is nothing to
accumulate: the temporal pass is gone, replaced by Godot's roughness filter alone (the 5 x 5 same-surface Gaussian, this frame only).
(2) The hit test accepted any surface within 1.5 x the step's depth span behind the ray, unbounded: long grazing steps "hit" thin
things the ray passed behind (fixtures, cables, an awning's housing), which RT does not reflect and which changed as the camera moved.
The tolerance is now clamp(1.5 x step span, 2 cm, Thickness).
**Raster (All) traces its reflections (2026-11-05).** After the math audit the remaining complaint was SSR's own nature: it reflects only
what is on screen, so its reflections change as the camera moves and vanish towards the edges -- most at the top, looking down at
floors and awnings that reflect what is above the screen. Commercial games hide this with probes and SSR on floors only, and trace
their reflections where the GPU can (every Nox GPU can). Raster (All) now keeps everything raster except the reflections: the RT
reflections (NRD REBLUR; DLSS SR without Ray Reconstruction), SSR off (still selectable). Their hits take the light around from the
raster probe volume where DDGI does not run (SceneGI.slang; DDGI and the screen probes take precedence as before). To measure: "RT
Reflections" + its NRD pass + TLAS, against SSR's ~0.4 ms.
Measured (Raster (All) with RT reflections): 9.0 ms, 111 fps -- RT reflections 1.91 + NRD 0.85, the emissive light grid ~0.7 rebuilt
every frame, forward transparent 1.0. For 120 fps: the reflections at half resolution (Ray Tracing Resolution 1/2: one pixel of each
2 x 2 block a frame, in turn, NRD reconstructs -- the Low rung's setting), and the emissive light grid cached when only the RT
reflections sample it: built again when its place (the camera's cell), the emissive lights or anything in the scene changed; the path
tracer, the screen probes and DDGI keep a new one every frame (their per-frame candidates are part of how they converge).
Measured: half resolution was slower (RT reflections 0.67 + upsample 0.10 + the full-resolution smooth pass 1.54 + NRD 0.87 = 3.18 ms
vs 1.81 + 1.09 = 2.90 at full): smooth reflections (roughness < 0.35) are always traced at full resolution and the reflections end at
0.4, so half resolution only covers 0.35-0.4. Reverted to full resolution. The cached emissive grid saved its ~0.7 ms: Raster (All)
now 8.44 ms (118 fps) in the editor; without the editor's passes (Stable Entity/Depth 0.41, ImGui 0.16) ~7.9 ms (~127 fps).

**Presets in two families (2026-12-03).** The user found Low / Medium / High misleading (all three ray traced next to Raster (All)).
Now, as games offer them: Raster Low / Medium / High trace no rays at all (shadow maps, SSAO -> GTAO, contact shadows from Medium,
SSR, the raster probe volume, SSGI on High) and Ray Traced Low / Medium / High / Ultra are the old Low / Medium / High / Ray Traced
(All). Raster High is the old Raster (All) without its RT reflections (a raster rung traces nothing; Ray Traced Reflections in
Renderer Settings brings them back as Custom). `Renderer::QualityPresets` lists them for the menus; ParseQualityName reads the old
names. Not yet run by the user.
