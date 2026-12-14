#version 450
// Direct3D 5's fixed function for one polygon: the texture blend, specular, vertex
// fog, alpha test and colour key, chosen by the flags tl_frame.c packs.
layout(set = 0, binding = 0) uniform sampler2DArray tex;   // layers: 0 its mipmaps without the colour key, 1 with it
layout(set = 1, binding = 0) uniform sampler2DShadow shadow_map;   // SUN SHADOWS (vk_tl.inc)
// SUN SHADOWS: the sun's shadow map and this frame's view of it (vk_tl.inc's TLSun)
layout(set = 1, binding = 1) uniform Sun {
    mat4 shadow[2];  // view space to each map, near the camera and all the way: x, y -1..1, z 0..1 (nearer the sun the larger)
    vec4 sun;        // towards the sun, in view space; w how much of the light a shadow takes
    vec4 params;     // x 1 / a map's size, w how far casters go
    vec4 bias;       // each map's normal offset and depth bias (xy the near one's)
    vec4 sky;        // x how much of what the shade takes the sky gives back, where all of it is seen; y HDR LIGHTING
    vec4 env;        // x 1: world_env has the last frame's 3D (vk_tl.inc's t_env)
} sunu;
// The last frame's 3D, small and blurred down its mipmaps, for what the cars mirror (clear_coat)
layout(set = 1, binding = 2) uniform sampler2D world_env;

layout(push_constant) uniform PC {
    vec4 src;
    vec4 fog;
    vec4 fogp;       // table fog: mode (0 = vertex fog), start, end, density
    uint flags;
    float aref;
    float samples;   // MSAA's per pixel, 1 without
    float order;
    vec4 lens;       // tl.vert's; w: show the normals (SPB_SHOW_NORMALS)
    vec4 up;         // the world's up in that view space
} pc;

layout(location = 0) centroid in vec4 vColor;
layout(location = 1) centroid in vec4 vSpec;
layout(location = 2) centroid in vec2 vUV;
layout(location = 3) centroid in float vEyeW;
layout(location = 4) in vec2 vUVmid;
layout(location = 5) in vec3 vView;   // in the view space of the game's camera (tl.vert)
layout(location = 6) in vec4 vNormal; // a car's body's smooth normal (tl.vert), w 1; 0 none
layout(location = 0) out vec4 outColor;

const uint TEXTURED = 1u, SPECULAR = 2u, FOG = 4u, ALPHATEST = 8u, COLORKEY = 16u, TEXALPHA = 32u;
const uint MIPMAPS = 0x2000u;                        // the textures have them (ANISOTROPIC FILTER on)
const uint SUNLIT = 0x10000u;                         // takes the sun's light and shadows
const uint DECAL = 0x4000u;                           // blended, with the depth test (tl_frame.h)
const uint CAR = 0x80000u;                            // a car's body (guest_modules.cpp's g_car_objects)

// SUN and SUN SHADOWS: what this pixel's colour is multiplied by. A face turned from the sun is in
// its own shade; with SUN SHADOWS, also what the shadow map has between it and the sun (Sega Rally 2
// Native's sun_shadow: pushed out along its normal, an even 4x4 filter, fading out at the map's
// edge). With SUN the light where it falls is warmer and a little stronger, the shade a little cooler
// (SR2's SUN at a clear sky: sun 1, 0.95, 0.86; ambient 0.94, 1, 1.08)
// How much of the sun one map lets through here (k 0 the near one, 1 the far one), and how near
// its edge across the sun this pixel is (0 the middle, 1 the edge)
float sun_map(int k, vec3 n, out float edge)
{
    vec4 p = sunu.shadow[k] * vec4(vView + n * (k == 0 ? sunu.bias.x : sunu.bias.z), 1.0);
    float ref = p.z + (k == 0 ? sunu.bias.y : sunu.bias.w);
    edge = max(abs(p.x), abs(p.y));
    if (k == 0 && (edge > 0.97 || p.z < 0.0 || p.z > 1.0)) { edge = 2.0; return 1.0; }
    if (k == 1) ref = max(ref, 0.0);    // (further from the sun than all its view: past where shadows fade out)
    vec2 uv = clamp(p.xy * 0.5 + 0.5, 2.0 * sunu.params.x, 1.0 - 2.0 * sunu.params.x);   // (not into the other)
    float sum = 0.0;
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x) {
            vec2 t = uv + (vec2(x, y) - 1.5) * sunu.params.x;
            sum += texture(shadow_map, vec3((t.x + float(k)) * 0.5, t.y, ref));
        }
    return sum / 16.0;
}

