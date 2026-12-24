/* Sounds and Multimedia Properties (ported from XControl's Sound page), as Windows 2000 laid them out:
 *   Audio:     the preferred device for playing and for recording, Volume Control, and the speaker in the tray
 *              (Advanced...: PipeWire's own settings: sample rate, buffer size, keeping outputs awake)
 *   Hardware:  every output, input and sound card: a card's profile (stereo, surround, a headset's music or
 *              calls), and Properties: a name of one's own, not using it, never letting it sleep, preferring it
 * The devices come from the sound server (libpulse: PipeWire through pipewire-pulse, or PulseAudio); what has
 * to last is written to drop-in files only Deskpad writes:
 *   ~/.config/pipewire/pipewire.conf.d/50-deskpad.conf          sample rate, buffer size
 *   ~/.config/pipewire/pipewire-pulse.conf.d/50-deskpad.conf    the same for PulseAudio programs
 *   ~/.config/wireplumber/wireplumber.conf.d/50-deskpad.conf    names, unused devices, no sleeping, preferring
 * Deskpad's own record of them: deskpad.conf [sound], and sound-devices.conf (a section per device). */
#define _GNU_SOURCE
#include "cpl.h"
#include "sound.h"
#include "sys.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static const int rates[] = {0, 44100, 48000, 88200, 96000, 176400, 192000};
#define NRATES ((int)(sizeof rates / sizeof *rates))
static const struct { const char *id, *label; int q, qmin, qmax; } latencies[] = {   /* (in samples at 48 kHz) */
    {"default", N_("Normal (PipeWire's default)"), 0, 0, 0},
    {"safe", N_("Larger: fixes crackling and dropouts"), 2048, 1024, 8192},
    {"low", N_("Small: less delay for games and music"), 256, 64, 1024},
    {"lowest", N_("Smallest: for recording and live music (may crackle)"), 64, 32, 512},
};
#define NLAT ((int)(sizeof latencies / sizeof *latencies))
#define MAX_DEVS 64

typedef struct { int rate, follow, latency, no_suspend; } System;
typedef struct { char name[160], label[96]; int hidden, no_suspend, prefer; } DevSet;

static UiSheet *sheet;
static Sound snd;
static Widget *out_combo, *in_combo, *tray_check, *status_label, *hw_list, *profile_label, *profile_combo, *props_btn;
static char out_names[MAX_SINKS][128], in_names[MAX_SOURCES][128];
static int nout, nin, out_was = -1, in_was = -1, out_touched, in_touched;
static char server_was[128];   /* (the status line: written again when the server changes) */

/* ---------- what's saved ---------- */

static void load_system(System *s)
{
	char path[1024];
	Config *c = cpl_deskpad_config(path, sizeof path);
	int r = config_int(c, "sound", "rate", 0);
	s->rate = 0;
	for (int i = 0; i < NRATES; i++)
		if (rates[i] == r)
			s->rate = r;
	s->follow = config_bool(c, "sound", "follow_rate", 0);
	s->no_suspend = config_bool(c, "sound", "no_suspend", 0);
	const char *l = config_get(c, "sound", "latency", "default");
	s->latency = 0;
	for (int i = 0; i < NLAT; i++)
		if (!strcmp(latencies[i].id, l))
			s->latency = i;
	config_free(c);
}

static int valid_name(const char *n)   /* (a device name as written into the files: no quotes, no spaces) */
{
	if (!*n || strlen(n) > 150)
		return 0;
	for (const char *p = n; *p; p++)
		if (!isalnum((unsigned char)*p) && !strchr("._:+-", *p))
			return 0;
	return 1;
}

static int load_devices(DevSet *d, int max)
{
	char path[1024];
	config_path(path, sizeof path, "sound-devices.conf");
	Config *c = config_load(path);
	const char *secs[MAX_DEVS];
	int ns = config_sections(c, secs, MAX_DEVS), n = 0;
	for (int i = 0; i < ns && n < max; i++) {
		if (!valid_name(secs[i]))
			continue;
		DevSet *e = &d[n];
		snprintf(e->name, sizeof e->name, "%s", secs[i]);
		snprintf(e->label, sizeof e->label, "%s", config_get(c, secs[i], "name", ""));
		e->hidden = config_bool(c, secs[i], "hidden", 0);
		e->no_suspend = config_bool(c, secs[i], "no_suspend", 0);
		e->prefer = config_bool(c, secs[i], "prefer", 0);
		n++;
	}
	config_free(c);
	return n;
}

static const DevSet *dev_of(const DevSet *d, int n, const char *name)
{
	for (int i = 0; i < n; i++)
		if (!strcmp(d[i].name, name))
			return &d[i];
	return NULL;
}

/* ---------- the files ---------- */

#define HEADER "# Written by Deskpad (Control Panel > Sounds and Multimedia); rewritten on every change.\n"

