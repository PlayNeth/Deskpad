/* Display > Advanced > Monitor > Mode List...: an EDID override for the display, from XControl's (see edid.h).
 * The modes it has now, by where they come from (the display's, yours, the kernel's, the driver's), the
 * display's and yours ticked to start with, the native one, and then: tried
 * until the next reboot, undone, saved as a file, or installed for every boot (the kernel parameter and the
 * initramfs line to add are shown, as the kernel can't be told from here). */
#define _GNU_SOURCE
#include "cpl.h"
#include "edid.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define HELPER DESKPAD_LIBDIR "/deskpad-edid-helper"
#define MAX_MODES 128

static UiWindow *dlg, *steps;   /* (the dialog; the steps after Make Permanent) */
static Widget *status_l, *mode_l, *pref_c, *summary_l, *result_l, *save_b, *test_b, *undo_b, *perm_b;
static char out_name[64], conn[32], tmp_path[512];
static int card = -1, olen, nmodes, chosen_idx[MAX_MODES], nchosen, running, origin[MAX_MODES];
static int native;   /* (the native mode chosen, among modes; -1: none yet) */
static char ticks[MAX_MODES];
static unsigned char orig[EDID_MAX];
static EMode modes[MAX_MODES];

static void gone(UiWindow *uw)
{
	(void)uw;
	dlg = NULL;
	if (steps)
		ui_close(steps);
}

static void mode_text(const EMode *m, char *out, size_t n)
{
	char num[24];
	snprintf(out, n, _("%d x %d at %s Hz"), m->w, m->h, i18n_number(num, sizeof num, emode_refresh(m), 2));
}

static void show_status(void)
{
	if (!*conn) {
		ui_set_text(status_l, _("This display couldn't be matched to one of the kernel's connectors, so the mode "
		                        "list can only be saved as a file."));
		return;
	}
	static unsigned char cur[EDID_MAX];
	int cl = edid_current(card, conn, cur, sizeof cur);
	char file[300], param[300], expected[200], t[1400], p[260], c[340];
	int st = edid_status(conn, cur, cl, file, sizeof file, param, sizeof param, expected, sizeof expected);
	snprintf(p, sizeof p, "drm.edid_firmware=%s", expected);
	snprintf(c, sizeof c, "drm.edid_firmware=%s", param);
	switch (st) {
	case EDID_ACTIVE:
		snprintf(t, sizeof t, "%s", _("The kernel is using the installed mode list, and loads it at every boot."));
		break;
	case EDID_TEST_ONLY:
		snprintf(t, sizeof t, _("The kernel is using the installed mode list, but only until the next reboot: the "
		                        "kernel parameter %s is missing."), p);
		break;
	case EDID_NOT_INSTALLED:
		snprintf(t, sizeof t, _("No mode list is installed for %s. Test Now lasts until the next reboot."), conn);
		break;
	case EDID_NO_PARAMETER:
		snprintf(t, sizeof t, _("A mode list is installed, but the kernel isn't using it: the kernel parameter %s "
		                        "is missing. Add it and restart."), p);
		break;
	case EDID_WRONG_PARAMETER:
		snprintf(t, sizeof t, _("A mode list is installed, but the kernel parameter is %s instead of %s. Correct it "
		                        "and restart."), c, p);
		break;
	case EDID_NOT_IN_INITRAMFS:
		snprintf(t, sizeof t, _("The mode list is installed and the kernel parameter is set, but the file isn't in "
		                        "the initramfs, so the graphics driver can't read it at startup. Add FILES=(%s) "
		                        "to /etc/mkinitcpio.conf, run \"sudo mkinitcpio -P\" and restart."), file);
		break;
	case EDID_STALE_INITRAMFS:
		snprintf(t, sizeof t, "%s", _("The mode list changed after the initramfs was made, so the old one is still "
		                              "loaded at startup. Run \"sudo mkinitcpio -P\" and restart."));
		break;
	default:
		snprintf(t, sizeof t, "%s", _("The mode list is installed and set up, but the kernel isn't using it. If you "
		                              "haven't restarted since, restart; otherwise \"sudo dmesg | grep -i edid\" says "
		                              "why."));
	}
	ui_set_text(status_l, t);
}

