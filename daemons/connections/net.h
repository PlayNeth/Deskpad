/* What network.c, wireless.c and newconn.c share: NetworkManager's devices, its saved connections and the active
 * ones, as last read (network.c reads them again a moment after NetworkManager says something changed). */
#ifndef DESKPAD_NET_H
#define DESKPAD_NET_H

#include "conn.h"

#include <time.h>

#define DEV NM ".Device"
#define MAX_DEVS 8
#define MAX_APS 64
#define MAX_SAVED 96
#define MAX_ACTIVE 16

/* device types (NMDeviceType) shown: wired, wireless, a mobile broadband modem */
enum { DT_WIRED = 1, DT_WIFI = 2, DT_MODEM = 8 };

/* device states (NMDeviceState) */
enum { ST_UNAVAILABLE = 20, ST_DISCONNECTED = 30, ST_PREPARE = 40, ST_ACTIVATED = 100, ST_FAILED = 120 };

typedef struct {
	NmSsid ssid;
	char name[SSID_SHOWN], path[128];   /* (its name as it's shown; the strongest access point of that name) */
	int strength, secure, sae, enterprise, wep, owe, active;
} Net;

typedef struct {
	char path[128], iface[32], conn_id[128], ip4[128], hw[32], active[128];
	uint32_t type, state, speed;   /* (speed: Mb/s) */
	Net nets[MAX_APS];
	int nnets, active_strength;
	char active_ssid[SSID_SHOWN];   /* (as it's shown) */
} Dev;

/* a saved connection (NetworkManager's settings): enough to list it */
typedef struct {
	char path[128], id[128], type[32], uuid[40], iface[32], mode[16];
	NmSsid ssid;
	char master[64], port_type[16];   /* (a bridge's or bond's port: whose, and which kind) */
	int priority, autoconnect, enterprise;
} Saved;

/* an active connection: which saved one, on which device, how far along */
typedef struct {
	char path[128], conn[128], dev[128];
	uint32_t state;   /* (1 activating, 2 activated, 3 deactivating) */
	char ip4[64];     /* (a VPN's, activated: its address) */
} Active;

extern Dev devs[MAX_DEVS];
extern int ndevs, have_nm, wifi_on;
extern Saved saved[MAX_SAVED];
extern int nsaved;
extern Active actives[MAX_ACTIVE];
extern int nactive;

void net_read_saved(void);                 /* (again, when they changed) */
const Saved *saved_for_ssid(const NmSsid *ssid);
const Active *active_of(const char *conn_path);
Dev *wifi_dev(void);
Dev *find_dev(const char *path);
void done_msg(const char *error, void *arg);   /* (an error: shown; then everything's read again) */
void net_windows_refill(void);             /* (network.c: what's read changed) */

/* the connection being made: did it work? (network.c watches it; a new one that fails goes again) */
void pending_start(const char *active, const char *created, const char *name);
const char *pending_name(void);            /* (its name; NULL: none is) */
void saved_toggle(const Saved *s);         /* a connection of its own (a VPN...) made, or ended */
int saved_is_vpn(const Saved *s);

/* iwd.c: iwd, when NetworkManager isn't there (have_iwd): its devices and known networks read into the above */
extern int have_iwd;
void iwd_read(void);
void iwd_watch(void);
void iwd_agent_start(void);
void iwd_connect(const Net *t);
void iwd_disconnect(const Dev *d);
void iwd_forget(const char *known_path);
void iwd_scan(const Dev *d);
void iwd_set_powered(int on, int quiet);
void iwd_hidden_open(void);

/* wireless.c */
int wifi_needs_key(const Net *t);          /* (its key's typed before connecting: secured, and not saved) */
int wifi_key_ok(const Net *t, const char *key);
void wifi_join(const Net *t, Dev *d, const char *key);   /* connected to (key NULL: asked for, if it needs one) */
void wifi_leave(const Dev *d);
void wifi_scan(void);
void wifi_fill(void);                      /* Wireless Networks, filled again */
void wifi_prefs_open(void);                /* the wireless adapter's Properties: the preferred networks */
void wifi_prefs_fill(void);
int wifi_open(void);                       /* (Wireless Networks is open: every network's read) */

/* newconn.c */
void newconn_open(UiWindow *owner);        /* New Connection: a VPN (imported, or made), PPPoE, a hotspot... */
void hidden_network_open(void);            /* a network that doesn't broadcast its name */
const char *net_kind_label(const char *type);   /* "Network Bridge", "VLAN"... (a connection's own row) */
int saved_is_port(const Saved *s, const char *master_uuid, const char *master_iface);

#endif