static char *pipewire_conf(const System *s, char *buf, size_t n)
{
	const int all[] = {44100, 48000, 88200, 96000, 176400, 192000};
	int rate = s->rate, q = latencies[s->latency].q, len = 0;
	if (!rate && !s->follow && !q)
		return NULL;
	len += snprintf(buf + len, n - (size_t)len, HEADER "context.properties = {\n");
	if (rate)
		len += snprintf(buf + len, n - (size_t)len, "    default.clock.rate = %d\n", rate);
	if (s->follow || rate) {   /* (following: every rate allowed, the chosen one first) */
		int base = rate ? rate : 48000;
		len += snprintf(buf + len, n - (size_t)len, "    default.clock.allowed-rates = [ %d", base);
		for (int i = 0; s->follow && i < 6; i++)
			if (all[i] != base)
				len += snprintf(buf + len, n - (size_t)len, " %d", all[i]);
		len += snprintf(buf + len, n - (size_t)len, " ]\n");
	}
	if (q)
		len += snprintf(buf + len, n - (size_t)len, "    default.clock.quantum = %d\n    default.clock.min-quantum = %d\n"
		                "    default.clock.max-quantum = %d\n", q, latencies[s->latency].qmin, latencies[s->latency].qmax);
	snprintf(buf + len, n - (size_t)len, "}\n");
	return buf;
}

static char *pulse_conf(const System *s, char *buf, size_t n)
{
	int q = latencies[s->latency].q, qmin = latencies[s->latency].qmin, rate = s->rate ? s->rate : 48000;
	if (!q)
		return NULL;
	snprintf(buf, n, HEADER "pulse.properties = {\n    pulse.min.req = %d/%d\n    pulse.default.req = %d/%d\n"
	         "    pulse.min.frag = %d/%d\n    pulse.min.quantum = %d/%d\n}\n", qmin, rate, q, rate, qmin, rate, qmin, rate);
	return buf;
}

static void spa_string(char *out, size_t n, const char *v)   /* "..." with its quotes and backslashes escaped */
{
	size_t o = 0;
	out[o++] = '"';
	for (; *v && o + 3 < n; v++) {
		if (*v == '"' || *v == '\\')
			out[o++] = '\\';
		out[o++] = *v;
	}
	out[o++] = '"';
	out[o] = 0;
}

/* WirePlumber 0.5's rules: a block per device. A Bluetooth headset's output and input change names with its
 * profile (bluez_output.AC_80_0A_12_34_56.1, .0...): those match on the direction and the headset's address, so
 * the setting holds in every profile. */
static int rule(char *buf, size_t n, int len, const char *name, const DevSet *d, int sys_awake)
{
	int card = !strncmp(name, "alsa_card.", 10) || !strncmp(name, "bluez_card.", 11);
	char cond[400], v[200];
	unsigned o[6];
	char dir[16];
	if (!card && sscanf(name, "bluez_%15[a-z].%2x_%2x_%2x_%2x_%2x_%2x", dir, &o[0], &o[1], &o[2], &o[3], &o[4], &o[5]) == 7)
		snprintf(cond, sizeof cond, "node.name = \"~^bluez_%s[.]%02X.%02X.%02X.%02X.%02X.%02X([.]|$)\"", dir, o[0], o[1], o[2],
		         o[3], o[4], o[5]);
	else {
		spa_string(v, sizeof v, name);
		snprintf(cond, sizeof cond, "%s = %s", card ? "device.name" : "node.name", v);
	}
	char props[600] = "";
	int pl = 0;
	if (*d->label) {
		spa_string(v, sizeof v, d->label);
		pl += snprintf(props + pl, sizeof props - (size_t)pl, "        %s = %s\n", card ? "device.description" : "node.description", v);
	}
	if (d->hidden)
		pl += snprintf(props + pl, sizeof props - (size_t)pl, "        %s = true\n", card ? "device.disabled" : "node.disabled");
	if (!card && (d->no_suspend || sys_awake))
		pl += snprintf(props + pl, sizeof props - (size_t)pl, "        session.suspend-timeout-seconds = 0\n");
	if (!card && d->prefer)
		pl += snprintf(props + pl, sizeof props - (size_t)pl, "        priority.session = 3000\n");
	if (!pl)
		return len;
	return len + snprintf(buf + len, n - (size_t)len, "  {\n    matches = [ { %s } ]\n    actions = {\n      update-props = {\n%s"
	                      "      }\n    }\n  }\n", cond, props);
}

static char *wireplumber_conf(const System *s, const DevSet *d, int nd, char *buf, size_t n)
{
	int len = 0;
	for (int pass = 0; pass < 2; pass++) {   /* the ALSA devices, then the Bluetooth ones */
		const char *mon = pass ? "bluez" : "alsa";
		int start = len, any = 0;
		len += snprintf(buf + len, n - (size_t)len, "monitor.%s.rules = [\n", mon);
		if (!pass && s->no_suspend) {   /* (every output and input kept awake) */
			len += snprintf(buf + len, n - (size_t)len, "  {\n    matches = [ { node.name = \"~alsa_output.*\" } { node.name = "
			                "\"~alsa_input.*\" } ]\n    actions = {\n      update-props = {\n        "
			                "session.suspend-timeout-seconds = 0\n      }\n    }\n  }\n");
			any = 1;
		}
		for (int i = 0; i < nd && len < (int)n - 4096; i++) {   /* (a rule is under 1100 bytes: no overflow) */
			int bt = !strncmp(d[i].name, "bluez_", 6);
			if (bt != pass || (strncmp(d[i].name, "alsa_", 5) && !bt))
				continue;
			int before = len;
			len = rule(buf, n, len, d[i].name, &d[i], 0);
			any |= len != before;
		}
		if (any)
			len += snprintf(buf + len, n - (size_t)len, "]\n");
		else
			len = start;   /* (nothing for this monitor: no block) */
		buf[len] = 0;
	}
	if (!len)
		return NULL;
	memmove(buf + strlen(HEADER), buf, (size_t)len + 1);
	memcpy(buf, HEADER, strlen(HEADER));
	return buf;
}

