// PC port: motion blur pass of the SDL_GPU backend. Port of the OpenGL shader in pc/src/gfx/gl/pc_gfx_gl.c (blur_prepare): mixes the scene with the previous
// mixed image, and lets go of the history where the two differ a lot (a cut, a flash) so it does not ghost.
#version 450

layout(location = 0) in vec2 vUv;
layout(set = 2, binding = 0) uniform sampler2D uCur;
layout(set = 2, binding = 1) uniform sampler2D uHist;
layout(set = 3, binding = 0, std140) uniform BlurUniforms { vec4 k; } u;   // k.x = history weight 0..0.9
layout(location = 0) out vec4 o;

void main()
{
    vec3 c = texture(uCur, vUv).rgb;
    vec3 h = texture(uHist, vUv).rgb;
    vec3 d = abs(c - h);
    float k = u.k.x * (1.0 - smoothstep(0.5, 0.9, max(d.r, max(d.g, d.b))));
    o = vec4(mix(c, h, k), 1.0);
}
