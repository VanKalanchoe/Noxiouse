# Stylized rendering and the material graph -- plan (2026-11-14)

Status (2026-11-14): **step 1 (Toon shading model) and step 2 (outlines, Post Process Volume) built and tested by the user; step 3 (Custom Lit
with hand-written Material Shaders) built and tested by the user**; step 4a (the material graph for opaque and translucent materials) built
(offline-tested; GPU test by the user pending); steps 4b-6 planned (the steps were re-cut when step 3 was built:
section 8). Backlog item R13.

Goal: Nox is not tied to realistic lighting. Materials can be lit physically (the default), not at all (Unlit), with a built-in toon
model, or -- later -- with lighting of their own; and artists build surfaces from nodes (a material graph) without writing shaders.
The Unreal way: data-verified, every step usable on its own, nothing half-built in the shipping path.

## 1. What a material graph is (and is not)

A material graph turns a node network into shader code at edit time (Unreal's Material Editor, Unity's Shader Graph, Godot's Visual
Shader -- three names for the same idea). Every material ends up as GPU shaders; the question is only how much of the shader the
engine lets you write:

| | Surface (colour, roughness, normal, glow, opacity, vertex offset) | Lighting (how light hits the surface) |
| :--- | :--- | :--- |
| Unreal 5 | Material Editor | Fixed list of shading models (Default Lit, Subsurface, Cloth, Hair, Unlit ...); a new one is an engine change |
| Unity (URP / HDRP) | Shader Graph, hand-written HLSL | Hand-written shaders; in Shader Graph via a Custom Function node in an Unlit graph |
| Godot 4 | Visual Shader, its shader language | `light()` per material; toon built in (`diffuse_toon`, `specular_toon`) |

The pattern: **deferred renderers fix the lighting models** (all pixels are lit in one pass), **forward renderers allow custom
lighting** (each material lights itself). Nox is deferred (visibility buffer + deferred lighting) and lights custom-lit materials in a
lighting pass of their own over the same G-buffer (step 3 as built: section 9c) -- custom lighting without a second renderer.

Compute is never part of a material in any of the three: GPU particles are Niagara (Unreal) / VFX Graph (Unity), compute shaders are
code. Nox keeps compute separate too (its particles have their own system; a node-based particle system would be its own project).

A material makes two independent choices: **the surface** (what the graph builds) and **the shading model** (how it is lit). A
dissolve, triplanar, layered moss, panning water or wind on leaves is a surface effect on a *Lit* material -- realistic lighting
stays. Only "change how light behaves" needs Custom Lit.

## 2. Why deferred + visibility buffer stays (no Forward+ renderer)

Screen-probe GI, SSR, GTAO, SSGI, the NRD denoisers and DLSS Ray Reconstruction read per-pixel normals, roughness and depth, and the
hybrid ray tracing starts from them: a forward renderer would write most of a G-buffer anyway. The visibility buffer makes dense,
streamed geometry cheap. Unreal 5 made the same choice.

What it costs for custom materials: one system -- **material tile classification** in the visibility buffer (Unreal 5 does it for
Nanite) when graph materials arrive (step 4); custom lighting goes through a **lighting pass of its own after the deferred lighting**
over the Custom Lit pixels (step 3 as built; the plan first said a forward pass -- section 9c says why not). A full second Forward+
renderer would double the work of every screen effect for no gain: not planned.

## 3. Settings: nothing to switch globally

| Where | Setting | Chosen by |
| :--- | :--- | :--- |
| Material Editor, per material | **Shading Model:** Default Lit / Unlit / Toon / Custom Lit; Toon's and Custom Lit's own fields | the user |
| Post-process settings, per scene | **Outlines** (on, thickness, colour, which surfaces) | the user |
| Project Settings, once (optional) | **Rendering style:** Physical (default) / Stylized -- Stylized hides the path tracer presets | the user |
| Deferred or forward | none: every opaque model goes through the G-buffer (Custom Lit lit by its own pass after it); translucent ones forward | the engine |
| Ray tracing / path tracer | the quality preset as today; non-physical materials use their fallback, the editor warns | preset: user; fallback: automatic |

Realistic and stylized materials mix in one scene. Every step only adds options; existing materials stay Default Lit and look the
same.

## 4. Ray tracing and the path tracer with non-physical materials