static int wireplumber_minor(void)   /* 0.5 -> 5; -1 when it isn't installed (or says nothing) */
{
	char out[512];
	sys_capture("wireplumber --version", out, sizeof out);
	const char *v = strstr(out, "libwireplumber ");
	int major, minor;
	return v && sscanf(v + 15, "%d.%d", &major, &minor) == 2 && major == 0 ? minor : -1;
}

/* everything written again; restart: WirePlumber told (its rules changed), live: the clock set now too */
static int write_all(int live)
{
	System s;
	load_system(&s);
	DevSet d[MAX_DEVS];
	int nd = load_devices(d, MAX_DEVS);
	static char buf[65536];
	char path[1100];
	int bad = 0, r;
	config_user_file(path, sizeof path, "pipewire/pipewire.conf.d/50-deskpad.conf");
	bad |= sys_write_file(path, pipewire_conf(&s, buf, sizeof buf)) < 0;
	config_user_file(path, sizeof path, "pipewire/pipewire-pulse.conf.d/50-deskpad.conf");
	bad |= sys_write_file(path, pulse_conf(&s, buf, sizeof buf)) < 0;
	config_user_file(path, sizeof path, "wireplumber/wireplumber.conf.d/50-deskpad.conf");
	r = sys_write_file(path, wireplumber_conf(&s, d, nd, buf, sizeof buf));
	bad |= r < 0;
	if (r > 0)
		sys_shell("systemctl --user restart wireplumber");
	if (live) {   /* (rate and buffer size: right away, through PipeWire's settings metadata) */
		int rate = s.rate ? s.rate : 48000, q = latencies[s.latency].q ? latencies[s.latency].q : 1024;
		int qmin = latencies[s.latency].q ? latencies[s.latency].qmin : 32, qmax = latencies[s.latency].q ? latencies[s.latency].qmax : 2048;
		char cmd[512], allowed[64];
		snprintf(allowed, sizeof allowed, "%d", rate);
		snprintf(cmd, sizeof cmd, "command -v pw-metadata >/dev/null || exit; pw-metadata -n settings 0 clock.rate %d; "
		         "pw-metadata -n settings 0 clock.allowed-rates '[ %s ]'; pw-metadata -n settings 0 clock.min-quantum %d; "
		         "pw-metadata -n settings 0 clock.max-quantum %d; pw-metadata -n settings 0 clock.quantum %d", rate,
		         s.follow ? "44100 48000 88200 96000 176400 192000" : allowed, qmin, qmax, q);
		sys_shell(cmd);
	}
	return bad ? -1 : 0;
}

/* ---------- Audio ---------- */

static int xcontrol_files(void)   /* (XControl's own drop-ins: they apply too, beside these) */
{
	char p[1100];
	config_user_file(p, sizeof p, "pipewire/pipewire.conf.d/50-xcontrol.conf");
	if (access(p, F_OK) == 0)
		return 1;
	config_user_file(p, sizeof p, "wireplumber/wireplumber.conf.d/50-xcontrol.conf");
	return access(p, F_OK) == 0;
}

static void status_text(char *out, size_t n)
{
	if (!snd.connected) {
		snprintf(out, n, "%s", _("No sound server answers (PipeWire with pipewire-pulse, or PulseAudio)."));
		return;
	}
	const char *pw = strstr(snd.server, "PipeWire ");
	char ver[32] = "", name[160];
	if (pw)
		snprintf(ver, sizeof ver, "%.*s", (int)strcspn(pw + 9, ")"), pw + 9);
	if (*ver) {
		static int wp_minor = -2, wp_micro;   /* (asked once: the program, not the server) */
		if (wp_minor == -2) {
			char v[512];
			sys_capture("wireplumber --version", v, sizeof v);
			const char *k = strstr(v, "libwireplumber ");
			int major;
			if (!k || sscanf(k + 15, "%d.%d.%d", &major, &wp_minor, &wp_micro) != 3 || major != 0)
				wp_minor = -1;
		}
		if (wp_minor >= 0)
			snprintf(name, sizeof name, "PipeWire %s, WirePlumber 0.%d.%d", ver, wp_minor, wp_micro);
		else
			snprintf(name, sizeof name, "PipeWire %s", ver);
	} else if (!strncmp(snd.server, "pulseaudio", 10))
		snprintf(name, sizeof name, "PulseAudio%.140s", snd.server + 10);
	else
		snprintf(name, sizeof name, "%.150s", snd.server);
	int len = snprintf(out, n, _("Sound server: %s"), name);
	char m[2048] = "";
	if (*ver)
		sys_capture("pw-metadata -n settings", m, sizeof m);
	int rate = 0, q = 0, fq = 0;
	const char *k;
	if ((k = strstr(m, "key:'clock.rate' value:'")))
		rate = atoi(k + 24);
	if ((k = strstr(m, "key:'clock.quantum' value:'")))
		q = atoi(k + 27);
	if ((k = strstr(m, "key:'clock.force-quantum' value:'")))
		fq = atoi(k + 33);
	if (fq)
		q = fq;
	if (rate > 0 && q > 0 && len < (int)n) {
		char ms[32];
		len += snprintf(out + len, n - (size_t)len, _(", running at %d Hz, %d samples (%s ms)"), rate, q,
		                i18n_number(ms, sizeof ms, q * 1000.0 / rate, 1));
	}
	if (xcontrol_files() && len < (int)n)
		snprintf(out + len, n - (size_t)len, "%s", _(". XControl's own sound settings are there too, and apply as well."));
}

