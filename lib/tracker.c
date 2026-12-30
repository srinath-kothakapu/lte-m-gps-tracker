#include "tracker.h"
#include "hal.h"

#include <stdio.h>
#include <string.h>

/* Older than this firmware: the receiver has a wrong date (GPS week rollover) */
#define UNIX_MIN 1767225600u   /* 2026-01-01 */

static void logf_(const char *fmt, unsigned long a, unsigned long b, unsigned long c)
{
    char msg[128];
    snprintf(msg, sizeof msg, fmt, a, b, c);
    hal_log(msg);
}

void tracker_init(tracker *t, const tracker_cfg *cfg)
{
    memset(t, 0, sizeof *t);
    t->cfg = cfg;
    nmea_init(&t->nmea);
    queue_init(&t->q);
    modem_init(&t->modem, &cfg->modem);
    t->t_last_motion = hal_ms();
    t->pending_evt = EVT_BOOT;
    t->t_next = t->t_regular = hal_ms();   /* first report at once */
    t->state = T_SLEEP;
}

static uint32_t interval_ms(const tracker *t)
{
    return 1000u * (t->parked ? t->cfg->parked_interval_s : t->cfg->moving_interval_s);
}

static uint32_t unix_now(const tracker *t)
{
    if (!t->unix_ref)
        return 0;
    return t->unix_ref + (hal_ms() - t->unix_ref_ms) / 1000u;
}

static void start_gnss(tracker *t)
{
    t->st.cycles++;
    hal_gnss_power(true);
    nmea_init(&t->nmea);
    memset(&t->fix, 0, sizeof t->fix);
    t->fix.hdop_d = 999;
    t->t_phase = hal_ms();
    t->state = T_GNSS;
}

/* modem callbacks: hand out the queued reports, oldest first */
static int next_payload(void *ctx, char *buf, int size, int rssi_dbm)
{
    tracker *t = ctx;
    const report *r = queue_peek(&t->q, 0);
    return r ? report_json(r, t->cfg->id, rssi_dbm, buf, size) : 0;
}

static void payload_sent(void *ctx)
{
    tracker *t = ctx;
    queue_pop(&t->q, 1);
    t->st.sent++;
}

static void start_modem(tracker *t)
{
    t->t_phase = hal_ms();
    t->state = T_MODEM;
    modem_start(&t->modem, t->fails_in_row > 0, next_payload, payload_sent, t);
}

static void finish_gnss(tracker *t, bool got_fix)
{
    hal_gnss_power(false);
    uint32_t on = hal_ms() - t->t_phase;
    t->st.ms_gnss += on;

    report r = {0};
    r.seq = ++t->seq;
    r.evt = t->pending_evt;
    r.bat_mv = hal_battery_mv();
    if (got_fix) {
        t->st.fixes++;
        if (t->fix.unix_time >= UNIX_MIN) {
            t->unix_ref = t->fix.unix_time;
            t->unix_ref_ms = hal_ms();
        }
        r.fix = true;
        r.lat_ude = t->fix.lat_ude;
        r.lon_ude = t->fix.lon_ude;
        r.speed_dkmh = t->fix.speed_dkmh;
        r.sats = t->fix.sats;
        r.hdop_d = t->fix.hdop_d;
        t->last_pos = r;
        t->have_pos = true;
    } else {
        t->st.no_fix++;
        if (t->have_pos) {   /* send the last known position, marked fix=0 */
            r.lat_ude = t->last_pos.lat_ude;
            r.lon_ude = t->last_pos.lon_ude;
        }
    }
    r.t = unix_now(t);
    queue_push(&t->q, &r);
    logf_("gnss: fix=%lu after %lu ms, queued=%lu", got_fix, on, (unsigned long)t->q.count);
    if (t->cfg->backoff && t->fails_in_row > 0 && r.evt != EVT_MOTION
        && (int32_t)(hal_ms() - t->modem_blocked_until) < 0) {
        /* no network last time: keep the position, do not search again yet */
        t->st.sessions_skipped++;
        t->pending_evt = EVT_PERIODIC;
        t->state = T_SLEEP;
        hal_log("modem: backoff, report stays queued");
        return;
    }
    start_modem(t);
}

