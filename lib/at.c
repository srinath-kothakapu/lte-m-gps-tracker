#include "at.h"
#include "hal.h"

#include <string.h>

void at_init(at_client *c, int port, at_urc_cb urc, void *ctx)
{
    memset(c, 0, sizeof *c);
    c->port = port;
    c->urc = urc;
    c->urc_ctx = ctx;
}

static void start(at_client *c, uint32_t timeout_ms)
{
    c->n_lines = 0;
    c->busy = true;
    c->deadline = hal_ms() + timeout_ms;
}

void at_send(at_client *c, const char *cmd, uint32_t timeout_ms)
{
    start(c, timeout_ms);
    c->want_prompt = false;
    c->final_urc = NULL;
    hal_uart_write(c->port, (const uint8_t *)cmd, (int)strlen(cmd));
    hal_uart_write(c->port, (const uint8_t *)"\r", 1);
}

void at_send_prompt(at_client *c, const char *cmd, uint32_t timeout_ms)
{
    at_send(c, cmd, timeout_ms);
    c->want_prompt = true;
}

void at_send_wait_urc(at_client *c, const char *cmd, const char *urc, uint32_t timeout_ms)
{
    at_send(c, cmd, timeout_ms);
    c->final_urc = urc;
}

void at_send_data(at_client *c, const char *data, int len, uint32_t timeout_ms)
{
    start(c, timeout_ms);
    c->want_prompt = false;
    c->final_urc = NULL;
    hal_uart_write(c->port, (const uint8_t *)data, len);
}

static bool starts(const char *s, const char *p)
{
    return strncmp(s, p, strlen(p)) == 0;
}

static bool is_error(const char *l)
{
    return strcmp(l, "ERROR") == 0 || starts(l, "+CME ERROR") || starts(l, "+CMS ERROR");
}

/* returns a final result for the running command, or AT_BUSY */
static at_result handle_line(at_client *c, const char *l)
{
    if (!c->busy) {
        if (c->urc)
            c->urc(c->urc_ctx, l);
        return AT_BUSY;
    }
    if (c->final_urc) {
        if (starts(l, c->final_urc)) {
            if (c->n_lines < AT_MAX_LINES)
                strcpy(c->lines[c->n_lines++], l);
            return AT_URC_DONE;
        }
        if (is_error(l))
            return AT_ERROR;
        if (strcmp(l, "OK") == 0)
            return AT_BUSY;  /* command accepted, the URC comes later */
    } else {
        if (strcmp(l, "OK") == 0)
            return AT_OK;
        if (is_error(l))
            return AT_ERROR;
    }
    if (c->n_lines < AT_MAX_LINES)
        strcpy(c->lines[c->n_lines++], l);
    /* URCs can arrive in the middle of a response; pass them on as well */
    if (c->urc && l[0] == '+')
        c->urc(c->urc_ctx, l);
    return AT_BUSY;
}

at_result at_poll(at_client *c)
{
    uint8_t b;
    /* one byte at a time, so bytes after a final result stay in the UART
     * buffer for the next command or the URC handler */
    while (hal_uart_read(c->port, &b, 1) > 0) {
        char ch = (char)b;
        if (ch == '>' && c->rx_len == 0 && c->busy && c->want_prompt) {
            c->busy = false;
            return AT_PROMPT;
        }
        if (ch == '\r' || ch == '\n') {
            if (c->rx_len == 0)
                continue;
            c->rx[c->rx_len] = '\0';
            c->rx_len = 0;
            at_result r = handle_line(c, c->rx);
            if (r != AT_BUSY) {
                c->busy = false;
                return r;
            }
        } else if (c->rx_len < AT_LINE_LEN - 1) {
            c->rx[c->rx_len++] = ch;
        }
    }
    if (c->busy && (int32_t)(hal_ms() - c->deadline) >= 0) {
        c->busy = false;
        return AT_TIMEOUT;
    }
    return AT_BUSY;
}

const char *at_find(const at_client *c, const char *prefix)
{
    for (int i = 0; i < c->n_lines; i++)
        if (starts(c->lines[i], prefix))
            return c->lines[i];
    return NULL;
}
