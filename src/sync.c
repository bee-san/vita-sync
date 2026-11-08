/* One launch uploads history and finalized Rubi decks, each with one signed PUT.
 *
 * The file is read twice: first to hash it (SHA-256 for the signature, MD5 for Content-MD5), then
 * to send exactly the same number of bytes. If it changes in between, the server refuses the
 * body (the hashes no longer match) and nothing half-written is stored; the next sync tries again. */
#include "sync.h"
#include "config.h"
#include "http.h"
#include "platform.h"
#include "sigv4.h"
#include "tls.h"
#include "util.h"

#include <string.h>
#include <mbedtls/base64.h>
#include <mbedtls/md5.h>
#include <mbedtls/sha256.h>

#define RED "\e[31m"
#define GREEN "\e[32m"
#define YELLOW "\e[33m"
#define END "\e[0m"

static long long g_skew; /* seconds to add to our clock, learned from the server's Date header */
static unsigned char g_buf[16384];
static http_resp g_resp;

/* ---------- state.txt ---------- */

static void state_path(char *out, unsigned n) { vs_snprintf(out, n, "%s/state.txt", plat_data_dir()); }

static int state_load(const char *p, vs_state *s)
{
	char text[1800], key[32], val[1200];
	memset(s, 0, sizeof *s);
	if (plat_read_file(p, text, sizeof text) < 0)
		return -1;
	const char *t = text;
	int found = 0;
	while (vs_ini_next(&t, key, sizeof key, val, sizeof val)) {
		if (!strcmp(key, "size"))
			s->size = vs_atoll(val, NULL), found |= 1;
		else if (!strcmp(key, "mtime"))
			s->mtime = vs_atoll(val, NULL), found |= 2;
		else if (!strcmp(key, "uploaded"))
			s->uploaded = vs_atoll(val, NULL);
		else if (!strcmp(key, "md5"))
			vs_strlcpy(s->md5, val, sizeof s->md5);
		else if (!strcmp(key, "target"))
			vs_strlcpy(s->target, val, sizeof s->target), found |= 4;
	}
	return found == 7 ? 0 : -1;
}

int sync_state_load(vs_state *s)
{
	char p[256];
	state_path(p, sizeof p);
	return state_load(p, s);
}

static void state_save(const char *p, const vs_state *s)
{
	char text[1800];
	int n = vs_snprintf(text, sizeof text, "size=%lld\nmtime=%lld\nuploaded=%lld\nmd5=%s\ntarget=%s\n", s->size,
	                    s->mtime, s->uploaded, s->md5, s->target);
	if (n >= (int)sizeof text || plat_write_file(p, text, (size_t)n))
		ui_printf(YELLOW "Could not save %s; the next sync will upload again." END "\n", p);
}

/* ---------- reading the file ---------- */

static int read_exact(int fd, unsigned char *buf, size_t n)
{
	size_t got = 0;
	while (got < n) {
		int r = plat_read(fd, buf + got, n - got);
		if (r <= 0)
			return -1;
		got += (size_t)r;
	}
	return 0;
}

static int hash_file(const char *path, long long size, char sha_hex[65], unsigned char md5[16])
{
	int fd = plat_open_read(path);
	if (fd < 0)
		return -1;
	mbedtls_sha256_context sha;
	mbedtls_md5_context m;
	mbedtls_sha256_init(&sha);
	mbedtls_md5_init(&m);
	mbedtls_sha256_starts(&sha, 0);
	mbedtls_md5_starts(&m);
	int rc = 0;
	for (long long left = size; left > 0;) {
		size_t n = left < (long long)sizeof g_buf ? (size_t)left : sizeof g_buf;
		if (plat_cancel_requested() || read_exact(fd, g_buf, n)) {
			rc = -1;
			break;
		}
		mbedtls_sha256_update(&sha, g_buf, n);
		mbedtls_md5_update(&m, g_buf, n);
		left -= (long long)n;
		plat_keep_awake();
	}
	unsigned char d[32];
	mbedtls_sha256_finish(&sha, d);
	mbedtls_md5_finish(&m, md5);
	vs_hex(d, 32, sha_hex);
	mbedtls_sha256_free(&sha);
	mbedtls_md5_free(&m);
	plat_close(fd);
	return rc;
}

