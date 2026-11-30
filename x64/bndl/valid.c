/* Name and path checks shared by bndl and bndl-index. */

static int valid_name(const char *s) {
    size_t n = strlen(s);
    if (n == 0 || n > 32 || s[0] == '-') return 0;
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_')) return 0;
    }
    return 1;
}

static int valid_version(const char *s) {
    size_t n = strlen(s);
    if (n == 0 || n > 16) return 0;
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '+')) return 0;
    }
    return 1;
}

/* a relative path of safe characters with no "." or ".." components */
static int valid_path(const char *s) {
    size_t n = strlen(s);
    if (n == 0 || n > 120 || s[0] == '/' || s[n - 1] == '/') return 0;
    size_t start = 0;
    for (size_t i = 0; i <= n; i++) {
        if (i == n || s[i] == '/') {
            size_t len = i - start;
            if (len == 0) return 0;
            if (len == 1 && s[start] == '.') return 0;
            if (len == 2 && s[start] == '.' && s[start + 1] == '.') return 0;
            start = i + 1;
            continue;
        }
        char c = s[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-')) return 0;
    }
    return 1;
}
