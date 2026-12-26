using System.Collections.Generic;
using System.Globalization;

namespace Nox;

/// <summary>
/// Declarative NoxUI screen attached to an entity (.nui / cooked .nuib v2).
/// Supports Screen-Space HUDs/menus and World-Space 3D diegetic UI with full MVVM data bindings,
/// declarative commands, imperative element access, and keyframe storyboard control.
/// </summary>
public sealed class UIDocumentComponent : Component
{
    internal override ComponentType Type => ComponentType.UIDocument;

    private static readonly Dictionary<ulong, Action<string>> s_Callbacks = new();
    private static ulong s_NextCallbackId = 1;

    private static ulong RegisterCallback(Action<string> callback)
    {
        ulong id = s_NextCallbackId++;
        s_Callbacks[id] = callback;
        return id;
    }

    internal static void InvokeManagedCallback(ulong callbackId, string param)
    {
        if (s_Callbacks.TryGetValue(callbackId, out Action<string>? handler))
            handler(param);
    }

    public bool Visible
    {
        get => InternalCalls.GetUIVisible(EntityID);
        set => InternalCalls.SetUIVisible(EntityID, value);
    }

    public int SortOrder
    {
        get => InternalCalls.GetUISortOrder(EntityID);
        set => InternalCalls.SetUISortOrder(EntityID, value);
    }

    public bool Interactable
    {
        get => InternalCalls.GetUIInteractable(EntityID);
        set => InternalCalls.SetUIInteractable(EntityID, value);
    }

    /// <summary>
    /// What the document looks like as one picture over the game (screen space only): bent like glass, glowing, torn. The defaults (all 0)
    /// draw it as it is. <c>page.Effect = page.Effect with { Tear = 0.5f };</c>
    /// </summary>
    public UIScreenEffect Effect
    {
        get => InternalCallsUI.GetEffect(EntityID);
        set => InternalCallsUI.SetEffect(EntityID, value);
    }

    public bool LoadDocument(string assetPath) => InternalCalls.LoadUIDocument(EntityID, assetPath);
    public void UnloadDocument() => InternalCalls.UnloadUIDocument(EntityID);

    // -------------------------------------------------------------------------
    // MVVM DataContext Bindings ({Binding Key})
    // -------------------------------------------------------------------------
    public void SetBinding(string key, string value) => InternalCalls.SetUIBinding(EntityID, key, value);
    public void SetBinding(string key, float value) => InternalCalls.SetUIBinding(EntityID, key, value.ToString(CultureInfo.InvariantCulture));
    public void SetBinding(string key, int value) => InternalCalls.SetUIBinding(EntityID, key, value.ToString(CultureInfo.InvariantCulture));
    public void SetBinding(string key, bool value) => InternalCalls.SetUIBinding(EntityID, key, value ? "true" : "false");

    public string GetBinding(string key) => InternalCalls.GetUIBinding(EntityID, key);

    public float GetBindingFloat(string key, float fallback = 0.0f) =>
        float.TryParse(GetBinding(key), NumberStyles.Float, CultureInfo.InvariantCulture, out float v) ? v : fallback;

    public int GetBindingInt(string key, int fallback = 0) =>
        int.TryParse(GetBinding(key), NumberStyles.Integer, CultureInfo.InvariantCulture, out int v) ? v : fallback;

    public bool GetBindingBool(string key, bool fallback = false)
    {
        string raw = GetBinding(key);
        if (string.Equals(raw, "true", StringComparison.OrdinalIgnoreCase) || raw == "1") return true;
        if (string.Equals(raw, "false", StringComparison.OrdinalIgnoreCase) || raw == "0") return false;
        return fallback;
    }

    // -------------------------------------------------------------------------
    // MVVM Commands & Direct Widget Events
    // -------------------------------------------------------------------------
    public void BindCommand(string commandName, Action<string> handler)
    {
        ulong id = RegisterCallback(handler);
        InternalCalls.BindUICommand(EntityID, commandName, id);
    }

    public void BindCommand(string commandName, Action handler) =>
        BindCommand(commandName, _ => handler());

    public void OnClick(string elementName, Action handler)
    {
        ulong id = RegisterCallback(_ => handler());
        InternalCalls.BindUIClick(EntityID, elementName, id);
    }

    // -------------------------------------------------------------------------
    // Imperative Element Helpers & Storyboards
    // -------------------------------------------------------------------------
    public bool SetText(string elementName, string text) => InternalCalls.SetUIText(EntityID, elementName, text);
    public bool SetElementVisible(string elementName, bool visible) => InternalCalls.SetUIElementVisible(EntityID, elementName, visible);
    public bool SetOpacity(string elementName, float opacity) => InternalCalls.SetUIOpacity(EntityID, elementName, opacity);
    public bool SetProgress(string elementName, float value) => InternalCalls.SetUIProgress(EntityID, elementName, value);

