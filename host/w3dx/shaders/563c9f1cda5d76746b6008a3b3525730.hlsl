// The end of the reflections' denoising: YCoCg to linear RGB, nothing below 0, and two masks copied. Written from what
// the game's 563c9f1cda5d76746b6008a3b3525730 does to known inputs (gfx/bench/cs_bench), not from its code.
Texture2D<float4> ycocg : register(t0);
Texture2D<float> mask : register(t4);
Texture2D<float> other : register(t5);
RWTexture2D<float4> rgb_out : register(u0);
RWTexture2D<float> mask_out : register(u2);
RWTexture2D<float> other_out : register(u3);

[numthreads(8, 8, 1)]
void main(uint3 at : SV_DispatchThreadID) {
    float4 c = ycocg[at.xy];
    float t = c.x - c.z;
    rgb_out[at.xy] = float4(max(float3(t + c.y, c.x + c.z, t - c.y), 0), c.w);
    mask_out[at.xy] = mask[at.xy];
    other_out[at.xy] = other[at.xy];
}
