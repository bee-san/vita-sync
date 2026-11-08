/* What the shared sync code needs from the platform.
 * plat_vita.c (+ main_vita.c) implements it on the Vita, main_host.c on Linux.
 * The shared code uses nothing from libc beyond pure string functions (memcpy, strlen, ...), and
 * Mbed TLS takes its memory only from plat_calloc, so its footprint is one fixed block. */
#ifndef VS_PLATFORM_H
#define VS_PLATFORM_H
#include <stddef.h>

/* Output: the app draws on screen and logs; the host prints. */
void ui_printf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void ui_progress(const char *fmt, ...) __attribute__((format(printf, 1, 2))); /* overwrites the line */

int plat_cancel_requested(void); /* 1 = the user (or module_stop) asked to stop */
void plat_sleep_ms(int ms);
void plat_keep_awake(void);       /* keeps the Vita from auto-suspending during an upload */
int plat_random(void *out, size_t n); /* 0 = ok */
long long plat_now_ms(void);      /* monotonic milliseconds */
long long plat_time(long long *t); /* UTC seconds since 1970 (also Mbed TLS's clock) */
/* 0 = connected. wait = 1: wait up to 20 s and say so on screen; 0: check once, quietly. */
int plat_net_ready(int wait);

/* Files. mtime is UTC seconds since 1970. 0 = exists. */
int plat_stat(const char *path, long long *size, long long *mtime);
/* Nonrecursive, regular files only; no symlinks. Callback receives a basename.
 * 0 = scanned, 1 = directory absent, -1 = I/O error or callback requested stop. */
int plat_each_file(const char *dir, int (*visit)(const char *name, void *ctx), void *ctx);
int plat_open_read(const char *path); /* handle >= 0, or < 0 */
int plat_read(int h, void *buf, size_t n); /* bytes read, 0 at end, < 0 on error */
void plat_close(int h);
/* Reads a whole small file and NUL-terminates it. Length, or -1. */
long plat_read_file(const char *path, char *buf, size_t n);
int plat_write_file(const char *path, const char *buf, size_t n); /* 0 = ok; replaces the file */

const char *plat_data_dir(void); /* config.ini, state.txt and logs live here */

/* Memory for Mbed TLS (and nothing else). */
void *plat_calloc(size_t n, size_t size);
void plat_free(void *p);

/* TCP */
int net_connect(const char *host, int port, char *err, size_t errn);
int net_send(int fd, const unsigned char *buf, size_t len);
int net_recv(int fd, unsigned char *buf, size_t len);
void net_close(int fd);

#endif

