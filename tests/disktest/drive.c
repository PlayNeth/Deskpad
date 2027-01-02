/* drive: Disk Management itself (apps/disks), its dialogs filled in and its questions answered by a script, one line at a
 * time on standard input, and what it shows and says told on standard output. Between a question and its answer the script
 * can do something of its own: what's asked about may be another thing by then.
 *
 *   show                       "disk DEVICE SIZE TABLE", and for each of its parts "part KIND OFFSET SIZE DEVICE FS MOUNT LABEL"
 *                              (with tabs between)
 *   at DEVICE OFFSET           that part chosen (OFFSET -1: the disk itself)
 *   menu                       "item ID" for each that can be chosen now
 *   new MB FS LABEL | format FS QUICK LABEL | label LABEL | resize MB | init gpt|dos | delete | check | mount | unmount
 *                              done as if clicked and typed: "msg TEXT" for each message, "ask TEXT" for each question (then
 *                              yes or no is read), and "end" when nothing's being done any more
 *   quit
 * (KIND: primary, logical, free, free-logical, whole, raw) */
#define _GNU_SOURCE
#include "ui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/statvfs.h>
#include <unistd.h>

static void heard(const char *title, const char *text);
static void asked(const char *title, const char *text, const char *icon, const char *yes, const char *no,
                  void (*cb)(int yes, void *arg), void *arg);
static void run(void);
/* (a pretend UDisks' mounted volume is only a folder: an empty volume, not as full as the disk that's on) */
static int room_of(const char *path, struct statvfs *v)
{
	int r = statvfs(path, v);
	if (!r && strstr(path, "/mnt/pretend"))
		v->f_bfree = v->f_bavail = v->f_blocks;
	return r;
}
#define ui_message heard
#define ui_confirm asked
#define ui_run run
#define statvfs(path, v) room_of(path, v)
#define main disks_main
#ifndef DISKS_MAIN
#define DISKS_MAIN "../../apps/disks/main.c"
#endif
#include DISKS_MAIN
#undef ui_run
#undef statvfs
#undef main

static int working;   /* (a command's under way: "end" is owed) */

static void out_text(const char *what, const char *text)
{
	printf("%s ", what);
	for (; *text; text++)
		putchar(*text == '\n' ? ' ' : *text);
	putchar('\n');
	fflush(stdout);
}

/* the size's slider, were the disk a large one: at its end for the maximum alone, and the maximum when it's dragged there */
static void slider(void)
{
	uint64_t max = sz_max;
	sz_max = sz_min + 950000;
	size_set(sz_max - 100), size_typed(d_size);
	int near = d_slide->value;
	d_slide->value = (int)d_slide->max, size_slid(d_slide);
	if (near >= d_slide->max || strtoull(d_size->text, NULL, 10) != sz_max)
		out_text("msg", "The slider can't be dragged to the maximum");
	sz_max = max;
}

static char *read_line(void)
{
	static char b[1000];
	if (!fgets(b, sizeof b, stdin))
		exit(0);
	b[strcspn(b, "\n")] = 0;
	return b;
}

static void heard(const char *title, const char *text)
{
	(void)title;
	out_text("msg", text);
}

typedef struct { void (*cb)(int, void *); void *arg; int yes; } Answer;
static int answers;

static void answer(void *arg)
{
	Answer *a = arg;
	answers--;
	a->cb(a->yes, a->arg);
	free(a);
}

static void asked(const char *title, const char *text, const char *icon, const char *yes, const char *no,
                  void (*cb)(int yes, void *arg), void *arg)
{
	(void)title, (void)icon, (void)yes, (void)no;
	out_text("ask", text);
	Answer *a = malloc(sizeof *a);
	*a = (Answer){cb, arg, !strcmp(read_line(), "yes")};
	answers++;
	ui_timer(1, answer, a);
}

static void show(void)
{
	static const char *const kind[] = {"primary", "logical", "free", "free-logical", "whole", "raw"};
	for (int i = 0; i < ndisks; i++) {
		const Block *b = &B[disks[i].block];
		printf("disk\t%s\t%llu\t%s\n", b->device, (unsigned long long)b->size, b->has_table ? b->table_type : "-");
		for (int k = 0; k < disks[i].n; k++) {
			const Span *r = &disks[i].r[k];
			const Block *p = r->block >= 0 ? &B[r->block] : NULL;
			printf("part\t%s\t%llu\t%llu\t%s\t%s\t%s\t%s\n", kind[r->kind], (unsigned long long)r->offset, (unsigned long long)r->size,
			       p ? p->device : "-", p && *p->fstype ? p->fstype : "-", p && *p->mount ? p->mount : "-", p ? p->label : "");
		}
	}
}

/* whether a disk is one of the test's: a loop device on a file in its folder ($DISKTEST_DIR), or what the pretend UDisks
   makes up ($DISKTEST_DIR isn't set). No other can be chosen, whatever the script says */
