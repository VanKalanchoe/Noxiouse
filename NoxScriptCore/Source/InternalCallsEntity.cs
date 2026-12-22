using System.Text;
using NativeString = Nox.InternalCalls.NativeString;

namespace Nox;

// ScriptBindingsEntity.cpp's calls: components added and removed at run time, names, the hierarchy, scripts added to an entity.
internal static unsafe class InternalCallsEntity
{
#pragma warning disable CS0649 // Assigned by Coral when the assembly is loaded.
    private static delegate*<ulong, int, uint> Entity_AddComponent;
    private static delegate*<ulong, int, uint> Entity_RemoveComponent;
    private static delegate*<ulong, uint> Entity_Exists;
    private static delegate*<ulong, byte*, int, int> Entity_GetName;
    private static delegate*<ulong, NativeString, void> Entity_SetName;
    private static delegate*<ulong, ulong> Entity_GetParent;
    private static delegate*<ulong, ulong, uint, uint> Entity_SetParent;
    private static delegate*<ulong, int> Entity_GetChildCount;
    private static delegate*<ulong, int, ulong> Entity_GetChild;
    private static delegate*<ulong, NativeString, uint> Entity_AddScript;
    private static delegate*<NativeString, NativeString, double, double, double, ulong> Scene_CreateSprite;
    private static delegate*<NativeString, ulong> Scene_FindEntity;
#pragma warning restore CS0649

    internal static bool AddComponent(ulong entityID, ComponentType type) => Entity_AddComponent(entityID, (int)type) != 0;
    internal static bool RemoveComponent(ulong entityID, ComponentType type) => Entity_RemoveComponent(entityID, (int)type) != 0;
    internal static bool Exists(ulong entityID) => Entity_Exists(entityID) != 0;

    internal static string GetName(ulong entityID)
    {
        byte* small = stackalloc byte[256];
        int length = Entity_GetName(entityID, small, 256);
        if (length <= 0)
            return string.Empty;
        if (length <= 256)
            return Encoding.UTF8.GetString(small, length);
        byte[] bytes = new byte[length];
        fixed (byte* buffer = bytes)
            Entity_GetName(entityID, buffer, length);
        return Encoding.UTF8.GetString(bytes);
    }

    internal static void SetName(ulong entityID, string name)
    {
        using NativeString native = new(name);
        Entity_SetName(entityID, native);
    }

    internal static ulong GetParent(ulong entityID) => Entity_GetParent(entityID);
    internal static bool SetParent(ulong entityID, ulong parent, bool keepWorldTransform) =>
        Entity_SetParent(entityID, parent, keepWorldTransform ? 1u : 0u) != 0;
    internal static int GetChildCount(ulong entityID) => Entity_GetChildCount(entityID);
    internal static ulong GetChild(ulong entityID, int index) => Entity_GetChild(entityID, index);

    internal static bool AddScript(ulong entityID, string className)
    {
        using NativeString native = new(className);
        return Entity_AddScript(entityID, native) != 0;
    }

    internal static ulong FindEntity(string name)
    {
        using NativeString native = new(name);
        return Scene_FindEntity(native);
    }

    internal static ulong CreateSprite(string name, string texturePath, Vector3d position)
    {
        using NativeString nativeName = new(name);
        using NativeString nativePath = new(texturePath);
        return Scene_CreateSprite(nativeName, nativePath, position.X, position.Y, position.Z);
    }
}
