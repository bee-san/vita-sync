/* Linux build: runs the same sync code as the Vita, for tests.
 *   vitasync_host --selftest               known answers for SigV4, snprintf, dates, ini; no network
 *   vitasync_host [--data DIR] [--force]   one sync with DIR/config.ini (default ./hostdata)
 * VS_CLOCK_OFFSET=<seconds> skews our clock, to test the clock correction. */
#define _GNU_SOURCE
#include "config.h"
#include "platform.h"
#include "sigv4.h"
#include "sync.h"
#include "util.h"

#include <fcntl.h>
#include <dirent.h>
#include <errno.h>
#include <malloc.h>
#include <netdb.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#include <mbedtls/platform_time.h>

static const char *g_dir = "hostdata";
static volatile sig_atomic_t g_stop;
static long long g_clock_offset;

void ui_printf(const char *fmt, ...)
{
	char buf[4096];
	va_list ap;
	va_start(ap, fmt);
	vs_vsnprintf(buf, sizeof buf, fmt, ap);
	va_end(ap);
	fputs(buf, stdout);
	fflush(stdout);
}

void ui_progress(const char *fmt, ...)
{
	char buf[512];
	va_list ap;
	va_start(ap, fmt);
	vs_vsnprintf(buf, sizeof buf, fmt, ap);
	va_end(ap);
	printf("\r%s", buf);
	fflush(stdout);
}

int plat_cancel_requested(void) { return g_stop != 0; }
void plat_sleep_ms(int ms) { usleep((useconds_t)ms * 1000); }
void plat_keep_awake(void) {}
int plat_random(void *out, size_t n) { return getrandom(out, n, 0) == (ssize_t)n ? 0 : -1; }
int plat_net_ready(int wait) { (void)wait; return 0; }
const char *plat_data_dir(void) { return g_dir; }
/* Tracks the peak, to size the Vita's heap (printed with VS_MEMSTATS=1). */
static size_t g_heap_now, g_heap_peak;

void *plat_calloc(size_t n, size_t size)
{
	void *p = calloc(n, size);
	if (p) {
		g_heap_now += malloc_usable_size(p);
		if (g_heap_now > g_heap_peak)
			g_heap_peak = g_heap_now;
	}
	return p;
}

void plat_free(void *p)
{
	if (p)
		g_heap_now -= malloc_usable_size(p);
	free(p);
}

long long plat_now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

mbedtls_ms_time_t mbedtls_ms_time(void) { return (mbedtls_ms_time_t)plat_now_ms(); }

long long plat_time(long long *t)
{
	long long now = (long long)time(NULL) + g_clock_offset;
	if (t)
		*t = now;
	return now;
}

int plat_stat(const char *path, long long *size, long long *mtime)
{
	struct stat st;
	if (lstat(path, &st) || !S_ISREG(st.st_mode))
		return 1;
	*size = st.st_size;
	*mtime = st.st_mtime;
	return 0;
}

int plat_each_file(const char *dir, int (*visit)(const char *name, void *ctx), void *ctx)
{
	struct stat st;
	if (lstat(dir, &st))
		return errno == ENOENT ? 1 : -1;
	if (!S_ISDIR(st.st_mode))
		return -1;
	DIR *d = opendir(dir);
	if (!d)
		return -1;
	int rc = 0;
	struct dirent *ent;
	for (;;) {
		errno = 0;
		ent = readdir(d);
		if (!ent) {
			if (errno)
				rc = -1;
			break;
		}
		if (fstatat(dirfd(d), ent->d_name, &st, AT_SYMLINK_NOFOLLOW)) {
			rc = -1;
			break;
		}
		if (S_ISREG(st.st_mode) && visit(ent->d_name, ctx)) {
			rc = -1;
			break;
		}
	}
	if (closedir(d))
		rc = -1;
	return rc;
}

int plat_open_read(const char *path) { return open(path, O_RDONLY | O_NOFOLLOW); }
int plat_read(int h, void *buf, size_t n) { return (int)read(h, buf, n); }
void plat_close(int h) { close(h); }

long plat_read_file(const char *path, char *buf, size_t n)
{
	int fd = open(path, O_RDONLY);
	if (fd < 0 || !n)
		return -1;
	size_t got = 0;
	ssize_t r;
	while (got + 1 < n && (r = read(fd, buf + got, n - 1 - got)) > 0)
		got += (size_t)r;
	close(fd);
	buf[got] = 0;
	return (long)got;
}

