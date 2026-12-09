/* i8042.c - AT keyboard controller (8042) */
#include "i8042.h"
#include "idealpc.h"
#include <string.h>

/* meaning of the next byte written to the data port (60h) */
enum {
    KBC_EXP_KBD = 0,    /* a command for the keyboard device */
    KBC_EXP_CMDBYTE,    /* parameter for "write command byte" (60h) */
    KBC_EXP_OUTPORT,    /* parameter for "write output port" (D1h) */
    KBC_EXP_AUXOUT,     /* byte to send to the aux/mouse port (D4h) */
};

/* command byte bits we care about */
#define CB_KBD_IRQ   0x01   /* raise IRQ1 on keyboard output */
#define CB_SYS       0x04   /* system flag mirrored into status */
#define CB_KBD_DIS   0x10   /* keyboard clock disabled */
#define CB_XLAT      0x40   /* translate keyboard scancodes set 2 to set 1 */

/*
 * The AT keyboard sends scan code set 2. When the command byte's translation
 * bit is set (the state the AT BIOS and DOS run in), the 8042 converts each
 * set-2 scancode to the set-1 code the CPU expects through this table, indexed
 * by the set-2 byte. The f0 break prefix is handled separately: it is consumed
 * and the next make code is OR'd with 80h. The upper half is the identity map
 * apart from 83h and 84h. Device replies (ACK, BAT, keyboard ID) are not
 * scancodes and are delivered without translation, so the 83h in the ID is not
 * mistaken for a key. From the AT-to-XT translation table in Andries Brouwer's
 * keyboard scancode reference.
 */
static const uint8_t set2_to_set1[256] = {
    0xff, 0x43, 0x41, 0x3f, 0x3d, 0x3b, 0x3c, 0x58,
    0x64, 0x44, 0x42, 0x40, 0x3e, 0x0f, 0x29, 0x59,
    0x65, 0x38, 0x2a, 0x70, 0x1d, 0x10, 0x02, 0x5a,
    0x66, 0x71, 0x2c, 0x1f, 0x1e, 0x11, 0x03, 0x5b,
    0x67, 0x2e, 0x2d, 0x20, 0x12, 0x05, 0x04, 0x5c,
    0x68, 0x39, 0x2f, 0x21, 0x14, 0x13, 0x06, 0x5d,
    0x69, 0x31, 0x30, 0x23, 0x22, 0x15, 0x07, 0x5e,
    0x6a, 0x72, 0x32, 0x24, 0x16, 0x08, 0x09, 0x5f,
    0x6b, 0x33, 0x25, 0x17, 0x18, 0x0b, 0x0a, 0x60,
    0x6c, 0x34, 0x35, 0x26, 0x27, 0x19, 0x0c, 0x61,
    0x6d, 0x73, 0x28, 0x74, 0x1a, 0x0d, 0x62, 0x6e,
    0x3a, 0x36, 0x1c, 0x1b, 0x75, 0x2b, 0x63, 0x76,
    0x55, 0x56, 0x77, 0x78, 0x79, 0x7a, 0x0e, 0x7b,
    0x7c, 0x4f, 0x7d, 0x4b, 0x47, 0x7e, 0x7f, 0x6f,
    0x52, 0x53, 0x50, 0x4c, 0x4d, 0x48, 0x01, 0x45,
    0x57, 0x4e, 0x51, 0x4a, 0x37, 0x49, 0x46, 0x54,
    0x80, 0x81, 0x82, 0x41, 0x54, 0x85, 0x86, 0x87,
    0x88, 0x89, 0x8a, 0x8b, 0x8c, 0x8d, 0x8e, 0x8f,
    0x90, 0x91, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97,
    0x98, 0x99, 0x9a, 0x9b, 0x9c, 0x9d, 0x9e, 0x9f,
    0xa0, 0xa1, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7,
    0xa8, 0xa9, 0xaa, 0xab, 0xac, 0xad, 0xae, 0xaf,
    0xb0, 0xb1, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7,
    0xb8, 0xb9, 0xba, 0xbb, 0xbc, 0xbd, 0xbe, 0xbf,
    0xc0, 0xc1, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7,
    0xc8, 0xc9, 0xca, 0xcb, 0xcc, 0xcd, 0xce, 0xcf,
    0xd0, 0xd1, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7,
    0xd8, 0xd9, 0xda, 0xdb, 0xdc, 0xdd, 0xde, 0xdf,
    0xe0, 0xe1, 0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7,
    0xe8, 0xe9, 0xea, 0xeb, 0xec, 0xed, 0xee, 0xef,
    0xf0, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7,
    0xf8, 0xf9, 0xfa, 0xfb, 0xfc, 0xfd, 0xfe, 0xff,
};