static void refresh_status(void *arg)
{
	(void)arg;
	if (!sheet)
		return;
	char st[600];
	status_text(st, sizeof st);
	ui_set_text(status_label, st);
	ui_redraw(sheet->win);
}

static void fill_audio(void)
{
	const char *names[MAX_SINKS > MAX_SOURCES ? MAX_SINKS : MAX_SOURCES];
	int sel = -1;
	if (!out_touched) {   /* (one chosen and not applied yet: the list stays as it was, names and all) */
		nout = snd.nsinks;
		for (int i = 0; i < nout; i++) {
			names[i] = snd.sinks[i].desc;
			snprintf(out_names[i], sizeof out_names[i], "%s", snd.sinks[i].name);
			if (!strcmp(snd.sinks[i].name, snd.default_sink))
				sel = i;
		}
		ui_set_items(out_combo, names, nout);
		out_combo->value = out_was = sel;
		out_combo->disabled = !nout;
	}
	if (!in_touched) {
		nin = snd.nsources;
		sel = -1;
		for (int i = 0; i < nin; i++) {
			names[i] = snd.sources[i].desc;
			snprintf(in_names[i], sizeof in_names[i], "%s", snd.sources[i].name);
			if (!strcmp(snd.sources[i].name, snd.default_source))
				sel = i;
		}
		ui_set_items(in_combo, names, nin);
		in_combo->value = in_was = sel;
		in_combo->disabled = !nin;
	}
	const char *now = snd.connected ? snd.server : "";
	if (strcmp(server_was, now)) {   /* (the status asks pw-metadata: when the server changes, not on every volume change) */
		snprintf(server_was, sizeof server_was, "%s", now);
		refresh_status(NULL);
	}
}

static void out_changed(Widget *wd)
{
	out_touched = 1;
	ui_sheet_changed(sheet);
	(void)wd;
}

static void in_changed(Widget *wd)
{
	in_touched = 1;
	ui_sheet_changed(sheet);
	(void)wd;
}

static void open_volume(Widget *wd)
{
	(void)wd;
	char *argv[] = {"deskpad-volume", NULL};
	sys_spawn(argv);
}

/* ---------- Advanced Audio Properties: PipeWire's own ---------- */

static UiSheet *adv;
static Widget *rate_combo, *follow_check, *lat_combo, *awake_check;

static void adv_apply(UiWindow *uw)
{
	(void)uw;
	char path[1024];
	Config *c = cpl_deskpad_config(path, sizeof path);
	config_set_int(c, "sound", "rate", rates[rate_combo->value >= 0 ? rate_combo->value : 0]);
	config_set_bool(c, "sound", "follow_rate", follow_check->value);
	config_set(c, "sound", "latency", latencies[lat_combo->value >= 0 ? lat_combo->value : 0].id);
	config_set_bool(c, "sound", "no_suspend", awake_check->value);
	int ok = config_save(c, path) == 0;
	config_free(c);
	ui_timer(800, refresh_status, NULL);   /* (pw-metadata's settings, once PipeWire has taken them) */
	if (!ok || write_all(1) != 0)
		ui_message(_("Advanced Audio Properties"), _("The settings couldn't be saved.\nCheck that ~/.config can be written to."));
}

static void adv_changed(Widget *wd)
{
	(void)wd;
	if (adv)
		ui_sheet_changed(adv);
}

static void adv_gone(UiWindow *uw)
{
	(void)uw;
	adv = NULL;
}

