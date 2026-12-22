// Shared declarations of the editor viewport shaders. Buffers are reached through device
// addresses (buffer device address): no descriptor sets.
module common;

// Per-frame data, written by the CPU (render/renderer.cpp, struct FrameData: keep in sync).
public struct FrameData {
    public float4x4 view_proj;
    public float4x4 inv_view_proj;
    public float4 eye;          // xyz: camera position (model voxels); w: 1 = orthographic
    public float4 light_dir;    // xyz: direction towards the key light (unit)
    public int4 clip_min;       // xyz: first visible voxel; w: 1 = clipping on
    public int4 clip_max;       // xyz: last visible voxel
    public float4 viewport;     // xy: size in pixels
    public uint4 options;       // x: AO on, y: grid on
    // Studio and sun shading (materials, shadows; phase 3 E5).
    public float4x4 light_view_proj; // the key light's orthographic view (shadow map)
    public float4 camera_forward;    // xyz: view direction
    public float4 lighting;          // x: 0 solid, 1 studio, 2 sun; y: shadow texel, model voxels
    public float* shadow_map;        // depth of the light's view (reversed Z), row by row
    public uint2 shadow;             // x: side in texels, 0: no shadows
};

// How much of the key light reaches a point (0..1): 5x5 taps of the shadow map, bilinear weights.
public float key_light_visible(FrameData f, float3 p, float3 n) {
    if (f.shadow.x == 0) {
        return 1.0;
    }
    const float texel = f.lighting.y;
    const float spread = max(texel, 0.12);
    const float3 q = p + n * (0.06 + 1.5 * spread) + f.light_dir.xyz * 0.02;
    const float4 c = mul(f.light_view_proj, float4(q, 1.0));
    const float side = float(f.shadow.x);
    const float2 at = (c.xy * 0.5 + 0.5) * side - 0.5;
    const float gap = spread / texel;
    float sum = 0.0, total = 0.0;
    const float2 base = floor(at), part = at - base;
    for (int y = -1; y <= 2; ++y) {
        for (int x = -1; x <= 2; ++x) {
            const float2 w2 = saturate(float2(2.0, 2.0) - abs(float2(x, y) - part));
            const float w = w2.x * w2.y;
            const int2 t = int2(base + part + (float2(x, y) - part) * gap + 0.5);
            total += w;
            if (any(t < 0) || any(t >= int(f.shadow.x))) {
                sum += w; // outside the light's view: lit
                continue;
            }
            const float depth = f.shadow_map[uint(t.y) * f.shadow.x + uint(t.x)];
            sum += c.z >= depth ? w : 0.0;
        }
    }
    return sum / total;
}

public float3 srgb_to_linear(float3 c) {
    return select(c <= 0.04045, c / 12.92, pow((c + 0.055) / 1.055, 2.4));
}
