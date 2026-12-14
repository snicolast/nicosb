#version 450
// The menu's backdrop, moving under the menu layer (vk_ui.inc): the
// picture covering the window with a breathing zoom and a drift, faint shafts
// of light falling from the top left and a low haze of dust rolling over the
// ground. On the main menu, the
// setting sun of res/menu/background.png glows, slowly breathing, and the
// air over the horizon shimmers with the heat, and now and then a tumbleweed
// rolls across the road, behind the sign's post, into the dark. Behind the settings it is the blurred
// picture, a little darker, sampled smoothly (a sixteenth of the window)
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 color;
layout(set = 0, binding = 0) uniform sampler2D pic;
layout(push_constant) uniform Params {
    float t;               // seconds
    float screen_aspect;   // width / height of the window
    float pic_aspect;      // ... of the picture
    float anchor_x;        // the picture's crop when the window is narrower: 0 keeps its left side
    float height;          // window height in pixels
    float blurred;         // 1: the blurred picture behind the settings; 2: the frozen game (pause settings), still
    float dust;            // 1: the haze, the sun and the heat
} pc;

const float TAU = 6.2831853;
const float BLUR_DIM = 0.3;   // the blurred picture this much darker
const float PAUSE_DIM = 0.35;  // the frozen game a little more (the race HUD is bright)

// The picture covering the window (cut at the sides or at the top and bottom)
vec2 cover(vec2 s) {
    float sa = pc.screen_aspect, pa = pc.pic_aspect;
    if (sa > pa) return vec2(s.x, 0.5 + (s.y - 0.5) * pa / sa);
    return vec2(pc.anchor_x * (1.0 - sa / pa) + s.x * sa / pa, s.y);
}

// Smooth (B-spline) filtering from four bilinear taps: plain bilinear would
// show the small blurred picture's grid while it moves
vec4 cubic(float v) {
    vec4 n = vec4(1.0, 2.0, 3.0, 4.0) - v;
    vec4 s = n * n * n;
    float x = s.x, y = s.y - 4.0 * s.x, z = s.z - 4.0 * s.y + 6.0 * s.x;
    return vec4(x, y, z, 6.0 - x - y - z) / 6.0;
}
vec3 smooth_sample(vec2 p) {
    vec2 size = vec2(textureSize(pic, 0));
    p = p * size - 0.5;
    vec2 f = fract(p);
    p -= f;
    vec4 xc = cubic(f.x), yc = cubic(f.y);
    vec4 c = p.xxyy + vec2(-0.5, 1.5).xyxy;
    vec4 s = vec4(xc.xz + xc.yw, yc.xz + yc.yw);
    vec4 o = (c + vec4(xc.yw, yc.yw) / s) / size.xxyy;
    vec3 s0 = texture(pic, o.xz).rgb, s1 = texture(pic, o.yz).rgb;
    vec3 s2 = texture(pic, o.xw).rgb, s3 = texture(pic, o.yw).rgb;
    float sx = s.x / (s.x + s.y), sy = s.z / (s.z + s.w);
    return mix(mix(s3, s2, sx), mix(s1, s0, sx), sy);
}

vec3 hash3(vec2 p) {
    vec3 q = fract(vec3(p.xyx) * vec3(0.1031, 0.1030, 0.0973));
    q += dot(q, q.yxz + 33.33);
    return fract((q.xxy + q.yzz) * q.zyx);
}

// Smooth value noise and a few octaves of it (each octave turned, so no grid shows)
float vnoise(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    f = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    float a = hash3(i).x, b = hash3(i + vec2(1, 0)).x, c = hash3(i + vec2(0, 1)).x, d = hash3(i + vec2(1, 1)).x;
    return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
}
float fbm(vec2 p) {
    const mat2 turn = mat2(0.8, -0.6, 0.6, 0.8);
    float v = 0.0, a = 0.5;
    for (int i = 0; i < 4; i++) {
        v += a * vnoise(p);
        p = turn * p * 2.03 + 11.7;
        a *= 0.5;
    }
    return v / 0.9375;
}

// The sun in the picture (its width and height 0..1) and the horizon under it
// (measured on res/menu/background.png, 1664x960: the sun's disc spans
// x 370..504, y 484..582, cut by the far mesas; the desert floor starts at y ~590)
const vec2 SUN = vec2(0.263, 0.555);
const float HORIZON = 0.612;

