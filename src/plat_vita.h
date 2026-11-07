/* Vita-only helpers shared by the app (main_vita.c) and the background app (bgapp_vita.c). */
#ifndef VS_PLAT_VITA_H
#define VS_PLAT_VITA_H

#define VS_DATA_DIR "ux0:data/VitaSync"

/* Reserves a memory block and makes it the heap behind plat_calloc. 0 = ok, else an Sce error. */
int vita_heap_init(unsigned size);
/* Loads and starts networking (with a pool of pool_size bytes) unless the process has already. */
void vita_net_init(unsigned pool_size);
/* Appends text to VS_DATA_DIR/<name> without ANSI colour codes. Starts a new file past 64 KB. */
void vita_log(const char *name, const char *text);

#endif
