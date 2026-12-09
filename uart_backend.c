/* uart_backend.c - null, file, loopback, pipe, and tty serial backends */
#include "uart_backend.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <fcntl.h>
#include <unistd.h>
#include <termios.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <netdb.h>
#include <poll.h>
#include <errno.h>

/* The ready status every lineless backend reports: CTS and DSR asserted, so a
 * guest that waits on them before transmitting proceeds. */
#define READY_LINES (UART_IN_CTS | UART_IN_DSR)

/****************************************************************
 * null backend: a sink that drops transmit and never receives
 ****************************************************************/

static bool null_tx(uart_backend_t *b, uint8_t byte)
{
    (void)b;
    (void)byte;
    return true;        /* accepted and discarded */
}

static bool null_rx(uart_backend_t *b, uint8_t *byte)
{
    (void)b;
    (void)byte;
    return false;
}

static uint8_t null_status(uart_backend_t *b)
{
    (void)b;
    return READY_LINES;
}

uart_backend_t *uart_null_open(void)
{
    uart_backend_t *b = calloc(1, sizeof(*b));
    if (!b)
        return NULL;
    b->name = "null";
    b->tx = null_tx;
    b->rx = null_rx;
    b->poll_status = null_status;
    return b;
}

/****************************************************************
 * file backend: append transmit to a file, read receive from a file
 ****************************************************************/

typedef struct file_priv {
    FILE *tx_fp;
    FILE *rx_fp;
} file_priv_t;

static bool file_tx(uart_backend_t *b, uint8_t byte)
{
    file_priv_t *p = b->priv;
    if (!p->tx_fp)
        return true;    /* no sink configured: drop, but do not stall */
    if (fputc(byte, p->tx_fp) == EOF)
        return false;
    fflush(p->tx_fp);   /* flush so a watcher sees each byte as it is sent */
    return true;
}

static bool file_rx(uart_backend_t *b, uint8_t *byte)
{
    file_priv_t *p = b->priv;
    if (!p->rx_fp)
        return false;
    int c = fgetc(p->rx_fp);
    if (c == EOF)
        return false;
    *byte = (uint8_t)c;
    return true;
}

static uint8_t file_status(uart_backend_t *b)
{
    (void)b;
    return READY_LINES;
}

static void file_close(uart_backend_t *b)
{
    file_priv_t *p = b->priv;
    if (!p)
        return;
    if (p->tx_fp)
        fclose(p->tx_fp);
    if (p->rx_fp)
        fclose(p->rx_fp);
    free(p);
    b->priv = NULL;
}

uart_backend_t *uart_file_open(const char *tx_path, const char *rx_path)
{
    uart_backend_t *b = calloc(1, sizeof(*b));
    file_priv_t *p = calloc(1, sizeof(*p));
    if (!b || !p) {
        free(b);
        free(p);
        return NULL;
    }

    if (tx_path) {
        p->tx_fp = fopen(tx_path, "ab");
        if (!p->tx_fp) {
            free(b);
            free(p);
            return NULL;
        }
    }
    if (rx_path) {
        p->rx_fp = fopen(rx_path, "rb");
        if (!p->rx_fp) {
            if (p->tx_fp)
                fclose(p->tx_fp);
            free(b);
            free(p);
            return NULL;
        }
    }

    b->name = "file";
    b->tx = file_tx;
    b->rx = file_rx;
    b->poll_status = file_status;
    b->close = file_close;
    b->priv = p;
    return b;
}

/****************************************************************
 * loopback backend: transmit is queued straight back for receive
 ****************************************************************/

#define LOOP_SIZE 256

typedef struct loop_priv {
    uint8_t buf[LOOP_SIZE];
    int head;
    int count;
} loop_priv_t;

static bool loop_tx(uart_backend_t *b, uint8_t byte)
{
    loop_priv_t *p = b->priv;
    if (p->count >= LOOP_SIZE)
        return false;           /* queue full: back-pressure */
    p->buf[(p->head + p->count) % LOOP_SIZE] = byte;
    p->count++;
    return true;
}

