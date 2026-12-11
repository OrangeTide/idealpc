# Makefile for idealpc -- an IBM PC/AT 286 emulator

CC      ?= cc
CFLAGS  ?= -std=gnu11 -Wall -Wextra -O2
LDFLAGS ?=
PREFIX  ?= $(HOME)/.local
BINDIR  ?= $(PREFIX)/bin

PROG = idealpc
SRC  = idealpc.c machine.c cpu286.c bus.c chipset.c i8042.c cmos.c fdc.c hdc.c hostfs.c uart.c uart_backend.c mouse.c gameport.c parallel.c lptdac.c audiostream.c speaker.c opl2.c adlib.c sb.c sbcard.c conf.c hgc.c cga.c ega.c atiega.c egacard.c vout.c
HDR  = idealpc.h cpu286.h bus.h chipset.h i8042.h cmos.h fdc.h hdc.h hostfs.h uart.h uart_backend.h mouse.h gameport.h parallel.h lptdac.h audiostream.h speaker.h opl2.h adlib.h sb.h sbcard.h conf.h debug.h hgc.h cga.h ega.h atiega.h egacard.h vout.h font8x8.h

# The version: the release number from version.mk, refined by git when the tree
# is a checkout. The release commit is tagged v$(IDEALPC_VER) and describes as
# that tag. Between releases version.mk is already a step ahead of the last tag,
# so there is nothing to count from and the suffix is a plain -dev-g<sha> (with
# -dirty for uncommitted tracked changes). A tarball with no git keeps the bare
# number. Matching v$(IDEALPC_VER) rather than v* keeps a vendored copy from
# describing itself against a host project's tags.
include version.mk
GIT_DESC := $(shell git describe --tags --dirty --match 'v$(IDEALPC_VER)' 2>/dev/null)
ifeq ($(GIT_DESC),)
GIT_SHA := $(shell git rev-parse --short HEAD 2>/dev/null)
GIT_DIRTY := $(shell git diff-index --quiet HEAD -- 2>/dev/null || echo -dirty)
GIT_SUFFIX := $(if $(GIT_SHA),-dev-g$(GIT_SHA)$(GIT_DIRTY))
else
GIT_SUFFIX := $(patsubst v$(IDEALPC_VER)%,%,$(GIT_DESC))
endif
VERSION := $(IDEALPC_VER)$(GIT_SUFFIX)

OUT        ?= _out
BIN         = $(OUT)/$(PROG)
# The version reaches the program through a generated header, force-included on
# the build. FORCE reruns the recipe every build so the stamp tracks the current
# git state; the cmp guard keeps an unchanged version from touching the header's
# mtime and cascading into a rebuild.
VERSION_H   = $(OUT)/version.h
VERSION_INC = -include $(VERSION_H)

# SDL3 flags, asked of pkg-config only when a recipe runs (recursive
# assignment), so a plain make without a build never calls it.
SDL_CFLAGS = $(shell pkg-config --cflags sdl3 2>/dev/null)
SDL_LIBS   = $(shell pkg-config --libs sdl3 2>/dev/null)

.PHONY: all clean install uninstall release-check demohdd bios test sbdostest rtcdostest vrfydostest hltdostest egaromdostest biostest bmovetest pmswtest optromtest posttest kbdtest setuptest errtest dosboottest strfaulttest conformance egarom demos FORCE

all: $(BIN)

# Standalone CPU tests: link the core against a flat memory with their own bus
# stubs, no SDL. Each builds to $(OUT) and runs on `make test`.
TEST_LOADALL = $(OUT)/loadall
TEST_OPL2    = $(OUT)/opl2test
TEST_SB      = $(OUT)/sbtest
TEST_UART    = $(OUT)/uarttest
TEST_FDC     = $(OUT)/fdctest
TEST_CMOS    = $(OUT)/cmostest
TEST_KBC     = $(OUT)/kbctest
TEST_DMA     = $(OUT)/dmatest
TEST_PIT     = $(OUT)/pittest
TEST_LPT     = $(OUT)/lpttest
TEST_EGA     = $(OUT)/egatest
TEST_EGASHOT = $(OUT)/egashot
TEST_ATI     = $(OUT)/atitest
TEST_HGC     = $(OUT)/hgctest
TEST_CGA     = $(OUT)/cgatest
TEST_STRFLT  = $(OUT)/strfault
EGAROM       = $(OUT)/egawonder.rom
ROMSUM       = $(OUT)/romsum
SETUPDRV     = $(OUT)/setupdrv
FONT2BIN     = $(OUT)/font2bin
FONTBIN      = $(OUT)/font8x8.bin
FONTBIN14    = $(OUT)/font8x14.bin

