// Fragment shader of the editor interface (Dear ImGui), replacing the backend's default one. The
// swapchain is sRGB, and ImGui's colours are sRGB values, so they are converted to linear here and
// the hardware encodes them back: without this the interface looks washed out. Inputs match the
// backend's vertex shader (location 0: colour, 1: uv); the entry point must be called main.
import common;

[[vk::binding(0, 0)]] Sampler2D tex;

struct PsIn {
    [[vk::location(0)]] float4 color : COLOR;
    [[vk::location(1)]] float2 uv : TEXCOORD;
};

[shader("fragment")]
float4 main(PsIn i) : SV_Target {
    return float4(srgb_to_linear(i.color.rgb), i.color.a) * tex.Sample(i.uv);
}
