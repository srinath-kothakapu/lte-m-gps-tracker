#define _DEFAULT_SOURCE  /* cfmakeraw */
/* HAL for running the tracker firmware on Linux against sim/modem_sim.py.
 *
 * Modem and GNSS are pseudo terminals opened by the simulator. A third one,
 * the control line, carries what would be GPIOs on the board:
 *   tracker -> sim:  "G1" / "G0"  GNSS load switch,  "K1" / "K0"  PWRKEY
 *   sim -> tracker:  "M"          accelerometer motion interrupt
 * Time runs faster than real time by a scale factor, so one hour of tracker
 * time takes two minutes. The simulator uses the same factor.
 */
#include "hal_posix.h"
#include "hal.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

static int fd_port[2] = { -1, -1 };
static int fd_ctrl = -1;
static double scale = 1.0;
static struct timespec t0;
static bool motion_latched;
volatile sig_atomic_t posix_stop;

static int open_tty(const char *path)
{
    int fd = open(path, O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (fd < 0) {
        perror(path);
        return -1;
    }
    struct termios tio;
    if (tcgetattr(fd, &tio) == 0) {
        cfmakeraw(&tio);
        tcsetattr(fd, TCSANOW, &tio);
    }
    return fd;
}

int posix_hal_open(const char *modem, const char *gnss, const char *ctrl, double time_scale)
{
    fd_port[PORT_MODEM] = open_tty(modem);
    fd_port[PORT_GNSS] = open_tty(gnss);
    fd_ctrl = open_tty(ctrl);
    scale = time_scale;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    return (fd_port[0] < 0 || fd_port[1] < 0 || fd_ctrl < 0) ? -1 : 0;
}

uint32_t hal_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    double real_ms = (double)(t.tv_sec - t0.tv_sec) * 1000.0 + (double)(t.tv_nsec - t0.tv_nsec) / 1e6;
    return (uint32_t)(real_ms * scale);
}

static void ctrl_send(const char *s)
{
    if (write(fd_ctrl, s, strlen(s)) < 0) { /* simulator gone, nothing to do */ }
}

/* read the control line, latch motion; returns true if motion arrived */
static bool ctrl_read(void)
{
    char buf[64];
    bool m = false;
    ssize_t n;
    while ((n = read(fd_ctrl, buf, sizeof buf)) > 0)
        for (ssize_t i = 0; i < n; i++)
            if (buf[i] == 'M')
                m = true;
    if (m)
        motion_latched = true;
    return m;
}

int hal_uart_read(int port, uint8_t *buf, int max)
{
    ssize_t n = read(fd_port[port], buf, (size_t)max);
    if (n > 0)
        return (int)n;
    /* nothing there: wait a little instead of spinning at 100 % CPU */
    struct pollfd p = { .fd = fd_port[port], .events = POLLIN };
    poll(&p, 1, 1);
    return 0;
}

void hal_uart_write(int port, const uint8_t *buf, int len)
{
    while (len > 0) {
        ssize_t n = write(fd_port[port], buf, (size_t)len);
        if (n < 0 && errno != EAGAIN)
            return;   /* simulator closed the pty */
        if (n <= 0) {
            struct pollfd p = { .fd = fd_port[port], .events = POLLOUT };
            poll(&p, 1, 10);
            continue;
        }
        buf += n;
        len -= (int)n;
    }
}

void hal_gnss_power(bool on) { ctrl_send(on ? "G1\n" : "G0\n"); }
void hal_modem_pwrkey(bool pressed) { ctrl_send(pressed ? "K1\n" : "K0\n"); }
uint16_t hal_battery_mv(void) { return 3950; }

bool hal_motion(void)
{
    ctrl_read();
    bool m = motion_latched;
    motion_latched = false;
    return m;
}

void hal_sleep_ms(uint32_t ms, bool wake_on_motion)
{
    uint32_t end = hal_ms() + ms;
    for (;;) {
        int32_t left = (int32_t)(end - hal_ms());
        if (left <= 0)
            return;
        int real_ms = (int)((double)left / scale) + 1;
        struct pollfd p = { .fd = fd_ctrl, .events = POLLIN };
        int r = poll(&p, 1, real_ms);
        if (posix_stop)
            return;
        if (r > 0 && (p.revents & (POLLHUP | POLLERR))) {
            posix_stop = 1;   /* simulator closed the control line */
            return;
        }
        if (r > 0 && ctrl_read() && wake_on_motion)
            return;
    }
}

void hal_log(const char *msg)
{
    uint32_t ms = hal_ms();
    printf("[%5lu.%03lu] %s\n", (unsigned long)(ms / 1000), (unsigned long)(ms % 1000), msg);
    fflush(stdout);
}
