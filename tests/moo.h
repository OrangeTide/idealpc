/* moo.h : reader for SingleStepTests 80286 .MOO(.gz) test files */
#ifndef MOO_H
#define MOO_H

#include <stdint.h>
#include <stdbool.h>

/* Register order used by the MOO REGS bitfield. */
enum {
	MOO_AX, MOO_BX, MOO_CX, MOO_DX,
	MOO_CS, MOO_SS, MOO_DS, MOO_ES,
	MOO_SP, MOO_BP, MOO_SI, MOO_DI,
	MOO_IP, MOO_FLAGS,
	MOO_NREGS,
};

typedef struct {
	uint32_t addr;
	uint8_t val;
} moo_rambyte_t;

typedef struct {
	uint16_t regs[MOO_NREGS];
	uint16_t present;           /* bit i set if regs[i] is given */
	moo_rambyte_t *ram;
	int ram_count;
} moo_state_t;

typedef struct {
	int idx;
	char name[128];
	uint8_t bytes[16];
	int nbytes;
	moo_state_t initial;
	moo_state_t final;
	bool has_exc;
	uint8_t exc_num;
	uint32_t exc_flag_addr;
} moo_test_t;

typedef struct {
	char cpu_name[8];
	moo_test_t *tests;
	int count;
} moo_file_t;

/* Load and decode a .MOO or .MOO.gz file. Returns 0 on success. On success the
 * caller frees the result with moo_free. */
int moo_load(const char *path, moo_file_t *out);
void moo_free(moo_file_t *f);

#endif /* MOO_H */
