namespace Nox;

/// <summary>
/// The entity's light -- point, spot, directional, rectangle or disc: whichever it has. A muzzle flash:
/// <c>GetComponent&lt;LightComponent&gt;().Intensity = 40</c>, eased back to 0 (a light of intensity 0 costs nothing).
/// </summary>
public sealed class LightComponent : Component
{
    internal override ComponentType Type => ComponentType.Light;

    public Color Color
    {
        get => InternalCallsGame.GetLight(EntityID) is var light ? new Color(light.Color.X, light.Color.Y, light.Color.Z) : default;
        set => InternalCallsGame.SetLight(EntityID, 1, value.R, value.G, value.B);
    }

    /// <summary>As in the editor: its brightness (a rectangle's or disc's is that of its surface).</summary>
    public float Intensity
    {
        get => InternalCallsGame.GetLight(EntityID).Intensity;
        set => InternalCallsGame.SetLight(EntityID, 2, value, 0.0f, 0.0f);
    }

    /// <summary>How far it reaches, in world units (0 for a rectangle or disc: unlimited; a directional light has none).</summary>
    public float Range
    {
        get => InternalCallsGame.GetLight(EntityID).Range;
        set => InternalCallsGame.SetLight(EntityID, 3, value, 0.0f, 0.0f);
    }

    /// <summary>How much it brightens volumetric fog and local fog volumes (1 as usual, 0 surfaces only). A lamp close to the camera, such as a
    /// flashlight, shows as a glowing spot in the haze: give it little or none. Rectangle and disc lights do not light the fog.</summary>
    public float VolumetricScattering
    {
        get => InternalCallsGame.GetLight(EntityID).Scattering;
        set => InternalCallsGame.SetLight(EntityID, 5, value, 0.0f, 0.0f);
    }

    /// <summary>A spot light's cone in degrees from its axis: full brightness inside the inner angle, none outside the outer.</summary>
    public void SetCone(float innerAngle, float outerAngle) => InternalCallsGame.SetLight(EntityID, 4, innerAngle, outerAngle, 0.0f);
}
