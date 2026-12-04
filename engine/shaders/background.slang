// Viewport background: a vertical gradient drawn as one full-screen triangle (no vertex buffer).

struct VsOut {
    float4 position : SV_Position;
    float2 uv;
};

struct Push {
    float4 top;
    float4 bottom;
};

[[vk::push_constant]] Push push;

[shader("vertex")]
VsOut vs_main(uint id : SV_VertexID) {
    // (0,0) (2,0) (0,2) in uv covers the screen.
    float2 uv = float2((id << 1) & 2, id & 2);
    VsOut o;
    o.position = float4(uv * 2.0 - 1.0, 0.0, 1.0);
    o.uv = uv;
    return o;
}

[shader("fragment")]
float4 fs_main(VsOut i) : SV_Target {
    return lerp(push.top, push.bottom, saturate(i.uv.y));
}
