/* Tracker firmware on Linux, for the end-to-end test with sim/modem_sim.py.
 *   tracker_posix <modem pty> <gnss pty> <ctrl pty> <time scale> [broker host] [port]
 * The intervals are shorter than on the real device so a test run stays short.
 */
#include "hal.h"
#include "hal_posix.h"
#include "tracker.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>

static void on_signal(int s) { (void)s; posix_stop = 1; }

int main(int argc, char **argv)
{
    if (argc < 5) {
        fprintf(stderr, "usage: %s modem gnss ctrl scale [broker] [port]\n", argv[0]);
        return 2;
    }
    static tracker_cfg cfg = {
        .id = "trk-01",
        .moving_interval_s = 60,
        .parked_interval_s = 1800,
        .parked_after_s = 180,
        .retry_s = 300,
        .backoff = true,
        .fix_timeout_s = 60,
        .hdop_max_d = 25,
        .modem = {
            .apn = "iot.1nce.net",
            .broker = "localhost",
            .port = 1883,
            .client_id = "trk-01",
            .topic = "trackers/trk-01/pos",
            .rat = RAT_BOTH,
            .attach_timeout_ms = 60000,
            .attach_retry_timeout_ms = 30000,
            .pwrkey_on_ms = 1100,   /* datasheet minimum plus margin */
            .pwrkey_off_ms = 1500,
        },
    };
    const char *bo = getenv("BACKOFF");
    if (bo && bo[0] == '0') {
        cfg.backoff = false;   /* the first version, for the before/after comparison */
        cfg.modem.attach_retry_timeout_ms = 0;
    }
    if (argc > 5) cfg.modem.broker = argv[5];
    if (argc > 6) cfg.modem.port = atoi(argv[6]);
    if (posix_hal_open(argv[1], argv[2], argv[3], atof(argv[4])) != 0)
        return 1;
    signal(SIGTERM, on_signal);
    signal(SIGINT, on_signal);

    static tracker t;
    tracker_init(&t, &cfg);
    while (!posix_stop)
        tracker_poll(&t);

    printf("STATS cycles=%lu fixes=%lu no_fix=%lu sessions_ok=%lu sessions_failed=%lu sent=%lu "
           "skipped=%lu queued=%d dropped=%lu gnss_ms=%lu modem_ms=%lu\n",
           (unsigned long)t.st.cycles, (unsigned long)t.st.fixes, (unsigned long)t.st.no_fix,
           (unsigned long)t.st.sessions_ok, (unsigned long)t.st.sessions_failed,
           (unsigned long)t.st.sent, (unsigned long)t.st.sessions_skipped, t.q.count, (unsigned long)t.q.dropped,
           (unsigned long)t.st.ms_gnss, (unsigned long)t.st.ms_modem);
    return 0;
}
