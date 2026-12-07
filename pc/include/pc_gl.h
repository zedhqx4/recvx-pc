/* Generic OpenGL 3.3 core entry points for the native PC renderer. */
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <SDL3/SDL.h>
#include <SDL3/SDL_opengl.h>

#ifndef GL_FRAMEBUFFER
#define GL_FRAMEBUFFER 0x8D40
#define GL_READ_FRAMEBUFFER 0x8CA8
#define GL_DRAW_FRAMEBUFFER 0x8CA9
#define GL_COLOR_ATTACHMENT0 0x8CE0
#define GL_DEPTH_ATTACHMENT 0x8D00
#define GL_FRAMEBUFFER_COMPLETE 0x8CD5
#endif
#ifndef GL_COLOR_ATTACHMENT1
#define GL_COLOR_ATTACHMENT1 0x8CE1
#endif
#ifndef GL_R8
#define GL_R8 0x8229
#endif
#ifndef GL_RED
#define GL_RED 0x1903
#endif
#ifndef GL_NONE
#define GL_NONE 0
#endif
#ifndef GL_COLOR
#define GL_COLOR 0x1800
#endif
#ifndef GL_ARRAY_BUFFER
#define GL_ARRAY_BUFFER 0x8892
#define GL_STREAM_DRAW 0x88E0
#endif
#ifndef GL_FRAGMENT_SHADER
#define GL_FRAGMENT_SHADER 0x8B30
#define GL_VERTEX_SHADER 0x8B31
#define GL_COMPILE_STATUS 0x8B81
#define GL_LINK_STATUS 0x8B82
#define GL_INFO_LOG_LENGTH 0x8B84
#endif
#ifndef GL_TIME_ELAPSED
#define GL_TIMESTAMP 0x8E28               /* glQueryCounter (nucleo de GL 3.3) */
#define GL_TIME_ELAPSED 0x88BF            /* ARB_timer_query, parte del nucleo de GL 3.3 */
#define GL_QUERY_RESULT 0x8866
#define GL_QUERY_RESULT_AVAILABLE 0x8867
#endif
#ifndef GL_DEPTH_COMPONENT32F
#define GL_DEPTH_COMPONENT32F 0x8CAC
#endif
#ifndef GL_DEPTH_COMPONENT24
#define GL_DEPTH_COMPONENT24 0x81A6
#endif
#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE 0x812F
#endif
#ifndef GL_TEXTURE0
#define GL_TEXTURE0 0x84C0
#endif
#ifndef GL_FUNC_ADD
#define GL_FUNC_ADD 0x8006
#define GL_FUNC_SUBTRACT 0x800A
#define GL_FUNC_REVERSE_SUBTRACT 0x800B
#endif
#ifndef GL_CONSTANT_ALPHA
#define GL_CONSTANT_ALPHA 0x8003
#define GL_ONE_MINUS_CONSTANT_ALPHA 0x8004
#endif
#ifndef GL_RGBA8
#define GL_RGBA8 0x8058
#endif

#ifndef GL_NUM_EXTENSIONS
#define GL_NUM_EXTENSIONS 0x821D
#endif
#ifndef GL_TEXTURE_MAX_LEVEL
#define GL_TEXTURE_MAX_LEVEL 0x813D
#endif

typedef char GLchar;
typedef ptrdiff_t GLsizeiptr;
typedef ptrdiff_t GLintptr;

