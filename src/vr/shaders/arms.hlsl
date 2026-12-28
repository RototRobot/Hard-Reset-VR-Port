// The player's arms, drawn into the engine's own two passes over what is
// solid: first normals and depth, by which it then makes the light, and later
// the colour. Registers that arms.cpp does not set still hold what the engine
// has just set there. Compiled into arms_*.h by build_shaders.bat.
float4 to_screen[4] : register(c0);
float4 to_camera[3] : register(c4);
float4 fog : register(c12);             // engine: by distance; moods
float4 fog_height : register(c13);      // engine
float4 bone[219] : register(c28);

struct In
{
    float4 at : POSITION;
    float3 normal : NORMAL;
    float4 tangent : TANGENT;           // w: which way the third axis goes
    float2 uv : TEXCOORD0;
    float4 weight : BLENDWEIGHT;
    float4 which : BLENDINDICES;
};

struct Out
{
    float4 at : POSITION;
    float2 uv : TEXCOORD0;
    float2 depth : TEXCOORD1;
    float4 fog : TEXCOORD2;
    float3 x : TEXCOORD5, y : TEXCOORD6, z : TEXCOORD7;
};

Out place(In v)
{
    float4 r[3] = { (float4)0, (float4)0, (float4)0 };
    int4 b = (int4)(v.which * 3 + 0.5);
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 3; ++j)
            r[j] += bone[b[i] + j] * v.weight[i];
    float4 at = float4(dot(r[0], v.at), dot(r[1], v.at), dot(r[2], v.at), 1);
    float3 n = float3(dot(r[0].xyz, v.normal), dot(r[1].xyz, v.normal), dot(r[2].xyz, v.normal));
    float3 t = float3(dot(r[0].xyz, v.tangent.xyz), dot(r[1].xyz, v.tangent.xyz),
                      dot(r[2].xyz, v.tangent.xyz));
    float3 s = cross(n, t) * v.tangent.w;
    Out o;
    o.at = float4(dot(to_screen[0], at), dot(to_screen[1], at), dot(to_screen[2], at),
                  dot(to_screen[3], at));
    o.uv = v.uv;
    o.depth = o.at.zw;
    float3x3 turn = { to_camera[0].xyz, to_camera[1].xyz, to_camera[2].xyz };
    float3 vt = mul(turn, t), vs = mul(turn, s), vn = mul(turn, n);
    o.x = float3(vt.x, vs.x, vn.x);
    o.y = float3(vt.y, vs.y, vn.y);
    o.z = float3(vt.z, vs.z, vn.z);
    o.fog = float4(o.at.z * fog.x + fog.y, at.z * fog_height.xy + fog_height.zw,
                   dot(to_camera[2], at) * fog.z + fog.w);
    return o;
}

sampler2D bumps : register(s4);

float4 normals(Out v) : COLOR
{
    float3 n = normalize(tex2D(bumps, v.uv).xyz * 2 - 1);
    n = normalize(float3(dot(n, v.x), dot(n, v.y), dot(n, v.z)));
    return float4(v.depth.x / v.depth.y * 0.5, n.xy * 0.5 + 0.5, n.z >= 0 ? 1 : 0);
}

sampler2D skin : register(s0);
sampler2D shine : register(s2);
sampler2D glow : register(s6);
sampler2D light : register(s13);        // engine
float4 ambient : register(c0);          // engine, as all down to c59
float4 fog_colour : register(c41);
float4 pixel : register(c42);
float4 half_pixel : register(c43);
float4 fog_low : register(c55);
float4 fog_high : register(c56);
float4 fog_most : register(c57);
float4 mood_near : register(c58);
float4 mood_far : register(c59);
float4 how : register(c10);             // shine, glow

float4 colours(Out v, float2 at : VPOS) : COLOR
{
    float4 l = tex2D(light, at * pixel.xy + half_pixel.xy) * 8;
    float3 s = tex2D(shine, v.uv).rgb * how.x * l.w /
               max(dot(l.rgb, float3(0.2126, 0.7152, 0.0722)), 0.0001);
    float3 c = (l.rgb + ambient.rgb) * tex2D(skin, v.uv).rgb + l.rgb * s +
               tex2D(glow, v.uv).rgb * how.y;
    float high = max(v.fog.y, v.fog.z);
    float2 clear = max(saturate(exp(-float2(v.fog.x, high))), fog_most.xy);
    c = lerp(fog_colour.rgb, c, clear.x);
    c = lerp(v.fog.z >= high ? fog_high.rgb : fog_low.rgb, c, clear.y);
    c *= lerp(mood_near.rgb, mood_far.rgb, saturate(v.fog.w));
    return float4(c * 0.25, 0);
}
