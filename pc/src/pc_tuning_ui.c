/* Ajuste de imagen dentro del juego (INI ingame_tuning=1): sustituye el texto de la pantalla "color bar" del menu de opciones por cuatro
 * filas (RGB Range, Brightness, Contrast, Gamma) que cambian el pase final de presentacion (pcRendererSet*). Los graficos salen de un atlas
 * de 512x512 que se coloca en textures/ingame_tuning.png (INI ingame_tuning_image= para otra ruta) y se dibuja encima con
 * pcUiOverlayPiece (ps2_dummy.c), en el espacio de 640x480 del juego. Sin el atlas la pantalla queda como el original.
 *
 * Valores mostrados (el atlas no trae signo): brillo 0..100 (50 = neutro), contraste 0..200 y gamma 50..200 en % (100 = neutro).
 * Pasos de uno en uno; mantener pulsado repite. Izquierda/derecha cambian el valor, arriba/abajo la fila, triangulo restablece todo,
 * el boton de cancelar o START vuelven. Todo se guarda en recvx.ini al cambiarlo. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "pc_platform.h"
#include "pc_renderer.h"
#include "../third_party/stb_image.h"

void pcUiOverlayPiece(unsigned int tex, float tw, float th, float x, float y, float w, float h,
                      float u0, float v0, float u1, float v1, unsigned int rgba, float pri);

typedef struct { int x0, y0, x1, y1; } Rect;

/* Rectangulos del atlas (texels). Las celdas de digitos son de 32 px a partir de x = 0. */
static const Rect R_RANGE_LABEL = { 188, 349, 349, 377 };
static const Rect R_BRIGHT_LABEL = { 187, 283, 336, 311 };
static const Rect R_CONTRAST_LABEL = { 187, 314, 304, 338 };
static const Rect R_GAMMA_LABEL = { 19, 282, 119, 306 };
static const Rect R_LIMITED = { 21, 315, 124, 338 };
static const Rect R_COMPLETE = { 20, 348, 146, 377 };
static const Rect R_ARROW_R = { 143, 425, 160, 443 };   /* triangulo que apunta a la derecha (mitad izquierda del lazo) */
static const Rect R_ARROW_L = { 161, 425, 178, 443 };   /* triangulo que apunta a la izquierda */
static const Rect R_BACK = { 0, 424, 134, 446 };
static const Rect R_HINT_EDIT = { 0, 424, 134, 446 };   /* pendiente: grafico de "cancelar" para el modo edicion; mientras tanto el mismo que R_BACK */
static const Rect R_TAB_TV = { 0, 40, 256, 77 };        /* "ADJUST VIA TV MONITOR" */
static const Rect R_TAB_GAME = { 68, 78, 322, 118 };    /* "ADJUST VIA GAME" */
#define DIGIT_Y0 445
#define DIGIT_H 36
#define DIGIT_W 32

static int state = -1;          /* -1 sin iniciar, 0 apagado o sin atlas, 1 activo */
static unsigned int atlas;
static int atlas_w, atlas_h;
static int row;                 /* 0 rango, 1 brillo, 2 contraste, 3 gamma */
static int tab;                 /* 0 = pantalla original (barra de colores y texto), 1 = ajuste en el juego */
static int editing;             /* en la pestana de ajuste: 0 = eligiendo fila, 1 = cambiando el valor de la fila elegida */
static int armed;               /* 0 hasta que se suelten todos los botones (el que abrio la pantalla no cuenta) */
static unsigned int prev_cur;
static unsigned int raw_dirs;   /* direcciones del informe crudo del mando, en las mascaras del DualShock 2 */
static unsigned int latch;      /* direcciones pulsadas de nuevo desde que se abrio (para el repetir al mantener) */
static int dim_percent = 50;    /* opacidad de lo que no esta seleccionado (INI ingame_tuning_dim) */
static int events_logged;
static int hold[4];             /* frames con cada direccion pulsada: arriba, derecha, abajo, izquierda */

