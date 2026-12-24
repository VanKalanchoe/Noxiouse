namespace Nox;

/// <summary>
/// The entity's Post Process Volume: a look for the whole picture. Several can lie over each other, the higher <see cref="Priority"/> on
/// top, each as strong as its <see cref="BlendWeight"/> -- a second volume without colour, faded in while the player is nearly dead:
/// <c>volume.BlendWeight = 1 - health * 3</c>. Its other settings are made in the editor.
/// </summary>
public sealed class PostProcessVolumeComponent : Component
{
    internal override ComponentType Type => ComponentType.PostProcessVolume;

    public bool Enabled { get => InternalCallsGame.GetPostProcess(EntityID, 1) != 0; set => InternalCallsGame.SetPostProcess(EntityID, 1, value ? 1 : 0); }

    /// <summary>0 .. 1: how much of it there is over the volumes below it.</summary>
    public float BlendWeight { get => InternalCallsGame.GetPostProcess(EntityID, 2); set => InternalCallsGame.SetPostProcess(EntityID, 2, value); }

    /// <summary>-100 .. 100: the higher one lies on top.</summary>
    public int Priority { get => (int)InternalCallsGame.GetPostProcess(EntityID, 3); set => InternalCallsGame.SetPostProcess(EntityID, 3, value); }

    /// <summary>1: as it is, 0: black and white.</summary>
    public float Saturation { get => InternalCallsGame.GetPostProcess(EntityID, 4); set => InternalCallsGame.SetPostProcess(EntityID, 4, value); }
    public float Contrast { get => InternalCallsGame.GetPostProcess(EntityID, 5); set => InternalCallsGame.SetPostProcess(EntityID, 5, value); }
    public float Vignette { get => InternalCallsGame.GetPostProcess(EntityID, 6); set => InternalCallsGame.SetPostProcess(EntityID, 6, value); }
    public float FilmGrain { get => InternalCallsGame.GetPostProcess(EntityID, 7); set => InternalCallsGame.SetPostProcess(EntityID, 7, value); }
    public float ChromaticAberration { get => InternalCallsGame.GetPostProcess(EntityID, 8); set => InternalCallsGame.SetPostProcess(EntityID, 8, value); }
}
