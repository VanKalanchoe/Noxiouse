using System.Text;
using NativeString = Nox.InternalCalls.NativeString;

namespace Nox;

// ScriptBindings2D.cpp's calls. Most fields of the 2D components go through Component_GetValue / SetValue: the component, a field number
// (Property2D, the same list as in ScriptBindings2D.cpp) and up to four floats. False when the entity or the component is gone.
internal static unsafe class InternalCalls2D
{
#pragma warning disable CS0649 // Assigned by Coral when the assembly is loaded.
    private static delegate*<ulong, int, float*, uint> Component_GetValue;
    private static delegate*<ulong, int, float*, uint> Component_SetValue;
    private static delegate*<ulong, int, NativeString, uint> Component_SetText;
    private static delegate*<ulong, int, byte*, int, int> Component_GetText;
    private static delegate*<ulong, NativeString, uint, uint> AnimatedSprite_Play;
    private static delegate*<ulong, void> AnimatedSprite_Stop;
    private static delegate*<ulong, NativeString, uint> AnimatedSprite_HasAnimation;
    private static delegate*<ulong, int, Vector2*, int, uint> Component_SetPoints;
    private static delegate*<ulong, int, Vector2*, int, int> Component_GetPoints;
    private static delegate*<ulong, uint, void> Particles_Restart;
    private static delegate*<ulong, int, void> Particles_Emit;
    private static delegate*<ulong, ulong> Camera2D_GetTarget;
    private static delegate*<ulong, ulong, void> Camera2D_SetTarget;
    private static delegate*<ulong, void> Camera2D_Snap;
    private static delegate*<double, double, double, Vector2*, uint> Camera_WorldToScreen;
#pragma warning restore CS0649

    internal enum Property2D
    {
        SpriteColor = 0, SpriteFlip, SpriteFrame, SpritePivot, SpriteDrawSize, SpritePixelsPerUnit, SpriteOrder, SpriteFlashColor, SpriteRegion,
        SpriteFrames, SpriteTiling, SpriteDrawMode, SpriteFilter, SpriteBlend, SpriteUnlit, SpriteYSort, SpriteTextureSize,

        AnimatedPlaying = 100, AnimatedFrame, AnimatedSpeed, AnimatedFrameCount,

        CameraOffset = 200, CameraZoom, CameraSmoothing, CameraLimitMin, CameraLimitMax, CameraLimitEnabled, CameraTrauma, CameraEnabled,
        CameraDragMargin, CameraPixelSnap, CameraShakeSettings, CameraPosition, CameraViewSize,

        ParallaxScrollScale = 300, ParallaxAutoScroll, ParallaxRepeatSize, ParallaxScrollOffset,

        LightColor = 400, LightEnergy, LightRadius, LightEnabled, LightInnerRadius, LightFalloff, LightType, LightBlend, LightSpotAngle, LightShadows,

        EnvironmentAmbient = 500, EnvironmentAmbientEnergy, EnvironmentBackground, EnvironmentLighting, EnvironmentOverrideBackground, EnvironmentGravity,

        LineColor = 600, LineEndColor, LineWidth, LineEndWidth, LineClosed, LineOrder, LineBlend,

        ParticlesEmitting = 700, ParticlesAmount, ParticlesOneShot, ParticlesLifetime, ParticlesExplosiveness, ParticlesSpeedScale, ParticlesLocalSpace,
        ParticlesShape, ParticlesDirection, ParticlesSpeed, ParticlesGravity, ParticlesDamping, ParticlesSize, ParticlesStartColor, ParticlesEndColor,
        ParticlesOrder, ParticlesAlive, ParticlesFinished, ParticlesAngle, ParticlesSpin, ParticlesFrames, ParticlesBlend, ParticlesSeed, ParticlesUnlit,

        TextColor = 800, TextOutlineColor, TextOutlineThickness, TextAlign, TextSize, TextWrapWidth, TextOrder, TextKerning, TextLineSpacing, TextBackgroundColor,

        CircleColor = 900, CircleThickness, CircleFade, CircleOrder,

        OrthographicSize = 1000, CameraPrimary
    }

    internal enum Text2D
    {
        SpriteTexture = 0, AnimatedFrames, AnimatedAnimation, ParticlesTexture, LineTexture, TextString, TextFont
    }

    internal static float GetFloat(ulong entityID, Property2D property)
    {
        float* values = stackalloc float[4];
        Clear(values);
        Component_GetValue(entityID, (int)property, values);
        return values[0];
    }