static int build(unsigned char *out, int max, char *err, size_t errn)
{
	EMode chosen[MAX_MODES];
	for (int i = 0; i < nchosen; i++)
		chosen[i] = modes[chosen_idx[i]];
	int pref = pref_c->value >= 0 && pref_c->value < nchosen ? pref_c->value : 0;
	return edid_build(olen ? orig : NULL, olen, chosen, nchosen, pref, out, max, err, errn);
}

static void refresh(void)
{
	/* the native mode: the one chosen before, if it still is; else the display's own, or the one in use */
	if (pref_c->value >= 0 && pref_c->value < nchosen)
		native = chosen_idx[pref_c->value];
	nchosen = 0;
	for (int i = 0; i < nmodes; i++)
		if (ticks[i])
			chosen_idx[nchosen++] = i;
	char texts[MAX_MODES][80];
	const char *items[MAX_MODES] = {0};
	int sel = -1;
	for (int i = 0; i < nchosen; i++) {
		const EMode *m = &modes[chosen_idx[i]];
		mode_text(m, texts[i], sizeof texts[i]);
		items[i] = texts[i];
		if (chosen_idx[i] == native)
			sel = i;
	}
	for (int i = 0; i < nchosen && sel < 0; i++)
		if (modes[chosen_idx[i]].preferred || modes[chosen_idx[i]].current)
			sel = i;
	ui_set_items(pref_c, items, nchosen);
	pref_c->value = nchosen ? (sel >= 0 ? sel : 0) : -1;
	static unsigned char out[EDID_MAX];
	char err[200], t[300];
	int len = nchosen ? build(out, sizeof out, err, sizeof err) : -1;
	if (len > 0) {
		double lo = 1e9, hi = 0;
		for (int i = 0; i < nchosen; i++) {
			double r = emode_refresh(&modes[chosen_idx[i]]);
			lo = r < lo ? r : lo, hi = r > hi ? r : hi;
		}
		char a[80], b[80], c[120];
		snprintf(a, sizeof a, P_("%d mode", "%d modes", nchosen), nchosen);
		snprintf(b, sizeof b, P_("%d EDID block", "%d EDID blocks", len / 128), len / 128);
		if (lrint(lo) == lrint(hi))
			snprintf(c, sizeof c, _("refresh rate %.0f Hz"), lo);
		else
			snprintf(c, sizeof c, _("refresh rates %.0f to %.0f Hz"), lo, hi);
		snprintf(t, sizeof t, "%s, %s, %s.", a, b, c);
	} else
		snprintf(t, sizeof t, "%s", nchosen ? err : _("Choose at least one mode."));
	ui_set_text(summary_l, t);
	save_b->disabled = len <= 0;
	int can = *conn && access(HELPER, X_OK) == 0 && !running;
	test_b->disabled = perm_b->disabled = len <= 0 || !can;
	undo_b->disabled = !can;
	ui_redraw(dlg);
}

/* a mode ticked or not: in the list or not */
static void ticked(Widget *w, int item)
{
	(void)w;
	if (item >= 0 && item < nmodes) {
		ticks[item] = !ticks[item];
		refresh();
	}
}

static void pref_chosen(Widget *w)
{
	(void)w;
	refresh();
}

static void result(const char *text)
{
	ui_set_text(result_l, text);
	ui_redraw(dlg);
}

/* the override in a file of the user's own (the helper reads it as the user: nothing to give it rights to) */
static int write_temp(void)
{
	static unsigned char out[EDID_MAX];
	char err[200];
	int len = build(out, sizeof out, err, sizeof err);
	if (len <= 0) {
		result(err);
		return -1;
	}
	const char *rt = getenv("XDG_RUNTIME_DIR");
	snprintf(tmp_path, sizeof tmp_path, "%s/deskpad-edid-XXXXXX", rt && *rt ? rt : "/tmp");
	int fd = mkstemp(tmp_path);
	if (fd < 0 || write(fd, out, (size_t)len) != len) {
		if (fd >= 0) {
			close(fd);
			unlink(tmp_path);
		}
		result(_("The mode list couldn't be written."));
		return -1;
	}
	close(fd);
	return 0;
}

/* what's left to do after installing it (the kernel's settings aren't Deskpad's to change), in a window of its own */

static void steps_gone(UiWindow *uw)
{
	(void)uw;
	steps = NULL;
}

static void steps_ok(Widget *w)
{
	(void)w;
	ui_close(steps);
}

static char steps_all[4096];   /* (the whole of it, for Copy All) */

