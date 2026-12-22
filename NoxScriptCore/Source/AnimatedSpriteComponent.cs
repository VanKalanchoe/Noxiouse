using P = Nox.InternalCalls2D.Property2D;
using T = Nox.InternalCalls2D.Text2D;

namespace Nox;

/// <summary>
/// Plays the animations of a Sprite Frames asset on the entity's Sprite Renderer. A frame's event, and "finished:&lt;animation&gt;" when one
/// that does not loop has ended, arrive in the entity's scripts: <c>OnAnimationEvent(string name)</c>.
/// </summary>
public sealed class AnimatedSpriteComponent : Component
{
    internal override ComponentType Type => ComponentType.AnimatedSprite;

    /// <summary>
    /// Plays an animation from its start. The one already playing goes on (call it every frame), unless <paramref name="restart"/>.
    /// A name the Sprite Frames do not have is reported once in the log.
    /// </summary>
    public void Play(string animation, bool restart = false) => InternalCalls2D.PlayAnimation(EntityID, animation, restart);

    /// <summary>Stops at the frame it shows; no finished event. <see cref="Play"/> starts from the beginning again.</summary>
    public void Stop() => InternalCalls2D.StopAnimation(EntityID);

    /// <summary>False once stopped, or when an animation that does not loop has ended.</summary>
    public bool IsPlaying => InternalCalls2D.GetBool(EntityID, P.AnimatedPlaying);

    /// <summary>The animation shown. Setting it is <see cref="Play"/>.</summary>
    public string Animation
    {
        get => InternalCalls2D.GetText(EntityID, T.AnimatedAnimation);
        set => Play(value);
    }

    public bool HasAnimation(string animation) => InternalCalls2D.HasAnimation(EntityID, animation);

    /// <summary>The frame shown, from 0.</summary>
    public int Frame
    {
        get => InternalCalls2D.GetInt(EntityID, P.AnimatedFrame);
        set => InternalCalls2D.Set(EntityID, P.AnimatedFrame, value);
    }

    /// <summary>Frames of the current animation (0 until the Sprite Frames have loaded).</summary>
    public int FrameCount => InternalCalls2D.GetInt(EntityID, P.AnimatedFrameCount);

    /// <summary>1: as made; 2: twice as fast; negative: backwards.</summary>
    public float SpeedScale
    {
        get => InternalCalls2D.GetFloat(EntityID, P.AnimatedSpeed);
        set => InternalCalls2D.Set(EntityID, P.AnimatedSpeed, value);
    }

    /// <summary>Other pictures: a Sprite Frames asset ("Sprites/Player.nspriteframes"). The animation of the same name goes on.</summary>
    public bool SetFrames(string assetPath) => InternalCalls2D.SetText(EntityID, T.AnimatedFrames, assetPath);
}
