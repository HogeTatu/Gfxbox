cbuffer LineConstants : register(b0) {
    row_major float4x4 viewProj;
    float4 lineColor;
};

struct VSInput {
    float3 position : POSITION;
};

struct PSInput {
    float4 position : SV_POSITION;
};

PSInput VSMain(VSInput input) {
    PSInput output;
    output.position = mul(float4(input.position, 1.0f), viewProj);
    return output;
}

float4 PSMain(PSInput input) : SV_TARGET {
    return lineColor;
}