float g_lit = 1.0;   // how much of the sun sun_light let through here (the cars' glint)
bool g_glass;        // a car's see-through layer: lit as a whole, not by its faces (main)
vec3 sun_light(vec3 n)
{
    float facing = dot(n, sunu.sun.xyz);
    float lit = g_glass ? 1.0 : smoothstep(0.0, 0.2, facing);
    if (lit > 0.0 && sunu.params.z > 0.5) {
        // the near map where it has this pixel, else the far one (they lie side by side). Where it
        // has it: across the sun and also along it. A map is a box along the sun's rays, and what is
        // further from the sun than all the near map's view is under that box, outside its depths;
        // with the sun behind the camera that is the ground some way ahead, which then read the
        // near map below its depth 0 and came out in shade, in a band that went along with the
        // car (Sergi's F9, California's beach road, 2026-12-10)
        // Towards the near map's edge the two are blended: a shadow passing from the far map into the
        // near one sharpened along a line that swept over it as the car went on (Sergi, 2026-12-11)
        float edge, far_edge, near = sun_map(0, n, edge), blend = smoothstep(0.7, 0.97, edge);
        float through = near;
        if (blend > 0.0) {
            float far = mix(sun_map(1, n, far_edge), 1.0, smoothstep(0.9, 1.0, far_edge));
            through = mix(near, far, blend);
        }
        lit *= through;
    }
    // nothing of ours beyond where things cast (sunu.params.w): the sky and the far backdrops are
    // polygons with the depth test too, turned every way, and came out in dark panels (Sergi's
    // New York, 2026-12-10)
    float far = smoothstep(0.8, 1.0, length(vView) / sunu.params.w);
    g_lit = mix(lit, 1.0, far);
    vec3 sun = sunu.params.y > 0.5 ? vec3(1.08, 1.03, 0.93) : vec3(1.0);
    // (with HDR LIGHTING stronger: what it lights brighter than white rolls off towards it, compose.frag,
    // where without it the game's whites clipped)
    if (sunu.params.y > 0.5 && sunu.sky.y > 0.5) sun *= 1.15;
    // The shade takes the sun's light, not the sky's: the open sky still lights what is in it, the more
    // the more of the sky it sees (all of it facing up, half on a wall), and bluer (Sega Rally 2 Native's
    // sky_ambient). Without it the shade took half of all the light, over the game's own light in the
    // vertices, which is often dark already, and the shadows were too dark (Sergi, 2026-12-11)
    float seen = 0.5 + 0.5 * dot(n, normalize(pc.up.xyz + vec3(0.0, 1e-6, 0.0)));
    bool clear = sunu.params.y > 0.5;
    vec3 shade = (1.0 - sunu.sun.w) * (clear ? vec3(0.94, 1.0, 1.08) : vec3(1.0)) +
                 sunu.sun.w * sunu.sky.x * seen * (clear ? vec3(0.925, 1.007, 1.151) : vec3(1.0));
    return mix(mix(shade, sun, lit), vec3(1.0), far);
}