// The sun's glow around it, breathing every 8 s, stronger above the horizon
float sun_glow(vec2 p, float t) {
    vec2 d = (p - SUN) * vec2(pc.pic_aspect, 1.0);
    float r2 = dot(d, d);
    float glow = 0.6 * exp(-r2 / 0.004) + 0.4 * exp(-r2 / 0.03);
    return glow * (0.75 + 0.25 * sin(TAU * t / 8.0)) * mix(0.35, 1.0, smoothstep(HORIZON + 0.02, HORIZON - 0.02, p.y));
}

// The heat over the desert: the picture wobbling in soft blobs of air rising
// from the ground, from a little above the horizon down over the far ground,
// strongest at the horizon and fading towards us; not over the sign and the
// grass by it (near, in front of the heat). How far to look aside, and how
// much (0..1) of it there is here
vec2 heat(vec2 p, float t, out float amount) {
    float band = smoothstep(HORIZON - 0.06, HORIZON - 0.005, p.y) * smoothstep(HORIZON + 0.24, HORIZON + 0.03, p.y);
    float far = mix(1.0, 0.35, smoothstep(HORIZON, HORIZON + 0.2, p.y));
    float clear = smoothstep(0.2, 0.24, p.x);   // the sign (its right edge at x 335)
    amount = band * far * clear;
    if (amount <= 0.0) return vec2(0.0);
    vec2 a = vec2(p.x * 34.0, p.y * 90.0 + t * 1.6);   // rising
    vec2 w = vec2(fbm(a), fbm(a + vec2(5.2, 1.3))) - 0.5;
    w += 0.5 * vec2(sin(p.y * 620.0 + t * 4.1 + w.x * 6.0), 0.0);   // fine ripples
    return w * vec2(0.0028, 0.0016) * amount;
}

// The sign's post in the picture under the sign, down to the bottom edge: it is
// the nearest thing, so the tumbleweed passes behind it (x 203..238, from y 560)
const vec4 POST = vec4(0.121, 0.583, 0.144, 1.0);   // left, top, right, bottom

// The big bush right of the post, above the flat rock (x 385..490, y 672..735,
// its foot at y ~735): the tumbleweed's ground (0.745..0.76) is behind its foot,
// so it rolls behind it. Its crown as four ellipses (centre, radii; picture
// pixels), the edge made ragged with fine noise so the ball shows through
// between the twigs there. How much of the bush covers p (0..1)
const vec4 BUSH[4] = vec4[4](vec4(437.0, 712.0, 52.0, 25.0), vec4(452.0, 692.0, 30.0, 22.0),
                             vec4(405.0, 703.0, 22.0, 20.0), vec4(476.0, 705.0, 16.0, 22.0));
float bush(vec2 p) {
    vec2 q = p * vec2(1664.0, 960.0);
    if (q.x < 375.0 || q.x > 500.0 || q.y < 662.0 || q.y > 738.0) return 0.0;
    float f = -1.0;
    for (int i = 0; i < 4; i++) f = max(f, 1.0 - length((q - BUSH[i].xy) / BUSH[i].zw));
    float twigs = fbm(q * vec2(0.35, 0.18)) - 0.5;   // taller than wide, as the stems
    return smoothstep(0.0, 0.22, f + 0.45 * twigs) * step(q.y, 736.0);
}

// The two bare, twiggy bushes further right, in the dusk (x 890..963 and
// 1073..1170, their feet at y ~740 and ~755, in front of the tumbleweed's
// ground): the ball shows between their branches, so they are not shapes but
// the picture itself, where it is darker than the ground around them. Each:
// an ellipse that holds its branches and not the bushes behind (centre, radii;
// picture pixels), the ground's brightness by it, and its foot
const vec4 TWIGGY[2] = vec4[2](vec4(926.0, 714.0, 40.0, 34.0), vec4(1121.0, 720.0, 50.0, 40.0));
const vec2 TWIGGY_GROUND[2] = vec2[2](vec2(0.27, 739.0), vec2(0.17, 755.0));   // brightness, foot y
float twiggy(vec2 p) {
    vec2 q = p * vec2(1664.0, 960.0);
    if (q.x < 880.0 || q.x > 1175.0 || q.y < 676.0 || q.y > 760.0) return 0.0;
    float lum = dot(texture(pic, p).rgb, vec3(0.299, 0.587, 0.114));
    float cover = 0.0;
    for (int i = 0; i < 2; i++) {
        float inside = smoothstep(1.0, 0.9, length((q - TWIGGY[i].xy) / TWIGGY[i].zw)) * step(q.y, TWIGGY_GROUND[i].y);
        float g = TWIGGY_GROUND[i].x;
        cover = max(cover, inside * smoothstep(0.85 * g, 0.6 * g, lum));
    }
    return cover;
}

