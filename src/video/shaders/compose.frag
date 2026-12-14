#version 450
// The game's 3D picture, before its HUD is drawn on it (vk_tl.inc): FXAA (ANTI-ALIASING), HDR LIGHTING
// and BLOOM, as NicoEngine's compose.frag does them (fxaa_luma, fxaa, tone_curve and exposure are its,
// as they are there, for the port to the engine)
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 color;
layout(set = 0, binding = 0) uniform sampler2D scene3d;
layout(set = 0, binding = 1) uniform sampler2D bloom;          // a quarter of the size: the picture blurred, and its glow in alpha (bloom.frag)
layout(set = 0, binding = 2) uniform sampler2D exposure_log;   // 1x1: the average log brightness of the 3D, eased (bloom.frag)

layout(push_constant) uniform Compose {
    vec4 p;      // x: FXAA; y: HDR LIGHTING; z: BLOOM's strength (0: none); w: SHARPEN's (0: none)
} pc;

// HDR LIGHTING: below the knee the image is left as the original drew it;
// above it the highlights roll off smoothly towards white instead of clipping
// (Sega Rally 2 Native's knee, 0.9)
vec3 tone_curve(vec3 x) {
    const float knee = 0.9;
    vec3 over = max(x - knee, 0.0);
    return min(x, vec3(knee)) + (1.0 - knee) * (1.0 - exp(-over / (1.0 - knee)));
}

// How much the eased average brightness opens the exposure: gently, within a
// narrow range, so dark scenes stay dark; a bright one is left as it is
// (Sega Rally 2 Native's, its least 1)
float exposure() {
    float average = exp(texelFetch(exposure_log, ivec2(0), 0).r);
    return clamp(pow(0.17 / max(average, 1e-3), 0.35), 1.0, 1.15);
}

float luma(vec3 c) { return dot(c, vec3(0.2126, 0.7152, 0.0722)); }

// ---- FXAA (after Timothy Lottes' FXAA 3.11, quality preset 12) ----------------
// Anti-aliasing for cards without DLAA: finds the edges in the finished 3D
// image by their brightness and samples across them. Far cheaper than MSAA on
// an old card, a little softer.

float fxaa_luma(vec2 q) {
    float l = dot(texture(scene3d, q).rgb, vec3(0.299, 0.587, 0.114));
    return sqrt(l / (1.0 + l));   // HDR values to a perceptual 0..1
}

