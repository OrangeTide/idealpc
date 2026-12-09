/* moo.c : reader for SingleStepTests 80286 .MOO(.gz) test files
 *
 * The MOO format is a simple chunked binary container: a 'MOO ' magic, a
 * header chunk, then a sequence of TEST chunks. Each TEST chunk holds NAME,
 * BYTS, INIT, FINA, CYCL, HASH and optional EXCP subchunks. A state subchunk
 * (INIT/FINA) itself contains REGS, RAM and QUEU subchunks. All integers are
 * little-endian. This reader keeps only what the CPU test runner needs:
 * registers, memory bytes and any exception record. Cycle and queue data are
 * skipped.
 */
#include "moo.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

/* Little-endian readers over a bounds-checked buffer. */
static uint8_t rd8(const uint8_t *p, size_t len, size_t off)
{
	return off < len ? p[off] : 0;
}

static uint16_t rd16(const uint8_t *p, size_t len, size_t off)
{
	return (uint16_t)rd8(p, len, off) | ((uint16_t)rd8(p, len, off + 1) << 8);
}

static uint32_t rd32(const uint8_t *p, size_t len, size_t off)
{
	return (uint32_t)rd16(p, len, off) | ((uint32_t)rd16(p, len, off + 2) << 16);
}

static bool tag_is(const uint8_t *p, size_t off, const char *t)
{
	return memcmp(p + off, t, 4) == 0;
}

/* Read a whole (possibly gzipped) file into a malloc'd buffer. gzread handles
 * both plain and gzipped input transparently. */
static uint8_t *read_all(const char *path, size_t *out_len)
{
	gzFile gz = gzopen(path, "rb");
	if (!gz)
		return NULL;

	size_t cap = 1 << 20, len = 0;
	uint8_t *buf = malloc(cap);
	if (!buf) {
		gzclose(gz);
		return NULL;
	}
	for (;;) {
		if (len == cap) {
			cap *= 2;
			uint8_t *nb = realloc(buf, cap);
			if (!nb) {
				free(buf);
				gzclose(gz);
				return NULL;
			}
			buf = nb;
		}
		int n = gzread(gz, buf + len, (unsigned)(cap - len));
		if (n < 0) {
			free(buf);
			gzclose(gz);
			return NULL;
		}
		if (n == 0)
			break;
		len += (size_t)n;
	}
	gzclose(gz);
	*out_len = len;
	return buf;
}

/* Decode a REGS subchunk body (bitmask then one word per present reg). */
static void decode_regs(const uint8_t *p, size_t len, size_t off, moo_state_t *st)
{
	uint16_t mask = rd16(p, len, off);
	off += 2;
	st->present = mask;
	for (int i = 0; i < MOO_NREGS; i++) {
		if (mask & (1u << i)) {
			st->regs[i] = rd16(p, len, off);
			off += 2;
		}
	}
}

/* Decode a RAM subchunk body (count then count * (u32 addr, u8 byte)). */
static void decode_ram(const uint8_t *p, size_t len, size_t off, moo_state_t *st)
{
	uint32_t count = rd32(p, len, off);
	off += 4;
	st->ram = calloc(count ? count : 1, sizeof(*st->ram));
	st->ram_count = (int)count;
	for (uint32_t i = 0; i < count; i++) {
		st->ram[i].addr = rd32(p, len, off);
		st->ram[i].val = rd8(p, len, off + 4);
		off += 5;
	}
}

/* Decode an INIT/FINA state chunk: a run of REGS/RAM/QUEU subchunks. */
static void decode_state(const uint8_t *p, size_t len, size_t off, size_t clen,
						 moo_state_t *st)
{
	size_t end = off + clen;
	while (off + 8 <= end) {
		size_t sub = off;
		uint32_t slen = rd32(p, len, off + 4);
		off += 8;
		if (tag_is(p, sub, "REGS"))
			decode_regs(p, len, off, st);
		else if (tag_is(p, sub, "RAM "))
			decode_ram(p, len, off, st);
		/* QUEU is ignored */
		off += slen;
	}
}

static void decode_test(const uint8_t *p, size_t len, size_t off, size_t clen,
						moo_test_t *t)
{
	t->idx = (int)rd32(p, len, off);
	size_t poff = off + 4;
	size_t end = off + clen;
	while (poff + 8 <= end) {
		size_t sub = poff;
		uint32_t slen = rd32(p, len, poff + 4);
		poff += 8;
		if (tag_is(p, sub, "NAME")) {
			uint32_t nl = rd32(p, len, poff);
			if (nl >= sizeof(t->name))
				nl = sizeof(t->name) - 1;
			memcpy(t->name, p + poff + 4, nl);
			t->name[nl] = 0;
		} else if (tag_is(p, sub, "BYTS")) {
			uint32_t cnt = rd32(p, len, poff);
			if (cnt > sizeof(t->bytes))
				cnt = sizeof(t->bytes);
			memcpy(t->bytes, p + poff + 4, cnt);
			t->nbytes = (int)cnt;
		} else if (tag_is(p, sub, "INIT")) {
			decode_state(p, len, poff, slen, &t->initial);
		} else if (tag_is(p, sub, "FINA")) {
			decode_state(p, len, poff, slen, &t->final);
		} else if (tag_is(p, sub, "EXCP")) {
			t->has_exc = true;
			t->exc_num = rd8(p, len, poff);
			t->exc_flag_addr = rd32(p, len, poff + 1);
		}
		poff += slen;
	}
}

int moo_load(const char *path, moo_file_t *out)
{
	memset(out, 0, sizeof(*out));
	size_t len = 0;
	uint8_t *p = read_all(path, &len);
	if (!p)
		return -1;
	if (len < 8 || !tag_is(p, 0, "MOO ")) {
		free(p);
		return -1;
	}

	size_t off = 4;
	uint32_t hlen = rd32(p, len, off);
	off += 4;
	size_t hdr = off;
	uint32_t test_count = rd32(p, len, hdr + 4);
	memcpy(out->cpu_name, p + hdr + 8, 4);
	off += hlen;

	out->tests = calloc(test_count ? test_count : 1, sizeof(moo_test_t));
	if (!out->tests) {
		free(p);
		return -1;
	}

	while (off + 8 <= len) {
		size_t chunk = off;
		uint32_t clen = rd32(p, len, off + 4);
		off += 8;
		if (tag_is(p, chunk, "TEST") && out->count < (int)test_count)
			decode_test(p, len, off, clen, &out->tests[out->count++]);
		off += clen;
	}

	free(p);
	return 0;
}

void moo_free(moo_file_t *f)
{
	for (int i = 0; i < f->count; i++) {
		free(f->tests[i].initial.ram);
		free(f->tests[i].final.ram);
	}
	free(f->tests);
	f->tests = NULL;
	f->count = 0;
}