static void open_advanced(Widget *wd)
{
	(void)wd;
	if (adv) {
		XRaiseWindow(ui_display(), adv->win->xwin);
		return;
	}
	const char *const tabs[] = {_("Performance")};
	adv = ui_sheet(_("Advanced Audio Properties"), tabs, 1, 420, 330, adv_apply);
	if (!adv)
		return;
	UiWindow *uw = adv->win;
	uw->on_destroy = adv_gone;
	int px, py, pw, ph;
	ui_sheet_page_rect(adv, &px, &py, &pw, &ph);
	System s;
	load_system(&s);
	ui_add(uw, UI_LABEL, px, py, pw, 30, _("How PipeWire, the sound server, runs: for every device and every program."));
	ui_add(uw, UI_LABEL, px, py + 40, 110, 16, _("Sample rate:"));
	rate_combo = ui_add(uw, UI_COMBO, px + 116, py + 36, pw - 116, 21, "");
	const char *rn[NRATES];
	char rl[NRATES][32];
	for (int i = 0; i < NRATES; i++) {
		char num[16];
		if (!rates[i])
			snprintf(rl[i], sizeof rl[i], "%s", _("Automatic (48 kHz)"));
		else
			snprintf(rl[i], sizeof rl[i], "%s kHz", i18n_number(num, sizeof num, rates[i] / 1000.0, rates[i] % 1000 ? 1 : 0));
		rn[i] = rl[i];
	}
	ui_set_items(rate_combo, rn, NRATES);
	rate_combo->value = 0;
	for (int i = 0; i < NRATES; i++)
		if (rates[i] == s.rate)
			rate_combo->value = i;
	follow_check = ui_add(uw, UI_CHECK, px + 116, py + 64, pw - 116, 18, _("Follow what's playing (no resampling)"));
	follow_check->value = s.follow;
	ui_add(uw, UI_LABEL, px, py + 104, 110, 16, _("Buffer size:"));
	lat_combo = ui_add(uw, UI_COMBO, px + 116, py + 100, pw - 116, 21, "");
	const char *ln[NLAT];
	for (int i = 0; i < NLAT; i++)
		ln[i] = _(latencies[i].label);
	ui_set_items(lat_combo, ln, NLAT);
	lat_combo->value = s.latency;
	awake_check = ui_add(uw, UI_CHECK, px, py + 138, pw, 18, _("Keep all outputs awake (no pops, no cut-off starts)"));
	awake_check->value = s.no_suspend;
	rate_combo->on_change = lat_combo->on_change = follow_check->on_change = awake_check->on_change = adv_changed;
	ui_add(uw, UI_LABEL, px, py + 180, pw, 46,
	       _("Sample rate and buffer size change right away; keeping the outputs awake restarts WirePlumber. Saved in "
	         "~/.config/pipewire and ~/.config/wireplumber."));
	if (!strstr(snd.server, "PipeWire")) {   /* (PulseAudio alone: none of this is its) */
		ui_add(uw, UI_LABEL, px, py + 232, pw, 30, _("These need PipeWire, and the sound server isn't PipeWire."));
		rate_combo->disabled = lat_combo->disabled = follow_check->disabled = awake_check->disabled = 1;
	}
	uw->focus = rate_combo;
	ui_show(uw);
}

/* ---------- Hardware ---------- */

typedef struct { char name[160], desc[160]; int kind; uint32_t card; int present; } HwRow;   /* kind: 0 out, 1 in, 2 card */
static HwRow rows[MAX_DEVS];
static int nrows;

static int configurable(const char *name)
{
	return !strncmp(name, "alsa_", 5) || !strncmp(name, "bluez_", 6);
}

