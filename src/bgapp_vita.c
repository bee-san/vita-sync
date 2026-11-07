/* eboot2.bin: Vita Sync's background application.
 *
 * The app (eboot.bin) starts it with sceBgAppUtilStartBgApp. It runs in a process of its own beside
 * games, so it takes nothing from SceShell's memory (which has almost none to spare while a game
 * runs), and it lives until Vita Sync's LiveArea is closed or a game asks for extended memory.
 * It runs watch_run() (watch.c): checks the file every poll_seconds and uploads it once it settles.
 * What it says goes to ux0:data/VitaSync/bg.log; a failed upload also raises a notification. */
#include "plat_vita.h"
#include "platform.h"
#include "util.h"
#include "watch.h"

#include <psp2/io/stat.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/notificationutil.h>
#include <psp2/sysmodule.h>
#include <stdarg.h>
#include <string.h>

#define HEAP_SIZE (512 * 1024)     /* Mbed TLS; a sync peaks near 100 KB */
#define NET_POOL (256 * 1024)

int _newlib_heap_size_user = 64 * 1024; /* nothing here uses malloc; keep newlib's heap small */

static int g_line_start = 1, g_notify_ok;

/* Each line of the log starts with the UTC time. */
void ui_printf(const char *fmt, ...)
{
	char msg[1024], out[1400], stamp[21];
	va_list ap;
	va_start(ap, fmt);
	vs_vsnprintf(msg, sizeof msg, fmt, ap);
	va_end(ap);
	vs_iso8601(plat_time(NULL), stamp);
	size_t o = 0;
	for (const char *p = msg; *p && o + 24 < sizeof out; p++) {
		if (g_line_start) {
			for (const char *s = stamp; *s; s++)
				out[o++] = *s;
			out[o++] = ' ';
			g_line_start = 0;
		}
		out[o++] = *p;
		if (*p == '\n')
			g_line_start = 1;
	}
	out[o] = 0;
	vita_log("bg.log", out);
}

void ui_progress(const char *fmt, ...) { (void)fmt; } /* nobody is watching */

void ui_notify(const char *text)
{
	static SceWChar16 buf[0x410 / 2]; /* the size sceNotificationUtilSendNotification wants */
	if (!g_notify_ok)
		return;
	memset(buf, 0, sizeof buf);
	for (int i = 0; text[i] && i < SCE_NOTIFICATIONUTIL_TEXT_MAX; i++)
		buf[i] = (unsigned char)text[i]; /* our messages are ASCII */
	sceNotificationUtilSendNotification(buf);
}

int plat_cancel_requested(void) { return 0; } /* the system ends this process */

int main(void)
{
	sceIoMkdir(VS_DATA_DIR, 0777);
	int r = vita_heap_init(HEAP_SIZE);
	if (r < 0) {
		ui_printf("Could not reserve memory (0x%08x); background sync is off.\n", r);
		sceKernelExitProcess(0);
		return 0;
	}
	if (sceSysmoduleLoadModule(SCE_SYSMODULE_NOTIFICATION_UTIL) >= 0 && sceNotificationUtilBgAppInitialize() >= 0)
		g_notify_ok = 1;
	vita_net_init(NET_POOL);
	watch_run();
	sceKernelExitProcess(0);
	return 0;
}
