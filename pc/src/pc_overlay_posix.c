/* PC port: small built-in bitmap font for Linux overlays.
 * The Windows build uses GDI/Segoe UI; this implementation keeps the same notice
 * and build-marker interface without requiring a separate font package. */
#ifndef _WIN32

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../res/version.h"

typedef struct { unsigned char* rgba; int w, h; char text[256]; int height; } OverlayImage;
typedef struct { unsigned char ch; unsigned char row[7]; } PcGlyph;

static const PcGlyph font[] = {
    { ' ', {0,0,0,0,0,0,0} }, { '!', {4,4,4,4,4,0,4} },
    { '"', {10,10,10,0,0,0,0} }, { '#', {10,31,10,10,31,10,0} },
    { '%', {17,2,4,8,17,0,0} }, { '&', {12,18,20,8,21,18,13} },
    { '\'',{4,4,8,0,0,0,0} }, { '(', {2,4,8,8,8,4,2} }, { ')', {8,4,2,2,2,4,8} },
    { '+', {0,4,4,31,4,4,0} }, { ',', {0,0,0,0,4,4,8} }, { '-', {0,0,0,31,0,0,0} },
    { '.', {0,0,0,0,0,12,12} }, { '/', {1,2,2,4,8,8,16} },
    { '0', {14,17,19,21,25,17,14} }, { '1', {4,12,4,4,4,4,14} },
    { '2', {14,17,1,2,4,8,31} }, { '3', {30,1,1,14,1,1,30} },
    { '4', {2,6,10,18,31,2,2} }, { '5', {31,16,16,30,1,1,30} },
    { '6', {14,16,16,30,17,17,14} }, { '7', {31,1,2,4,8,8,8} },
    { '8', {14,17,17,14,17,17,14} }, { '9', {14,17,17,15,1,1,14} },
    { ':', {0,12,12,0,12,12,0} }, { ';', {0,12,12,0,4,4,8} },
    { '<', {2,4,8,16,8,4,2} }, { '=', {0,31,0,31,0,0,0} },
    { '>', {8,4,2,1,2,4,8} }, { '?', {14,17,1,2,4,0,4} },
    { '@', {14,17,23,21,23,16,14} },
    { 'A', {14,17,17,31,17,17,17} }, { 'B', {30,17,17,30,17,17,30} },
    { 'C', {14,17,16,16,16,17,14} }, { 'D', {30,17,17,17,17,17,30} },
    { 'E', {31,16,16,30,16,16,31} }, { 'F', {31,16,16,30,16,16,16} },
    { 'G', {14,17,16,23,17,17,15} }, { 'H', {17,17,17,31,17,17,17} },
    { 'I', {14,4,4,4,4,4,14} }, { 'J', {7,2,2,2,18,18,12} },
    { 'K', {17,18,20,24,20,18,17} }, { 'L', {16,16,16,16,16,16,31} },
    { 'M', {17,27,21,21,17,17,17} }, { 'N', {17,25,21,19,17,17,17} },
    { 'O', {14,17,17,17,17,17,14} }, { 'P', {30,17,17,30,16,16,16} },
    { 'Q', {14,17,17,17,21,18,13} }, { 'R', {30,17,17,30,20,18,17} },
    { 'S', {15,16,16,14,1,1,30} }, { 'T', {31,4,4,4,4,4,4} },
    { 'U', {17,17,17,17,17,17,14} }, { 'V', {17,17,17,17,17,10,4} },
    { 'W', {17,17,17,21,21,21,10} }, { 'X', {17,17,10,4,10,17,17} },
    { 'Y', {17,17,10,4,4,4,4} }, { 'Z', {31,1,2,4,8,16,31} },
    { '[', {14,8,8,8,8,8,14} }, { '\\',{16,8,8,4,2,2,1} },
    { ']', {14,2,2,2,2,2,14} }, { '_', {0,0,0,0,0,0,31} }
};

