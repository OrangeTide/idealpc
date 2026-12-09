/* font2bin.c - emit a shared CP437 bitmap font as a flat binary */

/*
 * The option ROM embeds the same glyph sets the HGC and CGA renderers use
 * (font8x8.h) plus the EGA 8x14 set (font8x14.h), so there is one copy of each
 * font in the tree rather than a duplicate in the ROM source. This writes the
 * selected font verbatim to a file that the ROM build includes with nasm's
 * incbin.
 *
 * Usage: font2bin <8|14> <out.bin>
 */
#include "font8x8.h"
#include "font8x14.h"

#include <stdio.h>
#include <string.h>

int
main(int argc, char **argv)
{
    if (argc != 3) {
        fprintf(stderr, "usage: %s <8|14> <out.bin>\n", argv[0]);
        return 2;
    }

    const uint8_t *font;
    size_t n;
    if (strcmp(argv[1], "8") == 0) {
        font = font8x8;
        n = sizeof(font8x8);
    } else if (strcmp(argv[1], "14") == 0) {
        font = font8x14;
        n = sizeof(font8x14);
    } else {
        fprintf(stderr, "font2bin: unknown font height '%s'\n", argv[1]);
        return 2;
    }

    FILE *f = fopen(argv[2], "wb");
    if (!f) {
        fprintf(stderr, "font2bin: cannot open %s\n", argv[2]);
        return 1;
    }

    if (fwrite(font, 1, n, f) != n) {
        fprintf(stderr, "font2bin: write failed\n");
        fclose(f);
        return 1;
    }

    fclose(f);
    return 0;
}
