/* Feeds stdin to the firmware's NMEA parser and prints the fix after every RMC and GGA.
 * Used by tools/real_logs.py. */
#include <stdio.h>

#include "nmea.h"

int main(void)
{
    nmea_parser p;
    nmea_fix f = {0};
    uint32_t n_rmc = 0;
    int c;
    nmea_init(&p);
    while ((c = getchar()) != EOF) {
        if (!nmea_feed(&p, (char)c, &f))
            continue;
        printf("%c,%d,%ld,%ld,%u,%lu,%u,%u,%u,%ld\n", p.n_rmc > n_rmc ? 'R' : 'G', f.valid,
               (long)f.lat_ude, (long)f.lon_ude, f.speed_dkmh, (unsigned long)f.unix_time,
               f.quality, f.sats, f.hdop_d, (long)f.alt_dm);
        n_rmc = p.n_rmc;
    }
    return 0;
}
