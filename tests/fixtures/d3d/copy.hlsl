// The compute shader of d3d.c: copies a texture.
Texture2D<float4> from : register(t0);
RWTexture2D<float4> to : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 at : SV_DispatchThreadID) { to[at.xy] = from[at.xy]; }
