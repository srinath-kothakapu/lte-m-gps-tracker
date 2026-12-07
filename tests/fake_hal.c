#include "fake_hal.h"
#include "hal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BUF 16384

typedef struct { char d[BUF]; int len, pos; } fifo;

static uint32_t now;
static fifo rx[2];
static char tx[2][BUF];
static int tx_len[2];
static bool gnss_on, pwrkey, motion, modem_auto;
static int presses;
static uint32_t slept;

typedef struct { char prefix[64]; char reply[256]; int count; } rule;
static rule rules[64];
static int n_rules;
static char cmd[512];
static int cmd_len;
static int pub_left;              /* bytes of SMPUB data still expected */
static char payloads[BUF];
static int payloads_len;
static char seen[64][64];
static int seen_n[64], n_seen;

static const char *const *gnss_s;
static int gnss_n, gnss_i;
static uint32_t gnss_next;

void fake_reset(void)
{
    now = 0;
    memset(rx, 0, sizeof rx);
    memset(tx_len, 0, sizeof tx_len);
    gnss_on = pwrkey = motion = modem_auto = false;
    presses = 0;
    slept = 0;
    n_rules = 0;
    cmd_len = pub_left = payloads_len = 0;
    payloads[0] = '\0';
    n_seen = 0;
    gnss_s = NULL;
    gnss_n = gnss_i = 0;
}

static void push(int port, const char *s)
{
    fifo *f = &rx[port];
    int n = (int)strlen(s);
    if (f->pos == f->len)
        f->pos = f->len = 0;
    if (f->len + n > BUF)
        return;
    memcpy(f->d + f->len, s, (size_t)n);
    f->len += n;
}

void fake_rx(int port, const char *s) { push(port, s); }

static void gnss_tick(void)
{
    if (!gnss_on || !gnss_s)
        return;
    while ((int32_t)(now - gnss_next) >= 0 && gnss_i < gnss_n) {
        push(PORT_GNSS, gnss_s[gnss_i++]);
        push(PORT_GNSS, "\r\n");
        gnss_next += 100;
    }
}

void fake_advance(uint32_t ms) { now += ms; gnss_tick(); }
uint32_t fake_now(void) { return now; }

const char *fake_tx(int port) { tx[port][tx_len[port]] = '\0'; return tx[port]; }
void fake_tx_clear(int port) { tx_len[port] = 0; }

void fake_modem_rule(const char *prefix, const char *reply, int count)
{
    rule *r = &rules[n_rules++];
    snprintf(r->prefix, sizeof r->prefix, "%s", prefix);
    snprintf(r->reply, sizeof r->reply, "%s", reply);
    r->count = count;
}

void fake_modem_enable(bool on) { modem_auto = on; }

static void note(const char *c)
{
    char key[64];
    snprintf(key, sizeof key, "%.*s", (int)strcspn(c, "=?"), c);
    for (int i = 0; i < n_seen; i++)
        if (strcmp(seen[i], key) == 0) { seen_n[i]++; return; }
    if (n_seen < 64) { strcpy(seen[n_seen], key); seen_n[n_seen++] = 1; }
}

int fake_modem_count(const char *prefix)
{
    for (int i = 0; i < n_seen; i++)
        if (strcmp(seen[i], prefix) == 0) return seen_n[i];
    return 0;
}

const char *fake_modem_payloads(void) { return payloads; }

static void modem_cmd(const char *c)
{
    note(c);
    for (int i = n_rules - 1; i >= 0; i--) {
        rule *r = &rules[i];
        if (strncmp(c, r->prefix, strlen(r->prefix)) != 0 || r->count == 0)
            continue;
        if (r->count > 0) r->count--;
        push(PORT_MODEM, r->reply);
        if (strncmp(c, "AT+SMPUB=", 9) == 0 && strchr(r->reply, '>')) {
            const char *p = strchr(c, ',');
            pub_left = p ? atoi(p + 1) : 0;
        }
        return;
    }
    /* no rule: no answer (timeout) */
}

void hal_uart_write(int port, const uint8_t *buf, int len)
{
    for (int i = 0; i < len; i++) {
        if (tx_len[port] < BUF - 1)
            tx[port][tx_len[port]++] = (char)buf[i];
        if (port != PORT_MODEM || !modem_auto)
            continue;
        if (pub_left > 0) {
            if (payloads_len < BUF - 2) payloads[payloads_len++] = (char)buf[i];
            if (--pub_left == 0) {
                payloads[payloads_len++] = '\n';
                payloads[payloads_len] = '\0';
                push(PORT_MODEM, "\r\nOK\r\n");
            }
            continue;
        }
        if (buf[i] == '\r') {
            cmd[cmd_len] = '\0';
            cmd_len = 0;
            modem_cmd(cmd);
        } else if (cmd_len < (int)sizeof cmd - 1) {
            cmd[cmd_len++] = (char)buf[i];
        }
    }
}

int hal_uart_read(int port, uint8_t *buf, int max)
{
    fifo *f = &rx[port];
    if (f->pos == f->len) {
        fake_advance(1);   /* nothing there: let time pass, so timeouts work */
        return 0;
    }
    int n = 0;
    while (n < max && f->pos < f->len)
        buf[n++] = (uint8_t)f->d[f->pos++];
    return n;
}

uint32_t hal_ms(void) { return now; }

void fake_gnss_script(const char *const *s, int n) { gnss_s = s; gnss_n = n; gnss_i = 0; }
bool fake_gnss_on(void) { return gnss_on; }

void hal_gnss_power(bool on)
{
    if (on && !gnss_on) { gnss_i = 0; gnss_next = now + 100; }
    gnss_on = on;
}

void hal_modem_pwrkey(bool p)
{
    if (p && !pwrkey) presses++;
    pwrkey = p;
}
bool fake_pwrkey(void) { return pwrkey; }
int fake_pwrkey_presses(void) { return presses; }

uint16_t hal_battery_mv(void) { return 3900; }

void fake_motion(void) { motion = true; }
bool hal_motion(void) { bool m = motion; motion = false; return m; }

void hal_sleep_ms(uint32_t ms, bool wake_on_motion)
{
    (void)wake_on_motion;
    slept += ms;
    fake_advance(ms);
}
uint32_t fake_sleep_total(void) { return slept; }

void hal_log(const char *msg)
{
    if (getenv("TEST_LOG")) printf("  [%7lu] %s\n", (unsigned long)now, msg);
}
