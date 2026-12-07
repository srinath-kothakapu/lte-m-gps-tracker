/* Tracker firmware for the STM32L432KC. All logic is in lib/tracker.c. */
#include "hal.h"
#include "tracker.h"

void hal_init(void);

static const tracker_cfg cfg = {
    .id = "trk-01",
    .moving_interval_s = 120,     /* every 2 min while riding */
    .parked_interval_s = 3600,    /* every hour while parked */
    .parked_after_s = 300,
    .retry_s = 600,
    .backoff = true,
    .fix_timeout_s = 90,
    .hdop_max_d = 25,
    .modem = {
        .apn = "iot.1nce.net",    /* depends on the SIM card */
        .broker = "broker.example.com",
        .port = 1883,
        .client_id = "trk-01",
        .topic = "trackers/trk-01/pos",
        .rat = RAT_BOTH,          /* LTE-M first, NB-IoT as fallback */
        .attach_timeout_ms = 120000,
        .attach_retry_timeout_ms = 45000,
        .pwrkey_on_ms = 1100,
        .pwrkey_off_ms = 1500,
    },
};

static tracker t;

int main(void)
{
    hal_init();
    tracker_init(&t, &cfg);
    for (;;)
        tracker_poll(&t);
}