static void steps_copy(Widget *w)
{
	(void)w;
	ui_clip_copy_text(steps_all);
}

/* a line to copy: an edit, its text selectable (typing in it changes nothing that matters) */
static int copy_line(UiWindow *uw, int x, int y, int w, const char *text)
{
	if (uw)
		ui_add(uw, UI_EDIT, x + 12, y, w - 12, 21, text);
	return y + 27;
}

/* (uw NULL: only how tall it is) */
static int steps_label(UiWindow *uw, int x, int y, int w, const char *text)
{
	int h = ui_text_lines(text, w, 0) * (font_height(ui_font(0)) + 1) + 2;
	if (uw)
		ui_add(uw, UI_LABEL, x, y, w, h, text);
	return y + h + 4;
}

/* what's left after Make Permanent: the kernel parameter and the initramfs line, each in a box to copy */
static void show_steps(const char *file)
{
	if (steps)
		ui_close(steps);
	char param[200], files[400], t1[600], t2[600], t3[600], t3b[600], t4[600];
	snprintf(param, sizeof param, "drm.edid_firmware=%s:edid/deskpad-%s.bin", conn, conn);
	snprintf(files, sizeof files, "FILES=(%s)", file);
	const char *grub = "sudo grub-mkconfig -o /boot/grub/grub.cfg", *mkinit = "sudo mkinitcpio -P";
	snprintf(t1, sizeof t1, _("Installed %s. To load it at every startup, add this kernel parameter:"), file);
	snprintf(t2, sizeof t2, "%s", _("GRUB: add it to GRUB_CMDLINE_LINUX_DEFAULT in /etc/default/grub, then run:"));
	snprintf(t3, sizeof t3, "%s", _("systemd-boot: add it to the options line of your entry in /boot/loader/entries."));
	snprintf(t3b, sizeof t3b, "%s", _("On Arch the graphics driver loads early (the kms hook), so the file has to be in "
	                                  "the initramfs too. Add this line to /etc/mkinitcpio.conf (if it has a FILES line "
	                                  "already, put the path inside its parentheses), then run:"));
	snprintf(t4, sizeof t4, "%s", _("Restart afterwards. To undo it, take the parameter and the FILES entry out, run "
	                                "\"sudo mkinitcpio -P\" and restart."));
	snprintf(steps_all, sizeof steps_all, "%s\n    %s\n\n%s\n    %s\n\n%s\n\n%s\n    %s\n    %s\n\n%s\n", t1, param, t2,
	         grub, t3, t3b, files, mkinit, t4);
	int W = 500, x = 12, w = W - 24, H = 0;
	for (int pass = 0; pass < 2; pass++) {   /* (the first works out the height, the second adds them) */
		UiWindow *uw = NULL;
		if (pass) {
			if (!(uw = steps = ui_window(_("Mode List"), W, H, 1)))
				return;
			steps->on_destroy = steps_gone;
		}
		int y = 12;
		y = steps_label(uw, x, y, w, t1);
		y = copy_line(uw, x, y, w, param) + 4;
		y = steps_label(uw, x, y, w, t2);
		y = copy_line(uw, x, y, w, grub) + 4;
		y = steps_label(uw, x, y, w, t3) + 6;
		y = steps_label(uw, x, y, w, t3b);
		y = copy_line(uw, x, y, w, files);
		y = copy_line(uw, x, y, w, mkinit) + 4;
		y = steps_label(uw, x, y, w, t4) + 8;
		H = y + 35;
	}
	int cw = ui_text_w(_("Copy All"), 0) + 24;
	Widget *cp = ui_add(steps, UI_BUTTON, x, H - 35, cw < 90 ? 90 : cw, 23, _("Copy All"));
	cp->on_change = steps_copy;
	Widget *ok = ui_add(steps, UI_BUTTON, W - 12 - 75, H - 35, 75, 23, _("OK"));
	ok->is_default = ok->is_cancel = 1;
	ok->on_change = steps_ok;
	if (dlg)
		XSetTransientForHint(ui_display(), steps->xwin, dlg->xwin);
	ui_show(steps);
}

enum { DO_TEST, DO_UNDO, DO_INSTALL };

