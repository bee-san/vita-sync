/* Minimal HTTP/1.1 client over TLS: one request per connection, streamed request body,
 * Content-Length and chunked responses. Based on rubi-drive-sync's http.c. */
#include "http.h"
#include "tls.h"
#include "util.h"

#include <string.h>

typedef struct {
	tls_conn *t;
	unsigned char buf[4096];
	size_t pos, len;
} reader;

static unsigned char g_io[16384];

static int getch(reader *rd)
{
	if (rd->pos >= rd->len) {
		int n = tls_read(rd->t, rd->buf, sizeof rd->buf);
		if (n <= 0)
			return -1;
		rd->pos = 0;
		rd->len = (size_t)n;
	}
	return rd->buf[rd->pos++];
}

/* A line without CRLF. Length, or -1 at error/EOF. */
static int read_line(reader *rd, char *buf, size_t n)
{
	size_t i = 0;
	int ch;
	while ((ch = getch(rd)) >= 0) {
		if (ch == '\n') {
			if (i && buf[i - 1] == '\r')
				i--;
			buf[i] = 0;
			return (int)i;
		}
		if (i + 1 < n)
			buf[i++] = (char)ch;
	}
	return -1;
}

/* Reads n bytes (n < 0: until the server closes), keeping what fits in r->body. */
static int read_body(reader *rd, http_resp *r, long long n)
{
	while (n != 0) {
		int ch = getch(rd);
		if (ch < 0)
			return n < 0 ? 0 : -1;
		if (r->body_len + 1 < sizeof r->body) {
			r->body[r->body_len++] = (char)ch;
			r->body[r->body_len] = 0;
		}
		if (n > 0)
			n--;
	}
	return 0;
}

int http_request(const char *host, int port, const char *method, const char *path, const char *headers,
                 long long body_len, http_body_fn body, void *ctx, http_resp *r, char *err, size_t errn)
{
	static reader rd;
	char hdr[3072], line[1024], hostport[192];
	tls_conn t;

	memset(r, 0, sizeof *r);
	r->date = -1;
	if (port == 443)
		vs_strlcpy(hostport, host, sizeof hostport);
	else
		vs_snprintf(hostport, sizeof hostport, "%s:%d", host, port);
	int hl = vs_snprintf(hdr, sizeof hdr,
	                     "%s %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: VitaSync/1.0\r\nConnection: close\r\n"
	                     "Content-Length: %lld\r\n%s\r\n",
	                     method, path, hostport, body_len, headers ? headers : "");
	if (hl >= (int)sizeof hdr) {
		vs_snprintf(err, errn, "HTTP request too long");
		return -1;
	}
	int rc = tls_open(&t, host, port, err, errn);
	if (rc)
		return rc;

	int sent = tls_write_all(&t, hdr, (size_t)hl) == 0;
	long long left = body_len;
	while (sent && left > 0) {
		size_t want = left < (long long)sizeof g_io ? (size_t)left : sizeof g_io;
		int got = body(ctx, g_io, want);
		if (got <= 0) {
			tls_close(&t); /* the server sees a short body and drops it */
			if (!err[0])
				vs_snprintf(err, errn, "upload aborted");
			return -1;
		}
		if (tls_write_all(&t, g_io, (size_t)got))
			sent = 0;
		left -= got;
	}

	/* Read the answer even if sending failed: a server may refuse early (403) and close. */
	memset(&rd, 0, sizeof rd);
	rd.t = &t;
	int st = 0;
	do {
		if (read_line(&rd, line, sizeof line) < 0) {
			tls_close(&t);
			vs_snprintf(err, errn, sent ? "no answer from %s" : "the connection to %s broke", host);
			return -1;
		}
		const char *p = line;
		while (*p && *p != ' ')
			p++;
		st = (int)vs_atoll(p, NULL);
		if (st == 100) /* skip 100 Continue and its headers */
			while (read_line(&rd, line, sizeof line) > 0)
				;
	} while (st == 100);
	r->status = st;

	long long clen = -1;
	int chunked = 0;
	for (;;) {
		int n = read_line(&rd, line, sizeof line);
		if (n < 0) {
			tls_close(&t);
			vs_snprintf(err, errn, "cut-off answer from %s", host);
			return -1;
		}
		if (n == 0)
			break;
		char *v = strchr(line, ':');
		if (!v)
			continue;
		*v++ = 0;
		while (*v == ' ' || *v == '\t')
			v++;
		if (!vs_strcasecmp(line, "content-length"))
			clen = vs_atoll(v, NULL);
		else if (!vs_strcasecmp(line, "transfer-encoding") && strstr(v, "chunked"))
			chunked = 1;
		else if (!vs_strcasecmp(line, "date"))
			r->date = vs_parse_http_date(v);
		else if (!vs_strcasecmp(line, "etag"))
			vs_strlcpy(r->etag, v, sizeof r->etag);
	}

	int bad = 0;
	if (!strcmp(method, "HEAD") || st == 204 || st == 304) {
		/* no body */
	} else if (chunked) {
		for (;;) {
			if (read_line(&rd, line, sizeof line) < 0) {
				bad = 1;
				break;
			}
			long long sz = 0;
			for (const char *p = line; *p; p++) {
				int c = *p, d = c >= '0' && c <= '9' ? c - '0'
				              : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1;
				if (d < 0)
					break;
				sz = sz * 16 + d;
			}
			if (sz <= 0) {
				while (read_line(&rd, line, sizeof line) > 0)
					;
				break;
			}
			if (read_body(&rd, r, sz) || read_line(&rd, line, sizeof line) < 0) {
				bad = 1;
				break;
			}
		}
	} else if (clen >= 0) {
		bad = read_body(&rd, r, clen);
	} else {
		read_body(&rd, r, -1);
	}
	tls_close(&t);
	if (bad && st == 0) {
		vs_snprintf(err, errn, "cut-off answer from %s", host);
		return -1;
	}
	return 0;
}
