// The high visibility crosshair: the shape of the game's, in one colour. See
// bright_cross.h. Compiled into cross_ps.h by build_shaders.bat.
sampler2D symbols : register(s0);
float4 colour : register(c0);   // w: how much more solid

float4 main(float4 own : COLOR0, float2 uv : TEXCOORD0) : COLOR
{
    // Some have a faint glass in them, 0.06: only the lines.
    return float4(colour.rgb, saturate((tex2D(symbols, uv).a - 0.08) * colour.a) * own.a);
}
