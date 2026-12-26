/* What the files of a connection's Properties (netprops.c, netprops_*.c) share with each other. */
#ifndef DESKPAD_NETPROPS_INTERNAL_H
#define DESKPAD_NETPROPS_INTERNAL_H

#include "net.h"

enum { K_WIRED, K_WIFI, K_VPN, K_WG, K_PPPOE, K_MOBILE, K_BRIDGE, K_BOND, K_VLAN };

/* ---------- IP settings: one per family ---------- */

typedef struct {
	int family;                  /* 4 or 6 */
	char method[16];
	ListEd addrs, dns, search, routes;   /* "address/prefix"; "address"; "domain"; "dest/prefix next-hop metric" */
	char gateway[64], dhcp_host[256];
	long metric;                 /* (-1: automatic) */
	int ignore_auto_dns, ignore_auto_routes, never_default, may_fail, privacy;
	int dns_chosen;              /* (the DNS servers given were chosen on the page: they're used alone, unless Advanced
	                                says otherwise) */
	/* the page */
	Widget *enable, *auto_ip, *man_ip, *addr, *mask, *gw, *auto_dns, *man_dns, *dns1, *dns2, *advanced;
	Widget *l_addr, *l_mask, *l_gw, *l_dns1, *l_dns2;
} Ip;

/* ---------- the adapter's Advanced properties ---------- */

enum { A_SPEED, A_MTU, A_CLONE, A_LOCK, A_WOL, A_BSSID, A_BAND, A_CHANNEL, A_POWERSAVE, A_PROXY, A_PAC, A_N };

typedef struct {
	int id, choice, changed;
	char text[FORM_LEN], odd[32];   /* (odd: the value it has, when it's none of the choices: one more of them) */
} Adv;

typedef struct {
	NmConn *c;
	UiSheet *sh;
	int kind, page, activate;
	char dev[128], ap[128];      /* (a new one: to connect on, once it's saved) */
	char section[32];            /* (802-3-ethernet or 802-11-wireless) */
	/* General */
	Widget *name, *autoconnect, *allusers, *metered, *iface;
	char ifaces[16][32];
	int nifaces;
	/* wireless */
	Widget *ssid, *hidden, *mode, *auth, *key1, *key2, *l_key1, *l_key2, *show, *ask_key, *wep_idx, *l_wep_idx;
	char ssid_shown[SSID_SHOWN];   /* (the name as the box showed it: left as it was, bytes and all, unless edited) */
	int key_new, x_pw_new;         /* (changed here: else they're left as they came, flags and all) */
	int eap_new, inner_new, priv_new;
	/* 802.1X */
	Widget *x_on, *eap, *ident, *anon, *xpw, *inner, *ca, *ca_b, *sysca, *domain, *cert, *cert_b, *pkey, *pkey_b;
	Widget *l_eap, *l_ident, *l_anon, *l_xpw, *l_inner, *l_ca, *l_domain, *l_cert, *l_pkey, *x_ask;
	Widget *browse_target;
	/* Sharing */
	Widget *share;
	/* Advanced */
	Adv adv[A_N];
	int nadv;
	Widget *adv_list, *adv_combo, *adv_edit, *adv_note;
	/* VPN */
	Widget *vpn_user, *vpn_pw, *vpn_ask, *vpn_gw, *vpn_default, *vpn_editor;
	int vpn_gw_new, vpn_user_new, vpn_pw_new;   /* (changed on the General page: else the Options page's have the say) */
	ListEd opts, secrets;
	char service[128];
	/* WireGuard */
	Widget *wg_priv, *wg_pub, *wg_port, *wg_mtu, *wg_ifname;
	ListEd peers;
	/* PPPoE */
	Widget *pp_user, *pp_pw, *pp_service;
	/* mobile broadband */
	Widget *mb_auto, *mb_apn, *mb_user, *mb_pw, *mb_pin, *mb_roam, *mb_number, *l_mb_apn, *l_mb_user, *l_mb_pw;
	/* bridges, bonds and VLANs: the interface; a bridge's or bond's adapters (ticked: ports) */
	Widget *ifname, *port[16];
	/* bridge */
	Widget *br_stp, *br_prio, *br_fwd, *br_hello, *br_age, *br_ageing, *br_snoop;
	Widget *l_br[4];
	/* bond */
	Widget *bd_mode, *bd_mii, *bd_primary, *bd_lacp, *bd_hash, *l_bd_primary, *l_bd_lacp, *l_bd_hash;
	int bd_y;                    /* (where the mode's own settings start: only its own are shown, one under another) */
	ListEd bond_opts;            /* (bond.options as they were: what isn't on the page stays) */
	/* VLAN */
	Widget *vl_id;
	Ip ip[2];
	int saving;
	unsigned gen;                /* (which window this is: a save's answer may come after it's gone) */
} Props;

/* ---------- Advanced TCP/IP Settings ---------- */

struct NpAdvancedIp {
	UiSheet *sh;
	Ip *ip, saved;
	Widget *gw, *metric, *linklocal, *v6mode, *privacy, *also_dns, *dhcp_host, *ign_routes, *never_def, *require;
};

extern Props *P;
extern struct NpAdvancedIp np_adv;

/* netprops.c */
Widget *np_on(Widget *w);
void np_touched(Widget *w);
void np_le_touched(ListEd *le);
Widget *np_label(int x, int y, int w, const char *t);
Widget *np_edit(int x, int y, int w, const char *t);
Widget *np_check(int x, int y, int w, const char *t, int v);
Widget *np_combo(int x, int y, int w, const char *const *items, int n, int v);
void np_show(Widget *w, int on_);
int np_widest(const char *const *t, int n);
void np_read_ifaces(const char *want);

/* netprops_ip.c */
void np_ip_setup(Ip *ip, int family);
void np_ip_read(Ip *ip, const NmConn *c);
void np_ip_write(const Ip *ip, NmConn *c);
const char *np_ip_from_page(Ip *ip);
void np_ip_page(Ip *ip, int px, int py, int pw);

/* netprops_general.c */
const char *np_x_write(void);
void np_general_common(int px, int *y, int pw);
void np_iface_combo(int x, int y, int w, const char *cur, int any);
const char *np_iface_chosen(int any);
void np_general_wired(int px, int py, int pw);
void np_general_wifi(int px, int py, int pw);
void np_security_wifi(int px, int py, int pw);
const char *np_wifi_write(void);
void np_auth_wired(int px, int py, int pw);
void np_sharing(int px, int py, int pw);

/* netprops_adapter.c */
const char *np_adv_write(const Adv *a);
void np_advanced_page(int px, int py, int pw, int ph);

/* netprops_vpn.c */
void np_general_vpn(int px, int py, int pw);
void np_options_vpn(int px, int py, int pw, int ph);
const char *np_vpn_write(void);
void np_general_wg(int px, int py, int pw);
void np_peers_wg(int px, int py, int pw, int ph);
const char *np_wg_write(void);
void np_general_pppoe(int px, int py, int pw);
const char *np_pppoe_write(void);
void np_general_mobile(int px, int py, int pw);
const char *np_mobile_write(void);

/* netprops_bridge.c */
void np_general_master(int px, int py, int pw);
const char *np_ifname_check(const char *t);
void np_bridge_page(int px, int py, int pw);
const char *np_bridge_write(void);
void np_bond_page(int px, int py, int pw);
const char *np_bond_write(void);
void np_general_vlan(int px, int py, int pw);
const char *np_vlan_write(void);

#endif
