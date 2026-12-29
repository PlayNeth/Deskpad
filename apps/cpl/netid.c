/* System Properties > Network Identification: the computer's name on the network (hostnamed), and how it's connected: each
 * adapter that is, its addresses, the gateway, the DNS servers and the VPNs. All of it from the kernel, whatever looks after
 * the network, and read again every few seconds while it's looked at. */
#define _GNU_SOURCE
#include "cpl.h"
#include "hwinfo.h"
#include "sys.h"

#include <net/if.h>
#include <linux/wireless.h>
#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <ifaddrs.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

#define HN "org.freedesktop.hostname1", "/org/freedesktop/hostname1", "org.freedesktop.hostname1"
#define NM "org.freedesktop.NetworkManager"
#define MAX_IFS 6
#define AGAIN 3000   /* (ms) */

typedef struct {
	char name[IF_NAMESIZE], ip4[INET_ADDRSTRLEN], ip6[INET6_ADDRSTRLEN];
	int vpn, wifi, first;   /* (first: what isn't for the computers around goes through it) */
} Net;

static Facts name_f, net_f;
static Widget *name_w, *net_w;
static UiSheet *in;
static int page, going;   /* (going: it'll be read again) */

/* ---------- how it's connected ---------- */

static int is_vpn(const char *name)
{
	char p[128], l[128];
	snprintf(p, sizeof p, "/sys/class/net/%.15s/tun_flags", name);
	if (!access(p, F_OK))
		return 1;
	snprintf(p, sizeof p, "/sys/class/net/%.15s/uevent", name);
	FILE *f = fopen(p, "r");
	int wg = 0;
	while (f && fgets(l, sizeof l, f))
		wg |= !strncmp(l, "DEVTYPE=wireguard", 17);
	if (f)
		fclose(f);
	return wg;
}

/* the gateway: the way out with the lowest metric, but for a VPN's; and which network it's on */
static void gateway(char *ifname, char *gw, size_t n)
{
	FILE *f = fopen("/proc/net/route", "r");
	char l[256], nm[64];
	unsigned dest, to, flags, mask, best = UINT_MAX;
	int metric;
	*ifname = *gw = 0;
	while (f && fgets(l, sizeof l, f)) {
		if (sscanf(l, "%63s %x %x %x %*d %*d %d %x", nm, &dest, &to, &flags, &metric, &mask) != 6 || dest || mask || !to ||
		    !(flags & 1) || (unsigned)metric >= best || is_vpn(nm))
			continue;
		best = (unsigned)metric;
		snprintf(ifname, IF_NAMESIZE, "%.15s", nm);
		inet_ntop(AF_INET, &(struct in_addr){to}, gw, (socklen_t)n);
	}
	if (f)
		fclose(f);
}

/* those with an address: the adapters, the VPNs, and whichever else is the way out (a bridge) */
static int networks(Net *v, const char *out_if)
{
	struct ifaddrs *ifs, *a;
	int n = 0;
	if (getifaddrs(&ifs))
		return 0;
	for (a = ifs; a; a = a->ifa_next) {
		if (!a->ifa_addr || (a->ifa_flags & IFF_LOOPBACK) || !(a->ifa_flags & IFF_UP) ||
		    (a->ifa_addr->sa_family != AF_INET && a->ifa_addr->sa_family != AF_INET6))
			continue;
		int k = 0;
		while (k < n && strcmp(v[k].name, a->ifa_name))
			k++;
		if (k == n) {
			char p[128];
			int first = !strcmp(a->ifa_name, out_if), vpn = is_vpn(a->ifa_name);
			snprintf(p, sizeof p, "/sys/class/net/%s/device", a->ifa_name);
			if (n == MAX_IFS || (!first && !vpn && access(p, F_OK)))
				continue;
			v[n] = (Net){.vpn = vpn, .first = first};
			snprintf(v[n].name, sizeof v[n].name, "%.15s", a->ifa_name);
			snprintf(p, sizeof p, "/sys/class/net/%s/phy80211", v[n].name);
			v[n].wifi = !access(p, F_OK);
			n++;
		}
		if (a->ifa_addr->sa_family == AF_INET) {
			if (!*v[k].ip4)
				inet_ntop(AF_INET, &((struct sockaddr_in *)a->ifa_addr)->sin_addr, v[k].ip4, sizeof v[k].ip4);
		} else {
			const struct in6_addr *six = &((struct sockaddr_in6 *)a->ifa_addr)->sin6_addr;
			if (!*v[k].ip6 && !IN6_IS_ADDR_LINKLOCAL(six))
				inet_ntop(AF_INET6, six, v[k].ip6, sizeof v[k].ip6);
		}
	}
	freeifaddrs(ifs);
	return n;
}