static void init(void)
{
    char path[1100], dir[900], custom[600];
    int w = 0, h = 0, comp = 0, x, y;
    unsigned char* px;

    state = 0;
    if (!pcIniGetInt("ingame_tuning", 0))
        return;
    dim_percent = pcIniGetInt("ingame_tuning_dim", 50);
    if (dim_percent < 0) dim_percent = 0;
    if (dim_percent > 100) dim_percent = 100;
    if (pcIniGet("ingame_tuning_image", custom, sizeof custom) && custom[0]) {
        snprintf(path, sizeof path, "%s", custom);
    } else {
        pcPlatformExeDir(dir, sizeof dir);
        snprintf(path, sizeof path, "%s/textures/ingame_tuning.png", dir);
    }
    px = stbi_load(path, &w, &h, &comp, 4);
    if (!px) {
        pcLog("ingame_tuning=1: no se pudo leer %s; la pantalla queda como el original", path);
        return;
    }
    if (w != 512 || h != 512)
        pcLog("ingame_tuning: %s mide %dx%d y las posiciones del atlas esperan 512x512", path, w, h);
    /* la tira de digitos es blanco sobre negro opaco: el brillo pasa a ser el alfa */
    for (y = DIGIT_Y0; y < DIGIT_Y0 + DIGIT_H && y < h; y++) {
        for (x = 0; x < DIGIT_W * 10 && x < w; x++) {
            unsigned char* p = px + ((size_t)y * w + x) * 4u;
            unsigned char m = p[0] > p[1] ? p[0] : p[1];
            if (p[2] > m) m = p[2];
            p[0] = p[1] = p[2] = 255;
            p[3] = m;
        }
    }
    atlas = pcRendererLoadTextureRGBA(px, w, h, 1);
    stbi_image_free(px);
    if (!atlas) {
        pcLog("ingame_tuning: no se pudo subir el atlas a la GPU");
        return;
    }
    atlas_w = w;
    atlas_h = h;
    state = 1;
    pcLog("ingame_tuning=1: atlas %s (%dx%d)", path, w, h);
}

int pcTuningUiActive(void)
{
    if (state < 0) init();
    return state == 1;
}

/* 1 si esta la pestana de ajuste: el texto y el aviso originales no se dibujan. */
int pcTuningUiGameTab(void)
{
    return state == 1 && tab == 1;
}

static int to_disp_brightness(float b) { return (int)floorf(b * 100.0f + 50.5f); }
static int to_disp_percent(float v) { return (int)floorf(v * 100.0f + 0.5f); }

static void apply(int bri_d, int con_d, int gam_d)
{
    if (bri_d < 0) bri_d = 0;
    if (bri_d > 100) bri_d = 100;
    if (con_d < 0) con_d = 0;
    if (con_d > 200) con_d = 200;
    if (gam_d < 50) gam_d = 50;
    if (gam_d > 200) gam_d = 200;
    pcRendererSetImageAdjustments((float)(bri_d - 50) / 100.0f, (float)con_d / 100.0f, (float)gam_d / 100.0f);
}

static void step_value(int dir)
{
    float b, c, g;
    int bd, cd, gd;

    if (row == 0) {
        int mode = pcRendererGetRgbRange() == 0 ? 1 : 0;   /* limited (0) <-> complete (1) */
        char v[8];
        pcRendererSetRgbRange(mode);
        snprintf(v, sizeof v, "%d", mode);
        pcIniSet("RGBRange", v);
        return;
    }
    pcRendererGetImageAdjustments(&b, &c, &g);
    bd = to_disp_brightness(b);
    cd = to_disp_percent(c);
    gd = to_disp_percent(g);
    if (row == 1) bd += dir;
    else if (row == 2) cd += dir;
    else gd += dir;
    apply(bd, cd, gd);
}

static void tuning_event(const char* what)
{
    if (events_logged < 60) {
        events_logged++;
        pcLog("ingame_tuning: %s (pestana %d, fila %d, edicion %d)", what, tab, row, editing);
    }
}

static void leave(void)
{
    tab = 0;
    row = 0;
    editing = 0;
    armed = 0;
    latch = 0;
    memset(hold, 0, sizeof hold);
}

