/* Small non-blocking AT command client.
 *
 * One command at a time. at_send() writes the command, then at_poll() is
 * called from the main loop until it returns something other than AT_BUSY.
 * Lines that arrive while no command is running are unsolicited result codes
 * (URCs) and go to the URC callback.
 */
#ifndef AT_H
#define AT_H

#include <stdbool.h>
#include <stdint.h>

#define AT_LINE_LEN   128
#define AT_MAX_LINES  6

typedef enum {
    AT_BUSY,
    AT_OK,
    AT_ERROR,    /* ERROR, +CME ERROR or +CMS ERROR */
    AT_TIMEOUT,
    AT_PROMPT,   /* '>' received, the modem waits for data */
    AT_URC_DONE  /* the expected final URC arrived (see at_send_wait_urc) */
} at_result;

typedef void (*at_urc_cb)(void *ctx, const char *line);

typedef struct {
    int port;
    char rx[AT_LINE_LEN];
    int rx_len;
    char lines[AT_MAX_LINES][AT_LINE_LEN]; /* response lines of the running command */
    int n_lines;
    bool busy;
    bool want_prompt;
    const char *final_urc;  /* if set, wait for this line instead of OK */
    uint32_t deadline;
    at_urc_cb urc;
    void *urc_ctx;
} at_client;

void at_init(at_client *c, int port, at_urc_cb urc, void *ctx);
void at_send(at_client *c, const char *cmd, uint32_t timeout_ms);
/* like at_send, but returns AT_PROMPT when the modem sends '>' */
void at_send_prompt(at_client *c, const char *cmd, uint32_t timeout_ms);
/* after OK, keep waiting until a line starting with urc arrives */
void at_send_wait_urc(at_client *c, const char *cmd, const char *urc, uint32_t timeout_ms);
/* send raw data after a prompt and wait for OK */
void at_send_data(at_client *c, const char *data, int len, uint32_t timeout_ms);
at_result at_poll(at_client *c);

/* response line of the last command that starts with prefix, or NULL */
const char *at_find(const at_client *c, const char *prefix);

#endif
