namespace Nox;

/// <summary>
/// Every key, button and axis the engine reads (the same names and numbers as the engine's Nox::Key and the .ninputcontext files).
/// Keyboard keys are by their place on the keyboard (USB HID / SDL scancodes): W is the key left of E on any layout --
/// <see cref="Input.GetKeyDisplayName"/> gives what the player's layout prints on it.
/// </summary>
public enum KeyCode
{
    None = 0,

    // Keyboard: the key's place (USB HID usage = SDL scancode).
    A = 4,
    B = 5,
    C = 6,
    D = 7,
    E = 8,
    F = 9,
    G = 10,
    H = 11,
    I = 12,
    J = 13,
    K = 14,
    L = 15,
    M = 16,
    N = 17,
    O = 18,
    P = 19,
    Q = 20,
    R = 21,
    S = 22,
    T = 23,
    U = 24,
    V = 25,
    W = 26,
    X = 27,
    Y = 28,
    Z = 29,
    Alpha1 = 30,
    Alpha2 = 31,
    Alpha3 = 32,
    Alpha4 = 33,
    Alpha5 = 34,
    Alpha6 = 35,
    Alpha7 = 36,
    Alpha8 = 37,
    Alpha9 = 38,
    Alpha0 = 39,
    Return = 40,
    Escape = 41,
    Backspace = 42,
    Tab = 43,
    Space = 44,
    Minus = 45,
    Equals = 46,
    LeftBracket = 47,
    RightBracket = 48,
    Backslash = 49,
    NonUSHash = 50,
    Semicolon = 51,
    Apostrophe = 52,
    Grave = 53,
    Comma = 54,
    Period = 55,
    Slash = 56,
    CapsLock = 57,
    F1 = 58,
    F2 = 59,
    F3 = 60,
    F4 = 61,
    F5 = 62,
    F6 = 63,
    F7 = 64,
    F8 = 65,
    F9 = 66,
    F10 = 67,
    F11 = 68,
    F12 = 69,
    PrintScreen = 70,
    ScrollLock = 71,
    Pause = 72,
    Insert = 73,
    Home = 74,
    PageUp = 75,
    Delete = 76,
    End = 77,
    PageDown = 78,
    Right = 79,
    Left = 80,
    Down = 81,
    Up = 82,
    NumLock = 83,
    KeypadDivide = 84,
    KeypadMultiply = 85,
    KeypadMinus = 86,
    KeypadPlus = 87,
    KeypadEnter = 88,
    Keypad1 = 89,
    Keypad2 = 90,
    Keypad3 = 91,
    Keypad4 = 92,
    Keypad5 = 93,
    Keypad6 = 94,
    Keypad7 = 95,
    Keypad8 = 96,
    Keypad9 = 97,
    Keypad0 = 98,
    KeypadPeriod = 99,
    NonUSBackslash = 100,
    Application = 101,
    KeypadEquals = 103,
    F13 = 104,
    F14 = 105,
    F15 = 106,
    F16 = 107,
    F17 = 108,
    F18 = 109,
    F19 = 110,
    F20 = 111,
    F21 = 112,
    F22 = 113,
    F23 = 114,
    F24 = 115,
    LeftControl = 224,
    LeftShift = 225,
    LeftAlt = 226,
    LeftGui = 227,
    RightControl = 228,
    RightShift = 229,
    RightAlt = 230,
    RightGui = 231,

    // Mouse: buttons; MouseX / MouseY / MouseWheel / MouseXY are axes (Input.GetAxis / GetAxis2D, or an Input Action).
    MouseLeft = 0x201,
    MouseMiddle = 0x202,
    MouseRight = 0x203,
    MouseX1 = 0x204,
    MouseX2 = 0x205,
    MouseX = 0x210,
    MouseY = 0x211,
    MouseWheel = 0x212,
    MouseXY = 0x213,

    // Gamepad: buttons by position (South is A on Xbox, Cross on PlayStation, B on Nintendo); the axes and sticks are for GetAxis / GetAxis2D.
    GamepadSouth = 0x300,
    GamepadEast = 0x301,
    GamepadWest = 0x302,
    GamepadNorth = 0x303,
    GamepadBack = 0x304,
    GamepadGuide = 0x305,
    GamepadStart = 0x306,
    GamepadLeftStickButton = 0x307,
    GamepadRightStickButton = 0x308,
    GamepadLeftShoulder = 0x309,
    GamepadRightShoulder = 0x30A,
    GamepadDpadUp = 0x30B,
    GamepadDpadDown = 0x30C,
    GamepadDpadLeft = 0x30D,
    GamepadDpadRight = 0x30E,
    GamepadMisc1 = 0x30F,
    GamepadRightPaddle1 = 0x310,
    GamepadLeftPaddle1 = 0x311,
    GamepadRightPaddle2 = 0x312,
    GamepadLeftPaddle2 = 0x313,
    GamepadTouchpad = 0x314,
    GamepadLeftX = 0x340,
    GamepadLeftY = 0x341,
    GamepadRightX = 0x342,
    GamepadRightY = 0x343,
    GamepadLeftTrigger = 0x344,
    GamepadRightTrigger = 0x345,
    GamepadLeftStick = 0x350,
    GamepadRightStick = 0x351,
}

