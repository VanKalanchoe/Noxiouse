namespace Nox;

/// <summary>
/// How a screen-space UI document goes over the game as one picture (<see cref="UIDocumentComponent.Effect"/>). Everything at 0: as it is.
/// </summary>
/// <param name="Curvature">-1 .. 1: above 0 the glass bends around the viewer (a visor from inside), below 0 away (an old screen).
/// Clicks land where the button is seen.</param>
/// <param name="Glow">0 .. 4: light around everything drawn.</param>
/// <param name="ColorSplit">Pixels (on a screen of 1080 lines) red and blue drift apart at the edges.</param>
/// <param name="Tear">0 .. 1: strips of the picture jump sideways.</param>
/// <param name="Scanlines">0 .. 1: dark lines across it.</param>
/// <param name="Shade">0 .. 1: the game behind the writing gets darker.</param>
public readonly record struct UIScreenEffect(float Curvature = 0, float Glow = 0, float ColorSplit = 0, float Tear = 0, float Scanlines = 0, float Shade = 0);
