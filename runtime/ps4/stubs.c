// PS4 fork: host libraries the runtime links against that the console does
// not have yet. Each block says what replaces it later.
//
//   OpenAL   no device: alcOpenDevice returns NULL, so runtime/openal.c and the
//            game run silent until OpenAL Soft is built for sceAudioOut (T036).
//   OpenGL   the console renders through Vulkan/DXVK (research.md R1); the GL
//            bridge (runtime/gl.c) is only reached with an OpenGL renderer.
//            Calls are logged once and do nothing.
//   SDL      SDL_GetWindowSizeInPixels is SDL 2.26; PacBrew ships 2.0.18.
#include <AL/al.h>
#include <AL/alc.h>
#include <GL/gl.h>
#include <SDL2/SDL.h>
#include <stdio.h>

// ---- OpenAL: no audio device ----------------------------------------------
static void openal_note(const char *name) {
    static int said;
    if (!said++) fprintf(stderr, "[ps4] OpenAL not available yet (%s): no sound (task T036)\n", name);
}
ALCdevice *alcOpenDevice(const ALCchar *name) { (void)name; openal_note("alcOpenDevice"); return NULL; }
ALCboolean alcCloseDevice(ALCdevice *device) { (void)device; return ALC_FALSE; }
ALCcontext *alcCreateContext(ALCdevice *device, const ALCint *attributes) { (void)device; (void)attributes; return NULL; }
void alcDestroyContext(ALCcontext *context) { (void)context; }
ALCboolean alcMakeContextCurrent(ALCcontext *context) { (void)context; return ALC_FALSE; }
ALCcontext *alcGetCurrentContext(void) { return NULL; }
ALCdevice *alcGetContextsDevice(ALCcontext *context) { (void)context; return NULL; }
ALenum alGetError(void) { return AL_INVALID_OPERATION; }
ALenum alGetEnumValue(const ALchar *name) { (void)name; return 0; }
void alGenBuffers(ALsizei n, ALuint *buffers) { for (ALsizei i = 0; i < n; ++i) buffers[i] = 0; openal_note("alGenBuffers"); }
void alDeleteBuffers(ALsizei n, const ALuint *buffers) { (void)n; (void)buffers; }
void alGenSources(ALsizei n, ALuint *sources) { for (ALsizei i = 0; i < n; ++i) sources[i] = 0; openal_note("alGenSources"); }
void alDeleteSources(ALsizei n, const ALuint *sources) { (void)n; (void)sources; }
void alBufferData(ALuint buffer, ALenum format, const ALvoid *data, ALsizei size, ALsizei frequency) {
    (void)buffer; (void)format; (void)data; (void)size; (void)frequency;
}
void alSourcei(ALuint source, ALenum parameter, ALint value) { (void)source; (void)parameter; (void)value; }
void alGetSourcei(ALuint source, ALenum parameter, ALint *value) { (void)source; (void)parameter; if (value) *value = 0; }
void alSourcePlay(ALuint source) { (void)source; }
void alSourcePause(ALuint source) { (void)source; }
void alSourceStop(ALuint source) { (void)source; }
void alSourceQueueBuffers(ALuint source, ALsizei n, const ALuint *buffers) { (void)source; (void)n; (void)buffers; }
void alSourceUnqueueBuffers(ALuint source, ALsizei n, ALuint *buffers) {
    (void)source; for (ALsizei i = 0; i < n; ++i) buffers[i] = 0;
}

// ---- OpenGL: not on the console --------------------------------------------
static void gl_note(const char *name) {
    static int said;
    if (!said++) fprintf(stderr, "[ps4] OpenGL call %s: the console renders through Vulkan (-vulkan)\n", name);
}
void glBindFramebufferEXT(GLenum target, GLuint framebuffer) { (void)target; (void)framebuffer; gl_note(__func__); }
void glGetQueryObjectiv(GLuint id, GLenum parameter, GLint *value) { (void)id; (void)parameter; if (value) *value = 0; gl_note(__func__); }
void glGetTexLevelParameteriv(GLenum target, GLint level, GLenum parameter, GLint *value) {
    (void)target; (void)level; (void)parameter; if (value) *value = 0; gl_note(__func__);
}
void glPushAttrib(GLbitfield mask) { (void)mask; gl_note(__func__); }
void glPopAttrib(void) { gl_note(__func__); }
GLboolean glUnmapBufferARB(GLenum target) { (void)target; gl_note(__func__); return GL_FALSE; }

// ---- SDL 2.26 on PacBrew's 2.0.18 -------------------------------------------
void SDL_GetWindowSizeInPixels(SDL_Window *window, int *w, int *h) { SDL_GetWindowSize(window, w, h); }

// libSceNet's DNS query, called by musl's resolver: not resolved for this eboot
// on FW 12.50 (PRX_NOT_RESOLVED_FUNCTION). Failing makes musl use its defaults;
// compat.h's getaddrinfo never reaches the resolver for host names anyway.
int sceNetGetDnsInfo(void *info, int flags) {
    (void)info; (void)flags;
    return -1;
}