public enum MouseButton
{
    Left = 1,
    Middle = 2,
    Right = 3,
    X1 = 4, // the side buttons ("back")
    X2 = 5  // ("forward")
}

/// <summary>
/// The keyboard, mouse and gamepads, for the game. In the editor the game has the keys while the viewport is the target and the mouse
/// while the cursor is over it: the calls read nothing otherwise (a click in the hierarchy or a key typed in a text field is not
/// the game's). Gamepads are read whenever the game has the keys.
/// For game controls, prefer input actions (<see cref="Action"/>): the keys live in Input Mapping Context assets, the player can rebind
/// them, and a gamepad works next to the keyboard without code.
/// </summary>
public static class Input
{
    /// <summary>A gamepad parameter meaning "any connected pad" (the default).</summary>
    public const int AnyGamepad = -1;

    /// <summary>True while the key (or mouse / gamepad button) is held -- also on the frame it was tapped and let go.</summary>
    public static bool IsKeyDown(KeyCode key, int gamepad = AnyGamepad) => (InternalCalls.GetKeyState((int)key, gamepad) & 1) != 0;

    /// <summary>True on the frame the key went down (once per press, no key repeat).</summary>
    public static bool WasKeyPressed(KeyCode key, int gamepad = AnyGamepad) => (InternalCalls.GetKeyState((int)key, gamepad) & 2) != 0;

    /// <summary>True on the frame the key was let go.</summary>
    public static bool WasKeyReleased(KeyCode key, int gamepad = AnyGamepad) => (InternalCalls.GetKeyState((int)key, gamepad) & 4) != 0;

    /// <summary>
    /// The key's value: 1 / 0 for a button; for an axis key its value (gamepad sticks -1..1 with up and right positive, triggers 0..1,
    /// MouseX / MouseY the pixels moved this frame with up positive, MouseWheel the notches). With AnyGamepad, the pad furthest from 0.
    /// </summary>
    public static float GetAxis(KeyCode key, int gamepad = AnyGamepad) => InternalCalls.GetKeyValue((int)key, gamepad).X;

    /// <summary>X and Y of a two-axis key: GamepadLeftStick, GamepadRightStick, MouseXY.</summary>
    public static Vector2 GetAxis2D(KeyCode key, int gamepad = AnyGamepad)
    {
        Vector3 value = InternalCalls.GetKeyValue((int)key, gamepad);
        return new Vector2(value.X, value.Y);
    }

    /// <summary>The first key, mouse button or gamepad button pressed this frame (None if none): a "press a key" rebinding prompt.</summary>
    public static KeyCode AnyKeyPressed => (KeyCode)InternalCalls.GetAnyKeyPressed();

    /// <summary>True when a gamepad is connected in this slot (0..7), or any pad with AnyGamepad.</summary>
    public static bool IsGamepadConnected(int gamepad = AnyGamepad) => InternalCalls.IsGamepadConnected(gamepad);

    /// <summary>True while this mouse button is held.</summary>
    public static bool IsMouseButtonDown(MouseButton button) => InternalCalls.IsMouseButtonDown((int)button);

    /// <summary>True on the frame this mouse button went down.</summary>
    public static bool WasMouseButtonPressed(MouseButton button) => WasKeyPressed(KeyCode.MouseLeft + ((int)button - 1));

    /// <summary>True on the frame this mouse button was let go.</summary>
    public static bool WasMouseButtonReleased(MouseButton button) => WasKeyReleased(KeyCode.MouseLeft + ((int)button - 1));

    /// <summary>How far the mouse moved during the last frame, in pixels (X right, Y down). Also while the cursor is locked.</summary>
    public static Vector2 MouseDelta => InternalCalls.GetMouseDelta();

    /// <summary>
    /// Where the cursor is over the game's view, in pixels from its top-left corner (the editor's viewport, the game's window) -- what
    /// <see cref="Camera.ScreenPointToRay"/> takes. While the cursor is locked it stays where it was locked (aim at the view's centre
    /// then: <see cref="Camera.ViewSize"/> / 2).
    /// </summary>
    public static Vector2 MousePosition => InternalCalls.GetMousePosition();

