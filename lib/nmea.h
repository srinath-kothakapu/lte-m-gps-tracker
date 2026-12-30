/* NMEA 0183 parser for the two sentences the tracker needs:
 *   RMC  position, speed, course, date and time, valid flag
 *   GGA  fix quality, satellites in use, HDOP, altitude
 * Talker IDs GP, GN, GL, GA, BD are all accepted. Bytes are fed one at a time,
 * so the parser works straight from a UART buffer. No floating point: angles
 * are stored in micro-degrees, speed in 0.1 km/h, HDOP in 0.1.
 */
#ifndef NMEA_H
#define NMEA_H

#include <stdbool.h>
#include <stdint.h>

#define NMEA_MAX_LEN 96   /* 82 by the standard, some receivers send more */

typedef struct {
    bool valid;             /* RMC status A */
    int32_t lat_ude;        /* micro-degrees, north positive */
    int32_t lon_ude;        /* micro-degrees, east positive */
    uint16_t speed_dkmh;    /* 0.1 km/h */
    uint16_t course_dd;     /* 0.1 degree */
    uint32_t unix_time;     /* from RMC date and time, 0 if unknown */
    uint8_t quality;        /* GGA fix quality, 0 = no fix */
    uint8_t sats;
    uint16_t hdop_d;        /* 0.1 */
    int32_t alt_dm;         /* altitude in 0.1 m */
    int32_t gga_lat_ude;    /* position in GGA, to compare with RMC */
    int32_t gga_lon_ude;
} nmea_fix;

typedef struct {
    char buf[NMEA_MAX_LEN];
    int len;
    bool in_sentence;
    uint32_t n_ok, n_bad_checksum;
    uint32_t n_rmc, n_gga;
} nmea_parser;

void nmea_init(nmea_parser *p);
/* returns true when a complete RMC or GGA sentence updated fix */
bool nmea_feed(nmea_parser *p, char c, nmea_fix *fix);

/* RMC and GGA give the same position, within 0.002 degrees (about 200 m).
 * The NMEA checksum has only 8 bits, so 1 of 256 damaged sentences gets through. */
bool nmea_positions_agree(const nmea_fix *fix);

/* exposed for tests */
bool nmea_checksum_ok(const char *sentence);
uint32_t nmea_unix_time(int year, int month, int day, int h, int m, int s);

#endif
