/* Interpolacion de fotogramas (F3 de coord/PLAN_FPS.md): logica pura de CPU, sin GL, comprobable con pc/tools/test_frame_interp.c.
 * Dados los dibujos del fotograma anterior (A) y del actual (B): empareja los de 3D, decide cuales se pueden mezclar y si el
 * fotograma es un corte (camara fija que cambia, cambio de sala...) en cuyo caso NO se genera fotograma intermedio.
 * Solo se interpolan x,y de los vertices de screen_space 2, 3 y 4 (posicion de pantalla ya dividida: la mezcla lineal es valida);
 * z, q, u, v, color y niebla se toman del fotograma B. Modos 0 (espacio de vista) y 1 (2D/UI) se dibujan tal cual en B. */
#pragma once
#include "pc_renderer.h"

typedef struct {
    int topology;                 /* PCREC_* */
    int count;
    unsigned int texture;
    int screen_space, textured, blend, depth_test, depth_write;
    const PcNativeVertex* v;
} PcInterpDraw;

typedef struct {
    int draws_3d;                 /* dibujos elegibles (screen_space 2..4) del fotograma B */
    int paired;                   /* con pareja en A */
    int lerped;                   /* mezclados (con pareja y sin salto grande) */
    int rejected_far;             /* con pareja pero con un vertice que se mueve mas de PC_INTERP_FAR_PX */
    int cut;                      /* 1: no generar intermedio */
} PcInterpStats;

#define PC_INTERP_WINDOW 32       /* cuantos dibujos de A se miran hacia delante buscando pareja */
#define PC_INTERP_FAR_PX 96.0f    /* desplazamiento maximo de un vertice entre dos fotogramas para seguir mezclando (px de 640x480) */
#define PC_INTERP_MIN_PAIRED 0.5f /* fraccion minima de dibujos 3D emparejados */
#define PC_INTERP_MAX_FAR 0.35f   /* fraccion maxima de emparejados con salto grande */

/* pair_out[nc]: indice en prev emparejado o -1; lerp_out[nc]: 1 si ese dibujo de B se debe mezclar. Devuelve stats->cut. */
int pcInterpPlan(const PcInterpDraw* prev, int np, const PcInterpDraw* cur, int nc, int* pair_out, unsigned char* lerp_out, PcInterpStats* stats);
/* out = b con x,y = a + t * (b - a). a, b y out pueden no coincidir en nada mas que en n. */
void pcInterpVertices(const PcNativeVertex* a, const PcNativeVertex* b, int n, float t, PcNativeVertex* out);
