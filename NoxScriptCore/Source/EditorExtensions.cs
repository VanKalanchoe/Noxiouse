using System;
using System.Collections.Generic;
using System.Reflection;
using System.Runtime.Loader;

namespace Nox;

/// <summary>
/// Marks a class in a project's <c>Assets/Scripts/Editor/</c> assembly as a custom Inspector
/// drawer for <see cref="TargetType"/> (GS8). Stripped automatically from packaged runtime builds.
/// </summary>
[AttributeUsage(AttributeTargets.Class, AllowMultiple = true, Inherited = false)]
public sealed class CustomInspectorAttribute : Attribute
{
    public Type TargetType { get; }
    public CustomInspectorAttribute(Type targetType) => TargetType = targetType;
}

/// <summary>
/// Marks a class in a project's <c>Assets/Scripts/Editor/</c> assembly as a custom viewport tool
/// or dockable editor panel (GS8). Loaded only when the owning project is open in NoxEditor.
/// </summary>
[AttributeUsage(AttributeTargets.Class, AllowMultiple = false, Inherited = false)]
public sealed class EditorToolAttribute : Attribute
{
    public string DisplayName { get; }
    public string Category { get; set; } = "Project";
    public EditorToolAttribute(string displayName) => DisplayName = displayName;
}

/// <summary>Base class for project-defined custom Inspectors (GS8).</summary>
public abstract class EditorInspectorBase
{
    public abstract void OnDrawInspector(Entity target);
}

/// <summary>Base class for project-defined custom Editor viewport tools / overlays (GS8).</summary>
public abstract class EditorToolBase
{
    public virtual void OnToolEnable() { }
    public virtual void OnToolUpdate(float deltaTime) { }
    public virtual void OnDrawOverlay() { }
    public virtual void OnToolDisable() { }
}

/// <summary>Discovers project [CustomInspector] and [EditorTool] extensions in the loaded editor assembly.</summary>
public static class EditorExtensionRegistry
{
    private static readonly Dictionary<Type, Type> s_CustomInspectors = new();
    private static readonly Dictionary<string, Type> s_EditorTools = new();

    public static IReadOnlyDictionary<Type, Type> CustomInspectors => s_CustomInspectors;
    public static IReadOnlyDictionary<string, Type> EditorTools => s_EditorTools;

    public static int DiscoverExtensions()
    {
        s_CustomInspectors.Clear();
        s_EditorTools.Clear();

        var coreAsm = typeof(EditorExtensionRegistry).Assembly;
        var alc = AssemblyLoadContext.GetLoadContext(coreAsm);
        if (alc == null)
            return 0;

        foreach (var asm in alc.Assemblies)
        {
            if (asm == coreAsm)
                continue;
            Type[] types;
            try
            {
                types = asm.GetTypes();
            }
            catch (ReflectionTypeLoadException ex)
            {
                types = Array.FindAll(ex.Types, static t => t != null)!;
            }
            catch
            {
                continue;
            }

            foreach (var type in types)
            {
                if (type.IsAbstract || type.IsInterface)
                    continue;

                if (typeof(EditorInspectorBase).IsAssignableFrom(type))
                {
                    foreach (var attr in type.GetCustomAttributes<CustomInspectorAttribute>(false))
                        s_CustomInspectors[attr.TargetType] = type;
                }

                if (typeof(EditorToolBase).IsAssignableFrom(type))
                {
                    var toolAttr = type.GetCustomAttribute<EditorToolAttribute>(false);
                    if (toolAttr != null && !string.IsNullOrEmpty(toolAttr.DisplayName))
                        s_EditorTools[toolAttr.DisplayName] = type;
                }
            }
        }

        return s_CustomInspectors.Count + s_EditorTools.Count;
    }
}