typedef struct {
	int fd;
	long long size, sent, next_progress;
	int short_read;
} upload_ctx;

static int body_cb(void *vctx, unsigned char *buf, size_t n)
{
	upload_ctx *u = vctx;
	if (plat_cancel_requested())
		return -1;
	if (read_exact(u->fd, buf, n)) {
		u->short_read = 1;
		return -1;
	}
	u->sent += (long long)n;
	plat_keep_awake();
	if (u->sent >= u->next_progress || u->sent == u->size) {
		char a[24], b[24];
		vs_size(u->sent, a, sizeof a);
		vs_size(u->size, b, sizeof b);
		ui_progress("Uploading: %s / %s   ", a, b);
		u->next_progress = u->sent + 256 * 1024;
	}
	return (int)n;
}

/* ---------- answers ---------- */

static void xml_tag(const char *xml, const char *tag, char *out, size_t n)
{
	char open[32];
	vs_snprintf(open, sizeof open, "<%s>", tag);
	const char *s = strstr(xml, open);
	out[0] = 0;
	if (!s)
		return;
	s += strlen(open);
	const char *e = strstr(s, "</");
	if (!e)
		e = s + strlen(s);
	static const char *const ent[][2] = {{"&apos;", "'"}, {"&quot;", "\""}, {"&lt;", "<"}, {"&gt;", ">"}, {"&amp;", "&"}};
	size_t o = 0;
	while (s < e && o + 1 < n) {
		int hit = 0;
		for (unsigned i = 0; i < sizeof ent / sizeof ent[0] && !hit; i++) {
			size_t l = strlen(ent[i][0]);
			if ((size_t)(e - s) >= l && !strncmp(s, ent[i][0], l)) {
				out[o++] = ent[i][1][0];
				s += l;
				hit = 1;
			}
		}
		if (!hit)
			out[o++] = *s++;
	}
	out[o] = 0;
}

static const char *hint(int status, const char *code)
{
	if (!strcmp(code, "BadDigest") || !strcmp(code, "XAmzContentSHA256Mismatch"))
		return "The file changed while it was being sent; it will be sent again next time.";
	if (!strcmp(code, "InvalidAccessKeyId"))
		return "Check access_key_id in config.ini.";
	if (!strcmp(code, "SignatureDoesNotMatch"))
		return "Check secret_access_key (and region) in config.ini.";
	if (!strcmp(code, "AuthorizationHeaderMalformed") || !strcmp(code, "InvalidRegion"))
		return "Check region in config.ini.";
	if (!strcmp(code, "NoSuchBucket") || status == 404)
		return "Check bucket and endpoint in config.ini.";
	if (!strcmp(code, "AccessDenied") || status == 403)
		return "The key may not be allowed to write to this bucket.";
	return "";
}

/* ---------- sync ---------- */

