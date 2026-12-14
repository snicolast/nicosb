#version 450
// AMBIENT OCCLUSION (not in the original), horizon based (HBAO), as Sega Rally 2 Native's ao.frag:
// for each pixel of the 3D, a few directions are walked across the depth and the highest point seen
// above the surface in each tells how much of the sky the things around hide. 1: open, 0: enclosed.
// At half the size: each pixel is the top left one of a 2x2 block of the full picture
// (ao_apply.frag fills in the others). The view space is the game's camera's (tl.vert's vView): from
// where the game put a pixel on its frame and how far away it is
layout(location = 0) out vec4 out_ao;
layout(set = 0, binding = 0) uniform sampler2D far_tex;   // how far away (depth.frag), 0: nothing

layout(push_constant) uniform AmbientOcclusion {
    vec4 lens;     // the game's lens: the point straight ahead and the focal length, in its frame's pixels
    vec4 view;     // where the target's first pixel is on the game's frame (xy), and its pixels in one of ours (zw)
    vec4 params;   // x: the radius (the game's units, metres); y: the strength; z: the largest radius in our pixels
} ao;

vec3 view_pos(vec2 frag) {
    ivec2 p = clamp(ivec2(frag), ivec2(0), textureSize(far_tex, 0) - 1);
    float w = texelFetch(far_tex, p, 0).r;
    if (w <= 0.0) return vec3(0.0, 0.0, 1.0);
    vec2 s = ao.view.xy + (floor(frag) + 0.5) * ao.view.zw;
    return vec3((s.x - ao.lens.x) / ao.lens.z * w, -(s.y - ao.lens.y) / ao.lens.z * w, -w);
}

void main() {
    vec2 frag = floor(gl_FragCoord.xy) * 2.0 + 0.5;   // in full-size pixels
    vec3 p = view_pos(frag);
    if (p.z >= 0.0) {   // no 3D here
        out_ao = vec4(1.0);
        return;
    }
    // the surface's normal from the neighbours on the side that goes on with it
    vec3 px0 = view_pos(frag - vec2(1.0, 0.0)), px1 = view_pos(frag + vec2(1.0, 0.0));
    vec3 py0 = view_pos(frag - vec2(0.0, 1.0)), py1 = view_pos(frag + vec2(0.0, 1.0));
    vec3 dx = abs(px1.z - p.z) < abs(p.z - px0.z) ? px1 - p : p - px0;
    vec3 dy = abs(py1.z - p.z) < abs(p.z - py0.z) ? py1 - p : p - py0;
    vec3 n = normalize(cross(dy, dx));
    if (dot(n, p) > 0.0) n = -n;   // towards the camera
    float noise = fract(52.9829189 * fract(dot(frag, vec2(0.06711056, 0.00583715))));
    float radius = ao.params.x;
    // the radius on the screen, and no more than so many pixels, so that close up it stays cheap and near
    float radius_px = min(radius * ao.lens.z / (-p.z * ao.view.z), ao.params.z);
    if (radius_px < 1.5) {
        out_ao = vec4(1.0);
        return;
    }
    const int DIRECTIONS = 8, STEPS = 4;
    float occlusion = 0.0;
    for (int i = 0; i < DIRECTIONS; i++) {
        float angle = (float(i) + noise) * (6.2831853 / float(DIRECTIONS));
        vec2 dir = vec2(cos(angle), sin(angle));
        float horizon = 0.0;
        for (int s = 0; s < STEPS; s++) {
            float t = (float(s) + 0.5 + 0.5 * fract(noise * 3.7 + float(s) * 0.618)) / float(STEPS) * radius_px;
            vec3 q = view_pos(frag + dir * t);
            if (q.z >= 0.0) continue;
            vec3 h = q - p;
            float d2 = dot(h, h);
            float elevation = dot(n, h) * inversesqrt(d2 + 1e-6);
            float falloff = clamp(1.0 - d2 / (radius * radius), 0.0, 1.0);
            horizon = max(horizon, (elevation - 0.3) * falloff);
        }
        occlusion += horizon;
    }
    out_ao = vec4(1.0 - clamp(occlusion / float(DIRECTIONS) * 2.4, 0.0, 1.0));
}
