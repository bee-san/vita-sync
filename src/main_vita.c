/* Foreground-only Vita Sync app: uploads Rubi's history and exported Anki decks when opened.
 * Further syncs require a button press. There is no background process or timer. */
#include <stdint.h>
#include "debugScreen.h"
#include "config.h"
#include "plat_vita.h"
#include "platform.h"
#include "sync.h"
#include "util.h"

#include <psp2/ctrl.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <stdarg.h>
#include <string.h>

#define VERSION "1.1.0"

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

static void header(void)
{
	psvDebugScreenPuts("\e[H\e[2J");
	sceIoRemove(VS_DATA_DIR "/app.log");
	ui_printf("\e[36;1mVita Sync " VERSION "\e[0m  -  Rubi history + Anki -> S3 / Backblaze B2\n");
	ui_printf("Uploads on opening this app. No background sync.\n\n");
}

int main(void)
{
	psvDebugScreenInit();
	sceCtrlSetSamplingMode(SCE_CTRL_MODE_DIGITAL);
	sceIoMkdir(VS_DATA_DIR, 0777);
	int heap = vita_heap_init(2 * 1024 * 1024);
	vita_net_init(1024 * 1024);
	config_write_template();

	int force = 0;
	for (;;) {
		header();
		if (heap < 0)
			ui_printf("\e[31mCould not reserve memory (0x%08x).\e[0m\n", heap);
		int rc = sync_run(force, 3, 1);
		if (rc == VS_NO_CONFIG)
			ui_printf("\nFill in " VS_DATA_DIR "/config.ini on a PC (VitaShell: FTP or USB),\n"
			          "then press X. The comments in the file explain each setting.\n");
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