test: $(TEST_LOADALL) $(TEST_OPL2) $(TEST_SB) $(TEST_UART) $(TEST_FDC) \
      $(TEST_CMOS) $(TEST_KBC) $(TEST_DMA) $(TEST_PIT) $(TEST_LPT) $(TEST_EGA) \
      $(TEST_EGASHOT) $(TEST_ATI) $(TEST_HGC) $(TEST_CGA) $(TEST_STRFLT) \
      sbdostest rtcdostest vrfydostest hltdostest egaromdostest biostest \
      bmovetest pmswtest optromtest posttest kbdtest setuptest errtest \
      dosboottest
	$(TEST_LOADALL)
	$(TEST_OPL2)
	$(TEST_SB)
	$(TEST_UART)
	$(TEST_FDC)
	$(TEST_CMOS)
	$(TEST_KBC)
	$(TEST_DMA)
	$(TEST_PIT)
	$(TEST_LPT)
	$(TEST_EGA)
	$(TEST_EGASHOT) $(OUT)
	$(TEST_ATI)
	$(TEST_HGC)
	$(TEST_CGA)
	$(TEST_STRFLT)

# DOS-level probes boot a real FreeDOS on idealpc's own clean-room BIOS (the
# flat $(IDEALBIOS), passed with --bios) and check a result on the 0xE9 channel.
# Each runner self-guards: it SKIPs (does not fail) when the emulator is not
# built, or when nasm, mtools, the BIOS, or the floppy are missing, so `make
# test` still passes on a bare checkout. The floppy lives in a gitignored dir
# and is not part of the source tree. Override *_DOS_BIOS to boot a different
# flat BIOS image, or *_DOS_FLOPPY for a different boot disk.

# Sound Blaster probe: assemble tests/sbtest.asm and check for its pass marker.
SB_DOS_BIOS   ?= $(IDEALBIOS)
SB_DOS_FLOPPY ?= $(DEMO_FLOPPY)

sbdostest: $(IDEALBIOS)
	sh tools/run-sbtest.sh "$(BIN)" "$(SB_DOS_BIOS)" "$(SB_DOS_FLOPPY)"

# RTC probe: boot tests/rtctest.asm and check that INT 15h AH=86h (wait) blocks
# for the interval, which it can only do if the RTC periodic interrupt reaches
# the BIOS on IRQ8. Self-guards and overrides like sbdostest above.
RTC_DOS_BIOS   ?= $(IDEALBIOS)
RTC_DOS_FLOPPY ?= $(DEMO_FLOPPY)

rtcdostest: $(IDEALBIOS)
	sh tools/run-rtctest.sh "$(BIN)" "$(RTC_DOS_BIOS)" "$(RTC_DOS_FLOPPY)"

# Floppy verify probe: boot tests/vrfytest.asm and check that INT 13h AH=04h
# (verify sectors) returns success and moves nothing into memory, which it can
# only do if the BIOS programs a DMA verify transfer and idealpc honours it.
VRFY_DOS_BIOS   ?= $(IDEALBIOS)
VRFY_DOS_FLOPPY ?= $(DEMO_FLOPPY)

vrfydostest: $(IDEALBIOS)
	sh tools/run-vrfytest.sh "$(BIN)" "$(VRFY_DOS_BIOS)" "$(VRFY_DOS_FLOPPY)"

# HLT probe: boot tests/hlttest.asm and check that a halted CPU wakes on a timer
# IRQ only with interrupts enabled (sti; hlt wakes, cli; hlt stays halted).
HLT_DOS_BIOS   ?= $(IDEALBIOS)
HLT_DOS_FLOPPY ?= $(DEMO_FLOPPY)

hltdostest: $(IDEALBIOS)
	sh tools/run-hlttest.sh "$(BIN)" "$(HLT_DOS_BIOS)" "$(HLT_DOS_FLOPPY)"

# Clean-room EGA option-ROM probe: boot with --ega --ega-rom and check the ROM
# is detected and its INT 10h services work. Builds the ROM first.
EGA_DOS_BIOS   ?= $(IDEALBIOS)
EGA_DOS_FLOPPY ?= $(DEMO_FLOPPY)

egaromdostest: $(IDEALBIOS) $(EGAROM)
	sh tools/run-egaromtest.sh "$(BIN)" "$(EGA_DOS_BIOS)" \
	    "$(EGA_DOS_FLOPPY)" "$(EGAROM)"

