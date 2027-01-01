/* The Explorer window and the disks: My Computer's list, a disk opened, mounted or taken out (UDisks: disks.c). */
#include "window.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

/* a disk's size, as My Computer gave it: "37.2 GB", "512 MB" */
void disk_size_text(unsigned long long bytes, char *out, size_t n)
{
	char num[32];
	if (bytes >= 1000ull * 1024 * 1024)
		snprintf(out, n, _("%s GB"), i18n_number(num, sizeof num, (double)bytes / (1024.0 * 1024 * 1024), 1));
	else
		snprintf(out, n, _("%s MB"), i18n_number(num, sizeof num, (double)bytes / (1024.0 * 1024), bytes < 10ull << 20));
}

/* My Computer's entries: the disks (and what's known of them kept beside, by entry), then the scanners and cameras */
int list_volumes(Entry **out)
{
	const Volume *v;
	const Imager *im;
	int n = disks_list(&v), ni = imaging_list(&im);
	if (n > MAX_VOLUMES)
		n = MAX_VOLUMES;
	if (ni > MAX_VOLUMES - n)
		ni = MAX_VOLUMES - n;
	Entry *e = calloc((size_t)(n + ni ? n + ni : 1), sizeof *e);
	if (!e) {
		errno = ENOMEM;
		return -1;
	}
	for (int i = 0; i < n; i++) {
		e[i].name = strdup(v[i].name);
		if (!e[i].name) {
			fs_free(e, i);
			errno = ENOMEM;
			return -1;
		}
		e[i].dir = 1;
		e[i].size = (off_t)v[i].size;
		e[i].type = "inode/mount-point";
		e[i].desc = v[i].desc;
		snprintf(vol_icon[i], sizeof vol_icon[i], "%s", v[i].icon);
		e[i].icon = vol_icon[i];
		e[i].kind = K_FOLDER;
		snprintf(vol_obj[i], sizeof vol_obj[i], "%s", v[i].empty ? "" : v[i].obj);
		snprintf(vol_mount[i], sizeof vol_mount[i], "%s", v[i].mount);
		vol_mounted[i] = disks_space(&v[i], &vol_total[i], &vol_free[i]) == 0;
	}
	for (int k = 0; k < ni; k++) {   /* (known by their place in imaging's list: "imaging:<k>") */
		int i = n + k;
		if (!(e[i].name = strdup(im[k].name))) {
			fs_free(e, i);
			errno = ENOMEM;
			return -1;
		}
		e[i].type = "inode/x-deskpad-imaging";
		e[i].desc = im[k].camera ? _("Digital Camera") : _("Scanner");
		snprintf(vol_icon[i], sizeof vol_icon[i], "%s", im[k].camera ? "camera-photo" : "scanner");
		e[i].icon = vol_icon[i];
		e[i].kind = K_FILE;
		snprintf(vol_obj[i], sizeof vol_obj[i], "imaging:%d", k);
		*vol_mount[i] = 0;
		vol_mounted[i] = 0, vol_total[i] = vol_free[i] = 0;
	}
	*out = e;
	return n + ni;
}

const Imager *imager_of(int i)
{
	if (!in_computer || i < 0 || i >= nents || i >= MAX_VOLUMES || strncmp(vol_obj[i], "imaging:", 8) != 0)
		return NULL;
	const Imager *im;
	int n = imaging_list(&im);
	int k = atoi(vol_obj[i] + 8);
	return k >= 0 && k < n && !strcmp(im[k].name, ents[i].name) ? &im[k] : NULL;
}

/* ---------- the disks ---------- */

void disk_opened(int ok, const char *text, void *arg)
{
	int mtp = (int)(intptr_t)arg;
	if (!ok) {
		char msg[700];
		snprintf(msg, sizeof msg, mtp ? _("The device couldn't be opened.\n\n%s") : _("The disk couldn't be opened.\n\n%s"), text);
		ui_message(_("Explorer"), msg);
		return;
	}
	navigate(text, 1);
}

void disk_done(int ok, const char *text, void *arg)
{
	int bits = (int)(intptr_t)arg, what = bits & 0xff, mtp = (bits & 0x100) != 0;
	if (!ok) {
		char msg[700];
		const char *fmt = what == DISK_UNMOUNT ? (mtp ? _("The device couldn't be unmounted.\n\n%s") :
		                                                _("The disk couldn't be unmounted.\n\n%s")) :
		                                         _("The disk couldn't be removed.\n\n%s");
		snprintf(msg, sizeof msg, fmt, text);
		ui_message(_("Explorer"), msg);
	} else if (what == DISK_POWEROFF || what == DISK_EJECT)   /* (as Windows said it; one that's turned off is gone, with
	                                                              the sound of that: not both) */
		(what == DISK_POWEROFF ? ui_message_silent : ui_message)(_("Safe to Remove Hardware"), _("The device can now be safely removed from the system."));
}

