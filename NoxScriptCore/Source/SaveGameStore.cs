using System.Collections.Concurrent;
using System.Collections.Generic;
using System.IO;
using System.Text.Json;

namespace Nox;

/// <summary>Information about one save slot, read from its file's header (<see cref="SaveGame.GetSlots"/>).</summary>
public readonly record struct SaveSlotInfo(string Name, DateTime SavedAtUtc, string GameVersion, string DataType, long SizeBytes);

/// <summary>
/// The files behind <see cref="SaveGame"/>, in one folder (plain .NET, no engine calls: safe on a job thread). A slot is
/// <c>&lt;folder&gt;/&lt;slot&gt;.sav</c>, JSON:
/// <code>{ "Format": 1, "Type": "MyGame.SaveData", "GameVersion": "1.0.0", "SavedAt": "2026-12-11T10:00:00Z", "Data": { ... } }</code>
/// Written to a temporary file first and swapped in, the previous save kept as <c>&lt;slot&gt;.sav.bak</c>: a crash or a full disk
/// mid-save never loses the last good save, and a save that does not read falls back to the backup.
/// </summary>
internal sealed class SaveGameStore
{
    internal const int FormatVersion = 1;
    private const string Extension = ".sav";

    private static readonly ConcurrentDictionary<string, object> s_SlotLocks = new(System.StringComparer.OrdinalIgnoreCase);

    internal SaveGameStore(string folder, string gameVersion)
    {
        Folder = folder;
        GameVersion = gameVersion;
    }

    internal string Folder { get; }
    internal string GameVersion { get; }

    /// <summary>The last failure's text (empty after a success).</summary>
    internal string LastError { get; private set; } = string.Empty;

    // Fresh options each time: System.Text.Json caches what it learns about a type in the options object, and a static one would keep
    // the game's types (and so its unloadable script assembly) alive across hot reloads. Public fields count (save classes are often
    // plain fields), as do public properties.
    private static JsonSerializerOptions Options() => new() { IncludeFields = true, WriteIndented = true };

    /// <summary>
    /// 1 to 64 letters, digits, spaces, '-', '_' or '.'; not starting or ending with a space or '.'; not a name Windows reserves
    /// (CON, NUL, COM1, ...). The same rules on every platform, so a save copied between machines keeps working.
    /// </summary>
    internal static bool IsValidSlotName(string? slot)
    {
        if (string.IsNullOrEmpty(slot) || slot.Length > 64 || slot[0] == ' ' || slot[0] == '.' || slot[^1] == ' ' || slot[^1] == '.')
            return false;
        foreach (char c in slot)
            if (!(char.IsAsciiLetterOrDigit(c) || c == ' ' || c == '-' || c == '_' || c == '.'))
                return false;
        string stem = slot.Split('.')[0].ToUpperInvariant();
        if (stem is "CON" or "PRN" or "AUX" or "NUL")
            return false;
        if (stem.Length == 4 && (stem.StartsWith("COM") || stem.StartsWith("LPT")) && stem[3] >= '1' && stem[3] <= '9')
            return false;
        return true;
    }

    internal string PathOf(string slot) => Path.Combine(Folder, slot + Extension);

    /// <summary>The bytes a save of <paramref name="data"/> writes (serialized now: the snapshot an asynchronous save writes later).</summary>
    internal byte[] Serialize<T>(T data)
    {
        using var stream = new MemoryStream();
        using (var writer = new Utf8JsonWriter(stream, new JsonWriterOptions { Indented = true }))
        {
            writer.WriteStartObject();
            writer.WriteNumber("Format", FormatVersion);
            writer.WriteString("Type", typeof(T).FullName ?? typeof(T).Name);
            writer.WriteString("GameVersion", GameVersion);
            writer.WriteString("SavedAt", DateTime.UtcNow.ToString("yyyy-MM-ddTHH:mm:ss.fffZ", System.Globalization.CultureInfo.InvariantCulture));
            writer.WritePropertyName("Data");
            JsonSerializer.Serialize(writer, data, Options());
            writer.WriteEndObject();
        }
        return stream.ToArray();
    }

    internal bool Write(string slot, byte[] bytes)
    {
        if (!IsValidSlotName(slot))
            return Fail($"'{slot}' is not a valid slot name (1-64 letters, digits, spaces, - _ .)");
        string path = PathOf(slot);
        lock (s_SlotLocks.GetOrAdd(path, _ => new object()))
        {
            try
            {
                Directory.CreateDirectory(Folder);
                string temporary = path + ".tmp";
                using (var file = new FileStream(temporary, FileMode.Create, FileAccess.Write, FileShare.None))
                {
                    file.Write(bytes, 0, bytes.Length);
                    file.Flush(flushToDisk: true);
                }
                if (File.Exists(path))
                    File.Replace(temporary, path, path + ".bak", ignoreMetadataErrors: true); // (the old save becomes the backup)
                else
                    File.Move(temporary, path);
            }
            catch (System.Exception exception)
            {
                return Fail($"slot '{slot}' could not be written: {exception.Message}");
            }
        }
        LastError = string.Empty;
        return true;
    }

