#include "config.h"
#include "platform.h"
#include "util.h"

#include <string.h>

/* Built-in bucket and key (src/builtin.h, which git ignores; see builtin.h.example). A build with
 * it works without a config.ini; settings in config.ini that are not empty still win. */
#if __has_include("builtin.h")
#include "builtin.h"
#endif
#ifndef VS_BUILTIN_ENDPOINT
#define VS_BUILTIN_ENDPOINT ""
#define VS_BUILTIN_BUCKET ""
#define VS_BUILTIN_ACCESS_KEY_ID ""
#define VS_BUILTIN_SECRET_ACCESS_KEY ""
#endif
#ifndef VS_BUILTIN_OBJECT_KEY
#define VS_BUILTIN_OBJECT_KEY "rubi-history.csv"
#endif

int config_has_builtin(void)
{
	return VS_BUILTIN_ENDPOINT[0] && VS_BUILTIN_BUCKET[0] && VS_BUILTIN_ACCESS_KEY_ID[0] &&
	       VS_BUILTIN_SECRET_ACCESS_KEY[0];
}

static const char TEMPLATE[] =
	"# Vita Sync settings. Fill this in on a PC (VitaShell's FTP or USB mode) and keep it at\n"
	"# ux0:data/VitaSync/config.ini. Lines that start with # are ignored. A setting left empty\n"
	"# uses the one built into this copy of the app, if it has one.\n"
	"#\n"
	"# Backblaze B2: the bucket's page shows its endpoint, for example s3.us-west-004.backblazeb2.com.\n"
	"# Make a key under Application Keys, limited to this bucket: keyID is the access_key_id and\n"
	"# applicationKey is the secret_access_key.\n"
	"\n"
	"endpoint =\n"
	"bucket =\n"
	"access_key_id =\n"
	"secret_access_key =\n"
	"\n"
	"# The name of the file in the bucket. Folders are part of the name, as in vita/rubi-history.csv\n"
	"key = rubi-history.csv\n"
	"\n"
	"# Optional settings.\n"
	"# Region: worked out from Backblaze and AWS endpoints, otherwise us-east-1.\n"
	"# region = us-west-004\n"
	"# Addressing: path (https://endpoint/bucket/key) or virtual (https://bucket.endpoint/key).\n"
	"# addressing = path\n"
	"# source = ux0:data/VitaJPOverlay/history.csv\n"
	"# content_type = text/csv\n"
	"# Extra root certificates (PEM), for example for a self-hosted MinIO.\n"
	"# ca_file = ux0:data/VitaSync/ca.pem\n"
	"\n"
	"# Completed Rubi Anki exports are uploaded once per app launch too.\n"
	"# anki_source = ux0:data/VitaJPOverlay/anki\n"
	"# anki_prefix = anki/\n"
	"# By default the prefix is beside key: vita/history.csv -> vita/anki/.\n"
	"# Old background/poll/settle/max_wait settings are ignored.\n";

static int ends_with(const char *s, const char *suffix)
{
	size_t a = strlen(s), b = strlen(suffix);
	return a >= b && !vs_strcasecmp(s + a - b, suffix);
}

static void config_path(char *out, unsigned n) { vs_snprintf(out, n, "%s/config.ini", plat_data_dir()); }

void config_write_template(void)
{
	char p[256];
	long long size, mtime;
	config_path(p, sizeof p);
	if (plat_stat(p, &size, &mtime) != 0)
		plat_write_file(p, TEMPLATE, sizeof TEMPLATE - 1);
}

/* "https://host:port/whatever" -> host, port */
static int parse_endpoint(vs_config *c, const char *v, char *err, unsigned errn)
{
	if (!vs_strncasecmp(v, "http://", 7)) {
		vs_snprintf(err, errn, "endpoint must use https, not http");
		return -1;
	}
	if (!vs_strncasecmp(v, "https://", 8))
		v += 8;
	const char *end = v;
	while (*end && *end != '/' && *end != ':')
		end++;
	if (end == v || (size_t)(end - v) >= sizeof c->host) {
		vs_snprintf(err, errn, "endpoint is empty or too long");
		return -1;
	}
	memcpy(c->host, v, (size_t)(end - v));
	c->host[end - v] = 0;
	c->port = 443;
	if (*end == ':') {
		const char *e;
		long long port = vs_atoll(end + 1, &e);
		if (e == end + 1 || port < 1 || port > 65535) {
			vs_snprintf(err, errn, "endpoint has a bad port");
			return -1;
		}
		c->port = (int)port;
	}
	return 0;
}

static void derive_region(vs_config *c)
{
	if (c->region[0])
		return;
	const char *h = c->host;
	if (!vs_strncasecmp(h, "s3.", 3) && (ends_with(h, ".backblazeb2.com") || ends_with(h, ".amazonaws.com"))) {
		const char *r = h + 3, *dot = strchr(r, '.');
		if (dot && vs_strcasecmp(dot, ".amazonaws.com") != 0 && (size_t)(dot - r) < sizeof c->region) {
			memcpy(c->region, r, (size_t)(dot - r));
			c->region[dot - r] = 0;
		}
	} else if (ends_with(h, ".r2.cloudflarestorage.com")) {
		vs_strlcpy(c->region, "auto", sizeof c->region);
	}
	if (!c->region[0])
		vs_strlcpy(c->region, "us-east-1", sizeof c->region);
}

