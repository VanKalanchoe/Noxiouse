namespace Nox;

/// <summary>Writes to the engine's log (the editor's Output Log, a game's log file).</summary>
public static class Log
{
    public static void Info(string message) => InternalCalls.LogInfo(message);
    public static void Warn(string message) => InternalCallsGame.Log(1, message);
    public static void Error(string message) => InternalCallsGame.Log(2, message);
}