// The cars' paint (not in the original), as Sega Rally 2 Native's clear coat: the sky and the ground
// mirrored on it, more at grazing angles (Fresnel), and the sun as a broad sheen. The game's cars had
// only their colours, lit or not, and looked flat beside the lit scenery (Sergi, 2026-12-11: "en SR2
// le dimos mas reflejos de base a los coches"). Speed Busters' are road cars, not dusty rally cars:
// glossier than SR2's satin paint. n: the face's normal, towards the camera
// What a car's paint mirrors in the direction r, from the world itself: the last frame's 3D (not in
// the original; Sega Rally 2 Native mirrors its world by ray tracing). The paint mirrored a sky and a
// road of our own, the same everywhere, and the cars looked too clean, as if pasted on the track
// (Sergi, 2026-12-11). Only what the camera sees is there, so each direction is read where the
// picture has something like it: what is above the horizon up in the sky and the trees, what is
// below it on the ground a little ahead (not further down, where the car itself is), and what is
// behind the camera as if it were in front, the road behind being much like the road ahead; across,
// the half circle squeezed into the picture's width. Blurred (lod), as a satin paint mirrors
vec3 world_reflection(vec3 r, vec3 up, float lod)
{
    vec3 f = vec3(0.0, 0.0, -1.0) - up * -up.z;      // the camera's forward, level
    if (dot(f, f) < 1e-4) return vec3(-1.0);
    f = normalize(f);
    vec3 s = cross(f, up);                            // to the right, level
    float across = atan(dot(r, s), abs(dot(r, f)));   // -pi/2 .. pi/2
    float rise = asin(clamp(dot(r, up), -1.0, 1.0));
    float half_w = atan(0.5 * pc.src.x / pc.lens.z);  // the picture's half width, as an angle
    across *= 0.95 * half_w / 1.5708;
    rise = rise > 0.0 ? rise * 0.6 : -0.02 - 0.04 * (-rise / 1.5708);
    vec3 d = cos(rise) * (cos(across) * f + sin(across) * s) + sin(rise) * up;
    if (d.z > -1e-3) return vec3(-1.0);
    vec2 p = pc.lens.xy + pc.lens.z * vec2(d.x, -d.y) / -d.z;
    vec2 uv = clamp((p + pc.src.zw) / pc.src.xy, vec2(0.01), vec2(0.99));
    return textureLod(world_env, uv, lod).rgb;
}

// Value noise, 0..1, for the dust's blotches
float dust_hash(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }
float dust_noise(vec2 p)
{
    vec2 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(dust_hash(i), dust_hash(i + vec2(1.0, 0.0)), f.x),
               mix(dust_hash(i + vec2(0.0, 1.0)), dust_hash(i + vec2(1.0, 1.0)), f.x), f.y);
}

// How dusty a car is here, 0..1 (road_dust, clear_coat): low down and on the sides, where the wheels
// throw it, the roof and the bonnet clean; in blotches fixed to the car (its texture's coordinates),
// not an even film: an even one left the paint as smooth as before (Sergi, 2026-12-11, "se nota muy
// smooth todo")
float g_dust = 0.0;
float car_dust(vec3 n)
{
    vec3 up = normalize(pc.up.xyz + vec3(0.0, 1e-6, 0.0));
    float low = 1.0 - smoothstep(-0.4, 0.6, dot(n, up));
    vec2 p = vUV * vec2(7.0, 5.0);
    float blotch = dust_noise(p) * 0.55 + dust_noise(p * 2.7 + 3.1) * 0.3 + dust_noise(p * 7.3 + 7.7) * 0.15;
    return low * mix(0.25, 1.0, smoothstep(0.35, 0.7, blotch));
}

// The track's dust on a car (Sega Rally 2 Native's dusty paint): a film of the ground's own colour
// (beside the car in the last frame: orange in Mexico, grey on California's tarmac)
vec3 road_dust(vec3 c, vec3 n)
{
    vec3 dirt = vec3(0.45, 0.40, 0.33);
    if (sunu.env.x > 0.5)
        dirt = 0.5 * (textureLod(world_env, vec2(0.15, 0.8), 4.0).rgb + textureLod(world_env, vec2(0.85, 0.8), 4.0).rgb);
    g_dust = car_dust(n);
    return mix(c, dirt, 0.35 * g_dust);
}