/*
 * Put a byte in the output buffer for the CPU. aux marks mouse data; irq
 * requests IRQ1, which keyboard traffic raises but controller command replies
 * (self-test and friends) do not.
 */
static void kbc_output(i8042_t *k, struct idealpc *pc, uint8_t val,
    bool aux, bool irq)
{
    k->outbuf = val;
    k->status |= KBC_ST_OBF;
    if (aux)
        k->status |= KBC_ST_AUX;
    else
        k->status &= ~KBC_ST_AUX;

    if (irq && !aux && (k->cmd_byte & CB_KBD_IRQ))
        pic_raise_irq(&pc->pic, 1);
}

/*
 * Schedule a controller reply. A real 8042 sets IBF when the CPU writes a
 * command, works for a moment, then clears IBF and presents the reply. POST
 * polls for exactly that sequence, so the reply is held until the first status
 * read after the write (see kbc_status_read).
 */
static void kbc_schedule(i8042_t *k, uint8_t val, bool sys)
{
    k->pending = val;
    k->pending_sys = sys;
    k->has_pending = true;
}

/*
 * Move the next queued byte into the output buffer, if any and if ready. A
 * device reply is passed through untouched. A scancode is translated set 2 to
 * set 1 when the command byte asks for it: the f0 break prefix is consumed and
 * folds 80h into the next make code, so one host key release still reaches the
 * CPU as a single set-1 break byte. An e0 extended prefix translates to itself.
 */
static void kbc_pump(i8042_t *k, struct idealpc *pc)
{
    while (!(k->status & KBC_ST_OBF) && k->qhead != k->qtail) {
        bool raw = k->queue_raw[k->qhead];
        /*
         * A disabled keyboard (command byte bit 4) stops sending scancodes,
         * but a solicited reply still reaches the host: the reset ACK and BAT
         * code, the keyboard ID. POST disables the keyboard, resets it, and
         * waits for that BAT by interrupt, so the reply must come through.
         */
        if (!raw && (k->cmd_byte & CB_KBD_DIS))
            return;
        uint8_t sc = k->queue[k->qhead];
        k->qhead = (k->qhead + 1) % KBC_QUEUE;

        if (raw || !(k->cmd_byte & CB_XLAT)) {
            kbc_output(k, pc, sc, false, true);
            return;
        }
        if (sc == 0xF0) {           /* break prefix: fold into the next byte */
            k->xlat_break = true;
            continue;
        }
        uint8_t out = set2_to_set1[sc];
        if (k->xlat_break) {
            out |= 0x80;
            k->xlat_break = false;
        }
        kbc_output(k, pc, out, false, true);
        return;
    }
}

static void kbc_enqueue(i8042_t *k, uint8_t sc, bool raw)
{
    int next = (k->qtail + 1) % KBC_QUEUE;
    if (next == k->qhead)
        return;
    k->queue[k->qtail] = sc;
    k->queue_raw[k->qtail] = raw;
    k->qtail = next;
    k->last_sent = sc;              /* the keyboard's most recent transmit */
}

static void a20_apply(i8042_t *k, struct idealpc *pc)
{
    pc->bus.a20_enabled = (k->output_port & 0x02) != 0;
}

static uint8_t kbc_status_read(i8042_t *k, struct idealpc *pc)
{
    uint8_t s = k->status;
    if (k->status & KBC_ST_IBF) {
        /* the controller has now "read" the input: clear IBF and present
         * any reply that was waiting on it */
        k->status &= ~KBC_ST_IBF;
        if (k->has_pending) {
            k->has_pending = false;
            kbc_output(k, pc, k->pending, false, false);
            if (k->pending_sys)
                k->status |= KBC_ST_SYS;
        }
    }
    return s;
}

static uint8_t kbc_read(struct idealpc *pc, uint16_t port)
{
    i8042_t *k = &pc->kbc;

    if (port == 0x64)
        return kbc_status_read(k, pc);

    /* 0x60: read the output buffer */
    uint8_t v = k->outbuf;
    k->status &= ~(KBC_ST_OBF | KBC_ST_AUX);
    kbc_pump(k, pc);                /* deliver the next queued byte, if any */
    return v;
}

