// The game's radial blur (sprinting, explosions), at the edges of the view
// only. Compiled into blur_ps.h by build_shaders.bat.
sampler2D picture : register(s0);
float4 lens : register(c1);     // uv to tangents: scale xy, offset xy
float4 ring : register(c2);     // where it starts, 1 / its width, how far

float4 main(float2 uv : TEXCOORD0) : COLOR
{
    float2 t = uv * lens.xy + lens.zw;
    // Towards straight ahead, further the nearer to the edge.
    float2 step = -t * smoothstep(0, 1, (length(t) - ring.x) * ring.y) *
                  ring.z / lens.xy / 13;
    float3 sum = 0;
    for (int i = 0; i < 14; ++i)
        sum += tex2D(picture, uv + step * i).rgb;
    return float4(sum / 14, 1);
}
