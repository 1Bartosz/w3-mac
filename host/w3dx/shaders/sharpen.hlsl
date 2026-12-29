// The game's "Sharpening" after MetalFX, which has none (host/w3dx/sharpen.hpp). What a pixel differs by from its four
// neighbours is made larger, the less the more contrast there already is: an edge gets no halo and a light no glow.
// Only ratios of colors count, so linear HDR of any exposure is taken as it is.
cbuffer Constants : register(b0) { uint2 size; float strength; };  // 0 to 1
Texture2D<float4> image : register(t0);
RWTexture2D<float4> output : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 at : SV_DispatchThreadID) {
    const int2 p = at.xy, last = int2(size) - 1;
    if (any(p > last)) return;
    const float4 centre = image[p];
    const float3 a = image[int2(max(p.x - 1, 0), p.y)].rgb, b = image[int2(min(p.x + 1, last.x), p.y)].rgb;
    const float3 c = image[int2(p.x, max(p.y - 1, 0))].rgb, d = image[int2(p.x, min(p.y + 1, last.y))].rgb;
    const float3 low = max(min(min(min(a, b), min(c, d)), centre.rgb), 0), high = max(max(max(a, b), max(c, d)), centre.rgb);
    const float3 flat3 = low / max(high, 1e-6);  // 1: no contrast. The channel with the most of it decides for all: no change of hue
    const float flatness = min(flat3.r, min(flat3.g, flat3.b));
    const float w = strength * min(0.25 * flatness, 0.1875);  // of each neighbour; at a quarter the pixel would have none left
    output[p] = float4(max((centre.rgb - w * (a + b + c + d)) / (1 - 4 * w), 0), centre.a);
}