static bool loop_rx(uart_backend_t *b, uint8_t *byte)
{
    loop_priv_t *p = b->priv;
    if (p->count == 0)
        return false;
    *byte = p->buf[p->head];
    p->head = (p->head + 1) % LOOP_SIZE;
    p->count--;
    return true;
}

static uint8_t loop_status(uart_backend_t *b)
{
    (void)b;
    return READY_LINES;
}

static void loop_close(uart_backend_t *b)
{
    free(b->priv);
    b->priv = NULL;
}

uart_backend_t *uart_loop_open(void)
{
    uart_backend_t *b = calloc(1, sizeof(*b));
    loop_priv_t *p = calloc(1, sizeof(*p));
    if (!b || !p) {
        free(b);
        free(p);
        return NULL;
    }
    b->name = "loop";
    b->tx = loop_tx;
    b->rx = loop_rx;
    b->poll_status = loop_status;
    b->close = loop_close;
    b->priv = p;
    return b;
}

/****************************************************************
 * pipe backend: a bidirectional link over a pair of named FIFOs
 ****************************************************************/

typedef struct pipe_priv {
    int tx_fd;              /* emulator writes here (data)     */
    int rx_fd;              /* emulator reads here  (data)     */
    int ctl_tx_fd;          /* line-state sidecar out, or -1   */
    int ctl_rx_fd;          /* line-state sidecar in, or -1    */
    uint8_t peer_lines;     /* last line byte the peer sent (UART_OUT_* bits) */
} pipe_priv_t;

static bool pipe_tx(uart_backend_t *b, uint8_t byte)
{
    pipe_priv_t *p = b->priv;
    return write(p->tx_fd, &byte, 1) == 1;
}

static bool pipe_rx(uart_backend_t *b, uint8_t *byte)
{
    pipe_priv_t *p = b->priv;
    return read(p->rx_fd, byte, 1) == 1;
}

/*
 * With the sidecar enabled, send the guest's output lines (DTR/RTS/BREAK) to
 * the peer as a one-byte snapshot on the control FIFO, out of band so the data
 * stream stays clean. Without it, the port has no real control lines.
 */
static void pipe_control(uart_backend_t *b, uint8_t out)
{
    pipe_priv_t *p = b->priv;
    if (p->ctl_tx_fd < 0)
        return;
    uint8_t byte = out & (UART_OUT_DTR | UART_OUT_RTS | UART_OUT_BREAK);
    if (write(p->ctl_tx_fd, &byte, 1) < 0)
        return;                             /* best effort, FIFO-buffered */
}

static uint8_t pipe_status(uart_backend_t *b)
{
    pipe_priv_t *p = b->priv;
    if (p->ctl_rx_fd < 0)
        return READY_LINES;             /* data-only: fixed ready */

    /* Drain the sidecar and keep the latest peer line state, then cross it over
     * as a null-modem cable would: the peer's DTR drives our DSR and DCD, its
     * RTS drives our CTS. RI is not wired on a null-modem. */
    uint8_t byte;
    while (read(p->ctl_rx_fd, &byte, 1) == 1)
        p->peer_lines = byte;

    uint8_t in = 0;
    if (p->peer_lines & UART_OUT_RTS)
        in |= UART_IN_CTS;
    if (p->peer_lines & UART_OUT_DTR)
        in |= UART_IN_DSR | UART_IN_DCD;
    return in;
}

static void pipe_close(uart_backend_t *b)
{
    pipe_priv_t *p = b->priv;
    if (!p)
        return;
    if (p->tx_fd >= 0)
        close(p->tx_fd);
    if (p->rx_fd >= 0)
        close(p->rx_fd);
    if (p->ctl_tx_fd >= 0)
        close(p->ctl_tx_fd);
    if (p->ctl_rx_fd >= 0)
        close(p->ctl_rx_fd);
    free(p);
    b->priv = NULL;
}

/* Create the FIFO if absent (an existing one is fine) and open it O_RDWR so the
 * open never blocks and the handle survives the peer detaching. */
static int pipe_fifo_open(const char *path)
{
    if (mkfifo(path, 0600) != 0 && errno != EEXIST)
        return -1;
    return open(path, O_RDWR | O_NONBLOCK);
}

