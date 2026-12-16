// PS4 fork: keeps libScePigletv2VSH (Piglet, Sony's GLES2/EGL) out of the
// eboot's required modules. PacBrew's SDL2 video driver and the runtime's GL
// bridge reference it; a plain homebrew app cannot load the system's Piglet
// without bundling Sony modules (research.md R1 rejects Piglet), and a missing
// required module stops the app before main. The console renders through
// Vulkan/DXVK instead, and SDL runs its dummy video driver
// (runtime/ps4/main_ps4.c sets SDL_VIDEODRIVER).
//
// Each function returns 0: EGL_NO_DISPLAY / EGL_FALSE / NULL / GL_NO_ERROR, so
// a caller sees failure. No prototypes are included on purpose (only the
// symbol matters to the linker); none of these return floating point.
#include <stdio.h>

static void piglet_note(const char *name) {
    static int said;
    if (!said++) fprintf(stderr, "[ps4] %s: no EGL/GLES on the console (Vulkan path, research.md R1)\n", name);
}

#define STUB(name) long name(void); long name(void) { piglet_note(#name); return 0; }

// EGL
STUB(eglBindAPI) STUB(eglChooseConfig) STUB(eglCreateContext) STUB(eglCreatePbufferSurface)
STUB(eglCreateWindowSurface) STUB(eglDestroyContext) STUB(eglDestroySurface) STUB(eglGetConfigAttrib)
STUB(eglGetDisplay) STUB(eglGetError) STUB(eglGetProcAddress) STUB(eglInitialize) STUB(eglMakeCurrent)
STUB(eglQueryAPI) STUB(eglQueryString) STUB(eglSwapBuffers) STUB(eglSwapInterval) STUB(eglTerminate)
STUB(eglWaitGL) STUB(eglWaitNative)
// Piglet configuration
STUB(scePigletSetConfigurationVSH)
// GLES2 entry points referenced by SDL's renderer and the GL bridge
STUB(glActiveTexture) STUB(glAttachShader) STUB(glBeginQuery) STUB(glBindAttribLocation) STUB(glBindBuffer)
STUB(glBindFramebuffer) STUB(glBindTexture) STUB(glBlendEquationSeparate) STUB(glBlendFuncSeparate)
STUB(glBufferData) STUB(glBufferSubData) STUB(glCheckFramebufferStatus) STUB(glClear) STUB(glClearColor)
STUB(glColorMask) STUB(glCompileShader) STUB(glCreateProgram) STUB(glCreateShader) STUB(glDeleteBuffers)
STUB(glDeleteFramebuffers) STUB(glDeleteProgram) STUB(glDeleteShader) STUB(glDeleteSync) STUB(glDeleteTextures)
STUB(glDisable) STUB(glDisableVertexAttribArray) STUB(glDrawArrays) STUB(glEnable) STUB(glEnableVertexAttribArray)
STUB(glEndQuery) STUB(glFinish) STUB(glFramebufferTexture2D) STUB(glGenBuffers) STUB(glGenFramebuffers)
STUB(glGenQueries) STUB(glGenTextures) STUB(glGetAttribLocation) STUB(glGetBufferParameteriv) STUB(glGetError)
STUB(glGetIntegerv) STUB(glGetProgramInfoLog) STUB(glGetProgramiv) STUB(glGetQueryObjectui64vEXT)
STUB(glGetShaderInfoLog) STUB(glGetShaderiv) STUB(glGetString) STUB(glGetUniformLocation) STUB(glLinkProgram)
STUB(glPixelStorei) STUB(glReadBuffer) STUB(glReadPixels) STUB(glScissor) STUB(glShaderBinary)
STUB(glShaderSource) STUB(glTexImage2D) STUB(glTexParameteri) STUB(glTexSubImage2D) STUB(glUniform1i)
STUB(glUniform4f) STUB(glUniformMatrix4fv) STUB(glUseProgram) STUB(glVertexAttribPointer) STUB(glViewport)
