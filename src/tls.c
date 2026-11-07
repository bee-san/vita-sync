/* TLS 1.2 client on Mbed TLS 3.6 with the root certificates of the common S3 providers built in
 * (src/roots.h). Based on rubi-drive-sync's tls.c. */
#include "tls.h"
#include "platform.h"
#include "roots.h"
#include "util.h"

#include <string.h>
#include <time.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/error.h>
#include <mbedtls/platform_time.h>
#include <mbedtls/x509_crt.h>
#include <psa/crypto.h>

#define EXTRA_CA_MAX (256 * 1024)

static mbedtls_entropy_context g_entropy;
static mbedtls_ctr_drbg_context g_drbg;
static mbedtls_x509_crt g_ca;
static mbedtls_ssl_config g_conf;
static int g_ready;

/* MBEDTLS_ENTROPY_HARDWARE_ALT */
int mbedtls_hardware_poll(void *data, unsigned char *output, size_t len, size_t *olen)
{
	(void)data;
	if (plat_random(output, len) != 0)
		return MBEDTLS_ERR_ENTROPY_SOURCE_FAILED;
	*olen = len;
	return 0;
}

/* MBEDTLS_PLATFORM_GMTIME_R_ALT: newlib's would do, but this needs no libc at all. */
struct tm *mbedtls_platform_gmtime_r(const mbedtls_time_t *tt, struct tm *tm)
{
	int y, mo, d, h, mi, s;
	vs_civil((long long)*tt, &y, &mo, &d, &h, &mi, &s);
	memset(tm, 0, sizeof *tm);
	tm->tm_year = y - 1900;
	tm->tm_mon = mo - 1;
	tm->tm_mday = d;
	tm->tm_hour = h;
	tm->tm_min = mi;
	tm->tm_sec = s;
	long long days = vs_days_from_civil(y, (unsigned)mo, (unsigned)d);
	tm->tm_wday = (int)(((days % 7) + 11) % 7); /* 1970-01-01 was a Thursday */
	tm->tm_yday = (int)(days - vs_days_from_civil(y, 1, 1));
	return tm;
}

static void errtext(int ret, const char *what, char *err, size_t errn)
{
	char buf[128];
	mbedtls_strerror(ret, buf, sizeof buf);
	vs_snprintf(err, errn, "%s: -0x%04x %s", what, (unsigned)-ret, buf);
}

static void global_free(void)
{
	mbedtls_ssl_config_free(&g_conf);
	mbedtls_x509_crt_free(&g_ca);
	mbedtls_ctr_drbg_free(&g_drbg);
	mbedtls_entropy_free(&g_entropy);
}

static int load_extra_ca(const char *path, char *err, size_t errn)
{
	long long size, mtime;
	if (plat_stat(path, &size, &mtime)) {
		vs_snprintf(err, errn, "ca_file %s not found", path);
		return -1;
	}
	if (size <= 0 || size > EXTRA_CA_MAX) {
		vs_snprintf(err, errn, "ca_file %s is empty or too big", path);
		return -1;
	}
	char *pem = plat_calloc(1, (size_t)size + 1);
	if (!pem) {
		vs_snprintf(err, errn, "out of memory for ca_file");
		return -1;
	}
	long n = plat_read_file(path, pem, (size_t)size + 1);
	int ret = n > 0 ? mbedtls_x509_crt_parse(&g_ca, (const unsigned char *)pem, (size_t)n + 1) : -1;
	plat_free(pem);
	if (ret < 0) {
		errtext(ret, "ca_file", err, errn);
		return -1;
	}
	return 0;
}

int tls_global_init(const char *extra_ca_file, char *err, size_t errn)
{
	int ret;
	if (g_ready)
		return 0;
	if (psa_crypto_init() != PSA_SUCCESS) {
		vs_snprintf(err, errn, "psa_crypto_init failed");
		return -1;
	}
	mbedtls_entropy_init(&g_entropy);
	mbedtls_ctr_drbg_init(&g_drbg);
	mbedtls_x509_crt_init(&g_ca);
	mbedtls_ssl_config_init(&g_conf);
	ret = mbedtls_ctr_drbg_seed(&g_drbg, mbedtls_entropy_func, &g_entropy, (const unsigned char *)"vita-sync", 9);
	if (ret) {
		errtext(ret, "random", err, errn);
		goto fail;
	}
	/* > 0 means some certificates could not be used; the rest are fine */
	ret = mbedtls_x509_crt_parse(&g_ca, (const unsigned char *)ROOTS_PEM, sizeof ROOTS_PEM);
	if (ret < 0) {
		errtext(ret, "root certificates", err, errn);
		goto fail;
	}
	if (extra_ca_file && extra_ca_file[0] && load_extra_ca(extra_ca_file, err, errn))
		goto fail;
	ret = mbedtls_ssl_config_defaults(&g_conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM,
	                                  MBEDTLS_SSL_PRESET_DEFAULT);
	if (ret) {
		errtext(ret, "TLS config", err, errn);
		goto fail;
	}
	mbedtls_ssl_conf_authmode(&g_conf, MBEDTLS_SSL_VERIFY_REQUIRED);
	mbedtls_ssl_conf_ca_chain(&g_conf, &g_ca, NULL);
	mbedtls_ssl_conf_rng(&g_conf, mbedtls_ctr_drbg_random, &g_drbg);
	g_ready = 1;
	return 0;
fail:
	global_free();
	return -1;
}

