#ifndef VS_HTTP_H
#define VS_HTTP_H
#include <stddef.h>

typedef struct {
	int status;
	long long date;   /* the server's Date header (UTC seconds), -1 if none */
	char etag[80];
	char body[2048];  /* the start of the body, NUL-terminated (S3 error XML fits) */
	size_t body_len;
} http_resp;

/* Fills buf with up to n bytes of the request body. Bytes, or <= 0 to abort the request. */
typedef int (*http_body_fn)(void *ctx, unsigned char *buf, size_t n);

/* One HTTPS request on a new connection (Connection: close). headers: extra lines ending in
 * \r\n, or NULL. The body (body_len bytes) is streamed from body(). Host is host[:port].
 * 0 = got a response (any status), TLS_ERR_CERT = the server's certificate was refused,
 * -1 = network error or aborted (err says which). */
int http_request(const char *host, int port, const char *method, const char *path, const char *headers,
                 long long body_len, http_body_fn body, void *ctx, http_resp *r, char *err, size_t errn);
#endif