/* on/press: botones del DualShock 2 que da el juego (0x1000 arriba, 0x2000 derecha, 0x4000 abajo, 0x8000 izquierda, 0x400 L1, 0x800 R1,
 * 0x10 triangulo, 0x8 START); ok_mask y cancel_mask: los botones de aceptar y cancelar del tipo de mando elegido. Devuelve 1 si hay que
 * cerrar la pantalla. Los flancos se calculan aqui (on | press contra el cuadro anterior), asi no dependen de como entrega el juego "press".
 * Pestana 0 (original): los botones de cara cierran como antes; izquierda, derecha, L1 y R1 pasan a la pestana de ajuste.
 * Pestana 1, eligiendo: arriba/abajo cambian de fila, aceptar entra a editar, izquierda/derecha/L1/R1 vuelven a la pestana original,
 *   triangulo restablece, cancelar o START cierran la pantalla.
 * Pestana 1, editando: izquierda/derecha cambian el valor (repite al mantener), aceptar o cancelar terminan la edicion. */
int pcTuningUiInput(unsigned int on, unsigned int press, unsigned int ok_mask, unsigned int cancel_mask)
{
    static const unsigned int dir_mask[4] = { 0x1000u, 0x2000u, 0x4000u, 0x8000u };
    unsigned int cur, edge;
    int fire[4], i;
    unsigned char rd[32];

    if (state != 1) return 0;
    /* Pad[].on trae el bit de ARRIBA (0x1000) siempre encendido: Ps2_Read_Key lo suma desde el stick
       analogico con la condicion "y1 < Calibrate + 64" (Calibrate = 64, y1 nunca llega a 128). Por eso
       las direcciones salen del informe crudo del mando (activo en bajo) y de las pulsaciones nuevas del
       juego, no de "on". El resto de botones si se leen de on|press. */
    memset(rd, 0xFF, sizeof rd);
    pcPadGetState(0, rd);
    raw_dirs = ((~(unsigned int)rd[2]) & 0xF0u) << 8;
    cur = ((on | press) & 0x0FFFu) | raw_dirs | (press & 0xF000u);
    edge = cur & ~prev_cur;
    prev_cur = cur;
    if (!armed) {
        /* primera llamada tras abrir: lo que ya esta pulsado (el boton que abrio la pantalla, o un bit
           que el mando mantenga siempre activo) no cuenta como pulsacion nueva */
        char v[96];
        armed = 1;
        latch = 0;
        prev_cur = cur;
        snprintf(v, sizeof v, "abierta, botones=0x%04X on=0x%04X press=0x%04X crudo=0x%04X", cur, on & 0xFFFFu, press & 0xFFFFu, raw_dirs);
        tuning_event(v);
        return 0;
    }
    latch = (latch | edge) & cur;
    for (i = 0; i < 4; i++) {
        fire[i] = 0;
        if ((cur & latch) & dir_mask[i]) {
            hold[i]++;
            fire[i] = (edge & dir_mask[i]) || (hold[i] > 18 && ((hold[i] - 18) % 3) == 0);
        } else {
            hold[i] = 0;
        }
    }
    if (tab == 0) {
        if (edge & 0xF0u) { tuning_event("salir (pantalla original)"); leave(); return 1; }
        if (edge & (0x8000u | 0x2000u | 0x400u | 0x800u)) {
            tab = 1;
            memset(hold, 0, sizeof hold);
            tuning_event("a la pestana de ajuste");
        }
        return 0;
    }
    if (editing) {
        if (edge & (ok_mask | cancel_mask)) { editing = 0; tuning_event("fin de edicion"); return 0; }
        if (fire[1]) step_value(1);
        if (fire[3]) step_value(-1);
        return 0;
    }
    if (edge & (cancel_mask | 0x8u)) { tuning_event("salir"); leave(); return 1; }
    if (edge & ok_mask) { editing = 1; tuning_event("editar"); return 0; }
    if (edge & (0x8000u | 0x2000u | 0x400u | 0x800u)) {
        tab = 0;
        memset(hold, 0, sizeof hold);
        tuning_event("a la pestana original");
        return 0;
    }
    if (edge & 0x10u) {
        char v[8];
        pcRendererSetImageAdjustments(0.0f, 1.0f, 1.0f);
        pcRendererSetRgbRange(0);
        snprintf(v, sizeof v, "%d", 0);
        pcIniSet("RGBRange", v);
        tuning_event("restablecer");
        return 0;
    }
    if (fire[0] && row > 0) { row--; tuning_event("fila arriba"); }
    if (fire[2] && row < 3) { row++; tuning_event("fila abajo"); }
    return 0;
}

