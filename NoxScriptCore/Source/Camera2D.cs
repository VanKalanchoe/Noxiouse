namespace Nox;

public static partial class Camera
{
    /// <summary>
    /// The point of the 2D plane (z = 0) under a point of the screen (pixels from the view's top-left corner, as <see cref="Input.MousePosition"/>);
    /// (0, 0) without a primary camera.
    /// </summary>
    public static Vector2 ScreenToWorld2D(Vector2 screenPosition)
    {
        if (!ScreenPointToRay(screenPosition, out Vector3d origin, out Vector3 direction))
            return default;
        double distance = MathF.Abs(direction.Z) > 1e-6f ? -origin.Z / direction.Z : 0.0;
        return new Vector2((float)(origin.X + direction.X * distance), (float)(origin.Y + direction.Y * distance));
    }

    /// <summary>Where the mouse points in the 2D plane.</summary>
    public static Vector2 MouseWorld2D => ScreenToWorld2D(Input.MousePosition);

    /// <summary>
    /// Where a point of the world is on the screen, in pixels from the view's top-left corner (outside the view: outside of it). (0, 0) without
    /// a primary camera or for a point behind it: <see cref="TryWorldToScreen"/> tells.
    /// </summary>
    public static Vector2 WorldToScreen(Vector3d world) => InternalCalls2D.WorldToScreen(world, out Vector2 screen) ? screen : default;

    public static bool TryWorldToScreen(Vector3d world, out Vector2 screen) => InternalCalls2D.WorldToScreen(world, out screen);
}