static int bio_send(void *ctx, const unsigned char *buf, size_t len)
{
	int n = net_send(*(int *)ctx, buf, len);
	return n < 0 ? MBEDTLS_ERR_SSL_INTERNAL_ERROR : n;
}

static int bio_recv(void *ctx, unsigned char *buf, size_t len)
{
	int n = net_recv(*(int *)ctx, buf, len);
	return n < 0 ? MBEDTLS_ERR_SSL_TIMEOUT : n; /* 0 = the peer closed */
}

int tls_open(tls_conn *c, const char *host, int port, char *err, size_t errn)
{
	int ret, rc = -1;
	memset(c, 0, sizeof *c);
	c->fd = net_connect(host, port, err, errn);
	if (c->fd < 0)
		return -1;
	mbedtls_ssl_init(&c->ssl);
	if ((ret = mbedtls_ssl_setup(&c->ssl, &g_conf)) || (ret = mbedtls_ssl_set_hostname(&c->ssl, host))) {
		errtext(ret, "TLS", err, errn);
		goto fail;
	}
	mbedtls_ssl_set_bio(&c->ssl, &c->fd, bio_send, bio_recv, NULL);
	while ((ret = mbedtls_ssl_handshake(&c->ssl)) != 0) {
		if (ret == MBEDTLS_ERR_SSL_WANT_READ || ret == MBEDTLS_ERR_SSL_WANT_WRITE)
			continue;
		uint32_t flags = mbedtls_ssl_get_verify_result(&c->ssl);
		if (ret == MBEDTLS_ERR_X509_CERT_VERIFY_FAILED && flags) {
			rc = TLS_ERR_CERT;
			char info[256];
			mbedtls_x509_crt_verify_info(info, sizeof info, "", flags);
			size_t l = strlen(info);
			while (l && (info[l - 1] == '\n' || info[l - 1] == ' '))
				info[--l] = 0;
			vs_snprintf(err, errn, "the certificate of %s was not accepted: %s%s", host, info,
			            (flags & (MBEDTLS_X509_BADCERT_EXPIRED | MBEDTLS_X509_BADCERT_FUTURE))
			                ? " (is the Vita's clock right?)"
			                : (flags & MBEDTLS_X509_BADCERT_NOT_TRUSTED) ? " (add its root with ca_file)" : "");
		} else {
			errtext(ret, host, err, errn);
		}
		goto fail;
	}
	return 0;
fail:
	mbedtls_ssl_free(&c->ssl);
	net_close(c->fd);
	c->fd = -1;
	return rc;
}

int tls_write_all(tls_conn *c, const void *buf, size_t len)
{
	const unsigned char *p = buf;
	while (len) {
		int n = mbedtls_ssl_write(&c->ssl, p, len);
		if (n == MBEDTLS_ERR_SSL_WANT_READ || n == MBEDTLS_ERR_SSL_WANT_WRITE)
			continue;
		if (n <= 0)
			return -1;
		p += n;
		len -= (size_t)n;
	}
	return 0;
}

int tls_read(tls_conn *c, unsigned char *buf, size_t len)
{
	for (;;) {
		int n = mbedtls_ssl_read(&c->ssl, buf, len);
		if (n == MBEDTLS_ERR_SSL_WANT_READ || n == MBEDTLS_ERR_SSL_WANT_WRITE)
			continue;
		if (n == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY || n == 0)
			return 0;
		return n < 0 ? -1 : n;
	}
}

void tls_close(tls_conn *c)
{
	if (c->fd < 0)
		return;
	mbedtls_ssl_close_notify(&c->ssl);
	mbedtls_ssl_free(&c->ssl);
	net_close(c->fd);
	c->fd = -1;
}
