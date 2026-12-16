// SDL2 audio devices for engine.so (CAudioDeviceSDLAudio).
// SHIMS: SDL_OpenAudioDevice SDL_PauseAudioDevice SDL_CloseAudioDevice
//
// The guest SDL_AudioSpec (i386, 24 bytes) is translated field by field. The
// guest callback runs on SDL's own audio thread, attached as a foreign thread
// (rt_foreign_thread_attach), and fills a guest buffer copied to SDL's stream.
// SDL holds its device lock while running the callback, which then waits for
// the guest gate: every SDL call that can take that lock (open, pause, close)
// is made with the gate released, otherwise the two would deadlock.
// SDL_AudioDeviceID values are small integers and cross the ABI unchanged.
#include "modules.h"
#include <SDL2/SDL.h>
#include <stdlib.h>

typedef struct AudioDevice {
    SDL_AudioDeviceID id;
    uint32_t callback, userdata, buffer, capacity;
    uint8_t silence;
    int capture;
    struct Surround *surround;   // PS4: device played on an 8-channel port (below)
    struct AudioDevice *next;
} AudioDevice;
static AudioDevice *audio_devices;   // gate held

// Host callback, on SDL's audio thread.
static void rt_sdl_audio_trampoline(void *opaque, Uint8 *stream, int length) {
    AudioDevice *device = opaque;
    CPU *c = rt_foreign_thread_attach();
    rt_guest_enter();
    if (length < 0) rt_trap(c, device->callback, "negative SDL audio callback length");
    if ((uint32_t)length > device->capacity) {
        uint32_t grown = rt_alloc((uint32_t)length);
        if (!grown) rt_trap(c, device->callback, "cannot allocate guest audio buffer");
        rt_free(device->buffer);
        device->buffer = grown; device->capacity = (uint32_t)length;
    }
    uint8_t *guest = rt_write_span(c, device->buffer, (uint32_t)length);
    // SDL2 hands the callback a stream already filled with silence (playback).
    if (device->capture) memcpy(guest, stream, (size_t)length);
    else memset(guest, device->silence, (size_t)length);
    uint32_t args[3] = {device->userdata, device->buffer, (uint32_t)length};
    rt_invoke(c, device->callback, args, 3);
    if (!device->capture) memcpy(stream, GPTR(device->buffer), (size_t)length);
    rt_guest_leave();
}

static void read_spec(CPU *c, uint32_t address, SDL_AudioSpec *spec) {
    const uint8_t *raw = rt_span(c, address, 24);
    memset(spec, 0, sizeof(*spec));
    int32_t freq; uint16_t format, samples, padding; uint32_t size;
    memcpy(&freq, raw, 4); memcpy(&format, raw + 4, 2); memcpy(&samples, raw + 8, 2);
    memcpy(&padding, raw + 10, 2); memcpy(&size, raw + 12, 4);
    spec->freq = freq; spec->format = format; spec->channels = raw[6]; spec->silence = raw[7];
    spec->samples = samples; spec->padding = padding; spec->size = size;
}
static void write_spec(CPU *c, uint32_t address, const SDL_AudioSpec *spec, uint32_t callback, uint32_t userdata) {
    uint8_t *raw = rt_write_span(c, address, 24);
    int32_t freq = spec->freq; uint16_t format = spec->format, samples = spec->samples, padding = spec->padding;
    uint32_t size = spec->size;
    memcpy(raw, &freq, 4); memcpy(raw + 4, &format, 2); raw[6] = spec->channels; raw[7] = spec->silence;
    memcpy(raw + 8, &samples, 2); memcpy(raw + 10, &padding, 2); memcpy(raw + 12, &size, 4);
    memcpy(raw + 16, &callback, 4); memcpy(raw + 20, &userdata, 4);
}

#if defined(RT_PLATFORM_PS4) && RT_PLATFORM_PS4
// Fork PS4: SDL's PS4 audio driver (pacbrew SDL2, SDL_ps4audio.c) opens a stereo sceAudioOut
// port whatever the channel count and leaves spec.channels alone, so a 5.1 device handed it
// six-channel buffers read as stereo: everything from the same speakers, the mix mangled.
// Devices with more than two channels play here instead, on an 8-channel port at 48 kHz:
// the guest callback fills its own format, an SDL_AudioStream resamples it, the channels are
// placed in the port's layout (L R C LFE Ls Rs Lext Rext). Stereo and mono stay with SDL.
#include <pthread.h>
#include <stdatomic.h>
int32_t sceAudioOutOpen(int32_t user, int32_t type, int32_t index, uint32_t length, uint32_t frequency, uint32_t format);
int32_t sceAudioOutOutput(int32_t handle, const void *samples);
int32_t sceAudioOutClose(int32_t handle);
#define SURROUND_RATE 48000
#define SURROUND_PERIOD 1024   // frames per sceAudioOutOutput (a multiple of 256, up to 2048)
typedef struct Surround {
    int32_t port;
    int channels, chunk;   // guest channels, guest callback bytes
    signed char map[8];    // port slot -> guest channel, -1 silent
    SDL_AudioStream *stream;
    pthread_t thread;
    atomic_int paused, quit;
    int16_t in[SURROUND_PERIOD * 8], out[SURROUND_PERIOD * 8];
    uint8_t *buffer;       // one guest callback's worth, host side
} Surround;