    /// <summary>True while the cursor is over the game's view (and the game has the mouse).</summary>
    public static bool IsMouseInView => InternalCalls.IsMouseInView();

    /// <summary>Mouse wheel notches turned during the last frame (positive: away from you).</summary>
    public static float ScrollDelta => InternalCalls.GetScrollDelta();

    /// <summary>
    /// Locked, the cursor is hidden and held in the window and <see cref="MouseDelta"/> keeps reporting motion (mouse look). Locking
    /// needs the game's mouse (in the editor: the cursor over the viewport); Stop (or Esc) in the editor lets it go.
    /// </summary>
    public static bool CursorLocked
    {
        get => InternalCalls.IsCursorLocked();
        set => InternalCalls.SetCursorLocked(value);
    }

    /// <summary>
    /// False hides the system's cursor over the game's view, for a crosshair or a hand the game draws itself at
    /// <see cref="MousePosition"/>. It keeps moving (unlike <see cref="CursorLocked"/>), and comes back when the game stops.
    /// </summary>
    public static bool CursorVisible
    {
        get => InternalCallsGame.IsCursorVisible();
        set => InternalCallsGame.SetCursorVisible(value);
    }

    // ---- Key names ----

    /// <summary>The key's name as files and scripts write it ("W", "LeftShift", "GamepadSouth").</summary>
    public static string GetKeyName(KeyCode key) => InternalCalls.GetKeyName((int)key, false);

    /// <summary>
    /// What to show the player for the key: for a letter or symbol key the character the player's keyboard layout prints on it ("Z" for
    /// KeyCode.W on AZERTY), else an English name ("Left Shift", "Mouse Right", "Gamepad South (A)"). For prompts and controls menus.
    /// </summary>
    public static string GetKeyDisplayName(KeyCode key) => InternalCalls.GetKeyName((int)key, true);

    /// <summary>A key by its name (case-insensitive; also "Enter", "Esc", "Ctrl", "LMB"); None if unknown.</summary>
    public static KeyCode KeyFromName(string name) => (KeyCode)InternalCalls.KeyFromName(name);

    // ---- Input actions (Unreal's Enhanced Input) ----

    /// <summary>
    /// An Input Action by its asset's name ("Jump" for Jump.ninputaction) or path ("Input/Jump.ninputaction"). Look it up once (in OnCreate)
    /// and read it every frame. An action reads zero while no active Input Mapping Context maps it.
    /// </summary>
    public static InputAction Action(string name) => new InputAction(InternalCalls.FindInputAction(name), name);

    /// <summary>
    /// Turns an Input Mapping Context on for the player (by its asset's name or path). Higher priority wins: a key a higher context uses
    /// for an action that consumes input is not seen by lower ones. Added again, it only takes the new priority. False when there is no
    /// such asset. The project's default contexts (Project Settings > Input) are on from the start of Play.
    /// </summary>
    public static bool AddMappingContext(string name, int priority = 0) => InternalCalls.AddMappingContext(name, priority);

    /// <summary>Turns a context off; its actions end (Completed / Canceled) on the next frame.</summary>
    public static bool RemoveMappingContext(string name) => InternalCalls.RemoveMappingContext(name);

    /// <summary>True while the context is on.</summary>
    public static bool HasMappingContext(string name) => InternalCalls.HasMappingContext(name);

    // ---- Rebinding (a controls menu) ----

    /// <summary>
    /// The keys the player can rebind: every mapping with a Player Mappable Name in the active contexts and the project's default
    /// contexts, in their order, each name once.
    /// </summary>
    public static MappableKey[] GetMappableKeys() => InternalCalls.GetMappableKeys();

    /// <summary>The key the player uses for a mappable name now (their own, or the context's).</summary>
    public static KeyCode GetBoundKey(string mappableName) => (KeyCode)InternalCalls.GetBoundKey(mappableName, false);

    /// <summary>The context's own key for a mappable name (what Reset goes back to).</summary>
    public static KeyCode GetDefaultKey(string mappableName) => (KeyCode)InternalCalls.GetBoundKey(mappableName, true);

    /// <summary>
    /// Binds a mappable name to another key for this player. Saved at once to InputBindings.yaml in the player's folder (a game:
    /// %APPDATA%/Company/Game on Windows; Play in the editor: the project's Saved/Player folder) and read back at the next start.
    /// </summary>
    public static bool Rebind(string mappableName, KeyCode key) => InternalCalls.Rebind(mappableName, (int)key);

    /// <summary>Back to the context's key.</summary>
    public static bool ResetBinding(string mappableName) => InternalCalls.ResetBinding(mappableName);

    /// <summary>Every mappable name back to its context's key.</summary>
    public static void ResetAllBindings() => InternalCalls.ResetAllBindings();

