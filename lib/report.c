#include "report.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void queue_init(report_queue *q)
{
    memset(q, 0, sizeof *q);
}

void queue_push(report_queue *q, const report *r)
{
    if (q->count == QUEUE_LEN) {
        q->head = (q->head + 1) % QUEUE_LEN;
        q->count--;
        q->dropped++;
    }
    q->r[(q->head + q->count) % QUEUE_LEN] = *r;
    q->count++;
}

const report *queue_peek(const report_queue *q, int i)
{
    if (i < 0 || i >= q->count)
        return NULL;
    return &q->r[(q->head + i) % QUEUE_LEN];
}

void queue_pop(report_queue *q, int n)
{
    if (n > q->count)
        n = q->count;
    q->head = (q->head + n) % QUEUE_LEN;
    q->count -= n;
}

/* micro-degrees as "-12.345678" without floating point */
static void fmt_deg(char *out, int size, int32_t ude)
{
    long a = labs((long)ude);
    snprintf(out, (size_t)size, "%s%ld.%06ld", ude < 0 ? "-" : "", a / 1000000, a % 1000000);
}

static const char *evt_name(report_evt e)
{
    switch (e) {
    case EVT_MOTION: return "motion";
    case EVT_PARKED: return "parked";
    case EVT_BOOT:   return "boot";
    default:         return "periodic";
    }
}

int report_json(const report *r, const char *id, int rssi_dbm, char *buf, int size)
{
    char lat[16], lon[16], rssi[16] = "";
    fmt_deg(lat, sizeof lat, r->lat_ude);
    fmt_deg(lon, sizeof lon, r->lon_ude);
    if (rssi_dbm != 0)
        snprintf(rssi, sizeof rssi, ",\"rssi\":%d", rssi_dbm);
    int n = snprintf(buf, (size_t)size,
                     "{\"id\":\"%s\",\"seq\":%lu,\"t\":%lu,\"fix\":%d,\"lat\":%s,\"lon\":%s,"
                     "\"spd\":%u.%u,\"sat\":%u,\"hdop\":%u.%u,\"bat\":%u%s,\"evt\":\"%s\"}",
                     id, (unsigned long)r->seq, (unsigned long)r->t, r->fix ? 1 : 0, lat, lon,
                     r->speed_dkmh / 10u, r->speed_dkmh % 10u, r->sats,
                     r->hdop_d / 10u, r->hdop_d % 10u, r->bat_mv, rssi, evt_name(r->evt));
    return (n < 0 || n >= size) ? -1 : n;
}
