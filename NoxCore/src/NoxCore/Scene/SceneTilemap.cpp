// The scene's tilemaps: drawing (called by Scene::Submit2D) and their static colliders.
#include "Scene.h"

#include "Components.h"
#include "Entity.h"
#include "NoxCore/Asset/AssetManager.h"
#include "NoxCore/Math/Math.h"
#include "NoxCore/Physics/Physics2DWorld.h"
#include "NoxCore/Profiling/Profiler.h"
#include "NoxCore/Renderer/Renderer.h"
#include "NoxCore/Renderer/Renderer2D.h"
#include "NoxCore/Tilemap/TileGrid.h"
#include "NoxCore/Tilemap/TilemapCollision.h"
#include "NoxCore/Tilemap/TilemapData.h"

#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace Nox
{
    namespace
    {
        using CoordHash = TilemapData::CoordHash;

        // What a chunk looks like from outside: its own cells' version and those around it (joined edges reach into them).
        uint64_t NeighborhoodVersion(const TilemapData& data, glm::ivec2 chunk)
        {
            uint64_t hash = 0xCBF29CE484222325ull;
            for (int32_t y = -1; y <= 1; ++y)
                for (int32_t x = -1; x <= 1; ++x)
                {
                    const auto it = data.GetChunks().find(chunk + glm::ivec2(x, y));
                    hash = (hash ^ (it == data.GetChunks().end() ? 0 : it->second.Version)) * 0x100000001B3ull;
                }
            return hash;
        }

        // Which tile set and grid something was made for.
        struct MadeFor
        {
            const TileSetAsset* TileSet = nullptr;
            uint64_t TileSetVersion = 0;
            glm::vec2 CellSize{ 0.0f };
            bool operator==(const MadeFor&) const = default;
        };

        // ---- drawing ----

        // The placed tiles as GPU instances, one batch per chunk: made when its cells change, not per frame. An instance names an entry
        // of the definition table (picture, size); an animated tile changes its entry only.
        struct TileDrawing final : TilemapData::RuntimeCache
        {
            // Tiles of one order and height on the screen: they are drawn together.
            struct Row
            {
                int32_t Order = 0;
                float Y = 0.0f; // local: the row's centres, with Sort By Y moved by the tiles' Y Sort Origin
                uint32_t First = 0;
                uint32_t Count = 0;
            };
            struct Chunk
            {
                uint64_t Version = 0;
                Tile2DBatch Batch = 0;
                std::vector<Row> Rows; // by order, then from the top down
                glm::vec2 Min{ 0.0f }, Max{ 0.0f }; // the pictures' box, local
                uint64_t OccluderVersion = 0;
                std::vector<glm::vec4> Occluders;
            };
            struct Definition
            {
                TileId Id = kNoTile;
                float Phase = 0.0f; // where in its animation it starts
                bool Animated = false;
            };

            Renderer2D* Renderer = nullptr;
            std::weak_ptr<void> RendererLifetime;
            MadeFor For;
            bool SortByY = false;
            uint64_t DataVersion = 0;
            std::unordered_map<glm::ivec2, Chunk, CoordHash> Chunks;
            std::vector<Tile2DDefinition> Definitions;
            std::vector<Definition> DefinitionTiles;
            std::vector<uint32_t> Animated;
            std::unordered_map<uint64_t, uint32_t> DefinitionIndex;
            std::vector<std::pair<const Texture2D*, int32_t>> Textures; // of each source when the definitions were filled in
            size_t FilledDefinitions = 0;
            bool Overlapping = false; // pictures reach out of their cells: the rows' order shows
            bool HasOccluders = false;

            // The ranges of the last frame: used again while the same chunks are in view.
            struct Group
            {
                int32_t Order = 0;
                float Y = 0.0f;
                uint32_t First = 0;
                uint32_t Count = 0;
            };
            std::vector<glm::ivec2> Visible;
            std::vector<Tile2DRange> Ranges;
            std::vector<Group> Groups;
            bool RangesValid = false;

            ~TileDrawing() override { Release(); }

            void Release()
            {
                if (Renderer && !RendererLifetime.expired())
                    for (auto& [key, chunk] : Chunks)
                        if (chunk.Batch != 0)
                            Renderer->DestroyTileBatch(chunk.Batch);
                Chunks.clear();
                Definitions.clear();
                DefinitionTiles.clear();
                Animated.clear();
                DefinitionIndex.clear();
                Textures.clear();
                FilledDefinitions = 0;
                Overlapping = HasOccluders = RangesValid = false;
                DataVersion = 0;
            }

            uint32_t FindDefinition(const TileSetData& tileSet, TileId id, glm::ivec2 cell)
            {
                // Tiles that start their animation anywhere: eight entries for the tile, each somewhere else in it.
                constexpr uint32_t kPhases = 8;
                const TileInfo* info = tileSet.GetInfo(id);
                const bool animated = info && info->AnimationCells.size() > 1 && info->AnimationFPS > 0.0f;
                uint32_t phase = 0;
                if (animated && info->AnimationRandomStart)
                {
                    uint32_t hash = static_cast<uint32_t>(cell.x) * 73856093u ^ static_cast<uint32_t>(cell.y) * 19349663u;
                    hash = (hash ^ hash >> 15) * 0x85EBCA77u;
                    phase = (hash ^ hash >> 13) % kPhases;
                }
                const auto [it, added] = DefinitionIndex.try_emplace(static_cast<uint64_t>(id) << 8 | phase, static_cast<uint32_t>(Definitions.size()));
                if (added)
                {
                    if (animated)
                        Animated.push_back(it->second);
                    Definitions.emplace_back();
                    DefinitionTiles.push_back({ id, static_cast<float>(phase) / kPhases, animated });
                    HasOccluders |= info && info->Occluder;
                }
                return it->second;
            }

            // Pictures, sizes and places. Sizes do not need the texture: a chunk's box is right before it is loaded.
            void FillDefinition(const TileSetData& tileSet, const glm::vec2& unitsPerPixel, uint32_t index)
            {
                const Definition& tile = DefinitionTiles[index];
                Tile2DDefinition& target = Definitions[index];
                target = {};
                const TileSource* source = tileSet.GetSource(tile.Id);
                if (!source)
                    return; // (its source was removed from the tile set: nothing to draw)
                const size_t place = static_cast<size_t>(source - tileSet.Sources.data());
                const auto [texture, width] = place < Textures.size() ? Textures[place] : std::pair<const Texture2D*, int32_t>{};
                target.Texture = texture;
                target.Region = tileSet.GetRegion(tile.Id, width);
                target.Size = glm::vec2(target.Region.z, target.Region.w) * unitsPerPixel;
                if (const TileInfo* info = tileSet.GetInfo(tile.Id))
                {
                    target.Offset = info->TextureOffset * unitsPerPixel;
                    target.Color = info->Color;
                }
            }

            void Animate(const TileSetData& tileSet, double seconds)
            {
                for (uint32_t index : Animated)
                {
                    const Definition& tile = DefinitionTiles[index];
                    const TileInfo* info = tileSet.GetInfo(tile.Id);
                    const TileSource* source = tileSet.GetSource(tile.Id);
                    if (!info || !source || !Definitions[index].Texture)
                        continue;
                    const uint16_t cell = TileSetData::GetAnimationCell(*info, static_cast<uint16_t>(tile.Id & 0xFFFFu), seconds, tile.Phase);
                    const int32_t width = Textures[static_cast<size_t>(source - tileSet.Sources.data())].second;
                    // The frame's place, the tile's own size (a frame has no size of its own).
                    const glm::vec4 at = tileSet.GetRegion(MakeTileId(source->Id, cell), width);
                    Definitions[index].Region.x = at.x;
                    Definitions[index].Region.y = at.y;
                }
            }

            void BuildChunk(const TilemapData::Chunk& cells, glm::ivec2 key, const TileSetData& tileSet, const TileGrid& grid,
                            const glm::vec2& unitsPerPixel, std::vector<Tile2DInstance>& instances)
            {
                struct Placed
                {
                    int32_t Order;
                    float Y;
                    glm::vec2 Position;
                    uint32_t Tile, Flags;
                };
                thread_local std::vector<Placed> placed;
                placed.clear();
                Chunk& chunk = Chunks[key];
                glm::vec2 low(FLT_MAX), high(-FLT_MAX);
                const glm::vec2 cellSize = grid.CellSize;
                TileId lastId = kNoTile;
                uint32_t lastDefinition = 0;
                const TileInfo* info = nullptr;
                bool lastRandom = false;
                for (int32_t i = 0; i < TilemapData::kChunkSize * TilemapData::kChunkSize; ++i)
                {
                    const TileCell& cell = cells.Cells[static_cast<size_t>(i)];
                    if (cell.IsEmpty())
                        continue;
                    const glm::ivec2 at = key * TilemapData::kChunkSize + glm::ivec2(i % TilemapData::kChunkSize, i / TilemapData::kChunkSize);
                    if (cell.Id != lastId || lastRandom)
                    {
                        info = tileSet.GetInfo(cell.Id);
                        lastRandom = info && info->AnimationRandomStart;
                        lastId = cell.Id;
                        lastDefinition = FindDefinition(tileSet, cell.Id, at);
                        if (lastDefinition >= FilledDefinitions)
                        {
                            FillDefinition(tileSet, unitsPerPixel, lastDefinition);
                            FilledDefinitions = Definitions.size();
                        }
                    }
                    const Tile2DDefinition& definition = Definitions[lastDefinition];
                    const glm::vec2 position(grid.CellToLocal(at));
                    const glm::vec2 size = (cell.Flags & TileCell::kTranspose) ? glm::vec2(definition.Size.y, definition.Size.x) : definition.Size;
                    const glm::vec2 center = position + definition.Offset;
                    low = glm::min(low, center - size * 0.5f);
                    high = glm::max(high, center + size * 0.5f);
                    const glm::vec2 reach = glm::abs(definition.Offset) + size * 0.5f;
                    Overlapping |= reach.x > cellSize.x * 0.501f || reach.y > cellSize.y * 0.501f;
                    placed.push_back({ info ? info->OrderOffset : 0, position.y + (SortByY && info ? info->YSortOrigin * unitsPerPixel.y : 0.0f), position,
                                       lastDefinition, cell.Flags });
                }
                std::stable_sort(placed.begin(), placed.end(), [](const Placed& a, const Placed& b)
                                 { return a.Order != b.Order ? a.Order < b.Order : a.Y > b.Y; });
                instances.clear();
                chunk.Rows.clear();
                for (const Placed& tile : placed)
                {
                    if (chunk.Rows.empty() || chunk.Rows.back().Order != tile.Order || chunk.Rows.back().Y != tile.Y)
                        chunk.Rows.push_back({ tile.Order, tile.Y, static_cast<uint32_t>(instances.size()), 0 });
                    ++chunk.Rows.back().Count;
                    instances.push_back({ tile.Position, tile.Tile, tile.Flags });
                }
                chunk.Min = low;
                chunk.Max = high;
                chunk.Version = cells.Version;
                if (chunk.Batch == 0)
                    chunk.Batch = Renderer->CreateTileBatch(instances);
                else
                    Renderer->UpdateTileBatch(chunk.Batch, instances);
                RangesValid = false;
            }

            // Ranges and groups for the chunks in Visible.
            void BuildRanges(const TileGrid& grid)
            {
                Ranges.clear();
                Groups.clear();
                RangesValid = true;
                if (Visible.empty())
                    return;
                const bool rows = SortByY || Overlapping || grid.Shape != TileShape::Square;
                struct Part
                {
                    int32_t Order;
                    float Y;
                    Tile2DRange Range;
                };
                thread_local std::vector<Part> parts;
                parts.clear();
                for (const glm::ivec2& key : Visible)
                {
                    const Chunk& chunk = Chunks.at(key);
                    for (const Row& row : chunk.Rows)
                    {
                        // Without rows a chunk's tiles of one order are one range (they lie one after another).
                        if (!rows && !parts.empty() && parts.back().Range.Batch == chunk.Batch && parts.back().Order == row.Order)
                            parts.back().Range.Count += row.Count;
                        else
                            parts.push_back({ row.Order, rows ? row.Y : 0.0f, { chunk.Batch, row.First, row.Count } });
                    }
                }
                std::stable_sort(parts.begin(), parts.end(), [](const Part& a, const Part& b)
                                 { return a.Order != b.Order ? a.Order < b.Order : a.Y > b.Y; });
                for (const Part& part : parts)
                {
                    if (Groups.empty() || Groups.back().Order != part.Order || (SortByY && Groups.back().Y != part.Y))
                        Groups.push_back({ part.Order, part.Y, static_cast<uint32_t>(Ranges.size()), 0 });
                    ++Groups.back().Count;
                    Ranges.push_back(part.Range);
                }
            }
        };

        // ---- colliders ----

        // The cells of a chunk that its neighbours' colliders look at (BuildTileCollision reads at most two cells over the border).
        uint64_t BorderHash(const TilemapData::Chunk& chunk)
        {
            constexpr int32_t size = TilemapData::kChunkSize, reach = 2;
            uint64_t hash = 0xCBF29CE484222325ull;
            for (int32_t y = 0; y < size; ++y)
                for (int32_t x = 0; x < size; ++x)
                {
                    if (x >= reach && x < size - reach && y >= reach && y < size - reach)
                        continue;
                    const TileCell& cell = chunk.Cells[static_cast<size_t>(y * size + x)];
                    hash = (hash ^ (static_cast<uint64_t>(cell.Id) << 8 | cell.Flags)) * 0x100000001B3ull;
                }
            return hash;
        }

        struct TileColliders final : TilemapData::RuntimeCache
        {
            struct Chunk
            {
                uint64_t Version = 0;
                uint64_t Border = 0; // BorderHash when it was made
                std::vector<b2ChainId> Chains;
                std::vector<b2ShapeId> Shapes;
            };
            b2BodyId Body = b2_nullBodyId; // the shapes below are on this one
            MadeFor For;
            glm::vec2 Scale{ 1.0f };
            uint32_t Layer = 0, Mask = 0;
            uint64_t DataVersion = 0;
            std::unordered_map<glm::ivec2, Chunk, CoordHash> Chunks;

            static void Remove(Chunk& chunk)
            {
                for (b2ChainId chain : chunk.Chains)
                    if (b2Chain_IsValid(chain))
                        b2DestroyChain(chain);
                for (b2ShapeId shape : chunk.Shapes)
                    if (b2Shape_IsValid(shape))
                        b2DestroyShape(shape, false);
                chunk.Chains.clear();
                chunk.Shapes.clear();
            }

            void Clear()
            {
                if (b2Body_IsValid(Body))
                    for (auto& [key, chunk] : Chunks)
                        Remove(chunk);
                Chunks.clear();
                DataVersion = 0;
            }
        };

        void AddShapes(Physics2DWorld& physics, entt::entity entity, const TilemapComponent& tilemap, const TileCollisionMesh& mesh, const glm::vec2& scale,
                       TileColliders::Chunk& chunk)
        {
            const float slop = 0.01f * WorldUnits::FromMeters(1.0f); // (Box2D wants a chain's points farther apart than its slop, 5 mm)
            const bool mirrored = scale.x * scale.y < 0.0f;          // the outlines run the other way round then
            const auto toBody = [&](const glm::vec2& point) { return b2Vec2{ point.x * scale.x, point.y * scale.y }; };
            const auto distance = [](const b2Vec2& a, const b2Vec2& b) { return std::hypot(a.x - b.x, a.y - b.y); };
            std::vector<b2Vec2> points;
            std::vector<b2SurfaceMaterial> materials;
            for (const TileCollisionMesh::Outline& outline : mesh.Outlines)
            {
                b2ChainDef def = physics.GeometryChainDef(entity, tilemap.CollisionLayer, tilemap.CollisionMask,
                                                          outline.OneWay ? Physics2DWorld::Geometry::OneWay : Physics2DWorld::Geometry::Surface);
                const b2SurfaceMaterial base = def.materials && def.materialCount > 0 ? def.materials[0] : b2DefaultSurfaceMaterial();
                const size_t count = outline.Points.size(), edges = outline.Materials.size();
                points.clear();
                materials.clear();
                for (size_t i = 0; i < count; ++i)
                {
                    const b2Vec2 point = toBody(outline.Points[mirrored ? count - 1 - i : i]);
                    const size_t edge = mirrored ? (2 * edges + count - 2 - i) % edges : i; // the one that starts at this point
                    if (!points.empty() && distance(points.back(), point) <= slop)
                        continue;
                    points.push_back(point);
                    if (i < edges)
                    {
                        const TileCollisionMesh::Material& from = mesh.Materials[outline.Materials[edge]];
                        b2SurfaceMaterial& material = materials.emplace_back(base);
                        material.friction = from.Friction;
                        material.restitution = from.Restitution;
                    }
                }
                if (outline.Loop && points.size() > 1 && distance(points.back(), points.front()) <= slop)
                {
                    points.pop_back();
                    materials.pop_back();
                }
                if (points.size() < (outline.Loop ? 3u : 2u))
                    continue;
                materials.resize(outline.Loop ? points.size() : points.size() - 1, base);
                def.points = points.data();
                def.pointCount = static_cast<int>(points.size());
                def.materials = materials.data();
                def.materialCount = static_cast<int>(materials.size());
                def.isLoop = outline.Loop;
                if (!outline.Loop)
                {
                    def.ghost1 = toBody(mirrored ? outline.After : outline.Before);
                    def.ghost2 = toBody(mirrored ? outline.Before : outline.After);
                }
                chunk.Chains.push_back(b2CreateChain(tilemap.RuntimeBody, &def));
            }
            for (const TileCollisionMesh::Solid& solid : mesh.Solids)
            {
                b2Vec2 corners[B2_MAX_POLYGON_VERTICES];
                const int count = static_cast<int>(std::min<size_t>(solid.Points.size(), B2_MAX_POLYGON_VERTICES));
                for (int i = 0; i < count; ++i)
                    corners[i] = toBody(solid.Points[static_cast<size_t>(i)]);
                const b2Hull hull = b2ComputeHull(corners, count);
                if (hull.count < 3)
                    continue;
                b2ShapeDef def = physics.GeometryShapeDef(entity, tilemap.CollisionLayer, tilemap.CollisionMask, Physics2DWorld::Geometry::Fill);
                def.material.friction = mesh.Materials[solid.Material].Friction;
                def.material.restitution = mesh.Materials[solid.Material].Restitution;
                const b2Polygon polygon = b2MakePolygon(&hull, 0.0f);
                chunk.Shapes.push_back(b2CreatePolygonShape(tilemap.RuntimeBody, &def, &polygon));
            }
        }
    }

    void Scene::SubmitTilemaps()
    {
        NOX_PROFILE_SCOPE("Tilemaps");
        if (m_FrameInput.StepAnimation)
            m_TileAnimationTime += m_FrameInput.Timestep;
        std::vector<AssetHandle>& missingAssets = m_MissingAssets.Local();
        auto view = m_Registry.view<WorldTransformComponent, TilemapComponent>(entt::exclude<InactiveInHierarchyComponent, EditorHiddenInHierarchyComponent>);
        for (auto entity : view)
        {
            auto [transform, tilemap] = view.get<WorldTransformComponent, TilemapComponent>(entity);
            if (tilemap.TileSet == 0 || !tilemap.Data)
                continue;
            const TileSetAsset* tileSet = AssetManager::FindLoadedAsset<TileSetAsset>(tilemap.TileSet);
            if (!tileSet)
            {
                missingAssets.push_back(tilemap.TileSet);
                continue;
            }
            const TilemapData& data = *tilemap.Data;
            if (!tilemap.Data->Drawing.Cache)
                tilemap.Data->Drawing.Cache = std::make_unique<TileDrawing>();
            auto& drawing = static_cast<TileDrawing&>(*tilemap.Data->Drawing.Cache);

            const TileGrid grid(tileSet->Data, tilemap.CellSize, tilemap.PixelsPerUnit);
            const glm::vec2 unitsPerPixel = grid.CellSize / glm::vec2(glm::max(tileSet->Data.TileSize, glm::ivec2(1)));
            const MadeFor madeFor{ tileSet, tileSet->Version, grid.CellSize };
            if (!(drawing.For == madeFor) || drawing.Renderer != m_renderer2D || drawing.SortByY != tilemap.YSort || drawing.RendererLifetime.expired())
            {
                drawing.Release();
                drawing.For = madeFor;
                drawing.Renderer = m_renderer2D;
                drawing.RendererLifetime = m_renderer2D->GetLifetime();
                drawing.SortByY = tilemap.YSort;
            }

            // The pictures: loaded, or changed since (imported again: another object, maybe another width).
            bool texturesChanged = drawing.Textures.size() != tileSet->Data.Sources.size();
            drawing.Textures.resize(tileSet->Data.Sources.size());
            for (size_t i = 0; i < tileSet->Data.Sources.size(); ++i)
            {
                const AssetHandle handle = tileSet->Data.Sources[i].Texture;
                const Texture2D* texture = handle != 0 ? AssetManager::FindLoadedAsset<Texture2D>(handle) : nullptr;
                if (handle != 0 && !texture)
                    missingAssets.push_back(handle);
                const std::pair<const Texture2D*, int32_t> now(texture, texture ? static_cast<int32_t>(texture->GetFullWidth()) : 0);
                texturesChanged |= drawing.Textures[i] != now;
                drawing.Textures[i] = now;
            }
            if (texturesChanged)
            {
                for (uint32_t i = 0; i < drawing.Definitions.size(); ++i)
                    drawing.FillDefinition(tileSet->Data, unitsPerPixel, i);
            }

            // Only chunks whose cells changed are made again.
            if (drawing.DataVersion != data.GetVersion())
            {
                drawing.DataVersion = data.GetVersion();
                for (auto it = drawing.Chunks.begin(); it != drawing.Chunks.end();)
                {
                    if (data.GetChunks().contains(it->first))
                    {
                        ++it;
                        continue;
                    }
                    m_renderer2D->DestroyTileBatch(it->second.Batch);
                    it = drawing.Chunks.erase(it);
                    drawing.RangesValid = false;
                }
                std::vector<Tile2DInstance> instances;
                for (const auto& [key, chunk] : data.GetChunks())
                    if (const auto it = drawing.Chunks.find(key); it == drawing.Chunks.end() || it->second.Version != chunk.Version)
                        drawing.BuildChunk(chunk, key, tileSet->Data, grid, unitsPerPixel, instances);
            }
            if (drawing.Chunks.empty())
                continue;
            drawing.Animate(tileSet->Data, m_TileAnimationTime);

            const auto* repeat = m_Registry.try_get<Repeat2DComponent>(entity);
            const glm::ivec2 firstCopy = repeat ? repeat->First : glm::ivec2(0), lastCopy = repeat ? repeat->Last : glm::ivec2(0);
            thread_local std::vector<glm::ivec2> visible;
            for (int32_t copyY = firstCopy.y; copyY <= lastCopy.y; ++copyY)
                for (int32_t copyX = firstCopy.x; copyX <= lastCopy.x; ++copyX)
                {
                    glm::dmat4 world = transform.WorldMatrix;
                    if (repeat)
                        world[3] += glm::dvec4(repeat->Step * glm::dvec2(copyX, copyY), 0.0, 0.0);
                    const glm::mat4 placed = m_renderer->ToRenderSpace(world);

                    if (drawing.HasOccluders && m_renderer2D->NeedsOccluders())
                        for (auto& [key, chunk] : drawing.Chunks)
                        {
                            if (const uint64_t version = NeighborhoodVersion(data, key); chunk.OccluderVersion != version)
                            {
                                chunk.Occluders = BuildTileOccluders(data, tileSet->Data, grid, key);
                                chunk.OccluderVersion = version;
                            }
                            if (!chunk.Occluders.empty())
                                m_renderer2D->AddOccluder(placed, chunk.Occluders);
                        }

                    visible.clear();
                    for (const auto& [key, chunk] : drawing.Chunks)
                        if (m_renderer2D->IsVisible(placed, chunk.Min, chunk.Max))
                            visible.push_back(key);
                    if (visible.empty())
                        continue;
                    if (!drawing.RangesValid || visible != drawing.Visible)
                    {
                        drawing.Visible = visible;
                        drawing.BuildRanges(grid);
                    }

                    Tile2DDraw draw;
                    draw.Transform = placed;
                    draw.Color = tilemap.Color;
                    draw.Filter = tilemap.Filter;
                    draw.Blend = SpriteBlend::Alpha;
                    draw.SortingLayer = tilemap.SortingLayer;
                    draw.SortByY = tilemap.YSort;
                    draw.EntityID = static_cast<int>(entity);
                    draw.Definitions = drawing.Definitions;
                    for (const TileDrawing::Group& group : drawing.Groups)
                    {
                        draw.OrderInLayer = tilemap.OrderInLayer + group.Order;
                        draw.SortY = tilemap.YSort ? placed[1][1] * group.Y + placed[3][1] : 0.0f;
                        draw.Ranges = std::span<const Tile2DRange>(drawing.Ranges).subspan(group.First, group.Count);
                        m_renderer2D->DrawTiles(draw);
                    }
                }
        }
    }

    // Play / Simulate, main thread, before the 2D world steps: makes or renews the colliders of maps whose cells changed.
    void Scene::UpdateTilemapColliders()
    {
        Physics2DWorld* physics = GetPhysics2D();
        if (!physics)
            return;
        NOX_PROFILE_SCOPE("Tilemap Colliders");
        auto view = m_Registry.view<TransformComponent, TilemapComponent>(entt::exclude<InactiveInHierarchyComponent>);
        for (auto entity : view)
        {
            auto& tilemap = view.get<TilemapComponent>(entity);
            if (!tilemap.Data || (!tilemap.Data->Colliders.Cache && (!tilemap.Collision || tilemap.TileSet == 0)))
                continue;
            // (loaded here and now: a level must not start without its ground)
            const TileSetAsset* tileSet = nullptr;
            if (tilemap.Collision && tilemap.TileSet != 0)
            {
                tileSet = AssetManager::FindLoadedAsset<TileSetAsset>(tilemap.TileSet);
                if (!tileSet)
                    tileSet = AssetManager::GetAsset<TileSetAsset>(tilemap.TileSet).get();
            }
            if (!tilemap.Data->Colliders.Cache)
                tilemap.Data->Colliders.Cache = std::make_unique<TileColliders>();
            auto& colliders = static_cast<TileColliders&>(*tilemap.Data->Colliders.Cache);
            if (!tileSet)
            {
                colliders.Clear(); // Collision was switched off
                continue;
            }

            const TilemapData& data = *tilemap.Data;
            const TileGrid grid(tileSet->Data, tilemap.CellSize, tilemap.PixelsPerUnit);
            const MadeFor madeFor{ tileSet, tileSet->Version, grid.CellSize };
            glm::dvec3 translation;
            glm::vec3 rotation, scale(1.0f);
            const auto* world = m_Registry.try_get<WorldTransformComponent>(entity);
            Math::DecomposeTransform(world ? world->WorldMatrix : glm::dmat4(view.get<TransformComponent>(entity).GetTransform()), translation, rotation, scale);
            const bool sameBody = b2Body_IsValid(tilemap.RuntimeBody) && B2_ID_EQUALS(tilemap.RuntimeBody, colliders.Body);
            if (!sameBody || !(colliders.For == madeFor) || glm::any(glm::greaterThan(glm::abs(colliders.Scale - glm::vec2(scale)), glm::vec2(1e-4f)))
                || colliders.Layer != tilemap.CollisionLayer || colliders.Mask != tilemap.CollisionMask)
            {
                if (sameBody)
                    colliders.Clear();
                colliders.Chunks.clear(); // (another body: its shapes went with the old one)
                if (!b2Body_IsValid(tilemap.RuntimeBody))
                    tilemap.RuntimeBody = physics->CreateGeometryBody(entity);
                colliders.Body = tilemap.RuntimeBody;
                colliders.For = madeFor;
                colliders.Scale = glm::vec2(scale);
                colliders.Layer = tilemap.CollisionLayer;
                colliders.Mask = tilemap.CollisionMask;
                colliders.DataVersion = 0;
            }
            if (colliders.DataVersion == data.GetVersion() || !b2Body_IsValid(colliders.Body))
                continue;
            colliders.DataVersion = data.GetVersion();

            // The chunks whose cells changed, and those around them when it was near the border: joined edges reach over it.
            std::unordered_set<glm::ivec2, CoordHash> renew;
            const auto changed = [&](glm::ivec2 key)
            {
                for (int32_t y = -1; y <= 1; ++y)
                    for (int32_t x = -1; x <= 1; ++x)
                        if (data.GetChunks().contains(key + glm::ivec2(x, y)))
                            renew.insert(key + glm::ivec2(x, y));
            };
            for (auto it = colliders.Chunks.begin(); it != colliders.Chunks.end();)
            {
                if (data.GetChunks().contains(it->first))
                {
                    ++it;
                    continue;
                }
                changed(it->first);
                TileColliders::Remove(it->second);
                it = colliders.Chunks.erase(it);
            }
            struct Job
            {
                glm::ivec2 Key{ 0 };
                TileCollisionMesh Mesh;
            };
            std::vector<Job> jobs;
            for (const auto& [key, chunk] : data.GetChunks())
            {
                const auto it = colliders.Chunks.find(key);
                if (it != colliders.Chunks.end() && it->second.Version == chunk.Version)
                    continue;
                if (it != colliders.Chunks.end() && it->second.Border == BorderHash(chunk))
                    renew.insert(key);
                else
                    changed(key);
            }
            jobs.reserve(renew.size());
            for (const glm::ivec2& key : renew)
                jobs.push_back({ key, {} });
            NoxTasks::JobSystem::Get().Dispatch("Tile Colliders", static_cast<uint32_t>(jobs.size()), 4,
                                                [&](uint32_t i) { jobs[i].Mesh = BuildTileCollision(data, tileSet->Data, grid, jobs[i].Key); });
            for (Job& job : jobs)
            {
                TileColliders::Chunk& chunk = colliders.Chunks[job.Key];
                TileColliders::Remove(chunk);
                const TilemapData::Chunk& cells = data.GetChunks().at(job.Key);
                chunk.Version = cells.Version;
                chunk.Border = BorderHash(cells);
                AddShapes(*physics, entity, tilemap, job.Mesh, colliders.Scale, chunk);
            }
        }
    }
}