static void helper_done(int code, const char *out, void *arg)
{
	int what = (int)(intptr_t)arg;
	running = 0;
	if (*tmp_path)
		unlink(tmp_path);
	*tmp_path = 0;
	if (!dlg)
		return;
	if (code == 126 || code == 127)   /* (the password dialog cancelled, or refused) */
		result(_("Nothing was changed."));
	else if (code != 0) {
		char t[700];
		snprintf(t, sizeof t, _("It couldn't be done:\n%s"), out && *out ? out : _("(no reason given)"));
		result(t);
	} else if (what == DO_TEST)
		result(_("Loaded until the next reboot, and the display was detected again: see Display Properties > "
		         "Settings. Undo Test goes back."));
	else if (what == DO_UNDO)
		result(_("The display's own EDID is back."));
	else {
		char file[300];
		snprintf(file, sizeof file, "/usr/lib/firmware/edid/deskpad-%s.bin", conn);
		result(_("Installed. What's left to do is in the message."));
		show_steps(file);
	}
	show_status();
	refresh();
}

static void run(int what)
{
	if (running)
		return;
	char cardn[16], name[96];
	snprintf(cardn, sizeof cardn, "%d", card);
	snprintf(name, sizeof name, "deskpad-%s.bin", conn);
	if (what != DO_UNDO && write_temp() != 0)
		return;
	char *argv[7] = {"pkexec", HELPER};
	if (what == DO_TEST)
		argv[2] = "test", argv[3] = cardn, argv[4] = conn, argv[5] = tmp_path;
	else if (what == DO_UNDO)
		argv[2] = "reset", argv[3] = cardn, argv[4] = conn;
	else
		argv[2] = "install", argv[3] = name, argv[4] = tmp_path;
	if (sys_run_bg(argv, helper_done, (void *)(intptr_t)what) < 0) {
		if (*tmp_path)
			unlink(tmp_path);
		*tmp_path = 0;
		result(_("pkexec (polkit) is needed for this, and it isn't installed."));
		return;
	}
	running = 1;
	result(_("Working..."));
	refresh();
}

static void test_clicked(Widget *w)
{
	(void)w;
	run(DO_TEST);
}

static void undo_clicked(Widget *w)
{
	(void)w;
	run(DO_UNDO);
}

static void perm_clicked(Widget *w)
{
	(void)w;
	run(DO_INSTALL);
}

/* Save: into your home folder (deskpad-DP-1.bin), to keep or to use elsewhere */
static void save_clicked(Widget *w)
{
	(void)w;
	static unsigned char out[EDID_MAX];
	char err[200], path[1024], t[1200];
	int len = build(out, sizeof out, err, sizeof err);
	if (len <= 0) {
		result(err);
		return;
	}
	snprintf(path, sizeof path, "%s/deskpad-%s.bin", getenv("HOME") ? getenv("HOME") : ".", *conn ? conn : out_name);
	FILE *f = fopen(path, "wb");
	int ok = f && fwrite(out, 1, (size_t)len, f) == (size_t)len;
	if (f && fclose(f) != 0)
		ok = 0;
	snprintf(t, sizeof t, ok ? _("Saved as %s.") : _("%s couldn't be written."), path);
	result(t);
}

static void close_clicked(Widget *w)
{
	(void)w;
	ui_close(dlg);
}

