#version 450
// AMBIENT OCCLUSION, second step, as Sega Rally 2 Native's ao_apply.frag: the occlusion (half the size,
// each texel taken at the top left pixel of its 2x2 block) smoothed over the 5x5 texels around,
// without mixing across where the depth jumps, and multiplied into the 3D (the target blends dst * src)
layout(location = 0) out vec4 out_factor;
layout(set = 0, binding = 0) uniform sampler2D far_tex;   // how far away (depth.frag), 0: nothing
layout(set = 0, binding = 1) uniform sampler2D ao_tex;    // the occlusion (ao.frag)

layout(push_constant) uniform AmbientOcclusion {
    vec4 lens;
    vec4 view;
    vec4 params;   // y: the strength
} ao;

void main() {
    ivec2 full = textureSize(far_tex, 0), size = textureSize(ao_tex, 0);
    float z = texelFetch(far_tex, ivec2(gl_FragCoord.xy), 0).r;
    if (z <= 0.0) {
        out_factor = vec4(1.0);
        return;
    }
    ivec2 centre = ivec2(gl_FragCoord.xy) / 2;
    float sum = 0.0, weight = 0.0;
    for (int y = -2; y <= 2; y++)
        for (int x = -2; x <= 2; x++) {
            ivec2 q = clamp(centre + ivec2(x, y), ivec2(0), size - 1);
            float zq = texelFetch(far_tex, min(q * 2, full - 1), 0).r;   // where that texel was taken
            if (zq <= 0.0) continue;
            // (a surface seen at a slant changes depth fast from texel to texel: a tight tolerance
            // left its pattern unsmoothed, a grey hatch over it)
            float w = exp(-abs(zq - z) / (0.08 * z));
            sum += texelFetch(ao_tex, q, 0).r * w;
            weight += w;
        }
    float open = weight > 0.0 ? sum / weight : 1.0;
    out_factor = vec4(vec3(mix(1.0, open, ao.params.y)), 1.0);
}
