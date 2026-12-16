// PS4 entry point (fork PS4, tasks T027/T028). Like ios/main_ios.c: it prepares
// the console environment, then calls the runtime's main (src/main.c, built
// with -Dmain=p2_main).
//
// Layout: specs/001-portal2-ps4-port/contracts/console-layout.md
//   /app0/prep                     layout images of the build (read-only package)
//   /data/portal2/game             the user's own Portal 2 files (copied from the PC)
//   /data/portal2/user             saves, config, caches
//   /data/portal2/logs             session-1.log (newest) .. session-5.log
//   /data/portal2/launch.args      optional: extra game arguments, one per line, # comments
//
// Logs (constitution VI): stdout and stderr go to the session log, unbuffered,
// so a crash keeps everything printed before it. Nothing leaves the console.
#include "main_ps4.h"
void rt_guest_set_parallel(int enabled);   // runtime/scheduler.c (rt.h is not included here)
#include <errno.h>
#include <unistd.h>
#include <pthread.h>
#include <orbis/libkernel.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

int p2_main(int argc, char **argv);

#define MAX_ARGS 256
static char *arguments[MAX_ARGS];
static int count;

static void push(const char *value) {
    if (count < MAX_ARGS - 1) arguments[count++] = strdup(value);
}

static int is_directory(const char *path) {
    struct stat st;
    return !stat(path, &st) && S_ISDIR(st.st_mode);
}

// First code of the game to run (before the other constructors and main): if
// this notification shows, the kernel loaded the eboot. With the memory left,
// it tells a launch failure from a crash in the C++ constructors.
__attribute__((constructor(101))) static void ps4_loaded(void) {
    size_t flexible = 0;
    // OpenOrbis declares it taking size_t; the kernel writes through a size_t *.
    ((int32_t (*)(size_t *))(void *)sceKernelAvailableFlexibleMemorySize)(&flexible);
    ps4_notify("Portal 2 (recomp): eboot loaded, direct memory %zu MiB, flexible free %zu MiB",
               (size_t)sceKernelGetDirectMemorySize() >> 20, flexible >> 20);
}

// Leaving the process: libkernel's _exit draws SIGSYS from the console (a
// crash report), so every way out ends in the system service instead. exit()
// reaches it through atexit; _exit is mapped here by compat.h (rt_ps4_quit).
void rt_ps4_quit(int status) {
    fflush(stdout);
    fflush(stderr);
    ps4_notify("Portal 2 (recomp): exited with status %d - close it with the PS button (log: " PS4_DATA
               "/logs/session-1.log)", status);
    // sceSystemServiceLoadExec("exit") is not resolved for this eboot
    // (PRX_NOT_RESOLVED_FUNCTION on FW 12.50): wait for the user to close the app.
    for (;;) sceKernelSleep(60);
}
static void ps4_exit_handler(void) { rt_ps4_quit(0); }

