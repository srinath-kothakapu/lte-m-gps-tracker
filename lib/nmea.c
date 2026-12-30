#include "nmea.h"

#include <string.h>

void nmea_init(nmea_parser *p)
{
    memset(p, 0, sizeof *p);
}

static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

/* sentence starts with '$' and ends with "*HH" */
bool nmea_checksum_ok(const char *s)
{
    if (*s != '$')
        return false;
    uint8_t sum = 0;
    s++;
    while (*s && *s != '*')
        sum ^= (uint8_t)*s++;
    if (*s != '*' || !s[1] || !s[2])   /* a cut-off sentence must not be read past its end */
        return false;
    int hi = hexval(s[1]), lo = hexval(s[2]);
    if (hi < 0 || lo < 0 || s[3] != '\0')
        return false;
    return sum == (uint8_t)(hi * 16 + lo);
}

/* days since 1970-01-01, algorithm by Howard Hinnant (days_from_civil) */
uint32_t nmea_unix_time(int y, int m, int d, int hh, int mm, int ss)
{
    y -= m <= 2;
    int era = y / 400;
    int yoe = y - era * 400;
    int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    int32_t days = era * 146097 + doe - 719468;
    return (uint32_t)days * 86400u + (uint32_t)(hh * 3600 + mm * 60 + ss);
}

/* split a sentence (without $ and checksum) at commas, in place */
static int split(char *s, char **f, int max)
{
    int n = 0;
    f[n++] = s;
    while (*s && n < max) {
        if (*s == ',') {
            *s = '\0';
            f[n++] = s + 1;
        }
        s++;
    }
    return n;
}

/* fixed-point number "123.4567" -> value * 10^dec, returns false if empty */
static bool parse_fixed(const char *s, int dec, int64_t *out)
{
    if (!*s)
        return false;
    bool neg = false;
    if (*s == '-') { neg = true; s++; }
    int64_t v = 0;
    int frac = -1;
    for (; *s; s++) {
        if (*s == '.') { frac = 0; continue; }
        if (*s < '0' || *s > '9') return false;
        if (frac >= 0) {
            if (frac >= dec) continue;  /* more digits than needed, cut */
            frac++;
        }
        v = v * 10 + (*s - '0');
    }
    if (frac < 0) frac = 0;
    for (; frac < dec; frac++) v *= 10;
    *out = neg ? -v : v;
    return true;
}

/* "ddmm.mmmm" or "dddmm.mmmm" plus hemisphere -> micro-degrees */
static bool parse_angle(const char *v, const char *hemi, int32_t *out)
{
    int64_t x;   /* ddmm.mmmmmm * 1e6 */
    if (!parse_fixed(v, 6, &x) || !*hemi)
        return false;
    int64_t deg = x / 100000000;            /* the part before the minutes */
    int64_t min_e6 = x - deg * 100000000;   /* minutes * 1e6 */
    int64_t ude = deg * 1000000 + (min_e6 + 30) / 60;  /* round to micro-degrees */
    if (*hemi == 'S' || *hemi == 'W')
        ude = -ude;
    *out = (int32_t)ude;
    return true;
}

static int two(const char *s) { return (s[0] - '0') * 10 + (s[1] - '0'); }

/* "hhmmss" or "hhmmss.ss" and "ddmmyy" -> unix time, 0 if one of them is not possible.
 * A checksum doesn't help here: some receivers send a broken date with a correct one. */
static uint32_t parse_time(const char *hms, const char *dmy)
{
    if (strlen(hms) < 6 || strlen(dmy) != 6)
        return 0;
    for (int i = 0; i < 6; i++)
        if (hms[i] < '0' || hms[i] > '9' || dmy[i] < '0' || dmy[i] > '9')
            return 0;
    int d = two(dmy), m = two(dmy + 2);
    if (d < 1 || d > 31 || m < 1 || m > 12 || two(hms) > 23 || two(hms + 2) > 59 || two(hms + 4) > 60)
        return 0;
    int y = two(dmy + 4);
    y += y >= 80 ? 1900 : 2000;   /* GPS started in 1980 */
    return nmea_unix_time(y, m, d, two(hms), two(hms + 2), two(hms + 4));
}

static bool parse_rmc(char **f, int n, nmea_fix *fix)
{
    /* RMC,time,status,lat,N,lon,E,speed_kn,course,date,... */
    if (n < 10)
        return false;
    fix->valid = f[2][0] == 'A';
    if (!fix->valid)
        return true;
    if (!parse_angle(f[3], f[4], &fix->lat_ude) || !parse_angle(f[5], f[6], &fix->lon_ude)) {
        fix->valid = false;
        return true;
    }
    int64_t kn_e3;
    if (parse_fixed(f[7], 3, &kn_e3))
        fix->speed_dkmh = (uint16_t)((kn_e3 * 1852 / 1000 + 50) / 100);  /* 1 kn = 1.852 km/h */
    int64_t c;
    if (parse_fixed(f[8], 1, &c))
        fix->course_dd = (uint16_t)c;
    fix->unix_time = parse_time(f[1], f[9]);
    return true;
}

static bool parse_gga(char **f, int n, nmea_fix *fix)
{
    /* GGA,time,lat,N,lon,E,quality,sats,hdop,alt,M,... */
    if (n < 10)
        return false;
    if (!parse_angle(f[2], f[3], &fix->gga_lat_ude) || !parse_angle(f[4], f[5], &fix->gga_lon_ude))
        fix->gga_lat_ude = fix->gga_lon_ude = INT32_MAX;
    fix->quality = (uint8_t)(f[6][0] ? f[6][0] - '0' : 0);
    int64_t v;
    fix->sats = parse_fixed(f[7], 0, &v) ? (uint8_t)v : 0;
    fix->hdop_d = parse_fixed(f[8], 1, &v) ? (uint16_t)v : 999;
    if (parse_fixed(f[9], 1, &v))
        fix->alt_dm = (int32_t)v;
    return true;
}

bool nmea_positions_agree(const nmea_fix *f)
{
    int64_t dlat = (int64_t)f->lat_ude - f->gga_lat_ude;
    int64_t dlon = (int64_t)f->lon_ude - f->gga_lon_ude;
    return dlat > -2000 && dlat < 2000 && dlon > -2000 && dlon < 2000;
}

static bool handle(nmea_parser *p, nmea_fix *fix)
{
    if (!nmea_checksum_ok(p->buf)) {
        p->n_bad_checksum++;
        return false;
    }
    p->n_ok++;
    *strchr(p->buf, '*') = '\0';
    char *f[20];
    int n = split(p->buf + 1, f, 20);
    if (strlen(f[0]) != 5)
        return false;
    const char *type = f[0] + 2;   /* skip the talker ID */
    if (strcmp(type, "RMC") == 0) {
        p->n_rmc++;
        return parse_rmc(f, n, fix);
    }
    if (strcmp(type, "GGA") == 0) {
        p->n_gga++;
        return parse_gga(f, n, fix);
    }
    return false;
}

bool nmea_feed(nmea_parser *p, char c, nmea_fix *fix)
{
    if (c == '$') {
        p->in_sentence = true;
        p->len = 0;
    }
    if (!p->in_sentence)
        return false;
    if (c == '\r' || c == '\n') {
        p->in_sentence = false;
        p->buf[p->len] = '\0';
        return handle(p, fix);
    }
    if (p->len >= NMEA_MAX_LEN - 1) {  /* too long, drop it */
        p->in_sentence = false;
        return false;
    }
    p->buf[p->len++] = c;
    return false;
}
