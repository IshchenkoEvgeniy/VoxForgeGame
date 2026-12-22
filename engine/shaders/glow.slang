// Adds the blurred glow (blur.slang) over the view, bilinearly enlarged (phase 3 E5).

struct AddPush {
    float4* source;
    uint2 size;
    float2 origin; // of the view, pixels
    float2 extent;
};
[[vk::push_constant]] AddPush add;

[shader("vertex")]
float4 vs_main(uint id : SV_VertexID) : SV_Position {
    return float4(float2((id << 1) & 2, id & 2) * 2.0 - 1.0, 0.0, 1.0);
}

float3 texel(int2 p) {
    const int2 c = clamp(p, int2(0), int2(add.size) - 1);
    return add.source[uint(c.y) * add.size.x + uint(c.x)].rgb;
}

[shader("fragment")]
float4 fs_main(float4 position : SV_Position) : SV_Target {
    const float2 at = (position.xy - add.origin) / add.extent * float2(add.size) - 0.5;
    const int2 b = int2(floor(at));
    const float2 k = at - float2(b);
    const float3 c = lerp(lerp(texel(b), texel(b + int2(1, 0)), k.x),
                          lerp(texel(b + int2(0, 1)), texel(b + int2(1, 1)), k.x), k.y) * 0.8;
    const float m = max(c.r, max(c.g, c.b));
    if (m < 0.001) {
        discard;
    }
    const float t = 1.0 - exp(-m); // never burns out
    return float4(c * (t / m), t);
}
