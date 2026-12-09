/* conf.h - generic gitconfig-style config file parser with XDG path lookup */
#ifndef CONF_H
#define CONF_H

#include <stddef.h>

/*
 * A small, self-contained config loader, usable by any program. It parses a
 * gitconfig-style file and hands each setting to a caller callback, so it is
 * not tied to any particular config structure. The XDG lookup is separate, so
 * a program can resolve a default path, let the user override it, or both.
 */

/*
 * Called for each "key = value" line, with the current "[section]" ("" before
 * any section header). Return 0 to accept the setting, nonzero to reject it;
 * a rejected setting is reported and parsing continues, and the overall parse
 * then returns an error. ud is passed through from conf_parse().
 */
typedef int (*conf_handler)(void *ud, const char *section,
                            const char *key, const char *value);

/*
 * Parse a gitconfig-style file: "[section]" headers, "key = value" lines, and
 * '#' or ';' comments, with surrounding whitespace trimmed. Calls handler for
 * each setting. Returns 0 on success, or -1 if the file cannot be read, or any
 * line is malformed or the handler rejects it. Malformed and rejected lines
 * are reported to stderr and do not stop the parse.
 */
int conf_parse(const char *path, conf_handler handler, void *ud);

/*
 * Resolve a config file through the XDG Base Directory specification. Searches,
 * in order, $XDG_CONFIG_HOME/<app>/<file> (default ~/.config/<app>/<file>) then
 * <dir>/<app>/<file> for each dir in the colon-separated $XDG_CONFIG_DIRS
 * (default /etc/xdg). Non-absolute base directories are ignored. Writes the
 * first readable path into buf and returns 1, or returns 0 if none is found
 * (so the caller falls back to its built-in defaults). On a system that sets
 * none of these variables and no HOME, it simply returns 0.
 */
int conf_xdg_path(const char *app, const char *file, char *buf, size_t buflen);

#endif /* CONF_H */
