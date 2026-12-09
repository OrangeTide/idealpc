/* setupdrv.c : drive idealpc's in-ROM Setup over a serial pipe for tests.
 *
 * The emulator's `--com1 pipe:PATH` backend creates two FIFOs, PATH.in (bytes
 * the guest receives) and PATH.out (bytes the guest sends). This program plays
 * a fixed expect/send script against the Setup menu: it waits for a prompt
 * substring to appear in the guest's output, then sends the matching reply.
 * Everything the guest sends is copied to a capture file so the test can check
 * the menu contents. It exits when the script finishes or a timeout elapses.
 *
 * By default it plays the built-in Setup script below. A caller can supply its
 * own script as trailing argument pairs (expect send expect send ...), which is
 * how other serial-driven POST tests reuse this driver.
 *
 * Usage: setupdrv <pipe-path> <capture-file> [expect send]...
 */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* One step of the script: wait until `expect` has appeared in the guest output
 * so far, then send `send` (its raw bytes). A NULL expect matches at once. */
struct step {
    const char *expect;
    const char *send;
};

static const struct step builtin_script[] = {
    { "Press F1 for SETUP", "\x1b" },   /* enter Setup with ESC over serial */
    { "Choice:",            "1" },      /* 1) Set time */
    { "HHMMSS:",            "123456" }, /* set 12:34:56 */
    { "Choice:",            "2" },      /* 2) Set diskette A */
    { "2.88M:",             "2" },      /* pick type 2 = 1.2 MB */
    { "Choice:",            "3" },      /* 3) Set fixed disk 0 */
    { "(00-99):",           "47" },     /* user-defined type 47 */
    { "Cylinders (0000-9999):", "0786" }, /* type-47 geometry */
    { "Heads (00-99):",     "04" },
    { "Sectors (00-99):",   "26" },
    { "Write precomp (0000-9999):", "0786" },
    { "Landing zone (0000-9999):",  "0820" },
    { "Choice:",            "4" },      /* 4) Set date */
    { "MMDDYY:",            "120825" }, /* set 12/08/25 */
    { "Choice:",            "5" },      /* 5) Set display */
    { "3=MDA:",             "3" },      /* pick MDA 80x25 */
    { "Choice:",            "0" },      /* 0) Exit and boot */
    { NULL, NULL },
};

static int open_fifo(const char *base, const char *suffix, int flags)
{
    char path[4096];
    if (snprintf(path, sizeof(path), "%s%s", base, suffix) >= (int)sizeof(path))
        return -1;
    /* the emulator creates the FIFOs at startup; retry briefly until they
     * exist, then open non-blocking so neither side ever stalls */
    for (int tries = 0; tries < 200; tries++) {
        int fd = open(path, flags | O_NONBLOCK);
        if (fd >= 0)
            return fd;
        if (errno != ENOENT)
            return -1;
        struct timespec ts = { 0, 25 * 1000 * 1000 };  /* 25 ms */
        nanosleep(&ts, NULL);
    }
    return -1;
}

int main(int argc, char *argv[])
{
    if (argc < 3 || (argc - 3) % 2 != 0) {
        fprintf(stderr, "usage: %s <pipe-path> <capture-file> [expect send]...\n",
            argv[0]);
        return 2;
    }

    /* use the built-in script, or a custom one from the argument pairs */
    const struct step *script = builtin_script;
    struct step *custom = NULL;
    if (argc > 3) {
        int pairs = (argc - 3) / 2;
        custom = calloc((size_t)pairs + 1, sizeof(*custom));
        if (!custom) {
            fprintf(stderr, "setupdrv: out of memory\n");
            return 1;
        }
        for (int i = 0; i < pairs; i++) {
            custom[i].expect = argv[3 + i * 2];
            custom[i].send = argv[4 + i * 2];
        }
        custom[pairs].expect = NULL;
        custom[pairs].send = NULL;
        script = custom;
    }

    const char *base = argv[1];
    int out = open_fifo(base, ".out", O_RDONLY);   /* guest -> us */
    int in = open_fifo(base, ".in", O_WRONLY);     /* us -> guest */
    if (out < 0 || in < 0) {
        fprintf(stderr, "setupdrv: cannot open pipe FIFOs for %s\n", base);
        return 1;
    }
    FILE *cap = fopen(argv[2], "w");
    if (!cap) {
        perror("setupdrv: capture file");
        return 1;
    }

    char seen[8192];        /* rolling guest output for substring matching */
    size_t seen_len = 0;
    int stepno = 0;

    const int timeout_ms = 15000;
    const int tick_ms = 10;
    for (int elapsed = 0; elapsed < timeout_ms; elapsed += tick_ms) {
        char buf[512];
        ssize_t n = read(out, buf, sizeof(buf));
        if (n > 0) {
            fwrite(buf, 1, (size_t)n, cap);
            fflush(cap);
            for (ssize_t i = 0; i < n && seen_len < sizeof(seen) - 1; i++)
                seen[seen_len++] = buf[i];
            seen[seen_len] = '\0';
            elapsed = 0;    /* progress: reset the idle timer */
        } else {
            struct timespec ts = { 0, tick_ms * 1000 * 1000 };
            nanosleep(&ts, NULL);
        }

        if (script[stepno].expect == NULL) {
            /* script done: let the guest leave Setup and boot before we go */
            struct timespec grace = { 2, 0 };
            nanosleep(&grace, NULL);
            break;
        }
        if (strstr(seen, script[stepno].expect)) {
            const char *s = script[stepno].send;
            if (write(in, s, strlen(s)) < 0)
                perror("setupdrv: write");
            seen_len = 0;   /* start matching fresh for the next prompt */
            seen[0] = '\0';
            stepno++;
        }
    }

    fclose(cap);
    close(out);
    close(in);
    free(custom);
    return 0;
}
