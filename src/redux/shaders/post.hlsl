// The last passes over each finished eye, as in the mod for the first Hard
// Reset (src/vr/shaders): the game's radial blur at the edges of the view
// only; then sharpening and the comfort vignette. Compiled into post_*.h by
// build_shaders_redux.bat.
cbuffer Post : register(b0)
{
    float4 texel;               // one pixel in u and v; sharpening 0..1
    float4 lens;                // uv to tangents: scale xy, offset xy
    float4 ring;                // where it starts, 1 / its width, how much
};
Texture2D picture : register(t0);
SamplerState smooth : register(s0);

struct Corner
{
    float4 at : SV_Position;
    float2 uv : TEXCOORD0;
};

Corner vs(uint i : SV_VertexID)
{
    Corner c;
    c.uv = float2(i & 1, i >> 1);
    c.at = float4(c.uv.x * 2 - 1, 1 - c.uv.y * 2, 0, 1);
    return c;
}

float4 blur_ps(Corner c) : SV_Target
{
    float2 t = c.uv * lens.xy + lens.zw;
    // Towards straight ahead, further the nearer to the edge.
    float2 step = -t * smoothstep(0, 1, (length(t) - ring.x) * ring.y) *
                  ring.z / lens.xy / 13;
    float3 sum = 0;
    for (int i = 0; i < 14; ++i)
        sum += picture.SampleLevel(smooth, c.uv + step * i, 0).rgb;
    return float4(sum / 14, 1);
}

float4 last_ps(Corner p) : SV_Target
{
    const int3 at = int3(p.at.xy, 0);
    float3 c = picture.Load(at).rgb;
    float3 n = picture.SampleLevel(smooth, p.uv - float2(0, texel.y), 0).rgb;
    float3 s = picture.SampleLevel(smooth, p.uv + float2(0, texel.y), 0).rgb;
    float3 w = picture.SampleLevel(smooth, p.uv - float2(texel.x, 0), 0).rgb;
    float3 e = picture.SampleLevel(smooth, p.uv + float2(texel.x, 0), 0).rgb;
    float3 low = min(c, min(min(n, s), min(w, e)));
    float3 high = max(c, max(max(n, s), max(w, e)));
    // Contrast adaptive: less where the picture is already close to black,
    // white or a hard edge, and never outside the neighbours' range by much.
    float3 room = saturate(min(low, 1 - high) / max(high, 0.004));
    float3 k = sqrt(room) * texel.z * -0.2;
    float3 sharp = saturate((c + (n + s + w + e) * k) / (1 + 4 * k));
    float2 t = p.uv * lens.xy + lens.zw;
    float dark = smoothstep(0, 1, (length(t) - ring.x) * ring.y) * ring.z;
    return float4(sharp * (1 - dark), 1);
}
