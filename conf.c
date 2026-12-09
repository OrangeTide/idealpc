/* conf.c - generic gitconfig-style config file parser with XDG path lookup */
#include "conf.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define CONF_MAX_BYTES (1 << 20)        /* refuse absurdly large config files */

/* Read a whole file into a NUL-terminated heap buffer, or NULL on error (open
 * failure, over the size cap, or a short read). The caller frees it. */
static char *
conf_read_file(const char *path)
{
    FILE *fp = fopen(path, "rb");
    long sz;
    char *buf;

    if (!fp)
        return NULL;
    fseek(fp, 0, SEEK_END);
    sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (sz < 0 || sz > CONF_MAX_BYTES) {
        fclose(fp);
        return NULL;
    }
    buf = malloc((size_t)sz + 1);
    if (!buf) {
        fclose(fp);
        return NULL;
    }
    if (fread(buf, 1, (size_t)sz, fp) != (size_t)sz) {
        free(buf);
        fclose(fp);
        return NULL;
    }
    buf[sz] = '\0';
    fclose(fp);
    return buf;
}

/* Trim leading and trailing whitespace in place, returning the new start. */
static char *
conf_trim(char *s)
{
    char *e;
    while (*s && isspace((unsigned char)*s))
        s++;
    e = s + strlen(s);
    while (e > s && isspace((unsigned char)e[-1]))
        *--e = '\0';
    return s;
}

int
conf_parse(const char *path, conf_handler handler, void *ud)
{
    char *text = conf_read_file(path);
    char section[128] = "";
    char *line, *save;
    int lineno = 0, rc = 0;

    if (!text) {
        fprintf(stderr, "config: cannot read %s\n", path);
        return -1;
    }
    for (line = strtok_r(text, "\n", &save); line;
         line = strtok_r(NULL, "\n", &save)) {
        char *s = conf_trim(line);
        char *eq, *key, *val;
        lineno++;
        if (*s == '\0' || *s == '#' || *s == ';')
            continue;
        if (*s == '[') {
            char *close = strchr(s, ']');
            if (!close) {
                fprintf(stderr, "config %s:%d: missing ']'\n", path, lineno);
                rc = -1;
                continue;
            }
            *close = '\0';
            snprintf(section, sizeof(section), "%s", conf_trim(s + 1));
            continue;
        }
        eq = strchr(s, '=');
        if (!eq) {
            fprintf(stderr, "config %s:%d: expected 'key = value'\n",
                    path, lineno);
            rc = -1;
            continue;
        }
        *eq = '\0';
        key = conf_trim(s);
        val = conf_trim(eq + 1);
        if (handler(ud, section, key, val) != 0) {
            fprintf(stderr, "config %s:%d: bad or unknown setting '%s.%s'\n",
                    path, lineno, section, key);
            rc = -1;
        }
    }
    free(text);
    return rc;
}

/* Join base/app/file into buf and report whether the result is readable. */
static int
conf_try(char *buf, size_t buflen, const char *base,
         const char *app, const char *file)
{
    snprintf(buf, buflen, "%s/%s/%s", base, app, file);
    return access(buf, R_OK) == 0;
}

int
conf_xdg_path(const char *app, const char *file, char *buf, size_t buflen)
{
    const char *xdg_home = getenv("XDG_CONFIG_HOME");
    const char *home = getenv("HOME");
    const char *dirs;
    char tmp[1024];
    char *save, *d;

    /* User config: $XDG_CONFIG_HOME, else ~/.config. Only absolute paths
     * count, as the spec requires. */
    if (xdg_home && xdg_home[0] == '/') {
        if (conf_try(buf, buflen, xdg_home, app, file))
            return 1;
    } else if (home && home[0] == '/') {
        char base[1024];
        snprintf(base, sizeof(base), "%s/.config", home);
        if (conf_try(buf, buflen, base, app, file))
            return 1;
    }

    /* System config: each dir in $XDG_CONFIG_DIRS, else /etc/xdg. */
    dirs = getenv("XDG_CONFIG_DIRS");
    if (!dirs || !dirs[0])
        dirs = "/etc/xdg";
    snprintf(tmp, sizeof(tmp), "%s", dirs);
    for (d = strtok_r(tmp, ":", &save); d; d = strtok_r(NULL, ":", &save)) {
        if (d[0] != '/')
            continue;
        if (conf_try(buf, buflen, d, app, file))
            return 1;
    }
    return 0;
}