// Where to sample the 3D image at p (p itself away from edges)
vec2 fxaa(vec2 p) {
    vec2 t = 1.0 / vec2(textureSize(scene3d, 0));
    float lM = fxaa_luma(p);
    float lN = fxaa_luma(p - vec2(0.0, t.y)), lS = fxaa_luma(p + vec2(0.0, t.y));
    float lW = fxaa_luma(p - vec2(t.x, 0.0)), lE = fxaa_luma(p + vec2(t.x, 0.0));
    float lo = min(lM, min(min(lN, lS), min(lW, lE))), hi = max(lM, max(max(lN, lS), max(lW, lE)));
    float range = hi - lo;
    if (range < max(0.0833, hi * 0.166)) return p;
    float lNW = fxaa_luma(p - t), lSE = fxaa_luma(p + t);
    float lNE = fxaa_luma(p + vec2(t.x, -t.y)), lSW = fxaa_luma(p + vec2(-t.x, t.y));
    // Sub-pixel aliasing (thin lines, single pixels): how far the centre is from its neighbours
    float sub = clamp(abs((2.0 * (lN + lS + lW + lE) + lNW + lNE + lSW + lSE) / 12.0 - lM) / range, 0.0, 1.0);
    sub = smoothstep(0.0, 1.0, sub);
    sub = sub * sub * 0.75;
    // The edge's direction, and its side the steeper one
    float edge_h = abs(lNW + lSW - 2.0 * lW) + 2.0 * abs(lN + lS - 2.0 * lM) + abs(lNE + lSE - 2.0 * lE);
    float edge_v = abs(lNW + lNE - 2.0 * lN) + 2.0 * abs(lW + lE - 2.0 * lM) + abs(lSW + lSE - 2.0 * lS);
    bool horz = edge_h >= edge_v;
    float across = horz ? t.y : t.x;
    float l1 = horz ? lN : lW, l2 = horz ? lS : lE;
    bool first = abs(l1 - lM) >= abs(l2 - lM);
    float grad = 0.25 * max(abs(l1 - lM), abs(l2 - lM));
    if (first) across = -across;
    float l_edge = 0.5 * ((first ? l1 : l2) + lM);
    // Along the edge both ways, in growing steps, to where it ends
    vec2 e = p + (horz ? vec2(0.0, 0.5 * across) : vec2(0.5 * across, 0.0));
    vec2 along = horz ? vec2(t.x, 0.0) : vec2(0.0, t.y);
    vec2 p1 = e - along, p2 = e + along;
    float d1 = fxaa_luma(p1) - l_edge, d2 = fxaa_luma(p2) - l_edge;
    bool done1 = abs(d1) >= grad, done2 = abs(d2) >= grad;
    for (int i = 1; i < 8 && !(done1 && done2); i++) {
        float k = i == 1 ? 1.5 : i < 6 ? 2.0 : i == 6 ? 4.0 : 8.0;
        if (!done1) {
            p1 -= along * k;
            d1 = fxaa_luma(p1) - l_edge;
            done1 = abs(d1) >= grad;
        }
        if (!done2) {
            p2 += along * k;
            d2 = fxaa_luma(p2) - l_edge;
            done2 = abs(d2) >= grad;
        }
    }
    float dist1 = horz ? p.x - p1.x : p.y - p1.y, dist2 = horz ? p2.x - p.x : p2.y - p.y;
    bool near1 = dist1 < dist2;
    // Only the end where the edge turns away from the centre's side
    bool good = ((near1 ? d1 : d2) < 0.0) != (lM < l_edge);
    float shift = max(good ? 0.5 - min(dist1, dist2) / (dist1 + dist2) : 0.0, sub);
    return p + (horz ? vec2(0.0, shift * across) : vec2(shift * across, 0.0));
}

void main() {
    vec2 pf = pc.p.x > 0.5 ? fxaa(uv) : uv;
    vec3 c = texture(scene3d, pf).rgb;
    // SHARPEN, contrast adaptive like AMD's CAS (Sega Rally 2 Native's): detail comes back after the
    // anti-aliasing, flat areas and strong edges are left alone (no halos); not on the edges FXAA smoothed
    if (pc.p.w > 0.0 && pf == uv) {
        vec2 t = 1.0 / vec2(textureSize(scene3d, 0));
        vec3 a = texture(scene3d, uv - vec2(0.0, t.y)).rgb, b = texture(scene3d, uv - vec2(t.x, 0.0)).rgb;
        vec3 d = texture(scene3d, uv + vec2(t.x, 0.0)).rgb, f = texture(scene3d, uv + vec2(0.0, t.y)).rgb;
        vec3 lo = min(c, min(min(a, b), min(d, f))), hi = max(c, max(max(a, b), max(d, f)));
        vec3 amp = sqrt(clamp(min(lo, 1.0 - hi) / max(hi, vec3(1e-4)), 0.0, 1.0));
        vec3 w = -amp * mix(0.125, 0.2, pc.p.w);
        c = max((a + b + d + f) * w + c, 0.0) / (1.0 + 4.0 * w);
    }
    float e = pc.p.y > 0.5 ? exposure() : 1.0;
    if (pc.p.y > 0.5) c = tone_curve(c * e);
    float strength = pc.p.z;
    if (strength > 0.0) {
        vec4 b = texture(bloom, uv);
        // Diffusion (part of BLOOM): the picture mixed with a blurred copy of itself, light spilling
        // into the dark around it more than the other way round, like a soft-focus filter: the hard
        // contrasts soften while the overall brightness stays where it was
        vec3 soft = pc.p.y > 0.5 ? tone_curve(b.rgb * e) : b.rgb;
        float k = 0.3 * strength * (0.45 + 0.55 * luma(soft));
        c = mix(c, soft, clamp(k, 0.0, 0.5));
        // ... and the glow of what is brighter than the rest (the sunlit white walls, the sky at the
        // horizon), in its own colour, over what is around it
        vec3 glow = b.rgb / max(luma(b.rgb), 1e-3) * b.a * e;
        c += glow * 0.6 * strength;
    }
    color = vec4(c, 1.0);
}
