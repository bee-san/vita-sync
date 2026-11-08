#ifndef VS_SYNC_H
#define VS_SYNC_H

enum {
	VS_UPLOADED = 0,
	VS_UNCHANGED = 1,    /* same size and time as the last upload to the same place */
	VS_ERROR = -1,       /* shown already */
	VS_NO_NETWORK = -2,
	VS_NO_CONFIG = -3,
	VS_NO_FILE = -4,
};

typedef struct {
	long long size, mtime; /* of the source file at the last successful upload */
	long long uploaded;    /* when (UTC) */
	char md5[33];
	char target[1200];      /* host/bucket/key it went to */
} vs_state;

/* Uploads history and completed Rubi Anki packages if changed (or always, with force).
 * attempts: tries for network errors and 5xx answers. interactive: wait for Wi-Fi and give hints. */
int sync_run(int force, int attempts, int interactive);
int sync_state_load(vs_state *s); /* history state.txt, 0 = there is a state */
int sync_is_rubi_deck_name(const char *name); /* finalized exporter names only */

#endif

