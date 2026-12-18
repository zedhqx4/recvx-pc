/* Ajuste de imagen dentro del juego (INI ingame_tuning=1): la pantalla "color bar" del menu de opciones gana dos pestanas como la de GameCube:
 * "ADJUST VIA TV MONITOR" (la pantalla original) y "ADJUST VIA GAME" con cinco filas (RGB Range, Brightness, Contrast, Gamma, NTSC color) que
 * cambian el pase final de presentacion (pcRendererSet*). Los graficos salen de un atlas de 512x512 en textures/ingame_tuning.png
 * (INI ingame_tuning_image= para otra ruta) y se dibujan encima con pcUiOverlayPiece (ps2_dummy.c), en el espacio de 640x480 del juego.
 * Sin el atlas la pantalla queda como el original.
 *
 * Valores mostrados: brillo 0..100 (50 = neutro), contraste 0..200 y gamma 50..200 en % (100 = neutro), NTSC 0..100 (0 = apagado).
 * Pasos de uno en uno; mantener pulsado repite. Todo se guarda en recvx.ini al cambiarlo.
 *
 * Pie de pantalla: glifo de cancelar + "Button...back" y glifo de mapa + "default". Los glifos salen de la carpeta de controller_glyphs:
 * cancel_<familia>.png (una fila por preset, como la textura de mapa del juego), si no map_<familia>.png (fila por forma del boton de
 * cancelar), y mapkey_<familia>.png para el boton de mapa. Si no hay archivo se usa el texto del atlas sin glifo. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "pc_platform.h"
#include "pc_renderer.h"
#include "pc_hdtex.h"
#include "../third_party/stb_image.h"

void pcUiOverlayPiece(unsigned int tex, float tw, float th, float x, float y, float w, float h,
                      float u0, float v0, float u1, float v1, unsigned int rgba, float pri);

typedef struct { int x0, y0, x1, y1; } Rect;

/* Rectangulos del atlas (texels). Las celdas de digitos son de 32 px a partir de x = 0. */
static const Rect R_TAB_TV = { 0, 35, 320, 67 };          /* "ADJUST VIA TV MONITOR" */
static const Rect R_TAB_GAME = { 192, 0, 512, 32 };       /* "ADJUST VIA GAME" */
static const Rect R_ARROW_R = { 143, 425, 159, 443 };     /* punta hacia la derecha */
static const Rect R_ARROW_L = { 161, 425, 177, 443 };     /* punta hacia la izquierda */
static const Rect R_LABEL[5] = {
    { 153, 323, 268, 349 },   /* RGB Range */
    { 16, 262, 124, 290 },    /* Brightness */
    { 153, 293, 242, 313 },   /* Contrast */
    { 15, 293, 96, 313 },     /* Gamma */
    { 15, 321, 134, 343 }     /* NTSC color */
};
static const Rect R_LIMITED = { 437, 475, 498, 493 };
static const Rect R_COMPLETE = { 431, 449, 503, 471 };
static const Rect R_MINUS = { 291, 328, 302, 343 };
static const Rect R_PLUS = { 305, 328, 321, 343 };
static const Rect R_BACK_ALL = { 4, 424, 124, 440 };      /* "B Button...back" con la B escrita */
static const Rect R_BACK_TEXT = { 19, 424, 124, 440 };    /* solo "Button...back" */
static const Rect R_DEFAULT = { 348, 475, 409, 493 };
static const Rect R_QUESTION = { 53, 368, 439, 388 };
static const Rect R_YES = { 141, 399, 188, 416 };
static const Rect R_NO = { 277, 400, 314, 417 };
#define DIGIT_Y0 445
#define DIGIT_H 36
#define DIGIT_W 32
#define NROWS 5

/* filas de glifos de la textura de mapa del juego (128x128): columna x 105..128, una fila por preset (arriba: preset 3, luego 1 y 2) */
static const Rect GLYPH_ROW[3] = { { 105, 16, 128, 40 }, { 105, 40, 128, 64 }, { 105, 64, 128, 88 } };