uart_backend_t *uart_pipe_open(const char *path, bool swap, bool lines)
{
    char in[4096], out[4096], cin[4096], cout[4096];
    if (snprintf(in, sizeof(in), "%s.in", path) >= (int)sizeof(in) ||
        snprintf(out, sizeof(out), "%s.out", path) >= (int)sizeof(out) ||
        snprintf(cin, sizeof(cin), "%s.ctl.in", path) >= (int)sizeof(cin) ||
        snprintf(cout, sizeof(cout), "%s.ctl.out", path) >= (int)sizeof(cout))
        return NULL;            /* path too long */

    /* Default (server): read .in, write .out. Swapped (client): read .out,
     * write .in, so two emulators share one path and cross over directly. The
     * control FIFOs follow the same role so the line-state crosses over too. */
    int rx = pipe_fifo_open(swap ? out : in);
    int tx = pipe_fifo_open(swap ? in : out);
    int crx = -1, ctx = -1;
    if (lines) {
        crx = pipe_fifo_open(swap ? cout : cin);
        ctx = pipe_fifo_open(swap ? cin : cout);
    }
    if (rx < 0 || tx < 0 || (lines && (crx < 0 || ctx < 0))) {
        if (rx >= 0) close(rx);
        if (tx >= 0) close(tx);
        if (crx >= 0) close(crx);
        if (ctx >= 0) close(ctx);
        return NULL;
    }

    uart_backend_t *b = calloc(1, sizeof(*b));
    pipe_priv_t *p = calloc(1, sizeof(*p));
    if (!b || !p) {
        close(rx);
        close(tx);
        if (crx >= 0) close(crx);
        if (ctx >= 0) close(ctx);
        free(b);
        free(p);
        return NULL;
    }
    p->rx_fd = rx;
    p->tx_fd = tx;
    p->ctl_rx_fd = crx;
    p->ctl_tx_fd = ctx;

    b->name = "pipe";
    b->tx = pipe_tx;
    b->rx = pipe_rx;
    b->poll_status = pipe_status;
    if (lines)
        b->set_control = pipe_control;
    b->close = pipe_close;
    b->priv = p;
    return b;
}

/****************************************************************
 * tty backend: a real host serial device through termios
 ****************************************************************/

typedef struct tty_priv {
    int fd;
    struct termios saved;
    bool saved_ok;
} tty_priv_t;

static bool tty_tx(uart_backend_t *b, uint8_t byte)
{
    tty_priv_t *p = b->priv;
    return write(p->fd, &byte, 1) == 1;
}

static bool tty_rx(uart_backend_t *b, uint8_t *byte)
{
    tty_priv_t *p = b->priv;
    return read(p->fd, byte, 1) == 1;
}

static void tty_control(uart_backend_t *b, uint8_t out)
{
    tty_priv_t *p = b->priv;
    int dtr = TIOCM_DTR, rts = TIOCM_RTS;
    ioctl(p->fd, (out & UART_OUT_DTR) ? TIOCMBIS : TIOCMBIC, &dtr);
    ioctl(p->fd, (out & UART_OUT_RTS) ? TIOCMBIS : TIOCMBIC, &rts);
    ioctl(p->fd, (out & UART_OUT_BREAK) ? TIOCSBRK : TIOCCBRK, 0);
}

static uint8_t tty_status(uart_backend_t *b)
{
    tty_priv_t *p = b->priv;
    int status = 0;
    if (ioctl(p->fd, TIOCMGET, &status) != 0)
        return READY_LINES;     /* fall back to ready if the query fails */
    uint8_t in = 0;
    if (status & TIOCM_CTS) in |= UART_IN_CTS;
    if (status & TIOCM_DSR) in |= UART_IN_DSR;
    if (status & TIOCM_RNG) in |= UART_IN_RI;
    if (status & TIOCM_CAR) in |= UART_IN_DCD;
    return in;
}

/* Map a baud rate to the nearest termios speed constant, or B0 if unknown. */
static speed_t baud_to_speed(uint32_t baud)
{
    switch (baud) {
    case 110:    return B110;
    case 300:    return B300;
    case 600:    return B600;
    case 1200:   return B1200;
    case 2400:   return B2400;
    case 4800:   return B4800;
    case 9600:   return B9600;
    case 19200:  return B19200;
    case 38400:  return B38400;
    case 57600:  return B57600;
    case 115200: return B115200;
    default:     return B0;
    }
}

