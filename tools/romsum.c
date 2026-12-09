/* romsum.c - zero the 8-bit checksum of an option-ROM image */

/*
 * The PC option-ROM scan accepts a ROM only when the 8-bit sum of every byte of
 * the declared image is 0 mod 256. The ROM reserves its last byte as the
 * checksum slot; this tool reads the image, sets that last byte so the whole
 * sum is zero, and writes it back in place.
 *
 * Usage: romsum <rom-image>
 */
#include <stdio.h>
#include <stdlib.h>

int
main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "usage: %s <rom-image>\n", argv[0]);
        return 2;
    }

    FILE *f = fopen(argv[1], "r+b");
    if (!f) {
        fprintf(stderr, "romsum: cannot open %s\n", argv[1]);
        return 1;
    }

    if (fseek(f, 0, SEEK_END) != 0) {
        fprintf(stderr, "romsum: seek failed\n");
        fclose(f);
        return 1;
    }
    long size = ftell(f);
    if (size <= 0) {
        fprintf(stderr, "romsum: empty or unreadable image\n");
        fclose(f);
        return 1;
    }

    /* sum every byte but the reserved last one */
    rewind(f);
    unsigned sum = 0;
    for (long i = 0; i < size - 1; i++) {
        int c = fgetc(f);
        if (c == EOF) {
            fprintf(stderr, "romsum: short read\n");
            fclose(f);
            return 1;
        }
        sum += (unsigned)c;
    }

    unsigned char fix = (unsigned char)((256 - (sum & 0xFF)) & 0xFF);
    if (fseek(f, size - 1, SEEK_SET) != 0 || fputc(fix, f) == EOF) {
        fprintf(stderr, "romsum: cannot write checksum byte\n");
        fclose(f);
        return 1;
    }

    fclose(f);
    printf("romsum: %s checksum byte = 0x%02X (image %ld bytes)\n",
        argv[1], fix, size);
    return 0;
}
