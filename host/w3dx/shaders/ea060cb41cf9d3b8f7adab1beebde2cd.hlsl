// The reflections' history made whole: pixels seen for less than three frames are filled from wide around, and the
// brightness of all is kept within what the fast history has around them. Written from what the game's
// ea060cb41cf9d3b8f7adab1beebde2cd does to known inputs (gfx/bench/cs_bench), not from its code, and simpler: 8 samples
// instead of 20, and the surroundings added up once for a group, in squares of 2x2, instead of 80 reads a pixel.
cbuffer Constants : register(b0) { float4 c[64]; };
Texture2D<float4> normal_roughness : register(t1);  // normal in 0..1, longer than 1
Texture2D<float> frames : register(t2);             // frames seen, 63 is 1
Texture2D<float> depth : register(t3);
Texture2D<float4> history : register(t4);           // YCoCg, hit distance
Texture2D<float> fast : register(t5);
RWTexture2D<float4> history_out : register(u0);
RWTexture2D<float> fast_out : register(u1);

static const int R = 4;  // pixels read around the group
groupshared float2 cells[96];  // 8x12 squares of 2x2: the sum of the values and of their squares

static const int2 taps[8] = {int2(1, 0), int2(-1, 0), int2(0, 1), int2(0, -1), int2(2, 1), int2(-2, -1), int2(-1, 2), int2(1, -2)};

float3 position(int2 p, float z) {
    return float3((c[27].xy + c[27].zw * (p + 0.5) * c[37].zw) * z, z);
}

[numthreads(8, 16, 1)]
void main(uint3 at : SV_DispatchThreadID, uint3 group : SV_GroupID, uint3 local : SV_GroupThreadID, uint index : SV_GroupIndex) {
    const int2 last = asint(c[41].zw), corner = int2(group.xy) * int2(8, 16) - R;
    for (uint i = index; i < 96; i += 128) {
        int2 q = corner + int2(i % 8, i / 8) * 2;
        float v00 = fast[clamp(q, 0, last)], v10 = fast[clamp(q + int2(1, 0), 0, last)], v01 = fast[clamp(q + int2(0, 1), 0, last)], v11 = fast[clamp(q + int2(1, 1), 0, last)];
        cells[i] = float2(v00 + v10 + v01 + v11, v00 * v00 + v10 * v10 + v01 * v01 + v11 * v11);
    }
    GroupMemoryBarrierWithGroupSync();

    const int2 p = at.xy;
    if (any(p > last)) return;
    const float z = depth[p];
    if (z > c[44].y) return;

    float4 value = history[p];
    float quick = fast[p];
    const float seen = frames[p] * 63;
    if (seen < 2.5) {
        const float4 nr = normal_roughness[p];
        const float3 n = normalize(nr.xyz * 2 - 1), view = float3(dot(c[8].xyz, n), dot(c[9].xyz, n), dot(c[10].xyz, n));
        const float3 here = position(p, z);
        const float slack = 1 / (0.01 * z), narrow = 1 / (0.1 + 1.2 * nr.w * nr.w);
        const float stride = (2 + 5 * sqrt(nr.w)) / (1 + 0.5 * seen);
        float weights = 0.3 + seen;
        value *= weights;
        for (int t = 0; t < 8; t++) {
            int2 q = p + int2(round(taps[t] * stride));
            if (any(q < 0) || any(q > last)) continue;
            float zq = depth[q];
            float4 o = normal_roughness[q];
            float w = saturate(1 - abs(dot(view, position(q, zq) - here)) * slack)
                    * saturate(1 - (1 - dot(n, normalize(o.xyz * 2 - 1))) * narrow)
                    * saturate(1 - abs(o.w - nr.w) * 8);
            if (w <= 0 || zq > c[44].y) continue;
            w *= 0.3 + min(frames[q] * 63, 8);
            value += history[q] * w; weights += w;
        }
        value /= weights; quick = value.x;
    }

    // The 6x6 around the pixel's square, and that with 8 squares of the 10x10's edge but without its own square.
    const uint cell = local.x / 2 + local.y / 2 * 8;
    float2 middle = 0;
    for (uint m = 1; m < 4; m++) for (uint k = 1; k < 4; k++) middle += cells[cell + m * 8 + k];
    const float2 edge = cells[cell] + cells[cell + 2] + cells[cell + 4] + cells[cell + 16] + cells[cell + 20]
                      + cells[cell + 32] + cells[cell + 34] + cells[cell + 36];
    const float2 ring = (middle + edge - cells[cell + 18]) / 64, near = middle / 36;
    const float2 spread = 1.8 * sqrt(max(float2(ring.y - ring.x * ring.x, near.y - near.x * near.x), 0));
    float y = clamp(value.x, ring.x - spread.x, ring.x + spread.x);
    y = clamp(y, near.x - spread.y, near.x + spread.y);
    history_out[p] = float4(value.x > 1e-6 ? value.xyz * (y / value.x) : float3(y, 0, 0), value.w);
    fast_out[p] = quick;
}