static int sync_one(const vs_config *cfg, const char *state_file, int force, int attempts, int interactive)
{
	char err[256] = "";
	long long size, mtime;
	if (plat_stat(cfg->source, &size, &mtime)) {
		ui_printf(RED "Can't find %s" END "\n", cfg->source);
		if (interactive && !strcmp(cfg->source, VS_DEFAULT_SOURCE))
			ui_printf("Rubi writes it when \"Read text: Automatically\" is used.\n");
		return VS_NO_FILE;
	}
	const char *name = strrchr(cfg->source, '/');
	name = name ? name + 1 : cfg->source;
	char sz[24], when[21], target[1200];
	vs_size(size, sz, sizeof sz);
	vs_iso8601(mtime, when);
	/* Including source, port and addressing prevents stale state skipping a new destination. */
	if (vs_snprintf(target, sizeof target, "v2|%s|%s:%d|%d|%s|%s", cfg->source, cfg->host,
	                cfg->port, cfg->virtual_host, cfg->bucket, cfg->key) >= (int)sizeof target)
		return VS_ERROR;

	vs_state st;
	int have = state_load(state_file, &st) == 0;
	if (!force && have && st.size == size && st.mtime == mtime && !strcmp(st.target, target)) {
		char up[21];
		vs_iso8601(st.uploaded, up);
		ui_printf(GREEN "%s (%s) has not changed since it was uploaded at %s." END "\n", name, sz, up);
		return VS_UNCHANGED;
	}
	ui_printf("%s: %s, changed %s\n", name, sz, when);

	if (plat_net_ready(interactive))
		return VS_NO_NETWORK;
	if (tls_global_init(cfg->ca_file, err, sizeof err)) {
		ui_printf(RED "TLS: %s" END "\n", err);
		return VS_ERROR;
	}

	char sha[65], md5hex[33], md5b64[32];
	unsigned char md5[16];
	size_t b64len;
	if (hash_file(cfg->source, size, sha, md5)) {
		ui_printf(RED "Could not read %s (did it change just now?)" END "\n", cfg->source);
		return VS_ERROR;
	}
	vs_hex(md5, 16, md5hex);
	mbedtls_base64_encode((unsigned char *)md5b64, sizeof md5b64, &b64len, md5, 16);

	char ekey[1024], path[1200], hosthdr[256], connect[256];
	if (sigv4_uri_encode(cfg->key, 1, ekey, sizeof ekey)) {
		ui_printf(RED "key is too long" END "\n");
		return VS_ERROR;
	}
	if (cfg->virtual_host) {
		vs_snprintf(path, sizeof path, "/%s", ekey);
		vs_snprintf(connect, sizeof connect, "%s.%s", cfg->bucket, cfg->host);
	} else {
		vs_snprintf(path, sizeof path, "/%s/%s", cfg->bucket, ekey);
		vs_strlcpy(connect, cfg->host, sizeof connect);
	}
	config_host_header(cfg, hosthdr, sizeof hosthdr);
	ui_printf("Uploading to %s/%s on %s\n", cfg->bucket, cfg->key, cfg->host);

	int skew_retried = 0;
	for (int attempt = 1;; attempt++) {
		char amz[17], auth[512], headers[1024], code[64], msg[256];
		long long started = plat_now_ms();
		vs_amzdate(plat_time(NULL) + g_skew, amz);
		const vs_header h[] = {{"content-md5", md5b64},
		                       {"content-type", cfg->content_type},
		                       {"host", hosthdr},
		                       {"x-amz-content-sha256", sha},
		                       {"x-amz-date", amz}};
		if (sigv4_authorization("PUT", path, "", h, 5, sha, amz, cfg->region, "s3", cfg->access_key, cfg->secret_key,
		                        auth, sizeof auth)) {
			ui_printf(RED "Could not sign the request (a setting is too long)." END "\n");
			return VS_ERROR;
		}
		vs_snprintf(headers, sizeof headers,
		            "Authorization: %s\r\nContent-MD5: %s\r\nContent-Type: %s\r\nx-amz-content-sha256: %s\r\n"
		            "x-amz-date: %s\r\n",
		            auth, md5b64, cfg->content_type, sha, amz);

		upload_ctx u = {plat_open_read(cfg->source), size, 0, 0, 0};
		if (u.fd < 0) {
			ui_printf(RED "Can't open %s" END "\n", cfg->source);
			return VS_ERROR;
		}
		err[0] = 0;
		int rc = http_request(connect, cfg->port, "PUT", path, headers, size, body_cb, &u, &g_resp, err, sizeof err);
		plat_close(u.fd);
		if (u.sent)
			ui_printf("\n"); /* end the progress line */
		if (u.short_read) {
			ui_printf(YELLOW "%s changed during the upload; it will be sent next time." END "\n", name);
			return VS_ERROR;
		}
		if (plat_cancel_requested()) {
			ui_printf("Cancelled.\n");
			return VS_ERROR;
		}

		if (rc == 0 && g_resp.status >= 200 && g_resp.status < 300) {
			long long ms = plat_now_ms() - started;
			char etag[40];
			const char *e = g_resp.etag[0] == '"' ? g_resp.etag + 1 : g_resp.etag;
			vs_strlcpy(etag, e, sizeof etag);
			if (etag[0] && etag[strlen(etag) - 1] == '"')
				etag[strlen(etag) - 1] = 0;
			ui_printf(GREEN "Uploaded %s in %lld.%lld s.%s" END "\n", sz, ms / 1000, ms % 1000 / 100,
			          !vs_strcasecmp(etag, md5hex) ? " The server's MD5 matches." : "");
			st.size = size;
			st.mtime = mtime;
			st.uploaded = plat_time(NULL) + g_skew;
			vs_strlcpy(st.md5, md5hex, sizeof st.md5);
			vs_strlcpy(st.target, target, sizeof st.target);
			state_save(state_file, &st);
			return VS_UPLOADED;
		}

		int retry = 0;
		if (rc) {
			ui_printf(RED "%s: %s" END "\n", rc == TLS_ERR_CERT ? "TLS" : "Network error", err);
			retry = rc != TLS_ERR_CERT;
		} else {
			xml_tag(g_resp.body, "Code", code, sizeof code);
			xml_tag(g_resp.body, "Message", msg, sizeof msg);
			ui_printf(RED "The server answered HTTP %d %s%s%s" END "\n", g_resp.status, code, msg[0] ? ": " : "",
			          msg);
			long long skew = g_resp.date > 0 ? g_resp.date - plat_time(NULL) : 0;
			long long diff = skew - g_skew;
			/* S3 refuses requests whose x-amz-date is more than 15 minutes off (403 RequestTimeTooSkewed
			 * on AWS; other servers differ), so trust the server's clock once if ours is far off. */
			if (g_resp.status >= 400 && g_resp.status < 500 && !skew_retried && (diff > 300 || diff < -300)) {
				ui_printf(YELLOW "The Vita's clock is %lld minutes off; retrying with the server's time." END "\n",
				          (skew < 0 ? -skew : skew) / 60);
				g_skew = skew;
				skew_retried = 1;
				attempt--; /* does not count */
				continue;
			}
			const char *hn = hint(g_resp.status, code);
			if (hn[0])
				ui_printf("%s\n", hn);
			retry = g_resp.status >= 500 || g_resp.status == 429 || g_resp.status == 408;
		}
		if (!retry || attempt >= attempts)
			return VS_ERROR;
		int wait = 2000 << (attempt - 1);
		ui_printf("Trying again in %d s...\n", wait / 1000);
		for (int t = 0; t < wait && !plat_cancel_requested(); t += 100)
			plat_sleep_ms(100);
	}
}


