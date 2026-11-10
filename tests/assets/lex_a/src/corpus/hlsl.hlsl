cbuffer Constants : register(b0) {
    float4x4 worldViewProj;
    float4 tint;
};

struct VSInput {
    float3 position : POSITION;
    float2 uv : TEXCOORD0;
};

struct PSInput {
    float4 position : SV_POSITION;
    float2 uv : TEXCOORD0;
};

Texture2D diffuseTex : register(t0);
SamplerState linearSampler : register(s0);

PSInput VS(VSInput input) {
    PSInput output;
    output.position = mul(worldViewProj, float4(input.position, 1.0));
    output.uv = input.uv;
    return output;
}

float4 PS(PSInput input) : SV_Target {
    float4 color = diffuseTex.Sample(linearSampler, input.uv);
    // modulate by tint
    return color * tint;
}