    /// <summary>
    /// Any attribute of an element, by the names the .nui file uses: <c>SetProperty("Icon3", "FillImageRegion", "32, 0, 16, 16")</c>,
    /// <c>SetProperty("Panel", "TranslateX", "12")</c>. Set before the document is loaded (OnCreate) it is applied when it is.
    /// False (and an error in the log, once) when the document has no such element or the element no such attribute.
    /// </summary>
    public bool SetProperty(string elementName, string property, string value) =>
        InternalCallsUI.SetProperty(EntityID, elementName, property, value);
    public bool SetProperty(string elementName, string property, float value) =>
        SetProperty(elementName, property, value.ToString(CultureInfo.InvariantCulture));
    public bool SetProperty(string elementName, string property, bool value) => SetProperty(elementName, property, value ? "true" : "false");

    /// <summary>
    /// The rows of an ItemsRepeater (<c>ItemsSource="Quests"</c>): each row's values are what its ItemTemplate binds (<c>{Binding Title}</c>).
    /// </summary>
    public void SetItems(string key, IEnumerable<IReadOnlyDictionary<string, string>> rows)
    {
        var text = new System.Text.StringBuilder();
        foreach (IReadOnlyDictionary<string, string> row in rows)
        {
            bool first = true;
            foreach (KeyValuePair<string, string> pair in row)
            {
                if (!first)
                    text.Append('\x1f');
                first = false;
                text.Append(pair.Key).Append('\x1f').Append(pair.Value);
            }
            text.Append('\x1e');
        }
        InternalCallsUI.SetItems(EntityID, key, text.ToString());
    }

    /// <summary>
    /// The name of the element under a point of the game's view (<see cref="Input.MousePosition"/>): the topmost one that takes the mouse
    /// (a button, or HitTest="Self"), or the nearest named one around it; "" when there is none. For drag and drop, right clicks and
    /// tooltips, and to leave the world alone while the mouse is over the UI.
    /// </summary>
    public string GetElementAt(Vector2 screenPosition) => InternalCallsUI.GetElementAt(EntityID, screenPosition.X, screenPosition.Y);

    /// <summary>Where an element is in the game's view, in pixels from the top left; false when there is none (or it was never laid out).</summary>
    public bool GetElementRect(string elementName, out Vector2 min, out Vector2 max) =>
        InternalCallsUI.GetElementRect(EntityID, elementName, out min, out max);

    /// <summary>Screen pixels per unit of the document (Auto Scale): divide a mouse position by it to place an element there.</summary>
    public float Scale => InternalCallsUI.GetScale(EntityID);

    public bool PlayStoryboard(string storyboardName = "", bool restart = true) => InternalCalls.PlayUIStoryboard(EntityID, storyboardName, restart);
    public bool StopStoryboard(string storyboardName = "") => InternalCalls.StopUIStoryboard(EntityID, storyboardName);
}

/// <summary>Static convenience helpers targeting the primary active Screen-Space UI document.</summary>
public static class UI
{
    public static UIDocumentComponent? Primary
    {
        get
        {
            ulong id = InternalCalls.FindPrimaryUIScreen();
            if (id == 0)
                return null;
            Entity entity = new(id);
            return entity.TryGetComponent(out UIDocumentComponent? doc) ? doc : null;
        }
    }

    public static UIDocumentComponent? Find(string entityName)
    {
        Entity entity = Entity.FindByName(entityName);
        if (!entity.IsValid)
            return null;
        return entity.TryGetComponent(out UIDocumentComponent? doc) ? doc : null;
    }

    public static void SetBinding(string key, string value) => Primary?.SetBinding(key, value);
    public static void SetBinding(string key, float value) => Primary?.SetBinding(key, value);
    public static void SetBinding(string key, int value) => Primary?.SetBinding(key, value);
    public static void SetBinding(string key, bool value) => Primary?.SetBinding(key, value);
    public static string GetBinding(string key) => Primary?.GetBinding(key) ?? string.Empty;

    public static void BindCommand(string commandName, Action<string> handler) => Primary?.BindCommand(commandName, handler);
    public static void BindCommand(string commandName, Action handler) => Primary?.BindCommand(commandName, handler);
    public static void OnClick(string elementName, Action handler) => Primary?.OnClick(elementName, handler);

    public static bool SetText(string elementName, string text) => Primary?.SetText(elementName, text) ?? false;
    public static bool SetElementVisible(string elementName, bool visible) => Primary?.SetElementVisible(elementName, visible) ?? false;
    public static bool SetOpacity(string elementName, float opacity) => Primary?.SetOpacity(elementName, opacity) ?? false;
    public static bool SetProgress(string elementName, float value) => Primary?.SetProgress(elementName, value) ?? false;
    public static bool PlayStoryboard(string storyboardName = "", bool restart = true) => Primary?.PlayStoryboard(storyboardName, restart) ?? false;
    public static bool StopStoryboard(string storyboardName = "") => Primary?.StopStoryboard(storyboardName) ?? false;
}
