#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <time.h>

#ifdef __cplusplus
extern "C" {
#endif

// Percent-encoding (RFC 3986) de src em dst (NUL-terminado, nunca corta no meio de um %XX).
void url_encode(const char *src, char *dst, size_t cap);

// Substring sem diferenciar maiúsculas/minúsculas (ASCII). needle vazio ou NULL -> false.
bool str_contains_ci(const char *hay, const char *needle);

// ISO 8601 UTC "AAAA-MM-DDTHH:MM:SSZ" -> time_t. false se o formato não bater.
bool util_parse_iso_utc(const char *s, time_t *out);

#ifdef __cplusplus
}
#endif
