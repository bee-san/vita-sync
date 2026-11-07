#include "sigv4.h"
#include "platform.h"
#include "util.h"

#include <string.h>
#include <mbedtls/md.h>
#include <mbedtls/platform_util.h>

typedef struct {
	char *b;
	size_t n, len;
	int over;
} sbuf;

static void sb_add(sbuf *s, const char *str)
{
	size_t l = strlen(str);
	if (s->over || s->len + l >= s->n) {
		s->over = 1;
		return;
	}
	memcpy(s->b + s->len, str, l + 1);
	s->len += l;
}

static const mbedtls_md_info_t *sha256(void) { return mbedtls_md_info_from_type(MBEDTLS_MD_SHA256); }

static int hmac(const unsigned char *key, size_t kn, const char *msg, unsigned char out[32])
{
	return mbedtls_md_hmac(sha256(), key, kn, (const unsigned char *)msg, strlen(msg), out);
}

int sigv4_uri_encode(const char *in, int keep_slash, char *out, size_t n)
{
	static const char hex[] = "0123456789ABCDEF";
	size_t o = 0;
	for (const unsigned char *p = (const unsigned char *)in; *p; p++) {
		int plain = (*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') ||
		            *p == '-' || *p == '.' || *p == '_' || *p == '~' || (keep_slash && *p == '/');
		if (o + (plain ? 1 : 3) >= n)
			return -1;
		if (plain) {
			out[o++] = (char)*p;
		} else {
			out[o++] = '%';
			out[o++] = hex[*p >> 4];
			out[o++] = hex[*p & 15];
		}
	}
	if (!n)
		return -1;
	out[o] = 0;
	return 0;
}

int sigv4_authorization(const char *method, const char *canon_uri, const char *canon_query,
                        const vs_header *headers, int nheaders, const char *payload_sha256_hex,
                        const char *amzdate, const char *region, const char *service,
                        const char *access_key, const char *secret_key, char *out, size_t n)
{
	char creq[4096], signed_headers[256], scope[128], sts[512], hash[65], date8[9];
	sbuf c = {creq, sizeof creq, 0, 0}, sh = {signed_headers, sizeof signed_headers, 0, 0};
	creq[0] = signed_headers[0] = 0;

	/* 1. Canonical request */
	sb_add(&c, method);
	sb_add(&c, "\n");
	sb_add(&c, canon_uri);
	sb_add(&c, "\n");
	sb_add(&c, canon_query);
	sb_add(&c, "\n");
	for (int i = 0; i < nheaders; i++) {
		sb_add(&c, headers[i].name);
		sb_add(&c, ":");
		sb_add(&c, headers[i].value);
		sb_add(&c, "\n");
		if (i)
			sb_add(&sh, ";");
		sb_add(&sh, headers[i].name);
	}
	sb_add(&c, "\n");
	sb_add(&c, signed_headers);
	sb_add(&c, "\n");
	sb_add(&c, payload_sha256_hex);
	if (c.over || sh.over || strlen(amzdate) != 16)
		return -1;

	/* 2. String to sign */
	unsigned char d[32];
	if (mbedtls_md(sha256(), (const unsigned char *)creq, c.len, d))
		return -1;
	vs_hex(d, 32, hash);
	memcpy(date8, amzdate, 8);
	date8[8] = 0;
	if (vs_snprintf(scope, sizeof scope, "%s/%s/%s/aws4_request", date8, region, service) >= (int)sizeof scope)
		return -1;
	vs_snprintf(sts, sizeof sts, "AWS4-HMAC-SHA256\n%s\n%s\n%s", amzdate, scope, hash);

	/* 3. Signing key and signature */
	unsigned char k[160], ka[32], kb[32];
	char sig[65];
	int klen = vs_snprintf((char *)k, sizeof k, "AWS4%s", secret_key);
	int rc = -1;
	if (klen < (int)sizeof k && !hmac(k, (size_t)klen, date8, ka) && !hmac(ka, 32, region, kb) &&
	    !hmac(kb, 32, service, ka) && !hmac(ka, 32, "aws4_request", kb) && !hmac(kb, 32, sts, ka)) {
		vs_hex(ka, 32, sig);
		int w = vs_snprintf(out, n, "AWS4-HMAC-SHA256 Credential=%s/%s, SignedHeaders=%s, Signature=%s",
		                    access_key, scope, signed_headers, sig);
		rc = w < (int)n ? 0 : -1;
	}
	mbedtls_platform_zeroize(k, sizeof k);
	mbedtls_platform_zeroize(ka, sizeof ka);
	mbedtls_platform_zeroize(kb, sizeof kb);
	return rc;
}

/* ---------- self-test ---------- */

static int expect_sig(const char *what, const char *auth, const char *want)
{
	const char *s = strstr(auth, "Signature=");
	int ok = s && !strcmp(s + 10, want);
	ui_printf("sigv4 %-22s %s\n", what, ok ? "ok" : "FAILED");
	if (!ok)
		ui_printf("  got  %s\n  want %s\n", auth, want);
	return !ok;
}

int sigv4_selftest(void)
{
	/* docs.aws.amazon.com/AmazonS3/latest/API/sig-v4-header-based-auth.html */
	const char *ak = "AKIAIOSFODNN7EXAMPLE", *sk = "wJalrXUtnFEMI/K7MDENG/bPxRfiCYEXAMPLEKEY";
	const char *empty = "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855";
	char auth[512], uri[64], hash[65];
	unsigned char d[32];
	int fails = 0;

	const vs_header get[] = {{"host", "examplebucket.s3.amazonaws.com"},
	                         {"range", "bytes=0-9"},
	                         {"x-amz-content-sha256", empty},
	                         {"x-amz-date", "20130524T000000Z"}};
	fails += sigv4_authorization("GET", "/test.txt", "", get, 4, empty, "20130524T000000Z", "us-east-1", "s3", ak,
	                             sk, auth, sizeof auth) != 0;
	fails += expect_sig("GET object", auth, "f0e8bdb87c964420e857bd35b5d6ed310bd44f0170aba48dd91039c6036bdb41");

	const char *body = "Welcome to Amazon S3.";
	mbedtls_md(sha256(), (const unsigned char *)body, strlen(body), d);
	vs_hex(d, 32, hash);
	sigv4_uri_encode("/test$file.text", 1, uri, sizeof uri);
	const vs_header put[] = {{"date", "Fri, 24 May 2013 00:00:00 GMT"},
	                         {"host", "examplebucket.s3.amazonaws.com"},
	                         {"x-amz-content-sha256", hash},
	                         {"x-amz-date", "20130524T000000Z"},
	                         {"x-amz-storage-class", "REDUCED_REDUNDANCY"}};
	fails += sigv4_authorization("PUT", uri, "", put, 5, hash, "20130524T000000Z", "us-east-1", "s3", ak, sk, auth,
	                             sizeof auth) != 0;
	fails += expect_sig("PUT object", auth, "98ad721746da40c64f1a55b78f14c238d841ea1380cd77a1b5971af0ece108bd");

	const vs_header lc[] = {{"host", "examplebucket.s3.amazonaws.com"},
	                        {"x-amz-content-sha256", empty},
	                        {"x-amz-date", "20130524T000000Z"}};
	fails += sigv4_authorization("GET", "/", "lifecycle=", lc, 3, empty, "20130524T000000Z", "us-east-1", "s3", ak,
	                             sk, auth, sizeof auth) != 0;
	fails += expect_sig("GET bucket lifecycle", auth,
	                    "fea454ca298b7da1c68078a5d1bdbfbbe0d65c699e0f91ac7a200a0136783543");

	char enc[64];
	sigv4_uri_encode("vita/rubi history+1.csv", 1, enc, sizeof enc);
	int ok = !strcmp(enc, "vita/rubi%20history%2B1.csv");
	ui_printf("sigv4 %-22s %s\n", "uri encoding", ok ? "ok" : "FAILED");
	fails += !ok;
	return fails;
}