vec3 clear_coat(vec3 c, vec3 n)
{
    vec3 eye = normalize(-vView);
    vec3 up = normalize(pc.up.xyz + vec3(0.0, 1e-6, 0.0));
    float ndv = clamp(dot(n, eye), 0.0, 1.0);
    // Not showroom cars (Sega Rally 2 Native's): dustier low down and on the sides, where the wheels
    // throw the dirt, than on the roof and the bonnet
    float clean = 1.0 - 0.7 * g_dust;
    float fres = (0.1 + (0.6 - 0.1) * pow(1.0 - ndv, 5.0)) * clean;
    vec3 r = reflect(-eye, n);
    float h = dot(r, up);
    // a pale horizon going up into a blue sky; below, the grey road, as bright as it is. With the
    // track's fog, its colour at the horizon and a deeper one above: the same clear blue sky on
    // Louisiana's dusky forest was out of place
    vec3 horizon = vec3(0.88, 0.90, 0.94), zenith = vec3(0.38, 0.55, 0.86);
    if ((pc.flags & FOG) != 0u) horizon = pc.fog.rgb, zenith = pc.fog.rgb * vec3(0.55, 0.7, 1.0);
    // All of it soft: the cars are a few hundred points each, and a sharp horizon or a small sun
    // traced the edges of their triangles across the paint (Sergi, 2026-12-11)
    vec3 sky = mix(horizon, zenith, smoothstep(0.0, 0.9, h));
    vec3 env = mix(vec3(0.30, 0.29, 0.27), sky, smoothstep(-0.35, 0.35, h));
    if (sunu.env.x > 0.5) {
        vec3 world = world_reflection(r, up, 1.5);
        if (world.r >= 0.0) env = world;
    }
    c = mix(c, env * 0.9, fres);
    // the sun's sheen, where the sun falls (in the shade a little of it stays, the sky's)
    float sheen = pow(max(dot(r, sunu.sun.xyz), 0.0), 30.0) * 0.8 + pow(max(dot(r, sunu.sun.xyz), 0.0), 8.0) * 0.1;
    return c + vec3(1.0, 0.97, 0.9) * sheen * mix(0.15, 1.0, g_lit);
}

// How far away the texture is for key_coverage, as a mipmap level. With the anisotropic filter
// the level the card picks follows the pixel's shorter side, near 0 on a wall seen at a slant,
// while the alpha it returns is already the share of the longer side: the windows of the
// beach's buildings (a colour-keyed wall over a dark one) are then cut as a near edge and
// drop out in dark patches that crawl as the car moves (Sergi, 2026-12-05, California's
// promenade). So the longer side decides too.
float key_lod(vec2 uv)
{
    float lod = textureQueryLod(tex, uv).x;          // (0 without mipmaps, as the original)
    if ((pc.flags & MIPMAPS) == 0u) return lod;
    vec2 size = vec2(textureSize(tex, 0).xy);
    vec2 dx = dFdx(uv) * size, dy = dFdy(uv) * size;
    return max(lod, 0.5 * log2(max(max(dot(dx, dx), dot(dy, dy)), 1e-8)));
}

// A colour-keyed edge with MSAA: partial sample coverage in the place of the colour
// key's yes or no (NicoEngine's opaque_coverage, r3d.frag), so the outlines of trees and
// fences, which are in the textures, are smooth too. The edge stays where it was, a pixel
// wide: these textures are small and drawn large, and their alpha by itself is many wide.
// Far away (a smaller mipmap, lod over 0) the alpha is the share of the pixel the tree
// has: that many samples. Without MSAA the thin ones would be under half everywhere and
// vanish, so there it counts for more the smaller they are.
void key_coverage(float alpha, float lod)
{
    int samples = int(pc.samples);
    if (samples <= 1) {
        if (alpha * (1.0 + 0.25 * lod) < 0.5) discard;
        return;
    }
    float edge = (alpha - 0.5) / max(fwidth(alpha), 1e-4) + 0.5;
    edge = mix(edge, alpha, clamp(lod, 0.0, 1.0));
    int covered = clamp(int(edge * float(samples) + 0.5), 0, samples);
    if (covered == 0) discard;
    gl_SampleMask[0] = (1 << covered) - 1;
}