#define PC_GL_FUNCS(X) \
    X(void, glGenTextures, (GLsizei n, GLuint* t)) \
    X(void, glDeleteTextures, (GLsizei n, const GLuint* t)) \
    X(void, glBindTexture, (GLenum target, GLuint t)) \
    X(void, glTexImage2D, (GLenum target, GLint level, GLint ifmt, GLsizei w, GLsizei h, GLint border, GLenum fmt, GLenum type, const void* data)) \
    X(void, glTexSubImage2D, (GLenum target, GLint level, GLint x, GLint y, GLsizei w, GLsizei h, GLenum fmt, GLenum type, const void* data)) \
    X(void, glTexParameteri, (GLenum target, GLenum pname, GLint param)) \
    X(void, glActiveTexture, (GLenum unit)) \
    X(void, glGenFramebuffers, (GLsizei n, GLuint* f)) \
    X(void, glDeleteFramebuffers, (GLsizei n, const GLuint* f)) \
    X(void, glBindFramebuffer, (GLenum target, GLuint f)) \
    X(void, glFramebufferTexture2D, (GLenum target, GLenum att, GLenum textarget, GLuint t, GLint level)) \
    X(GLenum, glCheckFramebufferStatus, (GLenum target)) \
    X(void, glBlitFramebuffer, (GLint sx0, GLint sy0, GLint sx1, GLint sy1, GLint dx0, GLint dy0, GLint dx1, GLint dy1, GLbitfield mask, GLenum filter)) \
    X(void, glViewport, (GLint x, GLint y, GLsizei w, GLsizei h)) \
    X(void, glScissor, (GLint x, GLint y, GLsizei w, GLsizei h)) \
    X(void, glEnable, (GLenum cap)) \
    X(void, glDisable, (GLenum cap)) \
    X(void, glCullFace, (GLenum mode)) \
    X(void, glBlendFuncSeparate, (GLenum sc, GLenum dc, GLenum sa, GLenum da)) \
    X(void, glBlendEquationSeparate, (GLenum c, GLenum a)) \
    X(void, glBlendColor, (GLfloat r, GLfloat g, GLfloat b, GLfloat a)) \
    X(void, glDepthFunc, (GLenum f)) \
    X(void, glDepthMask, (GLboolean m)) \
    X(void, glColorMask, (GLboolean r, GLboolean g, GLboolean b, GLboolean a)) \
    X(void, glClear, (GLbitfield m)) \
    X(void, glClearColor, (GLfloat r, GLfloat g, GLfloat b, GLfloat a)) \
    X(void, glClearDepth, (GLdouble d)) \
    X(void, glColorMaski, (GLuint index, GLboolean r, GLboolean g, GLboolean b, GLboolean a)) \
    X(void, glDrawBuffers, (GLsizei n, const GLenum* bufs)) \
    X(void, glClearBufferfv, (GLenum buffer, GLint drawbuffer, const GLfloat* value)) \
    X(void, glGetTexImage, (GLenum target, GLint level, GLenum format, GLenum type, void* pixels)) \
    X(GLuint, glCreateShader, (GLenum type)) \
    X(void, glShaderSource, (GLuint s, GLsizei n, const GLchar* const* src, const GLint* len)) \
    X(void, glCompileShader, (GLuint s)) \
    X(void, glGetShaderiv, (GLuint s, GLenum p, GLint* v)) \
    X(void, glGetShaderInfoLog, (GLuint s, GLsizei max, GLsizei* len, GLchar* log)) \
    X(GLuint, glCreateProgram, (void)) \
    X(void, glAttachShader, (GLuint p, GLuint s)) \
    X(void, glBindAttribLocation, (GLuint p, GLuint i, const GLchar* name)) \
    X(void, glLinkProgram, (GLuint p)) \
    X(void, glGetProgramiv, (GLuint p, GLenum n, GLint* v)) \
    X(void, glGetProgramInfoLog, (GLuint p, GLsizei max, GLsizei* len, GLchar* log)) \
    X(void, glUseProgram, (GLuint p)) \
    X(void, glDeleteProgram, (GLuint p)) \
    X(void, glDeleteShader, (GLuint s)) \
    X(GLint, glGetUniformLocation, (GLuint p, const GLchar* name)) \
    X(void, glUniform1i, (GLint l, GLint v)) \
    X(void, glUniform1f, (GLint l, GLfloat v)) \
    X(void, glUniform2f, (GLint l, GLfloat a, GLfloat b)) \
    X(void, glUniform3f, (GLint l, GLfloat a, GLfloat b, GLfloat c)) \
    X(void, glUniform4f, (GLint l, GLfloat a, GLfloat b, GLfloat c, GLfloat d)) \
    X(void, glGenVertexArrays, (GLsizei n, GLuint* a)) \
    X(void, glBindVertexArray, (GLuint a)) \
    X(void, glDeleteVertexArrays, (GLsizei n, const GLuint* a)) \
    X(void, glGenBuffers, (GLsizei n, GLuint* b)) \
    X(void, glDeleteBuffers, (GLsizei n, const GLuint* b)) \
    X(void, glBindBuffer, (GLenum t, GLuint b)) \
    X(void, glBufferData, (GLenum t, GLsizeiptr size, const void* data, GLenum usage)) \
    X(void, glBufferSubData, (GLenum t, GLintptr offset, GLsizeiptr size, const void* data)) \
    X(void, glVertexAttribPointer, (GLuint i, GLint size, GLenum type, GLboolean norm, GLsizei stride, const void* p)) \
    X(void, glEnableVertexAttribArray, (GLuint i)) \
    X(void, glDrawArrays, (GLenum mode, GLint first, GLsizei count)) \
    X(void, glReadPixels, (GLint x, GLint y, GLsizei w, GLsizei h, GLenum fmt, GLenum type, void* data)) \
    X(void, glPixelStorei, (GLenum p, GLint v)) \
    X(GLenum, glGetError, (void)) \
    X(void, glGetIntegerv, (GLenum pname, GLint* data)) \
    X(void, glGenQueries, (GLsizei n, GLuint* ids)) \
    X(void, glDeleteQueries, (GLsizei n, const GLuint* ids)) \
    X(void, glBeginQuery, (GLenum target, GLuint id)) \
    X(void, glEndQuery, (GLenum target)) \
    X(void, glGetQueryObjectiv, (GLuint id, GLenum pname, GLint* params)) \
    X(void, glGetQueryObjectui64v, (GLuint id, GLenum pname, uint64_t* params)) \
    X(void, glQueryCounter, (GLuint id, GLenum target))

