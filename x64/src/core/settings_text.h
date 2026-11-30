#ifndef SETTINGS_TEXT_H
#define SETTINGS_TEXT_H

#include <stddef.h>
#include <stdint.h>

/* The settings file format: plain text, one "name=value" per line.
 *
 *   # a comment (also: blank lines are ignored)
 *   night_light_int=4
 *   send_opt_data=n
 *   wifi_name = My Network       <- spaces around the name and value are trimmed
 *
 * Names are letters, digits and underscores. A value is the rest of the line, so it may contain
 * spaces and '=' signs. Lines end with LF or CRLF. If a name appears more than once, the LAST one
 * wins, so a line added at the end of a file always takes effect.
 *
 * This file is pure text handling, with no kernel dependencies, so it is tested on a host. */

/* Look up `key` in text[0..len). Copies the value (NUL terminated, truncated to cap) to out.
 * Returns the full length of the value, or -1 if the key is not present. */
int settings_text_get(const char *text, size_t len, const char *key, char *out, size_t cap);

/* Set key=value: the last existing line for the key gets the new value (everything else in the file,
 * comments included, is kept exactly as it was); if the key is absent a line is appended.
 * Writes the new file to out[0..cap). Returns the new length, or -1 if it does not fit or the
 * key or value is not valid (bad characters in the name, or a newline in the value). */
long settings_text_set(const char *text, size_t len, const char *key, const char *value, char *out, size_t cap);

/* Walk every name=value line in order. The callback gets trimmed, NUL terminated copies.
 * Returns the number of lines reported. */
typedef void (*settings_text_cb)(const char *key, const char *value, void *ctx);
int settings_text_each(const char *text, size_t len, settings_text_cb cb, void *ctx);

/* Value converters. They return `def` when the text is not recognised. */
int      settings_parse_bool(const char *value, int def);                  /* y n yes no true false on off 1 0 */
long     settings_parse_int(const char *value, long def, long min, long max);   /* clamped to min..max */
uint32_t settings_parse_color(const char *value, uint32_t def);            /* RRGGBB or #RRGGBB, returns 0xRRGGBB */

#endif