- **Hybrid stays.** Toon / custom lighting is computed on screen by raster; the ray-traced effects only need what the surface looks
  like in a reflection or as bounced light. Each non-physical material has a **ray-tracing fallback** (its base colour and emissive,
  or later a graph branch -- Unreal's Ray Tracing Quality Switch). Ray-traced shadows need only the geometry.
- **Path tracer:** it computes everything physically, so toon surfaces appear there as their fallback (Default Lit with their base
  colour). The editor will list such materials; the optional *Rendering style: Stylized* hides the path tracer presets.

## 5. Naming

The Material Editor uses glTF's names today (Alpha Mode Opaque / Mask / Blend, Alpha Cutoff, Double Sided, Occlusion). The labels the
user sees move to Unreal's (Blend Mode Opaque / Masked / Translucent, Opacity Mask Clip Value, Two Sided, Ambient Occlusion,
Shading Model) when the Material Editor gets its Shading Model control (step 1) -- labels only: the glTF importer, the `.nmat`
fields and the GPU structs keep their names (no file or import change).

## 6. Parameters and instances (with the graph)

One system, two layers, as in all three engines: the graph declares **parameters** (Scalar / Vector / Texture Parameter nodes;
Static Switch for compile-time choices); a **material instance** (`.nmat` with a parent graph) overrides their values with no
recompile; scripts change them per entity at run time (C# `SetFloat` / `SetColor` / `SetTexture`, Unreal's Dynamic Material
Instance). Today's `.nmat` already acts as an instance of one built-in "Standard" material (like Godot's `StandardMaterial3D`).

## 7. The output node (with the graph)

