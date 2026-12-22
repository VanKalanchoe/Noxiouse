using System.Text;

namespace Nox;

// The native side: NoxCore/Scripting/DotNet/ScriptBindingsTilemap.cpp (RegisterTilemaps).
internal static unsafe class InternalCallsTilemap
{
#pragma warning disable CS0649 // Assigned by Coral when the assembly is loaded.
    private static delegate*<ulong, TileCell*, int, void> Tilemap_SetCells;
    private static delegate*<ulong, int, int, TileCell*, void> Tilemap_GetCell;
    private static delegate*<ulong, int, int, int, int, int, int, int, void> Tilemap_Fill;
    private static delegate*<ulong, int, int, int, int, int*, int, void> Tilemap_SetRegion;
    private static delegate*<ulong, int, int, int, int, int*, void> Tilemap_GetRegion;
    private static delegate*<ulong, void> Tilemap_Clear;
    private static delegate*<ulong, InternalCalls.NativeString, Vector2Int*, int, uint, uint> Tilemap_SetTerrain;
    private static delegate*<ulong, InternalCalls.NativeString, int, int, int, int, uint> Tilemap_SetTerrainRect;
    private static delegate*<ulong, int, int, byte*, int, int> Tilemap_GetTerrain;
    private static delegate*<ulong, int, int, InternalCalls.NativeString, byte*, int, int> Tilemap_GetTileData;
    private static delegate*<ulong, InternalCalls.NativeString, InternalCalls.NativeString, Vector2Int*, int, int> Tilemap_FindCells;
    private static delegate*<ulong, double, double, Vector2Int*, void> Tilemap_WorldToCell;
    private static delegate*<ulong, int, int, Vector2*, void> Tilemap_CellToWorld;
    private static delegate*<ulong, Vector2Int*, Vector2Int*, uint> Tilemap_GetUsedRect;
    private static delegate*<ulong, int, int, Vector2Int*, int, int> Tilemap_GetNeighbors;
    private static delegate*<ulong, byte*, int, int> Tilemap_Save;
    private static delegate*<ulong, byte*, int, uint> Tilemap_Load;
    private static delegate*<ulong, InternalCalls.NativeString, uint> Tilemap_SetTileSet;
    private static delegate*<ulong, Color*, void> Tilemap_GetColor;
    private static delegate*<ulong, Color*, void> Tilemap_SetColor;
    private static delegate*<ulong, Vector2*, void> Tilemap_GetCellSize;
    private static delegate*<ulong, Vector2*, void> Tilemap_SetCellSize;
    private static delegate*<ulong, int, long> Tilemap_GetProperty;
    private static delegate*<ulong, int, long, void> Tilemap_SetProperty;
#pragma warning restore CS0649

    internal static void SetCells(ulong entityID, ReadOnlySpan<TileCell> cells)
    {
        fixed (TileCell* data = cells)
            Tilemap_SetCells(entityID, data, cells.Length);
    }

    internal static TileCell GetCell(ulong entityID, int x, int y)
    {
        TileCell cell;
        Tilemap_GetCell(entityID, x, y, &cell);
        return cell;
    }

    internal static void Fill(ulong entityID, int x, int y, int width, int height, int tile, int source, TileFlags flags) =>
        Tilemap_Fill(entityID, x, y, width, height, tile, source, (int)flags);

    internal static void SetRegion(ulong entityID, int x, int y, int width, int height, ReadOnlySpan<int> tiles, int source)
    {
        fixed (int* data = tiles)
            Tilemap_SetRegion(entityID, x, y, width, height, data, source);
    }

    internal static void GetRegion(ulong entityID, int x, int y, int width, int height, Span<int> tiles)
    {
        fixed (int* data = tiles)
            Tilemap_GetRegion(entityID, x, y, width, height, data);
    }

    internal static void Clear(ulong entityID) => Tilemap_Clear(entityID);

    internal static bool SetTerrain(ulong entityID, string terrain, ReadOnlySpan<Vector2Int> cells, bool asPath)
    {
        using InternalCalls.NativeString name = new(terrain);
        fixed (Vector2Int* data = cells)
            return Tilemap_SetTerrain(entityID, name, data, cells.Length, asPath ? 1u : 0u) != 0;
    }

    internal static bool SetTerrainRect(ulong entityID, string terrain, int x, int y, int width, int height)
    {
        using InternalCalls.NativeString name = new(terrain);
        return Tilemap_SetTerrainRect(entityID, name, x, y, width, height) != 0;
    }

