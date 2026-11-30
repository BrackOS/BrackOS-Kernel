#ifndef SETTINGS_H
#define SETTINGS_H

#include <stddef.h>
#include <stdint.h>
#include "settings_text.h"

/* User and system settings: plain text files under /Settings on the BRKF disk.
 *
 *   /Settings/OS/desktop.txt        the system's own settings ("OS" folder)
 *   /Settings/<App>/<anything>.txt  settings of an application
 *
 * A file is named by its path below /Settings without ".txt": "OS/desktop".
 * The format is described in settings_text.h. Everything here is forgiving on purpose: a missing disk,
 * folder, file or line just gives the default value, so a damaged settings file can never stop the
 * system from starting. Files can be edited by hand (the `settings` shell command, any editor, or
 * `tools/brkf` on the host while the disk image is not in use). */

#define SETTINGS_ROOT "/Settings/"
#define SETTINGS_MAX_FILE 16384          /* larger files are ignored */

/* A settings file loaded into memory, for reading several values */
typedef struct { char *text; size_t len; } settings_file_t;

/* 0 = loaded, negative = missing (the struct is then empty and every get returns the default) */
int  settings_open(settings_file_t *f, const char *file);
void settings_close(settings_file_t *f);
/* The same for any file in the BRKF tree, given by absolute path (for example an app's /apps/NAME/app.txt) */
int  settings_open_path(settings_file_t *f, const char *absolute_path);

int      settings_file_get(const settings_file_t *f, const char *key, char *out, size_t cap);   /* length or -1 */
int      settings_file_bool(const settings_file_t *f, const char *key, int def);
long     settings_file_int(const settings_file_t *f, const char *key, long def, long min, long max);
uint32_t settings_file_color(const settings_file_t *f, const char *key, uint32_t def);          /* 0xRRGGBB */
int      settings_file_each(const settings_file_t *f, settings_text_cb cb, void *ctx);

/* One-shot versions (open, read one value, close) */
int      settings_get(const char *file, const char *key, char *out, size_t cap);
int      settings_get_bool(const char *file, const char *key, int def);
long     settings_get_int(const char *file, const char *key, long def, long min, long max);
uint32_t settings_get_color(const char *file, const char *key, uint32_t def);

/* Change one setting. Creates /Settings, the folder and the file if they do not exist.
 * 0 = saved, negative = error (no disk, read-only, out of space, bad name or value). */
int  settings_set(const char *file, const char *key, const char *value);

/* Call cb(path_below_settings_root_without_txt) for every settings file, e.g. "OS/desktop" */
typedef void (*settings_list_cb)(const char *file, void *ctx);
int  settings_list(settings_list_cb cb, void *ctx);

#endif
