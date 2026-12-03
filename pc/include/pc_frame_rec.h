/* Grabador de comandos del renderer (F2 de coord/PLAN_FPS.md). Opt-in: INI `frame_replay=1` (0 = apagado, por defecto).
 * Graba las llamadas publicas pcRenderer* de cada fotograma (dibujos con sus vertices y estado, y los ajustes de estado) y puede
 * repetirlas llamando a esas mismas funciones. El estado persistente (mezcla, proyeccion, niebla, scissor...) se fotografia al
 * empezar el fotograma, de modo que repetirlo parte del mismo estado que el original. Con la opcion apagada no cuesta nada:
 * cada gancho es un `if` sobre un entero. */
#pragma once
#include "pc_renderer.h"
#include "pc_frame_interp.h"

extern int pc_frame_rec_mode;        /* bits: 1 = grabar y verificar la repeticion (INI frame_replay), 2 = grabar para interpolar (INI frame_interp) */
extern int pc_frame_rec_replaying;   /* 1 mientras se repite: los ganchos no vuelven a grabar */

#define PCREC(call) do { if (pc_frame_rec_mode && !pc_frame_rec_replaying) { call; } } while (0)

typedef struct {
    unsigned int cmds, draws, vertices, mutations, updates, bytes;
    int overflow;                    /* 1: el fotograma no cupo en el limite de memoria (la repeticion no es valida) */
} PcFrameRecStats;

void pcFrameRecInit(void);
void pcFrameRecFrameBegin(void);     /* inicio de fotograma: fotografia el estado y vacia la lista */
void pcFrameRecGetStats(PcFrameRecStats* out);
void pcFrameRecApplyInitialState(void);   /* repetir paso 1: el estado persistente que habia al empezar el fotograma */
void pcFrameRecReplayCommands(void);      /* repetir paso 2 (tras limpiar el destino): las llamadas grabadas, en orden */

void pcFrameRecSetProjection(float projection, float aw, float ah, float ox, float oy, float near_value, float far_value);
void pcFrameRecSetRenderScale(float sx, float sy);
void pcFrameRecSetClearColor(float r, float g, float b, float a);
void pcFrameRecClear(float r, float g, float b, float a, int clear_depth);
void pcFrameRecSetDepthMode(int depth_test, int depth_write);
void pcFrameRecSetScissor(int enabled, int x, int y, int width, int height);
void pcFrameRecSetGlobalFog(int enabled, float r, float g, float b);
void pcFrameRecSetBlend(int second_context, const PcBlendEquation* equation);
void pcFrameRecSetTextureCombine(int function, int texture_alpha);
void pcFrameRecBindTexture(unsigned int texture, int render_texture);
void pcFrameRecConfigureTexture(unsigned int texture, int linear, int wrap_u, int wrap_v);
void pcFrameRecDraw(int topology, const PcNativeVertex* vertices, int count, const PcNativeDrawState* state);
void pcFrameRecFlush(int two_pass);
void pcFrameRecShadow(int what, float x0, float y0, float x1, float y1, int shade);   /* what: 0 begin, 1 end, 2 compose */
void pcFrameRecCopyToRenderTexture(int sx0, int sy0, int sx1, int sy1, int dx0, int dy0, int dx1, int dy1);
void pcFrameRecUpdateTexture(unsigned int texture, const unsigned char* rgba, int width, int height);   /* se graba con sus pixeles y se repite en orden */
void pcFrameRecMutation(void);

/* F3b: fotograma intermedio. pcFrameInterpPrepare se llama al empezar la espera de Ps2SwapDBuff con Ps2_vcount: si el fotograma
 * nuevo esta listo antes del 1er VBLANK y no es un corte, lo repite con las posiciones a medio camino entre el anterior y el nuevo en
 * el 2o conjunto de destinos y devuelve 1; pcFrameInterpShow lo presenta (el que llama espera antes al 1er VBLANK). */
int pcFrameInterpPrepare(unsigned int vcount);
void pcFrameInterpShow(void);
int pcFrameRecPlanInterp(PcInterpStats* stats);
void pcFrameRecReplayCommandsInterp(float t);       /* textura cambiada a mitad de fotograma: la repeticion al final no seria fiel */

/* topologias de pcFrameRecDraw */
enum { PCREC_STRIP, PCREC_TRIANGLES, PCREC_POINTS, PCREC_LINES, PCREC_LINESTRIP, PCREC_SCREEN_TRIANGLES };
