/* The Vita side of platform.h. It uses Sce* calls and
 * pure string functions only; Mbed TLS's memory is one fixed block (vita_heap_init). */
#include "plat_vita.h"
#include "platform.h"
#include "util.h"

#include <psp2/io/fcntl.h>
#include <psp2/io/dirent.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/clib.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/rng.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/net/net.h>
#include <psp2/net/netctl.h>
#include <psp2/rtc.h>
#include <psp2/sysmodule.h>
#include <mbedtls/platform_time.h>
#include <string.h>

#define LOG_MAX (64 * 1024)
#define TICKS_TO_1970 62135596800LL /* seconds from 0001-01-01 (RTC ticks) to 1970-01-01 */

static SceClibMspace g_mspace;

/* ---------- memory ---------- */

int vita_heap_init(unsigned size)
{
	if (g_mspace)
		return 0;
	size = (size + 0xFFFu) & ~0xFFFu;
	SceUID block = sceKernelAllocMemBlock("VitaSyncHeap", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW, size, NULL);
	if (block < 0)
		return block;
	void *base = NULL;
	if (sceKernelGetMemBlockBase(block, &base) < 0 || !(g_mspace = sceClibMspaceCreate(base, size))) {
		sceKernelFreeMemBlock(block);
		return -1;
	}
	return 0;
}

void *plat_calloc(size_t n, size_t size)
{
	if (!g_mspace || (size && n > (size_t)-1 / size))
		return NULL;
	return sceClibMspaceCalloc(g_mspace, n, size);
}

void plat_free(void *p)
{
	if (p && g_mspace)
		sceClibMspaceFree(g_mspace, p);
}

/* ---------- time, randomness, power ---------- */

void plat_sleep_ms(int ms) { sceKernelDelayThread((SceUInt)ms * 1000); }
void plat_keep_awake(void) { sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DISABLE_AUTO_SUSPEND); }
const char *plat_data_dir(void) { return VS_DATA_DIR; }
long long plat_now_ms(void) { return (long long)(sceKernelGetProcessTimeWide() / 1000); }

/* MBEDTLS_PLATFORM_MS_TIME_ALT */
mbedtls_ms_time_t mbedtls_ms_time(void) { return (mbedtls_ms_time_t)plat_now_ms(); }

long long plat_time(long long *t)
{
	SceRtcTick tick;
	long long now = 0;
	if (sceRtcGetCurrentTick(&tick) >= 0) /* UTC, microseconds since year 1 */
		now = (long long)(tick.tick / 1000000) - TICKS_TO_1970;
	if (t)
		*t = now;
	return now;
}

int plat_random(void *out, size_t n)
{
	unsigned char *p = out;
	while (n) {
		size_t k = n > 64 ? 64 : n;
		if (sceKernelGetRandomNumber(p, k) < 0)
			return -1;
		p += k;
		n -= k;
	}
	return 0;
}

/* ---------- files ---------- */

int plat_stat(const char *path, long long *size, long long *mtime)
{
	SceIoStat st;
	if (sceIoGetstat(path, &st) < 0 || !SCE_S_ISREG(st.st_mode))
		return 1;
	*size = st.st_size;
	SceDateTime t = st.st_mtime; /* the Vita keeps file times in UTC */
	*mtime = vs_epoch(t.year, t.month, t.day, t.hour, t.minute, t.second);
	return 0;
}

int plat_each_file(const char *dir, int (*visit)(const char *name, void *ctx), void *ctx)
{
	SceIoStat st;
	/* Rubi creates this directory only when the first package is exported. */
	int rc = sceIoGetstat(dir, &st);
	if (rc < 0)
		return rc == (int)0x80010002 ? 1 : -1; /* ENOENT */
	if (!SCE_S_ISDIR(st.st_mode))
		return -1;
	SceUID d = sceIoDopen(dir);
	if (d < 0)
		return -1;
	SceIoDirent ent;
	int result = 0;
	for (;;) {
		memset(&ent, 0, sizeof ent);
		rc = sceIoDread(d, &ent);
		if (rc <= 0) {
			if (rc < 0)
				result = -1;
			break;
		}
		if (SCE_S_ISREG(ent.d_stat.st_mode) && visit(ent.d_name, ctx)) {
			result = -1;
			break;
		}
	}
	if (sceIoDclose(d) < 0)
		result = -1;
	return result;
}

int plat_open_read(const char *path) { return sceIoOpen(path, SCE_O_RDONLY, 0); }
int plat_read(int h, void *buf, size_t n) { return sceIoRead(h, buf, n); }
void plat_close(int h) { sceIoClose(h); }

long plat_read_file(const char *path, char *buf, size_t n)
{
	if (!n)
		return -1;
	SceUID fd = sceIoOpen(path, SCE_O_RDONLY, 0);
	if (fd < 0)
		return -1;
	size_t got = 0;
	int r;
	while (got + 1 < n && (r = sceIoRead(fd, buf + got, n - 1 - got)) > 0)
		got += (size_t)r;
	sceIoClose(fd);
	buf[got] = 0;
	return (long)got;
}

