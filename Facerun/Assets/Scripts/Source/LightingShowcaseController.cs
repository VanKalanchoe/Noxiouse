using Nox;

namespace Facerun;

/// <summary>
/// Switches between 6 Time-of-Day environment presets in LightingShowcase.nox during Play:
///   1: Noon Daylight
///   2: Golden Hour Sunset
///   3: Blue Hour Twilight
///   4: Starry Moonlit Night
///   5: Overcast Misty Morning (Height Fog)
///   6: HDRI Studio (Papermill)
/// Press L to toggle the local Point / Spot / Rect / Disc accent lights on/off.
/// </summary>
public sealed class LightingShowcaseController : EntityBehaviour
{
    [Expose] public Entity NoonSun;
    [Expose] public Entity NoonSky;

    [Expose] public Entity SunsetSun;
    [Expose] public Entity SunsetSky;

    [Expose] public Entity TwilightSun;
    [Expose] public Entity TwilightSky;

    [Expose] public Entity NightSun;
    [Expose] public Entity NightSky;

    [Expose] public Entity FogSun;
    [Expose] public Entity FogSky;

    [Expose] public Entity HdriSun;
    [Expose] public Entity HdriSky;

    [Expose] public Entity PointLight;
    [Expose] public Entity SpotLight;
    [Expose] public Entity RectLight;
    [Expose] public Entity DiscLight;

    private int m_ActivePreset = 1;
    private bool m_LocalLightsOn = true;
    private readonly bool[] m_WasKeyDown = new bool[7];

    private static readonly string[] s_PresetNames =
    [
        "1 - Noon Daylight",
        "2 - Golden Hour Sunset",
        "3 - Blue Hour Twilight",
        "4 - Starry Moonlit Night",
        "5 - Overcast Misty Morning (Height Fog)",
        "6 - HDRI Studio (Papermill)"
    ];

    protected override void OnCreate()
    {
        ApplyPreset(1);
        Log.Info("[LightingShowcase] Press 1-6 to switch Time-of-Day environments, L to toggle local lights.");
    }

    protected override void OnUpdate(float deltaTime)
    {
        for (int i = 0; i < 6; ++i)
        {
            KeyCode alpha = (KeyCode)((int)KeyCode.Alpha1 + i);
            KeyCode pad = (KeyCode)((int)KeyCode.Keypad1 + i);
            bool down = Input.IsKeyDown(alpha) || Input.IsKeyDown(pad);
            if (down && !m_WasKeyDown[i])
                ApplyPreset(i + 1);
            m_WasKeyDown[i] = down;
        }

        bool lDown = Input.IsKeyDown(KeyCode.L);
        if (lDown && !m_WasKeyDown[6])
        {
            m_LocalLightsOn = !m_LocalLightsOn;
            SetPairActive(PointLight, SpotLight, m_LocalLightsOn);
            SetPairActive(RectLight, DiscLight, m_LocalLightsOn);
            Log.Info($"[LightingShowcase] Local lights {(m_LocalLightsOn ? "ON" : "OFF")}");
        }
        m_WasKeyDown[6] = lDown;
    }

    private void ApplyPreset(int preset)
    {
        m_ActivePreset = preset;
        SetPairActive(NoonSun, NoonSky, preset == 1);
        SetPairActive(SunsetSun, SunsetSky, preset == 2);
        SetPairActive(TwilightSun, TwilightSky, preset == 3);
        SetPairActive(NightSun, NightSky, preset == 4);
        SetPairActive(FogSun, FogSky, preset == 5);
        SetPairActive(HdriSun, HdriSky, preset == 6);
        Log.Info($"[LightingShowcase] Environment: {s_PresetNames[preset - 1]}");
    }

    private static void SetPairActive(Entity a, Entity b, bool active)
    {
        if (a.IsValid) a.SetActive(active);
        if (b.IsValid) b.SetActive(active);
    }
}