    internal static bool GetBool(ulong entityID, Property2D property) => GetFloat(entityID, property) != 0.0f;
    internal static int GetInt(ulong entityID, Property2D property) => (int)GetFloat(entityID, property);

    internal static Vector2 GetVector(ulong entityID, Property2D property)
    {
        float* values = stackalloc float[4];
        Clear(values);
        Component_GetValue(entityID, (int)property, values);
        return new Vector2(values[0], values[1]);
    }

    internal static Color GetColor(ulong entityID, Property2D property)
    {
        float* values = stackalloc float[4];
        Clear(values);
        Component_GetValue(entityID, (int)property, values);
        return new Color(values[0], values[1], values[2], values[3]);
    }

    static void Clear(float* values) => values[0] = values[1] = values[2] = values[3] = 0.0f;

    internal static void Set(ulong entityID, Property2D property, float x, float y = 0.0f, float z = 0.0f, float w = 0.0f)
    {
        float* values = stackalloc float[4];
        values[0] = x;
        values[1] = y;
        values[2] = z;
        values[3] = w;
        Component_SetValue(entityID, (int)property, values);
    }

    internal static void Set(ulong entityID, Property2D property, bool value) => Set(entityID, property, value ? 1.0f : 0.0f);
    internal static void Set(ulong entityID, Property2D property, Vector2 value) => Set(entityID, property, value.X, value.Y);
    internal static void Set(ulong entityID, Property2D property, Color value) => Set(entityID, property, value.R, value.G, value.B, value.A);

    // One of a pair (Flip H / V, layer / order): the other keeps its value.
    internal static void SetFirst(ulong entityID, Property2D property, float value) => Set(entityID, property, value, GetVector(entityID, property).Y);
    internal static void SetSecond(ulong entityID, Property2D property, float value) => Set(entityID, property, GetVector(entityID, property).X, value);

    internal static bool SetText(ulong entityID, Text2D what, string value)
    {
        using NativeString native = new(value);
        return Component_SetText(entityID, (int)what, native) != 0;
    }

    internal static string GetText(ulong entityID, Text2D what)
    {
        byte* small = stackalloc byte[256];
        int length = Component_GetText(entityID, (int)what, small, 256);
        if (length <= 0)
            return string.Empty;
        if (length <= 256)
            return Encoding.UTF8.GetString(small, length);
        byte[] bytes = new byte[length];
        fixed (byte* buffer = bytes)
            length = Math.Min(Component_GetText(entityID, (int)what, buffer, bytes.Length), bytes.Length);
        return Encoding.UTF8.GetString(bytes, 0, length);
    }

    internal static bool PlayAnimation(ulong entityID, string animation, bool restart)
    {
        using NativeString native = new(animation);
        return AnimatedSprite_Play(entityID, native, restart ? 1u : 0u) != 0;
    }

    internal static void StopAnimation(ulong entityID) => AnimatedSprite_Stop(entityID);

    internal static bool HasAnimation(ulong entityID, string animation)
    {
        using NativeString native = new(animation);
        return AnimatedSprite_HasAnimation(entityID, native) != 0;
    }

    internal enum Points2D { Line = 0, Occluder }

    internal static void SetPoints(ulong entityID, Points2D what, ReadOnlySpan<Vector2> points)
    {
        fixed (Vector2* data = points)
            Component_SetPoints(entityID, (int)what, data, points.Length);
    }

    internal static Vector2[] GetPoints(ulong entityID, Points2D what)
    {
        int count = Component_GetPoints(entityID, (int)what, null, 0);
        if (count <= 0)
            return Array.Empty<Vector2>();
        var points = new Vector2[count];
        fixed (Vector2* data = points)
            Component_GetPoints(entityID, (int)what, data, count);
        return points;
    }

    internal static void RestartParticles(ulong entityID, bool clear) => Particles_Restart(entityID, clear ? 1u : 0u);
    internal static void EmitParticles(ulong entityID, int count) => Particles_Emit(entityID, count);

    internal static ulong GetCameraTarget(ulong entityID) => Camera2D_GetTarget(entityID);
    internal static void SetCameraTarget(ulong entityID, ulong target) => Camera2D_SetTarget(entityID, target);
    internal static void SnapCamera(ulong entityID) => Camera2D_Snap(entityID);

    internal static bool WorldToScreen(Vector3d world, out Vector2 screen)
    {
        Vector2 result;
        bool ok = Camera_WorldToScreen(world.X, world.Y, world.Z, &result) != 0;
        screen = ok ? result : default;
        return ok;
    }
}
