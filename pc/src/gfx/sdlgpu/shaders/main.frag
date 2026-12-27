// PC port: main fragment shader of the SDL_GPU backend (Vulkan / SPIR-V). Port of the OpenGL fragment shader in pc/src/gfx/gl/pc_gfx_gl.c; the
// maths is unchanged. Resource layout (SDL_GPU, SPIR-V): fragment samplers are set 2, fragment uniform buffers set 3.
#version 450

layout(location = 0) noperspective in vec4 vColor;
layout(location = 1) in vec2 vTexCoord;
layout(location = 2) noperspective in float vFog;
layout(location = 3) in float vQ;

layout(set = 2, binding = 0) uniform sampler2D uTexture;

layout(set = 3, binding = 0, std140) uniform FragUniforms
{
    vec4 f0;    // fogColor.rgb, alphaRef
    vec4 f1;    // uvClamp: min.x, min.y, max.x, max.y
    vec4 f2;    // textureSize.xy, 0, 0
    ivec4 i0;   // textured, fogEnabled, alphaTest, screenSpace
    ivec4 i1;   // textureFunction, textureAlpha, texturePerspective, alphaPass
    ivec4 i2;   // uvClampOn, uiPremul, gsIntMod, gsIntFog
    ivec4 i3;   // zFloat, zQuant, 0, 0
} u;

#define uFogColor u.f0.xyz
#define uAlphaRef u.f0.w
#define uUvClamp u.f1
#define uTextureSize u.f2.xy
#define uTextured u.i0.x
#define uFogEnabled u.i0.y
#define uAlphaTest u.i0.z
#define uScreenSpace u.i0.w
#define uTextureFunction u.i1.x
#define uTextureAlpha u.i1.y
#define uTexturePerspective u.i1.z
#define uAlphaPass u.i1.w
#define uUvClampOn u.i2.x
#define uUiPremul u.i2.y
#define uGsIntMod u.i2.z
#define uGsIntFog u.i2.w
#define uZFloat u.i3.x
#define uZQuant u.i3.y

layout(location = 0) out vec4 oColor;

void main()
{
    vec4 c = vColor;
    if (uTextured != 0) {
        vec2 uv = vTexCoord;
        if (uScreenSpace != 0 && uTexturePerspective != 0) uv /= max(vQ, 0.000001);
        if (uUvClampOn != 0) uv = clamp(uv, uUvClamp.xy, uUvClamp.zw);
        vec4 t;
        // Premultiplied bilinear filter (2D pieces with ui_premul): see the comment in the OpenGL shader. In the centre of a texel (1x) the result
        // equals texture().
        if (uUiPremul != 0 && uTextureAlpha != 0) {
            vec2 rs = vec2(textureSize(uTexture, 0)); uv *= rs / uTextureSize;
            vec2 tp = uv - vec2(0.5); vec2 f = fract(tp); ivec2 i0 = ivec2(floor(tp)); ivec2 ts = ivec2(rs) - ivec2(1);
            vec4 a = texelFetch(uTexture, clamp(i0, ivec2(0), ts), 0);
            vec4 b = texelFetch(uTexture, clamp(i0 + ivec2(1, 0), ivec2(0), ts), 0);
            vec4 d = texelFetch(uTexture, clamp(i0 + ivec2(0, 1), ivec2(0), ts), 0);
            vec4 e = texelFetch(uTexture, clamp(i0 + ivec2(1, 1), ivec2(0), ts), 0);
            float wa = (1.0 - f.x) * (1.0 - f.y), wb = f.x * (1.0 - f.y), wd = (1.0 - f.x) * f.y, we = f.x * f.y;
            float al = wa * a.a + wb * b.a + wd * d.a + we * e.a;
            vec3 pm = wa * a.a * a.rgb + wb * b.a * b.rgb + wd * d.a * d.rgb + we * e.a * e.rgb;
            t.a = al;
            t.rgb = al > 0.00001 ? pm / al : wa * a.rgb + wb * b.rgb + wd * d.rgb + we * e.rgb;
            // mode 2: the mask (alpha) is NOT filtered, it comes from the nearest texel (hard edge like the GS/DC); colour stays alpha weighted
            if (uUiPremul == 2) t.a = texelFetch(uTexture, clamp(ivec2(floor(uv)), ivec2(0), ts), 0).a;
        } else {
            t = texture(uTexture, uv / uTextureSize);
        }
        // GS MODULATE in integers: Cs = min((Ct*Cv) >> 7, 255), with Ct and Cv of 8 bits
        if (uTextureFunction == 0) {
            c.rgb = (uGsIntMod != 0) ? min(floor(floor(t.rgb * 255.0 + 0.001) * floor(c.rgb * 255.0 + 0.001) / 128.0), vec3(255.0)) / 255.0
                                     : t.rgb * c.rgb * 1.9921875;
            if (uTextureAlpha != 0) c.a = t.a * c.a;
        } else if (uTextureFunction == 1) {
            c.rgb = t.rgb; if (uTextureAlpha != 0) c.a = t.a;
        } else if (uTextureFunction == 2) {
            c.rgb = clamp(t.rgb * c.rgb * 1.9921875 + vec3(c.a * 0.5019608), 0.0, 1.0); if (uTextureAlpha != 0) c.a = clamp(t.a + c.a, 0.0, 1.0);
        } else if (uTextureFunction == 3) {
            c.rgb = clamp(t.rgb * c.rgb * 1.9921875 + vec3(c.a * 0.5019608), 0.0, 1.0); if (uTextureAlpha != 0) c.a = t.a;
        } else {
            c = t;
        }
    }
    if (uAlphaTest != 0 && c.a < uAlphaRef) discard;
    if (uAlphaPass == 1 && c.a < 0.99609375) discard;    // integer alpha >= 128 (with half a step of margin)
    if (uAlphaPass == 2 && c.a >= 0.99609375) discard;
    // GS fog in integers: C = (F*Cs + (255-F)*FOGCOL) >> 8, Cs, F and FOGCOL of 8 bits (see the OpenGL shader for why the 255/256 matters)
    if (uFogEnabled != 0) {
        if (uGsIntFog != 0) {
            vec3 cs = clamp(floor(c.rgb * 255.0 + 0.001), 0.0, 255.0);
            float F = floor(clamp(vFog, 0.0, 1.0) * 255.0 + 0.001);
            vec3 fc = floor(uFogColor * 255.0 + 0.001);
            c.rgb = floor((F * cs + (255.0 - F) * fc) / 256.0) / 255.0;
        } else {
            c.rgb = mix(uFogColor, clamp(c.rgb, 0.0, 1.0), clamp(vFog, 0.0, 1.0));
        }
    }
    oColor = c;
    // The GS Z buffer is Z16: the interpolated Z is stored as a 16-bit integer, so near-coplanar surfaces get the SAME Z and the one drawn later
    // wins (ZTST=GEQUAL). With a 24-bit buffer they z-fought; z_quant reproduces the GS quantisation. gl_FragCoord.z is the depth in [0,1] the
    // vertex shader produced (the same number OpenGL had).
    float zs = 1.0 - gl_FragCoord.z;
    if (uZQuant != 0) zs = floor(zs * 65535.0 + 0.01) / 65535.0;
    gl_FragDepth = (uZFloat != 0) ? zs : 1.0 - zs;
}
