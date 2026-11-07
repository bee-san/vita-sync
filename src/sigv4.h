/* AWS Signature Version 4, as S3 (and Backblaze B2's S3 API, R2, MinIO, ...) wants it. */
#ifndef VS_SIGV4_H
#define VS_SIGV4_H
#include <stddef.h>

typedef struct {
	const char *name;  /* lowercase */
	const char *value; /* trimmed */
} vs_header;

/* Percent-encodes everything except A-Z a-z 0-9 - . _ ~ (and '/' when keep_slash).
 * 0 = ok, -1 = did not fit. */
int sigv4_uri_encode(const char *in, int keep_slash, char *out, size_t n);

/* Fills out with the value of the Authorization header. headers must be sorted by name and must
 * include host and x-amz-date. canon_uri is already encoded. 0 = ok, -1 = did not fit. */
int sigv4_authorization(const char *method, const char *canon_uri, const char *canon_query,
                        const vs_header *headers, int nheaders, const char *payload_sha256_hex,
                        const char *amzdate, const char *region, const char *service,
                        const char *access_key, const char *secret_key, char *out, size_t n);

/* Known-answer tests from AWS's documentation. Number of failures. */
int sigv4_selftest(void);

#endif
