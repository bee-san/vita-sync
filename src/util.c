#include "util.h"

#include <stdint.h>
#include <string.h>

/* ---------- snprintf ---------- */

typedef struct {
	char *buf;
	size_t n, len;
} out_t;

static void put(out_t *o, char c)
{
	if (o->len + 1 < o->n)
		o->buf[o->len] = c;
	o->len++;
}

static void put_n(out_t *o, char c, int count)
{
	while (count-- > 0)
		put(o, c);
}

int vs_vsnprintf(char *buf, size_t n, const char *fmt, va_list ap)
{
	out_t o = {buf, n, 0};
	for (; *fmt; fmt++) {
		if (*fmt != '%') {
			put(&o, *fmt);
			continue;
		}
		fmt++;
		int left = 0, zero = 0, plus = 0, space = 0;
		for (;; fmt++) {
			if (*fmt == '-')
				left = 1;
			else if (*fmt == '0')
				zero = 1;
			else if (*fmt == '+')
				plus = 1;
			else if (*fmt == ' ')
				space = 1;
			else if (*fmt != '#')
				break;
		}
		int width = 0;
		if (*fmt == '*') {
			width = va_arg(ap, int);
			if (width < 0) {
				left = 1;
				width = -width;
			}
			fmt++;
		} else {
			while (*fmt >= '0' && *fmt <= '9')
				width = width * 10 + (*fmt++ - '0');
		}
		int prec = -1;
		if (*fmt == '.') {
			fmt++;
			prec = 0;
			if (*fmt == '*') {
				prec = va_arg(ap, int);
				fmt++;
			} else {
				while (*fmt >= '0' && *fmt <= '9')
					prec = prec * 10 + (*fmt++ - '0');
			}
		}
		int lng = 0; /* 0 int, 1 long, 2 long long, 3 size_t */
		if (*fmt == 'z') {
			lng = 3;
			fmt++;
		} else {
			while (*fmt == 'l') {
				lng++;
				fmt++;
			}
			while (*fmt == 'h')
				fmt++;
		}

		char tmp[32];
		const char *s = tmp;
		size_t sl = 0;
		char sign = 0;
		int numeric = 0;
		switch (*fmt) {
		case 'd':
		case 'i': {
			long long v = lng == 2 ? va_arg(ap, long long)
			              : lng == 1 ? va_arg(ap, long)
			              : lng == 3 ? (long long)va_arg(ap, size_t)
			                         : va_arg(ap, int);
			unsigned long long u = v < 0 ? 0ULL - (unsigned long long)v : (unsigned long long)v;
			sign = v < 0 ? '-' : plus ? '+' : space ? ' ' : 0;
			char *e = tmp + sizeof tmp, *p = e;
			do
				*--p = (char)('0' + u % 10);
			while (u /= 10);
			s = p;
			sl = (size_t)(e - p);
			numeric = 1;
			break;
		}
		case 'u':
		case 'x':
		case 'X':
		case 'p': {
			unsigned long long u;
			unsigned base = *fmt == 'u' ? 10 : 16;
			const char *digits = *fmt == 'X' ? "0123456789ABCDEF" : "0123456789abcdef";
			if (*fmt == 'p')
				u = (uintptr_t)va_arg(ap, void *);
			else
				u = lng == 2 ? va_arg(ap, unsigned long long)
				    : lng == 1 ? va_arg(ap, unsigned long)
				    : lng == 3 ? va_arg(ap, size_t)
				               : va_arg(ap, unsigned);
			char *e = tmp + sizeof tmp, *p = e;
			do
				*--p = digits[u % base];
			while (u /= base);
			if (*fmt == 'p') {
				*--p = 'x';
				*--p = '0';
			}
			s = p;
			sl = (size_t)(e - p);
			numeric = 1;
			break;
		}
		case 'c':
			tmp[0] = (char)va_arg(ap, int);
			sl = 1;
			break;
		case 's':
			s = va_arg(ap, const char *);
			if (!s)
				s = "(null)";
			while ((prec < 0 || sl < (size_t)prec) && s[sl])
				sl++;
			break;
		case '%':
			tmp[0] = '%';
			sl = 1;
			break;
		case 0:
			fmt--; /* the loop's fmt++ then stops at the NUL */
			continue;
		default:
			put(&o, '%');
			put(&o, *fmt);
			continue;
		}

		int digits_pad = 0;
		if (numeric && prec >= 0 && (int)sl < prec)
			digits_pad = prec - (int)sl;
		int total = (int)sl + digits_pad + (sign ? 1 : 0);
		int pad = width > total ? width - total : 0;
		if (!left && !(zero && numeric && prec < 0))
			put_n(&o, ' ', pad);
		if (sign)
			put(&o, sign);
		if (!left && zero && numeric && prec < 0)
			put_n(&o, '0', pad);
		put_n(&o, '0', digits_pad);
		for (size_t i = 0; i < sl; i++)
			put(&o, s[i]);
		if (left)
			put_n(&o, ' ', pad);
	}
	if (n)
		buf[o.len < n ? o.len : n - 1] = 0;
	return (int)o.len;
}

