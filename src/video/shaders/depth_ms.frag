#version 450
// AMBIENT OCCLUSION's first step (vk_tl.inc): the 3D's depth (rhw, the nearer the larger, 0: nothing)
// as how far away each pixel is (1/rhw, the game's distance), 0 where there is nothing. With MSAA: its first sample
layout(location = 0) out vec4 color;
layout(set = 0, binding = 0) uniform sampler2DMS depth;

void main() {
    float d = texelFetch(depth, ivec2(gl_FragCoord.xy), 0).r;
    color = vec4(d > 0.0 ? 1.0 / d : 0.0);
}
