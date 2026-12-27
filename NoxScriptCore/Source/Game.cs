using System.Globalization;

namespace Nox;

/// <summary>The game's own details (Project Settings > Description) and the player's folder.</summary>
public static class Game
{
    /// <summary>The name players see (Project Settings > Description > Display Name; the project's name when empty).</summary>
    public static string DisplayName => InternalCalls.GetGameInfo(0);

    /// <summary>The game's version as typed in Project Settings ("1.2.0-beta").</summary>
    public static string Version => InternalCalls.GetGameInfo(1);

    public static string Company => InternalCalls.GetGameInfo(2);

    /// <summary>The project's name (its .nproj).</summary>
    public static string ProjectName => InternalCalls.GetGameInfo(3);

    public static string Copyright => InternalCalls.GetGameInfo(5);

    /// <summary>
    /// The folder for the player's own files -- settings, key bindings, save games: in a packaged game the OS's per-user folder
    /// (%APPDATA%/&lt;Company&gt;/&lt;Project&gt; on Windows, ~/.local/share/&lt;Company&gt;/&lt;Project&gt; on Linux); in the editor's
    /// Play &lt;Project&gt;/Saved/Player. Made when missing.
    /// </summary>
    public static string PlayerDataFolder => InternalCalls.GetGameInfo(4);

    /// <summary>Ends the game after this frame: NoxRuntime and a packaged game close, the editor's Play stops (the editor stays open).</summary>
    public static void Quit() => InternalCallsUI.Quit();

    /// <summary>
    /// On (the default): Esc quits the game (and stops the editor's Play). Set it to false in OnCreate for a game whose Esc opens a pause
    /// menu, and give the menu a button that calls <see cref="Quit"/>. On again when Play stops.
    /// </summary>
    public static bool QuitOnEscape
    {
        get => InternalCallsUI.GetQuitOnEscape();
        set => InternalCallsUI.SetQuitOnEscape(value);
    }
}

/// <summary>How the game's window is shown.</summary>
public enum WindowMode
{
    Windowed = 0,
    /// <summary>Covers the screen at the desktop's resolution (no mode change; alt-tab is instant).</summary>
    Borderless = 1,
    /// <summary>Exclusive full screen in the display's current mode.</summary>
    Fullscreen = 2,
}

/// <summary>A window size in pixels.</summary>
public readonly record struct Resolution(int Width, int Height)
{
    public override string ToString() => $"{Width} x {Height}";
}

/// <summary>
/// The player's settings (Unreal's GameUserSettings): what an options menu changes. Each property reads what is in effect -- the
/// player's choice, else the project's (Project Settings > Packaged Game) -- and setting it stores the player's choice. Then
/// <see cref="Apply"/> puts the window, v-sync and quality into effect and <see cref="Save"/> keeps everything for the next start
/// (Settings.yaml in <see cref="Game.PlayerDataFolder"/>). The game's own options (difficulty, field of view, subtitles) go in
/// <see cref="SetInt"/> / <see cref="SetFloat"/> / <see cref="SetBool"/> / <see cref="SetString"/>, saved with them.
/// In the editor's Play the window, v-sync and quality stay the editor's (they apply in NoxRuntime and the packaged game); the
/// volume and the game's values work everywhere.
/// </summary>
public static class GameSettings
{
    public static WindowMode WindowMode
    {
        get => (WindowMode)Read(true).WindowMode;
        set => Change(s => { s.WindowMode = (int)value; return s; });
    }

    /// <summary>The window's size when <see cref="WindowMode"/> is Windowed (Borderless and Fullscreen use the display's).</summary>
    public static Resolution Resolution
    {
        get
        {
            InternalCalls.ScriptPlayerSettings s = Read(true);
            return new Resolution((int)s.Width, (int)s.Height);
        }
        set => Change(s =>
        {
            s.Width = (uint)Math.Clamp(value.Width, 320, 16384);
            s.Height = (uint)Math.Clamp(value.Height, 240, 16384);
            return s;
        });
    }

    public static bool VSync
    {
        get => Read(true).VSync != 0;
        set => Change(s => { s.VSync = value ? 1 : 0; return s; });
    }

