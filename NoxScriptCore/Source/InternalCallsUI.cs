using System.Text;
using NativeString = Nox.InternalCalls.NativeString;

namespace Nox;

// ScriptBindingsUI.cpp's calls.
internal static unsafe class InternalCallsUI
{
#pragma warning disable CS0649 // Assigned by Coral when the assembly is loaded.
    private static delegate*<ulong, NativeString, NativeString, NativeString, uint> UI_SetProperty;
    private static delegate*<ulong, NativeString, NativeString, void> UI_SetItems;
    private static delegate*<ulong, float, float, byte*, int, int> UI_GetElementAt;
    private static delegate*<ulong, NativeString, float*, uint> UI_GetElementRect;
    private static delegate*<ulong, float> UI_GetScale;
    private static delegate*<ulong, float*, void> UI_GetEffect;
    private static delegate*<ulong, float*, void> UI_SetEffect;
    private static delegate*<void> Game_Quit;
    private static delegate*<uint> Game_GetQuitOnEscape;
    private static delegate*<uint, void> Game_SetQuitOnEscape;
#pragma warning restore CS0649

    internal static bool SetProperty(ulong entityID, string element, string property, string value)
    {
        using NativeString nativeElement = new(element);
        using NativeString nativeProperty = new(property);
        using NativeString nativeValue = new(value);
        return UI_SetProperty(entityID, nativeElement, nativeProperty, nativeValue) != 0;
    }

    internal static void SetItems(ulong entityID, string key, string rows)
    {
        using NativeString nativeKey = new(key);
        using NativeString nativeRows = new(rows);
        UI_SetItems(entityID, nativeKey, nativeRows);
    }

    internal static string GetElementAt(ulong entityID, float x, float y)
    {
        byte* buffer = stackalloc byte[256];
        int length = UI_GetElementAt(entityID, x, y, buffer, 256);
        return length <= 0 ? string.Empty : Encoding.UTF8.GetString(buffer, Math.Min(length, 256));
    }

    internal static bool GetElementRect(ulong entityID, string element, out Vector2 min, out Vector2 max)
    {
        using NativeString nativeElement = new(element);
        float* rect = stackalloc float[4];
        bool found = UI_GetElementRect(entityID, nativeElement, rect) != 0;
        min = new Vector2(rect[0], rect[1]);
        max = new Vector2(rect[2], rect[3]);
        return found;
    }

    internal static float GetScale(ulong entityID) => UI_GetScale(entityID);

    internal static UIScreenEffect GetEffect(ulong entityID)
    {
        float* v = stackalloc float[6] { 0, 0, 0, 0, 0, 0 };
        UI_GetEffect(entityID, v);
        return new UIScreenEffect(v[0], v[1], v[2], v[3], v[4], v[5]);
    }

    internal static void SetEffect(ulong entityID, UIScreenEffect effect)
    {
        float* v = stackalloc float[6] { effect.Curvature, effect.Glow, effect.ColorSplit, effect.Tear, effect.Scanlines, effect.Shade };
        UI_SetEffect(entityID, v);
    }

    internal static void Quit() => Game_Quit();
    internal static bool GetQuitOnEscape() => Game_GetQuitOnEscape() != 0;
    internal static void SetQuitOnEscape(bool quit) => Game_SetQuitOnEscape(quit ? 1u : 0u);
}