static void tty_format(uart_backend_t *b, uint32_t baud, int bits, int parity,
    int stop)
{
    tty_priv_t *p = b->priv;
    struct termios t;
    if (tcgetattr(p->fd, &t) != 0)
        return;

    cfmakeraw(&t);

    speed_t sp = baud_to_speed(baud);
    if (sp != B0) {
        cfsetispeed(&t, sp);
        cfsetospeed(&t, sp);
    }

    t.c_cflag &= ~CSIZE;
    switch (bits) {
    case 5:  t.c_cflag |= CS5; break;
    case 6:  t.c_cflag |= CS6; break;
    case 7:  t.c_cflag |= CS7; break;
    default: t.c_cflag |= CS8; break;
    }

    if (stop == 2)
        t.c_cflag |= CSTOPB;
    else
        t.c_cflag &= ~CSTOPB;

    if (parity == 0) {
        t.c_cflag &= ~PARENB;
    } else {
        t.c_cflag |= PARENB;
        if (parity == 1)
            t.c_cflag |= PARODD;    /* odd */
        else
            t.c_cflag &= ~PARODD;   /* even */
    }

    /* read the lines ourselves (CLOCAL), keep the receiver on, never block */
    t.c_cflag |= CLOCAL | CREAD;
    t.c_cc[VMIN] = 0;
    t.c_cc[VTIME] = 0;

    tcsetattr(p->fd, TCSANOW, &t);
}

static void tty_close(uart_backend_t *b)
{
    tty_priv_t *p = b->priv;
    if (!p)
        return;
    if (p->fd >= 0) {
        if (p->saved_ok)
            tcsetattr(p->fd, TCSANOW, &p->saved);
        close(p->fd);
    }
    free(p);
    b->priv = NULL;
}

