/* Unit and integration tests for lib/, run on the PC with the fake HAL. */
#include "at.h"
#include "fake_hal.h"
#include "hal.h"
#include "modem.h"
#include "nmea.h"
#include "report.h"
#include "tracker.h"

#include <stdio.h>
#include <string.h>

static int n_checks, n_failed;
#define CHECK(c) do { n_checks++; if (!(c)) { n_failed++; \
    printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)
#define CHECK_EQ(a, b) do { long long a_ = (long long)(a), b_ = (long long)(b); n_checks++; \
    if (a_ != b_) { n_failed++; printf("  FAIL %s:%d: %s = %lld, expected %lld\n", \
    __FILE__, __LINE__, #a, a_, b_); } } while (0)
#define TEST(name) static void name(void)
#define RUN(name) do { fake_reset(); printf("%s\n", #name); name(); } while (0)

static const char RMC[] = "$GNRMC,123519.00,A,4900.74070,N,00824.25926,E,8.100,84.4,071226,,,A*71";
static const char GGA[] = "$GNGGA,123519.00,4900.74070,N,00824.25926,E,1,08,0.9,115.3,M,47.9,M,,*7F";
static const char RMC_V[] = "$GPRMC,000000.00,V,,,,,,,,,,N*7D";
static const char GGA_0[] = "$GPGGA,000000.00,,,,,0,00,99.9,,,,,,*5F";
static const char RMC_SW[] = "$GNRMC,235959.00,A,3351.12340,S,15112.56780,W,0.000,,311224,,,A*6D";
static const char GGA_BAD_HDOP[] = "$GNGGA,123520.00,4900.74070,N,00824.25926,E,1,03,3.5,115.3,M,47.9,M,,*71";

static bool feed(nmea_parser *p, const char *s, nmea_fix *f)
{
    bool r = false;
    for (; *s; s++) r |= nmea_feed(p, *s, f);
    r |= nmea_feed(p, '\r', f);
    nmea_feed(p, '\n', f);
    return r;
}

/* ---------- NMEA ---------- */

TEST(nmea_checksum)
{
    CHECK(nmea_checksum_ok(RMC));
    CHECK(nmea_checksum_ok(GGA));
    CHECK(!nmea_checksum_ok("$GNRMC,123519.00,A,4900.74070,N,00824.25926,E,8.100,84.4,071226,,,A*72"));
    CHECK(!nmea_checksum_ok("$GNRMC,123519.00,A*"));
    CHECK(!nmea_checksum_ok("GNRMC,123519.00,A*00"));
}

TEST(nmea_time)
{
    CHECK_EQ(nmea_unix_time(1970, 1, 1, 0, 0, 0), 0);
    CHECK_EQ(nmea_unix_time(2000, 3, 1, 0, 0, 0), 951868800);
    CHECK_EQ(nmea_unix_time(2026, 12, 7, 12, 35, 19), 1796646919);
}

TEST(nmea_rmc_gga)
{
    nmea_parser p;
    nmea_fix f = {0};
    nmea_init(&p);
    CHECK(feed(&p, RMC, &f));
    CHECK(f.valid);
    CHECK_EQ(f.lat_ude, 49012345);
    CHECK_EQ(f.lon_ude, 8404321);
    CHECK_EQ(f.speed_dkmh, 150);        /* 8.1 kn = 15.0 km/h */
    CHECK_EQ(f.course_dd, 844);
    CHECK_EQ(f.unix_time, 1796646919);
    CHECK(feed(&p, GGA, &f));
    CHECK_EQ(f.quality, 1);
    CHECK_EQ(f.sats, 8);
    CHECK_EQ(f.hdop_d, 9);
    CHECK_EQ(f.alt_dm, 1153);
}

TEST(nmea_south_west)
{
    nmea_parser p;
    nmea_fix f = {0};
    nmea_init(&p);
    CHECK(feed(&p, RMC_SW, &f));
    CHECK_EQ(f.lat_ude, -33852057);
    CHECK_EQ(f.lon_ude, -151209463);
    CHECK_EQ(f.unix_time, 1735689599);
    CHECK_EQ(f.speed_dkmh, 0);
}

/* Two sentences from a real Telit HE910 modem after the GPS week rollover of
 * 6 April 2019 (gpsd test/daemon/april6_2019.log): year "-1", then year 99. */
TEST(nmea_real_modem_wrong_date)
{
    nmea_parser p;
    nmea_fix f = {0};
    nmea_init(&p);
    CHECK(feed(&p, "$GPRMC,000231.099,A,4829.0005,N,00022.0015,E,0.15,212.28,2208-1,,,A*73", &f));
    CHECK(f.valid);
    CHECK_EQ(f.lat_ude, 48483342);
    CHECK_EQ(f.unix_time, 0);
    CHECK(feed(&p, "$GPRMC,000231.42,A,4829.0005,N,00022.0016,E,0.16,212.28,220899,,,A*59", &f));
    CHECK_EQ(f.unix_time, 935280151);   /* 1999-08-22, the tracker does not use it */
    CHECK(feed(&p, "$GPRMC,250231.00,A,4829.0005,N,00022.0016,E,0.16,212.28,220826,,,A*5C", &f));
    CHECK_EQ(f.unix_time, 0);
}

TEST(nmea_no_fix_and_garbage)
{
    nmea_parser p;
    nmea_fix f = {0};
    nmea_init(&p);
    CHECK(feed(&p, RMC_V, &f));
    CHECK(!f.valid);
    CHECK(feed(&p, GGA_0, &f));
    CHECK_EQ(f.quality, 0);
    CHECK_EQ(f.hdop_d, 999);
    /* broken checksum, other sentence types, noise and an over-long line */
    CHECK(!feed(&p, "$GNRMC,123519.00,A,4900.74070,N,00824.25926,E,8.100,84.4,071226,,,A*00", &f));
    CHECK(!f.valid);
    CHECK(!feed(&p, "$GNGSV,1,1,00*67", &f));
    CHECK(!feed(&p, "\x01\xff garbage", &f));
    char longline[200];
    memset(longline, 'A', sizeof longline - 1);
    longline[0] = '$';
    longline[sizeof longline - 1] = '\0';
    CHECK(!feed(&p, longline, &f));
    CHECK(feed(&p, RMC, &f));   /* recovers */
    CHECK(f.valid);
    CHECK_EQ(p.n_bad_checksum, 1);
}

/* ---------- reports ---------- */

TEST(report_json_format)
{
    report r = {0};
    r.seq = 7; r.t = 1796646919; r.fix = true;
    r.lat_ude = -33852057; r.lon_ude = 8004321; r.speed_dkmh = 153; r.sats = 9; r.hdop_d = 12;
    r.bat_mv = 3912; r.evt = EVT_MOTION;
    char buf[256];
    int n = report_json(&r, "trk-01", -85, buf, sizeof buf);
    CHECK(n > 0);
    CHECK(strcmp(buf, "{\"id\":\"trk-01\",\"seq\":7,\"t\":1796646919,\"fix\":1,\"lat\":-33.852057,"
                      "\"lon\":8.004321,\"spd\":15.3,\"sat\":9,\"hdop\":1.2,\"bat\":3912,"
                      "\"rssi\":-85,\"evt\":\"motion\"}") == 0);
    CHECK_EQ(report_json(&r, "trk-01", 0, buf, 40), -1);   /* too small */
    r.lat_ude = -500000;   /* -0.5: the sign must not get lost */
    report_json(&r, "x", 0, buf, sizeof buf);
    CHECK(strstr(buf, "\"lat\":-0.500000") != NULL);
    CHECK(strstr(buf, "rssi") == NULL);
}

TEST(queue_order_and_overflow)
{
    report_queue q;
    queue_init(&q);
    report r = {0};
    for (int i = 1; i <= QUEUE_LEN + 3; i++) {
        r.seq = (uint32_t)i;
        queue_push(&q, &r);
    }
    CHECK_EQ(q.count, QUEUE_LEN);
    CHECK_EQ(q.dropped, 3);
    CHECK_EQ(queue_peek(&q, 0)->seq, 4);
    CHECK_EQ(queue_peek(&q, QUEUE_LEN - 1)->seq, QUEUE_LEN + 3);
    queue_pop(&q, 2);
    CHECK_EQ(queue_peek(&q, 0)->seq, 6);
    CHECK(queue_peek(&q, QUEUE_LEN - 2) == NULL);
}

/* ---------- AT client ---------- */

static char urc_seen[128];
static void urc_cb(void *ctx, const char *l) { (void)ctx; snprintf(urc_seen, sizeof urc_seen, "%s", l); }

static at_result wait(at_client *c)
{
    at_result r;
    while ((r = at_poll(c)) == AT_BUSY) {}
    return r;
}

TEST(at_ok_error_timeout)
{
    at_client c;
    at_init(&c, PORT_MODEM, urc_cb, NULL);
    at_send(&c, "AT+CSQ", 1000);
    CHECK(strcmp(fake_tx(PORT_MODEM), "AT+CSQ\r") == 0);
    fake_rx(PORT_MODEM, "\r\n+CSQ: 18,99\r\n\r\nOK\r\n");
    CHECK_EQ(wait(&c), AT_OK);
    CHECK(at_find(&c, "+CSQ: ") != NULL);
    CHECK(strcmp(at_find(&c, "+CSQ: "), "+CSQ: 18,99") == 0);

    at_send(&c, "AT+CPIN?", 1000);
    fake_rx(PORT_MODEM, "\r\n+CME ERROR: 10\r\n");
    CHECK_EQ(wait(&c), AT_ERROR);

    uint32_t t0 = fake_now();
    at_send(&c, "AT", 500);
    CHECK_EQ(wait(&c), AT_TIMEOUT);
    CHECK(fake_now() - t0 >= 500);
}

TEST(at_urc_and_prompt)
{
    at_client c;
    at_init(&c, PORT_MODEM, urc_cb, NULL);
    urc_seen[0] = '\0';
    fake_rx(PORT_MODEM, "\r\n+CEREG: 5\r\n");
    at_poll(&c);
    CHECK(strcmp(urc_seen, "+CEREG: 5") == 0);

    /* final URC after OK */
    at_send_wait_urc(&c, "AT+CNACT=0,1", "+APP PDP: 0,ACTIVE", 5000);
    fake_rx(PORT_MODEM, "\r\nOK\r\n");
    CHECK_EQ(at_poll(&c), AT_BUSY);
    fake_rx(PORT_MODEM, "\r\n+APP PDP: 0,ACTIVE\r\n");
    CHECK_EQ(wait(&c), AT_URC_DONE);

    at_send_prompt(&c, "AT+SMPUB=\"t\",5,1,0", 1000);
    fake_rx(PORT_MODEM, "\r\n>");
    CHECK_EQ(wait(&c), AT_PROMPT);
    at_send_data(&c, "hello", 5, 1000);
    fake_rx(PORT_MODEM, "\r\nOK\r\n\r\n+SMSTATE: 1\r\n");
    CHECK_EQ(wait(&c), AT_OK);
    at_poll(&c);   /* the line after OK was kept and is handled as URC */
    CHECK(strcmp(urc_seen, "+SMSTATE: 1") == 0);
}

/* ---------- modem session ---------- */

static const modem_cfg MCFG = {
    .apn = "iot.example", .broker = "broker.example", .port = 1883,
    .client_id = "trk-01", .topic = "trackers/trk-01/pos", .rat = RAT_BOTH,
    .attach_timeout_ms = 60000, .attach_retry_timeout_ms = 30000,
    .pwrkey_on_ms = 1000, .pwrkey_off_ms = 1500,
};

static void modem_happy_rules(void)
{
    fake_modem_enable(true);
    fake_modem_rule("AT", "\r\nOK\r\n", -1);
    fake_modem_rule("AT+CPIN?", "\r\n+CPIN: READY\r\n\r\nOK\r\n", -1);
    fake_modem_rule("AT+CEREG?", "\r\n+CEREG: 0,2\r\n\r\nOK\r\n", -1);
    fake_modem_rule("AT+CEREG?", "\r\n+CEREG: 0,1\r\n\r\nOK\r\n", -1);
    fake_modem_rule("AT+CSQ", "\r\n+CSQ: 14,99\r\n\r\nOK\r\n", -1);
    fake_modem_rule("AT+CNACT=0,1", "\r\nOK\r\n\r\n+APP PDP: 0,ACTIVE\r\n", -1);
    fake_modem_rule("AT+SMPUB=", "\r\n>", -1);
    fake_modem_rule("AT+CPOWD=1", "\r\nNORMAL POWER DOWN\r\n", -1);
}

static int to_send;
static int next_cb(void *ctx, char *buf, int size, int rssi)
{
    (void)ctx;
    if (to_send == 0) return 0;
    return snprintf(buf, (size_t)size, "{\"n\":%d,\"rssi\":%d}", to_send, rssi);
}
static int sent_count;
static void sent_cb(void *ctx) { (void)ctx; to_send--; sent_count++; }

static modem_status run_modem(modem *m)
{
    modem_status s;
    while ((s = modem_poll(m)) == MODEM_BUSY) {}
    return s;
}

TEST(modem_session_ok)
{
    modem m;
    modem_happy_rules();
    modem_init(&m, &MCFG);
    to_send = 3; sent_count = 0;
    modem_start(&m, false, next_cb, sent_cb, NULL);
    CHECK_EQ(run_modem(&m), MODEM_DONE);
    CHECK_EQ(sent_count, 3);
    CHECK_EQ(m.rssi_dbm, -85);   /* CSQ 14 -> -113 + 28 */
    CHECK_EQ(fake_pwrkey_presses(), 1);
    CHECK(!fake_pwrkey());
    const char *tx = fake_tx(PORT_MODEM);
    CHECK(strstr(tx, "AT+CMNB=3\r") != NULL);
    CHECK(strstr(tx, "AT+CNCFG=0,1,\"iot.example\"\r") != NULL);
    CHECK(strstr(tx, "AT+SMCONF=\"URL\",\"broker.example\",1883\r") != NULL);
    CHECK(strstr(tx, "AT+SMPUB=\"trackers/trk-01/pos\",18,1,0\r") != NULL);
    CHECK(strstr(fake_modem_payloads(), "{\"n\":3,\"rssi\":-85}\n{\"n\":2,") != NULL);
    /* closes in the right order and switches the modem off */
    const char *disc = strstr(tx, "AT+SMDISC"), *off = strstr(tx, "AT+CNACT=0,0"), *pw = strstr(tx, "AT+CPOWD=1");
    CHECK(disc && off && pw && disc < off && off < pw);
    CHECK(m.ms_boot >= 1000);   /* PWRKEY press */
}

TEST(modem_no_network)
{
    modem m;
    modem_happy_rules();
    fake_modem_rule("AT+CEREG?", "\r\n+CEREG: 0,2\r\n\r\nOK\r\n", -1);  /* searching forever */
    modem_init(&m, &MCFG);
    to_send = 2; sent_count = 0;
    modem_start(&m, false, next_cb, sent_cb, NULL);
    uint32_t t0 = fake_now();
    CHECK_EQ(run_modem(&m), MODEM_FAILED);
    CHECK(strcmp(m.fail_step, "attach") == 0);
    CHECK_EQ(sent_count, 0);
    CHECK(fake_now() - t0 >= 60000);
    CHECK(fake_now() - t0 < 66000);
    /* asked about every 2 s, not in a busy loop */
    CHECK(fake_modem_count("AT+CEREG") >= 28 && fake_modem_count("AT+CEREG") <= 32);
    CHECK(strstr(fake_tx(PORT_MODEM), "AT+CPOWD=1") != NULL);    /* still switched off */
    CHECK(strstr(fake_tx(PORT_MODEM), "AT+SMCONN") == NULL);

    /* a retry after a failed session gives up sooner */
    fake_tx_clear(PORT_MODEM);
    modem_start(&m, true, next_cb, sent_cb, NULL);
    t0 = fake_now();
    CHECK_EQ(run_modem(&m), MODEM_FAILED);
    CHECK(fake_now() - t0 < 36000);
}

TEST(modem_publish_error_closes_mqtt)
{
    modem m;
    modem_happy_rules();
    fake_modem_rule("AT+SMPUB=", "\r\n>", 1);
    fake_modem_rule("AT+SMPUB=", "\r\nERROR\r\n", -1);
    fake_modem_rule("AT+SMPUB=", "\r\n>", 1);   /* newest wins: first publish works */
    modem_init(&m, &MCFG);
    to_send = 3; sent_count = 0;
    modem_start(&m, false, next_cb, sent_cb, NULL);
    CHECK_EQ(run_modem(&m), MODEM_FAILED);
    CHECK_EQ(sent_count, 1);
    CHECK(strcmp(m.fail_step, "publish") == 0);
    CHECK(strstr(fake_tx(PORT_MODEM), "AT+SMDISC") != NULL);
}

TEST(modem_power_down_fallback)
{
    modem m;
    modem_happy_rules();
    fake_modem_rule("AT+CPOWD=1", "\r\nERROR\r\n", -1);
    modem_init(&m, &MCFG);
    to_send = 1; sent_count = 0;
    modem_start(&m, false, next_cb, sent_cb, NULL);
    CHECK_EQ(run_modem(&m), MODEM_DONE);   /* reports were sent */
    CHECK_EQ(fake_pwrkey_presses(), 2);    /* second press switches it off */
    CHECK(!fake_pwrkey());
}

TEST(modem_not_answering)
{
    modem m;
    fake_modem_enable(true);                /* no rules: silent modem */
    modem_init(&m, &MCFG);
    to_send = 1; sent_count = 0;
    modem_start(&m, false, next_cb, sent_cb, NULL);
    CHECK_EQ(run_modem(&m), MODEM_FAILED);
    CHECK(strcmp(m.fail_step, "sync") == 0);
    CHECK_EQ(fake_pwrkey_presses(), 1);    /* no second press: it might switch the modem on */
}

/* ---------- tracker ---------- */

static const tracker_cfg TCFG = {
    .id = "trk-01", .moving_interval_s = 120, .parked_interval_s = 3600,
    .parked_after_s = 300, .retry_s = 600, .backoff = true, .fix_timeout_s = 60, .hdop_max_d = 25,
    .modem = {
        .apn = "iot.example", .broker = "broker.example", .port = 1883,
        .client_id = "trk-01", .topic = "trackers/trk-01/pos", .rat = RAT_BOTH,
        .attach_timeout_ms = 60000, .attach_retry_timeout_ms = 30000,
        .pwrkey_on_ms = 1000, .pwrkey_off_ms = 1500,
    },
};

static const char *const GOOD[] = { RMC_V, GGA_0, RMC_V, GGA_0, GGA_BAD_HDOP, RMC, GGA, RMC, GGA };
static const char *const NOFIX[] = { RMC_V, GGA_0 };

static void run_until(tracker *t, uint32_t ms)
{
    while (fake_now() < ms) tracker_poll(t);
}

TEST(tracker_first_report)
{
    tracker t;
    modem_happy_rules();
    fake_gnss_script(GOOD, 9);
    tracker_init(&t, &TCFG);
    run_until(&t, 100000);
    CHECK_EQ(t.st.fixes, 1);
    CHECK_EQ(t.st.sent, 1);
    CHECK(!fake_gnss_on());
    const char *p = fake_modem_payloads();
    CHECK(strstr(p, "\"seq\":1,") != NULL);
    CHECK(strstr(p, "\"evt\":\"boot\"") != NULL);
    CHECK(strstr(p, "\"lat\":49.012345,\"lon\":8.404321") != NULL);
    CHECK(strstr(p, "\"t\":1796646919") != NULL);
    CHECK(strstr(p, "\"sat\":8,\"hdop\":0.9") != NULL);   /* not the HDOP 3.5 fix */
}

/* the position is good, the date is from before the week rollover */
TEST(tracker_ignores_wrong_date)
{
    static const char *const s[] = {
        "$GPRMC,000231.42,A,4829.0005,N,00022.0016,E,0.16,212.28,220899,,,A*59",
        "$GPGGA,000231.42,4829.0005,N,00022.0016,E,1,08,0.9,115.3,M,47.9,M,,*62" };
    tracker t;
    modem_happy_rules();
    fake_gnss_script(s, 2);
    tracker_init(&t, &TCFG);
    run_until(&t, 100000);
    CHECK_EQ(t.st.sent, 1);
    CHECK(strstr(fake_modem_payloads(), "\"fix\":1") != NULL);
    CHECK(strstr(fake_modem_payloads(), "\"t\":0,") != NULL);
}

/* RMC with a correct checksum but a position far away from GGA: damaged, not used */
TEST(tracker_rmc_and_gga_disagree)
{
    static const char *const s[] = {
        "$GNRMC,123519.00,A,4800.74070,N,00824.25926,E,8.100,84.4,071226,,,A*70", GGA, RMC, GGA };
    tracker t;
    modem_happy_rules();
    fake_gnss_script(s, 4);
    tracker_init(&t, &TCFG);
    run_until(&t, 100000);
    CHECK_EQ(t.st.fixes, 1);
    CHECK(strstr(fake_modem_payloads(), "\"lat\":49.012345,") != NULL);
}

TEST(tracker_moving_then_parked)
{
    tracker t;
    modem_happy_rules();
    fake_gnss_script(GOOD, 9);
    tracker_init(&t, &TCFG);
    /* moving for 10 minutes: motion seen at every wake-up */
    while (fake_now() < 600000) { fake_motion(); tracker_poll(&t); }
    CHECK(!t.parked);
    CHECK(t.st.sent >= 5 && t.st.sent <= 6);   /* every 2 min */
    run_until(&t, 600000 + 400000);           /* 400 s without motion */
    CHECK(t.parked);
    CHECK(strstr(fake_modem_payloads(), "\"evt\":\"parked\"") != NULL);
    uint32_t sent = t.st.sent;
    run_until(&t, 600000 + 400000 + 3000000);  /* 50 min parked: no report */
    CHECK_EQ(t.st.sent, sent);
    run_until(&t, 600000 + 400000 + 3700000);  /* hourly report */
    CHECK_EQ(t.st.sent, sent + 1);
    CHECK(fake_sleep_total() > 3000000);
}

TEST(tracker_motion_alarm)
{
    tracker t;
    modem_happy_rules();
    fake_gnss_script(GOOD, 9);
    tracker_init(&t, &TCFG);
    run_until(&t, 400000);            /* boot report, then parked */
    CHECK(t.parked);
    uint32_t sent = t.st.sent;
    fake_motion();
    uint32_t t_motion = fake_now();
    while (t.st.sent == sent) tracker_poll(&t);
    CHECK(!t.parked);
    CHECK(fake_now() - t_motion < 30000);   /* motion report within 30 s */
    const char *p = fake_modem_payloads();
    CHECK(strstr(p + strlen(p) - 80, "\"evt\":\"motion\"") != NULL);
}

TEST(tracker_no_fix_sends_last_position)
{
    tracker t;
    modem_happy_rules();
    fake_gnss_script(GOOD, 9);
    tracker_init(&t, &TCFG);
    while (fake_now() < 100000) { fake_motion(); tracker_poll(&t); }
    fake_gnss_script(NOFIX, 2);       /* e.g. bike in a garage */
    while (fake_now() < 250000) { fake_motion(); tracker_poll(&t); }
    CHECK_EQ(t.st.no_fix, 1);
    const char *p = fake_modem_payloads();
    const char *last = strstr(p, "\"seq\":2,");
    CHECK(last && strstr(last, "\"fix\":0,\"lat\":49.012345") != NULL);
}

TEST(tracker_queue_through_coverage_gap)
{
    tracker t;
    modem_happy_rules();
    fake_gnss_script(GOOD, 9);
    tracker_init(&t, &TCFG);
    while (fake_now() < 100000) { fake_motion(); tracker_poll(&t); }   /* report 1 sent */
    fake_modem_rule("AT+CEREG?", "\r\n+CEREG: 0,2\r\n\r\nOK\r\n", -1);  /* no coverage */
    while (fake_now() < 500000) { fake_motion(); tracker_poll(&t); }
    /* reports every 2 min, but after a failed search the modem waits
     * 2, then 4 min before it searches again (backoff) */
    CHECK_EQ(t.st.sessions_failed, 2);
    CHECK(t.st.sessions_skipped >= 1);
    int queued = t.q.count;
    CHECK(queued >= 3);
    fake_modem_rule("AT+CEREG?", "\r\n+CEREG: 0,5\r\n\r\nOK\r\n", -1);  /* roaming, back */
    while (fake_now() < 1000000) { fake_motion(); tracker_poll(&t); }
    CHECK_EQ(t.q.count, 0);
    /* every sequence number arrived exactly once and in order */
    const char *p = fake_modem_payloads();
    char key[24];
    const char *prev = p;
    for (uint32_t s = 1; s <= t.seq; s++) {
        snprintf(key, sizeof key, "\"seq\":%lu,", (unsigned long)s);
        const char *f = strstr(p, key);
        CHECK(f != NULL && f >= prev);
        if (f) { CHECK(strstr(f + 1, key) == NULL); prev = f; }
    }
}

TEST(tracker_motion_ignores_backoff)
{
    tracker t;
    modem_happy_rules();
    fake_modem_rule("AT+CEREG?", "\r\n+CEREG: 0,2\r\n\r\nOK\r\n", -1);  /* no coverage */
    fake_gnss_script(GOOD, 9);
    tracker_init(&t, &TCFG);
    run_until(&t, 400000);
    CHECK(t.parked);
    CHECK(t.fails_in_row > 0);
    uint32_t failed = t.st.sessions_failed;
    fake_motion();          /* theft: try at once, even during backoff */
    run_until(&t, fake_now() + 70000);
    CHECK_EQ(t.st.sessions_failed, failed + 1);
}

TEST(tracker_no_backoff_when_modem_silent)
{
    tracker t;
    fake_modem_enable(true);         /* modem does not answer at all */
    fake_gnss_script(GOOD, 9);
    tracker_init(&t, &TCFG);
    while (fake_now() < 300000) { fake_motion(); tracker_poll(&t); }
    CHECK_EQ(t.fails_in_row, 0);
    CHECK_EQ(t.st.sessions_skipped, 0);   /* tried again with every report */
    CHECK(t.st.sessions_failed >= 2);
    modem_happy_rules();                  /* modem answers again */
    while (fake_now() < 450000) { fake_motion(); tracker_poll(&t); }
    CHECK_EQ(t.q.count, 0);
}

int main(void)
{
    RUN(nmea_checksum);
    RUN(nmea_time);
    RUN(nmea_rmc_gga);
    RUN(nmea_south_west);
    RUN(nmea_real_modem_wrong_date);
    RUN(nmea_no_fix_and_garbage);
    RUN(report_json_format);
    RUN(queue_order_and_overflow);
    RUN(at_ok_error_timeout);
    RUN(at_urc_and_prompt);
    RUN(modem_session_ok);
    RUN(modem_no_network);
    RUN(modem_publish_error_closes_mqtt);
    RUN(modem_power_down_fallback);
    RUN(modem_not_answering);
    RUN(tracker_first_report);
    RUN(tracker_ignores_wrong_date);
    RUN(tracker_rmc_and_gga_disagree);
    RUN(tracker_moving_then_parked);
    RUN(tracker_motion_alarm);
    RUN(tracker_no_fix_sends_last_position);
    RUN(tracker_queue_through_coverage_gap);
    RUN(tracker_motion_ignores_backoff);
    RUN(tracker_no_backoff_when_modem_silent);
    printf("\n%d checks, %d failed\n", n_checks, n_failed);
    return n_failed ? 1 : 0;
}
