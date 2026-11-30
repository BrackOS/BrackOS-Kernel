#include "settings.h"

/* Reading values from a settings file that is already in memory (no disk access, so it can be tested on a host). */

int settings_file_get(const settings_file_t *f, const char *key, char *out, size_t cap) {
    if (!f->text) return -1;
    return settings_text_get(f->text, f->len, key, out, cap);
}
int settings_file_bool(const settings_file_t *f, const char *key, int def) {
    char v[32];
    return settings_file_get(f, key, v, sizeof(v)) < 0 ? def : settings_parse_bool(v, def);
}
long settings_file_int(const settings_file_t *f, const char *key, long def, long min, long max) {
    char v[32];
    return settings_file_get(f, key, v, sizeof(v)) < 0 ? def : settings_parse_int(v, def, min, max);
}
uint32_t settings_file_color(const settings_file_t *f, const char *key, uint32_t def) {
    char v[32];
    return settings_file_get(f, key, v, sizeof(v)) < 0 ? def : settings_parse_color(v, def);
}
int settings_file_each(const settings_file_t *f, settings_text_cb cb, void *ctx) {
    return f->text ? settings_text_each(f->text, f->len, cb, ctx) : 0;
}