uart_backend_t *uart_tty_open(const char *path, uint32_t baud)
{
    int fd = open(path, O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (fd < 0)
        return NULL;
    if (!isatty(fd)) {
        close(fd);
        return NULL;
    }

    uart_backend_t *b = calloc(1, sizeof(*b));
    tty_priv_t *p = calloc(1, sizeof(*p));
    if (!b || !p) {
        close(fd);
        free(b);
        free(p);
        return NULL;
    }
    p->fd = fd;
    p->saved_ok = (tcgetattr(fd, &p->saved) == 0);

    b->name = "tty";
    b->tx = tty_tx;
    b->rx = tty_rx;
    b->set_control = tty_control;
    b->poll_status = tty_status;
    b->set_format = tty_format;
    b->close = tty_close;
    b->priv = p;

    /* apply an initial raw 8N1 setup at the requested rate (or a default) */
    tty_format(b, baud ? baud : 9600, 8, 0, 1);
    return b;
}

/****************************************************************
 * tcp backend: a raw bidirectional byte stream over a socket
 ****************************************************************/

typedef struct tcp_priv {
    int fd;                 /* connected data socket, or -1 */
    int listen_fd;          /* listening socket (server), or -1 */
    bool connecting;        /* client connect still in progress */
} tcp_priv_t;

/* Drop the data socket on a lost or closed connection. The link stays idle
 * afterward; a null-modem session is a single connection, not reconnecting. */
static void tcp_drop(tcp_priv_t *p)
{
    if (p->fd >= 0) {
        close(p->fd);
        p->fd = -1;
    }
}

/* Finish a non-blocking connect or accept a pending client, so the link comes
 * up whichever side starts first. Returns true once the data socket is ready. */
static bool tcp_ready(tcp_priv_t *p)
{
    if (p->fd >= 0)
        return true;

    if (p->connecting) {
        struct pollfd pfd = { .fd = -1 };
        /* the connecting socket is held in listen_fd's slot for clients */
        pfd.fd = p->listen_fd;
        pfd.events = POLLOUT;
        if (poll(&pfd, 1, 0) > 0 && (pfd.revents & (POLLOUT | POLLERR))) {
            int err = 0;
            socklen_t len = sizeof(err);
            getsockopt(p->listen_fd, SOL_SOCKET, SO_ERROR, &err, &len);
            if (err == 0) {
                p->fd = p->listen_fd;
                p->listen_fd = -1;
                p->connecting = false;
            } else if (err != EINPROGRESS && err != EALREADY) {
                /* connect failed; give up on this link */
                close(p->listen_fd);
                p->listen_fd = -1;
                p->connecting = false;
            }
        }
        return p->fd >= 0;
    }

    if (p->listen_fd >= 0) {
        int c = accept(p->listen_fd, NULL, NULL);
        if (c >= 0) {
            fcntl(c, F_SETFL, O_NONBLOCK);
            int one = 1;
            setsockopt(c, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
            p->fd = c;
            close(p->listen_fd);    /* one connection per link */
            p->listen_fd = -1;
        }
    }
    return p->fd >= 0;
}

static bool tcp_tx(uart_backend_t *b, uint8_t byte)
{
    tcp_priv_t *p = b->priv;
    if (!tcp_ready(p))
        return false;           /* no peer yet: back-pressure */
    ssize_t n = write(p->fd, &byte, 1);
    if (n == 1)
        return true;
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
        return false;           /* socket buffer full: retry later */
    tcp_drop(p);                /* EPIPE / ECONNRESET: peer gone */
    return false;
}

static bool tcp_rx(uart_backend_t *b, uint8_t *byte)
{
    tcp_priv_t *p = b->priv;
    if (!tcp_ready(p))
        return false;
    ssize_t n = read(p->fd, byte, 1);
    if (n == 1)
        return true;
    if (n == 0) {
        tcp_drop(p);            /* peer closed */
        return false;
    }
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
        return false;           /* nothing waiting */
    tcp_drop(p);
    return false;
}

static uint8_t tcp_status(uart_backend_t *b)
{
    (void)b;
    return READY_LINES;         /* data only, as for the pipe backend */
}

static void tcp_close(uart_backend_t *b)
{
    tcp_priv_t *p = b->priv;
    if (!p)
        return;
    if (p->fd >= 0)
        close(p->fd);
    if (p->listen_fd >= 0)
        close(p->listen_fd);
    free(p);
    b->priv = NULL;
}

uart_backend_t *uart_tcp_open(const char *host, const char *port, bool server)
{
    /* Default to localhost so a link is not exposed on every interface unless
     * the caller names an explicit bind/connect address. */
    const char *node = (host && host[0]) ? host : "127.0.0.1";

    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(node, port, &hints, &res) != 0 || !res)
        return NULL;

    int fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (fd < 0) {
        freeaddrinfo(res);
        return NULL;
    }

    tcp_priv_t *p = calloc(1, sizeof(*p));
    uart_backend_t *b = calloc(1, sizeof(*b));
    if (!p || !b) {
        close(fd);
        freeaddrinfo(res);
        free(p);
        free(b);
        return NULL;
    }
    p->fd = -1;
    p->listen_fd = -1;

    if (server) {
        int one = 1;
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
        if (bind(fd, res->ai_addr, res->ai_addrlen) != 0 ||
            listen(fd, 1) != 0) {
            close(fd);
            freeaddrinfo(res);
            free(p);
            free(b);
            return NULL;
        }
        fcntl(fd, F_SETFL, O_NONBLOCK);
        p->listen_fd = fd;      /* accept the peer lazily */
    } else {
        fcntl(fd, F_SETFL, O_NONBLOCK);
        int one = 1;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
        int rc = connect(fd, res->ai_addr, res->ai_addrlen);
        if (rc == 0) {
            p->fd = fd;         /* connected at once */
        } else if (errno == EINPROGRESS) {
            p->listen_fd = fd;  /* finish the connect lazily (see tcp_ready) */
            p->connecting = true;
        } else {
            close(fd);
            freeaddrinfo(res);
            free(p);
            free(b);
            return NULL;
        }
    }
    freeaddrinfo(res);

    b->name = "tcp";
    b->tx = tcp_tx;
    b->rx = tcp_rx;
    b->poll_status = tcp_status;
    b->close = tcp_close;
    b->priv = p;
    return b;
}

void uart_backend_free(uart_backend_t *b)
{
    if (!b)
        return;
    if (b->close)
        b->close(b);
    free(b);
}