void edid_override_open(UiWindow *owner, const char *output)
{
	if (dlg) {
		XRaiseWindow(ui_display(), dlg->xwin);
		return;
	}
	Display *dpy = ui_display();
	snprintf(out_name, sizeof out_name, "%s", output);
	olen = edid_of_output(dpy, output, orig, sizeof orig);
	*conn = 0, card = -1;
	if (olen && !edid_connector(orig, olen, &card, conn, sizeof conn))
		*conn = 0;
	nmodes = edid_output_modes(dpy, output, modes, MAX_MODES);
	/* by where they come from, the biggest first in each (edid_output_modes sorted them by size) */
	int from[MAX_MODES];
	edid_mode_origins(olen ? orig : NULL, olen, modes, nmodes, from);
	EMode sorted[MAX_MODES];
	int k = 0;
	for (int o = EM_DISPLAY; o <= EM_DRIVER; o++)
		for (int i = 0; i < nmodes; i++)
			if (from[i] == o)
				origin[k] = o, sorted[k++] = modes[i];
	memcpy(modes, sorted, sizeof *modes * (size_t)k);
	nmodes = k;
	for (int i = 0; i < nmodes; i++)   /* (the kernel's and the driver's aren't the display's own) */
		ticks[i] = origin[i] == EM_DISPLAY || origin[i] == EM_YOURS;
	int W = 480, H = 590;
	char title[160];
	snprintf(title, sizeof title, _("Mode List for %s"), output);
	dlg = ui_window(title, W, H, 1);
	if (!dlg)
		return;
	dlg->on_destroy = gone;
	int x = 12, w = W - 24, y = 12;
	ui_add(dlg, UI_LABEL, x, y, w, 58,
	       _("Tick the modes this display should offer. The kernel then tells X, games and every other program only "
	         "these. The display's name, serial number and colors are kept."));
	status_l = ui_add(dlg, UI_LABEL, x, y + 62, w, 44, "");
	ui_add(dlg, UI_LABEL, x, y + 112, w, 16, _("Modes:"));
	mode_l = ui_add(dlg, UI_LIST, x, y + 130, w, 170, "");
	mode_l->view = UI_VIEW_DETAILS;
	mode_l->full_row = 1;
	mode_l->sort_col = -1;
	const char *const cols[] = {_("Mode"), _("Refresh rate"), _("From")};
	const int widths[] = {120, 100, w - 20 - 220}, right[] = {0, 0, 0};
	ui_list_columns(mode_l, cols, widths, right, 3);
	char rows[MAX_MODES][200];
	const char *items[MAX_MODES];
	for (int i = 0; i < nmodes; i++) {
		char num[24], from[120];
		const char *const whose[] = {N_("the display"), N_("you"), N_("the kernel"), N_("the driver (scaled)")};
		snprintf(from, sizeof from, "%s%s", _(whose[origin[i]]), modes[i].current ? _(" (in use)") : "");
		snprintf(rows[i], sizeof rows[i], "%d x %d\t%s Hz\t%s", modes[i].w, modes[i].h,
		         i18n_number(num, sizeof num, emode_refresh(&modes[i]), 2), from);
		items[i] = rows[i];
	}
	ui_set_items(mode_l, items, nmodes);
	mode_l->checks = ticks;
	mode_l->on_check = ticked;
	ui_add(dlg, UI_LABEL, x, y + 306, w, 44,
	       _("The kernel's are standard modes it guessed from the display's range (the new list turns that off); the "
	         "driver's are another mode with the picture scaled, and the driver adds them again by itself."));
	int ly = y + 356;
	int lw = font_width(ui_font(0), _("Native mode:"), -1) + 8;
	ui_add(dlg, UI_LABEL, x, ly + 4, lw, 16, _("Native mode:"));
	pref_c = ui_add(dlg, UI_COMBO, x + lw, ly, w - lw, 21, "");
	pref_c->on_change = pref_chosen;
	summary_l = ui_add(dlg, UI_LABEL, x, ly + 28, w, 30, "");
	int by = ly + 62, bw = (w - 18) / 4;
	save_b = ui_add(dlg, UI_BUTTON, x, by, bw, 23, _("Save"));
	test_b = ui_add(dlg, UI_BUTTON, x + bw + 6, by, bw, 23, _("Test Now"));
	undo_b = ui_add(dlg, UI_BUTTON, x + 2 * (bw + 6), by, bw, 23, _("Undo Test"));
	perm_b = ui_add(dlg, UI_BUTTON, x + 3 * (bw + 6), by, w - 3 * (bw + 6), 23, _("Make Permanent"));
	save_b->on_change = save_clicked, test_b->on_change = test_clicked;
	undo_b->on_change = undo_clicked, perm_b->on_change = perm_clicked;
	result_l = ui_add(dlg, UI_LABEL, x, by + 32, w, H - by - 32 - 44, "");
	Widget *c = ui_add(dlg, UI_BUTTON, W - 12 - 75, H - 35, 75, 23, _("Close"));
	c->is_default = c->is_cancel = 1;
	c->on_change = close_clicked;
	if (!nmodes)
		result(_("This display has no modes with real timings (a virtual display's), so there's nothing to choose."));
	else if (access(HELPER, X_OK) != 0)
		result(_("deskpad-edid-helper isn't installed: the mode list can only be saved as a file."));
	show_status();
	nchosen = 0, native = -1;
	refresh();
	dlg->focus = mode_l;
	if (owner)
		XSetTransientForHint(dpy, dlg->xwin, owner->xwin);
	ui_show(dlg);
}
