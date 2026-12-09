/* uarttest.c - unit checks for the UART core and its host backend interface */

/*
 * The UART reaches the host only through uart_backend_t, so these checks drive
 * the eight registers through the registered I/O handlers (captured from a
 * bus_register_io stub) against a mock backend: transmitted bytes reach the
 * backend, received bytes come back through RBR, the modem control lines
 * (DTR/RTS/BREAK) are pushed out, a change on the input status lines latches
 * the MSR delta bits and raises the modem-status interrupt, and the baud and
 * frame format are handed down. A final pair of checks round-trips real bytes
 * through the file backend.
 */
#include "idealpc.h"
#include "uart.h"
#include "uart_backend.h"

#include <stdio.h>
#include <stdlib.h>

static int failures;

static void check(int cond, const char *msg)
{
    printf("%s: %s\n", cond ? "ok" : "FAIL", msg);
    if (!cond)
        failures++;
}

/****************************************************************
 * stubs: the UART links against the PIC and the bus
 ****************************************************************/

static idealpc_t pc;
static io_read_fn g_read;
static io_write_fn g_write;
static int g_irq[16];

void pic_raise(idealpc_t *p, int irq) { (void)p; g_irq[irq] = 1; }
void pic_lower(idealpc_t *p, int irq) { (void)p; g_irq[irq] = 0; }

void bus_register_io(bus_t *bus, uint16_t base, uint16_t count,
    io_read_fn read, io_write_fn write)
{
    (void)bus;
    (void)base;
    (void)count;
    g_read = read;
    g_write = write;
}

#define COM1 0x3F8

static uint8_t rd(int reg) { return g_read(&pc, COM1 + reg); }
static void wr(int reg, uint8_t val) { g_write(&pc, COM1 + reg, val); }

/*
 * Advance the emulated clock by one character time (6250 cycles at the default
 * 9600 baud, 8N1 on the 6 MHz clock) and clock the UART, so one staged receive
 * byte moves into the single holding register. A real guest reads the holding
 * register between bytes through the receive interrupt; the checks do the same,
 * clocking one byte, reading it, then clocking the next.
 */
static uint64_t g_cyc = 100000;
static void clk(void) { uart_tick(&pc.com[0], &pc, g_cyc); g_cyc += 6250; }

/****************************************************************
 * a mock backend that records everything
 ****************************************************************/

typedef struct mock {
    uint8_t tx[64]; int tx_n;
    bool tx_full;           /* when set, tx refuses the byte (sink full) */
    uint8_t rx[64]; int rx_head, rx_n;
    uint8_t status;         /* UART_IN_* returned by poll_status */
    uint8_t last_control; int control_calls;
    uint32_t baud; int bits, parity, stop; int format_calls;
} mock_t;

static bool mock_tx(uart_backend_t *b, uint8_t byte)
{
    mock_t *m = b->priv;
    if (m->tx_full)
        return false;       /* back-pressure: the byte is not accepted */
    if (m->tx_n < 64)
        m->tx[m->tx_n++] = byte;
    return true;
}

static bool mock_rx(uart_backend_t *b, uint8_t *byte)
{
    mock_t *m = b->priv;
    if (m->rx_n == 0)
        return false;
    *byte = m->rx[m->rx_head];
    m->rx_head = (m->rx_head + 1) % 64;
    m->rx_n--;
    return true;
}

static void mock_control(uart_backend_t *b, uint8_t out)
{
    mock_t *m = b->priv;
    m->last_control = out;
    m->control_calls++;
}

static uint8_t mock_status(uart_backend_t *b)
{
    mock_t *m = b->priv;
    return m->status;
}

static void mock_format(uart_backend_t *b, uint32_t baud, int bits,
    int parity, int stop)
{
    mock_t *m = b->priv;
    m->baud = baud;
    m->bits = bits;
    m->parity = parity;
    m->stop = stop;
    m->format_calls++;
}

static void mock_push_rx(mock_t *m, uint8_t byte)
{
    int tail = (m->rx_head + m->rx_n) % 64;
    m->rx[tail] = byte;
    m->rx_n++;
}

/* register bits used by the checks */
#define IER_RDA  0x01
#define IER_MSI  0x08
#define MCR_DTR  0x01
#define MCR_RTS  0x02
#define MCR_OUT2 0x08
#define LSR_DR   0x01

