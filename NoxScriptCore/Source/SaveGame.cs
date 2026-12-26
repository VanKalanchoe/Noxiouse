namespace Nox;

/// <summary>
/// Save games (Unreal's SaveGameToSlot / LoadGameFromSlot): any class of yours -- its public fields and properties -- saved to a
/// named slot in the player's folder (<see cref="Game.PlayerDataFolder"/>/SaveGames; the editor's Play: &lt;Project&gt;/Saved/Player/SaveGames)
/// and loaded back.
/// <code>
/// public class SaveData { public int Coins; public Vector3d Position; public List&lt;string&gt; Unlocked = new(); }
///
/// SaveGame.Save("Slot1", new SaveData { Coins = m_Coins, Position = GetComponent&lt;TransformComponent&gt;().WorldPosition });
/// if (SaveGame.TryLoad("Slot1", out SaveData? data)) m_Coins = data!.Coins;
/// </code>
/// What goes in is yours to choose (Unreal's SaveGame object too): entities are not saved by themselves -- copy what the game needs
/// into the object (a position, an inventory, which doors are open) and apply it after loading. Fields the class gained since a save
/// keep their initial values; fields it lost are ignored. The previous save of a slot is kept as a backup and used when the save
/// does not read. A dedicated server saves like any game (its own folder).
/// </summary>
public static class SaveGame
{
    /// <summary>Why the last call on this thread failed (or what it fell back to); empty after a clean success.</summary>
    public static string LastError => t_LastError ?? string.Empty;

    [System.ThreadStatic]
    private static string? t_LastError;

    /// <summary>The folder the slots are in (made on the first save).</summary>
    public static string Folder => Path.Combine(Game.PlayerDataFolder, "SaveGames");

    /// <summary>1 to 64 letters, digits, spaces, '-', '_' or '.' (not starting or ending with a space or '.'; not CON, NUL, COM1 ...).</summary>
    public static bool IsValidSlotName(string slot) => SaveGameStore.IsValidSlotName(slot);

    /// <summary>Saves <paramref name="data"/> to <paramref name="slot"/> now (on this thread); false with <see cref="LastError"/>.</summary>
    public static bool Save<T>(string slot, T data)
    {
        SaveGameStore store = Store();
        bool saved = store.Save(slot, data);
        return Done(store, saved);
    }

    /// <summary>The slot's data, or null when it has none or it does not read (<see cref="LastError"/> says which).</summary>
    public static T? Load<T>(string slot) where T : class => TryLoad(slot, out T? data) ? data : null;

    public static bool TryLoad<T>(string slot, out T? data)
    {
        SaveGameStore store = Store();
        bool loaded = store.TryLoad(slot, out data);
        return Done(store, loaded);
    }

    public static bool Exists(string slot) => Store().Exists(slot);

    /// <summary>Deletes the slot and its backup; false when it had none.</summary>
    public static bool Delete(string slot)
    {
        SaveGameStore store = Store();
        bool deleted = store.Delete(slot);
        return Done(store, deleted);
    }

    /// <summary>Every slot, the newest first (for a load menu: name, when, which version of the game wrote it, size).</summary>
    public static SaveSlotInfo[] GetSlots() => Store().GetSlots();

    /// <summary>
    /// Saves without holding up the frame: <paramref name="data"/> is serialized now (what it holds at this moment is saved, even if the
    /// game changes it afterwards) and the file is written on a job. Check the handle in a later OnUpdate (<see cref="JobHandle{T}.TryGetResult"/>:
    /// true when saved); a failure is also written to the log.
    /// </summary>
    public static JobHandle<bool> SaveAsync<T>(string slot, T data)
    {
        SaveGameStore store = Store();
        byte[] bytes;
        try
        {
            bytes = store.Serialize(data);
        }
        catch (System.Exception exception)
        {
            t_LastError = $"{typeof(T).Name} could not be serialized for slot '{slot}': {exception.Message}";
            Log.Info("SaveGame: " + t_LastError);
            return Jobs.Run(() => false);
        }
        return Jobs.Run(() =>
        {
            bool saved = store.Write(slot, bytes);
            if (!saved)
                Log.Info("SaveGame: " + store.LastError);
            return saved;
        });
    }

    /// <summary>Loads on a job; the handle's result is the data, or null (the reason is written to the log).</summary>
    public static JobHandle<T?> LoadAsync<T>(string slot) where T : class
    {
        SaveGameStore store = Store();
        return Jobs.Run(() =>
        {
            bool loaded = store.TryLoad(slot, out T? data);
            if (store.LastError.Length > 0)
                Log.Info("SaveGame: " + store.LastError);
            return loaded ? data : null;
        });
    }

    // A store per call: its LastError is that call's (calls can run on jobs at the same time). The folder comes from the engine
    // here, on the calling thread, never from a job.
    private static SaveGameStore Store() => new(Folder, Game.Version);

    private static bool Done(SaveGameStore store, bool result)
    {
        t_LastError = store.LastError;
        return result;
    }
}
