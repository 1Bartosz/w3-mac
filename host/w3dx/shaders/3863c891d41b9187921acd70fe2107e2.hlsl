// The last blur of the reflections: wide where the history is short, next to nothing where it is long. Written from what
// the game's 3863c891d41b9187921acd70fe2107e2 does to known inputs (gfx/bench/cs_bench), not from its code; the numbers
// are fitted to its answers. 3 samples instead of 8. 3b7b52d9….hlsl is the same with KEEPS_HISTORY.
cbuffer Constants : register(b0) { float4 c[64]; };
Texture2D<half4> normal_roughness : register(t1);  // normal in 0..1, longer than 1
Texture2D<half> frames : register(t2);             // frames seen, 63 is 1
Texture2D<float> depth : register(t3);
Texture2D<half4> image : register(t4);             // YCoCg, hit distance
RWTexture2D<half4> normal_out : register(u0);      // for the next frame
RWTexture2D<half4> image_out : register(u1);
#ifdef KEEPS_HISTORY
RWTexture2D<uint> frames_out : register(u2);       // both of its counts, 6 bits each
RWTexture2D<half4> copy_out : register(u3);         // the image once more
#endif

#define TURN(a) half2(cos(a * 0.3926991), sin(a * 0.3926991))  // sixteenths
static const half2 turns[4] = {TURN(0), TURN(2), TURN(3), TURN(1)};
static const half2 taps[3] = {half2(0.6, 0), half2(-0.5, 0.87), half2(-0.65, -1.13)};
static const half fall[3] = {0.95, 0.85, 0.7};  // with the distance

void put(int2 p, half4 value) {
    image_out[p] = value;
#ifdef KEEPS_HISTORY
    frames_out[p] = 65 * uint(min(floor(float(frames[p]) * 63 + 1.5), c[46].x));  // 32 bits: 20.506 is 20.5 in 16
    copy_out[p] = value;
#endif
}

half bell(half x) { x = saturate(1 - x); return x * x; }

[numthreads(8, 16, 1)]
void main(uint3 at : SV_DispatchThreadID) {
    const int2 p = at.xy, last = asint(c[41].zw);
    if (any(p > last)) return;
    const float z = depth[p];
    if (z > c[44].y) return;
    const half4 nr = normal_roughness[p], centre = image[p];
    normal_out[p] = nr;
    const half seen = frames[p] * 63, r = nr.w, r2 = r * r;
    const half3 n = normalize(nr.xyz * 2 - 1);

    // z times (lean + slope * offset) is the distance of the plane through a pixel, along the normal
    const float3 v = float3(dot(c[8].xyz, n), dot(c[9].xyz, n), dot(c[10].xyz, n));
    const float2 slope = v.xy * c[27].zw * c[37].zw / 0.0241;
    const float lean = dot(v, float3(c[27].xy + c[27].zw * (p + 0.5) * c[37].zw, 1)) / 0.0241;
    const half narrow = 0.03 + 0.97 / (1 + 0.28 * seen);
    const half per_normal = (0.36 + 0.64 * r2) / (0.145 * r2 * narrow * narrow + 0.0005);
    const half per_roughness = 1 / (0.01 + 0.078 * r), per_distance = 2.05 + 0.5 * seen + 0.06 * seen * seen;

    // The nearer what is reflected, for the distance of the surface, the less blur. The very rough reflect less far.
    const half r4 = r2 * r2, reach = sqrt(centre.w * half(c[30].x / z + c[30].y) / (1 + 2.45 * r4 * r4));
    const half radius = min(11.1 * sqrt(2 * r) * saturate(8 * r) * min(1, 0.117 + 7.57 / (1 + seen)), 50 * reach);
    // With a full history the game's own blur leaves the pixel as it is.
    if (seen > 28) { put(p, centre); return; }
    // Another turn for each pixel of 2x2, the next frame turned further. More turns cost a lot: the samples of a group
    // then lie in more places than the texture cache holds.
    const half2 turn = mul(half2x2(c[26].xy, c[26].zw), turns[(p.x & 1) + 2 * (p.y & 1)]) * radius;
    const float invz = 1 / z;

    half4 sum = centre;
    half weights = 1;
    [unroll] for (int i = 0; i < 3; i++) {
        const int2 q = clamp(p + int2(round(half2(taps[i].x * turn.x - taps[i].y * turn.y, taps[i].x * turn.y + taps[i].y * turn.x))), 0, last);
        const half4 value = image[q], o = normal_roughness[q];
        const half d = depth[q] * invz * (lean + dot(slope, q - p)) - lean;
        const half h = abs(value.w - centre.w) * per_distance, s = (o.w - r) * per_roughness;
        const half w = fall[i] * bell(d * d) * bell(s * s) * bell((1 - dot(n, normalize(o.xyz * 2 - 1))) * per_normal) / (1 + h + 1.2 * h * h);
        sum += value * w; weights += w;
    }
    put(p, sum / weights);
}
