/* Host test for the settings text engine (src/core/settings_text.c). */
#include <stdio.h>
#include <string.h>
#include "settings_text.h"

static int failures, checks;
#define CHECK(c, name) do { checks++; if (!(c)) { failures++; printf("FAIL  %s (line %d)\n", name, __LINE__); } } while (0)

static void count_cb(const char *k, const char *v, void *ctx) { (void)k; (void)v; (*(int *)ctx)++; }
static void cat_cb(const char *k, const char *v, void *ctx) { strcat(ctx, k); strcat(ctx, "="); strcat(ctx, v); strcat(ctx, ";"); }

int main(void) {
    char v[64];
    const char *f = "# BrackOS settings\n\nnight_light_int=4\nsend_opt_data=n\r\nwifi_state = n  \nbt_state=y\n  indented=1\nbad line here\n=novalue\nname with space=1\nnoequals\n";
    CHECK(settings_text_get(f, strlen(f), "night_light_int", v, sizeof v) == 1 && !strcmp(v, "4"), "simple value");
    CHECK(settings_text_get(f, strlen(f), "send_opt_data", v, sizeof v) == 1 && !strcmp(v, "n"), "CRLF line");
    CHECK(settings_text_get(f, strlen(f), "wifi_state", v, sizeof v) == 1 && !strcmp(v, "n"), "spaces around = and trailing blanks are trimmed");
    CHECK(settings_text_get(f, strlen(f), "indented", v, sizeof v) == 1 && !strcmp(v, "1"), "leading indentation");
    CHECK(settings_text_get(f, strlen(f), "missing", v, sizeof v) == -1, "missing key");
    CHECK(settings_text_get(f, strlen(f), "night_light", v, sizeof v) == -1, "a prefix of a name is not a match");
    CHECK(settings_text_get(f, strlen(f), "night_light_int_x", v, sizeof v) == -1, "a longer name is not a match");
    CHECK(settings_text_get(f, strlen(f), "name", v, sizeof v) == -1, "malformed lines are ignored");
    CHECK(settings_text_get(f, strlen(f), "NIGHT_LIGHT_INT", v, sizeof v) == -1, "names are case sensitive");
    CHECK(settings_text_get("a=1\na=2\n", 8, "a", v, sizeof v) == 1 && !strcmp(v, "2"), "last duplicate wins");
    CHECK(settings_text_get("#a=1\n", 5, "a", v, sizeof v) == -1, "commented-out line");
    CHECK(settings_text_get("a=1", 3, "a", v, sizeof v) == 1 && !strcmp(v, "1"), "no newline at the end of the file");
    CHECK(settings_text_get("a=x=y z\n", 8, "a", v, sizeof v) == 5 && !strcmp(v, "x=y z"), "value keeps = and spaces");
    CHECK(settings_text_get("a=\n", 3, "a", v, sizeof v) == 0 && !*v, "empty value");
    CHECK(settings_text_get("a=hello\n", 8, "a", v, 3) == 5 && !strcmp(v, "he"), "truncation reports the full length");
    CHECK(settings_text_get("", 0, "a", v, sizeof v) == -1, "empty file");

    int n = 0; CHECK(settings_text_each(f, strlen(f), count_cb, &n) == 5 && n == 5, "each() counts the valid lines");
    char acc[256] = ""; settings_text_each("x=1\n# c\ny = 2\n", 14, cat_cb, acc); CHECK(!strcmp(acc, "x=1;y=2;"), "each() order and trimming");

    char o[512]; long r;
    r = settings_text_set(f, strlen(f), "night_light_int", "2", o, sizeof o);
    CHECK(r > 0 && !strncmp(o, "# BrackOS settings\n\nnight_light_int=2\nsend_opt_data=n\r\n", 48), "set replaces only the value, keeps comments and CRLF");
    CHECK(settings_text_get(o, (size_t)r, "bt_state", v, sizeof v) == 1, "other lines survive a set");
    r = settings_text_set("a=1\nb=2\n", 8, "c", "3", o, sizeof o); CHECK(r == 12 && !memcmp(o, "a=1\nb=2\nc=3\n", 12), "set appends a new key");
    r = settings_text_set("a=1", 3, "b", "2", o, sizeof o); CHECK(r == 8 && !memcmp(o, "a=1\nb=2\n", 8), "append adds the missing newline");
    r = settings_text_set("", 0, "a", "  spaced  ", o, sizeof o); CHECK(r == 9 && !memcmp(o, "a=spaced\n", 9), "value is trimmed");
    r = settings_text_set("a=1\na=2\n", 8, "a", "9", o, sizeof o); CHECK(r == 8 && !memcmp(o, "a=1\na=9\n", 8), "set changes the line that is in effect (the last one)");
    r = settings_text_set("a=long old value\n", 17, "a", "x", o, sizeof o); CHECK(r == 4 && !memcmp(o, "a=x\n", 4), "shorter value");
    r = settings_text_set("a=1\n", 4, "a", "a much longer value", o, sizeof o); CHECK(r == 22 && !memcmp(o, "a=a much longer value\n", 22), "longer value");
    CHECK(settings_text_set("a=1\n", 4, "bad key", "1", o, sizeof o) == -1, "invalid name rejected");
    CHECK(settings_text_set("a=1\n", 4, "", "1", o, sizeof o) == -1, "empty name rejected");
    CHECK(settings_text_set("a=1\n", 4, "a", "x\ny", o, sizeof o) == -1, "newline in value rejected");
    CHECK(settings_text_set("a=1\n", 4, "b", "2", o, 5) == -1, "output too small");
    CHECK(settings_text_set("a=1\n", 4, "a", "22", o, 5) == 5, "exact fit");

    CHECK(settings_parse_bool("y", 0) == 1 && settings_parse_bool("N", 1) == 0 && settings_parse_bool("Yes", 0) == 1 && settings_parse_bool("off", 1) == 0 &&
          settings_parse_bool("true", 0) == 1 && settings_parse_bool("0", 1) == 0 && settings_parse_bool("maybe", 1) == 1 && settings_parse_bool("", 0) == 0, "booleans");
    CHECK(settings_parse_int("4", 0, 1, 5) == 4 && settings_parse_int("9", 0, 1, 5) == 5 && settings_parse_int("-3", 0, 1, 5) == 1 && settings_parse_int("x", 7, 1, 5) == 7 &&
          settings_parse_int("4x", 7, 1, 5) == 7 && settings_parse_int("", 7, 1, 5) == 7 && settings_parse_int("+2", 0, 1, 5) == 2 && settings_parse_int("99999999999999", 0, 1, 50) == 50, "integers clamp and reject junk");
    CHECK(settings_parse_color("2b5f9e", 0) == 0x2b5f9e && settings_parse_color("#FFFFFF", 0) == 0xFFFFFF && settings_parse_color("fff", 5) == 5 &&
          settings_parse_color("zzzzzz", 5) == 5 && settings_parse_color("1234567", 5) == 5 && settings_parse_color("", 5) == 5, "colors");
    printf(failures ? "FAILED %d of %d\n" : "settings text ok (%d checks)\n", failures ? failures : checks, checks);
    return failures != 0;
}