/* Only names emitted by Rubi's package_name, never arbitrary user Anki packages or .tmp. */
int sync_is_rubi_deck_name(const char *name)
{
	if (strlen(name) < 28)
		return 0;
	for (int i = 0; i < 17; i++) {
		char expected = i == 4 || i == 7 ? '-' : i == 10 ? '_' : 0;
		if (expected ? name[i] != expected : name[i] < '0' || name[i] > '9')
			return 0;
	}
	const char *p = name + 17;
	if (!strncmp(p, "-all", 4))
		p += 4;
	if (*p++ != '-' || *p < '1' || *p > '9')
		return 0;
	int singular = *p == '1' && (p[1] < '0' || p[1] > '9');
	while (*p >= '0' && *p <= '9')
		p++;
	if (strncmp(p, singular ? "card" : "cards", singular ? 4 : 5))
		return 0;
	p += singular ? 4 : 5;
	if (*p == '-') {
		p++;
		if (*p < '1' || *p > '9')
			return 0;
		int suffix = *p++ - '0';
		if (*p >= '0' && *p <= '9')
			suffix = suffix * 10 + *p++ - '0';
		if (suffix < 2 || (*p >= '0' && *p <= '9'))
			return 0;
	}
	return !strcmp(p, ".apkg");
}

typedef struct {
	const vs_config *cfg;
	int force, attempts, interactive;
	int seen, uploaded, unchanged, failed, stopped;
} launch_ctx;

