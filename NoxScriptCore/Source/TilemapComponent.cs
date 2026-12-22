using System.Runtime.InteropServices;

namespace Nox;

/// <summary>How a placed tile is turned: its picture is transposed first (mirrored at the diagonal from its top left), then flipped.</summary>
[Flags]
public enum TileFlags
{
    None = 0,
    FlipH = 1,
    FlipV = 2,
    Transpose = 4,
    /// <summary>A quarter turn clockwise.</summary>
    Rotate90 = Transpose | FlipH,
    Rotate180 = FlipH | FlipV,
    /// <summary>A quarter turn counter-clockwise.</summary>
    Rotate270 = Transpose | FlipV
}

/// <summary>A cell of a tilemap and what is in it. Tile -1: empty.</summary>
[StructLayout(LayoutKind.Sequential)]
public struct TileCell
{
    public int X;
    public int Y;
    /// <summary>The cell of the source's grid: 0 at the top left of the picture, counted to the right, then down.</summary>
    public int Tile;
    /// <summary>Which picture of the tile set (its Id).</summary>
    public int Source;
    public TileFlags Flags;

    public TileCell(int x, int y, int tile, int source = 0, TileFlags flags = TileFlags.None) =>
        (X, Y, Tile, Source, Flags) = (x, y, tile, source, flags);

    public readonly bool IsEmpty => Tile < 0;
}

/// <summary>
/// One layer of tiles (Godot's TileMapLayer). Cells are counted from the entity to the right and up and may be negative; there is no
/// size to set. Changes show in the same frame, and the colliders follow before the next physics step.
/// </summary>
public sealed class TilemapComponent : Component
{
    // ScriptBindingsTilemap.cpp's Property.
    private enum Property { SortingLayer, OrderInLayer, SortByY, Collision, CollisionLayer, CollisionMask }

    internal override ComponentType Type => ComponentType.Tilemap;

    /// <summary>Puts a tile into a cell; tile -1 empties it.</summary>
    public void SetCell(int x, int y, int tile, int source = 0, TileFlags flags = TileFlags.None)
    {
        TileCell cell = new(x, y, tile, source, flags);
        InternalCallsTilemap.SetCells(EntityID, new ReadOnlySpan<TileCell>(in cell));
    }

    public void SetCell(Vector2Int cell, int tile, int source = 0, TileFlags flags = TileFlags.None) => SetCell(cell.X, cell.Y, tile, source, flags);

    /// <summary>Many cells in one call: much faster than one by one.</summary>
    public void SetCells(ReadOnlySpan<TileCell> cells) => InternalCallsTilemap.SetCells(EntityID, cells);

    /// <summary>The tile in a cell, -1 when it is empty.</summary>
    public int GetCell(int x, int y) => InternalCallsTilemap.GetCell(EntityID, x, y).Tile;
    public int GetCell(Vector2Int cell) => GetCell(cell.X, cell.Y);
    /// <summary>The Id of the source the cell's tile is from, -1 when it is empty.</summary>
    public int GetCellSource(int x, int y) => InternalCallsTilemap.GetCell(EntityID, x, y).Source;
    public TileFlags GetCellFlags(int x, int y) => InternalCallsTilemap.GetCell(EntityID, x, y).Flags;
    public bool IsEmpty(int x, int y) => GetCell(x, y) < 0;

    public void EraseCell(int x, int y) => SetCell(x, y, -1);
    public void EraseCell(Vector2Int cell) => SetCell(cell.X, cell.Y, -1);
    public void Clear() => InternalCallsTilemap.Clear(EntityID);

    /// <summary>The same tile in a whole rectangle; tile -1 empties it.</summary>
    public void Fill(int x, int y, int width, int height, int tile, int source = 0) =>
        InternalCallsTilemap.Fill(EntityID, x, y, width, height, tile, source, TileFlags.None);

    /// <summary>
    /// A rectangle of different tiles in one call: width * height of them, row by row from the bottom one (y) up; -1 empties a cell.
    /// </summary>
    public void SetRegion(int x, int y, int width, int height, ReadOnlySpan<int> tiles, int source = 0)
    {
        if (width <= 0 || height <= 0)
            return;
        if (tiles.Length < (long)width * height)
            throw new ArgumentException($"{width} x {height} cells need {(long)width * height} tiles, there are {tiles.Length}", nameof(tiles));
        InternalCallsTilemap.SetRegion(EntityID, x, y, width, height, tiles, source);
    }

    /// <summary>The tiles of a rectangle, row by row from the bottom one (y) up; -1 for empty cells.</summary>
    public int[] GetRegion(int x, int y, int width, int height)
    {
        if (width <= 0 || height <= 0)
            return [];
        int[] tiles = new int[checked(width * height)];
        InternalCallsTilemap.GetRegion(EntityID, x, y, width, height, tiles);
        return tiles;
    }

    /// <summary>
    /// Gives a cell a terrain of the tile set: the picture is picked from what is around it, and the neighbours' pictures again.
    /// "" erases. False (and an error in the log) when the tile set has no such terrain.
    /// </summary>
    public bool SetTerrain(int x, int y, string terrain)
    {
        Vector2Int cell = new(x, y);
        return InternalCallsTilemap.SetTerrain(EntityID, terrain, new ReadOnlySpan<Vector2Int>(in cell), false);
    }