static void *surround_thread(void *opaque) {
    AudioDevice *device = opaque;
    Surround *s = device->surround;
    int need = SURROUND_PERIOD * s->channels * (int)sizeof(int16_t);
    while (!atomic_load(&s->quit)) {
        if (atomic_load(&s->paused)) {
            memset(s->out, 0, sizeof(s->out));
        } else {
            while (SDL_AudioStreamAvailable(s->stream) < need && !atomic_load(&s->quit)) {
                rt_sdl_audio_trampoline(device, s->buffer, s->chunk);
                SDL_AudioStreamPut(s->stream, s->buffer, s->chunk);
            }
            int got = SDL_AudioStreamGet(s->stream, s->in, need);
            int frames = got > 0 ? got / (s->channels * (int)sizeof(int16_t)) : 0;
            for (int f = 0; f < SURROUND_PERIOD; ++f)
                for (int slot = 0; slot < 8; ++slot)
                    s->out[f * 8 + slot] = f < frames && s->map[slot] >= 0 ? s->in[f * s->channels + s->map[slot]] : 0;
        }
        sceAudioOutOutput(s->port, s->out);   // blocks until the port takes the next period
    }
    sceAudioOutOutput(s->port, NULL);
    return NULL;
}

// Gate released (called where SDL_OpenAudioDevice would be). 0: not handled, SDL opens it.
static SDL_AudioDeviceID surround_open(AudioDevice *device, const SDL_AudioSpec *desired) {
    // Guest layouts (SDL2): 4 = FL FR BL BR, 6 = FL FR FC LFE BL BR, 8 = FL FR FC LFE BL BR SL SR.
    static const signed char quad[8] = {0, 1, -1, -1, 2, 3, -1, -1};
    static const signed char five_one[8] = {0, 1, 2, 3, 4, 5, -1, -1};
    static const signed char seven_one[8] = {0, 1, 2, 3, 6, 7, 4, 5};
    const signed char *map = desired->channels == 4 ? quad : desired->channels == 6 ? five_one
                           : desired->channels == 8 ? seven_one : NULL;
    if (!map) return 0;
    Surround *s = calloc(1, sizeof(*s));
    if (!s) return 0;
    s->channels = desired->channels;
    memcpy(s->map, map, sizeof(s->map));
    s->chunk = (SDL_AUDIO_BITSIZE(desired->format) / 8) * desired->channels * (desired->samples ? desired->samples : 1024);
    s->buffer = malloc((size_t)s->chunk);
    s->stream = SDL_NewAudioStream(desired->format, desired->channels, desired->freq, AUDIO_S16SYS, desired->channels,
                                   SURROUND_RATE);
    // 0xff: SCE_USER_SERVICE_USER_ID_SYSTEM, type 0: main port, format 2: S16 8 channels.
    s->port = s->buffer && s->stream ? sceAudioOutOpen(0xff, 0, 0, SURROUND_PERIOD, SURROUND_RATE, 2) : -1;
    if (s->port < 0) {
        fprintf(stderr, "[audio] PS4: 8-channel port not opened (%#x): SDL plays this device\n", (unsigned)s->port);
        if (s->stream) SDL_FreeAudioStream(s->stream);
        free(s->buffer); free(s);
        return 0;
    }
    atomic_init(&s->paused, 1);   // SDL devices start paused
    atomic_init(&s->quit, 0);
    device->surround = s;
    if (pthread_create(&s->thread, NULL, surround_thread, device)) {
        sceAudioOutClose(s->port); SDL_FreeAudioStream(s->stream); free(s->buffer); free(s);
        device->surround = NULL;
        return 0;
    }
    static SDL_AudioDeviceID next = 0x4000;   // apart from SDL's small ids
    fprintf(stderr, "[audio] PS4: %d-channel device on an 8-channel sceAudioOut port (%d Hz -> %d Hz)\n",
            desired->channels, desired->freq, SURROUND_RATE);
    return next++;
}

// Gate released: the thread may be waiting for it inside the guest callback.
static void surround_close(AudioDevice *device) {
    Surround *s = device->surround;
    atomic_store(&s->quit, 1);
    pthread_join(s->thread, NULL);
    sceAudioOutClose(s->port);
    SDL_FreeAudioStream(s->stream);
    free(s->buffer); free(s);
    device->surround = NULL;
}
#endif

