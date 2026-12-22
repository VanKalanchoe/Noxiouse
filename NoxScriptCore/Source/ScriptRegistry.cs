namespace Nox;

/// <summary>The scripts running on each entity (<see cref="Entity.GetScript{T}"/>); the engine tells it of every one made and destroyed.</summary>
internal static class ScriptRegistry
{
    static readonly Dictionary<ulong, List<EntityBehaviour>> s_Scripts = new();

    internal static void Add(EntityBehaviour script)
    {
        if (!s_Scripts.TryGetValue(script.EntityID, out List<EntityBehaviour>? scripts))
            s_Scripts.Add(script.EntityID, scripts = new List<EntityBehaviour>(1));
        scripts.Add(script);
    }

    internal static void Remove(EntityBehaviour script)
    {
        if (s_Scripts.TryGetValue(script.EntityID, out List<EntityBehaviour>? scripts) && scripts.Remove(script) && scripts.Count == 0)
            s_Scripts.Remove(script.EntityID);
    }

    internal static T? Find<T>(ulong entityID) where T : class
    {
        if (s_Scripts.TryGetValue(entityID, out List<EntityBehaviour>? scripts))
            foreach (EntityBehaviour script in scripts)
                if (script is T found)
                    return found;
        return null;
    }

    internal static List<T> FindAll<T>() where T : class
    {
        var found = new List<T>();
        foreach (List<EntityBehaviour> scripts in s_Scripts.Values)
            foreach (EntityBehaviour script in scripts)
                if (script is T match)
                    found.Add(match);
        return found;
    }
}
