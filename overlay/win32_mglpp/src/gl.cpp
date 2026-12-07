#include <mgl/gl.h>

#include "win32_utils.hpp"

#include <windows.h>

#include <stdio.h>
#include <string.h>

namespace {
    HMODULE opengl32_module = NULL;
    typedef PROC (WINAPI *PFN_wglGetProcAddress)(LPCSTR);
    PFN_wglGetProcAddress wgl_get_proc_address = NULL;

    void *load_gl_proc(const char *name) {
        if(wgl_get_proc_address) {
            PROC proc = wgl_get_proc_address(name);
            if(proc && (uintptr_t)proc > 0xFFFFu)
                return (void*)proc;
        }
        if(opengl32_module)
            return (void*)GetProcAddress(opengl32_module, name);
        return NULL;
    }

    template <typename T>
    void load_required(T &field, const char *name) {
        field = (T)load_gl_proc(name);
        if(!field)
            fprintf(stderr, "mgl error: failed to load OpenGL function %s\n", name);
    }

    template <typename T>
    void load_optional(T &field, const char *name) {
        field = (T)load_gl_proc(name);
    }

    /* Minimal EGL shims. Some shared application startup code probes these
       entry points even when it runs on a pure WGL backend. Returning valid
       stubs lets startup succeed; actual EGL/DRM video import is unsupported
       on Win32 and reports a normal error later. */
    unsigned int stub_eglGetError(void) { return EGL_SUCCESS; }
    void *stub_eglCreateImage(void *, void *, unsigned int, void *, const intptr_t *) { return (void *)1; }
    unsigned int stub_eglDestroyImage(void *, void *) { return 1; }
    void stub_glEGLImageTargetTexture2DOES(unsigned int, void *) {}
    unsigned int stub_eglQueryDisplayAttribEXT(void *, int, intptr_t *) { return 0; }
    const char *stub_eglQueryDeviceStringEXT(void *, int) { return nullptr; }

    void *load_egl_stub(const char *procname) {
        if(!procname)
            return nullptr;
        if(strcmp(procname, "eglGetError") == 0)
            return (void *)stub_eglGetError;
        if(strcmp(procname, "eglCreateImage") == 0 || strcmp(procname, "eglCreateImageKHR") == 0)
            return (void *)stub_eglCreateImage;
        if(strcmp(procname, "eglDestroyImage") == 0 || strcmp(procname, "eglDestroyImageKHR") == 0)
            return (void *)stub_eglDestroyImage;
        if(strcmp(procname, "glEGLImageTargetTexture2DOES") == 0)
            return (void *)stub_glEGLImageTargetTexture2DOES;
        if(strcmp(procname, "eglQueryDisplayAttribEXT") == 0)
            return (void *)stub_eglQueryDisplayAttribEXT;
        if(strcmp(procname, "eglQueryDeviceStringEXT") == 0)
            return (void *)stub_eglQueryDeviceStringEXT;
        return nullptr;
    }

    /* Windows equivalent of eglGetProcAddress, kept in the mgl_gl struct so
       code that probes extension entry points through it still works. */
    __eglMustCastToProperFunctionPointerType win32_get_proc_address(const char *procname) {
        if(!procname)
            return NULL;
        void *proc = load_gl_proc(procname);
        if(!proc)
            proc = load_egl_stub(procname);
        return (__eglMustCastToProperFunctionPointerType)proc;
    }
}

