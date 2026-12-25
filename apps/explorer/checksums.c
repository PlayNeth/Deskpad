/* Properties > Checksums: a file's MD5, SHA-1 and SHA-256, to be copied, and to be held against the one it should have (as
 * the page it was downloaded from gives it). They're worked out by a child process, once the page is first shown (a big file
 * is a while's reading); it goes when the box is closed. It writes "at N", how much it has read, as it goes; then the three;
 * or "error N". */
#define _GNU_SOURCE   /* (posix_fadvise) */
#include "window.h"
#include "checksum.h"
#include "util.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static UiSheet *in;
static const char *file;
static int page, started, error;
static char sums[NSUMS][SUM_HEX];
static int fd = -1, len;
static pid_t pid = -1;
static char said[128];
static struct stat was;   /* (the file, as it was when it was read) */
static Widget *box[NSUMS], *bar, *doing, *expected, *mark, *verdict;

enum { M_NONE, M_SAME, M_OTHER, M_ODD };

/* ---------- the child's ---------- */

static void tell(const char *what, const char *hex, long long n)
{
	char t[128];
	int l = hex ? snprintf(t, sizeof t, "%s %s\n", what, hex) : snprintf(t, sizeof t, "%s %lld\n", what, n);
	if (write(1, t, (size_t)l) < 0)
		_exit(1);   /* (nobody's listening) */
}

static void work(void)
{
	static unsigned char buf[256 << 10];
	Sum s[NSUMS];
	long long done = 0;
	long long told = now_ms();
	int f = open(file, O_RDONLY | O_CLOEXEC | O_NOCTTY | O_NONBLOCK);   /* (it may be a pipe by now: not waited on) */
	struct stat st;
	if (f >= 0 && (fstat(f, &st) != 0 || !S_ISREG(st.st_mode)))
		errno = EINVAL, close(f), f = -1;
	if (f >= 0)
		posix_fadvise(f, 0, 0, POSIX_FADV_SEQUENTIAL);
	for (int k = 0; k < NSUMS; k++)
		sum_start(&s[k], k);
	for (;;) {
		ssize_t r = f < 0 ? -1 : read(f, buf, sizeof buf);
		if (r < 0 && errno == EINTR)
			continue;
		if (r < 0)
			tell("error", NULL, errno), _exit(1);
		if (!r)
			break;
		for (int k = 0; k < NSUMS; k++)
			sum_add(&s[k], buf, (size_t)r);
		done += r;
		if (now_ms() - told > 150)
			tell("at", NULL, done), told = now_ms();
	}
	for (int k = 0; k < NSUMS; k++) {
		char hex[SUM_HEX];
		sum_end(&s[k], hex);
		tell(sum_names[k], hex, 0);
	}
}

/* ---------- the page ---------- */

static void draw_mark(Widget *wd, Surface *s)
{
	int cy = wd->y + wd->h / 2;
	if (wd->value == M_SAME)   /* (a check mark, twice a box's) */
		for (int k = 0; k < 14; k++)
			fill(s->pm, wd->x + 1 + k, cy - 7 + (k < 5 ? k + 4 : 13 - k), 1, 5, (RGB){0, 128, 0});
	else if (wd->value != M_NONE)
		icons_show(s, wd->value == M_OTHER ? "dialog-error" : "dialog-warning", wd->x, cy - 8, 16);
}

/* what's typed or pasted, against them: said at once, or as soon as they're known */
static void compare(Widget *wd)
{
	(void)wd;
	char hex[SUM_HEX], t[256] = "";
	int kind = sum_read(expected->text, hex), is = M_NONE;
	if (!expected->text[strspn(expected->text, " ")])
		;
	else if (kind < 0) {
		is = M_ODD;
		snprintf(t, sizeof t, "%s", _("This isn't an MD5, SHA-1 or SHA-256 checksum."));
	} else if (error)
		;
	else if (!*sums[kind])
		snprintf(t, sizeof t, "%s", _("It'll be compared once the file has been read."));
	else if (!strcmp(hex, sums[kind])) {
		is = M_SAME;
		snprintf(t, sizeof t, _("It's the same as the file's %s."), sum_names[kind]);
	} else {
		is = M_OTHER;
		snprintf(t, sizeof t, _("It's not the same as the file's %s: this file isn't the one expected, or it's damaged."), sum_names[kind]);
	}
	mark->value = is;
	ui_set_text(verdict, t);
	ui_damage(mark), ui_damage(verdict);
}

static void stop(void) { piped_stop(&fd, &pid); }

static void ended(void)
{
	stop();
	if (!*sums[NSUMS - 1]) {
		if (!error)
			error = EIO;   /* (it didn't come to its end) */
		char t[256];
		snprintf(t, sizeof t, "%s\n%s.", _("The file couldn't be read."), strerror(error));
		ui_set_text(doing, t);
	}
	doing->hidden = !error;
	bar->hidden = 1;
	compare(NULL);
	ui_redraw(in->win);
}