int config_load(vs_config *c, char *err, unsigned errn)
{
	static char text[8192];
	char path[256], key[64], val[512], endpoint[256], addressing[16] = "";
	memset(c, 0, sizeof *c);
	vs_strlcpy(endpoint, VS_BUILTIN_ENDPOINT, sizeof endpoint);
	vs_strlcpy(c->bucket, VS_BUILTIN_BUCKET, sizeof c->bucket);
	vs_strlcpy(c->access_key, VS_BUILTIN_ACCESS_KEY_ID, sizeof c->access_key);
	vs_strlcpy(c->secret_key, VS_BUILTIN_SECRET_ACCESS_KEY, sizeof c->secret_key);
	vs_strlcpy(c->key, VS_BUILTIN_OBJECT_KEY, sizeof c->key);
	vs_strlcpy(c->source, VS_DEFAULT_SOURCE, sizeof c->source);
	vs_strlcpy(c->content_type, "text/csv", sizeof c->content_type);
	vs_strlcpy(c->anki_source, VS_DEFAULT_ANKI_DIR, sizeof c->anki_source);

	config_path(path, sizeof path);
	if (plat_read_file(path, text, sizeof text) < 0) {
		if (!config_has_builtin()) {
			vs_snprintf(err, errn, "no %s", path);
			return -1;
		}
		text[0] = 0; /* the built-in settings are enough */
	}
	const char *p = text;
	while (vs_ini_next(&p, key, sizeof key, val, sizeof val)) {
		if (!strcmp(key, "endpoint") && val[0])
			vs_strlcpy(endpoint, val, sizeof endpoint);
		else if (!strcmp(key, "region"))
			vs_strlcpy(c->region, val, sizeof c->region);
		else if (!strcmp(key, "bucket") && val[0])
			vs_strlcpy(c->bucket, val, sizeof c->bucket);
		else if (!strcmp(key, "key") && val[0])
			vs_strlcpy(c->key, val[0] == '/' ? val + 1 : val, sizeof c->key);
		else if (!strcmp(key, "access_key_id") && val[0])
			vs_strlcpy(c->access_key, val, sizeof c->access_key);
		else if (!strcmp(key, "secret_access_key") && val[0])
			vs_strlcpy(c->secret_key, val, sizeof c->secret_key);
		else if (!strcmp(key, "addressing"))
			vs_strlcpy(addressing, val, sizeof addressing);
		else if (!strcmp(key, "source") && val[0])
			vs_strlcpy(c->source, val, sizeof c->source);
		else if (!strcmp(key, "content_type") && val[0])
			vs_strlcpy(c->content_type, val, sizeof c->content_type);
		else if (!strcmp(key, "ca_file"))
			vs_strlcpy(c->ca_file, val, sizeof c->ca_file);
		else if (!strcmp(key, "anki_source") && val[0])
			vs_strlcpy(c->anki_source, val, sizeof c->anki_source);
		else if (!strcmp(key, "anki_prefix") && val[0])
			vs_strlcpy(c->anki_prefix, val[0] == '/' ? val + 1 : val, sizeof c->anki_prefix);
	}

	if (!endpoint[0] || !c->bucket[0] || !c->access_key[0] || !c->secret_key[0]) {
		vs_snprintf(err, errn, "%s is empty in %s",
		            !endpoint[0] ? "endpoint" : !c->bucket[0] ? "bucket"
		            : !c->access_key[0] ? "access_key_id" : "secret_access_key", path);
		return -1;
	}
	if (parse_endpoint(c, endpoint, err, errn))
		return -1;
	if (strchr(c->bucket, '/')) {
		vs_snprintf(err, errn, "bucket must be just the bucket's name (put folders in key)");
		return -1;
	}
	if (!c->key[0]) {
		vs_snprintf(err, errn, "key is empty");
		return -1;
	}
	if (!vs_strcasecmp(addressing, "virtual"))
		c->virtual_host = 1;
	else if (!vs_strcasecmp(addressing, "path"))
		c->virtual_host = 0;
	else if (addressing[0]) {
		vs_snprintf(err, errn, "addressing must be path or virtual");
		return -1;
	} else /* AWS prefers bucket.host, but that breaks TLS for bucket names with dots */
		c->virtual_host = ends_with(c->host, ".amazonaws.com") && !strchr(c->bucket, '.');
	derive_region(c);
	if (!c->anki_prefix[0]) {
		const char *slash = strrchr(c->key, '/');
		size_t parent = slash ? (size_t)(slash - c->key + 1) : 0;
		if (parent + sizeof "anki/" > sizeof c->anki_prefix) {
			vs_snprintf(err, errn, "key leaves no room for the Anki prefix");
			return -1;
		}
		memcpy(c->anki_prefix, c->key, parent);
		vs_strlcpy(c->anki_prefix + parent, "anki/", sizeof c->anki_prefix - parent);
	} else if (c->anki_prefix[strlen(c->anki_prefix) - 1] != '/') {
		size_t n = strlen(c->anki_prefix);
		if (n + 2 > sizeof c->anki_prefix) {
			vs_snprintf(err, errn, "anki_prefix is too long");
			return -1;
		}
		c->anki_prefix[n] = '/';
		c->anki_prefix[n + 1] = 0;
	}
	return 0;
}

void config_host_header(const vs_config *c, char *out, unsigned n)
{
	char port[8] = "";
	if (c->port != 443)
		vs_snprintf(port, sizeof port, ":%d", c->port);
	if (c->virtual_host)
		vs_snprintf(out, n, "%s.%s%s", c->bucket, c->host, port);
	else
		vs_snprintf(out, n, "%s%s", c->host, port);
}

