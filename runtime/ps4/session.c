// PS4 session helpers (fork PS4): directories, rotated session logs, extra
// launch arguments, language. Plain POSIX, so tests/checks_ps4_session.c runs
// them on the Linux host with temporary roots.
#include "main_ps4.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

int ps4_make_dirs(const char *path) {
    char buffer[PATH_MAX];
    if (snprintf(buffer, sizeof(buffer), "%s", path) >= (int)sizeof(buffer)) { errno = ENAMETOOLONG; return -1; }
    for (char *p = buffer + 1; *p; ++p) {
        if (*p != '/') continue;
        *p = 0;
        if (mkdir(buffer, 0777) && errno != EEXIST) return -1;
        *p = '/';
    }
    return mkdir(buffer, 0777) && errno != EEXIST ? -1 : 0;
}

int ps4_rotate_logs(const char *directory, int keep, char out[PATH_MAX]) {
    char from[PATH_MAX], to[PATH_MAX];
    if (keep < 1 || ps4_make_dirs(directory)) return -1;
    snprintf(from, sizeof(from), "%s/session-%d.log", directory, keep);
    unlink(from);
    for (int i = keep - 1; i >= 1; --i) {
        snprintf(from, sizeof(from), "%s/session-%d.log", directory, i);
        snprintf(to, sizeof(to), "%s/session-%d.log", directory, i + 1);
        if (rename(from, to) && errno != ENOENT) return -1;
    }
    if (snprintf(out, PATH_MAX, "%s/session-1.log", directory) >= PATH_MAX) { errno = ENAMETOOLONG; return -1; }
    return 0;
}

int ps4_open_session_log(const char *directory, int keep) {
    char path[PATH_MAX];
    if (ps4_rotate_logs(directory, keep, path)) return -1;
    // Not freopen: on the console, OpenOrbis' freopen created the file and left
    // stdout/stderr closed (the first game log stayed empty). The descriptors
    // are replaced instead, with libkernel's dup2.
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_APPEND, 0666);
    if (fd < 0) return -1;
    fflush(stdout);
    fflush(stderr);
    int failed = dup2(fd, 1) < 0 || dup2(fd, 2) < 0;
    int saved = errno;
    if (fd > 2) close(fd);
    if (failed) { errno = saved; return -1; }
    setvbuf(stdout, NULL, _IONBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);
    return 0;
}

int ps4_read_arguments(const char *path, void (*add)(const char *)) {
    FILE *file = fopen(path, "r");
    if (!file) return 0;
    char line[PATH_MAX];
    int added = 0;
    while (fgets(line, sizeof(line), file)) {
        line[strcspn(line, "\r\n")] = 0;
        char *start = line, *end = line + strlen(line);
        while (*start == ' ' || *start == '\t') ++start;
        while (end > start && (end[-1] == ' ' || end[-1] == '\t')) *--end = 0;
        if (!*start || *start == '#') continue;
        // "env:NAME=value" sets an environment variable instead (diagnostics such as
        // P2_INPUT_LOG=1 without rebuilding); read before the game starts.
        if (!strncmp(start, "env:", 4)) {
            char *equals = strchr(start + 4, '=');
            if (equals) { *equals = 0; setenv(start + 4, equals + 1, 1); printf("launch.args: %s=%s\n", start + 4, equals + 1); }
            continue;
        }
        if (add) add(start);
        ++added;
    }
    fclose(file);
    return added;
}

// Only the env: lines of launch.args, before the arguments are built (P2_LANGUAGE...).
void ps4_read_environment(const char *path) { ps4_read_arguments(path, NULL); }

// Whole file in memory (mods are small: the PlayStation glyph pack is ~370 KB).
static char *read_whole(const char *path, size_t *size) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    char *data = NULL; size_t used = 0, capacity = 0, got;
    do {
        if (used == capacity) {
            char *grown = realloc(data, capacity = capacity ? capacity * 2 : 65536);
            if (!grown) { free(data); fclose(f); errno = ENOMEM; return NULL; }
            data = grown;
        }
        got = fread(data + used, 1, capacity - used, f);
        used += got;
    } while (got);
    int failed = ferror(f);
    fclose(f);
    if (failed) { free(data); errno = EIO; return NULL; }
    *size = used;
    return data;
}