int vs_snprintf(char *buf, size_t n, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	int r = vs_vsnprintf(buf, n, fmt, ap);
	va_end(ap);
	return r;
}

/* ---------- strings ---------- */

void vs_strlcpy(char *dst, const char *src, size_t n)
{
	if (!n)
		return;
	size_t i = 0;
	for (; i + 1 < n && src[i]; i++)
		dst[i] = src[i];
	dst[i] = 0;
}

static int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
static int is_space(int c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

int vs_strncasecmp(const char *a, const char *b, size_t n)
{
	for (; n; n--, a++, b++) {
		int d = lower((unsigned char)*a) - lower((unsigned char)*b);
		if (d || !*a)
			return d;
	}
	return 0;
}

int vs_strcasecmp(const char *a, const char *b) { return vs_strncasecmp(a, b, (size_t)-1); }

long long vs_atoll(const char *s, const char **end)
{
	const char *orig = s;
	while (*s == ' ' || *s == '\t')
		s++;
	int neg = 0;
	if (*s == '-' || *s == '+')
		neg = *s++ == '-';
	long long v = 0;
	const char *start = s;
	while (*s >= '0' && *s <= '9')
		v = v * 10 + (*s++ - '0');
	if (end)
		*end = s == start ? orig : s; /* no digits: *end = s, like strtoll */
	return neg ? -v : v;
}

void vs_hex(const unsigned char *in, size_t n, char *out)
{
	static const char d[] = "0123456789abcdef";
	for (size_t i = 0; i < n; i++) {
		out[2 * i] = d[in[i] >> 4];
		out[2 * i + 1] = d[in[i] & 15];
	}
	out[2 * n] = 0;
}

void vs_size(long long b, char *out, size_t n)
{
	if (b < 1024)
		vs_snprintf(out, n, "%lld B", b);
	else if (b < 1024 * 1024)
		vs_snprintf(out, n, "%lld KB", (b + 512) / 1024);
	else {
		long long tenths = (b * 10 + 524288) / 1048576;
		vs_snprintf(out, n, "%lld.%lld MB", tenths / 10, tenths % 10);
	}
}

/* ---------- time (Howard Hinnant's civil date algorithms) ---------- */

long long vs_days_from_civil(long long y, unsigned m, unsigned d)
{
	y -= m <= 2;
	long long era = (y >= 0 ? y : y - 399) / 400;
	unsigned yoe = (unsigned)(y - era * 400);
	unsigned doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
	unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
	return era * 146097 + (long long)doe - 719468;
}

void vs_civil(long long t, int *y, int *mo, int *d, int *h, int *mi, int *s)
{
	long long days = t / 86400, rem = t % 86400;
	if (rem < 0) {
		rem += 86400;
		days--;
	}
	*h = (int)(rem / 3600);
	*mi = (int)(rem / 60 % 60);
	*s = (int)(rem % 60);
	long long z = days + 719468;
	long long era = (z >= 0 ? z : z - 146096) / 146097;
	unsigned doe = (unsigned)(z - era * 146097);
	unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
	unsigned mp = (5 * doy + 2) / 153;
	*d = (int)(doy - (153 * mp + 2) / 5 + 1);
	*mo = (int)(mp < 10 ? mp + 3 : mp - 9);
	*y = (int)((long long)yoe + era * 400 + (*mo <= 2));
}

long long vs_epoch(int y, int mo, int d, int h, int mi, int s)
{
	return vs_days_from_civil(y, (unsigned)mo, (unsigned)d) * 86400 + h * 3600LL + mi * 60LL + s;
}

void vs_iso8601(long long t, char out[21])
{
	int y, mo, d, h, mi, s;
	vs_civil(t, &y, &mo, &d, &h, &mi, &s);
	vs_snprintf(out, 21, "%04d-%02d-%02dT%02d:%02d:%02dZ", y, mo, d, h, mi, s);
}

void vs_amzdate(long long t, char out[17])
{
	int y, mo, d, h, mi, s;
	vs_civil(t, &y, &mo, &d, &h, &mi, &s);
	vs_snprintf(out, 17, "%04d%02d%02dT%02d%02d%02dZ", y, mo, d, h, mi, s);
}

long long vs_parse_http_date(const char *s)
{
	static const char months[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
	const char *p = s, *e;
	while (*p && *p != ',')
		p++;
	if (*p != ',')
		return -1;
	long long d = vs_atoll(p + 1, &e);
	if (e == p + 1)
		return -1;
	while (*e == ' ')
		e++;
	int mo = 0;
	for (int i = 0; i < 12; i++)
		if (!vs_strncasecmp(e, months + 3 * i, 3))
			mo = i + 1;
	if (!mo)
		return -1;
	p = e + 3;
	long long y = vs_atoll(p, &e);
	if (e == p || *e != ' ')
		return -1;
	long long h = vs_atoll(e, &e);
	if (*e != ':')
		return -1;
	long long mi = vs_atoll(e + 1, &e);
	if (*e != ':')
		return -1;
	long long sec = vs_atoll(e + 1, &e);
	if (y < 1970 || d < 1 || d > 31 || h > 23 || mi > 59 || sec > 60)
		return -1;
	return vs_epoch((int)y, mo, (int)d, (int)h, (int)mi, (int)sec);
}

/* ---------- ini ---------- */

static void copy_range(char *out, size_t n, const char *s, const char *e, int to_lower)
{
	size_t i = 0;
	for (; s < e && i + 1 < n; s++)
		out[i++] = (char)(to_lower ? lower((unsigned char)*s) : *s);
	if (n)
		out[i] = 0;
}

int vs_ini_next(const char **pp, char *key, size_t kn, char *val, size_t vn)
{
	const char *p = *pp;
	while (*p) {
		const char *line = p, *eol = p;
		while (*eol && *eol != '\n')
			eol++;
		p = *eol ? eol + 1 : eol;
		const char *s = line, *e = eol;
		while (s < e && is_space((unsigned char)*s))
			s++;
		while (e > s && is_space((unsigned char)e[-1]))
			e--;
		if (s == e || *s == '#' || *s == ';' || *s == '[')
			continue;
		const char *eq = s;
		while (eq < e && *eq != '=')
			eq++;
		if (eq == e)
			continue;
		const char *ke = eq;
		while (ke > s && is_space((unsigned char)ke[-1]))
			ke--;
		const char *v = eq + 1;
		while (v < e && is_space((unsigned char)*v))
			v++;
		if (e - v >= 2 && ((*v == '"' && e[-1] == '"') || (*v == '\'' && e[-1] == '\''))) {
			v++;
			e--;
		}
		copy_range(key, kn, s, ke, 1);
		copy_range(val, vn, v, e, 0);
		*pp = p;
		return 1;
	}
	*pp = p;
	return 0;
}
