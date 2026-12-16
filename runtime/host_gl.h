// OpenGL de l'hôte pour les ponts GL (gl.c, sdl_video.c) : OpenGL.framework
// legacy sur macOS, gl4es (OpenGL 2.1 de bureau sur OpenGL ES) sur iOS.
#pragma once
#include <TargetConditionals.h>
#if TARGET_OS_IPHONE
#include "ios/gl_ios.h"
#elif !defined(__APPLE__)
// Linux test host: desktop GL from Mesa (libGL). PS4: no host GL at all (the
// renderer goes through Direct3D 9, research.md R1); every GL import then
// resolves to NULL and the game must not pick the togl path.
#define GL_GLEXT_PROTOTYPES 1
#include <GL/gl.h>
#include <GL/glext.h>
#include <dlfcn.h>
static inline void *rt_host_gl_open(void) {
#if defined(__ORBIS__) || defined(__PS4__)
    return NULL;
#else
    return dlopen("libGL.so.1", RTLD_LAZY | RTLD_LOCAL);
#endif
}
static inline void *rt_host_gl_symbol(void *library, const char *name) { return library ? dlsym(library, name) : NULL; }
// CGL stand-ins (same idea as ios/gl_ios.h over EAGL): the current context is
// SDL's, and every context shares one object namespace (the runtime creates
// all of them with SDL_GL_SHARE_WITH_CURRENT_CONTEXT).
typedef void *CGLContextObj;
typedef void *CGLShareGroupObj;
void *SDL_GL_GetCurrentContext(void);
static inline CGLContextObj CGLGetCurrentContext(void) { return SDL_GL_GetCurrentContext(); }
static inline CGLShareGroupObj CGLGetShareGroup(CGLContextObj context) { return context ? (void *)1 : NULL; }
// APPLE_flush_buffer_range: Mesa has the ARB_map_buffer_range equivalent; the
// "no implicit flush" parameter is then the GL_MAP_FLUSH_EXPLICIT_BIT of the map.
#define glFlushMappedBufferRangeAPPLE glFlushMappedBufferRange
#define glBufferParameteriAPPLE(target, pname, param) ((void)(target), (void)(pname), (void)(param))
#else
#include <OpenGL/OpenGL.h>
#include <OpenGL/gl.h>
#include <OpenGL/glext.h>
#include <dlfcn.h>
static inline void *rt_host_gl_open(void) {
    return dlopen("/System/Library/Frameworks/OpenGL.framework/OpenGL", RTLD_LAZY | RTLD_LOCAL);
}
static inline void *rt_host_gl_symbol(void *library, const char *name) { return dlsym(library, name); }
#endif