// A tumbleweed (drawn here: a ball of tangled dry stems), one every 15 s: it
// rolls in from the left across the road, behind the sign's post and the big
// bush, hopping over the desert among the bushes, then behind two bare ones,
// and fades out where the picture goes dark
// on the right. Its colour and how much it covers (a), and how much its
// shadow darkens the ground. The sun is low in front of us, behind the scene:
// the ball is lit from behind (a warm rim on its sun side, its face to us in
// shadow, in the picture's dusky tones) and its shadow falls towards us and
// away from the sun
vec4 tumbleweed(vec2 p, float t, out float shadow) {
    const float PERIOD = 15.0, CROSS = 9.5, X0 = -0.04, X1 = 0.8;
    shadow = 0.0;
    float k = floor(t / PERIOD), s = t - k * PERIOD;
    if (s > CROSS) return vec4(0.0);
    vec3 h = hash3(vec2(k, 7.0));
    // its radius (picture heights): the bushes it passes, at y ~700, are 50..60 px tall
    float R = 0.032 + 0.008 * h.x;
    float ground = 0.745 + 0.015 * h.y;     // the road's far half and the desert beyond it
    float u = s / CROSS;
    float x = mix(X0, X1, u + 0.025 * sin(TAU * u * (1.0 + h.z)));   // a little gusty
    float dist = (x - X0) * pc.pic_aspect;
    float hop_len = 0.11 + 0.05 * h.z;
    float hop = abs(sin(3.14159265 * dist / hop_len)) * (0.012 + 0.012 * h.y);
    float gone = smoothstep(0.8, 0.62, x);   // into the dark (the picture's from x ~0.65)
    float behind = 1.0 - smoothstep(POST.x - 0.001, POST.x + 0.001, p.x) * smoothstep(POST.z + 0.001, POST.z - 0.001, p.x) *
                             step(POST.y, p.y) * step(p.y, POST.w);
    behind *= (1.0 - bush(p)) * (1.0 - twiggy(p));

    // the shadow: towards us (a little lower) and away from the sun, sideways
    float away = clamp((x - SUN.x) * pc.pic_aspect / 0.25, -1.0, 1.0);
    vec2 e = (p - vec2(x + 0.9 * away * R / pc.pic_aspect, ground + 0.12 * R)) * vec2(pc.pic_aspect, 1.0) /
             vec2((1.3 + 0.6 * abs(away)) * R, 0.32 * R);
    shadow = 0.35 * exp(-dot(e, e)) * (1.0 - hop / 0.03) * gone * behind;

    vec2 d = (p - vec2(x, ground - R - hop)) * vec2(pc.pic_aspect, 1.0) / R;   // the ball: radius 1
    float r = length(d);
    if (r > 1.1) return vec4(0.0);
    float a = -dist / R;                      // rolling (clockwise, to the right)
    vec2 l = mat2(cos(a), sin(a), -sin(a), cos(a)) * d;
    // stems: arcs of circles all through the ball, each only part of its circle
    float px = fwidth(l.x);   // a pixel, in the ball's units
    float ink = 0.0, lit = 0.0;
    for (int i = 0; i < 46; i++) {
        vec3 c = hash3(vec2(float(i), 3.1 + h.x)), c2 = hash3(vec2(float(i) + 40.0, 1.7));
        vec2 o = (c.xy * 2.0 - 1.0) * 0.7;
        float rad = 0.2 + 0.6 * c.z;
        vec2 v = l - o;
        float arc = smoothstep(0.5, 0.2, abs(fract(atan(v.y, v.x) / TAU - c2.x) - 0.5) - 0.18 * c2.y);
        float line = abs(length(v) - rad);
        float s = smoothstep(0.028 + px, 0.028, line) * arc * (0.75 + 0.25 * c2.z);
        if (s > ink) ink = s, lit = c2.z;
    }
    ink = max(ink * smoothstep(1.02, 0.85, r), 0.3 * smoothstep(0.85, 0.0, r));   // denser inside
    vec2 to_sun = normalize((SUN - vec2(x, ground - R - hop)) * vec2(pc.pic_aspect, 1.0));
    float rim = clamp(dot(d / max(r, 0.001), to_sun), 0.0, 1.0) * smoothstep(0.3, 1.0, r);
    // the bushes by it: dark (50, 28, 22), lit (115, 75, 58)
    vec3 col = mix(vec3(0.12, 0.07, 0.05), vec3(0.36, 0.24, 0.17), lit);
    col = mix(col, vec3(0.98, 0.66, 0.42), 0.7 * rim * rim * lit);
    col *= mix(1.0, 0.3, smoothstep(0.5, 0.72, x));
    return vec4(col, ink * gone * behind);
}