static int state = -1;          /* -1 sin iniciar, 0 apagado o sin atlas, 1 activo */
static unsigned int atlas, solid;
static int atlas_w, atlas_h;
static int row;                 /* 0 rango, 1 brillo, 2 contraste, 3 gamma, 4 NTSC */
static int tab;                 /* 0 = pantalla original (barra de colores y texto), 1 = ajuste en el juego */
static int editing;             /* en la pestana de ajuste: 0 = eligiendo fila, 1 = cambiando el valor de la fila elegida */
static int confirm;             /* 1 = pregunta "restablecer?" abierta */
static int confirm_yes;         /* opcion elegida en la pregunta (0 = NO, 1 = YES) */
static int armed;               /* 0 hasta la primera llamada tras abrir (el boton que abrio la pantalla no cuenta) */
static int dim_percent = 50;    /* opacidad de lo que no esta seleccionado (INI ingame_tuning_dim) */
static int events_logged;

/* glifos de los botones del pie (se leen al abrir la pantalla) */
static unsigned int gl_cancel, gl_map;
static int gl_cancel_w, gl_map_w;
static int gl_cancel_mode;      /* 0 sin archivo, 1 cancel_<familia> (fila por preset), 2 map_<familia> (fila por forma) */

static void init(void)
{
    char path[1100], dir[900], custom[600];
    int w = 0, h = 0, comp = 0, x, y;
    unsigned char* px;
    static const unsigned char white[16] = { 255,255,255,255, 255,255,255,255, 255,255,255,255, 255,255,255,255 };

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
    solid = pcRendererLoadTextureRGBA(white, 2, 2, 0);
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

static void set_range(int mode)
{
    char v[8];
    pcRendererSetRgbRange(mode);
    snprintf(v, sizeof v, "%d", mode);
    pcIniSet("RGBRange", v);
}

static void step_value(int dir)
{
    float b, c, g;
    int bd, cd, gd;

    if (row == 0) {
        set_range(pcRendererGetRgbRange() == 0 ? 1 : 0);   /* limited (0) <-> complete (1) */
        return;
    }
    if (row == 4) {
        pcRendererSetNtscPct(pcRendererGetNtscPct() + dir);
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

static void reset_all(void)
{
    pcRendererSetImageAdjustments(0.0f, 1.0f, 1.0f);
    set_range(0);
    pcRendererSetNtscPct(0);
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
    confirm = 0;
    armed = 0;
}

/* Glifos de los botones del pie: se vuelven a leer cada vez que se abre la pantalla (el mando puede haber cambiado). */
static unsigned int upload_glyph(const char* slot, int* out_w)
{
    int w = 0, h = 0;
    const unsigned char* px = pcHdTexGlyphFile(slot, &w, &h);
    unsigned int tex;
    if (!px || w < 16 || h < 16) return 0;
    tex = pcRendererLoadTextureRGBA(px, w, h, 1);
    if (tex) *out_w = w;
    return tex;
}

static void load_glyphs(void)
{
    if (gl_cancel) pcRendererDeleteTexture(gl_cancel);
    if (gl_map) pcRendererDeleteTexture(gl_map);
    gl_cancel = gl_map = 0;
    gl_cancel_mode = 0;
    gl_cancel = upload_glyph("cancel", &gl_cancel_w);
    if (gl_cancel) {
        gl_cancel_mode = 1;
    } else {
        gl_cancel = upload_glyph("map", &gl_cancel_w);
        if (gl_cancel) gl_cancel_mode = 2;
    }
    gl_map = upload_glyph("mapkey", &gl_map_w);
    pcLog("ingame_tuning: glifos de cancelar: %s, de mapa: %s",
          gl_cancel_mode == 1 ? "cancel_<familia>" : gl_cancel_mode == 2 ? "map_<familia> (por forma)" : "ninguno (texto del atlas)",
          gl_map ? "mapkey_<familia>" : "ninguno");
}

/* press: botones nuevos del DualShock 2 que da el juego (0x10 triangulo, 0x8 START, 0x400 L1, 0x800 R1); rept: direcciones con la repeticion
 * automatica del propio juego (0x1000 arriba, 0x2000 derecha, 0x4000 abajo, 0x8000 izquierda); ok_mask y cancel_mask: los botones de
 * aceptar y cancelar del tipo de mando elegido. Devuelve 1 si hay que cerrar la pantalla.
 * Mismo sistema que los menus del juego (adv.c): las direcciones salen de Pad[].Rept y el resto de Pad[].press. No se usa Pad[].on:
 * Ps2_Read_Key le suma ARRIBA desde el stick con una condicion que siempre se cumple.
 * Pestana 0 (original): los botones de cara cierran como antes; izquierda, derecha, L1 y R1 pasan a la pestana de ajuste.
 * Pestana 1, eligiendo: arriba/abajo cambian de fila, aceptar entra a editar, izquierda/derecha/L1/R1 vuelven a la pestana original,
 *   triangulo (boton de mapa) pregunta si se restablece todo, cancelar o START cierran la pantalla.
 * Pestana 1, editando: izquierda/derecha cambian el valor (repite al mantener), aceptar o cancelar terminan la edicion.
 * Pregunta: izquierda/derecha eligen YES o NO, aceptar confirma, cancelar la cierra. */
int pcTuningUiInput(unsigned int press, unsigned int rept, unsigned int ok_mask, unsigned int cancel_mask)
{
    unsigned int dirs = rept & 0xF000u;
    unsigned int btn = press & 0x0FFFu;

    if (state != 1) return 0;
    if (!armed) {
        /* primera llamada tras abrir: el boton que abrio la pantalla no cuenta */
        char v[64];
        armed = 1;
        load_glyphs();
        snprintf(v, sizeof v, "abierta, press=0x%04X rept=0x%04X", press & 0xFFFFu, rept & 0xFFFFu);
        tuning_event(v);
        return 0;
    }
    if (tab == 0) {
        if (btn & 0xF0u) { tuning_event("salir (pantalla original)"); leave(); return 1; }
        if ((dirs & (0x8000u | 0x2000u)) || (btn & (0x400u | 0x800u))) {
            tab = 1;
            tuning_event("a la pestana de ajuste");
        }
        return 0;
    }
    if (confirm) {
        if (dirs & (0x8000u | 0x2000u)) confirm_yes = !confirm_yes;
        if (btn & ok_mask) {
            if (confirm_yes) { reset_all(); tuning_event("restablecido"); }
            else tuning_event("restablecer cancelado");
            confirm = 0;
        } else if (btn & cancel_mask) {
            confirm = 0;
            tuning_event("restablecer cancelado");
        }
        return 0;
    }
    if (editing) {
        if (btn & (ok_mask | cancel_mask)) { editing = 0; tuning_event("fin de edicion"); return 0; }
        if (dirs & 0x2000u) step_value(1);
        if (dirs & 0x8000u) step_value(-1);
        return 0;
    }
    if (btn & (cancel_mask | 0x8u)) { tuning_event("salir"); leave(); return 1; }
    if (btn & ok_mask) { editing = 1; tuning_event("editar"); return 0; }
    if ((dirs & (0x8000u | 0x2000u)) || (btn & (0x400u | 0x800u))) {
        tab = 0;
        tuning_event("a la pestana original");
        return 0;
    }
    if (btn & 0x10u) {
        confirm = 1;
        confirm_yes = 0;
        tuning_event("pregunta de restablecer");
        return 0;
    }
    if ((dirs & 0x1000u) && row > 0) { row--; tuning_event("fila arriba"); }
    if ((dirs & 0x4000u) && row < NROWS - 1) { row++; tuning_event("fila abajo"); }
    return 0;
}

static void piece_at(const Rect* r, float x, float y, unsigned int rgba, float pri)
{
    float w = (float)(r->x1 - r->x0), h = (float)(r->y1 - r->y0);
    pcUiOverlayPiece(atlas, (float)atlas_w, (float)atlas_h, x, y, w, h,
                     (float)r->x0, (float)r->y0, (float)r->x1, (float)r->y1, rgba, pri);
}

static void piece(const Rect* r, float x, float y, unsigned int rgba)
{
    piece_at(r, x, y, rgba, -16.0f);
}

/* centrada en (cx, cy) */
static void piece_c(const Rect* r, float cx, float cy, unsigned int rgba)
{
    piece(r, cx - (float)(r->x1 - r->x0) * 0.5f, cy - (float)(r->y1 - r->y0) * 0.5f, rgba);
}

static void number(int value, float cx, float cy, unsigned int rgba)
{
    char text[8];
    int n, i;
    float scale = 0.75f, cw = DIGIT_W * scale, x, y = cy - 11.5f;

    snprintf(text, sizeof text, "%d", value);
    n = (int)strlen(text);
    x = cx - cw * (float)n * 0.5f;
    for (i = 0; i < n; i++) {
        float u0 = (float)((text[i] - '0') * DIGIT_W);
        pcUiOverlayPiece(atlas, (float)atlas_w, (float)atlas_h, x + cw * (float)i, y, cw, DIGIT_H * scale,
                         u0, (float)DIGIT_Y0, u0 + DIGIT_W, (float)(DIGIT_Y0 + DIGIT_H), rgba, -16.0f);
    }
}

/* una fila de glifos (23x24 en una textura de 128x128; se escala si el archivo es mas grande) */
static void glyph(unsigned int tex, int tex_w, int row_idx, float x, float y)
{
    const Rect* r = &GLYPH_ROW[row_idx];
    float s = (float)tex_w / 128.0f;
    pcUiOverlayPiece(tex, (float)tex_w, (float)tex_w, x, y, (float)(r->x1 - r->x0), (float)(r->y1 - r->y0),
                     (float)r->x0 * s, (float)r->y0 * s, (float)r->x1 * s, (float)r->y1 * s, 0xFFFFFFFFu, -16.0f);
}

void pcTuningUiDraw(int keytype, unsigned int cancel_mask)
{
    const float label_x = 64.0f, value_cx = 439.0f, row_cy0 = 248.0f, row_step = 29.0f;
    const unsigned int sel_col = 0xFFFFFFFFu;
    const unsigned int dim_col = (((unsigned int)(dim_percent * 255 / 100)) << 24) | 0xFFFFFFu;
    float b, c, g;
    int i, preset_row = (keytype + 1) % 3;

    if (state != 1) return;
    if (preset_row < 0) preset_row = 0;
    /* pestanas como en la version de GameCube: la activa a todo color, la otra atenuada */
    piece(&R_TAB_TV, 1.0f, 0.0f, tab == 0 ? sel_col : dim_col);
    piece(&R_TAB_GAME, 320.0f, 0.0f, tab == 1 ? sel_col : dim_col);
    if (tab == 0) piece(&R_ARROW_R, 329.0f, 7.0f, sel_col);
    else piece(&R_ARROW_L, 296.0f, 7.0f, sel_col);
    if (tab != 1) return;

    pcRendererGetImageAdjustments(&b, &c, &g);
    for (i = 0; i < NROWS; i++) {
        float cy = row_cy0 + row_step * (float)i;
        unsigned int col = (i == row) ? sel_col : dim_col;
        unsigned int vcol = (i == row) ? 0xFFC8C8C8u : ((((unsigned int)(dim_percent * 255 / 100)) << 24) | 0xC8C8C8u);

        piece(&R_LABEL[i], label_x, cy - (float)(R_LABEL[i].y1 - R_LABEL[i].y0) * 0.5f, col);
        if (i == 0) {
            piece_c(pcRendererGetRgbRange() == 0 ? &R_LIMITED : &R_COMPLETE, value_cx, cy, vcol);
        } else {
            int v = (i == 1) ? to_disp_brightness(b) : (i == 2) ? to_disp_percent(c) : (i == 3) ? to_disp_percent(g) : pcRendererGetNtscPct();
            number(v, value_cx, cy, vcol);
        }
        if (i == row && editing) {
            piece_c(&R_MINUS, value_cx - 62.0f, cy, 0xFFFFFFFFu);
            piece_c(&R_PLUS, value_cx + 62.0f, cy, 0xFFFFFFFFu);
        }
    }

    /* pie: cancelar a la izquierda, mapa ("default") a la derecha */
    if (gl_cancel_mode) {
        int r = (gl_cancel_mode == 1) ? preset_row : (cancel_mask == 0x20u ? 0 : cancel_mask == 0x80u ? 1 : 2);
        glyph(gl_cancel, gl_cancel_w, r, 41.0f, 413.0f);
        piece(&R_BACK_TEXT, 66.0f, 417.0f, sel_col);
    } else {
        piece(&R_BACK_ALL, 42.0f, 417.0f, sel_col);
    }
    if (gl_map) glyph(gl_map, gl_map_w, preset_row, 513.0f, 413.0f);
    piece(&R_DEFAULT, 541.0f, 415.0f, sel_col);

    if (confirm) {
        /* fondo negro al 90 % y la pregunta; las dos opciones, la elegida a todo color */
        pcUiOverlayPiece(solid, 2.0f, 2.0f, 0.0f, 0.0f, 640.0f, 480.0f, 0.0f, 0.0f, 2.0f, 2.0f, 0xE6000000u, -14.0f);
        piece_at(&R_QUESTION, 127.0f, 215.0f, sel_col, -12.0f);
        piece_at(&R_YES, 215.0f, 246.0f, confirm_yes ? sel_col : dim_col, -12.0f);
        piece_at(&R_NO, 351.0f, 247.0f, confirm_yes ? dim_col : sel_col, -12.0f);
    }
}
