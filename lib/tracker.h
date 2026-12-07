/* Tracker application: when to wake up, get a position and report it.
 *
 *   sleep --timer or motion--> GNSS on, wait for a good fix --> GNSS off
 *         --> modem session: send every queued report --> modem off --> sleep
 *
 * Moving: a report every moving_interval_s. No movement for parked_after_s:
 * one "parked" report, then only every parked_interval_s. While parked the
 * accelerometer interrupt is armed and movement triggers a "motion" report
 * at once (the theft case). Reports that could not be sent stay in the queue
 * and go out with the next session.
 */
#ifndef TRACKER_H
#define TRACKER_H

#include "modem.h"
#include "nmea.h"
#include "report.h"

typedef struct {
    const char *id;
    uint32_t moving_interval_s;
    uint32_t parked_interval_s;
    uint32_t parked_after_s;
    uint32_t retry_s;          /* retry after a failed session while parked, and the
                                  longest backoff after failed sessions */
    bool backoff;              /* after a failed session, wait before switching the modem
                                  on again (positions are still measured and queued) */
    uint32_t fix_timeout_s;
    uint16_t hdop_max_d;       /* accept a fix with HDOP <= this (0.1 units) */
    modem_cfg modem;
} tracker_cfg;

typedef enum { T_SLEEP, T_GNSS, T_MODEM } tracker_state;

typedef struct {
    uint32_t cycles, fixes, no_fix, sessions_ok, sessions_failed, sessions_skipped, sent;
    uint32_t ms_gnss, ms_modem;      /* total on-time */
} tracker_stats;

typedef struct {
    const tracker_cfg *cfg;
    tracker_state state;
    bool parked;
    bool retry_pending;
    uint32_t fails_in_row;
    uint32_t modem_blocked_until; /* backoff: no modem session before this time */
    report_evt pending_evt;
    uint32_t seq;
    uint32_t t_next;          /* next wake-up (hal_ms) */
    uint32_t t_regular;       /* next regular report */
    uint32_t t_phase;         /* start of GNSS or modem phase */
    uint32_t t_last_motion;
    /* time base from GNSS */
    uint32_t unix_ref, unix_ref_ms;
    nmea_parser nmea;
    nmea_fix fix;
    report last_pos;          /* last good position */
    bool have_pos;
    report_queue q;
    modem modem;
    tracker_stats st;
} tracker;

void tracker_init(tracker *t, const tracker_cfg *cfg);
/* one step of the main loop; sleeps inside when there is nothing to do */
void tracker_poll(tracker *t);

#endif