void main() {
    if (pc.blurred > 1.5) {   // the pause settings: the game blurred and darker, nothing moving
        color = vec4(smooth_sample(uv) * (1.0 - PAUSE_DIM), 1.0);
        return;
    }
    float t = pc.t;
    bool blurred = pc.blurred > 0.5;
    vec2 q = vec2(uv.x * pc.screen_aspect, uv.y);   // window height = 1, y down

    // 1. The picture, never showing past its edges
    vec3 col;
    if (blurred) {
        // a zoom breathing every 15 s and a drift (about 20 s), as far as the zoom leaves room
        float zoom = 1.08 + 0.045 * sin(TAU * t / 15.0);
        float room = (1.0 - 1.0 / zoom) * 0.5 * 0.9;
        vec2 drift = room * vec2(sin(TAU * t / 22.5), sin(TAU * t / 18.5 + 1.3));
        col = smooth_sample(cover((uv - 0.5) / zoom + 0.5 + drift)) * (1.0 - BLUR_DIM);
    } else {
        // zoomed about the car and the bottom of the picture (its dark bottom,
        // under the credits, stays in the window), breathing every 19 s
        float zoom = 1.07 + 0.025 * sin(TAU * t / 19.0);
        vec2 pan = vec2(0.012 * sin(TAU * t / 23.5), -0.006 * (0.5 + 0.5 * cos(TAU * t / 20.5)));
        vec2 centre = vec2(0.3, 0.92);
        vec2 p = cover(centre + (uv - centre) / zoom + pan);
        float hot = 0.0;
        if (pc.dust > 0.5) p += heat(p, t, hot);
        col = texture(pic, p).rgb;
        if (pc.dust > 0.5) {
            col += vec3(1.0, 0.55, 0.2) * sun_glow(p, t) * 0.12;
            // the hot air a little lighter and warmer just over the horizon
            col += vec3(1.0, 0.6, 0.3) * 0.05 * hot * exp(-pow((p.y - HORIZON) / 0.025, 2.0));
            float shadow;
            vec4 weed = tumbleweed(p, t, shadow);
            col = mix(col * (1.0 - shadow), weed.rgb, weed.a);
        }
    }
    // (the main menu's bottom a little darker, under the credits: after the haze)
    float darker = blurred ? 1.0 : 1.0 - 0.12 * smoothstep(0.8, 1.0, uv.y);

    // 2. Light: faint shafts falling from the top left that sway and breathe
    vec2 dir = normalize(vec2(0.45, 1.0));
    float across = q.x * dir.y - q.y * dir.x;
    float rays = 0.6 * pow(0.5 + 0.5 * sin(across * 7.0 + t * 0.26), 6.0) +
                 0.4 * pow(0.5 + 0.5 * sin(across * 13.0 - t * 0.18 + 1.7), 8.0);
    rays *= 0.65 + 0.35 * sin(t * 0.46 + across * 2.0);
    float from_top = 1.0 - 0.75 * clamp(q.y, 0.0, 1.0);
    float light = rays * 0.7 * from_top;   // how lit the air is here

    if (pc.dust > 0.5) {
        // 3. A low haze of dust over the ground: two depths of soft noise rolling
        // to the right (the nearer faster), in the colour of the picture's ground
        // made warmer and lighter, over its bottom third; brighter in the light
        vec3 ground = (texture(pic, cover(vec2(0.15, 0.84))).rgb + texture(pic, cover(vec2(0.45, 0.88))).rgb +
                       texture(pic, cover(vec2(0.75, 0.84))).rgb) / 3.0;
        vec3 tone = mix(ground * 1.8 + 0.08, vec3(0.78, 0.66, 0.50), 0.55);
        float low = smoothstep(0.62, 0.86, uv.y) * (blurred ? 1.0 : 1.0 - 0.5 * smoothstep(0.9, 1.0, uv.y));
        float far = fbm(vec2(q.x * 1.7 - t * 0.035, q.y * 4.5));
        float near = fbm(vec2(q.x * 0.9 - t * 0.07, q.y * 2.6) + 5.3);
        float haze = low * (0.45 * smoothstep(0.3, 0.8, far) + 0.55 * smoothstep(0.35, 0.85, near));
        col = mix(col, tone, haze * (blurred ? 0.14 : 0.30) * (0.75 + 0.5 * light));
    }
    col *= darker;

    col += vec3(1.0, 0.86, 0.62) * rays * 0.07 * from_top;


    // a little noise so the slow gradients do not band
    col += (hash3(gl_FragCoord.xy + fract(t) * 91.0).x - 0.5) / 255.0;
    color = vec4(col, 1.0);
}
