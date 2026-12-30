/* deskpad-connections: the network (NetworkManager) and Bluetooth (BlueZ), as tray icons and windows. */
#ifndef DESKPAD_CONN_H
#define DESKPAD_CONN_H

#include "bus.h"
#include "config.h"
#include "i18n.h"
#include "ui.h"
#include "traypop.h"
#include "nmconn.h"

#include <stddef.h>
#include <stdint.h>

/* ---- main.c: the tray icons ---- */
enum { TRAY_NET, TRAY_BT };
void tray_changed(int which);   /* (its picture or its tooltip changed: drawn again) */
int tray_icon_on(int which);    /* deskpad.conf [connections] network_icon / bluetooth_icon */
void tray_icon_set(int which, int on);   /* (saved; Deskpad starts or stops the tray as asked) */
const char *network_icon(int kind, int strength, int offline);   /* (its name) */
void icon_network(Surface *s, int x, int y, int size, int kind, int strength, int offline);
void icon_bluetooth(Surface *s, int x, int y, int size, int on);

/* ---- D-Bus: a method called now, on the system bus (types and arguments as sd_bus_message_append's), and one
   property read now; each waits BUS_WAIT at most, so a daemon that's stuck can't stop the tray (and its agents)
   for long; 0 when it worked ---- */
#define BUS_WAIT (3 * 1000000ULL)
int call_now(sd_bus_message **reply, const char *dest, const char *path, const char *iface, const char *method,
             const char *types, ...);
int prop_get(const char *dest, const char *path, const char *iface, const char *name, const char *type,
             sd_bus_message **reply);   /* (the reply, read from its value on) */
int prop_s(const char *dest, const char *path, const char *iface, const char *name, char *out, size_t n);
int prop_u(const char *dest, const char *path, const char *iface, const char *name, uint32_t *out);
int prop_o(const char *dest, const char *path, const char *iface, const char *name, char *out, size_t n);
int prop_ao(const char *dest, const char *path, const char *iface, const char *name, char (*out)[128], int max);
int prop_set_b(const char *dest, const char *path, const char *iface, const char *name, int v,
               void (*done)(const char *error, void *arg), void *arg);

/* ---- popup.c: what a click on either icon shows ---- */
void popup_open(int which, const TrayIcon *from);
void popup_fill(int which);   /* (what's known of the network, or of Bluetooth, changed) */
int popup_shows(int which);
void popup_answered(const char *path);   /* (a device asked to connect did, or didn't) */

/* ---- network.c ---- */
enum { NK_NONE, NK_WIRED, NK_WIFI };
typedef struct {
	int available;      /* NetworkManager is there (or iwd) */
	int iwd;            /* (iwd, without NetworkManager: Wi-Fi alone) */
	int kind;           /* what's carrying the connection now (NK_NONE: nothing) */
	int strength;       /* (wifi: 0..100) */
	int wifi_present, wifi_enabled;
	char tip[256];
} NetSummary;
void net_start(void);   /* (watches NetworkManager, or iwd; tray_changed(TRAY_NET) when something changes) */
void net_agent_start(void);   /* (the passwords they need: asked for in this program) */
const NetSummary *net_summary(void);
void net_window_open(void);     /* Network Connections */
void wifi_window_open(void);    /* Wireless Networks */
void net_set_wifi(int on);
void net_refresh(void);   /* (something was changed: read again soon) */
void net_read_now(void);  /* (all there is, the windows and pop-up open filled from it) */

/* ---- netprops.c: a connection's Properties (its settings' object path), or a new one's (taken over; activated
   once it's saved, on that device and access point, when asked) ---- */
void props_open(const char *path);
void props_open_new(NmConn *c, int activate, const char *dev, const char *ap);

/* ---- rfkill.c: airplane mode (every radio off) ---- */
void rfkill_start(void);
int airplane_mode(void);       /* (on: every radio there is off) */
int airplane_possible(void);   /* (radios to turn off) */
void airplane_set(int on);
void net_set_radios(int on);   /* (network.c: NetworkManager's Wi-Fi and mobile broadband, for airplane mode) */

