// Bred4 visual sample for the HLSL grammar.
cbuffer FrameConstants : register(b0)
{
    float4x4 view_proj;
    float4 tint;
    float time;
};

struct VSInput
{
    float3 position : POSITION;
    float2 uv : TEXCOORD0;
};

struct PSInput
{
    float4 position : SV_POSITION;
    float2 uv : TEXCOORD0;
};

Texture2D albedo : register(t0);
SamplerState sampler_linear : register(s0);

PSInput vs_main(VSInput input)
{
    PSInput output;
    output.position = mul(view_proj, float4(input.position, 1.0));
    output.uv = input.uv;
    return output;
}

float4 ps_main(PSInput input) : SV_Target
{
    float4 color = albedo.Sample(sampler_linear, input.uv);
    if (color.a < 0.1)
        discard;
    return color * tint + float4(time, 0, 0, 0);
}