static int ours(const char *dev)
{
	const char *dir = getenv("DISKTEST_DIR");
	char p[200], file[PATH_MAX] = "";
	if (!dir)
		return !strncmp(dev, "/dev/pretend", 12);
	snprintf(p, sizeof p, "/sys/block/%.100s/loop/backing_file", path_name(dev));
	FILE *f = fopen(p, "r");
	if (f) {
		if (!fgets(file, sizeof file, f))
			*file = 0;
		fclose(f);
	}
	return *dir && !strncmp(file, dir, strlen(dir)) && file[strlen(dir)] == '/';
}

static void at(const char *dev, long long offset)
{
	if (!ours(dev)) {
		puts("not one of the test's");
		exit(3);
	}
	for (int i = 0; i < ndisks; i++)
		if (!strcmp(B[disks[i].block].device, dev)) {
			int reg = -1;
			for (int k = 0; k < disks[i].n; k++)
				if (offset >= 0 && disks[i].r[k].offset == (uint64_t)offset)
					reg = k;
			select_region(i, reg);
			printf("at %d %d\n", sel_disk, sel_reg);
			return;
		}
	puts("at -1 -1");
}

/* the dialog that a command opened, its OK clicked; closed when it's still there (what's typed was refused) */
static void ok(void)
{
	if (!dlg) {
		puts("no dialog");
		return;
	}
	dlg_ok();
	if (dlg)
		puts("refused"), ui_close(dlg);
}

static int pick(const char *fs)
{
	for (int i = 0; i < nfs; i++)
		if (!strcmp(fs_ids[i], fs))
			return i;
	return -1;
}

static void command(void *arg)
{
	(void)arg;
	char *l = read_line(), a[40] = "", b[80] = "", *text;
	if (!strcmp(l, "quit"))
		exit(0);
	sscanf(l, "%39s %79s", a, b);
	text = l + strlen(a) + (l[strlen(a)] == ' ');
	if (!strcmp(a, "show")) {
		ud_refresh();
		show();
	} else if (!strcmp(a, "at"))
		at(b, atoll(strchr(text, ' ') ? strchr(text, ' ') : "-1"));
	else if (!strcmp(a, "menu")) {
		UiMenuItem m[20];
		for (int i = 0, n = selection_menu(m); i < n; i++)
			if (!m[i].disabled && !m[i].separator)
				printf("item %d\n", m[i].id);
	} else {
		working = 1;
		if (!strcmp(a, "new")) {
			char fs[20] = "", lb[200] = "";
			sscanf(text, "%*s %19s %199[^\n]", fs, lb);
			cmd_new();
			if (dlg)
				ui_set_text(d_size, b), d_fs->value = pick(fs), ui_set_text(d_label, lb);
			ok();
		} else if (!strcmp(a, "format")) {
			char lb[200] = "";
			int quick = 1;
			sscanf(text, "%*s %d %199[^\n]", &quick, lb);
			cmd_format();
			if (dlg)
				d_fs->value = pick(b), d_quick->value = quick, ui_set_text(d_label, lb);
			ok();
		} else if (!strcmp(a, "label")) {
			cmd_label();
			if (dlg)
				ui_set_text(d_label, text);
			ok();
		} else if (!strcmp(a, "resize")) {
			cmd_resize();
			if (dlg)
				printf("range %llu %llu\n", (unsigned long long)rs_min, (unsigned long long)rs_max), slider(), ui_set_text(d_size, b);
			ok();
		} else if (!strcmp(a, "init")) {
			cmd_init();
			if (dlg)
				d_gpt->value = !strcmp(b, "gpt");
			ok();
		} else if (!strcmp(a, "delete"))
			cmd_delete();
		else if (!strcmp(a, "check"))
			cmd_check();
		else if (!strcmp(a, "mount") || !strcmp(a, "unmount"))
			cmd_mount(*a == 'm');
		else
			puts("what?");
		fflush(stdout);
		return;   /* ("end" comes when it's done) */
	}
	puts("end");
	fflush(stdout);
}

/* (looked at now and then: standard input isn't read while something's being done, as nothing can be clicked then) */
static void tick(void *arg)
{
	ui_timer(10, tick, arg);
	if (working && !*busy && !answers) {
		working = 0;
		puts("end");
		fflush(stdout);
	}
}

static void ready(void *arg)
{
	if (!working)
		command(arg);
	else
		usleep(1000);
}

static void run(void)
{
	setvbuf(stdin, NULL, _IONBF, 0);   /* (so what's come is all in the pipe, where ui_watch looks) */
	ui_watch(0, ready, NULL);
	ui_timer(10, tick, NULL);
	puts("ready");
	fflush(stdout);
	ui_run();
}

int main(int argc, char **argv)
{
	return disks_main(argc, argv);
}