int plat_write_file(const char *path, const char *buf, size_t n)
{
	char tmp[512];
	snprintf(tmp, sizeof tmp, "%s.tmp", path);
	FILE *f = fopen(tmp, "wb");
	if (!f)
		return -1;
	int ok = fwrite(buf, 1, n, f) == n;
	ok &= fclose(f) == 0;
	return ok && rename(tmp, path) == 0 ? 0 : -1;
}

int net_connect(const char *host, int port, char *err, size_t errn)
{
	struct addrinfo hints = {0}, *res;
	char ps[8];
	snprintf(ps, sizeof ps, "%d", port);
	hints.ai_family = AF_INET;
	hints.ai_socktype = SOCK_STREAM;
	if (getaddrinfo(host, ps, &hints, &res)) {
		vs_snprintf(err, errn, "can't find %s", host);
		return -1;
	}
	int fd = socket(res->ai_family, res->ai_socktype, 0);
	struct timeval tv = {30, 0};
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
	setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
	if (connect(fd, res->ai_addr, res->ai_addrlen)) {
		vs_snprintf(err, errn, "can't connect to %s:%d", host, port);
		close(fd);
		freeaddrinfo(res);
		return -1;
	}
	freeaddrinfo(res);
	return fd;
}

int net_send(int fd, const unsigned char *b, size_t n) { return (int)send(fd, b, n, MSG_NOSIGNAL); }
int net_recv(int fd, unsigned char *b, size_t n) { return (int)recv(fd, b, n, 0); }
void net_close(int fd) { close(fd); }

/* ---------- self-test ---------- */

static int g_fails;