void main()
{
    gl_SampleMask[0] = -1;                           // written somewhere: must be on every path
    vec4 c = vColor;
    if ((pc.flags & TEXTURED) != 0u) {
        vec4 t = textureGrad(tex, vec3(vUV, (pc.flags & COLORKEY) != 0u ? 1.0 : 0.0), dFdx(vUVmid), dFdy(vUVmid));
        if ((pc.flags & COLORKEY) != 0u) key_coverage(t.a, key_lod(vUVmid));
        uint blend = (pc.flags >> 8) & 15u;          // D3DTEXTUREBLEND
        if (blend == 1u || blend == 7u) {             // DECAL, COPY
            c = t;
        } else if (blend == 3u) {                     // DECALALPHA
            c = vec4(mix(vColor.rgb, t.rgb, t.a), vColor.a);
        } else if (blend == 2u) {                     // MODULATE: the texture's alpha if it has one
            c = vec4(t.rgb * vColor.rgb, (pc.flags & TEXALPHA) != 0u ? t.a : vColor.a);
        } else if (blend == 8u) {                     // ADD
            c = vec4(min(t.rgb + vColor.rgb, 1.0), t.a * vColor.a);
        } else {                                      // MODULATEALPHA and the rest
            c = t * vColor;
        }
    }
    vec3 n = cross(dFdx(vView), dFdy(vView));
    n = length(n) > 0.0 ? normalize(n) : vec3(0.0, 0.0, 1.0);
    if (dot(n, vView) > 0.0) n = -n;
    // The cars lit by their smooth normals too (vk_tl.inc's t_car_normals), not by their faces: lit
    // face by face their triangles showed, on the windows and the pillars beside them, under the coat
    // as much as with it (Sergi's F9s, Mexico, 2026-12-11). Their see-through layers (the glass,
    // DECAL) have none of their own: the sun only casts on them, it does not shade them by their faces
    bool car = (pc.flags & CAR) != 0u, opaque_car = car && (pc.flags & DECAL) == 0u;
    vec3 sn = n;
    if (opaque_car && vNormal.w > 0.5 && length(vNormal.xyz) > 0.0) {
        sn = normalize(vNormal.xyz);
        if (dot(sn, vView) > 0.0) sn = -sn;
    }
    g_glass = car && !opaque_car;
    if (opaque_car && sunu.params.y > 0.5 && pc.lens.z > 0.0) c.rgb = road_dust(c.rgb, sn);
    if ((pc.flags & SUNLIT) != 0u) c.rgb *= sun_light(sn);
    // (with SUN, our light: without it the cars stay as the game had them)
    // (the opaque parts: the glass's see-through layers over them each added the coat again, with
    // normals of their own that showed their triangles; Sergi's F9, 2026-12-11)
    if (opaque_car && sunu.params.y > 0.5 && pc.lens.z > 0.0) c.rgb = clear_coat(c.rgb, sn);
    if ((pc.flags & SPECULAR) != 0u) c.rgb = min(c.rgb + vSpec.rgb, 1.0);
    if ((pc.flags & FOG) != 0u) {
        float f = vSpec.a;                            // vertex fog: the specular's alpha
        uint mode = uint(pc.fogp.x);
        // table fog: by depth, or by eye distance (W) when its range is beyond 0..1
        // (the race: linear, 0 to 2700)
        float z = pc.fogp.z > 1.0 ? vEyeW : 1.0 - gl_FragCoord.z;   // (the game's z: tl.vert)
        if (mode == 1u) f = exp(-pc.fogp.w * z);
        else if (mode == 2u) f = exp(-(pc.fogp.w * z) * (pc.fogp.w * z));
        else if (mode == 3u) f = (pc.fogp.z - z) / max(pc.fogp.z - pc.fogp.y, 1e-6);
        c.rgb = mix(pc.fog.rgb, c.rgb, clamp(f, 0.0, 1.0));
    }
    if ((pc.flags & ALPHATEST) != 0u && c.a * 255.0 < pc.aref) discard;
    outColor = c;
    // SPB_SHOW_NORMALS=1: the face's normal in view space, turned towards the camera (x red, y green, z blue)
    if (pc.lens.w > 0.5) {
        vec3 n = cross(dFdx(vView), dFdy(vView));
        n = length(n) > 0.0 ? normalize(n) : vec3(0.0, 0.0, 1.0);
        if (dot(n, vView) > 0.0) n = -n;
        outColor = vec4(n * 0.5 + 0.5, c.a);
        // 2: how much it faces up in the world (white up, black sideways or down)
        if (pc.lens.w > 1.5) outColor = vec4(vec3(max(dot(n, normalize(pc.up.xyz + vec3(0.0, 1e-6, 0.0))), 0.0)), c.a);
        // 3: the sun's light alone (SUN SHADOWS)
        if (pc.lens.w > 2.5) outColor = vec4((pc.flags & SUNLIT) != 0u ? sun_light(n) : vec3(1.0), c.a);
        // 4: what the cars' paint mirrors of the world (world_reflection), sharp; the rest as it is
        if (pc.lens.w > 3.5) {
            vec3 up = normalize(pc.up.xyz + vec3(0.0, 1e-6, 0.0)), w = world_reflection(reflect(normalize(vView), sn), up, 0.0);
            outColor = opaque_car && w.r >= 0.0 ? vec4(w, 1.0) : c;
        }
    }
}
