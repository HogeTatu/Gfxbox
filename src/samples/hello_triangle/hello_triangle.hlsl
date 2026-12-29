cbuffer TriangleConstants : register(b0) {
    float angle;
    float scale;
    float aspect;
    float pad0;
    float4 tint;
};

struct VSInput {
    float2 position : POSITION;
    float3 color : COLOR;
};

struct PSInput {
    float4 position : SV_POSITION;
    float3 color : COLOR;
};

PSInput VSMain(VSInput input) {
    PSInput output;
    const float c = cos(angle);
    const float s = sin(angle);

    float2 rotated;
    rotated.x = input.position.x * c - input.position.y * s;
    rotated.y = input.position.x * s + input.position.y * c;

    rotated *= scale;
    rotated.x /= max(aspect, 0.0001f);

    output.position = float4(rotated, 0.0f, 1.0f);
    output.color = input.color;
    return output;
}

float4 PSMain(PSInput input) : SV_TARGET {
    return float4(input.color * tint.rgb, tint.a);
}
