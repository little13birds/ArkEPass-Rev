#ifdef _WIN32
#include <windows.h>
#endif
#include "gl_mini.h"

void (APIENTRY *pglClearColor)(GLfloat, GLfloat, GLfloat, GLfloat);
void (APIENTRY *pglClear)(GLbitfield);
void (APIENTRY *pglEnable)(GLenum);
void (APIENTRY *pglDisable)(GLenum);
void (APIENTRY *pglCullFace)(GLenum);
void (APIENTRY *pglBlendFunc)(GLenum, GLenum);
void (APIENTRY *pglViewport)(GLint, GLint, GLsizei, GLsizei);
void (APIENTRY *pglPixelStorei)(GLenum, GLint);
void (APIENTRY *pglGenTextures)(GLsizei, GLuint *);
void (APIENTRY *pglDeleteTextures)(GLsizei, const GLuint *);
void (APIENTRY *pglBindTexture)(GLenum, GLuint);
void (APIENTRY *pglActiveTexture)(GLenum);
void (APIENTRY *pglTexParameteri)(GLenum, GLenum, GLint);
void (APIENTRY *pglTexImage2D)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *);
void (APIENTRY *pglTexSubImage2D)(GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void *);
void (APIENTRY *pglGenFramebuffers)(GLsizei, GLuint *);
void (APIENTRY *pglDeleteFramebuffers)(GLsizei, const GLuint *);
void (APIENTRY *pglBindFramebuffer)(GLenum, GLuint);
void (APIENTRY *pglFramebufferTexture2D)(GLenum, GLenum, GLenum, GLuint, GLint);
void (APIENTRY *pglFramebufferRenderbuffer)(GLenum, GLenum, GLenum, GLuint);
GLenum (APIENTRY *pglCheckFramebufferStatus)(GLenum);
void (APIENTRY *pglGenRenderbuffers)(GLsizei, GLuint *);
void (APIENTRY *pglDeleteRenderbuffers)(GLsizei, const GLuint *);
void (APIENTRY *pglBindRenderbuffer)(GLenum, GLuint);
void (APIENTRY *pglRenderbufferStorage)(GLenum, GLenum, GLsizei, GLsizei);
void (APIENTRY *pglGenVertexArrays)(GLsizei, GLuint *);
void (APIENTRY *pglDeleteVertexArrays)(GLsizei, const GLuint *);
void (APIENTRY *pglBindVertexArray)(GLuint);
void (APIENTRY *pglGenBuffers)(GLsizei, GLuint *);
void (APIENTRY *pglDeleteBuffers)(GLsizei, const GLuint *);
void (APIENTRY *pglBindBuffer)(GLenum, GLuint);
void (APIENTRY *pglBufferData)(GLenum, GLsizeiptr, const void *, GLenum);
void (APIENTRY *pglEnableVertexAttribArray)(GLuint);
void (APIENTRY *pglVertexAttribPointer)(GLuint, GLint, GLenum, GLboolean, GLsizei, const void *);
GLuint (APIENTRY *pglCreateShader)(GLenum);
void (APIENTRY *pglShaderSource)(GLuint, GLsizei, const GLchar *const *, const GLint *);
void (APIENTRY *pglCompileShader)(GLuint);
void (APIENTRY *pglGetShaderiv)(GLuint, GLenum, GLint *);
void (APIENTRY *pglGetShaderInfoLog)(GLuint, GLsizei, GLsizei *, GLchar *);
void (APIENTRY *pglDeleteShader)(GLuint);
GLuint (APIENTRY *pglCreateProgram)(void);
void (APIENTRY *pglAttachShader)(GLuint, GLuint);
void (APIENTRY *pglLinkProgram)(GLuint);
void (APIENTRY *pglGetProgramiv)(GLuint, GLenum, GLint *);
void (APIENTRY *pglGetProgramInfoLog)(GLuint, GLsizei, GLsizei *, GLchar *);
void (APIENTRY *pglUseProgram)(GLuint);
void (APIENTRY *pglDeleteProgram)(GLuint);
GLint (APIENTRY *pglGetUniformLocation)(GLuint, const GLchar *);
void (APIENTRY *pglUniformMatrix4fv)(GLint, GLsizei, GLboolean, const GLfloat *);
void (APIENTRY *pglUniform3f)(GLint, GLfloat, GLfloat, GLfloat);
void (APIENTRY *pglUniform1f)(GLint, GLfloat);
void (APIENTRY *pglUniform1i)(GLint, GLint);
void (APIENTRY *pglDrawArrays)(GLenum, GLint, GLsizei);
void (APIENTRY *pglDrawElements)(GLenum, GLsizei, GLenum, const void *);
void (APIENTRY *pglLineWidth)(GLfloat);
void (APIENTRY *pglReadPixels)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *);

static void *load_sym(void *(*get_proc)(const char *), const char *name)
{
    void *p = get_proc(name);
#ifdef _WIN32
    if (!p) {
        HMODULE gl = GetModuleHandleA("opengl32.dll");
        if (gl)
            p = (void *)GetProcAddress(gl, name);
    }
#endif
    return p;
}

#define LOAD(fn) do { \
    *(void **)(&p##fn) = load_sym(get_proc, #fn); \
    if (!p##fn) return 0; \
} while (0)

int gl_mini_load(void *(*get_proc)(const char *))
{
    if (!get_proc) return 0;
    LOAD(glClearColor);
    LOAD(glClear);
    LOAD(glEnable);
    LOAD(glDisable);
    LOAD(glCullFace);
    LOAD(glBlendFunc);
    LOAD(glViewport);
    LOAD(glPixelStorei);
    LOAD(glGenTextures);
    LOAD(glDeleteTextures);
    LOAD(glBindTexture);
    LOAD(glActiveTexture);
    LOAD(glTexParameteri);
    LOAD(glTexImage2D);
    LOAD(glTexSubImage2D);
    LOAD(glGenFramebuffers);
    LOAD(glDeleteFramebuffers);
    LOAD(glBindFramebuffer);
    LOAD(glFramebufferTexture2D);
    LOAD(glFramebufferRenderbuffer);
    LOAD(glCheckFramebufferStatus);
    LOAD(glGenRenderbuffers);
    LOAD(glDeleteRenderbuffers);
    LOAD(glBindRenderbuffer);
    LOAD(glRenderbufferStorage);
    LOAD(glGenVertexArrays);
    LOAD(glDeleteVertexArrays);
    LOAD(glBindVertexArray);
    LOAD(glGenBuffers);
    LOAD(glDeleteBuffers);
    LOAD(glBindBuffer);
    LOAD(glBufferData);
    LOAD(glEnableVertexAttribArray);
    LOAD(glVertexAttribPointer);
    LOAD(glCreateShader);
    LOAD(glShaderSource);
    LOAD(glCompileShader);
    LOAD(glGetShaderiv);
    LOAD(glGetShaderInfoLog);
    LOAD(glDeleteShader);
    LOAD(glCreateProgram);
    LOAD(glAttachShader);
    LOAD(glLinkProgram);
    LOAD(glGetProgramiv);
    LOAD(glGetProgramInfoLog);
    LOAD(glUseProgram);
    LOAD(glDeleteProgram);
    LOAD(glGetUniformLocation);
    LOAD(glUniformMatrix4fv);
    LOAD(glUniform3f);
    LOAD(glUniform1f);
    LOAD(glUniform1i);
    LOAD(glDrawArrays);
    LOAD(glDrawElements);
    LOAD(glLineWidth);
    LOAD(glReadPixels);
    return 1;
}
