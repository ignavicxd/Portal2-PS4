// PS4 session helpers (runtime/ps4/session.c) on the host: nested directory
// creation, rotation of the 5 session logs, launch.args parsing, language.
#include "checks.h"
#include "../runtime/ps4/main_ps4.h"
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

static char root[64];

static void write_file(const char *path, const char *text) {
    FILE *f = fopen(path, "w"); assert(f);
    fputs(text, f); fclose(f);
}
static int read_first_line(const char *path, char *out, size_t size) {
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    int ok = fgets(out, (int)size, f) != NULL;
    fclose(f);
    return ok;
}
static void remove_tree(const char *path) {
    char command[128];
    snprintf(command, sizeof(command), "rm -rf '%s'", path);
    assert(system(command) == 0);
}

static char seen[8][64];
static int seen_count;
static void collect(const char *value) {
    assert(seen_count < 8);
    snprintf(seen[seen_count++], sizeof(seen[0]), "%s", value);
}

RT_CHECK(ps4_session_dirs_logs_and_arguments) {
    snprintf(root, sizeof(root), "/tmp/p2-ps4-session-XXXXXX");
    assert(mkdtemp(root));
    char path[256], line[64];
    struct stat st;

    // Nested directories, idempotent.
    snprintf(path, sizeof(path), "%s/data/portal2/logs", root);
    assert(ps4_make_dirs(path) == 0 && ps4_make_dirs(path) == 0);
    assert(!stat(path, &st) && S_ISDIR(st.st_mode));

    // Rotation: 5 sessions kept, the oldest dropped, newest is session-1.
    char current[PATH_MAX];
    for (int session = 1; session <= 7; ++session) {
        assert(ps4_rotate_logs(path, 5, current) == 0);
        char expected[256];
        snprintf(expected, sizeof(expected), "%s/session-1.log", path);
        assert(!strcmp(current, expected));
        char text[16]; snprintf(text, sizeof(text), "s%d\n", session);
        write_file(current, text);
    }
    for (int i = 1; i <= 5; ++i) {
        char file[256], want[16];
        snprintf(file, sizeof(file), "%s/session-%d.log", path, i);
        snprintf(want, sizeof(want), "s%d\n", 8 - i);   // session-1 = s7 ... session-5 = s3
        assert(read_first_line(file, line, sizeof(line)) && !strcmp(line, want));
    }
    snprintf(path, sizeof(path), "%s/data/portal2/logs/session-6.log", root);
    assert(access(path, F_OK) != 0);
    assert(ps4_rotate_logs(path, 0, current) == -1);   // keep < 1 refused

    // launch.args: trimmed lines, blank lines and comments skipped; absent file is 0.
    snprintf(path, sizeof(path), "%s/launch.args", root);
    assert(ps4_read_arguments(path, collect) == 0 && seen_count == 0);
    write_file(path, "# test\n-vulkan\n\n   +map sp_a1_intro1  \r\n\t# indented comment\n-novid\n");
    assert(ps4_read_arguments(path, collect) == 3 && seen_count == 3);
    assert(!strcmp(seen[0], "-vulkan") && !strcmp(seen[1], "+map sp_a1_intro1") && !strcmp(seen[2], "-novid"));

    // Language: english by default, P2_LANGUAGE overrides.
    char *saved = getenv("P2_LANGUAGE") ? strdup(getenv("P2_LANGUAGE")) : NULL;
    unsetenv("P2_LANGUAGE");
    assert(!strcmp(ps4_language(), "english"));
    setenv("P2_LANGUAGE", "spanish", 1);
    assert(!strcmp(ps4_language(), "spanish"));
    if (saved) { setenv("P2_LANGUAGE", saved, 1); free(saved); } else unsetenv("P2_LANGUAGE");

    remove_tree(root);
}

// runtime/compat/host.c: the console's realpath stand-in (lexical).
char *rt_host_realpath(const char *path, char *resolved);
RT_CHECK(ps4_lexical_realpath) {
    char out[PATH_MAX];
    assert(rt_host_realpath("/tmp/./x/../", out) && !strcmp(out, "/tmp"));
    assert(rt_host_realpath("//tmp//", out) && !strcmp(out, "/tmp"));
    assert(rt_host_realpath("/..", out) && !strcmp(out, "/"));
    assert(!rt_host_realpath("/tmp/does-not-exist-p2", out) && errno == ENOENT);
    char *owned = rt_host_realpath("/tmp", NULL);
    assert(owned && !strcmp(owned, "/tmp"));
    free(owned);
}

// Package mods (/app0/mods/files.txt) copied into the user overlay when missing or changed.
RT_CHECK(ps4_install_mods_copies_changed_files) {
    char base[64], mods[128], user[128], path[256], line[64];
    snprintf(base, sizeof(base), "/tmp/p2-ps4-mods-XXXXXX");
    assert(mkdtemp(base));
    snprintf(mods, sizeof(mods), "%s/mods", base);
    snprintf(user, sizeof(user), "%s/user", base);
    assert(ps4_install_mods(mods, user) == 0);                 // no package mods: nothing to do
    snprintf(path, sizeof(path), "%s/portal2_dlc3", mods); assert(!ps4_make_dirs(path));
    snprintf(path, sizeof(path), "%s/files.txt", mods);
    write_file(path, "# glyphs\nportal2_dlc3/pak01_dir.vpk\r\n\n");
    snprintf(path, sizeof(path), "%s/portal2_dlc3/pak01_dir.vpk", mods); write_file(path, "v1\n");
    assert(ps4_install_mods(mods, user) == 1);
    snprintf(path, sizeof(path), "%s/portal2_dlc3/pak01_dir.vpk", user);
    assert(read_first_line(path, line, sizeof(line)) && !strcmp(line, "v1\n"));
    assert(ps4_install_mods(mods, user) == 0);                 // unchanged: not rewritten
    snprintf(path, sizeof(path), "%s/portal2_dlc3/pak01_dir.vpk", mods); write_file(path, "v2\n");
    assert(ps4_install_mods(mods, user) == 1);
    snprintf(path, sizeof(path), "%s/portal2_dlc3/pak01_dir.vpk", user);
    assert(read_first_line(path, line, sizeof(line)) && !strcmp(line, "v2\n"));
    // "-path": an older package's file, then its directory, deleted; absent ones ignored.
    snprintf(path, sizeof(path), "%s/files.txt", mods);
    write_file(path, "-portal2_dlc3/pak01_dir.vpk\n-portal2_dlc3\n-never/there\n");
    assert(ps4_install_mods(mods, user) == 2);
    struct stat st;
    snprintf(path, sizeof(path), "%s/portal2_dlc3", user);
    assert(stat(path, &st) != 0);
    assert(ps4_install_mods(mods, user) == 0);
    snprintf(path, sizeof(path), "%s/files.txt", mods);
    write_file(path, "../escape\n-/abs\nmissing/file\n");
    assert(ps4_install_mods(mods, user) == -1);
    remove_tree(base);
}
