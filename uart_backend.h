/* uart_backend.h - host sink/source behind a UART (file, pipe, tty, ...) */
#ifndef UART_BACKEND_H
#define UART_BACKEND_H

#include <stdint.h>
#include <stdbool.h>

/*
 * A serial backend is whatever a COM port talks to on the host side: nothing
 * (null), a capture file, a named pipe, or a real serial device. The UART owns
 * a single backend pointer and reaches the host only through this interface, so
 * the UART core stays host-independent and unit-testable.
 *
 * The line bits below are the RS-232 control and status signals as the UART
 * sees them. Inputs (CTS/DSR/RI/DCD) come back from poll_status; outputs
 * (DTR/RTS/BREAK) are handed down through set_control. A backend that has no
 * real lines (file) reports a fixed ready state and ignores the outputs.
 */

/* host -> UART input lines, returned by poll_status() */
#define UART_IN_CTS  0x01
#define UART_IN_DSR  0x02
#define UART_IN_RI   0x04
#define UART_IN_DCD  0x08

/* UART -> host output lines, passed to set_control() */
#define UART_OUT_DTR   0x01
#define UART_OUT_RTS   0x02
#define UART_OUT_BREAK 0x04

typedef struct uart_backend uart_backend_t;

struct uart_backend {
    const char *name;

    /* Push one transmitted byte toward the host sink. Returns false when the
     * sink cannot take it right now, so the caller can apply back-pressure. */
    bool (*tx)(uart_backend_t *b, uint8_t byte);

    /* Pull one received byte from the host source. Returns false when none is
     * waiting. */
    bool (*rx)(uart_backend_t *b, uint8_t *byte);

    /* Assert the output control lines (a mask of UART_OUT_*). */
    void (*set_control)(uart_backend_t *b, uint8_t out);

    /* Read the input status lines (a mask of UART_IN_*). */
    uint8_t (*poll_status)(uart_backend_t *b);

    /* Apply the programmed line parameters. Backends that cannot honour them
     * (file, pipe) ignore it; a real device reprograms its termios. */
    void (*set_format)(uart_backend_t *b, uint32_t baud, int bits, int parity,
        int stop);

    /* Release any host resources. Called by uart_backend_free. */
    void (*close)(uart_backend_t *b);

    void *priv;
};

/*
 * Open the null backend: transmit is discarded, nothing is ever received, and
 * the status lines read as a fixed ready state (CTS and DSR asserted). This is
 * the behaviour of an unconfigured port. Returns NULL only on allocation
 * failure.
 */
uart_backend_t *uart_null_open(void);

/*
 * Open the file backend. Transmitted bytes are appended to tx_path. If rx_path
 * is non-NULL it is read for bytes to deliver to the guest, once through. Either
 * path may be NULL for a one-way channel. The status lines read ready, as for
 * the null backend. Returns NULL if a requested file cannot be opened.
 */
uart_backend_t *uart_file_open(const char *tx_path, const char *rx_path);

/*
 * Open the loopback backend: whatever is transmitted is queued back for
 * receive. Useful for testing a port without the guest setting the MCR loop
 * bit. The status lines read ready. Returns NULL only on allocation failure.
 */
uart_backend_t *uart_loop_open(void);

/*
 * Open the pipe backend: a bidirectional link over a pair of named FIFOs,
 * "<path>.in" and "<path>.out". By default (swap false, the "server" role) the
 * emulator reads "<path>.in" and writes "<path>.out". With swap true (the
 * "client" role) the two are exchanged: it reads "<path>.out" and writes
 * "<path>.in". Two emulators pointed at the same path, one server and one
 * client, therefore cross over directly with no external bridge, and the roles
 * line up with 86Box's serial Named Pipe server/client. Both FIFOs are created
 * if absent and opened non-blocking. With lines false the status inputs read a
 * fixed ready state. With lines true a second FIFO pair, "<path>.ctl.in" and
 * "<path>.ctl.out", carries the RS-232 control lines out of band so the data
 * stream stays clean: the guest's DTR/RTS are sent to the peer, and the peer's
 * DTR/RTS are crossed over to the guest's DSR+DCD and CTS as a null-modem cable
 * would wire them (so Interlnk and LapLink serial, which use the handshake
 * lines, work between two instances). Returns NULL if a FIFO cannot be created
 * or opened.
 */
uart_backend_t *uart_pipe_open(const char *path, bool swap, bool lines);

/*
 * Open the tcp backend: a raw bidirectional byte stream over a TCP socket, for
 * a serial null-modem across the network. With server true it listens on
 * host:port (host NULL or empty binds localhost) and accepts one peer; with
 * server false it connects to host:port (host NULL or empty is localhost).
 * Either side may start first: the connect or accept is finished lazily on the
 * first poll once the peer appears. Data only; the status lines read ready.
 * This interoperates with another idealpc tcp backend and with DOSBox-X's
 * nullmodem in its transparent (no line-state escaping) mode. Returns NULL if
 * the socket cannot be created, bound, or the address does not resolve.
 */
uart_backend_t *uart_tcp_open(const char *host, const char *port, bool server);

/*
 * Open the tty backend: a real host serial device at path (which must be a
 * character tty). Transmit and receive pass through; the DTR/RTS/BREAK outputs
 * and the CTS/DSR/RI/DCD inputs are the device's real lines, through the termios
 * ioctls. baud is the initial line rate (0 selects a default); the guest can
 * reprogram it. The device's prior termios is restored on close. Returns NULL
 * if the device cannot be opened or is not a tty.
 */
uart_backend_t *uart_tty_open(const char *path, uint32_t baud);

/* Close a backend and free it. Safe on NULL. */
void uart_backend_free(uart_backend_t *b);

#endif /* UART_BACKEND_H */