int ps4_install_mods(const char *mods, const char *user) {
    char list[PATH_MAX];
    if (snprintf(list, sizeof(list), "%s/files.txt", mods) >= (int)sizeof(list)) return -1;
    FILE *f = fopen(list, "r");
    if (!f) return errno == ENOENT ? 0 : -1;
    char line[PATH_MAX];
    int installed = 0, failed = 0;
    while (fgets(line, sizeof(line), f)) {
        char *p = line, *end;
        while (*p == ' ' || *p == '\t') ++p;
        end = p + strlen(p);
        while (end > p && (end[-1] == '\n' || end[-1] == '\r' || end[-1] == ' ' || end[-1] == '\t')) *--end = 0;
        if (!*p || *p == '#') continue;
        int removal = *p == '-';   // "-path": file or empty directory of an older package, deleted
        if (removal) ++p;
        if (!*p || *p == '/' || strstr(p, "..")) { printf("[mods] %s: refused (absolute or ..)\n", p); ++failed; continue; }
        if (removal) {
            char target[PATH_MAX];
            if (snprintf(target, sizeof(target), "%s/%s", user, p) >= (int)sizeof(target)) { ++failed; continue; }
            struct stat st;
            if (lstat(target, &st)) continue;   // already gone
            if (S_ISDIR(st.st_mode) ? rmdir(target) : unlink(target)) {
                printf("[mods] cannot remove %s (errno %d)\n", target, errno); ++failed;
            } else { ++installed; printf("[mods] removed %s\n", p); }
            continue;
        }
        char from[PATH_MAX], to[PATH_MAX], temporary[PATH_MAX + 8];
        if (snprintf(from, sizeof(from), "%s/%s", mods, p) >= (int)sizeof(from) ||
            snprintf(to, sizeof(to), "%s/%s", user, p) >= (int)sizeof(to)) { ++failed; continue; }
        size_t size, old_size;
        char *data = read_whole(from, &size);
        if (!data) { printf("[mods] %s: cannot read (errno %d)\n", from, errno); ++failed; continue; }
        char *old = read_whole(to, &old_size);
        int same = old && old_size == size && !memcmp(old, data, size);
        free(old);
        if (!same) {
            char *slash = strrchr(to, '/');
            *slash = 0; int made = ps4_make_dirs(to); *slash = '/';
            snprintf(temporary, sizeof(temporary), "%s.part", to);
            FILE *out = made ? NULL : fopen(temporary, "wb");
            int ok = out && fwrite(data, 1, size, out) == size;
            if (out && fclose(out)) ok = 0;
            if (ok && rename(temporary, to)) ok = 0;
            if (ok) { ++installed; printf("[mods] installed %s (%zu bytes)\n", p, size); }
            else { printf("[mods] %s: cannot write (errno %d)\n", to, errno); unlink(temporary); ++failed; }
        }
        free(data);
    }
    fclose(f);
    return failed ? -1 : installed;
}

