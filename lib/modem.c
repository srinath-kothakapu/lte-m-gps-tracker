#include "modem.h"
#include "hal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* AT commands from the SIMCom SIM7080 Series AT Command Manual */

enum {
    S_PWRKEY, S_SYNC, S_ECHO, S_CPIN, S_CNMP, S_CMNB, S_APN, S_CEREG, S_CSQ,
    S_PDP, S_MQTT_URL, S_MQTT_ID, S_MQTT_KEEP, S_MQTT_CONN, S_PUB, S_PUB_DATA,
    S_MQTT_DISC, S_PDP_OFF, S_POWER_DOWN, S_PWRKEY_OFF, S_FINISHED, S_COUNT
};

static const char *const names[S_COUNT] = {
    "pwrkey", "sync", "echo", "sim", "lte-only", "rat", "apn", "attach", "signal",
    "pdp", "mqtt-url", "mqtt-id", "mqtt-keep", "mqtt-connect", "publish", "publish-data",
    "mqtt-disconnect", "pdp-off", "power-down", "pwrkey-off", "finished"
};

const char *modem_step_name(int step)
{
    return (step >= 0 && step < S_COUNT) ? names[step] : "?";
}

static void urc(void *ctx, const char *l)
{
    modem *m = ctx;
    if (strncmp(l, "+CEREG: ", 8) == 0 && !strchr(l, ','))
        m->cereg = atoi(l + 8);  /* URC form "+CEREG: <stat>" */
    hal_log(l);
}

void modem_init(modem *m, const modem_cfg *cfg)
{
    memset(m, 0, sizeof *m);
    m->cfg = cfg;
    m->step = S_FINISHED;
    at_init(&m->at, PORT_MODEM, urc, m);
}

static void go(modem *m, int step)
{
    m->step = step;
    m->tries = 0;
    m->t_step = hal_ms();
    m->t_next = m->t_step;
}

void modem_start(modem *m, bool retry, modem_next_fn next, modem_sent_fn sent, void *ctx)
{
    m->attach_limit_ms = (retry && m->cfg->attach_retry_timeout_ms) ? m->cfg->attach_retry_timeout_ms
                                                                    : m->cfg->attach_timeout_ms;
    m->next = next;
    m->sent = sent;
    m->ctx = ctx;
    m->failed = false;
    m->fail_step = NULL;
    m->rssi_dbm = 0;
    m->cereg = -1;
    m->n_sent = 0;
    m->waiting = false;
    m->t_start = hal_ms();
    m->ms_boot = m->ms_attach = m->ms_mqtt = m->ms_total = 0;
    hal_modem_pwrkey(true);
    go(m, S_PWRKEY);
}

/* Sends cmd the first time, returns true once its result is in m->last. */
static bool run(modem *m, const char *cmd, uint32_t timeout_ms)
{
    if (m->waiting)
        return false;
    if (m->tries++ & 1)   /* odd count: result is ready */
        return true;
    at_send(&m->at, cmd, timeout_ms);
    m->waiting = true;
    return false;
}

static bool run_urc(modem *m, const char *cmd, const char *final, uint32_t timeout_ms)
{
    if (m->waiting)
        return false;
    if (m->tries++ & 1)
        return true;
    at_send_wait_urc(&m->at, cmd, final, timeout_ms);
    m->waiting = true;
    return false;
}

static void fail(modem *m)
{
    char msg[96];
    m->failed = true;
    m->fail_step = names[m->step];
    static const char *const res[] = { "no final answer", "ok", "error", "timeout", "prompt", "urc" };
    snprintf(msg, sizeof msg, "modem: step %s failed (%s)", names[m->step],
             m->step == S_CEREG ? "not registered in time" : res[m->last]);
    hal_log(msg);
    /* close what is open, then switch off */
    if (m->step >= S_PUB)
        go(m, S_MQTT_DISC);
    else if (m->step >= S_MQTT_URL)
        go(m, S_PDP_OFF);
    else if (m->step == S_SYNC)
        go(m, S_FINISHED);   /* no answer: maybe it is already off, do not press PWRKEY */
    else
        go(m, S_POWER_DOWN);
}