# Boot idealpc's own system BIOS and check its services on the 0xE9 channel.
biostest: $(IDEALBIOS)
	sh tools/run-biostest.sh "$(BIN)" "$(IDEALBIOS)"

# Boot the ideal BIOS and check its INT 15h AH=87h protected-mode block move.
bmovetest: $(IDEALBIOS)
	sh tools/run-bmovetest.sh "$(BIN)" "$(IDEALBIOS)"

# Boot the ideal BIOS and check its INT 15h AH=89h switch to protected mode.
pmswtest: $(IDEALBIOS)
	sh tools/run-pmswtest.sh "$(BIN)" "$(IDEALBIOS)"

# Boot the ideal BIOS with the EGA option ROM and check the POST scan runs it.
optromtest: $(IDEALBIOS) $(EGAROM)
	sh tools/run-optromtest.sh "$(BIN)" "$(IDEALBIOS)" "$(EGAROM)"

# Boot the ideal BIOS and confirm its POST diagnostics run to completion.
posttest: $(IDEALBIOS)
	sh tools/run-posttest.sh "$(BIN)" "$(IDEALBIOS)"

# Drive the ideal BIOS in-ROM Setup over a serial pipe and check its menu.
setuptest: $(IDEALBIOS) $(SETUPDRV)
	sh tools/run-setuptest.sh "$(BIN)" "$(IDEALBIOS)" "$(SETUPDRV)"

# Boot with a CMOS error recorded and check the POST error summary / F1 prompt.
errtest: $(IDEALBIOS) $(SETUPDRV)
	sh tools/run-errtest.sh "$(BIN)" "$(IDEALBIOS)" "$(SETUPDRV)"

# Boot the ideal BIOS and check non-ASCII keys (F1, arrows) reach INT 16h.
kbdtest: $(IDEALBIOS)
	sh tools/run-kbdtest.sh "$(BIN)" "$(IDEALBIOS)"

# End-to-end: boot a real DOS on the ideal BIOS and reach a DOS program. Uses
# the same self-guarding DOS floppy as the split-ROM probes; SKIPs when it (or
# a tool) is missing. Override DOSBOOT_FLOPPY to point at a different image.
DOSBOOT_FLOPPY ?= $(DEMO_FLOPPY)

dosboottest: $(IDEALBIOS)
	sh tools/run-dosboottest.sh "$(BIN)" "$(IDEALBIOS)" "$(DOSBOOT_FLOPPY)"

$(TEST_LOADALL): tests/loadall.c cpu286.c cpu286.h idealpc.h bus.h | $(OUT)
	$(CC) $(CFLAGS) -I. -o $@ tests/loadall.c cpu286.c

$(TEST_OPL2): tests/opl2test.c opl2.c opl2.h | $(OUT)
	$(CC) $(CFLAGS) -I. -o $@ tests/opl2test.c opl2.c -lm

$(TEST_SB): tests/sbtest.c sb.c sb.h | $(OUT)
	$(CC) $(CFLAGS) -I. -o $@ tests/sbtest.c sb.c

$(TEST_UART): tests/uarttest.c uart.c uart_backend.c uart.h uart_backend.h | $(OUT)
	$(CC) $(CFLAGS) -I. -o $@ tests/uarttest.c uart.c uart_backend.c

$(TEST_FDC): tests/fdctest.c fdc.c fdc.h idealpc.h | $(OUT)
	$(CC) $(CFLAGS) -I. -o $@ tests/fdctest.c fdc.c

$(TEST_CMOS): tests/cmostest.c cmos.c cmos.h idealpc.h | $(OUT)
	$(CC) $(CFLAGS) -I. -o $@ tests/cmostest.c cmos.c

$(TEST_KBC): tests/kbctest.c i8042.c i8042.h idealpc.h | $(OUT)
	$(CC) $(CFLAGS) -I. -o $@ tests/kbctest.c i8042.c

$(TEST_DMA): tests/dmatest.c chipset.c chipset.h idealpc.h | $(OUT)
	$(CC) $(CFLAGS) -I. -o $@ tests/dmatest.c chipset.c

$(TEST_PIT): tests/pittest.c chipset.c chipset.h idealpc.h | $(OUT)
	$(CC) $(CFLAGS) -I. -o $@ tests/pittest.c

$(TEST_LPT): tests/lpttest.c parallel.c parallel.h idealpc.h | $(OUT)
	$(CC) $(CFLAGS) -I. -o $@ tests/lpttest.c parallel.c

