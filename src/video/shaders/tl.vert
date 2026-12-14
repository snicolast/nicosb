#version 450
// The original's polygons as it hands them to Direct3D: D3DTLVERTEX, already in
// screen space (pixels of the game's 640x480 frame), z in 0..1 and 1/w.
layout(location = 0) in vec4 inPos;      // sx, sy, sz, rhw
layout(location = 1) in vec4 inColor;    // D3DCOLOR (B8G8R8A8 in memory = rgba here)
layout(location = 2) in vec4 inSpec;     // specular rgb, alpha = the fog factor
layout(location = 3) in vec2 inUV;
layout(location = 4) in vec4 inNormal;   // a car's body's smooth normal in view space, w 1 (vk_tl.inc's t_car_normals); 0 none

layout(push_constant) uniform PC {
    vec4 src;        // the game's frame size in .xy, and how far its polygons are moved in .zw
    vec4 fog;        // fog colour
    vec4 fogp;       // table fog: mode (0 = vertex fog), start, end, density
    uint flags;
    float aref;
    float samples;
    float order;     // how far into the frame's polygons this batch starts, 0..1
    vec4 lens;       // the game's lens: the point straight ahead and the focal length, in the frame's pixels (0: not known)
    vec4 up;         // the world's up in that view space
} pc;

// centroid: with MSAA a pixel at a polygon's edge is not shaded from beyond it (the
// texture's other side, across its wrap)
layout(location = 0) centroid out vec4 vColor;
layout(location = 1) centroid out vec4 vSpec;
layout(location = 2) centroid out vec2 vUV;
layout(location = 3) centroid out float vEyeW;    // 1/rhw, for the table fog
// and at the pixel's middle, for how fast the texture goes by: a centroid is not as far from the next one
layout(location = 4) out vec2 vUVmid;
// Where it is in the view space of the game's camera (Nico Frame's: the eye at the origin, looking
// down -Z, +X to the right, +Y up), from where the game put it on its frame and how far away it is
// (1/rhw, the distance the fog goes by)
layout(location = 5) out vec3 vView;
layout(location = 6) out vec4 vNormal;
// The same polygon is drawn again with the depth test EQUAL (a second pass, 507 of
// a frame's triangles in Hollywood, Sergi's F9 2026-11-30), by another pipeline:
// without invariant its depth may come out a hair different, and the pass flickers.
// (And with what main adds to the depth: vk_tl.inc's t_second_passes gives it its first pass's)
invariant gl_Position;
// SUN SHADOWS: the sun's shadow map and this frame's view of it (vk_tl.inc's TLSun)
layout(set = 1, binding = 1) uniform Sun {
    mat4 shadow[2];  // view space to each map, near the camera and all the way: x, y -1..1, z 0..1 (nearer the sun the larger)
    vec4 sun;        // towards the sun, in view space; w how much of the light a shadow takes
    vec4 params;     // x 1 / a map's size, w how far casters go
    vec4 bias;       // each map's normal offset and depth bias (xy the near one's)
    vec4 sky;        // tl.frag's
    vec4 env;        // tl.frag's
} sunu;

const uint NEARER = 0x100000u;  // drawn a little nearer: blended with the depth test, or a second pass over what is (tl_frame.h)
const uint SHADOW_MAP = 0x8000u;   // drawn into the sun's shadow map

void main()
{
    // (less than 0: behind the camera, which only what goes into the shadow map is, guest_modules.cpp)
    float w = abs(inPos.w) > 1e-8 ? 1.0 / inPos.w : 1.0;
    vec2 ndc = (inPos.xy + pc.src.zw) / pc.src.xy * 2.0 - 1.0;
    // The depth is rhw, the nearer the larger (vk_tl.inc turns the game's tests round). The
    // game's own z is 1 - rhw for every polygon it draws (measured in Mexico and California,
    // 2026-12-06), the same order; but as a float near 1 its steps are 2^-24, so far away two
    // polygons on one plane (a wall and the shadow on it: Mexico's houses, Hollywood) came out
    // a step apart here and there and fought in stripes. rhw itself is a small float there,
    // with steps a hundred times finer. (A reversed 1 - z, from the game's z with its steps,
    // was tried on 2026-11-29 and made animated objects flicker and signs vanish.)
    float depth = clamp(inPos.w, 0.0, 1.0);
    // What the game blends onto a wall (Mexico's shadows and lamp light on its houses) is a
    // polygon of its own on the wall's plane, or nearly, and with rounding some of its pixels
    // came out behind the wall and lost to it, in a mesh of dots that crawls (Sergi
    // 2026-12-06, still there with a few steps of depth bias). A 16-bit depth buffer, as the
    // cards of 1998 had, took anything within 1/65536 of the wall as level with it, and the
    // later polygon won: so these are drawn that much nearer, at most 0.4% of their distance
    // far away
    float step16 = min(1.0 / 65536.0, 0.004 * depth);
    if ((pc.flags & NEARER) != 0u) depth += step16;
    // The game also draws some walls twice, opaque both times: Mexico's houses first with a dark
    // texture, then with their own, from vertices worked out again that differ in the 7th digit
    // of rhw (its z is the same). With a 16-bit depth the second drew over the first; here a
    // part of it came out a hair behind, and the dark one showed through in stripes (Sergi's F9,
    // 2026-12-06). So what is drawn later is drawn a little nearer, up to that same 1/65536 for
    // the frame's last polygons: within it the later one wins, as on those cards
    depth += step16 * pc.order;
    // but never past 1, the end of the depth range: the HUD is drawn at rhw 1 (without the depth test), and a
    // hair further it was cut away whole (Sergi 2026-12-06)
    depth = min(depth, 1.0);
    gl_Position = vec4(ndc * w, depth * w, w);
    vColor = inColor;
    vSpec = inSpec;
    vUV = vUVmid = inUV;
    vNormal = inNormal;
    vEyeW = w;
    vView = pc.lens.z > 0.0 ? vec3((inPos.x - pc.lens.x) / pc.lens.z * w, -(inPos.y - pc.lens.y) / pc.lens.z * w, -w)
                            : vec3(0.0);
    if ((pc.flags & SHADOW_MAP) != 0u) gl_Position = sunu.shadow[int(pc.up.w)] * vec4(vView, 1.0);   // (the map in up.w)
}
