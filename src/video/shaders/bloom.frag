#version 450
// BLOOM and HDR LIGHTING (not in the original), after NicoEngine's bloom.frag: the game's 3D picture
// reduced to a quarter of its size, its colour (for the diffusion) and in alpha how much of it is
// brighter than the glow begins (mode 0); blurred across (1) and down (2); and the average log
// brightness of that, eased from frame to frame, for the exposure (3: an 8x8 grid over it, into one
// pixel, blended with what it had by alpha)
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 color;
layout(set = 0, binding = 0) uniform sampler2D src;

layout(push_constant) uniform Bloom {
    vec4 p;   // xy: texel size of the source; z: the mode; w: blurring, the spread of the taps; measuring, how far
              // the eased value goes towards this frame's (0..1)
} pc;

float luma(vec3 c) { return dot(c, vec3(0.2126, 0.7152, 0.0722)); }

// how much of a pixel glows: what is brighter than white, and a little of the near-white
// (the game's own colours go up to 1; with the sun of our own and HDR LIGHTING, beyond)
float glow(vec3 c) { return max(luma(c) - 0.8, 0.0); }

void main() {
    vec2 t = pc.p.xy;
    if (pc.p.z < 0.5) {   // four bilinear taps cover a 4x4 block
        vec3 a = texture(src, uv + t * vec2(-1.0, -1.0)).rgb, b = texture(src, uv + t * vec2(1.0, -1.0)).rgb;
        vec3 c = texture(src, uv + t * vec2(-1.0, 1.0)).rgb, d = texture(src, uv + t * vec2(1.0, 1.0)).rgb;
        color = vec4(0.25 * (a + b + c + d), 0.25 * (glow(a) + glow(b) + glow(c) + glow(d)));
        return;
    }
    if (pc.p.z > 2.5) {   // the average log brightness
        float sum = 0.0;
        for (int y = 0; y < 8; y++)
            for (int x = 0; x < 8; x++)
                sum += log(max(luma(texture(src, (vec2(x, y) + 0.5) / 8.0).rgb), 1e-3));
        color = vec4(sum / 64.0, 0.0, 0.0, pc.p.w);
        return;
    }
    // Gaussian over 17 texels in 9 bilinear taps, spread a little wider
    vec2 d = (pc.p.z < 1.5 ? vec2(t.x, 0.0) : vec2(0.0, t.y)) * pc.p.w;
    const float offset[5] = float[](0.0, 1.4117647, 3.2941176, 5.1764706, 7.0588235);
    const float weight[5] = float[](0.1964825, 0.2969069, 0.0944703, 0.0103813, 0.0003740);
    vec4 sum = texture(src, uv) * weight[0];
    for (int i = 1; i < 5; i++)
        sum += (texture(src, uv + d * offset[i]) + texture(src, uv - d * offset[i])) * weight[i];
    color = sum;
}