/* "+CEREG: <n>,<stat>[,...]" -> stat */
static int cereg_stat(const char *l)
{
    const char *c = l ? strchr(l, ',') : NULL;
    return c ? atoi(c + 1) : -1;
}

modem_status modem_poll(modem *m)
{
    char cmd[200];
    const modem_cfg *c = m->cfg;
    uint32_t now = hal_ms();

    if (m->step == S_FINISHED)
        return m->failed ? MODEM_FAILED : (m->next ? MODEM_DONE : MODEM_IDLE);

    if (m->waiting) {
        at_result r = at_poll(&m->at);
        if (r == AT_BUSY)
            return MODEM_BUSY;
        m->waiting = false;
        m->last = r;
    } else {
        at_poll(&m->at);  /* keep reading URCs */
    }

    switch (m->step) {
    case S_PWRKEY:
        if (now - m->t_step >= c->pwrkey_on_ms) {
            hal_modem_pwrkey(false);
            go(m, S_SYNC);
        }
        break;

    case S_SYNC:  /* "AT" every 500 ms until the modem answers, up to 20 s */
        if (m->tries > 0 && m->last == AT_OK) {
            m->ms_boot = now - m->t_start;
            go(m, S_ECHO);
        } else if (now - m->t_step > 20000) {
            fail(m);
        } else if ((int32_t)(now - m->t_next) >= 0) {
            at_send(&m->at, "AT", 500);
            m->waiting = true;
            m->tries++;
            m->t_next = now + 500;
        }
        break;

    case S_ECHO:
        if (!run(m, "ATE0", 1000)) break;
        if (m->last != AT_OK) { fail(m); break; }
        go(m, S_CPIN);
        break;

    case S_CPIN:
        if (!run(m, "AT+CPIN?", 5000)) break;
        if (m->last != AT_OK || !at_find(&m->at, "+CPIN: READY")) { fail(m); break; }
        go(m, S_CNMP);
        break;

    case S_CNMP:
        if (!run(m, "AT+CNMP=38", 2000)) break;   /* LTE only */
        if (m->last != AT_OK) { fail(m); break; }
        go(m, S_CMNB);
        break;

    case S_CMNB:
        snprintf(cmd, sizeof cmd, "AT+CMNB=%d", (int)c->rat);
        if (!run(m, cmd, 2000)) break;
        if (m->last != AT_OK) { fail(m); break; }
        go(m, S_APN);
        break;

    case S_APN:
        snprintf(cmd, sizeof cmd, "AT+CNCFG=0,1,\"%s\"", c->apn);
        if (!run(m, cmd, 2000)) break;
        if (m->last != AT_OK) { fail(m); break; }
        go(m, S_CEREG);
        break;

    case S_CEREG:  /* ask every 2 s: 1 = home network, 5 = roaming */
        if (m->tries > 0) {
            int st = m->last == AT_OK ? cereg_stat(at_find(&m->at, "+CEREG:")) : -1;
            if (st >= 0)
                m->cereg = st;
            if (st == 1 || st == 5) {
                m->ms_attach = now - m->t_start - m->ms_boot;
                go(m, S_CSQ);
                break;
            }
            m->last = AT_BUSY;  /* evaluate each answer only once */
        }
        if (now - m->t_step > m->attach_limit_ms) {
            fail(m);
        } else if ((int32_t)(now - m->t_next) >= 0) {
            at_send(&m->at, "AT+CEREG?", 2000);
            m->waiting = true;
            m->tries++;
            m->t_next = now + 2000;
        }
        break;

    case S_CSQ:  /* signal quality, only for the report */
        if (!run(m, "AT+CSQ", 1000)) break;
        if (m->last == AT_OK) {
            const char *l = at_find(&m->at, "+CSQ: ");
            int q = l ? atoi(l + 6) : 99;
            m->rssi_dbm = (q >= 0 && q <= 31) ? -113 + 2 * q : 0;
        }
        go(m, S_PDP);
        break;

    case S_PDP:
        if (!run_urc(m, "AT+CNACT=0,1", "+APP PDP: 0,ACTIVE", 30000)) break;
        if (m->last != AT_URC_DONE) { fail(m); break; }
        go(m, S_MQTT_URL);
        break;

    case S_MQTT_URL:
        snprintf(cmd, sizeof cmd, "AT+SMCONF=\"URL\",\"%s\",%d", c->broker, c->port);
        if (!run(m, cmd, 2000)) break;
        if (m->last != AT_OK) { fail(m); break; }
        go(m, S_MQTT_ID);
        break;

    case S_MQTT_ID:
        snprintf(cmd, sizeof cmd, "AT+SMCONF=\"CLIENTID\",\"%s\"", c->client_id);
        if (!run(m, cmd, 2000)) break;
        if (m->last != AT_OK) { fail(m); break; }
        go(m, S_MQTT_KEEP);
        break;

    case S_MQTT_KEEP:
        if (!run(m, "AT+SMCONF=\"KEEPTIME\",60", 2000)) break;
        if (m->last != AT_OK) { fail(m); break; }
        go(m, S_MQTT_CONN);
        break;

    case S_MQTT_CONN:
        if (!run(m, "AT+SMCONN", 30000)) break;
        if (m->last != AT_OK) { fail(m); break; }
        go(m, S_PUB);
        break;

    case S_PUB:
        if (m->tries == 0) {
            m->payload_len = m->next(m->ctx, m->payload, sizeof m->payload, m->rssi_dbm);
            if (m->payload_len <= 0) {
                m->ms_mqtt = now - m->t_start - m->ms_boot - m->ms_attach;
                go(m, S_MQTT_DISC);
                break;
            }
            snprintf(cmd, sizeof cmd, "AT+SMPUB=\"%s\",%d,1,0", c->topic, m->payload_len);
            at_send_prompt(&m->at, cmd, 5000);
            m->waiting = true;
            m->tries = 1;
            break;
        }
        if (m->waiting) break;
        if (m->last != AT_PROMPT) { fail(m); break; }
        at_send_data(&m->at, m->payload, m->payload_len, 10000);
        go(m, S_PUB_DATA);
        m->waiting = true;
        break;

    case S_PUB_DATA:
        if (m->waiting) break;
        if (m->last != AT_OK) { fail(m); break; }
        m->n_sent++;
        m->sent(m->ctx);
        go(m, S_PUB);
        break;

    case S_MQTT_DISC:  /* errors from here on are ignored, we switch off anyway */
        if (!run(m, "AT+SMDISC", 5000)) break;
        go(m, S_PDP_OFF);
        break;

    case S_PDP_OFF:
        if (!run(m, "AT+CNACT=0,0", 5000)) break;
        go(m, S_POWER_DOWN);
        break;

    case S_POWER_DOWN:
        if (!run_urc(m, "AT+CPOWD=1", "NORMAL POWER DOWN", 5000)) break;
        if (m->last != AT_URC_DONE) {
            hal_log("modem: AT+CPOWD failed, switching off with PWRKEY");
            hal_modem_pwrkey(true);
            go(m, S_PWRKEY_OFF);
            break;
        }
        m->ms_total = now - m->t_start;
        go(m, S_FINISHED);
        break;

    case S_PWRKEY_OFF:
        if (now - m->t_step >= c->pwrkey_off_ms) {
            hal_modem_pwrkey(false);
            m->ms_total = now - m->t_start;
            go(m, S_FINISHED);
        }
        break;
    }

    if (m->step == S_FINISHED) {
        if (m->ms_total == 0)
            m->ms_total = now - m->t_start;
        return m->failed ? MODEM_FAILED : MODEM_DONE;
    }
    return MODEM_BUSY;
}