static void fill_hardware(void)
{
	DevSet d[MAX_DEVS];
	int nd = load_devices(d, MAX_DEVS), keep = hw_list->value;
	char keep_name[160] = "";
	if (keep >= 0 && keep < nrows)
		snprintf(keep_name, sizeof keep_name, "%s", rows[keep].name);
	nrows = 0;
	for (int i = 0; i < snd.nsinks && nrows < MAX_DEVS; i++) {
		HwRow *r = &rows[nrows++];
		*r = (HwRow){.kind = 0, .present = 1};
		snprintf(r->name, sizeof r->name, "%s", snd.sinks[i].name);
		snprintf(r->desc, sizeof r->desc, "%s", snd.sinks[i].desc);
	}
	for (int i = 0; i < snd.nsources && nrows < MAX_DEVS; i++) {
		HwRow *r = &rows[nrows++];
		*r = (HwRow){.kind = 1, .present = 1};
		snprintf(r->name, sizeof r->name, "%s", snd.sources[i].name);
		snprintf(r->desc, sizeof r->desc, "%s", snd.sources[i].desc);
	}
	for (int i = 0; i < snd.ncards && nrows < MAX_DEVS; i++) {
		HwRow *r = &rows[nrows++];
		*r = (HwRow){.kind = 2, .present = 1, .card = snd.cards[i].index};
		snprintf(r->name, sizeof r->name, "%.159s", snd.cards[i].name);
		snprintf(r->desc, sizeof r->desc, "%.159s", snd.cards[i].desc);
	}
	for (int i = 0; i < nd && nrows < MAX_DEVS; i++) {   /* (the ones not used: not there, but listed, to undo it) */
		int there = 0;
		for (int k = 0; k < nrows && !there; k++)
			there = !strcmp(rows[k].name, d[i].name);
		if (there || !d[i].hidden)
			continue;
		HwRow *r = &rows[nrows++];
		*r = (HwRow){.kind = strstr(d[i].name, "_card.") ? 2 : strstr(d[i].name, "_input.") ? 1 : 0, .present = 0};
		snprintf(r->name, sizeof r->name, "%.159s", d[i].name);
		snprintf(r->desc, sizeof r->desc, "%.159s", *d[i].label ? d[i].label : d[i].name);
	}
	char *items[MAX_DEVS];
	static const char *const kinds[3] = {N_("Output"), N_("Input"), N_("Sound card")};
	for (int i = 0; i < nrows; i++) {
		const DevSet *e = dev_of(d, nd, rows[i].name);
		char notes[160] = "";
		int nl = 0;
		if (e && e->hidden)
			nl += snprintf(notes + nl, sizeof notes - (size_t)nl, "%s", _("not used"));
		if (e && (e->no_suspend) && rows[i].kind != 2)
			nl += snprintf(notes + nl, sizeof notes - (size_t)nl, "%s%s", nl ? ", " : "", _("never sleeps"));
		if (e && e->prefer && rows[i].kind != 2)
			nl += snprintf(notes + nl, sizeof notes - (size_t)nl, "%s%s", nl ? ", " : "", _("preferred"));
		size_t len = strlen(rows[i].desc) + strlen(notes) + 64;
		items[i] = malloc(len);
		if (items[i])
			snprintf(items[i], len, "%s\t%s\t%s", rows[i].desc, _(kinds[rows[i].kind]), notes);
	}
	int ok = 1;
	for (int i = 0; i < nrows; i++)
		ok &= items[i] != NULL;
	const char *icons[MAX_DEVS];
	for (int i = 0; i < nrows; i++)
		icons[i] = rows[i].kind == 2 ? "audio-card" : rows[i].kind == 1 ? "audio-input-microphone" :
		           !strncmp(rows[i].name, "bluez_", 6) ? "audio-headphones" : "audio-speakers";
	if (ok) {
		ui_set_items(hw_list, (const char *const *)items, nrows);
		ui_set_item_icons(hw_list, icons, nrows);
	}
	for (int i = 0; i < nrows; i++)
		free(items[i]);
	hw_list->value = -1;
	for (int i = 0; *keep_name && i < nrows; i++)
		if (!strcmp(rows[i].name, keep_name)) {
			ui_list_select(hw_list, i, 1);
			hw_list->value = i;
		}
}

static const Card *card_of(uint32_t index)
{
	for (int i = 0; i < snd.ncards; i++)
		if (snd.cards[i].index == index)
			return &snd.cards[i];
	return NULL;
}

static void show_selected(void)
{
	int i = hw_list->value;
	const Card *k = i >= 0 && i < nrows && rows[i].kind == 2 && rows[i].present ? card_of(rows[i].card) : NULL;
	profile_label->hidden = profile_combo->hidden = !k;
	if (k) {
		const char *names[MAX_PROFILES];
		int sel = -1;
		for (int p = 0; p < k->nprofiles; p++) {
			names[p] = k->profiles[p].desc;
			if (!strcmp(k->profiles[p].name, k->active))
				sel = p;
		}
		ui_set_items(profile_combo, names, k->nprofiles);
		profile_combo->value = sel;
	}
	props_btn->disabled = i < 0 || i >= nrows || !configurable(rows[i].name);
	ui_redraw(sheet->win);
}

static void hw_picked(Widget *wd)
{
	(void)wd;
	show_selected();
}

static void profile_chosen(Widget *wd)   /* (right away, as the sound server does it) */
{
	int i = hw_list->value;
	const Card *k = i >= 0 && i < nrows && rows[i].kind == 2 ? card_of(rows[i].card) : NULL;
	if (k && wd->value >= 0 && wd->value < k->nprofiles)
		sound_set_profile(k->index, k->profiles[wd->value].name);
}

/* Properties: what the mixer can't do */
static UiWindow *dp;
static Widget *dp_name, *dp_hidden, *dp_awake, *dp_prefer;
static char dp_dev[160];

static void dp_ok(Widget *wd)
{
	(void)wd;
	char path[1024];
	config_path(path, sizeof path, "sound-devices.conf");
	Config *c = config_load(path);
	const char *t = dp_name->text;
	while (*t == ' ')
		t++;
	config_set(c, dp_dev, "name", t);
	config_set_bool(c, dp_dev, "hidden", dp_hidden->value);
	config_set_bool(c, dp_dev, "no_suspend", dp_awake->value);
	config_set_bool(c, dp_dev, "prefer", dp_prefer->value);
	int ok = config_save(c, path) == 0;
	config_free(c);
	if (!ok || write_all(0) != 0)
		ui_message(_("Sounds and Multimedia"), _("The settings couldn't be saved.\nCheck that ~/.config can be written to."));
	ui_close(dp);
	if (sheet) {
		fill_hardware();
		show_selected();
	}
}

static void dp_cancel(Widget *wd)
{
	(void)wd;
	ui_close(dp);
}

static void dp_gone(UiWindow *uw)
{
	(void)uw;
	dp = NULL;
}

