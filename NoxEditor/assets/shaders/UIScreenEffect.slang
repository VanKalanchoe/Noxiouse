#include "shaderIO.h"
#include "UIScreenEffectIO.h"

// A UI document as one picture over the game (Nox::UIScreenEffect; Renderer::addGameUIPass): the document was drawn into a layer of its
// own (colour times coverage, coverage). downMain halves it a few times, those are the glow and the shade; fragMain draws the layer
// over the screen, bent, torn and split, blended One / OneMinusSrcAlpha -- so the glow, which covers nothing, adds light.

[shader("compute")]
[numthreads(8, 8, 1)]
void downMain(uint3 id : SV_DispatchThreadID, uniform PushConstantUIScreenEffect push)
{
    const float2 size = float2(push.width, push.height);
    if (any(float2(id.xy) >= size))
        return;
    Texture2D source = Texture2D.Handle(uint2(push.sourceIndex, 0));
    SamplerState linearClamp = SamplerState.Handle(uint2(SamplerIndex::SAMPLER_LINEAR_CLAMP, 0));
    const float2 uv = (float2(id.xy) + 0.5) / size;
    const float2 t = 0.5 / size; // one texel of the source
    // Thirteen taps over six by six texels: a moving line does not flicker in the small pictures.
    float4 sum = source.SampleLevel(linearClamp, uv, 0.0) * 0.125;
    sum += (source.SampleLevel(linearClamp, uv + float2(-t.x, -t.y), 0.0) + source.SampleLevel(linearClamp, uv + float2(t.x, -t.y), 0.0) +
            source.SampleLevel(linearClamp, uv + float2(-t.x, t.y), 0.0) + source.SampleLevel(linearClamp, uv + float2(t.x, t.y), 0.0)) * 0.125;
    sum += (source.SampleLevel(linearClamp, uv + float2(-2.0 * t.x, 0.0), 0.0) + source.SampleLevel(linearClamp, uv + float2(2.0 * t.x, 0.0), 0.0) +
            source.SampleLevel(linearClamp, uv + float2(0.0, -2.0 * t.y), 0.0) + source.SampleLevel(linearClamp, uv + float2(0.0, 2.0 * t.y), 0.0)) * 0.0625;
    sum += (source.SampleLevel(linearClamp, uv + float2(-2.0 * t.x, -2.0 * t.y), 0.0) + source.SampleLevel(linearClamp, uv + float2(2.0 * t.x, -2.0 * t.y), 0.0) +
            source.SampleLevel(linearClamp, uv + float2(-2.0 * t.x, 2.0 * t.y), 0.0) + source.SampleLevel(linearClamp, uv + float2(2.0 * t.x, 2.0 * t.y), 0.0)) * 0.03125;
    RWTexture2D<float4> output = RWTexture2D<float4>.Handle(uint2(push.outputIndex, 0));
    output[id.xy] = sum;
}

struct VSOutput
{
    float4 pos : SV_Position;
};

[shader("vertex")]
VSOutput vertMain(uint vertexID : SV_VertexID)
{
    static const float2 positions[3] = { float2(-1.0, -1.0), float2(3.0, -1.0), float2(-1.0, 3.0) };
    VSOutput output;
    output.pos = float4(positions[vertexID], 0.0, 1.0);
    return output;
}

// From the middle of the screen (-1 .. 1) to the place in the document seen there: UIScreenEffect::SourceAt (a click goes the same way).
float2 source_at(float2 d, float curvature)
{
    const float2 dd = min(d * d, 4.0);
    return d * (1.0 - 0.1 * curvature * float2(0.25 * dd.x + 1.35 * dd.y, 1.55 * dd.x));
}

float hash(float2 p)
{
    const float3 q = frac(float3(p.xyx) * 0.1031);
    const float3 r = q + dot(q, q.yzx + 33.33);
    return frac((r.x + r.y) * r.z);
}

// How far the strip at a height (0 .. 1) jumps: thick and thin strips, about every second one, new ones 24 times a second.
float torn(float height, float time)
{
    const float beat = floor(time * 24.0);
    const float thick = floor(height * 27.0 + hash(float2(beat, 1.7)) * 9.0), thin = floor(height * 110.0 + hash(float2(beat, 5.1)) * 9.0);
    const float a = hash(float2(thick, beat)), b = hash(float2(thin, beat + 57.0));
    return (a > 0.5 ? (a - 0.75) * 4.0 : 0.0) * 0.012 + (b > 0.7 ? (b - 0.85) * 6.67 : 0.0) * 0.007;
}