int main(void)
{
    uart_init(&pc.com[0], &pc, COM1, 4);
    check(g_read && g_write, "uart_init registers I/O handlers");

    mock_t mock = {0};
    mock.status = UART_IN_CTS | UART_IN_DSR;
    uart_backend_t be = {
        .name = "mock",
        .tx = mock_tx,
        .rx = mock_rx,
        .set_control = mock_control,
        .poll_status = mock_status,
        .set_format = mock_format,
        .priv = &mock,
    };
    uart_set_backend(&pc.com[0], &be);

    /* attaching seeds the MSR line levels (CTS + DSR) without an interrupt */
    check((rd(6) & 0xF0) == 0x30, "attach seeds CTS and DSR into the MSR");
    check(g_irq[4] == 0, "attach raises no interrupt");

    /* transmit reaches the backend */
    wr(0, 'A');
    wr(0, 'Z');
    check(mock.tx_n == 2 && mock.tx[0] == 'A' && mock.tx[1] == 'Z',
        "transmitted bytes reach the backend");

    /* enable OUT2 so interrupts can reach the PIC, and the receive interrupt */
    wr(4, MCR_OUT2);
    wr(1, IER_RDA);

    /* a received byte is staged on the next poll, then clocked into the holding
     * register at the line rate, where it sets DR and raises the RDA IRQ */
    mock_push_rx(&mock, 'q');
    uart_poll(&pc.com[0], &pc);
    clk();
    check(rd(5) & LSR_DR, "a clocked-in receive byte sets DR");
    check(g_irq[4] == 1, "received data raises the IRQ");
    check(rd(0) == 'q', "RBR returns the received byte");
    check(g_irq[4] == 0, "reading RBR clears the receive IRQ");

    /* overrun: a second byte clocks in before the first is read, so the old
     * byte is lost and the overrun-error bit (LSR bit 1) sets */
    mock_push_rx(&mock, '1');
    mock_push_rx(&mock, '2');
    uart_poll(&pc.com[0], &pc);
    clk();                              /* '1' clocks into the holding register */
    clk();                              /* '2' clocks in before '1' was read */
    uint8_t ovr = rd(5);
    check(ovr & 0x02, "overrun error set when a byte clocks in unread");
    check(ovr & LSR_DR, "data-ready still set after an overrun");
    check(rd(0) == '2', "the holding register keeps the newest byte");
    check(!(rd(5) & 0x02), "reading LSR clears the overrun-error bit");

    /* modem-status interrupt: enable MSI only, then change an input line */
    wr(1, IER_MSI);
    mock.status = UART_IN_CTS | UART_IN_DSR | UART_IN_DCD;
    uart_poll(&pc.com[0], &pc);
    check(g_irq[4] == 1, "a modem-status change raises the IRQ");
    uint8_t msr = rd(6);
    check(msr & 0x08, "MSR delta DDCD latched for the DCD change");
    check(msr & 0x80, "MSR shows DCD asserted");
    check(g_irq[4] == 0, "reading the MSR clears the modem-status IRQ");

    /* trailing-edge-of-RI delta when RI falls */
    mock.status = UART_IN_CTS | UART_IN_DSR | UART_IN_DCD | UART_IN_RI;
    uart_poll(&pc.com[0], &pc);
    (void)rd(6);                        /* clear the deltas from RI rising */
    mock.status = UART_IN_CTS | UART_IN_DSR | UART_IN_DCD;   /* RI falls */
    uart_poll(&pc.com[0], &pc);
    check(rd(6) & 0x04, "TERI latched when RI falls");

    /* control lines: DTR + RTS reach the backend; the LCR break adds BREAK */
    mock.control_calls = 0;
    wr(4, MCR_DTR | MCR_RTS | MCR_OUT2);
    check(mock.last_control == (UART_OUT_DTR | UART_OUT_RTS),
        "MCR DTR and RTS reach the backend");
    wr(3, 0x40);                        /* LCR set-break, DLAB clear */
    check(mock.last_control == (UART_OUT_DTR | UART_OUT_RTS | UART_OUT_BREAK),
        "LCR break reaches the backend");

    /* format: 4800 baud (divisor 24), 8 data bits, no parity, 1 stop */
    mock.format_calls = 0;
    wr(3, 0x83);                        /* DLAB + 8N1 */
    wr(0, 24);                          /* DLL */
    wr(1, 0);                           /* DLM -> divisor 24 */
    wr(3, 0x03);                        /* clear DLAB, keep 8N1 */
    check(mock.baud == 4800, "divisor 24 decodes to 4800 baud");
    check(mock.bits == 8 && mock.parity == 0 && mock.stop == 1,
        "format is 8 data bits, no parity, 1 stop");

    /* transmit back-pressure: a backend that refuses the byte holds it and
     * marks the transmitter busy (THRE clear); uart_poll retries once the
     * sink drains, rather than silently dropping the byte */
    {
        uart_init(&pc.com[0], &pc, COM1, 4);
        mock_t bp = {0};
        bp.tx_full = true;
        uart_backend_t bpbe = {
            .name = "bp", .tx = mock_tx, .priv = &bp,
        };
        uart_set_backend(&pc.com[0], &bpbe);
        wr(4, MCR_OUT2);
        wr(0, 'X');                     /* refused: held, not sent */
        check(!(rd(5) & 0x20), "refused transmit clears THRE (back-pressure)");
        check(bp.tx_n == 0, "the refused byte is held, not dropped");
        bp.tx_full = false;             /* sink drains */
        uart_poll(&pc.com[0], &pc);
        check(rd(5) & 0x20, "THRE is restored once the backend accepts");
        check(bp.tx_n == 1 && bp.tx[0] == 'X',
            "the held byte reaches the backend on retry");
    }

    uart_init(&pc.com[0], &pc, COM1, 4);
    uart_set_backend(&pc.com[0], &be);

    /* loopback bypasses the backend: a transmitted byte returns to the RX */
    int tx_before = mock.tx_n;
    wr(4, 0x10 | MCR_OUT2);             /* MCR loopback + OUT2 */
    wr(0, 0x5A);
    check(mock.tx_n == tx_before, "loopback does not transmit to the backend");
    clk();                              /* clock the looped-back byte into RBR */
    check(rd(0) == 0x5A, "loopback returns the transmitted byte to the RX");

    /* loopback backend: transmitted bytes come back on the next poll */
    uart_init(&pc.com[0], &pc, COM1, 4);
    uart_backend_t *lb = uart_loop_open();
    check(lb != NULL, "loop backend opens");
    uart_set_backend(&pc.com[0], lb);
    wr(4, MCR_OUT2);
    wr(0, 'L');
    wr(0, 'P');
    uart_poll(&pc.com[0], &pc);         /* drain the loop backend into staging */
    clk();
    check(rd(0) == 'L', "loop backend returns the first transmitted byte");
    clk();
    check(rd(0) == 'P', "loop backend returns the second transmitted byte");
    uart_backend_free(lb);

    /* file backend: write an RX file, round-trip bytes through the UART */
    const char *rx_path = "uarttest_rx.tmp";
    const char *tx_path = "uarttest_tx.tmp";
    FILE *f = fopen(rx_path, "wb");
    check(f != NULL, "can create the RX input file");
    if (f) {
        fputc('H', f);
        fputc('i', f);
        fclose(f);
    }

    uart_init(&pc.com[0], &pc, COM1, 4);
    uart_backend_t *fb = uart_file_open(tx_path, rx_path);
    check(fb != NULL, "file backend opens");
    uart_set_backend(&pc.com[0], fb);
    wr(4, MCR_OUT2);
    wr(1, IER_RDA);

    uart_poll(&pc.com[0], &pc);         /* drain the file into staging */
    clk();
    check(rd(0) == 'H', "file backend delivers the first RX byte");
    clk();
    check(rd(0) == 'i', "file backend delivers the second RX byte");

    wr(0, 'O');
    wr(0, 'K');
    uart_backend_free(fb);              /* flush and close the TX file */

    f = fopen(tx_path, "rb");
    int c0 = f ? fgetc(f) : -1;
    int c1 = f ? fgetc(f) : -1;
    if (f)
        fclose(f);
    check(c0 == 'O' && c1 == 'K', "file backend captured the transmitted bytes");

    remove(rx_path);
    remove(tx_path);

    if (failures) {
        printf("\n%d check(s) FAILED\n", failures);
        return 1;
    }
    printf("\nall UART checks passed\n");
    return 0;
}
