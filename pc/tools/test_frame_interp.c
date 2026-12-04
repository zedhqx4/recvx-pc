/* Prueba de pc_frame_interp (sin GL): gcc -I pc/include pc/tools/test_frame_interp.c pc/src/pc_frame_interp.c -lm -o test_frame_interp */
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "pc_frame_interp.h"

#define MAXD 64
static PcNativeVertex va[MAXD][4], vb[MAXD][4];
static PcInterpDraw A[MAXD], B[MAXD];
static int fails;
#define CHECK(c, msg) do { if (!(c)) { printf("FALLA: %s (linea %d)\n", msg, __LINE__); fails++; } } while (0)

static void setup(int na, int nb, float move)
{
    int i, k;
    memset(va, 0, sizeof(va)); memset(vb, 0, sizeof(vb)); memset(A, 0, sizeof(A)); memset(B, 0, sizeof(B));
    for (i = 0; i < MAXD; i++) for (k = 0; k < 4; k++) {
        va[i][k].x = (float)(100 + i * 5 + k * 10); va[i][k].y = (float)(50 + i * 3 + k * 7); va[i][k].u = (float)(i % 5) + (float)k * 0.25f; va[i][k].v = (float)(i % 7) * 0.5f; va[i][k].q = 1.0f;
        vb[i][k] = va[i][k]; vb[i][k].x += move; vb[i][k].y += move * 0.5f; vb[i][k].z = 7.0f;
    }
    for (i = 0; i < na; i++) { A[i].topology = 0; A[i].count = 4; A[i].texture = 10 + i % 3; A[i].screen_space = 3; A[i].textured = 1; A[i].v = va[i]; }
    for (i = 0; i < nb; i++) { B[i].topology = 0; B[i].count = 4; B[i].texture = 10 + i % 3; B[i].screen_space = 3; B[i].textured = 1; B[i].v = vb[i]; }
}

