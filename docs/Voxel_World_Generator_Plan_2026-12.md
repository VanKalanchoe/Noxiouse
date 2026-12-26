# Voxel world generator (2026-12)

What the user asked for (2026-12-23): a generated world of small, clearly visible voxels (10 cm, flat colours, the look of MagicaVoxel,
no big blocks) with trees, flowers and a house; later more biomes (a canyon, for example); how much of the world each biome gets should be
seen and set by hand, if possible by dragging. The old ground (grass, dirt, stone, iron) was only a test and may be replaced. What must
keep working: the same world on every machine, and the hidden layer of ores that only a server knows.

Decided by the user: the look "Autumn woods"; models as MagicaVoxel files (`.vox`).

## 1. Parts

| Part | File | What it is |
|---|---|---|
| Data | `NoxCore/src/NoxCore/Voxel/VoxelWorldGen.h/.cpp` | the World Generator as people write it: metres, names, colours, files |
| Asset | `NoxCore/src/NoxCore/Voxel/VoxelWorldGenAsset.h/.cpp` | `.nvoxgen` (YAML), `AssetType::VoxelWorldGenerator` |
| Terrain | `NoxCore/src/NoxCore/Voxel/VoxelBiomeTerrain.h/.cpp` | turns the data and a seed into chunk columns and chunks |
| Use | `VoxelWorldComponent::Generator` | the asset a Voxel World is made from; none: the old default terrain, unchanged to the voxel |
| Tests | `Tests/VoxelWorldGenTests.inl` | `NoxToolsTest --voxelgen` |
| Map | `NoxCore/src/NoxCore/Voxel/VoxelWorldGenMap.h/.cpp` | the picture of the land from above (biomes or height) |
| Window | `NoxEditor/src/Panels/WorldGeneratorEditor.h/.cpp` | NoxEditor: the live map with draggable borders, world and biome settings |

## 2. How a place gets its land

1. **Biome.** The world is divided into squares of Biome Size with one site each, shifted by the seed; every biome with a share above 0 has
   the same number of sites. A place belongs to the site that is nearest after each site's distance was reduced by its biome's reach
   (an additively weighted Voronoi diagram); noise winds the borders. The reaches are solved from the shares over a fixed sample of the
   plane, so a changed share moves the borders and never swaps one area for another -- the reason borders can be dragged. The square at
   the world's origin can be given a biome (Start Biome).
2. **Height.** Every biome has its own noise (base height, height, hill size, detail, ridges, or a FastNoise2 node tree) and terraces.
   Near a border the heights are mixed by how close each site is (Biome Blend): no walls between biomes. Which biome's ground and plants a
   voxel gets is drawn by the same weights, so the colours mix voxel by voxel.
3. **Rivers** follow the zero lines of a noise; the land falls to them over their banks.
4. **Landmarks** (a house) level the ground around them and blend back into the land.
5. **Ground.** Surface colours in soft patches, soil under them, rock below; rock also shows where the ground is steep; sand along the water.
   Rock Layer stacks the rocks in flat bands (made for a canyon).
6. **Caves** start some metres below the surface.
7. **Models.** Each layer of a biome tries one place in each square of its own size, chosen by hash; clumping thins and gathers them.
   Slope, height above the water and distance to landmarks decide whether something grows there. Models are turned four ways.
8. **Ores** replace rock only. They are the secret layer: a client that hides underground content never makes them.

## 3. Rules that keep it the same everywhere

- Every answer depends on the settings, the seed and the position, never on which chunk asked. A tree over a chunk border is worked out by
  each chunk it touches and comes out the same.
- Noise is evaluated point by point with FastNoise2 (strict floating point; every CPU level gives the same bits); everything decided by
  chance comes from integer hashes.
- The generator's hash covers the settings and the voxels and colours of its models.

## 4. Things characters pass through

A layer with Solid off (grass, flowers, leaves, ferns) makes passable materials: drawn, lit and dug like others, but left out of the
collision (`VoxelMaterial::Passable`, `VoxelWorld::SetPassable`).

## 5. Editing a model while the editor is open

The scene looks at the write times of the generator's `.vox` files once a second while nothing runs. A tree saved in MagicaVoxel makes the
world build again.

## 6. The window: shares by dragging

The user's choice (2026-12-23), after pictures with a bar, a ring and sliders for the shares: "you actually have a map with the biome types
and then visually see the area on the map directly and then drag around the edges that touch other biomes". With many biomes a bar or a ring
gets cramped; the map does not, and a scrolling list with a slider for each biome is beside it.

- A drag of a border by some metres is a wanted change of the two biomes' difference in reach. `VoxelBiomeTerrain::MoveBorder` searches the
  two shares (their sum kept, at least 1 % each) that give it. The other biomes keep their shares.
- The map, and the shares of a border being dragged, are worked out on the window's own thread; the newest wish wins.
- The open scene's world is made again 0.6 s after the last change, not while a border is held.

## 7. Speed (measured 2026-12-23)

The test world (160 m view, three biomes, about 50 models), Raster High, 1280 x 720 with DLSS Quality (render size 853 x 480):

- Standing 175 fps, walking 131, flying at 12 m/s 72, at 48 m/s 37 (land streams in all the time then), the first seconds 67.
- Before, walking gave 30: streamed land made the renderer draw all sun cascades and probes again every frame (`VoxelGpuState::Filled`,
  `ShadowMapPasses.cpp` margin; `assets-streaming.md` section 4).
- With a character in view (its joints move every frame): 95, before 62. Each cascade keeps its voxels in a map of their own
  (`Renderer::SunVoxelLayer`, 64 MB for four cascades of 2048) and draws only the meshes over a copy of it.
- A chunk column takes about 13 ms on one thread. Graphics memory of the world and the renderer: 1.6 GB; the process holds 3.1 GB of RAM.