// PGO writer thread (instrumented builds only): p2_pgo_write of game.so (the LLVM profile runtime).
void *pgo_writer(void *function) {
    int (*write)(void) = (int (*)(void))function;
    for (;;) {
        sleep(30);
        int result = write();
        static int logged;
        if (logged++ < 3 || result) printf("[pgo] profile written (%d)\n", result);
    }
    return NULL;
}
int main(int argc, char **argv) {
    (void)argc;
    ps4_notify("Portal 2 (recomp): starting");
    int logging = ps4_open_session_log(PS4_DATA "/logs", 5) == 0;
    int log_errno = errno;
    time_t now = time(NULL);
    printf("Portal2-PS4 session start: %s", ctime(&now));
    if (logging) ps4_notify("Portal 2 (recomp): log in " PS4_DATA "/logs");
    else ps4_notify("Portal 2 (recomp): cannot write " PS4_DATA "/logs (errno %d)", log_errno);

    ps4_make_dirs(PS4_DATA "/user");
    // UI files shipped in the package (/app0/mods, tools/ps4/ps_buttons: PlayStation button
    // glyphs as user/portal2_dlc3/pak01_dir.vpk, mounted by the engine above the base game).
    char files[PATH_MAX];
    snprintf(files, sizeof(files), "%s/mods", ps4_game_files());
    int mods = ps4_install_mods(files, PS4_DATA "/user");
    printf("[mods] %d file(s) updated%s\n", mods < 0 ? 0 : mods, mods < 0 ? ", some failed" : "");
    // No writable /tmp on the console: the runtime's generated /proc files
    // (runtime/procfs.c, /proc/cpuinfo that tier0 needs) and temporary files go here.
    ps4_make_dirs(PS4_DATA "/tmp");
    setenv("TMPDIR", PS4_DATA "/tmp", 1);
    // launch.args "env:" lines first: they override the defaults below (P2_LANGUAGE, DXVK_CONFIG).
    ps4_read_environment(PS4_DATA "/launch.args");
    // TSC clocks for the game (ps4/fastclock.c): measured once, before any other thread.
    void rt_ps4_clock_benchmark(void);
    rt_ps4_clock_benchmark();
    atexit(ps4_exit_handler);
    if (!is_directory(PS4_DATA "/game/portal2")) {
        // The help screen without GPU comes with task T057; until then the log and a notification say it.
        printf("error: game data missing: copy your Portal 2 folder to " PS4_DATA "/game "
               "(it must contain portal2/, bin/, platform/)\n");
        ps4_notify("Portal 2 (recomp): game data missing in " PS4_DATA "/game (errno %d)", errno);
        return 1;
    }
#if defined(RT_GAME_DYNAMIC) && RT_GAME_DYNAMIC
    {
        // The generated code is not in the eboot (runtime/ps4/game_loader.c).
        int p2_game_load(const char *path, char *summary, size_t summary_size);
        const char *p2_game_error(void);
        char summary[160];
        snprintf(files, sizeof(files), "%s/game.so", ps4_game_files());
        printf("game files: %s\n", ps4_game_files());
        if (p2_game_load(files, summary, sizeof(summary))) {
            ps4_notify("Portal 2: %s: run the PC installer (%s)", files, p2_game_error());
            return 1;
        }
        printf("game.so: %s\n", summary);
        // Instrumented build (build_ps4.py --pgo-generate): the console never exits the game
        // normally, so the counters are written every 30 s (merged on the PC, then --pgo-use).
        void *p2_game_symbol(const char *name);
        void *write = p2_game_symbol("p2_pgo_write");
        void *set_name = p2_game_symbol("p2_pgo_set_filename");
        if (write && set_name) {
            ps4_make_dirs(PS4_DATA "/pgo");
            ((void (*)(const char *))set_name)(PS4_DATA "/pgo/game.profraw");
            static void *writer_function;
            writer_function = write;
            void *pgo_writer(void *unused);
            pthread_t thread;
            if (!pthread_create(&thread, NULL, pgo_writer, writer_function)) pthread_detach(thread);
            printf("[pgo] instrumented game code: counters written to " PS4_DATA "/pgo/game.profraw every 30 s\n");
        }
        ps4_notify("Portal 2 (recomp): game code loaded (%s)", summary);
    }
#endif
    ps4_notify("Portal 2 (recomp): game data found, starting the engine");
    {   // direct memory before the engine and the GPU take any (runtime/ps4/vm_orbis.c)
        void vm_report_direct_memory_public(void);
        vm_report_direct_memory_public();
    }

    push(argv && argv[0] ? argv[0] : PS4_APP "/eboot.bin");
    static char images[PATH_MAX];
    snprintf(images, sizeof(images), "%s/prep", ps4_game_files());
    push("--images"); push(images);
    push("--game-dir"); push(PS4_DATA "/game");
    push("--linux-root"); push(PS4_DATA "/game");
    push("--user-dir"); push(PS4_DATA "/user");
    push("--");
    push("-game"); push("portal2");
    // Text and voices in the same language: the Steam stub reads P2_LANGUAGE back
    // (GetCurrentGameLanguage / GetAvailableGameLanguages, runtime/ios/steam_stub.c).
    const char *language = ps4_language();
    setenv("P2_LANGUAGE", language, 1);
    push("-language"); push(language);
    // Text-only languages (italian, polish...) keep english voices (session.c ps4_audio_language).
    const char *audio_language = ps4_audio_language(language);
    printf("language: text %s, voices %s\n", language, audio_language);
    push("-audiolanguage"); push(audio_language);
    push("-vulkan");   // shaderapivk -> Direct3DCreate9 -> D3D9 bridge (research.md R1)
    // The pad is the only input: inputsystem sets `joystick 1` when it opens the pad, but that
    // happens before client.so registers the ConVar ("ConVarRef joystick doesn't point to an
    // existing ConVar"), so the game ignored the pad. A +command runs once the client is up.
    push("+joystick"); push("1");
    // Frame-rate counter drawn by the engine (DXVK's HUD hung the GPU in its first frame, 01.24).
    push("+cl_showfps"); push("1");
    // Every core (01.42): x86-64 keeps the guest's memory ordering, so translated code runs on
    // all guest threads at once and only runtime code is serialized (runtime/scheduler.c).
    // The game is told it has 6 CPUs (the cores a PS4 app gets), so Source starts its worker
    // threads, and mat_queue_mode 2 moves the material system / Direct3D work to its render
    // thread. launch.args "env:P2_PARALLEL_GUEST=0" restores the single serialized guest CPU;
    // "env:P2_MAT_QUEUE_MODE=0" keeps the rendering on the main thread (the engine reads the
    // first +mat_queue_mode of the command line, so a launch.args one would not win),
    // "env:P2_GUEST_CPUS=N" changes the CPU count the game sees.
    const char *parallel_env = getenv("P2_PARALLEL_GUEST");
    int parallel = !(parallel_env && !strcmp(parallel_env, "0"));
    rt_guest_set_parallel(parallel);
    if (parallel) {
        setenv("P2_GUEST_CPUS", "6", 0);
        static char queue_mode[16];
        const char *mode = getenv("P2_MAT_QUEUE_MODE");
        snprintf(queue_mode, sizeof(queue_mode), "%s", mode && *mode ? mode : "2");
        push("+mat_queue_mode"); push(queue_mode);
    }
    printf("[parallel] guest threads %s, %s guest CPUs\n", parallel ? "run in parallel" : "serialized (P2_PARALLEL_GUEST=0)",
           getenv("P2_GUEST_CPUS") ? getenv("P2_GUEST_CPUS") : "1");
    // No EGL on the console (runtime/ps4/piglet_stub.c): SDL's dummy video driver.
    setenv("SDL_VIDEODRIVER", "dummy", 0);
    // The dummy video driver never gives a window keyboard focus, and SDL drops pad events
    // while windows exist without focus (sdl_input.c also announces focus to the game).
    setenv("SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS", "1", 0);
    // Texture memory the game is told about (IDirect3DDevice9::GetAvailableTextureMem): RADV
    // reports 2 GiB of VRAM + 1 GiB of host memory, Source sized its budget for that and ran
    // out of direct memory loading the first map. d3d9metal_dxvk.cpp appends DXVK_CONFIG to its
    // own settings; a launch.args "env:DXVK_CONFIG=..." line replaces this one.
    // d3d9.presentInterval = 1: vsync (FIFO -> the VideoOut flip waits for the vblank), whatever
    // the game's own mat_vsync says. No dxvk.hud: its shaders hung the GPU on the first frame
    // (01.24, gpu-hang.txt: a DISPATCH that never finished); cl_showfps above instead.
    setenv("DXVK_CONFIG", "d3d9.maxAvailableMemory = 1024;d3d9.presentInterval = 1;", 0);
    // DXVK (linked in with build_ps4.py --graphics) logs to stderr, the session log.
    setenv("DXVK_LOG_LEVEL", "warn", 0);
    setenv("DXVK_LOG_PATH", "none", 0);
    // Mesa's disk shader cache (RADV built with -Dshader-cache=enabled): compiled
    // shaders are kept across launches instead of recompiled by the console's CPU.
    ps4_make_dirs(PS4_DATA "/cache/mesa");
    setenv("MESA_SHADER_CACHE_DIR", PS4_DATA "/cache/mesa", 0);
    int extra = ps4_read_arguments(PS4_DATA "/launch.args", push);

    printf("arguments (%d extra from launch.args):", extra);
    for (int i = 0; i < count; ++i) printf(" %s", arguments[i]);
    printf("\n");
    arguments[count] = NULL;
    int status = p2_main(count, arguments);
    printf("game exited with status %d\n", status);
    rt_ps4_quit(status);
}
