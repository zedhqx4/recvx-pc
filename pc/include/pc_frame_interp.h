/* Interpolacion de fotogramas (F3 de coord/PLAN_FPS.md): logica pura de CPU, sin GL, comprobable con pc/tools/test_frame_interp.c.
 * Dados los dibujos del fotograma anterior (A) y del actual (B): empareja los de 3D, decide cuales se pueden mezclar y si el
 * fotograma es un corte (camara fija que cambia, cambio de sala...) en cuyo caso NO se genera fotograma intermedio.
 * Solo se interpolan x,y de los vertices de los screen_space elegidos (por defecto 2, 3 y 4: posicion de pantalla ya dividida, la
 * mezcla lineal es valida); z, q, u, v, color y niebla se toman del fotograma B. Los demas modos (0 espacio de vista, 1 2D/UI) se
 * dibujan tal cual en B.
 * IDENTIDAD: dos dibujos solo se emparejan si ademas de la clave (topologia, n. vertices, textura, estado) tienen las MISMAS
 * coordenadas de textura en todos los vertices (u,v crudas o divididas por q, con tolerancia): es el mismo trozo de malla. Con la
 * identidad confirmada un desplazamiento grande es movimiento real (se mezcla); un desplazamiento absurdo (far_px) se descarta. */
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
    float far_px;                 /* desplazamiento maximo de un vertice entre dos fotogramas para mezclar un dibujo (px de 640x480) */
    float cut_median_px;          /* corte si el desplazamiento medio por dibujo (mediana de los emparejados) supera esto */
    float uv_tol;                 /* tolerancia (texels) de la comparacion de u,v */
    int uv_check;                 /* 1: exigir mismas coordenadas de textura para emparejar */
    int mode_mask;                /* bit n = se mezcla screen_space n */
    float min_paired;             /* fraccion minima de dibujos 3D emparejados */
    float max_far_frac;           /* fraccion maxima de emparejados con salto absurdo */
} PcInterpParams;

typedef struct {
    int draws_3d;                 /* dibujos elegibles del fotograma B */
    int paired;                   /* con pareja en A (misma clave e identidad) */
    int lerped;                   /* mezclados */
    int rejected_far;             /* emparejados pero con un vertice que se mueve mas de far_px */
    int rejected_uv;              /* misma clave pero otras coordenadas de textura: no son el mismo trozo de malla */
    float median_px;              /* mediana del desplazamiento medio de los emparejados */
    int cut;                      /* 1: no generar intermedio */
} PcInterpStats;

#define PC_INTERP_WINDOW 32       /* cuantos dibujos de A se miran hacia delante buscando pareja */

void pcInterpDefaults(PcInterpParams* p);
/* pair_out[nc]: indice en prev emparejado o -1; lerp_out[nc]: 1 si ese dibujo de B se debe mezclar. Devuelve stats->cut. prm NULL = valores por defecto. */
int pcInterpPlan(const PcInterpDraw* prev, int np, const PcInterpDraw* cur, int nc, const PcInterpParams* prm, int* pair_out, unsigned char* lerp_out, PcInterpStats* stats);
/* out = b con x,y = a + t * (b - a). */
void pcInterpVertices(const PcNativeVertex* a, const PcNativeVertex* b, int n, float t, PcNativeVertex* out);