static int audio_shim(CPU *c, const char *name) {
    if (!strcmp(name, "SDL_OpenAudioDevice")) {
        uint32_t device_name = rt_arg32(c, 0), desired_address = rt_arg32(c, 2), obtained_address = rt_arg32(c, 3);
        int capture = (int32_t)rt_arg32(c, 1) != 0;
        // Source 1 passes SDL_AUDIO_ALLOW_ANY_CHANGE, then mixes 44.1 kHz S16 stereo
        // whatever `obtained` says. With SDL2 on iOS the session runs at 48 kHz, so
        // the mix played 8.8 % too fast and too high. Allow nothing: SDL converts.
        // (sdl2-compat, used on macOS, already does this for the same reason.)
        int allowed = 0;
        char *host_name = NULL;
        if (device_name) {
            uint32_t length = rt_string_length(c, device_name);
            host_name = malloc(length + 1);
            if (!host_name) rt_trap(c, c->eip, "out of host memory");
            memcpy(host_name, GPTR(device_name), length + 1);
        }
        SDL_AudioSpec desired, obtained;
        read_spec(c, desired_address, &desired);
        uint32_t callback = R32(desired_address + 16), userdata = R32(desired_address + 20);
        AudioDevice *device = calloc(1, sizeof(*device));
        if (!device) rt_trap(c, c->eip, "out of host memory");
        device->callback = callback; device->userdata = userdata; device->capture = capture;
        desired.callback = callback ? rt_sdl_audio_trampoline : NULL;
        desired.userdata = callback ? device : NULL;
        memset(&obtained, 0, sizeof(obtained));
        unsigned saved = rt_guest_suspend();
        SDL_AudioDeviceID id = 0;
#if defined(RT_PLATFORM_PS4) && RT_PLATFORM_PS4
        if (!capture && callback && desired.channels > 2) id = surround_open(device, &desired);
        if (!id)
#endif
        id = SDL_OpenAudioDevice(host_name, capture, &desired, obtained_address ? &obtained : NULL, allowed);
        rt_guest_resume(saved);
        // One line per open: which driver, what was asked, what came back (or SDL's error).
        fprintf(stderr, "[audio] SDL_OpenAudioDevice(%s, %s) on driver %s: %d Hz, %u channels, format %#x, %u samples "
                        "-> device %u%s%s\n", host_name ? host_name : "default", capture ? "capture" : "playback",
                SDL_GetCurrentAudioDriver() ? SDL_GetCurrentAudioDriver() : "none", desired.freq,
                (unsigned)desired.channels, (unsigned)desired.format, (unsigned)desired.samples, (unsigned)id,
                id ? "" : ": ", id ? "" : SDL_GetError());
        free(host_name);
        if (!id) { free(device); c->eax = 0; return 1; }
        // Without `obtained`, SDL converts to the desired format; silence and size
        // are then derived from it as SDL_CalculateAudioSpec does (the guest
        // need not fill them in).
        // (Same for a PS4 surround device: it plays exactly the desired format.)
        if (!obtained_address || device->surround) {
            obtained = desired;
            obtained.silence = desired.format == AUDIO_U8 ? 0x80 : 0;
            obtained.size = (Uint32)(SDL_AUDIO_BITSIZE(desired.format) / 8) * desired.channels * desired.samples;
        }
        device->id = id; device->silence = obtained.silence;
        device->capacity = obtained.size ? obtained.size : 4096;
        device->buffer = rt_alloc(device->capacity);
        if (!device->buffer) rt_trap(c, c->eip, "cannot allocate guest audio buffer");
        device->next = audio_devices; audio_devices = device;
        if (obtained_address) write_spec(c, obtained_address, &obtained, callback, userdata);
        c->eax = id;
    } else if (!strcmp(name, "SDL_PauseAudioDevice")) {
        SDL_AudioDeviceID id = rt_arg32(c, 0); int pause = (int32_t)rt_arg32(c, 1);
#if defined(RT_PLATFORM_PS4) && RT_PLATFORM_PS4
        for (AudioDevice *d = audio_devices; d; d = d->next)
            if (d->id == id && d->surround) { atomic_store(&d->surround->paused, pause != 0); return 1; }
#endif
        unsigned saved = rt_guest_suspend();
        SDL_PauseAudioDevice(id, pause);
        rt_guest_resume(saved);
    } else if (!strcmp(name, "SDL_CloseAudioDevice")) {
        SDL_AudioDeviceID id = rt_arg32(c, 0);
        AudioDevice **link = &audio_devices;
        while (*link && (*link)->id != id) link = &(*link)->next;
        // Joins SDL's audio thread, which may be waiting for the gate.
        unsigned saved = rt_guest_suspend();
#if defined(RT_PLATFORM_PS4) && RT_PLATFORM_PS4
        if (*link && (*link)->surround) surround_close(*link);
        else
#endif
        SDL_CloseAudioDevice(id);
        rt_guest_resume(saved);
        // The list may have changed while the gate was released.
        link = &audio_devices;
        while (*link && (*link)->id != id) link = &(*link)->next;
        if (*link) { AudioDevice *device = *link; *link = device->next; rt_free(device->buffer); free(device); }
    } else return 0;
    return 1;
}
RT_SHIM_PROVIDER(audio_shim)