static void kbc_command(i8042_t *k, struct idealpc *pc, uint8_t cmd)
{
    switch (cmd) {
    case 0x20:  /* read command byte */
        kbc_schedule(k, k->cmd_byte, false);
        break;
    case 0x60:  /* write command byte (parameter follows at 60h) */
        k->expect = KBC_EXP_CMDBYTE;
        break;
    case 0xAA:  /* controller self-test: 0x55 pass, also sets system flag */
        kbc_schedule(k, 0x55, true);
        break;
    case 0xAB:  /* keyboard interface test: 0 = no error */
        kbc_schedule(k, 0x00, false);
        break;
    case 0xAD:  /* disable keyboard */
        k->cmd_byte |= CB_KBD_DIS;
        break;
    case 0xAE:  /* enable keyboard */
        k->cmd_byte &= ~CB_KBD_DIS;
        kbc_pump(k, pc);
        break;
    case 0xA1:  /* AMI keyboard controller: read firmware revision */
        /*
         * AMIBIOS queries this to identify an AMIKEY controller and appends
         * the byte to its sign-on string. A standard 8042 does not implement
         * it, but POST then waits for a reply that never comes, so a benign
         * revision byte is returned to keep POST moving.
         */
        kbc_schedule(k, 0x00, false);
        break;
    case 0xC0:  /* read input port (P1) */
        kbc_schedule(k, k->input_port, false);
        break;
    case 0xD0:  /* read output port (P2) */
        kbc_schedule(k, k->output_port, false);
        break;
    case 0xD1:  /* write output port (parameter follows at 60h) */
        k->expect = KBC_EXP_OUTPORT;
        break;
    case 0xD4:  /* write to aux device (parameter follows) */
        k->expect = KBC_EXP_AUXOUT;
        break;
    case 0xE0:  /* read test inputs */
        kbc_schedule(k, 0x00, false);
        break;
    default:
        if (cmd >= 0xF0) {
            /* pulse output lines; bit 0 low pulses CPU reset (command FEh) */
            if (!(cmd & 0x01))
                k->reset_requested = true;
        }
        break;
    }
}

/*
 * A byte written to the keyboard device. The keyboard's replies (ACK, BAT
 * result, ID, echo) are serial traffic from the device, so they go through the
 * same output FIFO as scancodes and raise IRQ1 when the command byte enables
 * it. Routing the ACK through the poll-only controller-reply path instead
 * would leave OBF set with no interrupt: a guest that drives the keyboard by
 * IRQ (DOS does) then stops reading, the FIFO never drains, and later scancodes
 * never arrive.
 *
 * Set-LEDs (EDh), set-typematic (F3h), and set-scan-set (F0h) are two-byte
 * commands: the controller ACKs the command, then the next byte to 60h is the
 * command's parameter, consumed as data and ACKed, not decoded as a new
 * command. Echo (EEh) replies EEh rather than ACK, and resend (FEh) repeats the
 * last byte the keyboard transmitted.
 */
static void kbc_to_keyboard(i8042_t *k, struct idealpc *pc, uint8_t val)
{
    if (k->kbd_cmd) {
        /* this byte is the parameter of the preceding two-byte command */
        uint8_t cmd = k->kbd_cmd;
        k->kbd_cmd = 0;
        switch (cmd) {
        case 0xED:  /* set/reset LEDs: bits 2-0 are Caps, Num, Scroll */
            k->kbd_leds = val & 0x07;
            break;
        case 0xF3:  /* typematic rate and delay */
            k->kbd_rate = val & 0x7F;
            break;
        case 0xF0:  /* set scan code set, or 0 = report the current one */
            if (val == 0) {
                kbc_enqueue(k, 0xFA, true);
                kbc_enqueue(k, k->kbd_scanset, true);
                kbc_pump(k, pc);
                return;
            }
            k->kbd_scanset = val;
            break;
        }
        kbc_enqueue(k, 0xFA, true);
        kbc_pump(k, pc);
        return;
    }

    switch (val) {
    case 0xFF:  /* reset: ACK, then the BAT (self-test passed) byte */
        kbc_enqueue(k, 0xFA, true);
        kbc_enqueue(k, 0xAA, true);
        break;
    case 0xF2:  /* read keyboard ID: ACK, then two ID bytes */
        kbc_enqueue(k, 0xFA, true);
        kbc_enqueue(k, 0xAB, true);
        kbc_enqueue(k, 0x83, true);
        break;
    case 0xEE:  /* echo: the keyboard replies EEh, not ACK */
        kbc_enqueue(k, 0xEE, true);
        break;
    case 0xFE:  /* resend: repeat the last byte the keyboard sent */
        kbc_enqueue(k, k->last_sent, true);
        break;
    case 0xED:  /* set LEDs: ACK now, the LED byte follows */
    case 0xF3:  /* set typematic: ACK now, the rate byte follows */
    case 0xF0:  /* set scan code set: ACK now, the set byte follows */
        k->kbd_cmd = val;
        kbc_enqueue(k, 0xFA, true);
        break;
    default:    /* F4 enable, F5 disable, F6 set-default, and the rest: ACK */
        kbc_enqueue(k, 0xFA, true);
        break;
    }
    kbc_pump(k, pc);
}

