/* Vita Sync app (eboot.bin): uploads Rubi's history.csv to an S3 bucket (Backblaze B2, AWS, R2,
 * MinIO...) when started, then starts the background app (eboot2.bin, bgapp_vita.c), which keeps
 * uploading beside games. */
#include <stdint.h>
#include "debugScreen.h"
#include "config.h"
#include "plat_vita.h"
#include "platform.h"
#include "sync.h"
#include "util.h"

#include <psp2/bgapputil.h>
#include <psp2/ctrl.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/sysmodule.h>
#include <stdarg.h>
#include <string.h>

#define VERSION "1.0"

static unsigned g_prev_buttons;

void ui_printf(const char *fmt, ...)
{
	char buf[2048];
	va_list ap;
	va_start(ap, fmt);
	vs_vsnprintf(buf, sizeof buf, fmt, ap);
	va_end(ap);
	psvDebugScreenPuts(buf);
	vita_log("app.log", buf);
}

void ui_progress(const char *fmt, ...)
{
	char buf[512];
	va_list ap;
	buf[0] = '\r';
	va_start(ap, fmt);
	vs_vsnprintf(buf + 1, sizeof buf - 1, fmt, ap);
	va_end(ap);
	psvDebugScreenPuts(buf);
}

static unsigned buttons(void)
{
	SceCtrlData pad;
	memset(&pad, 0, sizeof pad);
	sceCtrlPeekBufferPositive(0, &pad, 1);
	return pad.buttons;
}

static unsigned pressed(void)
{
	unsigned b = buttons(), p = b & ~g_prev_buttons;
	g_prev_buttons = b;
	return p;
}

int plat_cancel_requested(void) { return (buttons() & SCE_CTRL_CIRCLE) != 0; }
void ui_notify(const char *text) { (void)text; } /* the screen says it already */

#define BG_NOT_STARTED 1

/* Starts eboot2.bin. BGFTP passes 0; VitaSDK's header says the mode must be 1, so try both. */
static int start_background(void)
{
	sceSysmoduleLoadModule(SCE_SYSMODULE_BG_APP_UTIL);
	int r = sceBgAppUtilStartBgApp(0);
	if (r == (int)SCE_BGAPP_UTIL_ERROR_INVALID_ARG)
		r = sceBgAppUtilStartBgApp(1);
	return r;
}

static void show_background(int on, int bg)
{
	if (!on)
		ui_printf("\nBackground sync: off (background = off in config.ini).\n");
	else if (bg == 0)
		ui_printf("\nBackground sync: \e[32mon\e[0m. It keeps uploading beside games until you close this\n"
		          "app's LiveArea, or a game needs extra memory. Log: " VS_DATA_DIR "/bg.log\n");
	else if (bg != BG_NOT_STARTED)
		ui_printf("\n\e[33mBackground sync did not start (0x%08x).\e[0m If it is already running this is\n"
		          "harmless; see " VS_DATA_DIR "/bg.log.\n", bg);
}

static void header(void)
{
	psvDebugScreenPuts("\e[H\e[2J");
	sceIoRemove(VS_DATA_DIR "/app.log");
	ui_printf("\e[36;1mVita Sync " VERSION "\e[0m  -  Rubi history -> S3 / Backblaze B2\n\n");
}

int main(void)
{
	psvDebugScreenInit();
	sceCtrlSetSamplingMode(SCE_CTRL_MODE_DIGITAL);
	sceIoMkdir(VS_DATA_DIR, 0777);
	int heap = vita_heap_init(2 * 1024 * 1024);
	vita_net_init(1024 * 1024);
	config_write_template();

	int force = 0, bg = BG_NOT_STARTED;
	for (;;) {
		header();
		if (heap < 0)
			ui_printf("\e[31mCould not reserve memory (0x%08x).\e[0m\n", heap);
		int rc = sync_run(force, 3, 1);
		if (rc == VS_NO_CONFIG)
			ui_printf("\nFill in " VS_DATA_DIR "/config.ini on a PC (VitaShell: FTP or USB),\n"
			          "then press X. The comments in the file explain each setting.\n");
		vs_config cfg;
		char err[160];
		if (config_load(&cfg, err, sizeof err) == 0) {
			if (cfg.background && bg == BG_NOT_STARTED) /* after our own upload, so they don't race */
				bg = start_background();
			show_background(cfg.background, bg);
		}
		force = 0;
		ui_printf("\n\e[37;1mX\e[0m sync again   \e[37;1m\x1e\e[0m upload anyway   \e[37;1mO\e[0m quit\n");
		/* wait for O (cancel) to be released, or the app would quit at once */
		while (buttons())
			sceKernelDelayThread(20 * 1000);
		g_prev_buttons = 0;
		for (;;) {
			unsigned b = pressed();
			if (b & SCE_CTRL_CROSS)
				break;
			if (b & SCE_CTRL_TRIANGLE) {
				force = 1;
				break;
			}
			if (b & SCE_CTRL_CIRCLE)
				goto quit;
			sceKernelDelayThread(20 * 1000);
		}
	}
quit:
	sceKernelExitProcess(0);
	return 0;
}