    /// <summary>A quality preset's name (<see cref="QualityLevels"/>: "Raster Low" ... "Ray Traced Ultra", or "Auto": the one this GPU should run).</summary>
    public static string Quality
    {
        get => InternalCalls.GetSettingsQuality(true);
        set => InternalCalls.SetSettingsQuality(value ?? string.Empty);
    }

    /// <summary>0..1, the Master bus (every sound). Takes effect at once, so a volume slider is heard while it moves.</summary>
    public static float MasterVolume
    {
        get => Read(true).MasterVolume;
        set
        {
            Change(s => { s.MasterVolume = Math.Clamp(value, 0.0f, 1.0f); return s; });
            InternalCalls.ApplySettings(true);
        }
    }

    /// <summary>The names <see cref="Quality"/> takes, in menu order ("Auto" first). The ray traced ones only where this game and this graphics card can.</summary>
    public static string[] QualityLevels => InternalCalls.GetQualityLevels();

    /// <summary>Whether this game and this graphics card can trace rays: the project has Ray Tracing on, and the card and its driver support it.</summary>
    public static bool SupportsRayTracing => Array.Exists(QualityLevels, level => level.StartsWith("Ray Traced", StringComparison.Ordinal));

    /// <summary>True while a ray traced quality picked in the running game is being prepared. The picture stays as it was and changes when it is
    /// ready: show a line such as "Preparing ray tracing" meanwhile.</summary>
    public static bool IsPreparingRayTracing => InternalCalls.IsPreparingRayTracing();

    /// <summary>The sizes the game's display can show (its full screen modes), largest first, for a resolution list.</summary>
    public static Resolution[] GetDisplayResolutions() => InternalCalls.GetDisplayResolutions();

    /// <summary>Puts the settings into effect: window mode and size, v-sync, quality (NoxRuntime / the packaged game), volume.</summary>
    public static void Apply() => InternalCalls.ApplySettings(false);

    /// <summary>Writes Settings.yaml; false when it could not (the log says why).</summary>
    public static bool Save() => InternalCalls.SaveSettings();

    /// <summary>Reads Settings.yaml again, dropping changes not saved (an options menu's Cancel); call <see cref="Apply"/> after.</summary>
    public static void Reload() => InternalCalls.ReloadSettings();

    /// <summary>Back to the project's for the window, v-sync, quality and volume; with <paramref name="gameValues"/> the game's values go too.</summary>
    public static void ResetToDefaults(bool gameValues = false) => InternalCalls.ResetSettings(gameValues);

    public static bool HasKey(string key) => InternalCalls.GetSettingsValue(key) != null;
    public static bool DeleteKey(string key) => InternalCalls.DeleteSettingsValue(key);
    /// <summary>The game's own keys, sorted.</summary>
    public static string[] GetKeys() => InternalCalls.GetSettingsKeys();

    public static string GetString(string key, string defaultValue = "") => InternalCalls.GetSettingsValue(key) ?? defaultValue;
    public static void SetString(string key, string value) => InternalCalls.SetSettingsValue(key, value ?? string.Empty);

    public static int GetInt(string key, int defaultValue = 0) =>
        int.TryParse(InternalCalls.GetSettingsValue(key), NumberStyles.Integer, CultureInfo.InvariantCulture, out int value) ? value : defaultValue;
    public static void SetInt(string key, int value) => SetString(key, value.ToString(CultureInfo.InvariantCulture));

    public static float GetFloat(string key, float defaultValue = 0.0f) =>
        float.TryParse(InternalCalls.GetSettingsValue(key), NumberStyles.Float, CultureInfo.InvariantCulture, out float value) ? value : defaultValue;
    public static void SetFloat(string key, float value) => SetString(key, value.ToString("R", CultureInfo.InvariantCulture));

    public static bool GetBool(string key, bool defaultValue = false) =>
        InternalCalls.GetSettingsValue(key) switch { "true" => true, "false" => false, _ => defaultValue };
    public static void SetBool(string key, bool value) => SetString(key, value ? "true" : "false");

    private static InternalCalls.ScriptPlayerSettings Read(bool resolved) => InternalCalls.GetPlayerSettings(resolved);

    // The player's own choices (unresolved), one field changed, written back.
    private static void Change(Func<InternalCalls.ScriptPlayerSettings, InternalCalls.ScriptPlayerSettings> edit) =>
        InternalCalls.SetPlayerSettings(edit(Read(false)));
}
