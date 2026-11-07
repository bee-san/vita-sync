#ifndef VS_CONFIG_H
#define VS_CONFIG_H

#define VS_DEFAULT_SOURCE "ux0:data/VitaJPOverlay/history.csv"

typedef struct {
	char host[128];       /* endpoint host, without scheme or port */
	int port;             /* 443 unless the endpoint says otherwise */
	char region[64];
	char bucket[64];
	char key[512];        /* object key, without a leading slash */
	char access_key[128];
	char secret_key[128];
	int virtual_host;     /* 1: https://bucket.host/key  0: https://host/bucket/key */
	char source[256];     /* file to upload */
	char content_type[64];
	char ca_file[256];    /* extra root certificates (PEM), optional */
	int background;       /* 1: the app starts the background app (eboot2.bin) */
	int poll_seconds;     /* background app: how often to look at the file */
	int settle_seconds;   /* ...upload once the file has not changed for this long */
	int max_wait_seconds; /* ...or once a change has waited this long, even if it keeps changing */
} vs_config;

/* Reads plat_data_dir()/config.ini over the built-in settings. 0 = ok; otherwise err says what is wrong. */
int config_load(vs_config *c, char *err, unsigned errn);
/* 1 if this build has a bucket and key built in (src/builtin.h), so it needs no config.ini. */
int config_has_builtin(void);
/* Writes a config.ini to fill in, if there is none. */
void config_write_template(void);
/* "host[:port]" as sent in the Host header, for the bucket's addressing style. */
void config_host_header(const vs_config *c, char *out, unsigned n);

#endif