    internal bool Save<T>(string slot, T data)
    {
        byte[] bytes;
        try
        {
            bytes = Serialize(data);
        }
        catch (System.Exception exception)
        {
            return Fail($"{typeof(T).Name} could not be serialized for slot '{slot}': {exception.Message}");
        }
        return Write(slot, bytes);
    }

    internal bool TryLoad<T>(string slot, out T? data)
    {
        data = default;
        if (!IsValidSlotName(slot))
            return Fail($"'{slot}' is not a valid slot name");
        string path = PathOf(slot);
        lock (s_SlotLocks.GetOrAdd(path, _ => new object()))
        {
            if (!File.Exists(path) && !File.Exists(path + ".bak"))
                return Fail($"slot '{slot}' has no save");
            string mainError = "missing";
            if (File.Exists(path))
            {
                if (TryRead(path, out data, out mainError))
                {
                    LastError = string.Empty;
                    return true;
                }
            }
            if (File.Exists(path + ".bak") && TryRead(path + ".bak", out data, out string backupError))
            {
                LastError = $"slot '{slot}' did not read ({mainError}); its previous save (.bak) was loaded";
                return true;
            }
            return Fail($"slot '{slot}' could not be read: {mainError}");
        }
    }

    private static bool TryRead<T>(string path, out T? data, out string error)
    {
        data = default;
        try
        {
            using JsonDocument document = JsonDocument.Parse(File.ReadAllBytes(path));
            JsonElement root = document.RootElement;
            if (root.ValueKind != JsonValueKind.Object || !root.TryGetProperty("Format", out JsonElement format) || !root.TryGetProperty("Data", out JsonElement body))
            {
                error = "not a save file";
                return false;
            }
            if (format.GetInt32() > FormatVersion)
            {
                error = $"made by a newer version of the engine (format {format.GetInt32()})";
                return false;
            }
            data = body.Deserialize<T>(Options());
            error = string.Empty;
            return true;
        }
        catch (System.Exception exception)
        {
            error = exception.Message;
            return false;
        }
    }

    internal bool Exists(string slot) => IsValidSlotName(slot) && File.Exists(PathOf(slot));

    internal bool Delete(string slot)
    {
        if (!IsValidSlotName(slot))
            return Fail($"'{slot}' is not a valid slot name");
        string path = PathOf(slot);
        lock (s_SlotLocks.GetOrAdd(path, _ => new object()))
        {
            try
            {
                bool had = File.Exists(path) || File.Exists(path + ".bak");
                File.Delete(path);
                File.Delete(path + ".bak");
                LastError = string.Empty;
                return had;
            }
            catch (System.Exception exception)
            {
                return Fail($"slot '{slot}' could not be deleted: {exception.Message}");
            }
        }
    }

    /// <summary>Every slot in the folder, the newest save first; files that do not read are listed with what can be told.</summary>
    internal SaveSlotInfo[] GetSlots()
    {
        var slots = new List<SaveSlotInfo>();
        if (!Directory.Exists(Folder))
            return slots.ToArray();
        foreach (string path in Directory.EnumerateFiles(Folder, "*" + Extension))
        {
            string name = Path.GetFileNameWithoutExtension(path);
            if (!IsValidSlotName(name))
                continue;
            var info = new FileInfo(path);
            DateTime savedAt = info.LastWriteTimeUtc;
            string version = string.Empty, type = string.Empty;
            try
            {
                using JsonDocument document = JsonDocument.Parse(File.ReadAllBytes(path));
                JsonElement root = document.RootElement;
                if (root.TryGetProperty("SavedAt", out JsonElement saved) && saved.TryGetDateTime(out DateTime parsed))
                    savedAt = parsed.ToUniversalTime();
                if (root.TryGetProperty("GameVersion", out JsonElement gameVersion))
                    version = gameVersion.GetString() ?? string.Empty;
                if (root.TryGetProperty("Type", out JsonElement dataType))
                    type = dataType.GetString() ?? string.Empty;
            }
            catch (System.Exception)
            {
                // (listed by its file's time: TryLoad tells what is wrong with it)
            }
            slots.Add(new SaveSlotInfo(name, savedAt, version, type, info.Length));
        }
        slots.Sort((a, b) => b.SavedAtUtc.CompareTo(a.SavedAtUtc));
        return slots.ToArray();
    }

    private bool Fail(string message)
    {
        LastError = message;
        return false;
    }
}
