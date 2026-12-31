// The high visibility crosshair: the shape of the game's, in one colour. See
// bright_cross.h. Takes what the game's own vertex shader for the HUD gives.
Texture2D symbols : register(t0);
SamplerState filtered : register(s3);     // the game's
cbuffer Look : register(b13)
{
    float4 colour;                      // w: how much more solid
};

float4 ps(float4 at : SV_Position, float4 own : COLOR0, float4 uv : TEXCOORD0) : SV_Target
{
    // Some have a faint glass in them, 0.06: only the lines.
    return float4(colour.rgb, saturate((symbols.Sample(filtered, uv.xy).a - 0.08) * colour.a) * own.a);
}
