#pragma once

#include <stddef.h>
#include <stdint.h>

#ifndef APIENTRY
#ifdef _WIN32
#define APIENTRY __stdcall
#else
#define APIENTRY
#endif
#endif

typedef unsigned int GLenum;
typedef unsigned char GLboolean;
typedef unsigned int GLbitfield;
typedef int GLint;
typedef int GLsizei;
typedef unsigned int GLuint;
typedef float GLfloat;
typedef char GLchar;
typedef ptrdiff_t GLsizeiptr;

#define GL_FALSE                          0
#define GL_TRUE                           1
#define GL_DEPTH_BUFFER_BIT               0x00000100
#define GL_COLOR_BUFFER_BIT               0x00004000
#define GL_LINES                          0x0001
#define GL_TRIANGLES                      0x0004
#define GL_SRC_ALPHA                      0x0302
#define GL_ONE_MINUS_SRC_ALPHA            0x0303
#define GL_DEPTH_TEST                     0x0B71
#define GL_BLEND                          0x0BE2
#define GL_CULL_FACE                      0x0B44
#define GL_BACK                           0x0405
#define GL_FLOAT                          0x1406
#define GL_UNSIGNED_BYTE                  0x1401
#define GL_UNSIGNED_INT                   0x1405
#define GL_RGB                            0x1907
#define GL_RGBA                           0x1908
#define GL_BGRA                           0x80E1
#define GL_RGBA8                          0x8058
#define GL_DEPTH_COMPONENT24              0x81A6
#define GL_DEPTH_ATTACHMENT               0x8D00
#define GL_COLOR_ATTACHMENT0              0x8CE0
#define GL_FRAMEBUFFER                    0x8D40
#define GL_FRAMEBUFFER_COMPLETE           0x8CD5
#define GL_RENDERBUFFER                   0x8D41
#define GL_TEXTURE_2D                     0x0DE1
#define GL_TEXTURE0                       0x84C0
#define GL_TEXTURE_MIN_FILTER             0x2801
#define GL_TEXTURE_MAG_FILTER             0x2800
#define GL_TEXTURE_WRAP_S                 0x2802
#define GL_TEXTURE_WRAP_T                 0x2803
#define GL_LINEAR                         0x2601
#define GL_NEAREST                        0x2600
#define GL_CLAMP_TO_EDGE                  0x812F
#define GL_ARRAY_BUFFER                   0x8892
#define GL_ELEMENT_ARRAY_BUFFER           0x8893
#define GL_STATIC_DRAW                    0x88E4
#define GL_DYNAMIC_DRAW                   0x88E8
#define GL_FRAGMENT_SHADER                0x8B30
#define GL_VERTEX_SHADER                  0x8B31
#define GL_COMPILE_STATUS                 0x8B81
#define GL_LINK_STATUS                    0x8B82
#define GL_MULTISAMPLE                    0x809D
#define GL_UNPACK_ALIGNMENT               0x0CF5
#define GL_PACK_ALIGNMENT                 0x0D05

