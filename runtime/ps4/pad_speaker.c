// Fork PS4: chosen game sounds play on the DualShock 4 speaker instead of the TV.
//
// tools/lift.py NATIVE_OVERRIDES routes soundemittersystem.so's
// CSoundEmitterSystemBase::GetParametersForSoundEx (0x135c0) here first:
//   bool GetParametersForSoundEx(this, const char *soundname, HSOUNDSCRIPTHASH &handle,
//                                CSoundParameters &params, gender_t gender, bool isbeingemitted)
// For a sound listed in /app0/padspeaker/index.txt (tools/ps4/pad_speaker/build_padspeaker.py:
// every PotatOS line, a few interaction sounds) that is really being emitted, the original
// runs (rt_invoke), then the wave it picked (params.soundname, +0x20) is played here from
// the package's pre-decoded copy, and the TV gets silence: params.volume (+0x4) = 0 and
// params.soundname = common/null.wav. If the speaker port cannot be opened, nothing is
// changed and the TV plays everything as before. P2_PS4_PAD_SPEAKER=0 turns it off.
#include "rt.h"
#include "modules.h"   // rt_invoke
#include "main_ps4.h" // ps4_game_files
#include <SDL2/SDL.h>  // SDL_GetTicks64
#include <ctype.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int32_t sceAudioOutOpen(int32_t user, int32_t type, int32_t index, uint32_t length, uint32_t frequency, uint32_t format);
int32_t sceAudioOutOutput(int32_t handle, const void *samples);
typedef struct { int32_t user[4]; } LoginUsers;
int32_t sceUserServiceGetLoginUserIdList(LoginUsers *list);

#define PAD_PORT_TYPE 4      // SCE_AUDIO_OUT_PORT_TYPE_PADSPK
#define PAD_FORMAT_MONO 0    // SCE_AUDIO_OUT_PARAM_FORMAT_S16_MONO
#define PAD_RATE 48000
#define PAD_PERIOD 256       // frames per sceAudioOutOutput
#define SOURCE_RATE 24000    // build_padspeaker.py RATE: played at 2x with linear interpolation
#define VOICES 6
#define ROOT root()   // <game files>/padspeaker (main_ps4.h ps4_game_files)

static const char *root(void) {
    static char path[PATH_MAX];
    if (!path[0]) snprintf(path, sizeof(path), "%s/padspeaker", ps4_game_files());
    return path;
}
static const char *path_of(const char *name) {
    static char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/%s", root(), name);
    return path;
}
typedef struct { char *name, *wave; int voice; } Entry;   // voice: the potato's CHAN_VOICE (index column 3)
static Entry *entries;
static size_t entry_count;
static char language[32];

typedef struct { int16_t *pcm; size_t frames, position; float gain; int voice; } Voice;   // position in 48 kHz frames
static Voice voices[VOICES];
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wake = PTHREAD_COND_INITIALIZER;
static int32_t port = -1;
static atomic_int state;   // 0 not started, 1 working, 2 off
static _Thread_local int inside;

static int entry_compare(const void *a, const void *b) {
    return strcmp(((const Entry *)a)->name, ((const Entry *)b)->name);
}
static void lower(char *s) { for (; *s; ++s) *s = (char)tolower((unsigned char)*s); }

static int load_index(void) {
    FILE *f = fopen(path_of("index.txt"), "r");
    if (!f) return -1;
    char line[512];
    size_t capacity = 0;
    while (fgets(line, sizeof(line), f)) {
        if (line[0] == '#') continue;
        char *tab = strchr(line, '\t');
        if (!tab) continue;
        *tab = 0;
        char *wave = tab + 1;
        wave[strcspn(wave, "\r\n")] = 0;
        char *channel = strchr(wave, '\t');
        if (channel) *channel++ = 0;
        if (entry_count == capacity) {
            Entry *grown = realloc(entries, (capacity = capacity ? capacity * 2 : 256) * sizeof(*entries));
            if (!grown) break;
            entries = grown;
        }
        lower(line);
        entries[entry_count].name = strdup(line);
        entries[entry_count].wave = strdup(wave);
        entries[entry_count].voice = channel && !strcmp(channel, "voice");
        ++entry_count;
    }
    fclose(f);
    qsort(entries, entry_count, sizeof(*entries), entry_compare);
    return entry_count ? 0 : -1;
}

static const Entry *find(const char *name) {
    char key[128];
    size_t n = strlen(name);
    if (!n || n >= sizeof(key)) return NULL;
    memcpy(key, name, n + 1);
    lower(key);
    Entry probe = {key, NULL, 0};
    return bsearch(&probe, entries, entry_count, sizeof(*entries), entry_compare);
}