static unsigned char glyph_row(unsigned char ch, int row)
{
    size_t i;
    if (ch >= 'a' && ch <= 'z') ch = (unsigned char)(ch - 'a' + 'A');
    for (i = 0; i < sizeof(font) / sizeof(font[0]); i++)
        if (font[i].ch == ch) return font[i].row[row];
    for (i = 0; i < sizeof(font) / sizeof(font[0]); i++)
        if (font[i].ch == '?') return font[i].row[row];
    return 0;
}

static void put_pixel(OverlayImage* out, int x, int y, int transparent)
{
    size_t at = ((size_t)y * (size_t)out->w + (size_t)x) * 4;
    unsigned char value = transparent ? 200 : 235;
    out->rgba[at + 0] = value;
    out->rgba[at + 1] = value;
    out->rgba[at + 2] = value;
    out->rgba[at + 3] = transparent ? value : 255;
}

static void draw_line(OverlayImage* out, const char* text, int length, int y, int line_h, int transparent)
{
    int scale_y = line_h >= 18 ? 2 : 1;
    int glyph_h = 7 * scale_y;
    int x0 = (out->w - length * 6) / 2;
    int x, row, col;

    y += (line_h - glyph_h) / 2;
    for (x = 0; x < length; x++)
    {
        unsigned char ch = (unsigned char)text[x];
        for (row = 0; row < 7; row++)
        {
            unsigned char bits = glyph_row(ch, row);
            for (col = 0; col < 5; col++)
            {
                if (bits & (1u << (4 - col)))
                {
                    int yy;
                    for (yy = 0; yy < scale_y; yy++)
                        put_pixel(out, x0 + x * 6 + col, y + row * scale_y + yy, transparent);
                }
            }
        }
    }
}

static int render(OverlayImage* out, const char* text, int line_h, int transparent)
{
    int lines = 1, max_chars = 0, current = 0, y = 0;
    int w, height;
    size_t bytes, i;
    const char* p;
    unsigned char* rgba;

    for (p = text; ; p++)
    {
        if (*p == '\n' || *p == '\0')
        {
            if (current > max_chars) max_chars = current;
            lines++;
            current = 0;
            if (*p == '\0') break;
        }
        else if (current < 1024) current++;
    }
    lines--;
    if (max_chars == 0 || lines <= 0 || line_h < 8) return 0;

    w = max_chars * 6 + line_h;
    height = lines * line_h + line_h / 2;
    bytes = (size_t)w * (size_t)height * 4;
    rgba = (unsigned char*)calloc(1, bytes);
    if (rgba == NULL) return 0;

    free(out->rgba);
    out->rgba = rgba;
    out->w = w;
    out->h = height;
    if (!transparent)
        for (i = 0; i < (size_t)w * (size_t)height; i++) out->rgba[i * 4 + 3] = 255;

    p = text;
    while (*p != '\0')
    {
        const char* end = strchr(p, '\n');
        int length = end ? (int)(end - p) : (int)strlen(p);
        draw_line(out, p, length, y, line_h, transparent);
        y += line_h;
        if (end == NULL) break;
        p = end + 1;
    }
    return 1;
}

static const unsigned char* cached(OverlayImage* img, const char* text, int height, int transparent, int* w, int* h)
{
    if (img->rgba == NULL || height != img->height || strcmp(img->text, text) != 0)
    {
        if (!render(img, text, height, transparent)) return NULL;
        img->height = height;
        snprintf(img->text, sizeof(img->text), "%s", text);
    }
    *w = img->w;
    *h = img->h;
    return img->rgba;
}

static char notice[256];
static OverlayImage notice_image, build_image;
static int title_frames;

void pcOverlayNotice(const char* text)
{
    snprintf(notice, sizeof(notice), "%s", text != NULL ? text : "");
}

void pcOverlayTitleShown(void) { title_frames = 4; }

const unsigned char* pcOverlayImage(int height, int* w, int* h)
{
    if (notice[0] == 0 || height < 8) return NULL;
    return cached(&notice_image, notice, height, 0, w, h);
}

const unsigned char* pcOverlayBuildImage(int height, int* w, int* h)
{
    if (title_frames <= 0 || height < 8) return NULL;
    title_frames--;
    return cached(&build_image, "build " RECVX_VERSION_STR, height, 1, w, h);
}

#endif /* !_WIN32 */
