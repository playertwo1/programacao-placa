#include "util.h"
#include <ctype.h>
#include <stdio.h>
#include <string.h>

void url_encode(const char *src, char *dst, size_t cap)
{
    static const char hex[] = "0123456789ABCDEF";
    size_t o = 0;
    for (size_t i = 0; src[i] != '\0'; i++) {
        unsigned char ch = (unsigned char)src[i];
        bool unreserved = (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') ||
                          (ch >= '0' && ch <= '9') ||
                          ch == '-' || ch == '_' || ch == '.' || ch == '~';
        if (unreserved) {
            if (o + 1 >= cap) break;
            dst[o++] = (char)ch;
        } else {
            if (o + 3 >= cap) break;
            dst[o++] = '%';
            dst[o++] = hex[(ch >> 4) & 0x0F];
            dst[o++] = hex[ch & 0x0F];
        }
    }
    if (cap > 0) dst[o] = '\0';
}

bool str_contains_ci(const char *hay, const char *needle)
{
    if (!hay || !needle || !needle[0]) return false;
    size_t nl = strlen(needle);
    for (const char *p = hay; *p; p++) {
        size_t i = 0;
        while (i < nl && p[i] &&
               tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
            i++;
        }
        if (i == nl) return true;
    }
    return false;
}

bool util_parse_iso_utc(const char *s, time_t *out)
{
    int a, me, d, h, mi, se;
    if (!s || !out || strlen(s) != 20 || s[19] != 'Z' || s[10] != 'T') return false;
    if (sscanf(s, "%4d-%2d-%2dT%2d:%2d:%2dZ", &a, &me, &d, &h, &mi, &se) != 6) return false;
    if (me < 1 || me > 12 || d < 1 || d > 31 || h > 23 || mi > 59 || se > 60) return false;
    // dias desde 1970 (algoritmo de Howard Hinnant)
    int ano = a - (me <= 2);
    int era = (ano >= 0 ? ano : ano - 399) / 400;
    unsigned yoe = (unsigned)(ano - era * 400);
    unsigned doy = (unsigned)((153 * (me + (me > 2 ? -3 : 9)) + 2) / 5 + d - 1);
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    long long dias = (long long)era * 146097 + (long long)doe - 719468;
    *out = (time_t)(dias * 86400 + h * 3600 + mi * 60 + se);
    return true;
}