int main(void)
{
    int pair[MAXD]; unsigned char lerp[MAXD]; PcInterpStats st; int cut, i;
    PcNativeVertex out[4];

    /* 1. movimiento pequeno: todo emparejado y mezclado, sin corte */
    setup(20, 20, 4.0f);
    cut = pcInterpPlan(A, 20, B, 20, NULL, pair, lerp, &st);
    CHECK(!cut && st.paired == 20 && st.lerped == 20 && st.rejected_far == 0, "movimiento pequeno");
    for (i = 0; i < 20; i++) CHECK(pair[i] == i && lerp[i], "pareja i=i");

    /* 2. un dibujo nuevo en B (insercion): el resto se re-empareja */
    setup(20, 21, 3.0f);
    { int k; for (k = 20; k > 10; k--) { B[k] = B[k - 1]; } B[10].count = 4; B[10].texture = 99; B[10].v = vb[30]; B[10].screen_space = 3; }
    cut = pcInterpPlan(A, 20, B, 21, NULL, pair, lerp, &st);
    CHECK(!cut && st.paired >= 20 && pair[10] == -1, "insercion");

    /* 3. corte de camara: todos los dibujos saltan mas de far_px */
    setup(20, 20, 300.0f);
    cut = pcInterpPlan(A, 20, B, 20, NULL, pair, lerp, &st);
    CHECK(cut && st.lerped == 0 && st.rejected_far == 20, "corte por salto");

    /* 4. cambio de sala: dibujos distintos (otra textura/numero) -> pocas parejas -> corte */
    setup(20, 20, 2.0f);
    for (i = 0; i < 20; i++) B[i].texture = 500 + i;
    cut = pcInterpPlan(A, 20, B, 20, NULL, pair, lerp, &st);
    CHECK(cut && st.paired == 0, "cambio de escena");

    /* 5. 2D/UI (screen_space 1) y modo 0 no se mezclan ni cuentan */
    setup(10, 10, 5.0f);
    for (i = 0; i < 10; i++) { A[i].screen_space = 1; B[i].screen_space = 1; }
    cut = pcInterpPlan(A, 10, B, 10, NULL, pair, lerp, &st);
    CHECK(cut && st.draws_3d == 0 && pair[0] == -1 && !lerp[0], "UI sin 3D => sin intermedio");

    /* 6. un salto aislado (objeto que aparece lejos) no provoca corte si el resto es continuo */
    setup(20, 20, 3.0f);
    for (i = 0; i < 4; i++) vb[7][i].x += 400.0f;
    cut = pcInterpPlan(A, 20, B, 20, NULL, pair, lerp, &st);
    CHECK(!cut && st.rejected_far == 1 && !lerp[7] && lerp[6] && lerp[8], "salto aislado");

    /* 7. mezcla de vertices: x,y a medio camino; z/u del fotograma B */
    setup(1, 1, 10.0f);
    pcInterpVertices(va[0], vb[0], 4, 0.5f, out);
    CHECK(fabsf(out[0].x - (va[0][0].x + 5.0f)) < 1e-4f && fabsf(out[0].y - (va[0][0].y + 2.5f)) < 1e-4f, "lerp x,y");
    CHECK(out[0].z == 7.0f && out[0].u == vb[0][0].u, "z,u de B");
    CHECK(fabsf(out[0].x - vb[0][0].x) > 1.0f, "no copia B en x");

    /* 8. t=1 reproduce B exacto en x,y (condicion de identidad en el fotograma real) */
    pcInterpVertices(va[0], vb[0], 4, 1.0f, out);
    CHECK(out[1].x == vb[0][1].x && out[1].y == vb[0][1].y, "t=1 == B");

    /* 9. A vacio (primer fotograma): corte */
    setup(0, 5, 1.0f);
    cut = pcInterpPlan(A, 0, B, 5, NULL, pair, lerp, &st);
    CHECK(cut && st.paired == 0, "sin fotograma previo");

    /* 10. misma clave pero otra malla (otras u,v): no se empareja, no se mezcla */
    setup(20, 20, 3.0f);
    for (i = 0; i < 4; i++) vb[5][i].u += 2.0f;
    cut = pcInterpPlan(A, 20, B, 20, NULL, pair, lerp, &st);
    CHECK(!cut && pair[5] == -1 && !lerp[5] && st.rejected_uv == 1 && lerp[4] && lerp[6], "otra malla");

    /* 11. mismo trozo de malla que se mueve lejos (pero < far_px) se mezcla; no es corte si es uno solo */
    setup(20, 20, 3.0f);
    for (i = 0; i < 4; i++) vb[9][i].x += 150.0f;
    cut = pcInterpPlan(A, 20, B, 20, NULL, pair, lerp, &st);
    CHECK(!cut && lerp[9] && st.rejected_far == 0, "salto grande misma malla");

    /* 12. desplazamiento mediano alto en casi todo => corte aunque no pase far_px */
    setup(20, 20, 100.0f);
    cut = pcInterpPlan(A, 20, B, 20, NULL, pair, lerp, &st);
    CHECK(cut && st.median_px > 48.0f && st.rejected_far == 0, "mediana alta");

    /* 13. mascara de modos: solo modo 2 => dibujos de modo 3 no cuentan */
    { PcInterpParams prm; pcInterpDefaults(&prm); prm.mode_mask = 1 << 2;
      setup(10, 10, 3.0f);
      cut = pcInterpPlan(A, 10, B, 10, &prm, pair, lerp, &st);
      CHECK(cut && st.draws_3d == 0, "mascara de modos");
      for (i = 0; i < 10; i++) { A[i].screen_space = 2; B[i].screen_space = 2; }
      cut = pcInterpPlan(A, 10, B, 10, &prm, pair, lerp, &st);
      CHECK(!cut && st.lerped == 10, "modo 2 permitido"); }

    /* 14. u,v crudas multiplicadas por q (modo 3/4): u/q igual => misma malla */
    setup(5, 5, 3.0f);
    for (i = 0; i < 5; i++) { int k; for (k = 0; k < 4; k++) { va[i][k].q = 1.0f; vb[i][k].q = 2.0f; vb[i][k].u = va[i][k].u * 2.0f; vb[i][k].v = va[i][k].v * 2.0f; } }
    cut = pcInterpPlan(A, 5, B, 5, NULL, pair, lerp, &st);
    CHECK(!cut && st.paired == 5, "u/q igual");

    printf(fails ? "%d fallos\n" : "OK: todas las pruebas de pc_frame_interp\n", fails);
    return fails != 0;
}
