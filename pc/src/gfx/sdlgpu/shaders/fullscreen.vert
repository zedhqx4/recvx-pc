// PC port: full-screen triangle for the SDL_GPU backend's post passes (final presentation and motion blur). No vertex buffer: the three corners come
// from gl_VertexIndex, like the OpenGL version (pc/src/gfx/gl/pc_gfx_gl.c). Draw it with 3 vertices.
//
// vUv is the texture coordinate for a texture whose row 0 is the TOP, which is how every SDL_GPU texture is stored. The OpenGL shader used
// vUv = p because its framebuffer textures had row 0 at the bottom; here NDC y = -1 is the bottom of the target, which is v = 1.
#version 450

layout(location = 0) out vec2 vUv;

void main()
{
    vec2 p = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2));
    vUv = vec2(p.x, 1.0 - p.y);
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