    /// <summary>Another mappable name already on this key, or "" -- ask the player before taking it (then rebind the other one).</summary>
    public static string GetBindingConflict(string mappableName, KeyCode key) => InternalCalls.FindBindingConflict(mappableName, (int)key);
}

/// <summary>A rebindable key: a mapping's Player Mappable Name, what a menu shows for it, and its keys.</summary>
public readonly struct MappableKey
{
    public readonly string Name;
    public readonly string DisplayName;
    public readonly KeyCode DefaultKey;
    public readonly KeyCode BoundKey;

    public MappableKey(string name, string displayName, KeyCode defaultKey, KeyCode boundKey) =>
        (Name, DisplayName, DefaultKey, BoundKey) = (name, displayName, defaultKey, boundKey);

    public override string ToString() => $"{DisplayName}: {Input.GetKeyDisplayName(BoundKey)}";
}

/// <summary>Where an action's triggers are this frame.</summary>
public enum InputTriggerState
{
    None = 0,      // not actuated
    Ongoing = 1,   // working towards firing (a hold not held long enough yet)
    Triggered = 2  // firing
}

/// <summary>What happened to an action this frame (several can be set: Started and Triggered on the first frame of a press).</summary>
[System.Flags]
public enum InputActionEvents
{
    None = 0,
    Started = 1,
    Ongoing = 2,
    Triggered = 4,
    Completed = 8,
    Canceled = 16
}

/// <summary>The engine's view of an action this frame (InternalCalls; the same layout as the engine's ScriptActionState).</summary>
[System.Runtime.InteropServices.StructLayout(System.Runtime.InteropServices.LayoutKind.Sequential)]
internal struct InputActionValue
{
    public Vector3 Value;
    public int State;
    public int Events;
    public float ElapsedSeconds;
    public float TriggeredSeconds;
}

/// <summary>
/// An Input Action asset, read every frame: <c>if (jump.Triggered) ...</c>, <c>Vector2 move = moveAction.Vector2;</c>.
/// Get one with <see cref="Input.Action"/>. Its value is the sum of its keys after their modifiers (W and D: (1, 1) with the usual
/// Swizzle / Negate mappings); Triggered follows the triggers (Down: every frame held; Pressed: once; Hold: after the hold time...).
/// </summary>
public readonly struct InputAction
{
    private readonly ulong m_Handle;
    public readonly string Name;

    internal InputAction(ulong handle, string name) => (m_Handle, Name) = (handle, name);

    /// <summary>False when no Input Action asset has the name it was asked by.</summary>
    public bool IsValid => m_Handle != 0;

    private InputActionValue Read() => m_Handle != 0 ? InternalCalls.GetInputActionState(m_Handle) : default;

    /// <summary>The value's X (a button's 0 / 1, an Axis1D's value).</summary>
    public float Value => Read().Value.X;
    /// <summary>X and Y (an Axis2D action: Move, Look).</summary>
    public Vector2 Vector2 { get { Vector3 v = Read().Value; return new Vector2(v.X, v.Y); } }
    /// <summary>X, Y and Z (an Axis3D action).</summary>
    public Vector3 Vector3 => Read().Value;
    /// <summary>A button action's value as a bool (any value not zero).</summary>
    public bool IsActuated { get { Vector3 v = Read().Value; return v.X != 0.0f || v.Y != 0.0f || v.Z != 0.0f; } }

    public InputTriggerState State => (InputTriggerState)Read().State;
    public InputActionEvents Events => (InputActionEvents)Read().Events;

    /// <summary>Fired this frame (the event to act on: jump, shoot). Every frame while held for a Down trigger, once for Pressed.</summary>
    public bool Triggered => (Read().Events & (int)InputActionEvents.Triggered) != 0;
    /// <summary>The first frame it was actuated (a press began; a hold started counting).</summary>
    public bool Started => (Read().Events & (int)InputActionEvents.Started) != 0;
    /// <summary>Still working towards firing (a hold before its time).</summary>
    public bool Ongoing => (Read().Events & (int)InputActionEvents.Ongoing) != 0;
    /// <summary>Let go after it had fired.</summary>
    public bool Completed => (Read().Events & (int)InputActionEvents.Completed) != 0;
    /// <summary>Let go before it fired (a hold released early, a tap held too long).</summary>
    public bool Canceled => (Read().Events & (int)InputActionEvents.Canceled) != 0;

    /// <summary>Seconds since it Started (0 while None): a charge bar.</summary>
    public float ElapsedTime => Read().ElapsedSeconds;
    /// <summary>Seconds it has been Triggered without a break.</summary>
    public float TriggeredTime => Read().TriggeredSeconds;

    public override string ToString() => $"InputAction({Name})";
}
