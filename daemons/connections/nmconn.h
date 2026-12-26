/* A NetworkManager connection's settings, as a tree read from GetSettings (and GetSecrets) that's written back
 * whole with Update or AddConnection: what Deskpad's dialogs don't touch goes back as it came. Sections
 * ("ipv4", "802-11-wireless"...) hold keys; values are D-Bus values of any type. */
#ifndef DESKPAD_NMCONN_H
#define DESKPAD_NMCONN_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "sdbus.h"

#define NM "org.freedesktop.NetworkManager"
#define NM_PATH "/org/freedesktop/NetworkManager"
#define NM_SETTINGS NM_PATH "/Settings"

/* a D-Bus value: a basic one (the letter of its type), or a container: 'a' (its element's signature in sig),
   'v' (sig: what's in it), 'r' a struct, 'e' a dict entry (sig: their contents) */
typedef struct NmVal {
	char type;
	char *sig;
	union { int64_t i; uint64_t u; double d; char *s; } x;
	struct NmVal *kids;
	int n;
} NmVal;

typedef struct {
	char path[128];   /* (empty: a new one, added on saving) */
	NmVal root;       /* a{sa{sv}} */
} NmConn;

/* a wireless network's name: bytes, not text (any of them, a NUL too) */
typedef struct {
	uint8_t b[32];
	int len;
} NmSsid;
#define SSID_SHOWN 136   /* (room for one as text: each byte \xNN at worst) */

static inline int nm_ssid_eq(const NmSsid *a, const NmSsid *b)
{
	return a->len == b->len && !memcmp(a->b, b->b, (size_t)a->len);
}

NmConn *nmc_load(const char *path);   /* NULL when it couldn't be read */
NmConn *nmc_load_light(const char *path);   /* (without its secrets: to list it) */
NmConn *nmc_read(sd_bus_message *m);        /* (an a{sa{sv}} in a message, as NetworkManager sends one) */
NmConn *nmc_new(const char *type, const char *id);   /* a new one: connection.{id, uuid, type} */
void nmc_free(NmConn *c);
/* saved: Update, or AddConnection for a new one; done(NULL or the error's message, the new path or NULL, arg) */
int nmc_save(NmConn *c, void (*done)(const char *error, const char *path, void *arg), void *arg);

/* reading: the value of a key (NULL: not there) and the usual shapes of it */
const NmVal *nmc_get(const NmConn *c, const char *sec, const char *key);
const char *nmc_str(const NmConn *c, const char *sec, const char *key, const char *def);
int64_t nmc_int(const NmConn *c, const char *sec, const char *key, int64_t def);   /* any number or a boolean */
int nmc_bytes(const NmConn *c, const char *sec, const char *key, char *out, size_t n);   /* ay as text */
int nmc_ssid(const NmConn *c, NmSsid *out);   /* 802-11-wireless.ssid (len 0: none) */
/* the items of an as (or au IPv4 addresses, aay IPv6 ones, ay[] certificate paths) as text: how many */
int nmc_list(const NmConn *c, const char *sec, const char *key, char (*out)[256], int max);
/* an aa{sv}: each dict's keys and values as "key=value" text joined with \x1f (addresses, routes, peers) */
int nmc_dicts(const NmConn *c, const char *sec, const char *key, char (*out)[1024], int max);
const char *nmc_dict_get(const char *dict, const char *key, char *out, size_t n);
int nmc_has_section(const NmConn *c, const char *sec);
const char *nmc_type(const NmConn *c);   /* connection.type */

/* writing (the section's made if it isn't there) */
void nmc_set_str(NmConn *c, const char *sec, const char *key, const char *v);
void nmc_set_u32(NmConn *c, const char *sec, const char *key, uint32_t v);
void nmc_set_i32(NmConn *c, const char *sec, const char *key, int32_t v);
void nmc_set_i64(NmConn *c, const char *sec, const char *key, int64_t v);
void nmc_set_bool(NmConn *c, const char *sec, const char *key, int v);
void nmc_set_bytes(NmConn *c, const char *sec, const char *key, const void *p, size_t n);
void nmc_set_strv(NmConn *c, const char *sec, const char *key, char (*items)[256], int n);
void nmc_set_path(NmConn *c, const char *sec, const char *key, const char *file);   /* a certificate: file:// */
/* the lists below, written from the items shown of them (the first LE_MAX): what's in one that isn't shown stays (a route's
   other attributes, a DNS server's name for TLS, the items past LE_MAX). n -1: nothing in it at all */
/* IP addresses: ipv4.dns (au) or ipv6.dns (aay) from text */
void nmc_set_dns(NmConn *c, const char *sec, char (*items)[256], int n);
/* address-data / route-data: "address/prefix", "dest/prefix next-hop metric" (the old addresses/routes keys go) */
void nmc_set_addresses(NmConn *c, const char *sec, char (*items)[256], int n);
void nmc_set_routes(NmConn *c, const char *sec, char (*items)[256], int n);
/* a{ss} (vpn.data, vpn.secrets) from "key=value" items */
void nmc_set_map(NmConn *c, const char *sec, const char *key, char (*items)[1024], int n);
int nmc_map(const NmConn *c, const char *sec, const char *key, char (*out)[1024], int max);
/* wireguard.peers from dicts as nmc_dicts gives them */
void nmc_set_peers(NmConn *c, char (*items)[1024], int n);
void nmc_unset(NmConn *c, const char *sec, const char *key);
void nmc_drop(NmConn *c, const char *sec);

/* IPv4 text <-> prefix lengths */
int nm_mask_prefix(const char *mask);          /* "255.255.255.0" -> 24; also "24"; -1 when neither */
void nm_prefix_mask(int prefix, char *out, size_t n);
int nm_ip_valid(const char *s, int family);   /* 4 or 6 */
int nm_psk_valid(const char *s);   /* a WPA passphrase: 8 to 63 characters, or the key itself, 64 hex digits */

/* the computer's user names: connection.permissions "user:NAME:" */
const char *nm_me(void);

/* text from the air (a network's name, a device's) as it's shown: UTF-8 as it is, but control characters, ones
   that turn the text around, and bytes that aren't UTF-8 as \xNN; cut where a character ends */
void nm_shown(const void *p, size_t len, char *out, size_t n);
void nm_ssid_shown(const NmSsid *s, char *out, size_t n);

#endif
