// Glow of emissive voxels (phase 3 E5): the small picture of model.slang/fs_glow, copied into a buffer,
// is blurred by two compute passes and added over the view.

struct BlurPush {
    float4* source;
    float4* target;
    uint2 size; // of the picture
    int2 axis;  // (1, 0), then (0, 1)
    float sigma;
};
[[vk::push_constant]] BlurPush blur;

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_blur(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= blur.size)) {
        return;
    }
    // A tight core and a wide faint halo.
    const int radius = min(int(ceil(blur.sigma * 5.0)), 64);
    float3 sum = 0.0;
    float total = 0.0;
    for (int k = -radius; k <= radius; ++k) {
        const float x = float(k) / blur.sigma;
        const float w = exp(-0.5 * x * x) + 0.12 * exp(-0.08 * x * x);
        total += w;
        const int2 p = int2(id.xy) + blur.axis * k;
        if (all(p >= 0) && all(p < int2(blur.size))) {
            sum += w * blur.source[uint(p.y) * blur.size.x + uint(p.x)].rgb;
        }
    }
    blur.target[id.y * blur.size.x + id.x] = float4(sum / total, 1.0);
}
