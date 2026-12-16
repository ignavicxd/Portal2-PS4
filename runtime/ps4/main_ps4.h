// PS4 entry point helpers (runtime/ps4/session.c), tested on the host by
// tests/checks_ps4_session.c with other roots.
#ifndef RT_PS4_MAIN_H
#define RT_PS4_MAIN_H
#include <limits.h>

#ifndef PS4_DATA
#define PS4_DATA "/data/portal2"
#endif
#ifndef PS4_APP
#define PS4_APP "/app0"
#endif

// Files built on the player's PC from their own Portal 2 (game.so, prep/, mods/, padspeaker/:
// the installer uploads them, they never ship in the package). /data/portal2/app when it has
// game.so, else /app0 (a package built with them, for development).
#ifndef PS4_GAME_FILES
#define PS4_GAME_FILES PS4_DATA "/app"
#endif
const char *ps4_game_files(void);

int ps4_make_dirs(const char *path);
// Drops <directory>/session-<keep>.log, shifts session-N.log to N+1 and writes
// the path of the new session-1.log to `out`.
int ps4_rotate_logs(const char *directory, int keep, char out[PATH_MAX]);
// ps4_rotate_logs, then stdout and stderr reopened unbuffered on session-1.log.
int ps4_open_session_log(const char *directory, int keep);
// Calls add() for each argument line of `path` (trimmed; blank and # lines
// skipped); returns how many (0 if the file is absent).
int ps4_read_arguments(const char *path, void (*add)(const char *));
void ps4_read_environment(const char *path);   // env: lines only, before the arguments
// Package-shipped files: each line of <mods>/files.txt is a path relative to both
// <mods> and <user>; the file is copied to <user> when missing or different (the
// user overlay is read before the game's files, so the game's own files stay as
// they are). A "-path" line deletes that file or empty directory from <user> (files
// of an older package). Returns how many changes were made, -1 if any failed.
int ps4_install_mods(const char *mods, const char *user);
// Game language for -language: P2_LANGUAGE, else english (task T058: system language).
const char *ps4_language(void);
const char *ps4_audio_language(const char *language);   // voices: language or english
// On-screen notification, also copied to stderr (runtime/ps4/notify.c, console only).
void ps4_notify(const char *format, ...) __attribute__((format(printf, 1, 2)));

#endif