static void kbc_write(struct idealpc *pc, uint16_t port, uint8_t val)
{
    i8042_t *k = &pc->kbc;

    /* every write to the controller sets IBF until it is serviced */
    k->status |= KBC_ST_IBF;

    if (port == 0x64) {
        k->status |= KBC_ST_CMD;
        kbc_command(k, pc, val);
        return;
    }

    /* 0x60 data write */
    k->status &= ~KBC_ST_CMD;
    int exp = k->expect;
    k->expect = KBC_EXP_KBD;
    switch (exp) {
    case KBC_EXP_CMDBYTE:
        k->cmd_byte = val;
        /* The command byte's system flag (bit 2) is the controller's SYS flag,
         * and the status register mirrors it. The BIOS writes it set after a
         * passing POST and reads it back through the status port, so reflect it
         * rather than leaving the self-test as the only thing that sets SYS. */
        if (val & CB_SYS)
            k->status |= KBC_ST_SYS;
        else
            k->status &= ~KBC_ST_SYS;
        break;
    case KBC_EXP_OUTPORT:
        k->output_port = val;
        a20_apply(k, pc);
        if (!(val & 0x01))
            k->reset_requested = true;
        break;
    case KBC_EXP_AUXOUT:
        /* no mouse yet: the aux device acknowledges */
        kbc_output(k, pc, 0xFA, true, false);
        break;
    default:
        kbc_to_keyboard(k, pc, val);
        break;
    }
}

void i8042_init(i8042_t *k, struct idealpc *pc)
{
    i8042_reset(k, pc);
    bus_register_io(&pc->bus, 0x60, 1, kbc_read, kbc_write);
    bus_register_io(&pc->bus, 0x64, 1, kbc_read, kbc_write);
}

void i8042_reset(i8042_t *k, struct idealpc *pc)
{
    memset(k, 0, sizeof(*k));
    /*
     * Buffers empty, but the keyboard-inhibit status bit (bit 4) reads 1 to
     * mean the keyboard is not inhibited. The AT keylock switch drives this
     * bit, and AMI POST (code 84) reads status 64h bit 4 directly: if it is
     * clear POST flags a keyboard error (bp bit 12) and ends in a beep and
     * soft reset. There is no keylock switch modeled, so report unlocked.
     */
    k->status = KBC_ST_INH;
    k->cmd_byte = CB_KBD_IRQ;       /* keyboard IRQ enabled */
    k->output_port = 0x01;          /* reset line high, A20 disabled at power-on */
    /*
     * Input port P1, read by POST with controller command C0h. On the AT this
     * carries configuration jumpers and switches:
     *   bit 7  keyboard lock switch, 1 = unlocked
     *   bit 6  primary display, 1 = monochrome (matches the Hercules card)
     *   bit 5  manufacturing jumper, 1 = normal operation
     *   bit 4  base RAM size jumper
     * AMI POST stores this byte at 0040:0012 and later tests bit 5: if it is
     * clear the BIOS takes a manufacturing-test path that soft-resets forever,
     * so the jumper bit must be set. The keyboard-lock sense the BIOS acts on
     * is status bit 4 (KBC_ST_INH), not an input-port bit. Report everything
     * set: unlocked, mono display, manufacturing jumper open.
     */
    k->input_port = 0xFF;
    k->expect = KBC_EXP_KBD;
    k->kbd_scanset = 2;             /* AT keyboard powers up in scan code set 2 */
    a20_apply(k, pc);
}

void i8042_key(i8042_t *k, struct idealpc *pc, uint8_t scancode)
{
    kbc_enqueue(k, scancode, false);
    kbc_pump(k, pc);
}