/* ---- bluetooth.c ---- */
typedef struct {
	int available;      /* BlueZ and an adapter */
	int powered, connected;
	char tip[256];
} BtSummary;
void bt_start(void);    /* (watches BlueZ) */
void bt_agent_start(void);   /* (pairing's questions asked here, from now on and whenever BlueZ starts again) */
const BtSummary *bt_summary(void);
void bt_window_open(void);      /* Bluetooth Devices */
void bt_add_open(void);         /* Add a Device */
void bt_set_power(int on);
#define BT_PATH 128
typedef struct {
	char path[BT_PATH], name[128], icon[48];
	int connected, battery;      /* (battery: %, -1 when it doesn't say) */
} BtShown;
const char *bt_icon(const char *icon);   /* (the name of the picture to show for a device's icon) */
int bt_paired(BtShown *out, int max);   /* the paired devices, the connected first */
/* btbattery.c: the battery of a device that BlueZ says nothing of (%, or -1), by its address; cb() when any changes */
void btbattery_start(void (*cb)(void));
int btbattery_of(const char *address);
void bt_connect(const char *path, int on);   /* (or disconnected; popup_answered is told, and an error's said) */

/* ---- form.c: a dialog of a few labelled boxes; done(the values, the check box) on OK: nonzero keeps it open
   (what was typed was wrong: done said why) ---- */
#define FORM_MAX 6
#define FORM_LEN 512   /* (a box's text, whole) */
typedef struct {
	const char *title, *intro;
	int intro_h, width;
	const char *labels[FORM_MAX];
	const char *const *values;   /* (what's in them to begin with; NULL: empty) */
	int n, focus;
	unsigned secret;             /* (bit i: box i is a password) */
	int show;                    /* (a Show characters box for the passwords) */
	const char *check, *ok;      /* (a check box under them; OK's label) */
	int check_on;
	void (*cancelled)(void *arg);   /* (closed without OK) */
} FormSpec;
UiWindow *form_open(UiWindow *owner, const FormSpec *spec, int (*done)(char (*values)[FORM_LEN], int checked, void *arg),
                    void *arg);
void form_close_owned(UiWindow *owner);   /* (the forms opened over that window) */

/* a list with Add..., Edit..., Remove (and Up, Down): its items are strings, edited in a form */
#define LE_MAX 32
#define LE_LEN 1024
typedef struct ListEd {
	const char *title;
	FormSpec form;               /* (the item's form: its labels...) */
	const char *cols[8];
	int col_w[8], ncols, max, locked, check_default;
	char items[LE_MAX][LE_LEN];
	int n, editing, touched;     /* (touched: something in it was changed here) */
	Widget *list, *add, *edit, *remove, *up, *down;
	UiWindow *form_win;          /* (the item's form, while it's open) */
	/* an item shown (its columns, \t between), an item into the form's boxes, and the boxes into an item (or
	   what's wrong with them) */
	void (*row)(struct ListEd *le, const char *item, char *out, size_t n);
	void (*split)(struct ListEd *le, const char *item, char (*vals)[FORM_LEN], int *checked);
	const char *(*make)(struct ListEd *le, char (*vals)[FORM_LEN], int checked, char *out, size_t n);
	void (*changed)(struct ListEd *le);
	void *data;
} ListEd;
void listed_add(ListEd *le, UiWindow *uw, Widget *tabs, int page, int x, int y, int w, int h, int updown);
/* its items as "key=value": a key's value (def: it isn't there), and one set (NULL: taken out) */
const char *listed_opt(const ListEd *le, const char *key, const char *def);
void listed_opt_set(ListEd *le, const char *key, const char *value);

/* ---- agent.c: NetworkManager's secret agent (asks for the passwords it needs when connecting) ---- */
void agent_start(void);
/* (the call comes from that daemon: NetworkManager, iwd, BlueZ; the agents answer it alone) */
int from_daemon(sd_bus_message *m, const char *name);
void agent_user_connects(const char *conn_path);   /* (the user connects to it here: its kept key may be tried again) */
int agent_asking(void);   /* (a question's open: the dialog, or the kept key being fetched) */

/* ---- wgkey.c: WireGuard's keys (base64; out: 45 bytes); 0 when it worked ---- */
int wg_new_private_key(char out[45]);
int wg_public_key(const char *private_b64, char out[45]);
int wg_key_valid(const char *b64);

#endif