    public bool SetTerrain(Vector2Int cell, string terrain) => SetTerrain(cell.X, cell.Y, terrain);
    /// <summary>Many cells at once: every picture is picked one time, with all of them there.</summary>
    public bool SetTerrain(ReadOnlySpan<Vector2Int> cells, string terrain) => InternalCallsTilemap.SetTerrain(EntityID, terrain, cells, false);
    public bool SetTerrainRect(int x, int y, int width, int height, string terrain) =>
        InternalCallsTilemap.SetTerrainRect(EntityID, terrain, x, y, width, height);
    /// <summary>A road, pipe or fence: each cell joins the one before and after it only, not everything beside it.</summary>
    public bool SetTerrainPath(ReadOnlySpan<Vector2Int> path, string terrain) => InternalCallsTilemap.SetTerrain(EntityID, terrain, path, true);
    /// <summary>The name of the terrain of a cell's tile, "" when it has none.</summary>
    public string GetTerrain(int x, int y) => InternalCallsTilemap.GetTerrain(EntityID, x, y);
    public string GetTerrain(Vector2Int cell) => GetTerrain(cell.X, cell.Y);

    /// <summary>The custom data of a cell's tile (Tile Set editor), "" when there is none.</summary>
    public string GetTileData(int x, int y, string key) => InternalCallsTilemap.GetTileData(EntityID, x, y, key);
    public string GetTileData(Vector2Int cell, string key) => GetTileData(cell.X, cell.Y, key);

    /// <summary>Every cell with a tile, row by row from the bottom.</summary>
    public Vector2Int[] GetUsedCells() => InternalCallsTilemap.FindCells(EntityID, string.Empty, string.Empty);
    /// <summary>The cells whose tile has this custom data (with this value, when one is given): spawn points, doors, water.</summary>
    public Vector2Int[] FindCells(string key, string value = "") => key.Length == 0 ? [] : InternalCallsTilemap.FindCells(EntityID, key, value);

    /// <summary>The cell at a world position, whether there is a tile or not. Follows the entity's place, turn and scale.</summary>
    public Vector2Int WorldToCell(Vector2 world) => InternalCallsTilemap.WorldToCell(EntityID, world.X, world.Y);
    /// <summary>The world position of a cell's centre.</summary>
    public Vector2 CellToWorld(int x, int y) => InternalCallsTilemap.CellToWorld(EntityID, x, y);
    public Vector2 CellToWorld(Vector2Int cell) => CellToWorld(cell.X, cell.Y);
    /// <summary>The cells that share a side with one: 4, or 6 on hexagonal grids.</summary>
    public Vector2Int[] GetNeighbors(Vector2Int cell) => InternalCallsTilemap.GetNeighbors(EntityID, cell.X, cell.Y);

    /// <summary>The smallest rectangle with every tile, both corners included; false when the map is empty.</summary>
    public bool GetUsedRect(out Vector2Int min, out Vector2Int max) => InternalCallsTilemap.GetUsedRect(EntityID, out min, out max);

    /// <summary>All cells as text, for a saved game. "" when the map is empty.</summary>
    public string Save() => InternalCallsTilemap.Save(EntityID);
    /// <summary>Puts back what Save gave. False (the map stays as it is) when the text is not readable.</summary>
    public bool Load(string cells) => InternalCallsTilemap.Load(EntityID, cells);

    /// <summary>Another tile set, by its path under the assets ("Tiles/Farm.ntileset").</summary>
    public bool SetTileSet(string assetPath) => InternalCallsTilemap.SetTileSet(EntityID, assetPath);

    /// <summary>Multiplied with every tile.</summary>
    public Color Color
    {
        get => InternalCallsTilemap.GetColor(EntityID);
        set => InternalCallsTilemap.SetColor(EntityID, value);
    }

    /// <summary>World units; set to (0, 0) for the tile set's own size.</summary>
    public Vector2 CellSize
    {
        get => InternalCallsTilemap.GetCellSize(EntityID);
        set => InternalCallsTilemap.SetCellSize(EntityID, value);
    }

    public int SortingLayer
    {
        get => (int)InternalCallsTilemap.GetProperty(EntityID, (int)Property.SortingLayer);
        set => InternalCallsTilemap.SetProperty(EntityID, (int)Property.SortingLayer, value);
    }

    public int OrderInLayer
    {
        get => (int)InternalCallsTilemap.GetProperty(EntityID, (int)Property.OrderInLayer);
        set => InternalCallsTilemap.SetProperty(EntityID, (int)Property.OrderInLayer, value);
    }

    /// <summary>Each row is drawn in front of or behind the layer's sprites by its height on the screen.</summary>
    public bool SortByY
    {
        get => InternalCallsTilemap.GetProperty(EntityID, (int)Property.SortByY) != 0;
        set => InternalCallsTilemap.SetProperty(EntityID, (int)Property.SortByY, value ? 1 : 0);
    }

    /// <summary>Whether bodies collide with the tiles' shapes.</summary>
    public bool Collision
    {
        get => InternalCallsTilemap.GetProperty(EntityID, (int)Property.Collision) != 0;
        set => InternalCallsTilemap.SetProperty(EntityID, (int)Property.Collision, value ? 1 : 0);
    }

    public uint CollisionLayer
    {
        get => (uint)InternalCallsTilemap.GetProperty(EntityID, (int)Property.CollisionLayer);
        set => InternalCallsTilemap.SetProperty(EntityID, (int)Property.CollisionLayer, value);
    }

    public uint CollisionMask
    {
        get => (uint)InternalCallsTilemap.GetProperty(EntityID, (int)Property.CollisionMask);
        set => InternalCallsTilemap.SetProperty(EntityID, (int)Property.CollisionMask, value);
    }
}
