// Nox.ScriptCore's save games (SaveGameStore.cs, what C# SaveGame uses) on real files in a temporary folder: the round trip, the file's
// header, the backup kept by each save and used when a save does not read, slot names, a newer format, the slot list, deleting, a save
// class that changed since it was written, saves to one slot from several threads at once, and the snapshot an asynchronous save writes.
using System.Text;
using System.Text.Json;

namespace Nox.Tests;

public class SaveData
{
    public int Coins;
    public string Name = "";
    public Vector3 Position;          // the engine's own vector types (plain public fields)
    public Vector3d WorldPosition;
    public Vector2 Look;
    public List<string> Unlocked = new();
    public Dictionary<string, int> Inventory = new();
    public double PlayTime { get; set; }
}

public class SaveDataV1 { public int Coins; public int Removed; }
public class SaveDataV2 { public int Coins; public int Added = 5; }

public static partial class Program
{
    static int s_Checks, s_Failed;

    static void Check(bool ok, string what)
    {
        ++s_Checks;
        if (!ok) ++s_Failed;
        Console.WriteLine($"{(ok ? "ok  " : "FAIL")} {what}");
    }

    public static int Main()
    {
        string folder = Path.Combine(Path.GetTempPath(), "NoxSaveGameTest-" + Guid.NewGuid().ToString("N"));
        try
        {
            Run(folder);
            RunTweens();
            RunTimers();
            RunMaths();
        }
        finally
        {
            try { Directory.Delete(folder, true); } catch { }
        }
        Console.WriteLine($"{s_Checks} checks, {s_Failed} failed");
        return s_Failed == 0 ? 0 : 1;
    }

    static void Run(string folder)
    {
        var store = new SaveGameStore(folder, "1.2.0-beta");
        var data = new SaveData { Coins = 42, Name = "Rail Yard Über", Position = new Vector3(1.5f, -2, 3), PlayTime = 3600.25 };
        data.Unlocked.AddRange(new[] { "Conveyor", "Steam Engine" });
        data.Inventory["Coal"] = 12;
        data.WorldPosition = new Vector3d(123456789.125, -0.5, 1e-3);
        data.Look = new Vector2(0.25f, -1);

        // Round trip.
        Check(store.Save("Slot 1", data) && store.LastError == "", "a save is written");
        Check(store.TryLoad("Slot 1", out SaveData? back) && back != null && back.Coins == 42 && back.Name == data.Name &&
              back.Position.X == 1.5f && back.Position.Y == -2 && back.Position.Z == 3 && back.Unlocked.SequenceEqual(data.Unlocked) &&
              back.Inventory["Coal"] == 12 && back.PlayTime == 3600.25 && back.WorldPosition.X == 123456789.125 && back.WorldPosition.Z == 1e-3 &&
              back.Look.X == 0.25f && back.Look.Y == -1, "it loads back: fields, a property, Vector2 / Vector3 / Vector3d, a list, a dictionary, non-ASCII text");

        // The header.
        using (JsonDocument document = JsonDocument.Parse(File.ReadAllBytes(Path.Combine(folder, "Slot 1.sav"))))
        {
            JsonElement root = document.RootElement;
            Check(root.GetProperty("Format").GetInt32() == 1 && root.GetProperty("Type").GetString() == "Nox.Tests.SaveData" &&
                  root.GetProperty("GameVersion").GetString() == "1.2.0-beta" && root.GetProperty("SavedAt").TryGetDateTime(out _) &&
                  root.GetProperty("Data").GetProperty("Coins").GetInt32() == 42, "the file: Format, Type, GameVersion, SavedAt, then Data");
        }

        // The backup.
        data.Coins = 43;
        store.Save("Slot 1", data);
        Check(File.Exists(Path.Combine(folder, "Slot 1.sav.bak")) && !File.Exists(Path.Combine(folder, "Slot 1.sav.tmp")),
              "a second save keeps the first as .bak (no .tmp left)");
        File.WriteAllText(Path.Combine(folder, "Slot 1.sav"), "{ \"Format\": 1, \"Data\": { \"Coins\": ");
        Check(store.TryLoad("Slot 1", out back) && back!.Coins == 42 && store.LastError.Contains(".bak"),
              $"a save that does not read falls back to the backup ({store.LastError})");

        // Missing and invalid slots.
        Check(!store.TryLoad("Nothing", out back) && back == null && store.LastError.Contains("no save"), "a slot with no save: false");
        foreach (string bad in new[] { "", "../x", "a/b", "a\\b", "CON", "nul.txt", "COM1", " x", "x ", "x.", ".x", new string('a', 65), "a:b", "a*b" })
            Check(!SaveGameStore.IsValidSlotName(bad) && !store.Save(bad, data), $"slot name '{bad}' refused");
        foreach (string good in new[] { "Slot 1", "auto-save_2", "Chapter.3", "COM10", "Console", new string('a', 64) })
            Check(SaveGameStore.IsValidSlotName(good), $"slot name '{good}' accepted");

        // A newer format.
        File.WriteAllText(Path.Combine(folder, "Future.sav"), "{ \"Format\": 2, \"Data\": { \"Coins\": 1 } }");
        Check(!store.TryLoad("Future", out back) && store.LastError.Contains("newer"), $"a newer format is refused ({store.LastError})");

        // The slot list, newest first.
        Thread.Sleep(20);
        store.Save("Latest", data);
        SaveSlotInfo[] slots = store.GetSlots();
        Check(slots.Length == 3 && slots[0].Name == "Latest" && slots[0].GameVersion == "1.2.0-beta" && slots[0].DataType == "Nox.Tests.SaveData" &&
              slots[0].SizeBytes > 0 && slots.Any(s => s.Name == "Slot 1") && slots.Any(s => s.Name == "Future"),
              $"GetSlots: {string.Join(", ", slots.Select(s => s.Name))}");

        // Delete.
        Check(store.Delete("Slot 1") && !store.Exists("Slot 1") && !File.Exists(Path.Combine(folder, "Slot 1.sav.bak")), "Delete removes the save and its backup");
        Check(!store.Delete("Slot 1"), "deleting again: false");

        // A class that changed.
        store.Save("Old", new SaveDataV1 { Coins = 7, Removed = 9 });
        Check(store.TryLoad("Old", out SaveDataV2? evolved) && evolved!.Coins == 7 && evolved.Added == 5,
              "a field added since keeps its initial value, one removed is ignored");

        // Several threads saving one slot.
        Parallel.For(0, 16, i => new SaveGameStore(folder, "1").Save("Busy", new SaveData { Coins = i }));
        Check(store.TryLoad("Busy", out back) && back!.Coins >= 0 && back.Coins < 16 && store.LastError == "" &&
              !File.Exists(Path.Combine(folder, "Busy.sav.tmp")), "16 threads saving one slot: a whole save, no .tmp left");

        // The snapshot of an asynchronous save.
        data.Coins = 100;
        byte[] snapshot = store.Serialize(data);
        data.Coins = 200;
        Task.Run(() => store.Write("Async", snapshot)).Wait();
        Check(store.TryLoad("Async", out back) && back!.Coins == 100, "an asynchronous save writes what the data held when it was serialized");
        Check(Encoding.UTF8.GetString(snapshot).Contains("\"Coins\": 100"), "the file is readable JSON");
    }
}
