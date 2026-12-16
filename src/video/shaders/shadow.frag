#version 450
// SUN SHADOWS: a polygon drawn into the sun's shadow map (tl.vert with SHADOW_MAP, vk_tl.inc's
// t_shadow_pipeline). Only its depth, cut where tl.frag cuts the picture: the colour key and the
// alpha test. (Its own shader: tl.frag reads the map, which is being drawn here.)
layout(set = 0, binding = 0) uniform sampler2DArray tex;   // layers: 0 without the colour key, 1 with it
layout(set = 1, binding = 1) uniform Sun {
    mat4 shadow[3];  // view space to the near, middle and far maps
    vec4 sun;
    vec4 params;     // w: how far casters go
    vec4 cascade[3];  // normal offset, depth bias, blend start and end (metres)
    vec4 sky;
    vec4 env;        // tl.frag's
} sunu;

layout(push_constant) uniform PC {
    vec4 src;
    vec4 fog;
    vec4 fogp;
    uint flags;
    float aref;
    float samples;
    float order;
    vec4 lens;
    vec4 up;
} pc;

layout(location = 0) centroid in vec4 vColor;
layout(location = 2) centroid in vec2 vUV;
layout(location = 4) in vec2 vUVmid;
layout(location = 5) in vec3 vView;

const uint TEXTURED = 1u, ALPHATEST = 8u, COLORKEY = 16u, TEXALPHA = 32u;

void main()
{
    // nothing far away: the backdrops (hills, the sky's walls) are polygons with the depth test,
    // far off and tall, and darkened all the track
    // (how far, not how far ahead: the sky over the camera is far off but straight up, and with what
    // is off the screen coming to us it shaded everything; Sergi, Louisiana's start, 2026-12-10)
    if (length(vView) > sunu.params.w) discard;
    float a = vColor.a;
    if ((pc.flags & TEXTURED) != 0u) {
        vec4 t = textureGrad(tex, vec3(vUV, (pc.flags & COLORKEY) != 0u ? 1.0 : 0.0), dFdx(vUVmid), dFdy(vUVmid));
        if ((pc.flags & COLORKEY) != 0u && t.a < 0.5) discard;
        uint blend = (pc.flags >> 8) & 15u;          // D3DTEXTUREBLEND, as tl.frag
        if (blend == 1u || blend == 7u) a = t.a;
        else if (blend == 3u) a = vColor.a;
        else if (blend == 2u) a = (pc.flags & TEXALPHA) != 0u ? t.a : vColor.a;
        else a = t.a * vColor.a;
    }
    if ((pc.flags & ALPHATEST) != 0u && a * 255.0 < pc.aref) discard;
}
