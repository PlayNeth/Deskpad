/* The window that shows how far a tool is. The tools tell little of it themselves: 7-Zip, when it isn't a terminal that listens,
 * names the files only as it ends. So how much it has read or written is asked of the kernel (/proc/PID/io), and which file
 * it's at (/proc/PID/fd): one file of many gigabytes is seen going on as well as thousands of small ones. */
#define _GNU_SOURCE
#include "archive.h"
#include "i18n.h"
#include "icons.h"
#include "transfer.h"
#include "util.h"

#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define TICK 100   /* ms */

static UiWindow *pw;
static Widget *p_fly, *p_text, *p_file, *p_bar, *p_size, *p_left;
static char p_title[64];
static int p_total, p_done;   /* (lines of what it says, when that's all there is to go by: 0 in all, not known) */
static int p_step, p_way;
static void (*p_cancel)(void);
/* what it's measured by */
static int m_pid, m_by;
static long long m_total, m_done, m_began;
static char m_in[PATH_MAX], m_not[PATH_MAX];

static void draw_fly(Widget *wd, Surface *s)
{
	const char *arc = "package-x-generic";
	if (p_way == WAY_NONE) {
		fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_FACE);
		icons_show(s, arc, wd->x, wd->y + 4, 32);
	} else
		transfer_fly(wd, s, p_step, p_way == WAY_IN ? "folder" : arc, p_way == WAY_IN ? arc : "folder", "text-x-generic");
}

/* a name put where the file's shown: its last part */
static void say_file(const char *path)
{
	const char *base = strrchr(path, '/');
	base = base && base[1] ? base + 1 : path;
	if (strcmp(p_file->text, base)) {
		ui_set_text(p_file, base);
		ui_damage(p_file);
	}
}

/* the file the tool has open: the last of them in the folder written to, or, reading, any that isn't the archive */
static void look_at_files(void)
{
	char dir[64], to[PATH_MAX], found[PATH_MAX] = "";
	snprintf(dir, sizeof dir, "/proc/%d/fd", m_pid);
	DIR *d = opendir(dir);
	struct dirent *de;
	size_t in = strlen(m_in), not = strlen(m_not);
	while (d && (de = readdir(d))) {
		ssize_t n = readlinkat(dirfd(d), de->d_name, to, sizeof to - 1);
		if (n <= 0)
			continue;
		to[n] = 0;
		if (in ? !strncmp(to, m_in, in) && to[in] == '/' && to[in + 1]
		       : *to == '/' && strncmp(to, "/dev/", 5) && strncmp(to, "/proc/", 6) && (!not || strncmp(to, m_not, not)) && to[1])
			snprintf(found, sizeof found, "%s", to);
	}
	if (d)
		closedir(d);
	if (*found)
		say_file(found);
}

static void measure(void)
{
	char path[64], s[512], *at;
	snprintf(path, sizeof path, "/proc/%d/io", m_pid);
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	ssize_t n = fd >= 0 ? read(fd, s, sizeof s - 1) : -1;
	if (fd >= 0)
		close(fd);
	if (n <= 0)   /* (it has ended, or it's root's: as it was) */
		return;
	s[n] = 0;
	if ((at = strstr(s, m_by == BY_READ ? "rchar: " : "wchar: ")))
		m_done = atoll(at + 7);
	m_done = m_done > m_total ? m_total : m_done;
	int pct = (int)((double)m_done / (double)m_total * 1000);
	if (pct != p_bar->value) {
		p_bar->value = pct;
		ui_damage(p_bar);
	}
	if (p_step % 4)   /* (the words, to be read, less often) */
		return;
	look_at_files();
	char a[48], b[48], t[128];
	snprintf(t, sizeof t, _("%s of %s"), i18n_size(a, sizeof a, (unsigned long long)m_done), i18n_size(b, sizeof b, (unsigned long long)m_total));
	ui_set_text(p_size, t);
	transfer_left(t, sizeof t, m_done, m_total, now_ms() - m_began);
	ui_set_text(p_left, t);
	ui_damage(p_size), ui_damage(p_left);
	snprintf(t, sizeof t, "%d%% - %s", pct / 10, p_title);
	ui_set_title(pw, t);
}

