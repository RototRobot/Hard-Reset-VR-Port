// The settings menu: Dear ImGui's triangles into the panel's picture, then
// that panel and the pointer's beam into an eye. Compiled into menu_*.h by
// build_shaders_redux.bat.
cbuffer Panel : register(b0)
{
    float4 corner[4];           // left to right, top to bottom, metres
    row_major float4x4 to_eye;
    float4 colour;              // of the beam; no alpha: the picture
};
Texture2D picture : register(t0);
SamplerState smooth : register(s0);

struct Shape
{
    float4 at : SV_Position;
    float4 tint : COLOR0;
    float2 uv : TEXCOORD0;
};

Shape ui_vs(float2 at : POSITION, float2 uv : TEXCOORD0, float4 tint : COLOR0)
{
    // corner[0].xy is one over half the picture's size.
    Shape s;
    s.at = float4(at.x * corner[0].x - 1, 1 - at.y * corner[0].y, 0, 1);
    s.tint = tint;
    s.uv = uv;
    return s;
}

float4 ui_ps(Shape s) : SV_Target { return s.tint * picture.Sample(smooth, s.uv); }

Shape panel_vs(uint i : SV_VertexID)
{
    Shape s;
    s.at = mul(float4(corner[i].xyz, 1), to_eye);
    s.tint = colour;
    s.uv = float2(i & 1, i >> 1);
    return s;
}

// Colours are already multiplied by their alpha.
float4 panel_ps(Shape s) : SV_Target
{
    return s.tint.a > 0 ? s.tint : picture.Sample(smooth, s.uv);
}
