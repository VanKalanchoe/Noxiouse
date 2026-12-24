// The push constant of UIScreenEffect.slang, for the shader and Renderer::addGameUIPass. (Not in shaderIO.h: every shader reads that.)
#pragma once
#ifndef __SLANG__
#include <cstdint>
namespace shaderio
{
#endif
struct PushConstantUIScreenEffect
{
    uint32_t sourceIndex;  // sampled (heap offset included): the layer (fragMain), the picture to halve (downMain)
    uint32_t outputIndex;  // storage slot (downMain)
    uint32_t glowIndex0;   // sampled: the layer at a quarter, an eighth and a sixteenth of its size
    uint32_t glowIndex1;
    uint32_t glowIndex2;
    float width;           // of the output
    float height;
    float curvature;
    float glow;
    float colorSplit;
    float tear;
    float scanlines;
    float shade;
    float time;
};
#ifndef __SLANG__
}
#endif