#ifdef __cplusplus
extern "C" {
#endif

extern void (APIENTRY *pglClearColor)(GLfloat, GLfloat, GLfloat, GLfloat);
extern void (APIENTRY *pglClear)(GLbitfield);
extern void (APIENTRY *pglEnable)(GLenum);
extern void (APIENTRY *pglDisable)(GLenum);
extern void (APIENTRY *pglCullFace)(GLenum);
extern void (APIENTRY *pglBlendFunc)(GLenum, GLenum);
extern void (APIENTRY *pglViewport)(GLint, GLint, GLsizei, GLsizei);
extern void (APIENTRY *pglPixelStorei)(GLenum, GLint);
extern void (APIENTRY *pglGenTextures)(GLsizei, GLuint *);
extern void (APIENTRY *pglDeleteTextures)(GLsizei, const GLuint *);
extern void (APIENTRY *pglBindTexture)(GLenum, GLuint);
extern void (APIENTRY *pglActiveTexture)(GLenum);
extern void (APIENTRY *pglTexParameteri)(GLenum, GLenum, GLint);
extern void (APIENTRY *pglTexImage2D)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *);
extern void (APIENTRY *pglTexSubImage2D)(GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void *);
extern void (APIENTRY *pglGenFramebuffers)(GLsizei, GLuint *);
extern void (APIENTRY *pglDeleteFramebuffers)(GLsizei, const GLuint *);
extern void (APIENTRY *pglBindFramebuffer)(GLenum, GLuint);
extern void (APIENTRY *pglFramebufferTexture2D)(GLenum, GLenum, GLenum, GLuint, GLint);
extern void (APIENTRY *pglFramebufferRenderbuffer)(GLenum, GLenum, GLenum, GLuint);
extern GLenum (APIENTRY *pglCheckFramebufferStatus)(GLenum);
extern void (APIENTRY *pglGenRenderbuffers)(GLsizei, GLuint *);
extern void (APIENTRY *pglDeleteRenderbuffers)(GLsizei, const GLuint *);
extern void (APIENTRY *pglBindRenderbuffer)(GLenum, GLuint);
extern void (APIENTRY *pglRenderbufferStorage)(GLenum, GLenum, GLsizei, GLsizei);
extern void (APIENTRY *pglGenVertexArrays)(GLsizei, GLuint *);
extern void (APIENTRY *pglDeleteVertexArrays)(GLsizei, const GLuint *);
extern void (APIENTRY *pglBindVertexArray)(GLuint);
extern void (APIENTRY *pglGenBuffers)(GLsizei, GLuint *);
extern void (APIENTRY *pglDeleteBuffers)(GLsizei, const GLuint *);
extern void (APIENTRY *pglBindBuffer)(GLenum, GLuint);
extern void (APIENTRY *pglBufferData)(GLenum, GLsizeiptr, const void *, GLenum);
extern void (APIENTRY *pglEnableVertexAttribArray)(GLuint);
extern void (APIENTRY *pglVertexAttribPointer)(GLuint, GLint, GLenum, GLboolean, GLsizei, const void *);
extern GLuint (APIENTRY *pglCreateShader)(GLenum);
extern void (APIENTRY *pglShaderSource)(GLuint, GLsizei, const GLchar *const *, const GLint *);
extern void (APIENTRY *pglCompileShader)(GLuint);
extern void (APIENTRY *pglGetShaderiv)(GLuint, GLenum, GLint *);
extern void (APIENTRY *pglGetShaderInfoLog)(GLuint, GLsizei, GLsizei *, GLchar *);
extern void (APIENTRY *pglDeleteShader)(GLuint);
extern GLuint (APIENTRY *pglCreateProgram)(void);
extern void (APIENTRY *pglAttachShader)(GLuint, GLuint);
extern void (APIENTRY *pglLinkProgram)(GLuint);
extern void (APIENTRY *pglGetProgramiv)(GLuint, GLenum, GLint *);
extern void (APIENTRY *pglGetProgramInfoLog)(GLuint, GLsizei, GLsizei *, GLchar *);
extern void (APIENTRY *pglUseProgram)(GLuint);
extern void (APIENTRY *pglDeleteProgram)(GLuint);
extern GLint (APIENTRY *pglGetUniformLocation)(GLuint, const GLchar *);
extern void (APIENTRY *pglUniformMatrix4fv)(GLint, GLsizei, GLboolean, const GLfloat *);
extern void (APIENTRY *pglUniform3f)(GLint, GLfloat, GLfloat, GLfloat);
extern void (APIENTRY *pglUniform1f)(GLint, GLfloat);
extern void (APIENTRY *pglUniform1i)(GLint, GLint);
extern void (APIENTRY *pglDrawArrays)(GLenum, GLint, GLsizei);
extern void (APIENTRY *pglDrawElements)(GLenum, GLsizei, GLenum, const void *);
extern void (APIENTRY *pglLineWidth)(GLfloat);
extern void (APIENTRY *pglReadPixels)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *);

int gl_mini_load(void *(*get_proc)(const char *));

#ifdef __cplusplus
}
#endif