static void finish_modem(tracker *t, bool ok)
{
    uint32_t on = hal_ms() - t->t_phase;
    t->st.ms_modem += on;
    char msg[160];
    if (ok) {
        t->st.sessions_ok++;
        t->retry_pending = false;
        t->fails_in_row = 0;
    } else {
        t->st.sessions_failed++;
        /* back off only when there was no network; any other failure
         * (modem not answering, MQTT error) is retried with the next report */
        bool no_network = t->modem.fail_step && strcmp(t->modem.fail_step, "attach") == 0;
        t->fails_in_row = no_network ? t->fails_in_row + 1 : 0;
        /* backoff doubles from one moving interval up to retry_s */
        uint32_t wait_s = t->cfg->moving_interval_s;
        for (uint32_t i = 1; i < t->fails_in_row && wait_s < t->cfg->retry_s; i++)
            wait_s *= 2;
        if (wait_s > t->cfg->retry_s)
            wait_s = t->cfg->retry_s;
        t->modem_blocked_until = hal_ms() + (no_network ? wait_s * 1000u : 0u);
        /* while moving the next regular report comes soon anyway */
        t->retry_pending = t->parked && t->q.count > 0;
    }
    snprintf(msg, sizeof msg,
             "cycle %lu: modem %s in %lu ms (boot %lu, attach %lu), sent %d, queued %d, dropped %lu",
             (unsigned long)t->st.cycles, ok ? "ok" : t->modem.fail_step,
             (unsigned long)on, (unsigned long)t->modem.ms_boot,
             (unsigned long)t->modem.ms_attach, t->modem.n_sent, t->q.count,
             (unsigned long)t->q.dropped);
    hal_log(msg);
    t->t_next = t->t_regular;
    if (t->retry_pending) {
        uint32_t retry = hal_ms() + t->cfg->retry_s * 1000u;
        if ((int32_t)(retry - t->t_next) < 0)
            t->t_next = retry;
    }
    t->pending_evt = EVT_PERIODIC;
    t->state = T_SLEEP;
}

/* called after every wake-up: update moving / parked */
static void check_motion(tracker *t, uint32_t now)
{
    bool moved = hal_motion();
    if (moved)
        t->t_last_motion = now;
    if (t->parked && moved) {
        t->parked = false;
        t->pending_evt = EVT_MOTION;
        t->t_next = now;                       /* report at once */
        hal_log("motion while parked: report now");
    } else if (!t->parked && now - t->t_last_motion >= t->cfg->parked_after_s * 1000u) {
        t->parked = true;
        t->pending_evt = EVT_PARKED;
        t->t_next = now;
        hal_log("no motion: parked");
    }
}

void tracker_poll(tracker *t)
{
    uint32_t now = hal_ms();
    switch (t->state) {
    case T_SLEEP: {
        check_motion(t, now);
        int32_t wait = (int32_t)(t->t_next - now);
        if (wait > 0) {
            hal_sleep_ms((uint32_t)wait, t->parked);
            return;
        }
        bool regular_due = (int32_t)(now - t->t_regular) >= 0;
        if (t->pending_evt != EVT_PERIODIC || regular_due) {
            t->t_regular = now + interval_ms(t);
            t->t_next = t->t_regular;
            start_gnss(t);
        } else {                 /* retry wake-up: nothing new to measure, send the queue */
            t->t_next = t->t_regular;
            t->st.cycles++;
            start_modem(t);
        }
        break;
    }

    case T_GNSS: {
        uint8_t b;
        while (hal_uart_read(PORT_GNSS, &b, 1) > 0) {
            if (nmea_feed(&t->nmea, (char)b, &t->fix) && t->fix.valid
                && t->fix.quality > 0 && t->fix.sats >= 4 && t->fix.hdop_d <= t->cfg->hdop_max_d
                && t->nmea.n_rmc > 0 && t->nmea.n_gga > 0 && nmea_positions_agree(&t->fix)) {
                finish_gnss(t, true);
                return;
            }
        }
        if (now - t->t_phase >= t->cfg->fix_timeout_s * 1000u)
            finish_gnss(t, false);
        break;
    }

    case T_MODEM: {
        modem_status s = modem_poll(&t->modem);
        if (s == MODEM_DONE || s == MODEM_FAILED)
            finish_modem(t, s == MODEM_DONE);
        break;
    }
    }
}