/* the wireless network an adapter's on: from the kernel, or from NetworkManager where the kernel no longer says */
static void wifi_name(const char *name, char *out, size_t n)
{
	struct iwreq rq = {0};
	int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
	*out = 0;
	snprintf(rq.ifr_name, sizeof rq.ifr_name, "%.15s", name);
	rq.u.essid.pointer = out;
	rq.u.essid.length = (unsigned short)(n - 1);
	if (fd >= 0 && !ioctl(fd, SIOCGIWESSID, &rq))
		out[rq.u.essid.length < n ? rq.u.essid.length : n - 1] = 0;
	else
		*out = 0;
	if (fd >= 0)
		close(fd);
	sd_bus *bus = *out ? NULL : bus_system();
	sd_bus_message *r = NULL;
	const char *p;
	char dev[256], ap[256];
	const void *ssid;
	size_t len;
	if (!bus || sd_bus_call_method(bus, NM, "/org/freedesktop/NetworkManager", NM, "GetDeviceByIpIface", NULL, &r, "s", name) < 0 ||
	    sd_bus_message_read(r, "o", &p) < 0) {
		sd_bus_message_unref(r);
		return;
	}
	snprintf(dev, sizeof dev, "%s", p);
	r = sd_bus_message_unref(r);
	if (sd_bus_get_property(bus, NM, dev, NM ".Device.Wireless", "ActiveAccessPoint", NULL, &r, "o") >= 0 &&
	    sd_bus_message_read(r, "o", &p) >= 0) {
		snprintf(ap, sizeof ap, "%s", p);
		r = sd_bus_message_unref(r);
		if (sd_bus_get_property(bus, NM, ap, NM ".AccessPoint", "Ssid", NULL, &r, "ay") >= 0 &&
		    sd_bus_message_read_array(r, 'y', &ssid, &len) >= 0)
			snprintf(out, n, "%.*s", (int)(len < 32 ? len : 32), (const char *)ssid);
	}
	sd_bus_message_unref(r);
}

/* the DNS servers, as programs find them; behind systemd-resolved, those it asks */
static void dns_servers(char *out, size_t n)
{
	static const char *const from[] = {"/etc/resolv.conf", "/run/systemd/resolve/resolv.conf"};
	for (int i = 0; i < 2; i++) {
		FILE *f = fopen(from[i], "r");
		char l[256], a[64];
		size_t k = 0;
		int own = 0;
		*out = 0;
		while (f && fgets(l, sizeof l, f))
			if (sscanf(l, " nameserver %63s", a) == 1 && k < n) {
				own |= !strcmp(a, "127.0.0.53");
				k += (size_t)snprintf(out + k, n - k, "%s%s", k ? ", " : "", a);
			}
		if (f)
			fclose(f);
		if (!own)
			return;
	}
}

