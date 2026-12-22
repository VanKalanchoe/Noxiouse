using System.Globalization;
using System.Reflection;
using System.Text;

namespace Nox;

/// <summary>
/// Makes a static method a command of the engine's console: the editor's Cmd line, a game started with <c>--exec "name 3"</c> and the
/// command-line tools run it while the game plays.
/// <code>
/// [ConsoleCommand("game.wave", "Jumps to a wave")]
/// static string SetWave(int wave, bool boss = false) { ...; return $"Wave {wave}"; }
/// </code>
/// Parameters may be string, bool, numbers and enums (an optional one keeps its default; a last <c>string[]</c> takes the rest). What it
/// returns is printed; an exception is the command's error.
/// </summary>
[AttributeUsage(AttributeTargets.Method)]
public sealed class ConsoleCommandAttribute : Attribute
{
    public ConsoleCommandAttribute(string name, string help = "")
    {
        Name = name;
        Help = help;
    }

    public string Name { get; }
    public string Help { get; }
}

// The scripts' commands for DotNetBackend::RegisterScriptConsoleCommands: found after the scripts are loaded, run by name.
internal static class ConsoleCommands
{
    private static readonly Dictionary<string, MethodInfo> s_Methods = new();

    // name \t usage \t help \n ...
    internal static string Discover()
    {
        s_Methods.Clear();
        var text = new StringBuilder();
        foreach (Assembly assembly in ScriptAssemblies())
        {
            foreach (Type type in LoadableTypes(assembly))
            {
                foreach (MethodInfo method in type.GetMethods(BindingFlags.Static | BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.DeclaredOnly))
                {
                    ConsoleCommandAttribute? attribute = method.GetCustomAttribute<ConsoleCommandAttribute>();
                    if (attribute == null)
                        continue;
                    string name = attribute.Name.Trim();
                    string? problem = name.Length == 0 || name.Any(char.IsWhiteSpace) ? "its name must be one word"
                        : type.ContainsGenericParameters || method.ContainsGenericParameters ? "it is generic"
                        : method.GetParameters().FirstOrDefault(parameter => !Supported(parameter)) is { } bad ? $"parameter '{bad.Name}' is a {bad.ParameterType.Name}"
                        : s_Methods.ContainsKey(name) ? "the name is taken" : null;
                    if (problem != null)
                    {
                        Log.Error($"[ConsoleCommand(\"{name}\")] {type.Name}.{method.Name}: {problem} (left out)");
                        continue;
                    }
                    s_Methods.Add(name, method);
                    text.Append(name).Append('\t').Append(Usage(name, method)).Append('\t').Append(OneLine(attribute.Help)).Append('\n');
                }
            }
        }
        return text.ToString();
    }

    // The answer: '.' (or '!' for an error) and the text.
    internal static string Run(string name, int count, string joined)
    {
        if (!s_Methods.TryGetValue(name, out MethodInfo? method))
            return $"!{name}: the scripts have no such command any more";
        string[] arguments = count == 0 ? Array.Empty<string>() : joined.Split('\x1f');
        ParameterInfo[] parameters = method.GetParameters();
        var values = new object?[parameters.Length];
        for (int index = 0; index < parameters.Length; ++index)
        {
            ParameterInfo parameter = parameters[index];
            if (parameter.ParameterType == typeof(string[]))
            {
                values[index] = arguments.Skip(index).ToArray();
                break;
            }
            if (index >= arguments.Length)
            {
                if (!parameter.HasDefaultValue)
                    return $"!Usage: {Usage(name, method)}";
                values[index] = parameter.DefaultValue;
                continue;
            }
            if (!TryParse(arguments[index], parameter.ParameterType, out values[index]))
                return $"!'{arguments[index]}' is not a value for {parameter.Name} ({TypeName(parameter.ParameterType)}). Usage: {Usage(name, method)}";
        }
        if (arguments.Length > parameters.Length && !(parameters.Length > 0 && parameters[^1].ParameterType == typeof(string[])))
            return $"!Too many arguments. Usage: {Usage(name, method)}";
        try
        {
            object? result = method.Invoke(null, values);
            return "." + Convert.ToString(result, CultureInfo.InvariantCulture);
        }
        catch (TargetInvocationException exception)
        {
            Exception inner = exception.InnerException ?? exception;
            Log.Error($"Console command '{name}': {inner}");
            return $"!{inner.GetType().Name}: {inner.Message}";
        }
    }

    // Every assembly loaded beside this one that uses it (the project's scripts and their libraries).
    private static IEnumerable<Assembly> ScriptAssemblies()
    {
        Assembly core = typeof(ConsoleCommands).Assembly;
        var context = System.Runtime.Loader.AssemblyLoadContext.GetLoadContext(core);
        return context == null ? Array.Empty<Assembly>() : context.Assemblies.Where(assembly => assembly != core).ToArray();
    }

    private static IEnumerable<Type> LoadableTypes(Assembly assembly)
    {
        try
        {
            return assembly.GetTypes();
        }
        catch (ReflectionTypeLoadException exception)
        {
            return exception.Types.Where(type => type != null)!;
        }
    }

    private static bool Supported(ParameterInfo parameter)
    {
        Type type = parameter.ParameterType;
        return type == typeof(string) || type == typeof(bool) || type.IsEnum || type == typeof(int) || type == typeof(uint) || type == typeof(long) ||
               type == typeof(ulong) || type == typeof(float) || type == typeof(double) ||
               (type == typeof(string[]) && parameter.Position == ((MethodInfo)parameter.Member).GetParameters().Length - 1);
    }

    private static bool TryParse(string text, Type type, out object? value)
    {
        value = text;
        if (type == typeof(string))
            return true;
        if (type == typeof(bool))
        {
            string lower = text.ToLowerInvariant();
            value = lower is "1" or "true" or "on" or "yes";
            return (bool)value || lower is "0" or "false" or "off" or "no";
        }
        if (type.IsEnum)
            return Enum.TryParse(type, text, ignoreCase: true, out value) && Enum.IsDefined(type, value!);
        try
        {
            value = Convert.ChangeType(text, type, CultureInfo.InvariantCulture);
            return true;
        }
        catch (Exception exception) when (exception is FormatException or OverflowException)
        {
            return false;
        }
    }

    private static string TypeName(Type type) =>
        type.IsEnum ? string.Join("|", Enum.GetNames(type)) : type == typeof(bool) ? "on|off" : type == typeof(string) ? "text"
        : type == typeof(float) || type == typeof(double) ? "number" : "whole number";

    private static string Usage(string name, MethodInfo method)
    {
        var text = new StringBuilder(name);
        foreach (ParameterInfo parameter in method.GetParameters())
            text.Append(parameter.ParameterType == typeof(string[]) ? $" [{parameter.Name} ...]" : parameter.HasDefaultValue ? $" [{parameter.Name}]" : $" <{parameter.Name}>");
        return text.ToString();
    }

    private static string OneLine(string text) => text.Replace('\t', ' ').Replace('\r', ' ').Replace('\n', ' ');
}