static void heard(void)
{
	long long n;
	char hex[SUM_HEX], what[16];
	if (sscanf(said, "at %lld", &n) == 1) {
		bar->value = n < was.st_size ? (int)(n * 100 / was.st_size) : 100;
		ui_damage(bar);
	} else if (sscanf(said, "error %lld", &n) == 1)
		error = (int)n;
	else if (sscanf(said, "%15s %64[0-9a-f]", what, hex) == 2)
		for (int k = 0; k < NSUMS; k++)
			if (!strcmp(what, sum_names[k])) {
				snprintf(sums[k], sizeof sums[k], "%s", hex);
				ui_set_text(box[k], hex);
				box[k]->disabled = 0;
			}
}

static void readable(void *arg)
{
	(void)arg;
	char buf[512];
	ssize_t r = read(fd, buf, sizeof buf);
	if (r < 0 && (errno == EINTR || errno == EAGAIN))
		return;
	for (ssize_t i = 0; i < r; i++)
		if (buf[i] == '\n')
			said[len] = 0, len = 0, heard();
		else if (len < (int)sizeof said - 1)
			said[len++] = buf[i];
	if (r <= 0)
		ended();
}

void checksums_shown(void)
{
	if (!in || started || in->tabs->value != page)
		return;
	started = 1;
	if (stat(file, &was) != 0)
		memset(&was, 0, sizeof was);
	int child = piped_start(&fd, &pid);
	if (child) {   /* (it: working, and gone) */
		work();
		_exit(0);
	}
	if (fd < 0)
		error = errno, ended();
	else
		ui_watch(fd, readable, NULL);
}

/* Apply has changed the file, its tags say: what's known of it is no longer so */
void checksums_again(void)
{
	struct stat st;
	if (!started || stat(file, &st) != 0 || (st.st_size == was.st_size && st.st_mtim.tv_sec == was.st_mtim.tv_sec && st.st_mtim.tv_nsec == was.st_mtim.tv_nsec))
		return;
	stop();
	started = error = len = 0;
	for (int k = 0; k < NSUMS; k++) {
		*sums[k] = 0;
		ui_set_text(box[k], "");
		box[k]->disabled = 1;
	}
	bar->value = 0;
	bar->hidden = doing->hidden = 0;
	ui_set_text(doing, _("Reading the file..."));
	compare(NULL);
	checksums_shown();
	if (in)
		ui_redraw(in->win);
}

void checksums_page(UiSheet *sheet, int at, const char *path)
{
	int x, y, w, h;
	UiWindow *uw = sheet->win;
	in = sheet, page = at, file = path;
	started = error = len = 0;
	memset(sums, 0, sizeof sums);
	ui_sheet_page_rect(sheet, &x, &y, &w, &h);
#define PUT(v) ui_on_page(v, sheet->tabs, at)
	for (int k = 0; k < NSUMS; k++) {
		char t[32];
		snprintf(t, sizeof t, _("%s:"), sum_names[k]);
		PUT(ui_add(uw, UI_LABEL, x, y, w, 16, t));
		box[k] = ui_add(uw, UI_EDIT, x, y + 17, w, k == SUM_SHA256 ? 2 * font_height(ui_font(0)) + 7 : 21, "");
		box[k]->read_only = box[k]->disabled = 1;   /* (nothing in it yet: passed over) */
		box[k]->wrap = k == SUM_SHA256;   /* (longer than the page is wide) */
		PUT(box[k]);
		y += 17 + box[k]->h + 7;
	}
	bar = ui_add(uw, UI_PROGRESS, x, y + 19, w, 16, "");
	bar->max = 100;
	doing = ui_add(uw, UI_LABEL, x, y + 1, w, 34, _("Reading the file..."));
	PUT(bar), PUT(doing);
	y += 42;
	Widget *sep = ui_add(uw, UI_CUSTOM, x, y, w, 2, "");
	sep->draw = ui_draw_etched;
	PUT(sep);
	int lines = ui_text_lines(_("Checksum it should have (paste it here):"), w, 0);
	PUT(ui_add(uw, UI_LABEL, x, y + 9, w, lines > 1 ? 32 : 16, _("Checksum it should have (paste it here):")));
	y += lines > 1 ? 42 : 26;
	expected = ui_add(uw, UI_EDIT, x, y, w, 21, "");
	expected->on_change = compare;
	PUT(expected);
	mark = ui_add(uw, UI_CUSTOM, x, y + 27, 16, 18, "");
	mark->draw = draw_mark;
	PUT(mark);
	verdict = ui_add(uw, UI_LABEL, x + 22, y + 29, w - 22, 48, "");
	PUT(verdict);
#undef PUT
}

void checksums_gone(void)
{
	stop();
	in = NULL, file = NULL;
}
