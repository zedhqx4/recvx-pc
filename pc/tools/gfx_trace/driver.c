/* Guion de prueba: ejercita las rutas de pc_renderer.c que ya se movieron al backend y las que se van a mover. */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "pc_renderer.h"
extern FILE* trace;
static unsigned rnd_state = 12345;
static float rnd(void) { rnd_state = rnd_state * 1664525u + 1013904223u; return (float)(rnd_state >> 8) / 16777216.0f; }
static void verts(PcNativeVertex* v, int n, int z3d)
{
    int i;
    for (i = 0; i < n; i++) {
        v[i].x = rnd() * 640.0f - 320.0f; v[i].y = rnd() * 480.0f - 240.0f; v[i].z = z3d ? 50.0f + rnd() * 900.0f : rnd() * 60000.0f;
        v[i].r = rnd(); v[i].g = rnd(); v[i].b = rnd(); v[i].a = rnd();
        v[i].u = rnd() * 64.0f; v[i].v = rnd() * 64.0f; v[i].q = 0.1f + rnd(); v[i].fog = rnd();
    }
}
int main(int argc, char** argv)
{
    PcNativeVertex v[24]; PcNativeDrawState s; PcBlendEquation eq; unsigned char px[16 * 16 * 4];
    unsigned tex[4]; int i, ss, pass;
    trace = fopen(argc > 1 ? argv[1] : "trace.txt", "w");
    memset(px, 0x80, sizeof(px));
    pcRendererInit(640, 480);
    pcRendererSetProjection(500.0f, 640.0f / 480.0f, 1.0f, 320.0f, 240.0f, 1.0f, 20000.0f);
    tex[0] = pcRendererLoadTextureRGBA(px, 16, 16, 1);
    tex[1] = pcRendererLoadTextureRGBA(px, 16, 16, 0);
    tex[2] = pcRendererLoadTextureRGBA(px, 8, 8, 1);
    pcRendererUpdateTextureRGBA(tex[2], px, 8, 8);
    pcRendererUpdateTextureRGBA(tex[2], px, 16, 16);
    pcRendererConfigureTexture(tex[1], 1, 1, 2);
    pcRendererConfigureTexture(tex[0], 0, 0, 0);
    pcRendererSetTextureLogicalSize(tex[0], 32, 32);
    for (pass = 0; pass < 3; pass++) {
        if (pass == 1) pcRendererCaptureBurst(2);   /* F8: el volcado del frame usa glReadPixels */
        pcRendererBeginFrame();
        pcRendererClear(0.1f, 0.2f, 0.3f, 1.0f, 1);
        for (ss = 0; ss <= 4; ss++) {
            for (i = 0; i < 6; i++) {
                memset(&s, 0, sizeof(s));
                s.texture = tex[i % 3]; s.texture_width = 16; s.texture_height = 16; s.textured = (i & 1) == 0;
                s.screen_space = ss; s.depth_test = i & 1; s.depth_write = (i >> 1) & 1; s.blend = (i >> 1) & 1;
                s.alpha_test = i == 3; s.alpha_ref = 0.5f; s.fog = i & 1; s.cull_backfaces = i == 4;
                s.premultiplied_alpha = i == 5; s.linear_filter = i & 1; s.ui_premul_filter = i == 5 ? 2 : 0;
                s.texture_function = i % 3; s.texture_alpha = i & 1; s.texture_perspective = i == 2;
                s.zbuff_a = 100.0f; s.zbuff_b = 200.0f; s.uv_clamp = i == 1; s.uv_clamp_rect[2] = 16; s.uv_clamp_rect[3] = 16;
                s.zq_force = i == 2; s.z_int = i == 3 && ss == 3; s.ot_z_valid = 1; s.ot_z = rnd() * 60000.0f; s.ot_queue = i == 5; s.immediate = i == 4;
                verts(v, 24, ss == 0);
                if (i % 3 == 0) pcRendererDrawTriangleStrip(v, 6 + i, &s);
                else if (i % 3 == 1) pcRendererDrawTriangles(v, 6, &s);
                else pcRendererDrawTriangleStrip(v, 8, &s);
            }
        }
        memset(&s, 0, sizeof(s)); s.texture = tex[0]; s.texture_width = 16; s.texture_height = 16; s.textured = 1; s.screen_space = 1;
        verts(v, 24, 0);
        pcRendererDrawPoints(v, 3, &s); pcRendererDrawLines(v, 4, &s); pcRendererDrawLineStrip(v, 5, &s);
        pcRendererDrawScreenTriangles(v, 6, &s); pcRendererDrawTriangles(v, 6, NULL);
        /* mezclas, scissor, niebla, modo de profundidad */
        eq.a = 0; eq.b = 1; eq.c = 0; eq.d = 1; eq.fix = 64; pcRendererSetBlend(&eq);
        eq.a = 1; eq.b = 0; eq.c = 1; eq.d = 2; pcRendererSetBlend2(&eq);
        eq.a = 0; eq.b = 2; eq.c = 2; eq.d = 0; eq.fix = 128; pcRendererSetBlend(&eq);
        { int ka, kb, kc, kd; for (ka = 0; ka < 3; ka++) for (kb = 0; kb < 3; kb++) for (kc = 0; kc < 3; kc++) for (kd = 0; kd < 3; kd++) { PcBlendEquation q; q.a = ka; q.b = kb; q.c = kc; q.d = kd; q.fix = 100; pcRendererSetBlend(&q); s.blend = 1; s.screen_space = 1; pcRendererDrawTriangles(v, 3, &s); } pcRendererSetBlend(&eq); }
        pcRendererSetScissor(1, 10, 20, 300, 200); pcRendererSetGlobalFog(1, 0.5f, 0.5f, 0.6f); pcRendererSetDepthMode(1, 0);
        s.blend = 1; s.screen_space = 3; s.zbuff_a = 3; s.zbuff_b = 4; pcRendererDrawTriangleStrip(v, 6, &s);
        pcRendererSetScissor(0, 0, 0, 0, 0); pcRendererSetGlobalFog(0, 0, 0, 0); pcRendererSetDepthMode(-1, -1);
        pcRendererSetIntegerZ(1); pcRendererDrawTriangleStrip(v, 6, &s); pcRendererSetIntegerZ(0);
        pcRendererSetZQuantForce(1, 1); pcRendererDrawTriangleStrip(v, 6, &s); pcRendererSetZQuantForce(1, 0);
        /* sombras, copias, textura de render, lectura */
        pcRendererShadowBegin(); s.blend = 1; s.screen_space = 4; pcRendererDrawTriangleStrip(v, 6, &s);
        pcRendererShadowCompose(10, 10, 300, 200, 128); pcRendererShadowEnd();
        pcRendererCopyScreenToRenderTexture(0, 0, 640, 480, 0, 0, 256, 256); pcRendererBindRenderTexture();
        { unsigned t = 0; pcRendererCopyScreenRectToTexture(&t, 8, 8, 64, 64, 64, 64); pcRendererCopyScreenRectToTexture(&t, 8, 8, 64, 64, 64, 64); }
        {   /* captura por bandas como la del juego (y == 0 limpia y suelta el almacenamiento), tamano distinto, fuera de pantalla */
            unsigned t = 0; int by;
            for (by = 0; by < 512; by += 128) pcRendererCopyScreenRectToTexture(&t, 0, by, 512, 128, 512, 512);
            pcRendererCopyScreenRectToTexture(&t, 0, 0, 256, 256, 256, 256);
            pcRendererCopyScreenRectToTexture(&t, 0, 0, 256, 256, 256, 256);   /* mismo tamano y y == 0: suelta el almacenamiento */
            pcRendererSetScissor(1, 5, 6, 100, 90);                          /* con scissor activo, que la copia debe restaurar */
            pcRendererCopyScreenRectToTexture(&t, 0, 64, 256, 64, 256, 256);
            pcRendererCopyScreenToRenderTexture(0, 0, 640, 480, 0, 0, 256, 256);
            pcRendererSetScissor(0, 0, 0, 0, 0);
            pcRendererCopyScreenRectToTexture(&t, 600, 440, 100, 100, 128, 128);
        }
        { static unsigned char buf2[512 * 512 * 4]; pcRendererReadScreenRect(600, 440, 100, 100, buf2); pcRendererReadScreenRect(0, 0, 512, 480, buf2); }
        { static unsigned char buf[64 * 64 * 4]; pcRendererReadScreenRect(10, 10, 64, 64, buf); }
        if (pass == 2) { for (i = 0; i < 11500; i++) { s.blend = 0; s.screen_space = 1; s.depth_test = 0; pcRendererDrawTriangles(v, 24, &s); s.texture = tex[i % 3]; } }   /* llena el flujo de vertices */
        pcRendererFlushTransparent(); pcRendererFlushTransparentI();
        if (pass == 1) pcRendererSetRenderScale(0.8f, 0.8f);
        pcRendererPresent();
        if (pass == 0) {   /* cadenas del driver para perf_log */
            char info[256]; char* q; pcRendererPerfInfo(info, (int)sizeof info);
            for (q = info; *q; q++) if (*q == '\n') *q = '|';
            fprintf(trace, "# perfinfo %s\n", info);
        }
        if (pass == 0) { pcRendererDeleteTexture(tex[1]); pcRendererSetRgbRange(1); pcRendererSetImageAdjustments(0.1f, 1.1f, 1.2f); }
        if (pass == 1) { tex[1] = pcRendererLoadTextureRGBA(px, 16, 16, 1); pcRendererSetRgbRange(0); }
    }
    pcRendererShutdown();
    fclose(trace);
    return 0;
}