$(TEST_EGA): tests/egatest.c ega.c ega.h | $(OUT)
	$(CC) $(CFLAGS) -I. -o $@ tests/egatest.c ega.c

$(TEST_EGASHOT): tests/egashot.c ega.c ega.h | $(OUT)
	$(CC) $(CFLAGS) -I. -o $@ tests/egashot.c ega.c -lz

$(TEST_ATI): tests/atitest.c atiega.c atiega.h | $(OUT)
	$(CC) $(CFLAGS) -I. -o $@ tests/atitest.c atiega.c

# The HGC/MDA and CGA renderers are SDL-free (vout is forward-declared); the
# tests stub the three vout entry points, so no SDL is linked.
$(TEST_HGC): tests/hgctest.c hgc.c hgc.h vout.h font8x8.h | $(OUT)
	$(CC) $(CFLAGS) -I. -o $@ tests/hgctest.c hgc.c

$(TEST_CGA): tests/cgatest.c cga.c cga.h vout.h font8x8.h | $(OUT)
	$(CC) $(CFLAGS) -I. -o $@ tests/cgatest.c cga.c

# String-op segment-fault restart test. Links the core against a flat memory
# bus with its own stubs, like loadall; no bus, chipset, or SDL.
$(TEST_STRFLT): tests/strfault.c cpu286.c cpu286.h idealpc.h bus.h | $(OUT)
	$(CC) $(CFLAGS) -I. -o $@ tests/strfault.c cpu286.c

strfaulttest: $(TEST_STRFLT)
	$(TEST_STRFLT)

# Clean-room EGA option ROM. Built on request (needs nasm), not part of `all`.
# romsum zeroes the 8-bit option-ROM checksum so the BIOS C000 scan accepts it.
$(ROMSUM): tools/romsum.c | $(OUT)
	$(CC) $(CFLAGS) -o $@ tools/romsum.c

# setupdrv drives the in-ROM Setup over a serial pipe for the Setup test.
$(SETUPDRV): tools/setupdrv.c | $(OUT)
	$(CC) $(CFLAGS) -o $@ tools/setupdrv.c

$(FONT2BIN): tools/font2bin.c font8x8.h font8x14.h | $(OUT)
	$(CC) $(CFLAGS) -I. -o $@ tools/font2bin.c

$(FONTBIN): $(FONT2BIN) | $(OUT)
	$(FONT2BIN) 8 $@

$(FONTBIN14): $(FONT2BIN) | $(OUT)
	$(FONT2BIN) 14 $@

$(EGAROM): roms/egawonder.asm $(ROMSUM) $(FONTBIN) $(FONTBIN14) | $(OUT)
	nasm -f bin -I$(OUT)/ -o $@ roms/egawonder.asm
	$(ROMSUM) $@

egarom: $(EGAROM)

# idealpc's own clean-room system BIOS (bios/ideal/). Assembled with jwasm
# (MASM syntax) to a flat 64 KB image mapped at F0000. The build is gated so a
# host without jwasm still builds the emulator and uses the committed .bin:
#   WITH_BIOS unset -> build when jwasm is on PATH, else skip with a notice
#   WITH_BIOS=0     -> always skip (use the committed .bin)
#   WITH_BIOS=1     -> always build (fail clearly if jwasm is missing)
JWASM         ?= jwasm
IDEALBIOS      = bios/ideal/ideal-bios.bin
IDEALBIOS_SRC  = bios/ideal/bios.asm

# The BIOS 8x8 graphics font (CP437 00h-7Fh at F000:FA6E) is generated from the
# vendored public-domain unscii-8 glyph dump into a jwasm include. Built with
# the normal C toolchain, so it is never gated on jwasm.
UNSCII2FNT     = $(OUT)/unscii2fnt
FONTINC        = $(OUT)/font8x8.inc

$(UNSCII2FNT): tools/unscii2fnt.c | $(OUT)
	$(CC) $(CFLAGS) -o $@ $<

$(FONTINC): $(UNSCII2FNT) bios/ideal/unscii-8.hex | $(OUT)
	$(UNSCII2FNT) bios/ideal/unscii-8.hex > $@

ifeq ($(WITH_BIOS),0)
BUILD_BIOS :=
else ifeq ($(WITH_BIOS),1)
BUILD_BIOS := yes
else
BUILD_BIOS := $(shell command -v $(JWASM) >/dev/null 2>&1 && echo yes)
endif

