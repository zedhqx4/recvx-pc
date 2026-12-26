// PC port: final presentation pass of the SDL_GPU backend (NTSC colours, RGB range, brightness / contrast / gamma, Bayer dither). Port of the OpenGL shader in
// pc/src/gfx/gl/pc_gfx_sdlgpu.c's sibling pc_gfx_gl.c (post_prepare): the maths is the same line for line.
// Differences forced by the API: the scene texture has row 0 on top, so the source coordinate is vUv from fullscreen.vert (0..1 across the viewport, v
// down); and the Bayer matrix is indexed with y counted from the BOTTOM (window height - 1 - y) so the dither pattern is the same one OpenGL drew.
// The window pixel is rebuilt from vUv (origin + floor(vUv * size)) instead of reading gl_FragCoord: the only input of this shader is then the same
// TEXCOORD0 the vertex shader writes, as in blur.frag. Direct3D 12 refused a pipeline whose pixel shader read only SV_Position (E_INVALIDARG).
#version 450

layout(location = 0) in vec2 vUv;
layout(set = 2, binding = 0) uniform sampler2D uSrc;
layout(set = 3, binding = 0, std140) uniform PostUniforms
{
    vec4 a;    // origin.xy (top-left of the picture, window pixels), size.xy of the picture
    vec4 b;    // dither amplitude, ntsc mix, brightness, contrast
    vec4 c;    // gamma, window height, 0, 0
    ivec4 i;   // rgb mode, 0, 0, 0
} u;
layout(location = 0) out vec4 o;

vec3 decodeGamma(vec3 c, float g)
{
    c = clamp(c, 0.0, 1.0);
    vec3 lo = c * 12.92;
    vec3 hi = 1.055 * pow(c, vec3(1.0 / g)) - 0.055;
    return vec3(c.r <= 0.00313066844250063 ? lo.r : hi.r, c.g <= 0.00313066844250063 ? lo.g : hi.g, c.b <= 0.00313066844250063 ? lo.b : hi.b);
}

vec3 ntscToSrgb(vec3 c)
{
    const mat3x3 toXyz = mat3x3(0.6068909, 0.1735011, 0.2003480, 0.2989164, 0.5865990, 0.1144845, 0.0000000, 0.0660957, 1.1162243);
    const mat3x3 toSrgb = mat3x3(3.2404542, -1.5371385, -0.4985314, -0.9692660, 1.8760108, 0.0415560, 0.0556434, -0.2040259, 1.0572252);
    vec3 v = pow(max(c, vec3(0.0)), vec3(2.2));
    vec3 xyz = v * toXyz;
    return decodeGamma(xyz * toSrgb, 2.4);
}

float bayer8(ivec2 p)
{
    int x = p.x & 7, y = p.y & 7, a = x ^ y;
    int v = ((a & 1) << 5) | ((y & 1) << 4) | ((a & 2) << 2) | ((y & 2) << 1) | ((a & 4) >> 1) | ((y & 4) >> 2);
    return (float(v) + 0.5) / 64.0;
}

void main()
{
    float amp = u.b.x, ntsc = u.b.y, bri = u.b.z, con = u.b.w, gam = u.c.x;
    int mode = u.i.x;
    vec3 c = texture(uSrc, vUv).rgb;
    if (ntsc > 0.0) c = mix(c, ntscToSrgb(c), ntsc);
    if (mode == 1) c = clamp((c * 255.0 - 16.0) / 219.0, 0.0, 1.0);
    else if (mode == 2) c = c * (219.0 / 255.0) + (16.0 / 255.0);
    c = clamp((c - vec3(0.5)) * con + vec3(0.5 + bri), 0.0, 1.0);
    c = pow(c, vec3(1.0 / max(gam, 0.01)));
    ivec2 win = ivec2(floor(u.a.xy + vUv * u.a.zw));   // window pixel, y from the top
    ivec2 px = ivec2(win.x, int(u.c.y) - 1 - win.y);
    c += (bayer8(px) - 0.5) * amp / 255.0;
    o = vec4(c, 1.0);
}
