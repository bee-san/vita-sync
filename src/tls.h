#ifndef VS_TLS_H
#define VS_TLS_H
#include <stddef.h>
#include <mbedtls/ssl.h>

typedef struct {
	int fd;
	mbedtls_ssl_context ssl;
} tls_conn;

#define TLS_ERR_CERT (-2) /* the server's certificate was refused: retrying will not help */

/* Loads the built-in roots plus extra_ca_file (PEM, may be empty). Runs once; later calls return 0. */
int tls_global_init(const char *extra_ca_file, char *err, size_t errn);
/* 0 = connected, TLS_ERR_CERT, or -1 for other errors. */
int tls_open(tls_conn *c, const char *host, int port, char *err, size_t errn);
int tls_write_all(tls_conn *c, const void *buf, size_t len);
int tls_read(tls_conn *c, unsigned char *buf, size_t len); /* > 0, 0 = closed, < 0 = error */
void tls_close(tls_conn *c);
#endif
