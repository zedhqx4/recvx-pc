/* OpenGL 3.3 core backend of the native renderer (interface: pc_gfx.h). Everything here talks to GL; pc_renderer.c does not.
 * Slice 1: texture objects. The code was moved out of pc_renderer.c as it was; the core keeps the bookkeeping (size table,
 * translucency flag, deferred deletes, perf counters) and calls these functions at the same points as before. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pc_gl.h"
#include "pc_gfx.h"
#include "pc_platform.h"

unsigned int gfxTextureCreate(const unsigned char* rgba, int width, int height, int linear)
{
    GLuint texture = 0;
    while (glGetError() != 0) {}   /* errores anteriores de otro codigo: no se atribuyen a esta subida */
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    {
        /* Verificacion de la subida: si el driver falla (p. ej. memoria de video llena por otro programa) la textura queda sin datos y,
         * cacheada, se veria vacia hasta cambiar de sala. Con error se descarta y se devuelve 0: el cargador no la guarda y el juego
         * la vuelve a pedir en el siguiente frame. tex_verify=1 ademas lee la textura de vuelta y la compara (bloquea la GPU: opcional). */
        static int verify = -1;
        GLenum err = glGetError();
        int bad = err != 0;
        if (verify < 0) verify = pcIniGetInt("tex_verify", 0) != 0;
        if (!bad && verify) {
            unsigned char* back = (unsigned char*)malloc((size_t)width * (size_t)height * 4u);
            if (back) {
                glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, back);
                if (glGetError() != 0 || memcmp(back, rgba, (size_t)width * (size_t)height * 4u) != 0) { bad = 1; err = 0xFFFF; }
                free(back);
            }
        }
        if (bad) {
            char detail[96];
            snprintf(detail, sizeof(detail), "glerr=0x%x %dx%d", (unsigned)err, width, height);
            pcPerfEvent("texture_upload_failed", 0.0, detail);
            glBindTexture(GL_TEXTURE_2D, 0);
            glDeleteTextures(1, &texture);
            return 0;
        }
    }
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, linear ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, linear ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    return (unsigned int)texture;
}

void gfxTextureUpdate(unsigned int texture, const unsigned char* rgba, int width, int height, int resize)
{
    glBindTexture(GL_TEXTURE_2D, (GLuint)texture);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    if (resize) glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    else glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
}

void gfxTextureDelete(const unsigned int* textures, int count)
{
    if (count > 0) glDeleteTextures(count, (const GLuint*)textures);
}

void gfxTextureConfigure(unsigned int texture, int linear, int wrap_u, int wrap_v)
{
    GLenum wu = (wrap_u == 1 || wrap_u == 2) ? GL_CLAMP_TO_EDGE : GL_REPEAT;
    GLenum wv = (wrap_v == 1 || wrap_v == 2) ? GL_CLAMP_TO_EDGE : GL_REPEAT;
    glBindTexture(GL_TEXTURE_2D, (GLuint)texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, linear ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, linear ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, (GLint)wu);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, (GLint)wv);
}
