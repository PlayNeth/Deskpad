/* My Computer's scanners and cameras, beside its disks: looked for once, in the background, the first time My
 * Computer is shown (SANE's scanimage -f for the scanners, gphoto2 --auto-detect for the cameras), and again on
 * Refresh; with neither tool installed there are none, and nothing is run. A camera that's on the disks' list
 * already as a portable device (MTP: the same USB bus and address) is left there. Opening one starts the Scanner and
 * Camera Wizard with it chosen.
 *
 * DESKPAD_SCANNER_FAKE=1: the wizard's own stand-ins answer instead (deskpad-scanner --fake-scanimage, ...). */
#define _GNU_SOURCE
#include "window.h"
#include "job.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_IMAGERS 16

static Imager found[MAX_IMAGERS], fresh[MAX_IMAGERS];
static int nfound, nfresh, asked, out;
static Job *scan_job, *cam_job;

static int fake(void)
{
	const char *f = getenv("DESKPAD_SCANNER_FAKE");
	return f && *f && strcmp(f, "0") != 0;
}

static char **args(const char *tool, const char *a, const char *b)
{
	char **v = calloc(5, sizeof *v);
	int n = 0;
	if (!v)
		return NULL;
	if (fake()) {
		v[n++] = strdup("deskpad-scanner");
		v[n++] = strdup(!strcmp(tool, "scanimage") ? "--fake-scanimage" : "--fake-gphoto2");
	} else
		v[n++] = strdup(tool);
	v[n++] = strdup(a);
	if (b)
		v[n++] = strdup(b);
	return v;
}

static void add(const Imager *d)   /* (the scanners first, then the cameras) */
{
	if (nfresh >= MAX_IMAGERS || !*d->id || !*d->name)
		return;
	int at = nfresh;
	if (!d->camera)
		while (at > 0 && fresh[at - 1].camera)
			at--;
	memmove(&fresh[at + 1], &fresh[at], (size_t)(nfresh - at) * sizeof *fresh);
	fresh[at] = *d;
	nfresh++;
}

/* both have answered: the list as it is now, My Computer shown again if it's what's shown */
static void settled(void)
{
	if (--out > 0)
		return;
	int same = nfresh == nfound && !memcmp(fresh, found, (size_t)nfound * sizeof *found);
	memcpy(found, fresh, sizeof found);
	nfound = nfresh;
	if (!same && in_computer)
		load(1);
}

static void next_line(const char **p, char *ln, size_t n)
{
	size_t len = strcspn(*p, "\n");
	snprintf(ln, n, "%.*s", (int)(len < n - 1 ? len : n - 1), *p);
	*p += len + ((*p)[len] == '\n');
}

/* "<device>\t<maker> <model>\t<kind>", a line each (the form asked for) */
static void scanners_found(int ok, const char *text, void *arg)
{
	(void)ok, (void)arg;
	scan_job = NULL;
	for (const char *p = text; *p;) {
		char ln[600];
		next_line(&p, ln, sizeof ln);
		char *t1 = strchr(ln, '\t'), *t2 = t1 ? strchr(t1 + 1, '\t') : NULL;
		if (!t1)
			continue;
		*t1 = 0;
		if (t2)
			*t2 = 0;
		Imager d = {0};
		const char *name = t1 + 1;
		while (*name == ' ')
			name++;
		snprintf(d.id, sizeof d.id, "%.255s", ln);
		snprintf(d.name, sizeof d.name, "%.191s", *name ? name : ln);
		add(&d);
	}
	settled();
}

/* a heading, dashes, then "<model>   <port>" for each */
static void cameras_found(int ok, const char *text, void *arg)
{
	(void)ok, (void)arg;
	cam_job = NULL;
	const Volume *v;
	int nv = disks_list(&v), past = 0;
	for (const char *p = text; *p;) {
		char ln[600];
		next_line(&p, ln, sizeof ln);
		if (!strncmp(ln, "----", 4)) {
			past = 1;
			continue;
		}
		size_t n = strlen(ln);
		while (n && (ln[n - 1] == ' ' || ln[n - 1] == '\r'))
			ln[--n] = 0;
		char *sp = strrchr(ln, ' ');
		if (!past || !sp || !strchr(sp + 1, ':'))
			continue;
		Imager d = {.camera = 1};
		snprintf(d.id, sizeof d.id, "%.255s", sp + 1);
		while (sp > ln && sp[-1] == ' ')
			sp--;
		*sp = 0;
		snprintf(d.name, sizeof d.name, "%.191s", ln);
		int mtp = 0;   /* (a phone or a camera that's a portable device already: on the list as that) */
		for (int k = 0; k < nv && !mtp; k++)
			mtp = v[k].mtp && !strncmp(v[k].obj, "mtp:", 4) && !strcmp(v[k].obj + 4, d.id);
		if (!mtp)
			add(&d);
	}
	settled();
}

void imaging_refresh(void)
{
	if (out)
		return;
	asked = 1;
	nfresh = 0;
	int f = fake();
	if (f || config_in_path("scanimage")) {
		scan_job = job_run(args("scanimage", "-f", "%d\t%v %m\t%t%n"), NULL, NULL, 1, NULL, scanners_found, NULL);
		out += scan_job != NULL;
	}
	if (f || config_in_path("gphoto2")) {
		cam_job = job_run(args("gphoto2", "--auto-detect", NULL), NULL, NULL, 1, NULL, cameras_found, NULL);
		out += cam_job != NULL;
	}
	if (!out)   /* (nothing to ask: the tools gone, or no process to be had) */
		nfound = 0;
}

int imaging_list(const Imager **list)
{
	if (!asked)
		imaging_refresh();
	*list = found;
	return nfound;
}

void imaging_open(const Imager *d)
{
	char *argv[] = {"deskpad-scanner", d->camera ? "--camera" : "--scanner", (char *)d->id, "--name", (char *)d->name, NULL};
	explorer_launch(argv, NULL);
}