#define PC_GL_DECLARE(ret, name, args) typedef ret (APIENTRY* PFN_pc_##name) args; extern PFN_pc_##name pc_##name;
PC_GL_FUNCS(PC_GL_DECLARE)
#undef PC_GL_DECLARE

#define glGenTextures pc_glGenTextures
#define glDeleteTextures pc_glDeleteTextures
#define glBindTexture pc_glBindTexture
#define glTexImage2D pc_glTexImage2D
#define glTexSubImage2D pc_glTexSubImage2D
#define glTexParameteri pc_glTexParameteri
#define glActiveTexture pc_glActiveTexture
#define glGenFramebuffers pc_glGenFramebuffers
#define glDeleteFramebuffers pc_glDeleteFramebuffers
#define glBindFramebuffer pc_glBindFramebuffer
#define glFramebufferTexture2D pc_glFramebufferTexture2D
#define glCheckFramebufferStatus pc_glCheckFramebufferStatus
#define glBlitFramebuffer pc_glBlitFramebuffer
#define glViewport pc_glViewport
#define glScissor pc_glScissor
#define glEnable pc_glEnable
#define glDisable pc_glDisable
#define glCullFace pc_glCullFace
#define glBlendFuncSeparate pc_glBlendFuncSeparate
#define glBlendEquationSeparate pc_glBlendEquationSeparate
#define glBlendColor pc_glBlendColor
#define glDepthFunc pc_glDepthFunc
#define glDepthMask pc_glDepthMask
#define glColorMask pc_glColorMask
#define glClear pc_glClear
#define glClearColor pc_glClearColor
#define glClearDepth pc_glClearDepth
#define glColorMaski pc_glColorMaski
#define glDrawBuffers pc_glDrawBuffers
#define glClearBufferfv pc_glClearBufferfv
#define glGetTexImage pc_glGetTexImage
#define glCreateShader pc_glCreateShader
#define glShaderSource pc_glShaderSource
#define glCompileShader pc_glCompileShader
#define glGetShaderiv pc_glGetShaderiv
#define glGetShaderInfoLog pc_glGetShaderInfoLog
#define glCreateProgram pc_glCreateProgram
#define glAttachShader pc_glAttachShader
#define glBindAttribLocation pc_glBindAttribLocation
#define glLinkProgram pc_glLinkProgram
#define glGetProgramiv pc_glGetProgramiv
#define glGetProgramInfoLog pc_glGetProgramInfoLog
#define glUseProgram pc_glUseProgram
#define glDeleteProgram pc_glDeleteProgram
#define glDeleteShader pc_glDeleteShader
#define glGetUniformLocation pc_glGetUniformLocation
#define glUniform1i pc_glUniform1i
#define glUniform1f pc_glUniform1f
#define glUniform2f pc_glUniform2f
#define glUniform3f pc_glUniform3f
#define glUniform4f pc_glUniform4f
#define glGenVertexArrays pc_glGenVertexArrays
#define glBindVertexArray pc_glBindVertexArray
#define glDeleteVertexArrays pc_glDeleteVertexArrays
#define glGenBuffers pc_glGenBuffers
#define glDeleteBuffers pc_glDeleteBuffers
#define glBindBuffer pc_glBindBuffer
#define glBufferData pc_glBufferData
#define glBufferSubData pc_glBufferSubData
#define glVertexAttribPointer pc_glVertexAttribPointer
#define glEnableVertexAttribArray pc_glEnableVertexAttribArray
#define glDrawArrays pc_glDrawArrays
#define glReadPixels pc_glReadPixels
#define glPixelStorei pc_glPixelStorei
#define glGetError pc_glGetError
#define glGetIntegerv pc_glGetIntegerv
#define glGenQueries pc_glGenQueries
#define glDeleteQueries pc_glDeleteQueries
#define glBeginQuery pc_glBeginQuery
#define glEndQuery pc_glEndQuery
#define glGetQueryObjectiv pc_glGetQueryObjectiv
#define glGetQueryObjectui64v pc_glGetQueryObjectui64v
#define glQueryCounter pc_glQueryCounter

int pcGlLoad(void);
