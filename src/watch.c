#include "watch.h"
#include "config.h"
#include "platform.h"
#include "sync.h"
#include "util.h"

#include <string.h>

#define MAX_BACKOFF_MS (30 * 60 * 1000LL)

static void sleep_s(int s)
{
	for (int t = 0; t < s * 10 && !plat_cancel_requested(); t++)
		plat_sleep_ms(100);
}

void watch_run(void)
{
	long long seen_size = -1, seen_mtime = -1, last_change = 0, pending_since = 0, next_try = 0;
	int fails = 0, config_ok = -1, notified = 0;
	vs_config cfg;
	char err[256], target[800];

	ui_printf("Background sync started.\n");
	while (!plat_cancel_requested()) {
		int poll = 60;
		if (config_load(&cfg, err, sizeof err)) {
			if (config_ok != 0)
				ui_printf("Settings: %s (waiting for config.ini)\n", err);
			config_ok = 0;
			sleep_s(poll);
			continue;
		}
		if (config_ok != 1)
			ui_printf("Watching %s -> %s/%s on %s\n", cfg.source, cfg.bucket, cfg.key, cfg.host);
		config_ok = 1;
		poll = cfg.poll_seconds;

		long long now = plat_now_ms(), size, mtime;
		if (plat_stat(cfg.source, &size, &mtime) == 0) {
			if (size != seen_size || mtime != seen_mtime) {
				seen_size = size;
				seen_mtime = mtime;
				last_change = now;
			}
			vs_state st;
			vs_snprintf(target, sizeof target, "%s/%s/%s", cfg.host, cfg.bucket, cfg.key);
			int pending = !(sync_state_load(&st) == 0 && st.size == size && st.mtime == mtime &&
			                !strcmp(st.target, target));
			if (!pending) {
				pending_since = 0;
				fails = 0;
				next_try = 0;
			} else {
				if (!pending_since)
					pending_since = now;
				int settled = now - last_change >= cfg.settle_seconds * 1000LL;
				int overdue = now - pending_since >= cfg.max_wait_seconds * 1000LL;
				if ((settled || overdue) && now >= next_try && plat_net_ready(0) == 0) {
					int rc = sync_run(0, 1, 0);
					if (rc == VS_UPLOADED || rc == VS_UNCHANGED) {
						fails = 0;
						next_try = 0;
						pending_since = 0; /* a change after this upload waits its own max_wait */
						notified = 0;
					} else if (rc != VS_NO_NETWORK) {
						long long backoff = 60 * 1000LL << (fails < 5 ? fails : 5);
						fails++;
						next_try = plat_now_ms() + (backoff < MAX_BACKOFF_MS ? backoff : MAX_BACKOFF_MS);
						ui_printf("Will try again in %lld min.\n", (next_try - plat_now_ms() + 59999) / 60000);
						if (!notified) /* once, until an upload works again */
							ui_notify("Vita Sync could not upload. Open Vita Sync to see why.");
						notified = 1;
					}
				}
			}
		}
		sleep_s(poll);
	}
	ui_printf("Background sync stopped.\n");
}