static void launch_result(launch_ctx *ctx, int rc)
{
	if (rc == VS_UPLOADED)
		ctx->uploaded++;
	else if (rc == VS_UNCHANGED)
		ctx->unchanged++;
	else
		ctx->failed++;
}

static int upload_deck(const char *name, void *vctx)
{
	launch_ctx *ctx = vctx;
	if (plat_cancel_requested()) {
		ctx->stopped = 1;
		return 1;
	}
	if (!sync_is_rubi_deck_name(name))
		return 0;
	ctx->seen++;
	vs_config deck = *ctx->cfg;
	if (vs_snprintf(deck.source, sizeof deck.source, "%s/%s", ctx->cfg->anki_source, name) >= (int)sizeof deck.source ||
	    vs_snprintf(deck.key, sizeof deck.key, "%s%s", ctx->cfg->anki_prefix, name) >= (int)sizeof deck.key) {
		ui_printf(RED "Anki path or object key is too long: %s" END "\n", name);
		ctx->failed++;
		return 0;
	}
	/* Hash a length-delimited identity, so even names containing separators remain distinct. */
	char identity[1400], hex[65], state_file[320];
	int n = vs_snprintf(identity, sizeof identity, "%zu:%s|%zu:%s|%d|%d|%zu:%s|%zu:%s",
	                    strlen(deck.source), deck.source, strlen(deck.host), deck.host, deck.port,
	                    deck.virtual_host, strlen(deck.bucket), deck.bucket, strlen(deck.key), deck.key);
	unsigned char digest[32];
	if (n < 0 || n >= (int)sizeof identity || mbedtls_sha256((const unsigned char *)identity, (size_t)n, digest, 0)) {
		ctx->failed++;
		return 0;
	}
	vs_hex(digest, sizeof digest, hex);
	if (vs_snprintf(state_file, sizeof state_file, "%s/state-%s.txt", plat_data_dir(), hex) >= (int)sizeof state_file) {
		ctx->failed++;
		return 0;
	}
	vs_strlcpy(deck.content_type, "application/octet-stream", sizeof deck.content_type);
	int rc = sync_one(&deck, state_file, ctx->force, ctx->attempts, ctx->interactive);
	launch_result(ctx, rc);
	if (rc == VS_NO_NETWORK || plat_cancel_requested()) {
		ctx->stopped = 1;
		return 1;
	}
	return 0;
}

int sync_run(int force, int attempts, int interactive)
{
	vs_config cfg;
	char err[256] = "", state_file[256];
	if (config_load(&cfg, err, sizeof err)) {
		ui_printf(RED "Settings: %s" END "\n", err);
		return VS_NO_CONFIG;
	}
	launch_ctx ctx = {&cfg, force, attempts, interactive, 0, 0, 0, 0, 0};
	state_path(state_file, sizeof state_file);
	int rc = sync_one(&cfg, state_file, force, attempts, interactive);
	/* New Rubi users can have exported cards before there is reading history. */
	if (rc != VS_NO_FILE) {
		ctx.seen++;
		launch_result(&ctx, rc);
	}
	if (rc == VS_NO_NETWORK || plat_cancel_requested())
		return rc == VS_NO_NETWORK ? rc : VS_ERROR;
	int scan = plat_each_file(cfg.anki_source, upload_deck, &ctx);
	if (scan < 0 && !ctx.stopped) {
		ui_printf(RED "Could not read Rubi Anki directory: %s" END "\n", cfg.anki_source);
		ctx.failed++;
	}
	ui_printf("Upload pass: %d uploaded, %d unchanged, %d failed.\n", ctx.uploaded, ctx.unchanged, ctx.failed);
	if (ctx.failed || ctx.stopped)
		return VS_ERROR;
	if (!ctx.seen) {
		ui_printf("No reading history or completed Rubi Anki exports yet.\n");
		return VS_NO_FILE;
	}
	return ctx.uploaded ? VS_UPLOADED : VS_UNCHANGED;
}
