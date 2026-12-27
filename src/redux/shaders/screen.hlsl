// A flat picture hanging in front of the player, for menus, films and
// loading. Compiled into screen_vs.h and screen_ps.h by build_shaders_redux.bat.
cbuffer Screen : register(b0)
{
    row_major float4x4 to_eye;  // the screen's corners (-1..1) to the lens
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
    const float2 p = float2((i & 1) ? 1 : -1, (i & 2) ? -1 : 1);
    Corner c;
    c.at = mul(float4(p, 0, 1), to_eye);
    c.uv = p * float2(0.5, -0.5) + 0.5;
    return c;
}

float4 ps(Corner c) : SV_Target
{
    return float4(picture.Sample(smooth, c.uv).rgb, 1);
}
