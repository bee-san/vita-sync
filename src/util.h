/* Small helpers that do not depend on newlib's runtime (no malloc, stdio or errno), so the same
 * code runs in the app, in the SceShell plugin and on Linux. */
#ifndef VS_UTIL_H
#define VS_UTIL_H
#include <stdarg.h>
#include <stddef.h>

/* snprintf with C99 return value. Supports flags - 0, width, precision, *, l ll z, and d i u x X c s p %. */
int vs_vsnprintf(char *buf, size_t n, const char *fmt, va_list ap);
int vs_snprintf(char *buf, size_t n, const char *fmt, ...) __attribute__((format(printf, 3, 4)));

void vs_strlcpy(char *dst, const char *src, size_t n);
int vs_strcasecmp(const char *a, const char *b);
int vs_strncasecmp(const char *a, const char *b, size_t n);
long long vs_atoll(const char *s, const char **end); /* decimal, optional sign and leading spaces */
void vs_hex(const unsigned char *in, size_t n, char *out); /* lowercase, NUL-terminated */
/* Formats bytes as "1.4 MB" / "512 KB" / "12 B". */
void vs_size(long long bytes, char *out, size_t n);

/* Time, all UTC. */
long long vs_days_from_civil(long long y, unsigned m, unsigned d);
void vs_civil(long long t, int *y, int *mo, int *d, int *h, int *mi, int *s);
long long vs_epoch(int y, int mo, int d, int h, int mi, int s);
void vs_iso8601(long long t, char out[21]);  /* 2026-11-07T10:31:00Z */
void vs_amzdate(long long t, char out[17]);  /* 20261107T103100Z */
long long vs_parse_http_date(const char *s); /* "Sat, 07 Nov 2026 10:31:00 GMT" -> epoch, -1 if not */

/* INI-style "key = value" lines; # and ; start comments. Returns 1 per pair, 0 at the end.
 * Keys are lowercased; values are trimmed. Over-long keys/values are truncated. */
int vs_ini_next(const char **p, char *key, size_t kn, char *val, size_t vn);

#endif