static void tick(void *arg)
{
	(void)arg;
	if (!pw)
		return;
	if (m_pid)
		measure();
	p_step++;
	if (!p_bar->max) {   /* (how much there is isn't known: a few blocks going round) */
		p_bar->value++;
		ui_damage(p_bar);
	}
	if (p_way != WAY_NONE)
		ui_damage(p_fly);
	ui_timer(TICK, tick, NULL);
}

static void cancel_clicked(Widget *w)
{
	(void)w;
	if (p_cancel)
		p_cancel();
}

static void p_closed(UiWindow *uw)   /* (its close button: Cancel) */
{
	(void)uw;
	cancel_clicked(NULL);
}

static void p_gone(UiWindow *uw)
{
	(void)uw;
	pw = NULL, m_pid = 0;
	ui_timer_cancel(tick, NULL);
}

void progress_open(UiWindow *owner, const char *title, const char *text, int way, int total, void (*cancel)(void))
{
	snprintf(p_title, sizeof p_title, "%s", title);
	p_total = total, p_done = 0, p_cancel = cancel, p_way = way, m_pid = 0;
	int again = pw != NULL;   /* (one step after another: the same window goes on) */
	if (!again) {
		pw = ui_window(title, 380, 172, 1);
		if (!pw)
			return;
		pw->on_close = p_closed;
		pw->on_destroy = p_gone;
		p_step = 0;
		p_fly = ui_add(pw, UI_CUSTOM, 20, 12, 260, 40, "");
		p_fly->draw = draw_fly;
		p_text = ui_add(pw, UI_LABEL, 20, 58, 340, 16, "");
		p_file = ui_add(pw, UI_LABEL, 20, 76, 340, 16, "");
		p_text->clip = p_file->clip = 1;   /* (a long name ends in "...": there's one line for each) */
		p_bar = ui_add(pw, UI_PROGRESS, 20, 98, 340, 16, "");
		p_size = ui_add(pw, UI_LABEL, 20, 121, 258, 16, "");
		p_left = ui_add(pw, UI_LABEL, 20, 139, 258, 16, "");
		Widget *c = ui_add(pw, UI_BUTTON, 380 - 20 - 75, 172 - 12 - 23, 75, 23, _("Cancel"));
		c->on_change = cancel_clicked;
		c->is_cancel = 1;
		if (owner)
			XSetTransientForHint(ui_display(), pw->xwin, owner->xwin);
	}
	ui_set_title(pw, title);
	ui_set_text(p_text, text);
	ui_set_text(p_file, ""), ui_set_text(p_size, ""), ui_set_text(p_left, "");
	p_bar->max = total, p_bar->value = 0;
	if (again)
		ui_redraw(pw);
	else {
		ui_show(pw);
		ui_timer(TICK, tick, NULL);
	}
}

void progress_measure(const Job *j, int by, long long total, const char *in, const char *not)
{
	if (!pw || !j || total <= 0)
		return;
	m_pid = job_pid(j), m_by = by, m_total = total, m_done = 0, m_began = now_ms();
	snprintf(m_in, sizeof m_in, "%s", in ? in : "");
	snprintf(m_not, sizeof m_not, "%s", not ? not : "");
	p_bar->max = 1000, p_bar->value = 0;
}

void progress_step(const char *line)
{
	if (!pw)
		return;
	/* (the tools' "- name", "x name", "Extracting  name": the name alone) */
	const char *s = line;
	if ((s[0] == '-' || s[0] == 'x' || s[0] == 'a' || s[0] == '+' || s[0] == 'U' || s[0] == 'T') && s[1] == ' ')
		s += 2;
	else if (!strncmp(s, "Extracting  ", 12) || !strncmp(s, "Creating    ", 12))
		s += 12;
	else if (m_pid)   /* (its other words aren't names, and there's a better way to know) */
		return;
	char t[512];
	snprintf(t, sizeof t, "%s", s);
	char *ok = strstr(t, "  OK");   /* (unrar's) */
	if (ok)
		*ok = 0;
	for (size_t n = strlen(t); n && (t[n - 1] == ' ' || t[n - 1] == '\b'); )
		t[--n] = 0;
	say_file(t);
	if (!m_pid && p_total) {
		p_bar->value = ++p_done;
		ui_damage(p_bar);
	}
}

void progress_ended(void)
{
	m_pid = 0;
}

void progress_close(void)
{
	if (pw) {
		UiWindow *w = pw;
		pw = NULL, m_pid = 0;
		ui_timer_cancel(tick, NULL);
		w->on_destroy = NULL;
		ui_close(w);
	}
}