Pins map to what `GpuMaterial` already holds, so lighting, RT and the path tracer read graph materials like `.nmat` ones: Base
Color, Metallic, Roughness, Normal, Emissive, Ambient Occlusion, **Opacity**, **Opacity Mask**; Clear Coat (+ Roughness, Normal),
Sheen, Specular, Transmission, IOR, Thickness / Attenuation, Diffuse Transmission, Iridescence, Anisotropy, Dispersion; later World
Position Offset. Material settings: Blend Mode (Opaque / Masked / Dithered / Translucent / Additive), Opacity Mask Clip Value, Two
Sided, Shading Model. (Godot's ALPHA_ANTIALIASING_EDGE / alpha-to-coverage needs MSAA, which Nox does not use: not planned.)

## 8. Steps

Re-cut when step 3 was built (2026-11-14): the forward pass alone (old step 3) had nothing to use it, so step 3 became Custom Lit with
hand-written Material Shaders -- the old step 3's infrastructure, the old step 5's per-light function and the old step 6's hand-written
file, for lighting. The material graph (now step 4) generates the same light() / ambient() for its Custom Lit output; hand-written
surface code (the rest of old step 6) is step 5; the Rendering style setting is step 6.

| Step | What | Size | Status |
| :--- | :--- | :--- | :--- |
| 1 | **Toon shading model**: Shading Model per material (Default Lit / Unlit / Toon), toon bands or ramp texture, sharp highlight, rim light; deferred (G-buffer flag + toon parameters in the lobe target) and forward transparent; RT / PT fallback = Default Lit; Material Editor labels to Unreal's names | small | built, tested by the user |
| 2 | **Outlines** post effect (depth / normal edges, thickness, colour, all surfaces or toon only), in a **Post Process Volume** (Unreal's; saved with the scene -- the post effects were editor-only before) | small | built (waiting for the user's test) |
| 3 | **Custom Lit with hand-written Material Shaders**: a `.slang` asset with `light()` (per light) and `ambient()`; the Custom Lit pass over the G-buffer's Custom Lit pixels (the deferred lighting compiled with the project's Material Shaders) and the forward variant (translucent, previews); four parameters and two textures per material; live rebuild on save; packaged games ship the compiled shaders | medium | built (waiting for the user's test) |
| 4 | **Material graph** (surface): Material domain in the NodeGraph framework, node library, Slang code generation into per-pass templates, material tile classification in the visibility buffer, RT fallback then per-material hit groups, parameters by name and instances, C# parameter API, packaging of every variant; **its Custom Lit output** generates step 3's light() / ambient() | large | planned |
| 4a | ... **cut (2026-11-14):** the graph used by opaque and translucent materials -- `.nmatgraph` asset, 45 nodes, Slang code generation with analytic derivatives, scalar / vector / texture parameters overridden per `.nmat`, the G-buffer resolve and the forward shader calling it by slot | large | **built 2026-11-14** (part 1: graph, nodes, code generation; part 2: `.nmat` NMA6 Surface Graph + parameter values, `GpuMaterial` graph fields, the G-buffer resolve's graph variant and the forward variant, Material Editor section, graph editor status, MCP, packaging); offline: 203 checks + Slang compiles of the generated variants; user test 1: creating a graph rebuilt everything and slowed shutdown, NGX log flood -- fixed (graphs in `MaterialGraphs.slang`, empty graphs skipped, cache-by-hash builds, cancellable build, rate-limited NGX warning with the DLSS camera); Texture Sample hidden from the Add menu -- its field renamed Parameter Name; colour fields not clickable in nodes -- swatch + picker outside the node |
| 4b | Opacity Mask (the visibility buffer, shadow maps and RT any-hit evaluate the graph), World Position Offset | medium | **part 1, Opacity Mask, built 2026-11-15** (visibility buffer, shadow maps, irradiance volume, forward; offline: 208 checks + Slang compiles; RT alpha tests moved to 4c with the rest of RT; tested by the user, fixes after: editor overlays and probes cut the mask, Material Editor build state, high-priority build threads (drafts tried and removed), the forward shader compiled first at start-up); **part 2, World Position Offset, built 2026-11-15** (Material Output pin 9 + Max World Position Offset Displacement; `world_position_offset()` per vertex in the visibility buffer / shadow maps / editor overlays (WPO materials in the Masked buckets: programmable raster), the G-buffer resolve (this and last frame's offset: motion vectors), the forward mesh stage; culling bounds and cached sun cascades; offline: 216 checks + Slang compiles; tested by the user (works); RT / PT / BLAS refits with 4c) |
| 4c | The graph's Custom Lit output (light() / ambient()), C# parameter API, RT / path tracer evaluation, tile classification | large | **part 1, per-object parameters + C# API, built 2026-11-15** (`MaterialComponent::GraphParameters` over the slot materials' values through the per-entity material records; scene save; Properties panel; C# `MeshComponent.SetScalarParameter` / `SetVectorParameter` / `SetTextureParameter` / `Get...` / `ClearParameter`, script API 23; offline: 223 checks + the C# build; tested by the user (works)); **part 2, Opacity Mask in ray tracing, built 2026-11-15** (`RayHitAlpha` / `RayHitCoverage` with `NOX_MATERIAL_GRAPH_MASK` -> `material_graph_ray_mask`; mask-only `MaterialGraphMasks.slang`; twelve ray tracing pass variants compiled in the background and swapped in while a graph has a mask; offline: 226 checks + Slang compiles of every variant; tested by the user: the dissolve is cut in hybrid ray tracing and the path tracer; fixes after: the forward shader's secondary-ray code `[noinline]` (4.7 -> 1.2 MB SPIR-V; the GPU driver had taken ~30 s on every save), the RT variants compiled beside the forward variant, driver compile times logged; measured: start-up 35 -> 13 s, graph save 45 -> 21 s; then precompiled modules pinned against the module cache trim (RT variants had compiled twice), the graph variants compiled in parallel, `CustomLitStatus::GraphsLive` and the "Built on opaque surfaces" status; the ray tracing pass pipelines built on the build's threads (`rayTracingPassDesc`, `buildRayTracingPassPipelines`) and swapped in after the G-buffer resolve's variant -- the main thread had created them and stalled 1 - 2 s; tested, no freeze; the mask generated first, so surface parameters no longer move its slots); **part 3, the graph's surface at ray hits, built 2026-11-15** (`SurfaceCode` -> generated `MaterialGraphSurfaces.slang`; seven ray tracing variants with `NOX_MATERIAL_GRAPH_SURFACE` -- reflections, screen-probe GI, DDGI, ReSTIR GI / PT, the path tracer's closest hit -- and the forward shader's rays; `material_graph_ray_surface` applies the connected pins as the G-buffer resolve; offline: NoxToolsTest + Slang compiles of every variant; tested by the user: works; fix after: the shader cache race at start-up; open there: an emissive graph in the emissive light lists, translucent opacity at hits); **part 4, World Position Offset in the ray tracing scene, built 2026-11-15** (`RayTracingOffset.slang` -> generated `RayTracingOffsetMaterialGraph.slang`, the Ray Tracing Offset pass, per-instance dynamic BLAS refit from the moved vertices; offline: Slang compile + syntax check; tested by the user: RT shadows follow the wave); **part 5, the graph's Custom Lit output, built 2026-11-15** (Custom Light / Custom Ambient pins -> `LightCode` = light() / ambient(), Lit Surface / Light / Ambient Light nodes, the graph in a slot of the Material Shaders' dispatcher; offline: NoxToolsTest + Slang compiles of the Custom Lit pass and the forward variant; not yet tested by the user); open: a Local Position (pre-skinned) node -- the user's dissolve on the UAL1 mannequin vanished at once because all its UVs are one point --, tile classification |
| 4d | **Stage labels** (editor): each Material Output pin and each node shows the stage it runs in -- *per vertex* (World Position Offset), *per pixel* (the surface pins, Opacity Mask), *per light* (Custom Light / Custom Ambient) -- in its tooltip and the pin's colour band; a node that cannot run in a stage says so when it is connected there (already enforced: Screen Position in WPO, the Lighting nodes outside the light pins). See §9d | small | **built 2026-11-15** (`NodePinDesc::Tooltip`; the stage of every Material Output pin and input node in its tooltip; offline-tested, not yet tested by the user) |
| 4e | **Vertex stage -- inputs** (§9d): Local Position (pre-skinned: the vertex in the mesh's own space before skinning and morphs -- dissolves that stay on an animated character), Vertex Tangent, Vertex Bitangent, Object Position, Object Bounds (centre, extent), a Transform node (a vector or position between Local, World, View and Clip space) and the Model / View / Projection matrices (and inverses) as nodes. Data that exists per vertex; read per vertex, or interpolated across the triangle in the pixel and light stages | small-medium | **part 1 built 2026-11-15**: Local Position, Vertex Tangent, Vertex Bitangent; **part 2 built & GPU-verified 2026-11-25**: Object Position, Object Bounds (Center / Extent / Radius), Transform (Local / World / View / Clip, Direction / Position), and Matrix (Model / View / Projection + inverses) across raster, forward, WPO, and ray-tracing hits |
| 4f | **Vertex stage -- outputs** (§9d): Vertex Interpolators (Unreal's Customized UVs / Vertex Interpolator: a value computed once per vertex, read per pixel -- cheaper than per pixel), and per-vertex Normal / Color overrides (Godot's NORMAL / COLOR in vertex()). World Position Offset is built (4b) | medium | **built & GPU-verified 2026-11-25**: Vertex Interpolator node (up to 4 float4 slots with screen derivatives for Customized UVs), Material Output pins 11 (`Vertex Normal`) and 12 (`Vertex Color`) across G-buffer resolve, forward mesh/fragment, and ray-tracing hits |
| 4g | **Pixel stage -- outputs** for what the renderer already shades (§9d): Specular (strength, colour), Clear Coat + Clear Coat Roughness + Clear Coat Normal, Sheen Color + Sheen Roughness, Anisotropy + Anisotropy Direction (tangent), Transmission, IOR, Thickness, Attenuation Color / Distance, Diffuse Transmission, Iridescence + Iridescence Thickness, Dispersion -- written over the material's own lobe values in the G-buffer resolve, the forward shader, ray-traced hits and the path tracer, as the built pins are | medium | **built & GPU-verified 2026-11-25**: all 18 lobe pins (Material Output pins 13..30, `MaterialGraphOutput` bits 14..31) applied via shared `material_graph_apply_lobes` in G-buffer resolve, forward shader, ray-traced hits, and path tracer |
| 4h | **Pixel stage -- inputs** (§9d): Pixel Normal (the normal after the graph's Normal pin, for Fresnel-style effects), Scene Depth and Pixel Depth (translucent surfaces: soft edges where water meets the shore, depth fade) | small-medium | **built & GPU-verified 2026-11-25**: `Pixel Normal` (world-space normal after `.nmat` normal map or graph `Normal` pin), `Scene Depth`, `Pixel Depth`, and `Depth Fade` utility node; opaque depth copy (`TransparentSceneDepth`) always available to transparent passes (Forward 3D, Forward Transparent, and OIT) |
| R1 | **Renderer first, then a pin:** a Subsurface shading model (skin, wax, marble: light scattered under the surface -- today only the thin-surface Diffuse Transmission exists), then the graph's Subsurface Color pin | large | **built & GPU-verified 2026-11-25**: `MaterialShadingModel::Subsurface` (NMA7 `.nmat`, `SubsurfaceColor` / `SubsurfaceOpacity` / `SubsurfaceRadius` / `SubsurfaceColorTexture`), `SubsurfaceShading.slang` (wrap diffuse + terminator tint + backlit transmission scatter + ambient scatter) in DeferredLighting & TransparentLit, G-buffer bit `GBufferSubsurface` + `output.lobes` packing, Material Graph Pin 31 (`Subsurface Color` via `graphOutputs2`), Material Editor UI & MCP |
| R2 | **Renderer first, then a pin:** Pixel Depth Offset (Unreal; Godot's DEPTH) -- the visibility buffer takes depth from the triangle, so moving a pixel's depth needs a depth-writing path for those materials; AO Light Affect (Godot: how much the material's AO darkens direct light, not only ambient) needs its value in the G-buffer | medium each | **built & GPU-verified 2026-11-25**: `AO Light Affect` (Pin 32, stored in G-buffer `output.emission.a`, darkens direct light by `lerp(1, materialAO, aoLightAffect)` in DeferredLighting & TransparentLit) and `Pixel Depth Offset` (Pin 33, routes to Mask bin, writes conservative Reverse-Z `SV_DepthLessEqual` in VisibilityBuffer & shadow maps via `pixel_depth_offset()`, ray-plane barycentric recovery in GBufferMaterial so UVs never slide) |
| 5 | **Hand-written surface code** (a Material Shader's optional surface function: base colour, normal, roughness ... in Slang, the graph's surface output by hand) | medium | **built & GPU-verified 2026-11-26**: optional `void surface(MaterialGraphInputs i, inout MaterialGraphOutputs o)` in `.slang` Material Shaders (`HasSurfaceFunction` / `DetectSurfaceOutputs` / `BuildShaderSurfaceSource` in `CustomLitShaders.cpp`), works standalone on any Shading Model via the Surface Graph / Shader picker or alongside `light()`/`ambient()` on Custom Lit, hot-reloads with Material Shaders |
| 6 | **Rendering style** project setting (Physical / Stylized) and the editor's list of non-physical materials | small | **built & GPU-verified 2026-11-26**: `ProjectConfig::RenderingStyle` (`"Physical"` / `"Stylized"`, saved in `.nproj`), **Rendering Style** selector + async **Non-physical materials** audit list in `ProjectSettingsPanel`, and live-updating advisory note in Material Editor when `Physical` |
| -- | Scriptable render passes (Unity SRP style) | -- | not planned |
| -- | Vertex animation (World Position Offset): shadows, streaming bounds, BLAS refits | -- | shadow maps and culling bounds built with 4b part 2; BLAS refits (ray-traced use) with 4c |
| -- | A light grid / tile light lists (many lights per pixel, all models) | -- | when scenes need it |

## 9. Step 1 design (Toon shading model)

- `MaterialData::ShadingModel` (`MaterialShadingModel`: DefaultLit 0, Unlit 1, Toon 2) replaces `bool Unlit`: it is the same byte
  in the `.nmat` / cooked layouts (0 / 1 read as before), so no cooked mesh is made again. glTF's KHR_materials_unlit sets Unlit.
- Toon fields (`MaterialToonSettings`): Bands (1-8; 1 = two tones), Band Softness, an optional Ramp texture (sampled along its width
  by the light amount: replaces the bands), Specular Size / Softness / Intensity, Rim Color / Width / Intensity. Stored after the
  other fields in `.nmat` files ("NMA4"; "NMA3" files read with the defaults). A cooked mesh's embedded glTF materials do not carry
  them (glTF has no toon model).
- GPU: `GpuMaterial::shadingModel` (was `unlit`) and the toon fields. The G-buffer flag byte's free bit 0x40 marks toon pixels;
  their lobe target (RGBA32_UINT, unused by a toon pixel: lobes are Default Lit only) carries the toon parameters
  (`gbuffer_encode_toon` / `gbuffer_decode_toon`), as Unreal keeps shading-model data in its CustomData target.
- Lighting (`ToonShading.slang`), for directional / point / spot lights: diffuse = albedo x light x ramp(N.L x shadow) -- shadows
  are banded with the light, no soft gradient; highlight = a sharp N.H step of the given size and softness (white for dielectrics,
  base colour for metals), shadowed; rim = a band at grazing angles (1 - N.V) lit by the light's side, in the rim colour. Ambient
  (GI, sky) and reflections as for Default Lit (roughness 1 gives none). Rect / disc lights light toon surfaces as Default Lit.
  ReSTIR DI's resampled lighting is physical: toon pixels take the direct light loop instead.
- Forward transparent: the same functions. RT hit shading and the path tracer: the material as Default Lit (the fallback).
- Material Editor: Shading Model combo + Toon section; labels to Unreal's names (section 5). MCP material JSON: `ShadingModel` and
  the `Toon*` fields (`Unlit` still read).

## 9b. Step 2 as built (outlines, Post Process Volume)

The post effects lived only in the editor's Renderer Settings (not saved, not in a packaged game), so the outlines come with Unreal's
Post Process Volume: `PostProcessVolumeComponent` (Unbound or a box, Priority) holds a `PostProcessSettings`; `Scene::SubmitPostProcess`
hands the applying one to the renderer each frame (none: the Renderer Settings). Outlines: `SceneOutline.slang`, a full-screen raster
draw into the lit scene before TAA / DLSS with Zero / SrcColor blending (the scene times the outline colour) -- depth edges
(silhouettes, relative to the distance) and normal edges (creases) on a ring `thickness` pixels out, seen from the nearer side;
toon-only by the G-buffer's toon bit; distance fade. Not with the path tracer or debug views; lines show through glass in front of an
edge. Not yet: blending between volumes, a C# API for the volume, the LUT file packaged with the game.

Fixed after the user's first step 2 test (2026-11-14): the Scene Outlines pass ran (Render Graph panel) but drew nothing -- its push
constants put the first vec4 at byte 24 while the shader reads push-constant vec4s on 16-byte boundaries (as every other PushConstant*
in shaderIO.h is laid out), so the shader saw a 0 x 0 render size and a normal threshold of about the screen width: no pixel was an
edge. Padded, with a static_assert on the offsets; the depth sensitivity's default threshold also went from ~26 % to ~13 % of the
distance (silhouettes against nearby surfaces too).

## 9c. Step 3 as built (Custom Lit, Material Shaders)

- **Not a forward pass.** The plan had a forward pass writing depth, normals and velocity for custom-lit materials. With the visibility
  buffer every opaque pixel already has its exact triangle and G-buffer; drawing the geometry again would need bit-identical depth from
  another mesh shader (or a visibility-ID test with no early depth). So a Custom Lit surface is an ordinary opaque surface up to the
  G-buffer -- depth, Hi-Z, normals, velocity, SSAO, GI, SSR, outlines and TAA / DLSS see it -- and only its lighting differs: a lighting
  pass of its own over its pixels, how deferred renderers allow custom lighting (one pass for every Material Shader of the project, the
  pixel's material naming its slot; tile classification can split it later, with the graph).
- **Data:** `MaterialShadingModel::CustomLit` (3); `MaterialData::CustomShader` (the Material Shader's path in Assets), `CustomParameters[4]`,
  `CustomTexture1` (sRGB) / `CustomTexture2` (linear); `.nmat` "NMA5" (NMA4 / NMA3 read with defaults). `AssetType::MaterialShader` (.slang).
- **G-buffer:** the flag byte's top two bits are the shading model (0x40 toon, 0x80 unlit, 0xC0 Custom Lit); a Custom Lit pixel's lobe
  target holds its slot, material record, UV and UV footprint.
- **Shader side:** `CustomLit.slang` (the inputs: `CustomLitSurface`, `CustomLitLight`, `CustomLitAmbient`; helpers). The renderer writes
  `shaders/Generated` next to the executable: every Material Shader in `namespace CustomLit<slot>` after a `#line` (errors name the user's
  file and line) plus the slot dispatchers, the deferred and forward wrappers (`NOX_CUSTOM_LIT`), a small check file compiled first (so a
  failed edit is reported, not silently replaced by the last working binary) and the manifest (slots in order).
- **Lighting:** the deferred light loop as for every pixel (shadow mask, local shadow maps, RT shadow rays, contact and cloud shadows);
  `light()` gets every light in reach -- the ones it faces away from with shadow 0 (wrap lighting, rims); rect / disc lights as a point light
  at their centre. ReSTIR DI is skipped. `ambient()` gets the ambient as a white diffuse surface and an F0 = F90 = 1 mirror of its
  roughness receive it (GI, sky, SSGI, SSR / RT reflections, probes). The emissive and the fog are added after.
- **Elsewhere:** the forward shader's Custom Lit variant for translucent surfaces (not with OIT), the editor's other viewports and the
  Material Editor's preview; probe captures, RT reflections, GI bounces and the path tracer see Default Lit (the ray-tracing fallback).
  A material whose shader has no slot or does not compile is packed as Default Lit.
- **Editor / runtime:** Content Browser > + Add > Material Shader (a toon template), double-click opens the system's code editor, saving
  rebuilds within a second (`EditorLayer::PollCustomLitShaders`); the Material Editor's Custom Lit section (shader, status, Parameter 1-4,
  textures); MCP `write_material_shader`, `get_material_shaders` and the material JSON fields; NoxRuntime builds from the project's files
  in a development run and from the shipped manifest and binaries in a package (the packager warns when they do not compile).
- **Not yet:** material parameters by name in a Material Shader (only Parameter 1-4; a graph's lighting has named parameters since step 4c part 5, which built the material graph's Custom Lit output), Custom Lit with OIT,
  a per-light function for rect lights' soft shapes.
- **Fixed after the user's first test (2026-11-14):** making a Material Shader froze the editor for about 40 s (the forward variant
  compiled on the main thread) and its name could not be typed or renamed (`CanRename` did not list the type); VS Code's Slang extension
  reported `undefined identifier 'CustomLitSurface'` (the file had no include). Now: the build runs on a worker thread, one at a time
  (the Custom Lit pass swaps in first, the forward variant after; an unknown slot lights as Default Lit's diffuse meanwhile); the
  Custom Lit build of the forward shader generates only `fragMain` (24 s to 8 s here); Material Shaders rename (materials find a renamed
  one by its old path); the template starts with `#include "CustomLit.slang"` (blanked in the generated file, line numbers kept) and the
  editor writes `<project>/slangdconfig.json` (the engine's shader folder as the Slang language server's search path).
- **Fixed after the user's second test:** an error quoted the generated file's line (Slang could not open the Material Shader by its
  Assets path): `#line` names the full path now, and the Material Editor shows the compiler's first error (file:line:col, message).
  VS Code: `slang.additionalSearchPaths` also goes into `<project>/.vscode/settings.json`. Compile time (measured on the user's machine):
  ~1-2 s to the Custom Lit pass, ~4 s more to the forward variant -- the Material Shaders are compiled into the whole lighting shaders.
- **Fixed after the third test:** the Material Editor hid the error behind "Built" while an earlier build still drew (it checked the slot
  first); the error now comes first. VS Code: the user setting `slang.additionalSearchPaths` works (tested by the user).

## 9d. Material graph stages: per vertex, per pixel, per light

One graph, three stages, like Unreal's single Material Output (Godot's visual shader shows them as separate Vertex / Fragment / Light
graphs instead). The compiler already splits the graph by the pin each node feeds (`CompileMaterialGraph`): a node used by two stages
is generated in both. What runs where:

| Stage | Runs | Pins (built) | Pins / inputs planned |
| :--- | :--- | :--- | :--- |
| Vertex | once per vertex, before the triangle is on screen (`world_position_offset()`; the visibility buffer, shadow maps, G-buffer resolve, forward mesh stage, editor overlays, the ray tracing scene's moved vertices) | World Position Offset | outputs: Vertex Interpolators, Normal / Color overrides (4f); inputs: Local Position, Vertex Tangent / Bitangent, Object Position / Bounds, Transform, matrices (4e) |
| Pixel | once per pixel (`surface()`, `opacity_mask()`; the G-buffer resolve, forward shader, ray tracing hits, the path tracer) | Base Color, Metallic, Roughness, Normal, Emissive, Ambient Occlusion, Opacity, Opacity Mask | outputs: the lobe pins (4g), Subsurface Color (R1), Pixel Depth Offset and AO Light Affect (R2); inputs: Pixel Normal, Scene / Pixel Depth (4h) |
| Light | once per light per pixel, plus once for the ambient (`light()` / `ambient()`; Custom Lit materials only: the Custom Lit pass, forward shader) | Custom Light, Custom Ambient | -- |

Inputs that exist per vertex (Texture Coordinate, Vertex Normal, Vertex Color, and 4e's) work in every stage: per vertex as they are,
interpolated across the triangle in the pixel and light stages. Screen-space inputs (Screen Position, 4h's depths) exist only from the
pixel stage on; the Lighting nodes only in the light stage.

## 10. Tests

Step 1: the `.nmat` round trip of the shading model and toon fields, NMA3 files read with defaults (NoxToolsTest); shader compile
checks; the user's look test on the UAL1 character in `AnimationTest2.nox` (the files live only on the user's machine).

Step 2: shader compile checks, the push-constant layout's static_assert; the user's test (outlines showed only after the layout fix).

Step 3: NoxToolsTest (183 checks) -- the generated file's namespaces, `#line` and dispatch cases, the slot assignment, the template, the
material JSON fields, an NMA5 round trip and an NMA4 file; Slang -- the template and a second Material Shader through the real generator
output compile in the check, deferred and forward files (from a folder outside the engine's shaders, as next to the executable), the
standard DeferredLighting / TransparentLit / GBufferMaterial still compile, and an error in a Material Shader names its file and line.
Not tested here: the pass on a GPU, the look, the live rebuild and packaging -- the user's test.

## Notes kept from CLAUDE.md (2026-12-26)

- Stylized rendering / material graph plan: `docs/plans/Stylized_Rendering_And_Material_Graph_Plan_2026-11.md` (step 1 Toon and step 2
  outlines + Post Process Volume built and tested; step 3 Custom Lit with hand-written Material Shaders built; step 4a material graph built (`.nmatgraph`, `Renderer/MaterialGraph.h`, `MaterialGraph.slang`; graphs in the generated `MaterialGraphs.slang`
  (Material Shaders in `CustomLitShaders.slang`; pipelines cached by source hash, not force-compiled), the G-buffer resolve's variant `GBufferMaterialGraph.slang` + the forward variant; `GpuMaterial::graphSlot` /
  `graphParameters`; `.nmat` NMA6 `SurfaceGraph` + `GraphParameters`); 4b part 1 Opacity Mask built and tested (`opacity_mask()` per graph, `VisibilityBufferMaterialGraph.slang` for Masked
  buckets + shadow mask depth, editor overlays' variants; shared `material_graph_mask_cuts`); generated variants build on high-priority
  threads (drafts and remembered compile times were tried and removed); start-up compiles `Material_TransparentLit_Mesh.slang` first (`Device::precompileShaderModules`); 4b part 2 WPO built (`world_position_offset()`, `material_graph_offset` in
  `MaterialGraph.slang`; WPO materials in the Masked buckets; generated `ForwardMeshMaterialGraph.slang`; `previousTimeSeconds` for motion vectors; bounds by
  `graphMaxDisplacement`; tested); 4c part 1 per-object graph parameters built (`MaterialComponent::GraphParameters`, C# `MeshComponent.SetScalarParameter`
  etc., script API 23; tested); 4c part 2 Opacity Mask in ray tracing built (`RayHitAlpha`/`RayHitCoverage` + `NOX_MATERIAL_GRAPH_MASK` ->
  `material_graph_ray_mask`; `MaterialGraphMasks.slang`; `<name>GraphMask.slang` variants, `Renderer::updateRayTracingGraphMasks`; tested; forward shader's secondary-ray functions `[noinline]` --
  its fragMain was 4.7 MB SPIR-V and ~30 s in the GPU driver; "GPU driver compiled ... in N ms" log; modules from `CompileModulesNow` pinned until a pipeline takes them; graph variants compiled in parallel; `CustomLitStatus::GraphsLive` -> "Built on opaque surfaces" status; RT pass pipelines: one description each in `Renderer::rayTracingPassDesc`, built by the build's threads (`buildRayTracingPassPipelines`, buildNow) and swapped in by `installRayTracingPassPipelines` -- a main-thread `createPipeline` builds on the pool and the first bind waits; `CompileMaterialGraph` generates the mask first so `MaskCode` never depends on the surface); 4c part 3 graph surface at ray hits built
  (`SurfaceCode` -> `MaterialGraphSurfaces.slang`, `RayTracingMaskVariant::Surface` on 7 variants, `NOX_MATERIAL_GRAPH_SURFACE` ->
  `material_graph_ray_surface` in shadeRayHit / PathTracerBridge / ScreenProbeTrace / DDGIRadiance / ReSTIR GI + PT; tested; shader cache files never renamed over (`writeFileAtomic` replace only when forced), unreadable binaries compiled again);
  4c part 4 WPO in the ray tracing scene built (`RayTracingOffset.slang` -> `RayTracingOffsetMaterialGraph.slang`, `updateRayTracingOffsetLayout`,
  "Ray Tracing Offset" pass, dynamic BLAS per WPO instance in `updateAnimatedBLAS`; tested); 4c part 5 graph Custom Lit output built (Material
  Output pins 9/10 Custom Light / Custom Ambient -> `MaterialGraphProgram::LightCode`, Lit Surface / Light / Ambient Light nodes, graph as a
  `CustomLitSource{Graph}` slot in the Material Shaders' dispatcher, `material_graph_lit_inputs`; not yet user-tested); a Local Position
  node open (UAL1 mannequin: all UVs one point, so UV dissolves vanish at once); surface
  code, Physical / Stylized setting open). Custom Lit: `.slang` assets (`AssetType::MaterialShader`) with `light()` / `ambient()`
  (`CustomLit.slang`), generated into `<exe>/shaders/Generated` (`Renderer/CustomLitShaders.h`), lit by the "Custom Lit" pass after the
  deferred lighting (G-buffer model bits 0xC0) and the forward variant (`forwardLitPipeline()`); push-constant vec4s sit on 16 bytes. Post effects + outlines live in `PostProcessSettings`; a scene's
  `PostProcessVolumeComponent` (saved, ships) replaces the editor's Renderer Settings copy (not saved); outlines: `SceneOutline.slang`. `MaterialData::ShadingModel` (Default Lit / Unlit / Toon) replaced `Unlit`; toon pixels use G-buffer flag 0x40 and carry
  their settings in the lobe target; lighting in `ToonShading.slang`. Material Editor labels use Unreal's names (labels only).
