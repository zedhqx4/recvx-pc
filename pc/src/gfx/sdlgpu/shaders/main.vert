// PC port: main vertex shader of the SDL_GPU backend (Vulkan / SPIR-V). Port of the OpenGL vertex shader in pc/src/gfx/gl/pc_gfx_gl.c:
// the maths is the same; only what the two APIs do differently changes.
//
//  * Clip-space depth. OpenGL clips z to [-w, w]; Vulkan, Direct3D and Metal clip it to [0, w]. Every gl_Position.z below is the OpenGL
//    value z_gl remapped as (z_gl + w) / 2. For (depth*2-1)*w that is depth*w, for depth*2-1 (w=1) it is depth, and so on. Depth written
//    to the buffer is therefore the same number OpenGL stored, which the fragment shader's gl_FragDepth then quantises like the GS.
//  * Y. SDL_GPU normalises NDC to +Y up on every driver, like OpenGL, so x/y need no change.
//
// Resource layout (SDL_GPU, SPIR-V): vertex uniform buffers are set 1. The uniform block is std140 and made only of vec4 / ivec4 slots, so
// the C side (pc_gfx_sdlgpu.c, struct VertUniforms) matches it without padding rules to remember.
#version 450

layout(location = 0) in vec3 aViewPosition;
layout(location = 1) in vec4 aColor;
layout(location = 2) in vec2 aTexCoord;
layout(location = 3) in float aFog;
layout(location = 4) in float aQ;
layout(location = 5) in vec3 aNormal;

layout(set = 1, binding = 0, std140) uniform VertUniforms
{
    vec4 p0;    // target.x, target.y, projection, near
    vec4 p1;    // aspect.x, aspect.y, offset.x, offset.y
    vec4 p2;    // far, zbuf.x, zbuf.y, textureSize.x
    vec4 p3;    // textureSize.y, 0, 0, 0
    ivec4 i0;   // screenSpace, modelPrecise, zInt, 0
} u;

#define uTarget      u.p0.xy
#define uProjection  u.p0.z
#define uNear        u.p0.w
#define uAspect      u.p1.xy
#define uOffset      u.p1.zw
#define uFar         u.p2.x
#define uZbuf        u.p2.yz
#define uTextureSize vec2(u.p2.w, u.p3.x)
#define uScreenSpace u.i0.x
#define uModelPrecise u.i0.y
#define uZInt        u.i0.z

// The GS interpolates colour and fog linearly on screen (no perspective correction); only ST carries Q
layout(location = 0) noperspective out vec4 vColor;
layout(location = 1) out vec2 vTexCoord;
layout(location = 2) noperspective out float vFog;
layout(location = 3) out float vQ;

void main()
{
    gl_PointSize = 1.0;   // Vulkan needs it for point lists; Direct3D ignores it

    // uScreenSpace == 3: RAW VU1 vertices. Same operations, same order, as pcSubmitStrip3D on the CPU: XYZ2 is 12.4 fixed point (FTOI4
    // truncates to 1/16 pixel), the GS Z is a 16-bit integer affine in Q (FTOI0 truncates), colour and fog saturate to 0..255 and truncate.
    if (uScreenSpace == 3) {
        float q = aQ; if (q > -1e-9 && q < 1e-9) q = 1e-9;
        float sz = -uZbuf.x + q * -uZbuf.y;
        float zc = (uModelPrecise != 0 && uZInt == 0) ? clamp(sz, 0.0, 65534.0) : floor(clamp(sz, 0.0, 65534.0));
        float depth = clamp(1.0 - zc / 65535.0, 0.0, 1.0);
        vec2 p = ((uModelPrecise != 0) ? aViewPosition.xy : floor(aViewPosition.xy * 16.0) / 16.0) - vec2(1728.0, 1808.0);
        vec4 c = floor(clamp(aColor, 0.0, 255.0));
        vColor = vec4(c.rgb / 255.0, min(c.a / 128.0, 1.0));
        vTexCoord = aTexCoord / q * uTextureSize; vFog = floor(clamp(aFog, 0.0, 255.0)) / 255.0; vQ = q;
        float w = 1.0 / q; vec2 n = vec2(p.x / uTarget.x * 2.0 - 1.0, 1.0 - p.y / uTarget.y * 2.0);
        gl_Position = vec4(n * w, depth * w, w);
        return;
    }
    // uScreenSpace == 4: raw registers of the EE packer (pcSubmitPrepared3D). XY = (int)(X*16)/16, Z = (int)(sz*16)/16 with sz between 0 and
    // 65534, colour and fog saturated. Unlike 3, the position is NOT homogeneous (w=1): the GS interpolates Z on screen, S/Q divides in the fragment.
    if (uScreenSpace == 4) {
        float sz = clamp(-uZbuf.x + aQ * -uZbuf.y, 0.0, 65534.0);
        float gz = (uModelPrecise != 0) ? sz : trunc(sz * 16.0) / 16.0;
        float depth = clamp(1.0 - gz / 65535.0, 0.0, 1.0);
        vec2 p = ((uModelPrecise != 0) ? aViewPosition.xy : trunc(aViewPosition.xy * 16.0) / 16.0) - vec2(1728.0, 1808.0);
        vec4 c = floor(clamp(aColor, 0.0, 255.0));
        vColor = vec4(clamp(c.rgb / 255.0, 0.0, 1.0), clamp(c.a / 128.0, 0.0, 1.0));
        vTexCoord = aTexCoord * uTextureSize; vFog = floor(clamp(aFog, 0.0, 255.0)) / 255.0; vQ = aQ;
        gl_Position = vec4(p.x / uTarget.x * 2.0 - 1.0, 1.0 - p.y / uTarget.y * 2.0, depth, 1.0);
        return;
    }
    vColor = aColor; vTexCoord = aTexCoord; vFog = aFog; vQ = aQ;

    // uScreenSpace == 2 (3D models): x,y in pixels, z = GS depth unclipped, q = 1/w. Homogeneous (x*w, y*w, z*w, w): the GPU clips against near/far
    // and the sides without generating scissor polygons. w > 0 in front (q > 0); a vertex with q <= 0 is behind the camera.
    if (uScreenSpace == 2) {
        float w = 1.0 / aQ; vec2 n = vec2(aViewPosition.x / uTarget.x * 2.0 - 1.0, 1.0 - aViewPosition.y / uTarget.y * 2.0);
        gl_Position = vec4(n * w, aViewPosition.z * w, w);
        return;
    }
    if (uScreenSpace != 0) {
        vec2 n = vec2(aViewPosition.x / uTarget.x * 2.0 - 1.0, 1.0 - aViewPosition.y / uTarget.y * 2.0);
        gl_Position = vec4(n, aViewPosition.z, 1.0);
        return;
    }
    // uScreenSpace == 0: view space. The projection matches the VU1's; no division here, so the GPU clips the triangle instead of moving its vertices.
    float z = aViewPosition.z;
    vec2 sp = vec2(aViewPosition.x * uProjection * uAspect.x, aViewPosition.y * uProjection * uAspect.y);
    float cx = sp.x * 2.0 / uTarget.x + (uOffset.x * 2.0 / uTarget.x - 1.0) * z;
    float cy = z * (1.0 - uOffset.y * 2.0 / uTarget.y) - sp.y * 2.0 / uTarget.y;
    float k = uFar / (uFar - uNear);
    gl_Position = vec4(cx, cy, k * (z - uNear), z);   // OpenGL had 2*(k*z - k*near) - z; remapped to [0, w] that is k*(z - near)
}
