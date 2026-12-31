/* Sustitutos de lo que pc_renderer.c pide al resto del port, para ejecutarlo sin ventana ni juego. */
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>
#include <SDL3/SDL.h>
extern FILE* trace;
/* Ventana falsa no nula: sin ella pcRendererPresent sale antes de dibujar y el desenfoque y el presentado no se ejercitan. */
SDL_Window* SDL_GL_GetCurrentWindow(void) { return (SDL_Window*)(size_t)1; }
/* El backend GL ahora crea el contexto y presenta (antes lo hacia la plataforma); el arnes no ejecuta esas rutas, solo necesita enlazarlas. */
bool SDL_GL_SetAttribute(SDL_GLAttr a, int v) { (void)a; (void)v; return true; }
SDL_GLContext SDL_GL_CreateContext(SDL_Window* w) { (void)w; return (SDL_GLContext)(size_t)1; }
bool SDL_GL_SetSwapInterval(int i) { (void)i; return true; }
bool SDL_GL_GetSwapInterval(int* i) { *i = 1; return true; }
bool SDL_GL_SwapWindow(SDL_Window* w) { (void)w; return true; }
const char* SDL_GetError(void) { return ""; }
bool SDL_GetWindowSizeInPixels(SDL_Window* w, int* a, int* b) { (void)w; *a = 1280; *b = 960; return true; }
int pcGameProfileEnabled(void) { return getenv("FAKE_PROFILE") != NULL; }   /* activa los timers de GPU (PROFILE) */
double pcGameProfileNowMs(void) { return 0.0; }
/* INI de prueba: variable de entorno TESTINI="clave=valor,clave=valor" */
int pcIniGet(const char* key, char* out, int size)
{
    const char* e = getenv("TESTINI"); size_t kl = strlen(key); const char* p;
    if (!e) return 0;
    for (p = e; *p; ) {
        if (strncmp(p, key, kl) == 0 && p[kl] == '=') { const char* v = p + kl + 1; size_t n = strcspn(v, ","); if ((int)n >= size) n = (size_t)size - 1; memcpy(out, v, n); out[n] = 0; return 1; }
        p += strcspn(p, ","); if (*p == ',') p++;
    }
    return 0;
}
int pcIniGetInt(const char* key, int def) { char b[64]; return pcIniGet(key, b, sizeof(b)) ? atoi(b) : def; }
void pcIniSet(const char* key, const char* value) { (void)key; (void)value; }
void pcLog(const char* fmt, ...) { va_list a; va_start(a, fmt); fputs("# ", trace); vfprintf(trace, fmt, a); fputc('\n', trace); va_end(a); }
int pcLogDebug(void) { return 0; }
void pcPlatformFatal(const char* fmt, ...) { va_list a; va_start(a, fmt); fputs("# FATAL ", trace); vfprintf(trace, fmt, a); fputc('\n', trace); va_end(a); }
int pcPerfOn(void) { return getenv("FAKE_PERF") != NULL; }   /* activa perf_log y los timers de GPU */
void pcPerfEvent(const char* what, double ms, const char* detail) { (void)ms; fprintf(trace, "# perf %s %s\n", what, detail ? detail : ""); }
float pcVideoAspect(void) { return 4.0f / 3.0f; }
static unsigned char overlay[64 * 64 * 4];
const unsigned char* pcOverlayImage(int h, int* w, int* ih) { *w = 64; *ih = 64; (void)h; return overlay; }
const unsigned char* pcOverlayBuildImage(int h, int* w, int* ih) { return pcOverlayImage(h, w, ih); }