extern "C" {

int mgl_gl_load(mgl_gl *self) {
    memset(self, 0, sizeof(*self));

    if(!opengl32_module) {
        opengl32_module = LoadLibraryA("opengl32.dll");
        if(!opengl32_module) {
            fprintf(stderr, "mgl error: failed to load opengl32.dll\n");
            return -1;
        }
    }

    self->gl_library = (void*)opengl32_module;
    wgl_get_proc_address = (PFN_wglGetProcAddress)GetProcAddress(opengl32_module, "wglGetProcAddress");
    self->eglGetProcAddress = win32_get_proc_address;

    /* OpenGL 1.1 entry points are exported directly by opengl32.dll. */
    load_required(self->glViewport, "glViewport");
    load_required(self->glScissor, "glScissor");
    load_required(self->glClearColor, "glClearColor");
    load_required(self->glClear, "glClear");
    load_required(self->glEnable, "glEnable");
    load_required(self->glDisable, "glDisable");
    load_required(self->glBlendFunc, "glBlendFunc");
    load_required(self->glTexImage2D, "glTexImage2D");
    load_required(self->glTexSubImage2D, "glTexSubImage2D");
    load_required(self->glBindTexture, "glBindTexture");
    load_required(self->glTexParameteri, "glTexParameteri");
    load_required(self->glTexEnvi, "glTexEnvi");
    load_required(self->glBegin, "glBegin");
    load_required(self->glEnd, "glEnd");
    load_required(self->glVertex3f, "glVertex3f");
    load_required(self->glColor4ub, "glColor4ub");
    load_required(self->glTexCoord2f, "glTexCoord2f");
    load_required(self->glOrtho, "glOrtho");
    load_required(self->glMatrixMode, "glMatrixMode");
    load_required(self->glPushMatrix, "glPushMatrix");
    load_required(self->glPopMatrix, "glPopMatrix");
    load_required(self->glLoadIdentity, "glLoadIdentity");
    load_required(self->glLoadMatrixf, "glLoadMatrixf");
    load_required(self->glTranslatef, "glTranslatef");
    load_required(self->glRotatef, "glRotatef");
    load_required(self->glEnableClientState, "glEnableClientState");
    load_required(self->glDisableClientState, "glDisableClientState");
    load_required(self->glVertexPointer, "glVertexPointer");
    load_required(self->glColorPointer, "glColorPointer");
    load_required(self->glTexCoordPointer, "glTexCoordPointer");
    load_required(self->glGetError, "glGetError");
    load_required(self->glGetString, "glGetString");
    load_required(self->glGetIntegerv, "glGetIntegerv");
    load_required(self->glPixelStorei, "glPixelStorei");
    load_required(self->glFlush, "glFlush");
    load_required(self->glFinish, "glFinish");
    load_required(self->glReadPixels, "glReadPixels");

    /* Textures (GL 1.1, but some drivers only resolve these via wglGetProcAddress). */
    load_optional(self->glGenTextures, "glGenTextures");
    load_optional(self->glDeleteTextures, "glDeleteTextures");
    load_optional(self->glGetTexLevelParameteriv, "glGetTexLevelParameteriv");

    /* The remaining function pointers are filled in by mgl_gl_load_extensions
       once a WGL context is current. */
    return 0;
}

void mgl_gl_unload(mgl_gl *self) {
    if(self->gl_library && self->gl_library == (void*)opengl32_module) {
        /* The opengl32 module is process-wide and intentionally kept loaded. */
    }
    memset(self, 0, sizeof(*self));
}

int mgl_gl_load_extensions(mgl_gl *self) {
    if(!opengl32_module)
        return -1;

    load_required(self->glBlendFuncSeparate, "glBlendFuncSeparate");
    load_required(self->glGenTextures, "glGenTextures");
    load_required(self->glDeleteTextures, "glDeleteTextures");
    load_required(self->glGetTexLevelParameteriv, "glGetTexLevelParameteriv");
    load_required(self->glGenBuffers, "glGenBuffers");
    load_required(self->glBindBuffer, "glBindBuffer");
    load_required(self->glDeleteBuffers, "glDeleteBuffers");
    load_required(self->glBufferData, "glBufferData");
    load_required(self->glBufferSubData, "glBufferSubData");
    load_required(self->glDrawArrays, "glDrawArrays");
    load_required(self->glDrawElements, "glDrawElements");
    load_required(self->glCompileShader, "glCompileShader");
    load_required(self->glCreateProgram, "glCreateProgram");
    load_required(self->glCreateShader, "glCreateShader");
    load_required(self->glDeleteProgram, "glDeleteProgram");
    load_required(self->glDeleteShader, "glDeleteShader");
    load_required(self->glGetShaderiv, "glGetShaderiv");
    load_required(self->glGetShaderInfoLog, "glGetShaderInfoLog");
    load_required(self->glGetProgramiv, "glGetProgramiv");
    load_required(self->glGetProgramInfoLog, "glGetProgramInfoLog");
    load_required(self->glLinkProgram, "glLinkProgram");
    load_required(self->glShaderSource, "glShaderSource");
    load_required(self->glUseProgram, "glUseProgram");
    load_required(self->glAttachShader, "glAttachShader");
    load_required(self->glGetUniformLocation, "glGetUniformLocation");
    load_required(self->glUniform1f, "glUniform1f");
    load_required(self->glUniform2f, "glUniform2f");
    load_required(self->glUniform3f, "glUniform3f");
    load_required(self->glUniform4f, "glUniform4f");
    load_optional(self->glGenerateMipmap, "glGenerateMipmap");
    load_optional(self->glGenFramebuffers, "glGenFramebuffers");
    if(!self->glGenFramebuffers)
        load_optional(self->glGenFramebuffers, "glGenFramebuffersEXT");
    load_optional(self->glDeleteFramebuffers, "glDeleteFramebuffers");
    if(!self->glDeleteFramebuffers)
        load_optional(self->glDeleteFramebuffers, "glDeleteFramebuffersEXT");
    load_optional(self->glBindFramebuffer, "glBindFramebuffer");
    if(!self->glBindFramebuffer)
        load_optional(self->glBindFramebuffer, "glBindFramebufferEXT");
    load_optional(self->glFramebufferTexture2D, "glFramebufferTexture2D");
    if(!self->glFramebufferTexture2D)
        load_optional(self->glFramebufferTexture2D, "glFramebufferTexture2DEXT");
    load_optional(self->glCheckFramebufferStatus, "glCheckFramebufferStatus");
    if(!self->glCheckFramebufferStatus)
        load_optional(self->glCheckFramebufferStatus, "glCheckFramebufferStatusEXT");

    return 0;
}

}