// Task T058: the game's language. P2_LANGUAGE (launch.args "env:P2_LANGUAGE=spanish"), else
// the console's system language, when its portal2_<language> folder has content; else english.
//
// libSceSystemService is not loaded when main() starts: calling its import directly ended in
// PRX_NOT_RESOLVED_FUNCTION (01.29, crash before the engine started). The module is loaded
// here and the function looked up, so a failure only means english.
uint32_t sceKernelLoadStartModule(const char *, size_t, const void *, uint32_t, void *, void *);
int32_t sceKernelDlsym(int32_t handle, const char *symbol, void **address);
// 01.30: loaded alone, libSceSystemService then called libSceIpmi, not loaded either ("Call
// to unpatched function", PRX_NOT_RESOLVED_FUNCTION): its dependency goes first, then the
// module through libSceSysmodule (as VideoOut in ps4_videoout_wsi.c), which knows the rest.
int sceSysmoduleLoadModuleInternal(uint32_t id);
// A crash in there ends the process, so a marker file stands for "query in progress": found at
// the next launch, the query is skipped (english) until the marker is deleted.
#define LANGUAGE_PROBE PS4_DATA "/user/language-probe-crashed"
static int system_language_probe(int *value);
static int system_language(int *value) {
    struct stat st;
    if (!stat(LANGUAGE_PROBE, &st)) {
        printf("system language: skipped, the last query crashed (delete " LANGUAGE_PROBE " to retry)\n");
        return -1;
    }
    FILE *marker = fopen(LANGUAGE_PROBE, "w");
    if (marker) fclose(marker);
    int result = system_language_probe(value);
    unlink(LANGUAGE_PROBE);
    return result;
}
static int system_language_probe(int *value) {
    int32_t ipmi = (int32_t)sceKernelLoadStartModule("libSceIpmi.sprx", 0, NULL, 0, NULL, NULL);
    int service = sceSysmoduleLoadModuleInternal(0x80000010);   // SYSTEM_SERVICE
    printf("system language: libSceIpmi %#x, system service module %#x\n", (unsigned)ipmi, (unsigned)service);
    if (ipmi < 0) return -1;   // its functions would be unresolved: no call
    static const char *const paths[] = {"libSceSystemService.sprx", "/system/common/lib/libSceSystemService.sprx"};
    for (unsigned i = 0; i < sizeof(paths) / sizeof(paths[0]); ++i) {
        int32_t handle = (int32_t)sceKernelLoadStartModule(paths[i], 0, NULL, 0, NULL, NULL);
        void *function = NULL;
        if (handle < 0 || sceKernelDlsym(handle, "sceSystemServiceParamGetInt", &function) || !function) {
            printf("system language: %s not usable (%#x)\n", paths[i], (unsigned)handle);
            continue;
        }
        int result = ((int (*)(int, int *))function)(1, value);   // SCE_SYSTEM_SERVICE_PARAM_ID_LANG
        if (result) printf("system language: sceSystemServiceParamGetInt failed (%#x)\n", (unsigned)result);
        return result;
    }
    return -1;
}
const char *ps4_game_files(void) {
    static const char *root;
    if (!root) {
        struct stat st;
        root = !stat(PS4_GAME_FILES "/game.so", &st) ? PS4_GAME_FILES : PS4_APP;
    }
    return root;
}
static int has_content(const char *language) {
    char path[PATH_MAX];
    snprintf(path, sizeof(path), PS4_DATA "/game/portal2_%s", language);
    DIR *dir = opendir(path);
    if (!dir) return 0;
    int found = 0;
    for (struct dirent *e; !found && (e = readdir(dir));)
        found = strcmp(e->d_name, ".") && strcmp(e->d_name, "..");
    closedir(dir);
    return found;
}
const char *ps4_language(void) {
    const char *language = getenv("P2_LANGUAGE");
    if (language && *language) return language;
    // SCE_SYSTEM_SERVICE_PARAM_ID_LANG (1): SceSystemParamLang values -> Portal 2's folder names.
    static const char *const names[] = {
        [0] = "japanese", [1] = "english", [2] = "french", [3] = "spanish", [4] = "german", [5] = "italian",
        [6] = "dutch", [7] = "portuguese", [8] = "russian", [9] = "koreana", [10] = "tchinese",
        [11] = "schinese", [12] = "finnish", [13] = "swedish", [14] = "danish", [15] = "norwegian",
        [16] = "polish", [17] = "brazilian", [18] = "english", [19] = "turkish", [20] = "spanish",
        [22] = "french", [23] = "czech", [24] = "hungarian", [26] = "romanian", [27] = "thai",
    };
    int system = -1;
    if (system_language(&system) == 0 && system >= 0 &&
        system < (int)(sizeof(names) / sizeof(names[0])) && names[system]) {
        // English is the base game (portal2/), the others need their portal2_<language> folder.
        int usable = !strcmp(names[system], "english") || has_content(names[system]);
        printf("system language %d -> %s%s\n", system, names[system],
               usable ? "" : " (folder missing or empty: english)");
        if (usable) return names[system];
    }
    return "english";
}

// Voices (installer, 2026-12-08): Valve recorded Portal 2 in english, french, german, spanish and
// russian only (Steam depots 625-628 -> portal2_<language>/pak01_dir.vpk). Every other language
// ships text only (portal2/resource/*_<language>.txt): english voices with its subtitles, as on
// the PC. "latam" text goes with the spanish voices when they are there.
// P2_AUDIO_LANGUAGE (launch.args "env:P2_AUDIO_LANGUAGE=english") overrides.
static int has_voices(const char *language) {
    char path[PATH_MAX];
    struct stat st;
    snprintf(path, sizeof(path), PS4_DATA "/game/portal2_%s/pak01_dir.vpk", language);
    return !stat(path, &st);
}
const char *ps4_audio_language(const char *language) {
    const char *audio = getenv("P2_AUDIO_LANGUAGE");
    if (audio && *audio) return audio;
    if (!strcmp(language, "english") || has_voices(language)) return language;
    if (!strcmp(language, "latam") && has_voices("spanish")) return "spanish";
    return "english";
}
