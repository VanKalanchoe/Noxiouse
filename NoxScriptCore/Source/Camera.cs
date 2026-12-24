namespace Nox;

/// <summary>
/// The scene's primary camera seen from the screen (Unreal's DeprojectScreenPositionToWorld): the ray through a pixel of the game's view
/// -- to pick, dig or shoot where the player clicks (<see cref="Input.MousePosition"/>) or where the view's centre is.
/// </summary>
public static partial class Camera
{
    /// <summary>The game's view in pixels (the editor's viewport, the game's window); (0, 0) before the first frame.</summary>
    public static Vector2 ViewSize => InternalCalls.CameraViewSize();

    /// <summary>
    /// The ray through <paramref name="screenPosition"/> (pixels from the view's top-left corner) from the primary camera as it is now:
    /// <paramref name="origin"/> in world units (the camera's position for a perspective camera), <paramref name="direction"/> of length 1.
    /// False without a primary camera. Then e.g. <c>VoxelWorld.Raycast(origin, direction, ...)</c> or <c>Physics.Raycast</c>.
    /// </summary>
    public static bool ScreenPointToRay(Vector2 screenPosition, out Vector3d origin, out Vector3 direction) =>
        InternalCalls.CameraScreenPointToRay(screenPosition, out origin, out direction);

    /// <summary>
    /// The primary camera's vertical field of view in degrees (a perspective camera): a zoom when aiming, a wider view when running.
    /// </summary>
    public static float FieldOfView
    {
        get => InternalCallsGame.GetFieldOfView();
        set => InternalCallsGame.SetFieldOfView(value);
    }

    /// <summary>
    /// The vertical field of view, in degrees, of the meshes marked First Person (the hands and the weapon of the one who plays), whatever
    /// the camera's own is. Narrower than the camera's: bigger and less stretched. 0: the camera's.
    /// </summary>
    public static float FirstPersonFieldOfView { get => InternalCallsGame.GetFirstPerson(0); set => InternalCallsGame.SetFirstPerson(0, value); }

    /// <summary>0.01 .. 1: how near those meshes are pulled to the camera. They look the same, but do not reach into walls.</summary>
    public static float FirstPersonScale { get => InternalCallsGame.GetFirstPerson(1); set => InternalCallsGame.SetFirstPerson(1, value); }

    /// <summary>Where a point of a First Person mesh is drawn: a muzzle's flash belongs here, not at the socket's own place.</summary>
    public static Vector3d ToFirstPerson(Vector3d at) => InternalCallsGame.ToFirstPerson(at);
}