static void piece(const Rect* r, float x, float y, float scale, unsigned int rgba)
{
    float w = (float)(r->x1 - r->x0), h = (float)(r->y1 - r->y0);
    pcUiOverlayPiece(atlas, (float)atlas_w, (float)atlas_h, x, y, w * scale, h * scale,
                     (float)r->x0, (float)r->y0, (float)r->x1, (float)r->y1, rgba, -16.0f);
}

static void number(int value, float cx, float y, unsigned int rgba)
{
    char text[8];
    int n, i;
    float scale = 0.75f, cw = DIGIT_W * scale, x;

    snprintf(text, sizeof text, "%d", value);
    n = (int)strlen(text);
    x = cx - cw * (float)n * 0.5f;
    for (i = 0; i < n; i++) {
        float u0 = (float)((text[i] - '0') * DIGIT_W);
        pcUiOverlayPiece(atlas, (float)atlas_w, (float)atlas_h, x + cw * (float)i, y, cw, DIGIT_H * scale,
                         u0, (float)DIGIT_Y0, u0 + DIGIT_W, (float)(DIGIT_Y0 + DIGIT_H), rgba, -16.0f);
    }
}

void pcTuningUiDraw(void)
{
    static const Rect* const labels[4] = { &R_RANGE_LABEL, &R_BRIGHT_LABEL, &R_CONTRAST_LABEL, &R_GAMMA_LABEL };
    const float label_x = 64.0f, value_cx = 440.0f, row_y0 = 236.0f, row_h = 36.0f;
    float b, c, g;
    int i;

    if (state != 1) return;
    /* pestanas como en la version de GameCube: la activa a todo color, la otra apagada */
    {
        const unsigned int on_col = 0xFFFFFFFFu, off_col = 0x59FFFFFFu;
        float aw = (float)(R_ARROW_R.x1 - R_ARROW_R.x0);
        piece(&R_TAB_TV, 24.0f, 0.0f, 1.0f, tab == 0 ? on_col : off_col);
        piece(&R_TAB_GAME, 372.0f, 0.0f, 1.0f, tab == 1 ? on_col : off_col);
        piece(tab == 0 ? &R_ARROW_R : &R_ARROW_L, 326.0f - aw * 0.5f, 10.0f, 1.0f, on_col);
    }
    if (tab != 1) return;
    pcRendererGetImageAdjustments(&b, &c, &g);
    for (i = 0; i < 4; i++) {
        const Rect* lab = labels[i];
        float y = row_y0 + row_h * (float)i;
        unsigned int col = (i == row) ? 0xFFBFBFBFu : (((unsigned int)(dim_percent * 255 / 100)) << 24) | 0xBFBFBFu;   /* 0xBFBFBF es el brillo del texto original; las demas filas se atenuan (ingame_tuning_dim) */
        float lh = (float)(lab->y1 - lab->y0);

        piece(lab, label_x, y + (row_h - lh) * 0.5f, 1.0f, col);
        if (i == 0) {
            const Rect* word = pcRendererGetRgbRange() == 0 ? &R_LIMITED : &R_COMPLETE;
            float ww = (float)(word->x1 - word->x0), wh = (float)(word->y1 - word->y0);
            piece(word, value_cx - ww * 0.5f, y + (row_h - wh) * 0.5f, 1.0f, col);
        } else {
            int v = (i == 1) ? to_disp_brightness(b) : (i == 2) ? to_disp_percent(c) : to_disp_percent(g);
            number(v, value_cx, y + 4.0f, col);
        }
        if (i == row && editing) {
            piece(&R_ARROW_L, value_cx - 96.0f, y + 8.0f, 1.0f, 0xFFBFBFBFu);
            piece(&R_ARROW_R, value_cx + 80.0f, y + 8.0f, 1.0f, 0xFFBFBFBFu);
        }
    }
    piece(editing ? &R_HINT_EDIT : &R_BACK, 253.0f, 400.0f, 1.0f, 0xFFBFBFBFu);
}
