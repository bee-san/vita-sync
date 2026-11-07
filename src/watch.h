#ifndef VS_WATCH_H
#define VS_WATCH_H
/* The background loop: looks at the source file every poll_seconds and uploads it once it has
 * settled (or a change has waited max_wait_seconds). Returns when plat_cancel_requested(). */
void watch_run(void);
#endif