static void read_net(Facts *f)
{
	Net v[MAX_IFS];
	char out_if[IF_NAMESIZE], t[300], both[300];
	f->n = 0;
	gateway(out_if, t, sizeof t);
	int n = networks(v, out_if), k = 0;
	facts_add(f, "", _("Network"));
	for (int pass = 0; pass < 2; pass++)   /* (the way out before the others) */
		for (int i = 0; i < n; i++) {
			if (v[i].vpn || v[i].first == pass || !(*v[i].ip4 || *v[i].ip6))
				continue;
			char ssid[64] = "", mac[64] = "", speed[32] = "";
			k++;
			if (v[i].wifi)
				wifi_name(v[i].name, ssid, sizeof ssid);
			else if (hw_readf(speed, sizeof speed, "/sys/class/net/%s/speed", v[i].name) && atoi(speed) > 0)
				snprintf(speed, sizeof speed, ", %d Mbps", atoi(speed));
			else
				*speed = 0;
			snprintf(both, sizeof both, "%s (%.15s)%s", v[i].wifi ? _("Wireless") : _("Wired"), v[i].name, speed);
			facts_add(f, _("Connection"), both);
			facts_add(f, _("Wireless Network"), ssid);
			facts_add(f, _("IP address"), *v[i].ip4 ? v[i].ip4 : v[i].ip6);
			hw_readf(mac, sizeof mac, "/sys/class/net/%s/address", v[i].name);
			facts_add(f, _("MAC Address"), mac);
		}
	if (!k)
		facts_add(f, _("Connection"), _("Not connected"));
	facts_add(f, _("Gateway"), t);
	dns_servers(both, sizeof both);
	if (k)
		facts_add(f, _("DNS servers"), both);
	for (int i = 0; i < n; i++)
		if (v[i].vpn) {
			const char *ip = *v[i].ip4 ? v[i].ip4 : v[i].ip6;
			snprintf(both, sizeof both, "%.15s%s%.45s", v[i].name, *ip ? ", " : "", ip);
			facts_add(f, _("VPN"), both);
		}
}

static void again(void *arg)
{
	static Facts now;
	(void)arg;
	going = 0;
	if (!net_w || in->tabs->value != page)   /* (it's drawn when it's gone back to, and read again then) */
		return;
	memset(&now, 0, sizeof now);
	read_net(&now);
	going = 1;
	ui_timer(AGAIN, again, NULL);
	if (memcmp(&now, &net_f, sizeof now)) {
		net_f = now;
		ui_damage(name_w);   /* (the names' column may be another width) */
		ui_damage(net_w);
	}
}

/* ---------- its name ---------- */

static UiWindow *rename_w;
static Widget *rename_e;

static void show_name(void)
{
	char host[256] = "";
	if (bus_get_string(HN, "StaticHostname", host, sizeof host) != 0 || !*host)
		gethostname(host, sizeof host - 1);
	name_f.n = 0;
	facts_add(&name_f, "", _("Computer"));
	facts_add(&name_f, _("Computer name"), host);
	ui_damage(name_w);
}

static void renamed(const char *error, void *arg)
{
	(void)arg;
	if (error) {
		char msg[600];
		snprintf(msg, sizeof msg, _("The computer couldn't be renamed:\n%s"), error);
		ui_message(_("System Properties"), msg);
	}
	if (name_w)
		show_name();
}

static void rename_ok(Widget *wd)
{
	(void)wd;
	const char *n = rename_e->text;
	int ok = *n && strlen(n) <= 63 && *n != '-';
	for (const char *p = n; *p && ok; p++)
		ok = isalnum((unsigned char)*p) || *p == '-';
	if (!ok) {
		ui_message(_("System Properties"), _("A computer name is letters, digits and hyphens (-), 63 at most, not "
		                                     "starting with a hyphen."));
		return;
	}
	char lower[64];
	snprintf(lower, sizeof lower, "%.63s", n);   /* (63 at most: checked above) */
	for (char *p = lower; *p; p++)
		*p = (char)tolower((unsigned char)*p);
	if (bus_call_async(HN, "SetStaticHostname", renamed, NULL, "sb", lower, 1) != 0)
		ui_message(_("System Properties"), _("The computer can't be renamed here: hostnamed (systemd) isn't answering."));
	ui_close(rename_w);
}

static void rename_cancel(Widget *wd)
{
	(void)wd;
	ui_close(rename_w);
}

static void rename_gone(UiWindow *uw)
{
	(void)uw;
	rename_w = NULL;
}