static void open_props(Widget *wd)
{
	(void)wd;
	int i = hw_list->value;
	if (i < 0 || i >= nrows || !configurable(rows[i].name) || !valid_name(rows[i].name))
		return;
	int wp = wireplumber_minor();
	if (wp >= 0 && wp < 5) {
		ui_message(_("Sounds and Multimedia"), _("These settings need WirePlumber 0.5 or later."));
		return;
	}
	if (dp)
		ui_close(dp);
	snprintf(dp_dev, sizeof dp_dev, "%s", rows[i].name);
	DevSet d[MAX_DEVS];
	int nd = load_devices(d, MAX_DEVS);
	const DevSet *e = dev_of(d, nd, dp_dev);
	char title[200];
	snprintf(title, sizeof title, _("%s Properties"), rows[i].desc);
	dp = ui_window(title, 400, 232, 1);
	if (!dp)
		return;
	dp->on_destroy = dp_gone;
	int card = rows[i].kind == 2;
	ui_add(dp, UI_LABEL, 12, 16, 60, 16, _("Name:"));
	dp_name = ui_add(dp, UI_EDIT, 76, 12, 312, 21, e ? e->label : "");
	ui_add(dp, UI_LABEL, 76, 36, 312, 16, _("(empty: the name the driver gives)"));
	dp_hidden = ui_add(dp, UI_CHECK, 76, 60, 312, 18, card ? _("Don't use this device") :
	                   rows[i].kind == 0 ? _("Don't use this output") : _("Don't use this input"));
	dp_awake = ui_add(dp, UI_CHECK, 76, 84, 312, 18, _("Never let it sleep (no pops, no cut-off starts)"));
	dp_prefer = ui_add(dp, UI_CHECK, 76, 108, 312, 18, _("Prefer it whenever it's connected"));
	dp_hidden->value = e && e->hidden;
	dp_awake->value = e && e->no_suspend;
	dp_prefer->value = e && e->prefer;
	dp_awake->hidden = dp_prefer->hidden = card;
	ui_add(dp, UI_LABEL, 12, 142, 376, 46, _("A device not used disappears from every program. Changes restart WirePlumber, "
	                                         "which takes a second."));
	Widget *ok = ui_add(dp, UI_BUTTON, 400 - 12 - 75 * 2 - 6, 196, 75, 23, _("OK"));
	Widget *cancel = ui_add(dp, UI_BUTTON, 400 - 12 - 75, 196, 75, 23, _("Cancel"));
	ok->is_default = 1;
	cancel->is_cancel = 1;
	ok->on_change = dp_ok;
	cancel->on_change = dp_cancel;
	dp->focus = dp_name;
	ui_show(dp);
}

/* ---------- the sheet ---------- */

enum { P_SOUNDS, P_AUDIO, P_HW };

static void sound_changed(void)
{
	if (!sheet)
		return;
	sound_get(&snd);
	fill_audio();
	fill_hardware();
	show_selected();
	ui_redraw(sheet->win);
}

static void apply(UiWindow *uw)
{
	(void)uw;
	event_sounds_apply();
	if (out_touched && out_combo->value >= 0 && out_combo->value < nout && out_combo->value != out_was)
		sound_set_default(out_names[out_combo->value]);
	if (in_touched && in_combo->value >= 0 && in_combo->value < nin && in_combo->value != in_was)
		sound_set_default_source(in_names[in_combo->value]);
	out_touched = in_touched = 0;
	char path[1024];
	Config *c = cpl_deskpad_config(path, sizeof path);
	config_set_bool(c, "taskbar", "volume_icon", tray_check->value);
	int ok = config_save(c, path) == 0;
	config_free(c);
	if (!ok)
		ui_message(_("Sounds and Multimedia"), _("The settings couldn't be saved.\nCheck that ~/.config/deskpad can be written to."));
	if (!tray_check->value)   /* (taken out of the tray now; Deskpad starts it again when it's turned back on) */
		sys_shell("pkill -x -f 'deskpad-volume --tray' 2>/dev/null; true");
	ui_deskpad_command("reload");
}

static void tray_toggled(Widget *wd)
{
	(void)wd;
	ui_sheet_changed(sheet);
}

static void forget(UiWindow *uw)
{
	(void)uw;
	event_sounds_forget();
	sheet = NULL;
	ui_timer_cancel(refresh_status, NULL);
	if (adv)
		ui_close(adv->win);
	if (dp)
		ui_close(dp);
}

static void draw_glyph(Widget *wd, Surface *s)
{
	icons_show(s, "preferences-desktop-sound", wd->x, wd->y, 32);
}