/* The 6-byte buffers check truncation on purpose. */
#pragma GCC diagnostic ignored "-Wformat-truncation"
#define FMT(...)                                                                                                 \
	do {                                                                                                         \
		char a_[96], b_[96];                                                                                     \
		int ra_ = vs_snprintf(a_, sizeof a_, __VA_ARGS__), rb_ = snprintf(b_, sizeof b_, __VA_ARGS__);           \
		char at_[6], bt_[6];                                                                                     \
		int rat_ = vs_snprintf(at_, sizeof at_, __VA_ARGS__), rbt_ = snprintf(bt_, sizeof bt_, __VA_ARGS__);     \
		if (ra_ != rb_ || strcmp(a_, b_) || rat_ != rbt_ || strcmp(at_, bt_)) {                                  \
			printf("snprintf FAILED for %s: got \"%s\"(%d) want \"%s\"(%d)\n", #__VA_ARGS__, a_, ra_, b_, rb_); \
			g_fails++;                                                                                           \
		}                                                                                                        \
	} while (0)

static void test_fmt(void)
{
	int before = g_fails;
	FMT("plain");
	FMT("%d|%i|%u", -42, 7, 4000000000u);
	FMT("%5d|%-5d|%05d|%+d|% d", 42, 42, -42, 3, 3);
	FMT("%x|%X|%02x|%04X|%08x", 255, 255, 5, 0xbeef, 0xdeadbeef);
	FMT("%lld|%llu|%lld", -9000000000LL, 18000000000000000000ULL, (long long)-9223372036854775807LL - 1);
	FMT("%ld|%lu|%zu", -123456L, 123456UL, (size_t)99);
	FMT("%s|%10s|%-10s|%.3s|%.*s", "abc", "right", "left", "truncate", 2, "xyz");
	FMT("%c%c%%", 'o', 'k');
	FMT("%*d|%-*d", 6, 12, 6, 12);
	FMT("%.5d|%8.3d", 42, -7);
	FMT("%04d-%02d-%02dT%02d:%02d:%02dZ", 2026, 11, 7, 9, 5, 0);
	FMT("%s=%s", "", "(empty)");
	printf("snprintf               %s\n", g_fails == before ? "ok" : "FAILED");
}

static void test_dates(void)
{
	int before = g_fails;
	for (long long t = -2208988800LL; t < 7258118400LL; t += 86400LL * 13 + 3607) {
		time_t tt = (time_t)t;
		struct tm g;
		gmtime_r(&tt, &g);
		int y, mo, d, h, mi, s;
		vs_civil(t, &y, &mo, &d, &h, &mi, &s);
		if (y != g.tm_year + 1900 || mo != g.tm_mon + 1 || d != g.tm_mday || h != g.tm_hour || mi != g.tm_min ||
		    s != g.tm_sec || vs_epoch(y, mo, d, h, mi, s) != t) {
			printf("date FAILED at %lld\n", t);
			g_fails++;
			break;
		}
	}
	char iso[21], amz[17];
	vs_iso8601(1794043860LL, iso);
	vs_amzdate(1369353600LL, amz);
	if (strcmp(iso, "2026-11-07T09:31:00Z") || strcmp(amz, "20130524T000000Z")) {
		printf("date format FAILED: %s %s\n", iso, amz);
		g_fails++;
	}
	if (vs_parse_http_date("Sun, 06 Nov 1994 08:49:37 GMT") != 784111777LL ||
	    vs_parse_http_date("Sat, 07 Nov 2026 09:31:00 GMT") != 1794043860LL || vs_parse_http_date("garbage") != -1 ||
	    vs_parse_http_date("Sat, xx Nov 2026 10:51:00 GMT") != -1) {
		printf("http date FAILED\n");
		g_fails++;
	}
	printf("dates                  %s\n", g_fails == before ? "ok" : "FAILED");
}

static void test_ini(void)
{
	const char *text = "# comment\r\n  Endpoint = https://s3.example.com/ \r\n[section]\n; other\n"
	                   "secret_access_key=\"a b=c\"\nnovalue\nkey =\n";
	const char *p = text;
	char k[32], v[64];
	int ok = vs_ini_next(&p, k, sizeof k, v, sizeof v) && !strcmp(k, "endpoint") &&
	         !strcmp(v, "https://s3.example.com/") && vs_ini_next(&p, k, sizeof k, v, sizeof v) &&
	         !strcmp(k, "secret_access_key") && !strcmp(v, "a b=c") && vs_ini_next(&p, k, sizeof k, v, sizeof v) &&
	         !strcmp(k, "key") && !strcmp(v, "") && !vs_ini_next(&p, k, sizeof k, v, sizeof v);
	printf("ini                    %s\n", ok ? "ok" : "FAILED");
	g_fails += !ok;
}

static void test_deck_names(void)
{
	static const char *const good[] = {
		"2026-11-08_110000-1card.apkg",
		"2026-11-08_110000-20cards.apkg",
		"2026-11-08_110000-all-1card-2.apkg",
		"2026-11-08_110000-all-20000cards-99.apkg"
	};
	static const char *const bad[] = {
		"", "other.apkg", "2026-11-08_110000.apkg.tmp",
		"2026-11-08_110000-1card.apkg.tmp", "2026-11-08_110000-0cards.apkg",
		"2026-11-08_110000-1cards.apkg", "2026-11-08_110000-2card.apkg",
		"2026-11-08_110000-02cards.apkg", "2026-11-08_110000-2cards-1.apkg",
		"2026-11-08_110000-2cards-100.apkg", "../2026-11-08_110000-2cards.apkg",
		"2026-11-08_110000-2cards.apkg/extra", "2026-11-08_11ab00-2cards.apkg"
	};
	int before = g_fails;
	for (unsigned i = 0; i < sizeof good / sizeof good[0]; i++)
		g_fails += !sync_is_rubi_deck_name(good[i]);
	for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; i++)
		g_fails += sync_is_rubi_deck_name(bad[i]);
	printf("Rubi package names     %s\n", g_fails == before ? "ok" : "FAILED");
}

static void on_signal(int sig)
{
	(void)sig;
	g_stop = 1;
}

int main(int argc, char **argv)
{
	int force = 0;
	const char *off = getenv("VS_CLOCK_OFFSET");
	if (off)
		g_clock_offset = atoll(off);
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--selftest")) {
			test_fmt();
			test_dates();
			test_ini();
			test_deck_names();
			g_fails += sigv4_selftest();
			printf(g_fails ? "SELFTEST: %d failed\n" : "SELFTEST: ok\n", g_fails);
			return g_fails != 0;
		} else if (!strcmp(argv[i], "--force")) {
			force = 1;
		} else if (!strcmp(argv[i], "--data") && i + 1 < argc) {
			g_dir = argv[++i];
		} else {
			fprintf(stderr, "usage: %s [--selftest] [--data DIR] [--force]\n", argv[0]);
			return 2;
		}
	}
	mkdir(g_dir, 0700);
	config_write_template(); /* as the Vita app does */
	signal(SIGINT, on_signal);
	signal(SIGTERM, on_signal);
	int rc = sync_run(force, 3, 1);
	if (getenv("VS_MEMSTATS"))
		printf("TLS heap: peak %zu KB, still held %zu KB\n", g_heap_peak / 1024, g_heap_now / 1024);
	return rc == VS_UPLOADED || rc == VS_UNCHANGED ? 0 : 1;
}