static void open_rename(Widget *wd)
{
	(void)wd;
	if (rename_w) {
		XRaiseWindow(ui_display(), rename_w->xwin);
		return;
	}
	rename_w = ui_window(_("Identification Changes"), 340, 140, 1);
	if (!rename_w)
		return;
	rename_w->on_destroy = rename_gone;
	ui_add(rename_w, UI_LABEL, 12, 12, 316, 30, _("You can change the name of this computer. It's how other computers "
	                                             "on the network see it."));
	ui_add(rename_w, UI_LABEL, 12, 56, 110, 16, _("Computer name:"));
	char host[256] = "";
	gethostname(host, sizeof host - 1);
	rename_e = ui_add(rename_w, UI_EDIT, 124, 52, 204, 21, host);
	Widget *b = ui_add(rename_w, UI_BUTTON, 340 - 12 - 75 * 2 - 6, 104, 75, 23, _("OK"));
	b->is_default = 1;
	b->on_change = rename_ok;
	b = ui_add(rename_w, UI_BUTTON, 340 - 12 - 75, 104, 75, 23, _("Cancel"));
	b->is_cancel = 1;
	b->on_change = rename_cancel;
	rename_w->focus = rename_e;
	ui_show(rename_w);
}

/* ---------- the page ---------- */

static int names_w(void)   /* (one column for both parts) */
{
	int a = facts_names_w(&name_f), b = facts_names_w(&net_f);
	return a > b ? a : b;
}

static void look(void)   /* (first looked at, or gone back to) */
{
	if (going)
		return;
	memset(&net_f, 0, sizeof net_f);
	read_net(&net_f);
	going = 1;
	ui_timer(AGAIN, again, NULL);
}

static void draw_name(Widget *wd, Surface *s)
{
	look();
	facts_draw(&name_f, s, wd->x, wd->y, wd->w, names_w());
}

static void draw_net(Widget *wd, Surface *s)
{
	look();
	facts_draw(&net_f, s, wd->x, wd->y, wd->w, names_w());
}

static void copy_net(Widget *w)
{
	(void)w;
	char t[MAX_FACTS * 400];
	size_t l = facts_text(&name_f, t, sizeof t);
	facts_text(&net_f, t + l, sizeof t - l);
	ui_clip_copy_text(t);
}

static void open_connections(Widget *w)
{
	(void)w;
	sys_spawn((char *const[]){"deskpad-connections", "network", NULL});
}

static Widget *button(const char *text, int least)
{
	int w = ui_text_w(text, 0) + 24;
	Widget *b = ui_add(in->win, UI_BUTTON, 0, 0, w > least ? w : least, 23, text);
	ui_on_page(b, in->tabs, page);
	return b;
}

void netid_page_add(UiSheet *sheet, int tab)
{
	int px, py, pw, ph;
	in = sheet, page = tab;
	ui_sheet_page_rect(sheet, &px, &py, &pw, &ph);
	const char *about = _("Deskpad uses the following information to identify your computer on the network.");
	int y = py + 4, th = ui_label_h(about, pw);
	ui_on_page(ui_add(sheet->win, UI_LABEL, px, y, pw, th, about), sheet->tabs, page);
	y += th + 12;
	name_w = ui_add(sheet->win, UI_CUSTOM, px, y, pw, 48, "");
	name_w->draw = draw_name;
	ui_on_page(name_w, sheet->tabs, page);
	Widget *change_b = button(_("Change..."), 75);
	change_b->x = px + pw - change_b->w, change_b->y = y + 18;
	change_b->on_change = open_rename;
	y += 54;
	net_w = ui_add(sheet->win, UI_CUSTOM, px, y, pw, py + ph - 33 - y, "");
	net_w->draw = draw_net;
	ui_on_page(net_w, sheet->tabs, page);
	Widget *copy = button(_("Copy"), 75), *open = button(_("Open Network Connections"), 75);
	copy->x = px + pw - copy->w, open->x = copy->x - 6 - open->w, copy->y = open->y = py + ph - 25;
	copy->on_change = copy_net, open->on_change = open_connections;
	show_name();
}

void netid_page_gone(void)
{
	ui_timer_cancel(again, NULL);
	going = 0;
	name_w = net_w = NULL;
	if (rename_w)
		ui_close(rename_w);
}
