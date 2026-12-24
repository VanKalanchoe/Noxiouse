#pragma once

#include <algorithm>

#include <glm/glm.hpp>

namespace Nox
{
    // What a screen-space UI document looks like as one picture (UIDocumentComponent's "Screen Effect"; what a Retainer Box with an
    // effect material does in Unreal): the document is drawn into a layer of its own and that goes over the game bent, glowing, torn.
    // Renderer::addGameUIPass, UIScreenEffect.slang.
    struct UIScreenEffect
    {
        float Curvature = 0.0f;  // -1 .. 1: above 0 the glass bends around the viewer (the inside of a visor), below 0 away (an old screen)
        float Glow = 0.0f;       // 0 .. 4: light around everything drawn
        float ColorSplit = 0.0f; // pixels (at 1080 lines) red and blue drift apart at the screen's edges
        float Tear = 0.0f;       // 0 .. 1: strips of the picture jump sideways, another set 24 times a second
        float Scanlines = 0.0f;  // 0 .. 1: how dark the lines between the lines are
        float Shade = 0.0f;      // 0 .. 1: the game behind the writing gets darker (it reads on bright floors)
        float Time = 0.0f;       // seconds, for the tearing (GameUIManager's)

        bool Active() const
        {
            return Curvature != 0.0f || Glow > 0.0f || ColorSplit > 0.0f || Tear > 0.0f || Scanlines > 0.0f || Shade > 0.0f;
        }

        // Which point of the document is seen at a point of the screen (pixels of the view). The shader's source_at does the same.
        glm::vec2 SourceAt(const glm::vec2& position, const glm::vec2& size) const
        {
            const glm::vec2 half = glm::max(size * 0.5f, glm::vec2(0.5f)), d = position / half - 1.0f;
            return half * (1.0f + d * Stretch(d));
        }

        // The other way: where on the screen a point of the document is seen.
        glm::vec2 ScreenAt(const glm::vec2& source, const glm::vec2& size) const
        {
            const glm::vec2 half = glm::max(size * 0.5f, glm::vec2(0.5f)), wanted = source / half - 1.0f;
            glm::vec2 d = wanted;
            for (int i = 0; i < 48; ++i) // (a handful of steps, more only at the corners of the strongest bend)
            {
                const glm::vec2 next = wanted / Stretch(d);
                const bool there = glm::distance(next, d) < 1e-5f;
                d = next;
                if (there)
                    break;
            }
            return half * (1.0f + d);
        }

    private:
        glm::vec2 Stretch(const glm::vec2& d) const
        {
            const glm::vec2 dd = glm::min(d * d, glm::vec2(4.0f));
            return 1.0f - 0.1f * std::clamp(Curvature, -1.0f, 1.0f) * glm::vec2(0.25f * dd.x + 1.35f * dd.y, 1.55f * dd.x);
        }
    };
}
