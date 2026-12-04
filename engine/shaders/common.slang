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
};

public float3 srgb_to_linear(float3 c) {
    return select(c <= 0.04045, c / 12.92, pow((c + 0.055) / 1.055, 2.4));
}