static void *speaker_thread(void *unused) {
    (void)unused;
    static int16_t out[PAD_PERIOD];
    // After the last sound the port keeps getting silence for TAIL_PERIODS: the pad speaker
    // is fed over Bluetooth with its own buffering, and stopping the output right at the end
    // of a sound lost its last moments (01.38: "los audios se cortan justo antes de terminar").
    enum { TAIL_PERIODS = PAD_RATE * 3 / PAD_PERIOD };   // 3 s
    int tail = 0;
    for (;;) {
        pthread_mutex_lock(&lock);
        int active;
        for (;;) {
            active = 0;
            for (int i = 0; i < VOICES; ++i) active |= voices[i].pcm != NULL;
            if (active) { tail = TAIL_PERIODS; break; }
            if (tail > 0) { --tail; break; }
            pthread_cond_wait(&wake, &lock);   // idle: the port is simply not fed
        }
        for (int f = 0; f < PAD_PERIOD; ++f) {
            float sum = 0;
            for (int i = 0; i < VOICES; ++i) {
                Voice *v = &voices[i];
                if (!v->pcm) continue;
                size_t p = v->position++, s = p / 2;
                if (s >= v->frames) { free(v->pcm); v->pcm = NULL; continue; }
                float a = v->pcm[s], b = s + 1 < v->frames ? v->pcm[s + 1] : a;
                sum += (p & 1 ? (a + b) * 0.5f : a) * v->gain;
            }
            out[f] = (int16_t)(sum > 32767 ? 32767 : sum < -32768 ? -32768 : sum);
        }
        pthread_mutex_unlock(&lock);
        sceAudioOutOutput(port, out);   // blocks until the port takes the period
    }
    return NULL;
}

static int start(void) {
    const char *e = getenv("P2_PS4_PAD_SPEAKER");
    if (e && !strcmp(e, "0")) { fprintf(stderr, "[pad speaker] off (P2_PS4_PAD_SPEAKER=0)\n"); return -1; }
    if (load_index()) { fprintf(stderr, "[pad speaker] no %s/index.txt: off\n", ROOT); return -1; }
    const char *l = getenv("P2_LANGUAGE");
    snprintf(language, sizeof(language), "%s", l && *l ? l : "english");
    LoginUsers users;
    int32_t user = -1;
    int32_t got = sceUserServiceGetLoginUserIdList(&users);
    if (got >= 0)
        for (int i = 0; i < 4 && user == -1; ++i) if (users.user[i] != -1) user = users.user[i];
    if (user == -1) { fprintf(stderr, "[pad speaker] no logged-in user (%#x): off\n", (unsigned)got); return -1; }
    port = sceAudioOutOpen(user, PAD_PORT_TYPE, 0, PAD_PERIOD, PAD_RATE, PAD_FORMAT_MONO);
    if (port < 0) { fprintf(stderr, "[pad speaker] port not opened (%#x, user %#x): off\n", (unsigned)port, (unsigned)user); return -1; }
    pthread_t thread;
    if (pthread_create(&thread, NULL, speaker_thread, NULL)) { fprintf(stderr, "[pad speaker] no thread: off\n"); return -1; }
    fprintf(stderr, "[pad speaker] on: %zu sounds, language %s, user %#x, port %#x\n", entry_count, language,
            (unsigned)user, (unsigned)port);
    return 0;
}

static int16_t *read_pcm(const char *wave, size_t *frames) {
    char path[600];
    size_t n = strlen(wave);
    if (n < 4 || n > 400) return NULL;
    for (int attempt = 0; attempt < 2; ++attempt) {
        snprintf(path, sizeof(path), "%s/%s/%.*s.pcm", ROOT, attempt ? "english" : language, (int)(n - 4), wave);
        FILE *f = fopen(path, "rb");
        if (!f) continue;
        fseek(f, 0, SEEK_END);
        long size = ftell(f);
        fseek(f, 0, SEEK_SET);
        int16_t *pcm = size > 0 ? malloc((size_t)size) : NULL;
        int ok = pcm && fread(pcm, 1, (size_t)size, f) == (size_t)size;
        fclose(f);
        if (ok) { *frames = (size_t)size / 2; return pcm; }
        free(pcm);
    }
    return NULL;
}

// The game resolves one emitted sound several times (4-6 calls within a few ms for each
// PotatOS line, 01.37 log) and the scene system resolves a line once more as it ends
// (potatos_remembering_caroline03: again 43 ms after its 2.3 s), so a wave asked again
// while it plays or within a second after is taken as handled (silent on the TV too)
// but not started again. Two copies a few ms apart sounded like an echo (01.36).
#define RECENT 8
typedef struct { char wave[128]; uint64_t start, until; } Recent;
static Recent recent[RECENT];
static unsigned recent_next;