ifeq ($(BUILD_BIOS),yes)
$(IDEALBIOS): $(IDEALBIOS_SRC) $(FONTINC) $(ROMSUM)
	$(JWASM) -bin -I$(OUT) -Fo=$@ $<
	$(ROMSUM) $@
else
$(IDEALBIOS):
	@echo "bios: jwasm not found; using the committed $(IDEALBIOS)"
endif

bios: $(IDEALBIOS)

# Graphics demos: self-contained 512-byte boot sectors that drive the EGA
# Wonder modes through the option ROM. Each is padded to a 1.44 MB floppy image
# so the BIOS can boot it with no operating system. Built on request (needs
# nasm). Run one with: sh tools/run-demo.sh ega_bars (see demos/README.md).
DEMO_NAMES  = ega_bars ega_hires herc_stripes cga_emul
DEMO_IMGS   = $(DEMO_NAMES:%=$(OUT)/%.img)

$(OUT)/%.img: demos/%.asm | $(OUT)
	nasm -f bin -o $@ $<
	truncate -s 1474560 $@

demos: $(DEMO_IMGS)

# SingleStepTests 80286 conformance runner. The vector corpus is third-party and
# NOT in this tree; point CORPUS at a directory of .MOO/.MOO.gz files. Needs zlib
# for the gzipped vectors. Pass extra flags (e.g. -F, -v) in CPUTEST_FLAGS.
CPUTEST       = $(OUT)/cputest
CORPUS       ?= REF/SingleStepTests-80286/v1_real_mode
CPUTEST_FLAGS ?=

conformance: $(CPUTEST)
	@if [ ! -d "$(CORPUS)" ]; then \
	    echo "conformance: corpus not found at $(CORPUS); set CORPUS=<dir>" >&2; \
	    exit 1; \
	fi
	$(CPUTEST) $(CPUTEST_FLAGS) $(CORPUS)

$(CPUTEST): tests/cputest.c tests/moo.c tests/moo.h cpu286.c cpu286.h idealpc.h bus.h | $(OUT)
	$(CC) $(CFLAGS) -I. -o $@ tests/cputest.c tests/moo.c cpu286.c -lz

# Demo hard disk image: a bootable 20 MB FreeDOS C: drive, assembled on the
# host from the demo floppy and the boot blobs in tools/hdd/. No emulator and
# no interactive install step. Needs mtools. The image lands in the gitignored
# disks/ directory next to the floppy it is built from.
DEMO_FLOPPY = disks/demodisk.img
DEMO_HDD    = disks/demohdd.img

demohdd: $(DEMO_HDD)

$(DEMO_HDD): tools/mkhdd.sh tools/hdd/mbr.bin tools/hdd/vbr.bin $(DEMO_FLOPPY)
	sh tools/mkhdd.sh $@ $(DEMO_FLOPPY)

$(BIN): $(SRC) $(HDR) $(VERSION_H) | $(OUT)
	$(CC) $(CFLAGS) $(SDL_CFLAGS) $(VERSION_INC) -o $@ $(SRC) $(LDFLAGS) $(SDL_LIBS) -lm

$(OUT):
	mkdir -p $@

$(VERSION_H): FORCE | $(OUT)
	@printf '#define IDEALPC_VER "idealpc %s"\n' '$(VERSION)' > $@.tmp
	@cmp -s $@.tmp $@ || mv $@.tmp $@
	@rm -f $@.tmp

FORCE:

clean:
	rm -rf $(OUT)

install: $(BIN)
	mkdir -p $(DESTDIR)$(BINDIR)
	install -m 0755 $(BIN) $(DESTDIR)$(BINDIR)/$(PROG)

uninstall:
	rm -f $(DESTDIR)$(BINDIR)/$(PROG)

# Verify version.mk and the git tag agree before cutting a release: the tag
# v$(IDEALPC_VER) exists, sits at HEAD, and the tree is clean.
release-check:
	@v=$(IDEALPC_VER); \
	if ! git rev-parse --verify --quiet "refs/tags/v$$v" >/dev/null; then \
	    echo "release-check: no tag v$$v (version.mk says $$v)" >&2; exit 1; \
	fi; \
	if [ "$$(git rev-parse "v$$v^{commit}")" != "$$(git rev-parse HEAD)" ]; then \
	    echo "release-check: tag v$$v is not at HEAD" >&2; exit 1; \
	fi; \
	if [ -n "$$(git status --porcelain)" ]; then \
	    echo "release-check: working tree is dirty" >&2; exit 1; \
	fi; \
	echo "release-check: v$$v ok"
