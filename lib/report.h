/* One position report, the queue that keeps reports while there is no
 * network, and the JSON payload that goes over MQTT.
 */
#ifndef REPORT_H
#define REPORT_H

#include <stdbool.h>
#include <stdint.h>

typedef enum { EVT_PERIODIC = 0, EVT_MOTION, EVT_PARKED, EVT_BOOT } report_evt;

typedef struct {
    uint32_t seq;
    uint32_t t;          /* unix time */
    int32_t lat_ude, lon_ude;
    uint16_t speed_dkmh;
    uint16_t hdop_d;
    uint8_t sats;
    bool fix;            /* false: position is the last known one */
    uint16_t bat_mv;
    report_evt evt;
} report;

#define QUEUE_LEN 32

typedef struct {
    report r[QUEUE_LEN];
    int head, count;
    uint32_t dropped;    /* oldest reports overwritten because the queue was full */
} report_queue;

void queue_init(report_queue *q);
void queue_push(report_queue *q, const report *r);   /* drops the oldest if full */
const report *queue_peek(const report_queue *q, int i); /* i = 0 is the oldest */
void queue_pop(report_queue *q, int n);

/* writes JSON, returns length or -1 if buf is too small.
 * rssi_dbm = 0 means unknown and is left out. */
int report_json(const report *r, const char *id, int rssi_dbm, char *buf, int size);

#endif