float4 layer(Texture2D source, SamplerState samp, float2 d)
{
    return any(abs(d) > 1.0) ? float4(0.0) : source.SampleLevel(samp, d * 0.5 + 0.5, 0.0);
}

float4 tent(uint index, SamplerState samp, float2 uv)
{
    Texture2D source = Texture2D.Handle(uint2(index, 0));
    float width, height;
    source.GetDimensions(width, height);
    const float2 t = 1.0 / float2(width, height);
    float4 sum = source.SampleLevel(samp, uv, 0.0) * 4.0;
    sum += (source.SampleLevel(samp, uv + float2(t.x, 0.0), 0.0) + source.SampleLevel(samp, uv - float2(t.x, 0.0), 0.0) +
            source.SampleLevel(samp, uv + float2(0.0, t.y), 0.0) + source.SampleLevel(samp, uv - float2(0.0, t.y), 0.0)) * 2.0;
    sum += source.SampleLevel(samp, uv + t, 0.0) + source.SampleLevel(samp, uv - t, 0.0) +
           source.SampleLevel(samp, uv + float2(t.x, -t.y), 0.0) + source.SampleLevel(samp, uv + float2(-t.x, t.y), 0.0);
    return sum / 16.0;
}

[shader("fragment")]
float4 fragMain(VSOutput input, uniform PushConstantUIScreenEffect push) : SV_Target0
{
    Texture2D source = Texture2D.Handle(uint2(push.sourceIndex, 0));
    SamplerState linearClamp = SamplerState.Handle(uint2(SamplerIndex::SAMPLER_LINEAR_CLAMP, 0));
    const float2 size = float2(push.width, push.height);
    float2 d = source_at(input.pos.xy / size * 2.0 - 1.0, push.curvature);
    d.x += torn(d.y * 0.5 + 0.5, push.time) * push.tear * 2.0;

    // Most of a HUD is empty: where the widest glow holds nothing at all -- it reaches further than anything below, and these four
    // samples touch the same texels as its tent -- there is nothing to draw.
    if (push.glow > 0.0 || push.shade > 0.0)
    {
        Texture2D widest = Texture2D.Handle(uint2(push.glowIndex2, 0));
        float width, height;
        widest.GetDimensions(width, height);
        const float2 t = 1.0 / float2(width, height), at = d * 0.5 + 0.5;
        if (all(widest.SampleLevel(linearClamp, at + t, 0.0) + widest.SampleLevel(linearClamp, at - t, 0.0) +
                widest.SampleLevel(linearClamp, at + float2(t.x, -t.y), 0.0) + widest.SampleLevel(linearClamp, at + float2(-t.x, t.y), 0.0) <= 0.0))
            discard;
    }

    float4 color = layer(source, linearClamp, d);
    const float split = push.colorSplit * 2.0 / 1080.0 * size.y / size.x;
    if (split > 0.0)
    {
        const float4 red = layer(source, linearClamp, d * (1.0 + split)), blue = layer(source, linearClamp, d * (1.0 - split));
        color = float4(red.r, color.g, blue.b, max(color.a, max(red.a, blue.a)));
    }
    if (push.scanlines > 0.0) // six pixels at 1080 lines: four bright, two dark; softened, or they shimmer where the glass bends
    {
        const float lines = (d.y * 0.5 + 0.5) * 180.0, wave = abs(frac(lines) - 0.5) * 2.0, soft = max(fwidth(lines) * 2.0, 0.15);
        color.rgb *= 1.0 - push.scanlines * smoothstep(0.667 - soft, 0.667 + soft, wave);
    }
    if (push.glow > 0.0 || push.shade > 0.0)
    {
        const float2 uv = d * 0.5 + 0.5;
        const float4 near = tent(push.glowIndex0, linearClamp, uv), middle = tent(push.glowIndex1, linearClamp, uv), far = tent(push.glowIndex2, linearClamp, uv);
        const float shade = saturate((middle.a + far.a) * 1.6) * push.shade * (1.0 - color.a);
        // (less light on the writing itself: its colour stays, instead of going to white)
        color.rgb += (near.rgb * 0.5 + middle.rgb * 0.45 + far.rgb * 0.4) * push.glow * (1.0 - 0.75 * color.a);
        color.a += shade;
    }
    if (color.a <= 0.0005 && max(color.r, max(color.g, color.b)) <= 0.0005)
        discard;
    return color;
}
