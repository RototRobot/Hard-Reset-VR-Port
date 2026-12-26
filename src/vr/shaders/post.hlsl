// The last pass over each finished eye: sharpening, then the comfort
// vignette. Compiled into post_ps.h by build_shaders.bat.
sampler2D picture : register(s0);
float4 texel : register(c0);    // one pixel in u and v; sharpening 0..1
float4 lens : register(c1);     // uv to tangents: scale xy, offset xy
float4 ring : register(c2);     // where the dark starts, 1 / its width, amount

float4 main(float2 uv : TEXCOORD0) : COLOR
{
    float3 c = tex2D(picture, uv).rgb;
    float3 n = tex2D(picture, uv - float2(0, texel.y)).rgb;
    float3 s = tex2D(picture, uv + float2(0, texel.y)).rgb;
    float3 w = tex2D(picture, uv - float2(texel.x, 0)).rgb;
    float3 e = tex2D(picture, uv + float2(texel.x, 0)).rgb;
    float3 low = min(c, min(min(n, s), min(w, e)));
    float3 high = max(c, max(max(n, s), max(w, e)));
    // Contrast adaptive: less where the picture is already close to black,
    // white or a hard edge, and never outside the neighbours' range by much.
    float3 room = saturate(min(low, 1 - high) / max(high, 0.004));
    float3 k = sqrt(room) * texel.z * -0.2;
    float3 sharp = saturate((c + (n + s + w + e) * k) / (1 + 4 * k));
    float2 t = uv * lens.xy + lens.zw;
    float dark = smoothstep(0, 1, (length(t) - ring.x) * ring.y) * ring.z;
    return float4(sharp * (1 - dark), 1);
}
