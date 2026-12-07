/* SIM7080G driver for one report session:
 *   power on -> network (LTE-M or NB-IoT) -> data connection -> MQTT ->
 *   publish all queued reports -> disconnect -> power down
 * The modem is fully off between sessions; that is where most of the battery
 * is saved. Everything is non-blocking: call modem_poll() from the main loop
 * until it returns MODEM_DONE or MODEM_FAILED.
 */
#ifndef MODEM_H
#define MODEM_H

#include "at.h"

typedef enum { RAT_CATM = 1, RAT_NBIOT = 2, RAT_BOTH = 3 } modem_rat;

typedef struct {
    const char *apn;
    const char *broker;
    int port;
    const char *client_id;
    const char *topic;
    modem_rat rat;
    uint32_t attach_timeout_ms;   /* network registration */
    uint32_t attach_retry_timeout_ms; /* shorter, when the last session found no network */
    uint32_t pwrkey_on_ms;        /* PWRKEY press to switch on */
    uint32_t pwrkey_off_ms;       /* fallback press to switch off if AT+CPOWD fails */
} modem_cfg;

typedef enum { MODEM_IDLE, MODEM_BUSY, MODEM_DONE, MODEM_FAILED } modem_status;

/* tracker callbacks: next payload to send (0 = nothing left) and "the last one was sent" */
typedef int  (*modem_next_fn)(void *ctx, char *buf, int size, int rssi_dbm);
typedef void (*modem_sent_fn)(void *ctx);

typedef struct {
    const modem_cfg *cfg;
    at_client at;
    int step;
    bool waiting;          /* a command is running */
    at_result last;
    int tries;
    uint32_t t_step;       /* time the current step started */
    uint32_t t_next;       /* next query in polling steps */
    uint32_t t_start;
    bool failed;
    const char *fail_step;
    uint32_t attach_limit_ms;
    int rssi_dbm;
    int cereg;             /* last registration status, -1 unknown */
    int n_sent;
    char payload[256];
    int payload_len;
    modem_next_fn next;
    modem_sent_fn sent;
    void *ctx;
    /* times of the last session, for the power budget */
    uint32_t ms_boot, ms_attach, ms_mqtt, ms_total;
} modem;

void modem_init(modem *m, const modem_cfg *cfg);
void modem_start(modem *m, bool retry, modem_next_fn next, modem_sent_fn sent, void *ctx);
modem_status modem_poll(modem *m);
const char *modem_step_name(int step);

#endif