const Volume *volume_of(int i)   /* (entry i of My Computer, as UDisks has it now) */
{
	const Volume *v;
	int n = disks_list(&v);
	for (int k = 0; in_computer && i >= 0 && i < nents && k < n; k++)
		if (!strcmp(v[k].name, ents[i].name) && !strcmp(v[k].obj, *vol_obj[i] ? vol_obj[i] : v[k].obj))
			return &v[k];
	return NULL;
}

/* a disk opened: its folder, mounted first if it isn't (UDisks asks for a password if it must) */
void open_volume(int i)
{
	const Imager *im = imager_of(i);
	if (im) {   /* (a scanner or a camera: the wizard, with it chosen) */
		imaging_open(im);
		return;
	}
	const Volume *v = volume_of(i);
	if (!v || v->empty) {
		ui_message(_("Explorer"), _("There's no disk in the drive. Insert a disk and try again."));
		return;
	}
	if (*v->mount)
		navigate(v->mount, 1);
	else if (disks_do(v, DISK_MOUNT, disk_opened, (void *)(intptr_t)v->mtp) != 0)
		ui_message(_("Explorer"), v->mtp ? _("The device couldn't be opened.") : _("The disk couldn't be opened."));
}

void volume_action(int what)
{
	int sel[2];
	if (selected(sel, 2) != 1)
		return;
	const Volume *v = volume_of(sel[0]);
	if (v && disks_do(v, what, disk_done, (void *)(intptr_t)(what | (v->mtp ? 0x100 : 0))) != 0)
		ui_message(_("Explorer"), v->mtp ? _("The device couldn't be reached.") : _("The disk couldn't be reached."));
}

/* removable disks plugged in while Explorer runs: mounted, when Folder Options says so (the ones that were
 * there already, or unmounted by hand, are left as they are) */
static char seen[MAX_VOLUMES][256];
static int nseen = -1;   /* (-1: not looked yet: what's there at the start isn't new) */

static void automount(void)
{
	const Volume *v;
	int n = disks_list(&v);
	if (n > MAX_VOLUMES)
		n = MAX_VOLUMES;
	for (int i = 0; nseen >= 0 && i < n; i++) {
		int known = 0;
		for (int k = 0; k < nseen && !known; k++)
			known = !strcmp(seen[k], v[i].obj);
		if (!known && options_automount() && v[i].removable && v[i].mountable && !*v[i].mount && !v[i].empty)
			disks_do(&v[i], DISK_MOUNT, NULL, NULL);
	}
	for (int i = 0; i < n; i++)   /* (what's there now: a disk unplugged and plugged back is new again) */
		snprintf(seen[i], sizeof seen[i], "%s", v[i].obj);
	nseen = n;
}

/* UDisks says the disks changed: My Computer and the Folders bar shown again; the folder shown, if its disk
 * went (unplugged, unmounted), swapped for My Computer */
void disks_changed(void)
{
	const Volume *v;
	int n = disks_list(&v);
	const char *names[MAX_VOLUMES], *paths[MAX_VOLUMES], *icons[MAX_VOLUMES];
	static char disk_paths[MAX_VOLUMES][300];
	int still = !*cwd_vol;
	for (int i = 0; i < n && i < MAX_VOLUMES; i++) {
		names[i] = v[i].name;
		icons[i] = v[i].icon;
		if (*v[i].mount)
			paths[i] = v[i].mount;
		else {
			snprintf(disk_paths[i], sizeof disk_paths[i], "disk:%s", v[i].obj);
			paths[i] = disk_paths[i];
		}
		if (*cwd_vol && !strcmp(v[i].obj, cwd_vol) && !strcmp(v[i].mount, cwd_vol_mount))
			still = 1;
	}
	tree_set_volumes(names, paths, icons, n < MAX_VOLUMES ? n : MAX_VOLUMES);
	automount();
	if (in_computer || in_trash)
		load(1);
	else {
		if (!still)
			navigate(COMPUTER, 0);
		if (show_tree)
			tree_trash_check();
	}
	tab_disks_changed();
}