    internal static string GetTerrain(ulong entityID, int x, int y)
    {
        Span<byte> text = stackalloc byte[256];
        int size;
        fixed (byte* data = text)
            size = Tilemap_GetTerrain(entityID, x, y, data, text.Length);
        if (size <= text.Length)
            return size <= 0 ? string.Empty : Encoding.UTF8.GetString(text[..size]);
        byte[] longer = new byte[size];
        fixed (byte* data = longer)
            Tilemap_GetTerrain(entityID, x, y, data, longer.Length);
        return Encoding.UTF8.GetString(longer);
    }

    internal static string GetTileData(ulong entityID, int x, int y, string key)
    {
        using InternalCalls.NativeString name = new(key);
        Span<byte> text = stackalloc byte[256];
        int size;
        fixed (byte* data = text)
            size = Tilemap_GetTileData(entityID, x, y, name, data, text.Length);
        if (size <= text.Length)
            return size <= 0 ? string.Empty : Encoding.UTF8.GetString(text[..size]);
        byte[] longer = new byte[size];
        fixed (byte* data = longer)
            Tilemap_GetTileData(entityID, x, y, name, data, longer.Length);
        return Encoding.UTF8.GetString(longer);
    }

    internal static Vector2Int[] FindCells(ulong entityID, string key, string value)
    {
        using InternalCalls.NativeString nativeKey = new(key);
        using InternalCalls.NativeString nativeValue = new(value);
        int count = Tilemap_FindCells(entityID, nativeKey, nativeValue, null, 0);
        if (count <= 0)
            return [];
        Vector2Int[] cells = new Vector2Int[count];
        fixed (Vector2Int* data = cells)
            Tilemap_FindCells(entityID, nativeKey, nativeValue, data, count);
        return cells;
    }

    internal static Vector2Int WorldToCell(ulong entityID, double x, double y)
    {
        Vector2Int cell;
        Tilemap_WorldToCell(entityID, x, y, &cell);
        return cell;
    }

    internal static Vector2 CellToWorld(ulong entityID, int x, int y)
    {
        Vector2 world;
        Tilemap_CellToWorld(entityID, x, y, &world);
        return world;
    }

    internal static bool GetUsedRect(ulong entityID, out Vector2Int min, out Vector2Int max)
    {
        fixed (Vector2Int* low = &min, high = &max)
            return Tilemap_GetUsedRect(entityID, low, high) != 0;
    }

    internal static Vector2Int[] GetNeighbors(ulong entityID, int x, int y)
    {
        Vector2Int* cells = stackalloc Vector2Int[8];
        int count = Tilemap_GetNeighbors(entityID, x, y, cells, 8);
        return new ReadOnlySpan<Vector2Int>(cells, Math.Min(count, 8)).ToArray();
    }

    internal static string Save(ulong entityID)
    {
        int size = Tilemap_Save(entityID, null, 0);
        if (size <= 0)
            return string.Empty;
        byte[] text = new byte[size];
        fixed (byte* data = text)
            Tilemap_Save(entityID, data, size);
        return Encoding.UTF8.GetString(text);
    }

    internal static bool Load(ulong entityID, string cells)
    {
        byte[] text = Encoding.UTF8.GetBytes(cells);
        fixed (byte* data = text)
            return Tilemap_Load(entityID, data, text.Length) != 0;
    }

    internal static bool SetTileSet(ulong entityID, string assetPath)
    {
        using InternalCalls.NativeString path = new(assetPath);
        return Tilemap_SetTileSet(entityID, path) != 0;
    }

    internal static Color GetColor(ulong entityID)
    {
        Color color;
        Tilemap_GetColor(entityID, &color);
        return color;
    }

    internal static void SetColor(ulong entityID, Color color) => Tilemap_SetColor(entityID, &color);

    internal static Vector2 GetCellSize(ulong entityID)
    {
        Vector2 size;
        Tilemap_GetCellSize(entityID, &size);
        return size;
    }

    internal static void SetCellSize(ulong entityID, Vector2 size) => Tilemap_SetCellSize(entityID, &size);

    internal static long GetProperty(ulong entityID, int property) => Tilemap_GetProperty(entityID, property);

    internal static void SetProperty(ulong entityID, int property, long value) => Tilemap_SetProperty(entityID, property, value);
}