void sounds_applet_open(void)
{
	if (sheet) {
		XRaiseWindow(ui_display(), sheet->win->xwin);
		return;
	}
	const char *const tabs[] = {_("Sounds"), _("Audio"), _("Hardware")};
	sheet = ui_sheet(_("Sounds and Multimedia Properties"), tabs, 3, 420, 440, apply);
	if (!sheet)
		return;
	UiWindow *uw = sheet->win;
	ui_window_icon_named(uw, "preferences-desktop-sound");
	uw->on_destroy = forget;
	int px, py, pw, ph;
	ui_sheet_page_rect(sheet, &px, &py, &pw, &ph);
	Widget *w;

	event_sounds_page_add(sheet, P_SOUNDS);

	/* Audio */
	ui_on_page(ui_add(uw, UI_GROUP, px, py, pw, 92, _("Sound playback")), sheet->tabs, P_AUDIO);
	(w = ui_add(uw, UI_CUSTOM, px + 12, py + 22, 32, 32, ""))->draw = draw_glyph;
	ui_on_page(w, sheet->tabs, P_AUDIO);
	ui_on_page(ui_add(uw, UI_LABEL, px + 56, py + 20, pw - 68, 16, _("Preferred device:")), sheet->tabs, P_AUDIO);
	out_combo = ui_add(uw, UI_COMBO, px + 56, py + 38, pw - 68, 21, "");
	out_combo->on_change = out_changed;
	ui_on_page(out_combo, sheet->tabs, P_AUDIO);
	/* (each as wide as its words need, no narrower than 90) */
	int vw = ui_text_w(_("Volume..."), 0) + 16, aw = ui_text_w(_("Advanced..."), 0) + 16;
	vw = vw < 90 ? 90 : vw, aw = aw < 90 ? 90 : aw;
	w = ui_add(uw, UI_BUTTON, px + pw - 12 - aw - 6 - vw, py + 64, vw, 23, _("Volume..."));
	w->on_change = open_volume;
	ui_on_page(w, sheet->tabs, P_AUDIO);
	w = ui_add(uw, UI_BUTTON, px + pw - 12 - aw, py + 64, aw, 23, _("Advanced..."));
	w->on_change = open_advanced;
	ui_on_page(w, sheet->tabs, P_AUDIO);
	ui_on_page(ui_add(uw, UI_GROUP, px, py + 102, pw, 66, _("Sound recording")), sheet->tabs, P_AUDIO);
	ui_on_page(ui_add(uw, UI_LABEL, px + 56, py + 122, pw - 68, 16, _("Preferred device:")), sheet->tabs, P_AUDIO);
	in_combo = ui_add(uw, UI_COMBO, px + 56, py + 140, pw - 68, 21, "");
	in_combo->on_change = in_changed;
	ui_on_page(in_combo, sheet->tabs, P_AUDIO);
	tray_check = ui_add(uw, UI_CHECK, px, py + 180, pw, 18, _("Show volume control on the taskbar"));
	{
		char path[1024];
		Config *c = cpl_deskpad_config(path, sizeof path);
		tray_check->value = config_bool(c, "taskbar", "volume_icon", 1);
		config_free(c);
	}
	tray_check->on_change = tray_toggled;
	ui_on_page(tray_check, sheet->tabs, P_AUDIO);
	status_label = ui_add(uw, UI_LABEL, px, py + 212, pw, 62, "");
	ui_on_page(status_label, sheet->tabs, P_AUDIO);

	/* Hardware */
	ui_on_page(ui_add(uw, UI_LABEL, px, py, pw, 16, _("Devices:")), sheet->tabs, P_HW);
	hw_list = ui_add(uw, UI_LIST, px, py + 20, pw, 190, "");
	hw_list->view = UI_VIEW_DETAILS;
	hw_list->full_row = 1;
	hw_list->sort_col = -1;   /* (in the order of their kinds: no heading sorts) */
	const char *const cols[] = {_("Name"), _("Type"), _("Settings")};
	const int widths[] = {170, 70, 140}, right[] = {0, 0, 0};
	ui_list_columns(hw_list, cols, widths, right, 3);
	hw_list->on_change = hw_picked;
	hw_list->on_activate = open_props;
	ui_on_page(hw_list, sheet->tabs, P_HW);
	int plw = ui_text_w(_("Profile:"), 0) + 4;
	plw = plw < 60 ? 60 : plw;
	profile_label = ui_add(uw, UI_LABEL, px, py + 224, plw, 16, _("Profile:"));
	profile_combo = ui_add(uw, UI_COMBO, px + plw + 4, py + 220, pw - plw - 4, 21, "");
	profile_combo->on_change = profile_chosen;
	ui_on_page(profile_label, sheet->tabs, P_HW);
	ui_on_page(profile_combo, sheet->tabs, P_HW);
	props_btn = ui_add(uw, UI_BUTTON, px + pw - 90, py + 252, 90, 23, _("Properties"));
	props_btn->on_change = open_props;
	ui_on_page(props_btn, sheet->tabs, P_HW);
	ui_on_page(ui_add(uw, UI_LABEL, px, py + 284, pw, 46,
	                  _("What the mixer can't do: give a device a name of your own, stop using it in every program, keep "
	                    "it from sleeping, or prefer it whenever it's connected.")), sheet->tabs, P_HW);

	out_touched = in_touched = 0;
	nrows = 0;
	snprintf(server_was, sizeof server_was, "\1");
	sound_start(sound_changed);
	sound_get(&snd);
	fill_audio();
	fill_hardware();
	profile_label->hidden = profile_combo->hidden = 1;
	props_btn->disabled = 1;
	uw->focus = sheet->tabs;
	ui_show(uw);
}
