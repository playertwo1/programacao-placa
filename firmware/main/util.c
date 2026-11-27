#include "util.h"
#include <ctype.h>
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