static int play(const char *wave, float volume, int voice) {
    static unsigned logged;
    uint64_t now = SDL_GetTicks64();
    int duplicate = 0;
    pthread_mutex_lock(&lock);
    for (int i = 0; i < RECENT; ++i)
        if (recent[i].wave[0] && !strcmp(recent[i].wave, wave) && now >= recent[i].start && now < recent[i].until)
            duplicate = 1;
    pthread_mutex_unlock(&lock);
    if (logged < 200) {
        ++logged;
        fprintf(stderr, "[pad speaker] %llu ms %s%s\n", (unsigned long long)now, wave, duplicate ? " (repeat ignored)" : "");
    }
    if (duplicate) return 1;
    size_t frames;
    int16_t *pcm = read_pcm(wave, &frames);
    if (!pcm) { fprintf(stderr, "[pad speaker] %s: no package copy, left on the TV\n", wave); return 0; }
    pthread_mutex_lock(&lock);
    Recent *r = &recent[recent_next++ % RECENT];
    snprintf(r->wave, sizeof(r->wave), "%s", wave);
    r->start = now;
    r->until = now + frames * 1000 / SOURCE_RATE + 1000;
    pthread_mutex_unlock(&lock);
    // The speaker is small: quiet entries (UseDeny is 0.3) are raised, full ones stay at 1.
    float gain = volume * 1.5f + 0.2f;
    if (gain > 1) gain = 1;
    pthread_mutex_lock(&lock);
    // As on the engine's CHAN_VOICE: a new potato sound stops the one still playing
    // (the zap cuts GLaDOS off mid-word, as on the TV before).
    if (voice)
        for (int i = 0; i < VOICES; ++i)
            if (voices[i].pcm && voices[i].voice) { free(voices[i].pcm); voices[i].pcm = NULL; }
    int slot = 0;
    for (int i = 0; i < VOICES; ++i) {
        if (!voices[i].pcm) { slot = i; break; }
        if (voices[i].position > voices[slot].position) slot = i;   // all busy: replace the oldest
    }
    free(voices[slot].pcm);
    voices[slot] = (Voice){pcm, frames, 0, gain, voice};
    pthread_cond_signal(&wake);
    pthread_mutex_unlock(&lock);
    return 1;
}

// Split screen (runtime/sdl_input.c): the sound could be either player's and the speaker port is
// player 1's pad, so player 2's portal gun sounded on pad 1. The TV plays them, as on the PC.
extern _Atomic uint64_t rt_ps4_second_player_ticks;
static int split_screen(void) {
    uint64_t last = rt_ps4_second_player_ticks;
    return last && SDL_GetTicks64() - last < 2000;
}

// Native override (see top). 1: handled here (the original already ran), 0: run the original.
int rt_native_pad_speaker_sound(CPU *c, uint32_t entry) {
    if (inside) return 0;   // our own call of the original below
    if (split_screen()) {
        static int told;
        if (!told) { told = 1; fprintf(stderr, "[pad speaker] split screen: sounds left on the TV\n"); }
        return 0;
    }
    int s = atomic_load(&state);
    if (s == 2) return 0;
    uint32_t name = R32(c->esp + 8), params = R32(c->esp + 16);
    int emitting = R8(c->esp + 24) != 0;
    if (!emitting || !name || !params) return 0;
    char soundname[128];
    uint32_t length = rt_string_length(c, name);
    if (!length || length >= sizeof(soundname)) return 0;
    memcpy(soundname, GPTR(name), length + 1);
    if (s == 0) {
        pthread_mutex_lock(&lock);
        if (atomic_load(&state) == 0) atomic_store(&state, start() ? 2 : 1);
        pthread_mutex_unlock(&lock);
        if (atomic_load(&state) != 1) return 0;
    }
    const Entry *e = find(soundname);
    if (!e) return 0;
    uint32_t args[6];
    for (int i = 0; i < 6; ++i) args[i] = R32(c->esp + 4 + 4 * (uint32_t)i);
    inside = 1;
    uint32_t result = rt_invoke(c, entry, args, 6);
    inside = 0;
    if (result & 0xff) {
        char wave[128];
        uint32_t picked = params + 0x20;
        uint32_t n = rt_string_length(c, picked);
        if (n && n < sizeof(wave)) {
            memcpy(wave, GPTR(picked), n + 1);
            // Same spelling as build_padspeaker.py normalise(): no prefix characters, '/', lower case.
            char *w = wave;
            while (*w && strchr("*#@<>^)}$!?&~`+%", *w)) ++w;
            for (char *p = w; *p; ++p) *p = *p == '\\' ? '/' : (char)tolower((unsigned char)*p);
            uint32_t bits = R32(params + 4);
            float volume;
            memcpy(&volume, &bits, 4);
            if (play(w, volume, e->voice)) {
                W32(params + 4, 0);   // 0.0f: silent on the TV
                static const char null_wave[] = "common/null.wav";
                memcpy(rt_write_span(c, picked, sizeof(null_wave)), null_wave, sizeof(null_wave));
            }
        }
    }
    c->eax = result;
    rt_return(c);
    return 1;
}