int plat_write_file(const char *path, const char *buf, size_t n)
{
	char tmp[300];
	vs_snprintf(tmp, sizeof tmp, "%s.tmp", path);
	SceUID fd = sceIoOpen(tmp, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0666);
	if (fd < 0)
		return -1;
	int ok = sceIoWrite(fd, buf, n) == (int)n;
	sceIoClose(fd);
	if (!ok) {
		sceIoRemove(tmp);
		return -1;
	}
	sceIoRemove(path); /* sceIoRename does not replace */
	return sceIoRename(tmp, path) < 0 ? -1 : 0;
}

void vita_log(const char *name, const char *text)
{
	char path[128], old[136], clean[1024];
	size_t o = 0;
	for (const char *p = text; *p && o + 1 < sizeof clean; p++) {
		if (*p == '\e' && p[1] == '[') { /* drop colour codes */
			p += 2;
			while (*p && !((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z')))
				p++;
			if (!*p)
				break;
			continue;
		}
		if (*p != '\r')
			clean[o++] = *p;
	}
	vs_snprintf(path, sizeof path, "%s/%s", VS_DATA_DIR, name);
	SceIoStat st;
	if (sceIoGetstat(path, &st) >= 0 && st.st_size > LOG_MAX) {
		vs_snprintf(old, sizeof old, "%s.old", path);
		sceIoRemove(old);
		sceIoRename(path, old);
	}
	SceUID fd = sceIoOpen(path, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_APPEND, 0666);
	if (fd < 0)
		return;
	sceIoWrite(fd, clean, o);
	sceIoClose(fd);
}

/* ---------- network ---------- */

void vita_net_init(unsigned pool_size)
{
	pool_size = (pool_size + 0xFFFu) & ~0xFFFu;
	sceSysmoduleLoadModule(SCE_SYSMODULE_NET);
	if (sceNetShowNetstat() == (int)SCE_NET_ERROR_ENOTINIT) {
		SceUID block = sceKernelAllocMemBlock("VitaSyncNet", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW, pool_size, NULL);
		void *base = NULL;
		if (block >= 0 && sceKernelGetMemBlockBase(block, &base) >= 0) {
			SceNetInitParam p = {base, (int)pool_size, 0};
			sceNetInit(&p);
		}
	}
	sceNetCtlInit(); /* fails harmlessly when it is already running */
}

int plat_net_ready(int wait)
{
	int state = 0;
	for (int i = 0; i < (wait ? 200 : 1); i++) {
		if (sceNetCtlInetGetState(&state) >= 0 && state == SCE_NETCTL_STATE_CONNECTED)
			return 0;
		if (!wait)
			return -1;
		if (i == 0)
			ui_printf("Waiting for Wi-Fi...\n");
		if (plat_cancel_requested())
			break;
		sceKernelDelayThread(100 * 1000);
	}
	ui_printf("\e[31mNo Wi-Fi connection. Turn on Wi-Fi and press X.\e[0m\n");
	return -1;
}

int net_connect(const char *host, int port, char *err, size_t errn)
{
	SceNetInAddr addr;
	int rid = sceNetResolverCreate("vitasync-dns", NULL, 0);
	if (rid < 0) {
		vs_snprintf(err, errn, "DNS: 0x%08x", rid);
		return -1;
	}
	int r = sceNetResolverStartNtoa(rid, host, &addr, 10 * 1000 * 1000, 3, 0);
	sceNetResolverDestroy(rid);
	if (r < 0) {
		vs_snprintf(err, errn, "can't find %s (0x%08x)", host, r);
		return -1;
	}
	int fd = sceNetSocket("vitasync-tcp", SCE_NET_AF_INET, SCE_NET_SOCK_STREAM, 0);
	if (fd < 0) {
		vs_snprintf(err, errn, "socket: 0x%08x", fd);
		return -1;
	}
	int timeout = 30 * 1000 * 1000;
	sceNetSetsockopt(fd, SCE_NET_SOL_SOCKET, SCE_NET_SO_RCVTIMEO, &timeout, sizeof timeout);
	sceNetSetsockopt(fd, SCE_NET_SOL_SOCKET, SCE_NET_SO_SNDTIMEO, &timeout, sizeof timeout);
	SceNetSockaddrIn sin;
	memset(&sin, 0, sizeof sin);
	sin.sin_len = sizeof sin;
	sin.sin_family = SCE_NET_AF_INET;
	sin.sin_port = sceNetHtons((unsigned short)port);
	sin.sin_addr = addr;
	r = sceNetConnect(fd, (SceNetSockaddr *)&sin, sizeof sin);
	if (r < 0) {
		sceNetSocketClose(fd);
		vs_snprintf(err, errn, "can't connect to %s:%d (0x%08x)", host, port, r);
		return -1;
	}
	return fd;
}

int net_send(int fd, const unsigned char *b, size_t n)
{
	int r = sceNetSend(fd, b, n, 0);
	return r < 0 ? -1 : r;
}

int net_recv(int fd, unsigned char *b, size_t n)
{
	int r = sceNetRecv(fd, b, n, 0);
	return r < 0 ? -1 : r;
}

void net_close(int fd) { sceNetSocketClose(fd); }

