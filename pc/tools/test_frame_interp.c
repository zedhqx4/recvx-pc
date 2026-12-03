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
        va[i][k].x = (float)(100 + i * 5 + k * 10); va[i][k].y = (float)(50 + i * 3 + k * 7);
        vb[i][k] = va[i][k]; vb[i][k].x += move; vb[i][k].y += move * 0.5f; vb[i][k].z = 7.0f; vb[i][k].u = 3.0f;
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
    cut = pcInterpPlan(A, 20, B, 20, pair, lerp, &st);
    CHECK(!cut && st.paired == 20 && st.lerped == 20 && st.rejected_far == 0, "movimiento pequeno");
    for (i = 0; i < 20; i++) CHECK(pair[i] == i && lerp[i], "pareja i=i");

    /* 2. un dibujo nuevo en B (insercion): el resto se re-empareja */
    setup(20, 21, 3.0f);
    { int k; for (k = 20; k > 10; k--) { B[k] = B[k - 1]; } B[10].count = 4; B[10].texture = 99; B[10].v = vb[30]; B[10].screen_space = 3; }
    cut = pcInterpPlan(A, 20, B, 21, pair, lerp, &st);
    CHECK(!cut && st.paired >= 20 && pair[10] == -1, "insercion");

    /* 3. corte de camara: todos los dibujos saltan mas de PC_INTERP_FAR_PX */
    setup(20, 20, 300.0f);
    cut = pcInterpPlan(A, 20, B, 20, pair, lerp, &st);
    CHECK(cut && st.lerped == 0 && st.rejected_far == 20, "corte por salto");

    /* 4. cambio de sala: dibujos distintos (otra textura/numero) -> pocas parejas -> corte */
    setup(20, 20, 2.0f);
    for (i = 0; i < 20; i++) B[i].texture = 500 + i;
    cut = pcInterpPlan(A, 20, B, 20, pair, lerp, &st);
    CHECK(cut && st.paired == 0, "cambio de escena");

    /* 5. 2D/UI (screen_space 1) y modo 0 no se mezclan ni cuentan */
    setup(10, 10, 5.0f);
    for (i = 0; i < 10; i++) { A[i].screen_space = 1; B[i].screen_space = 1; }
    cut = pcInterpPlan(A, 10, B, 10, pair, lerp, &st);
    CHECK(cut && st.draws_3d == 0 && pair[0] == -1 && !lerp[0], "UI sin 3D => sin intermedio");

    /* 6. un salto aislado (objeto que aparece lejos) no provoca corte si el resto es continuo */
    setup(20, 20, 3.0f);
    for (i = 0; i < 4; i++) vb[7][i].x += 400.0f;
    cut = pcInterpPlan(A, 20, B, 20, pair, lerp, &st);
    CHECK(!cut && st.rejected_far == 1 && !lerp[7] && lerp[6] && lerp[8], "salto aislado");

    /* 7. mezcla de vertices: x,y a medio camino; z/u del fotograma B */
    setup(1, 1, 10.0f);
    pcInterpVertices(va[0], vb[0], 4, 0.5f, out);
    CHECK(fabsf(out[0].x - (va[0][0].x + 5.0f)) < 1e-4f && fabsf(out[0].y - (va[0][0].y + 2.5f)) < 1e-4f, "lerp x,y");
    CHECK(out[0].z == 7.0f && out[0].u == 3.0f, "z,u de B");
    CHECK(fabsf(out[0].x - vb[0][0].x) > 1.0f, "no copia B en x");

    /* 8. t=1 reproduce B exacto en x,y (condicion de identidad en el fotograma real) */
    pcInterpVertices(va[0], vb[0], 4, 1.0f, out);
    CHECK(out[1].x == vb[0][1].x && out[1].y == vb[0][1].y, "t=1 == B");

    /* 9. A vacio (primer fotograma): corte */
    setup(0, 5, 1.0f);
    cut = pcInterpPlan(A, 0, B, 5, pair, lerp, &st);
    CHECK(cut && st.paired == 0, "sin fotograma previo");

    printf(fails ? "%d fallos\n" : "OK: todas las pruebas de pc_frame_interp\n", fails);
    return fails != 0;
}
