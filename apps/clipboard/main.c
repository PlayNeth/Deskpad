/* deskpad-clipboard: the clipboard's history, as Windows' Win+V. It runs with the session and notes what's
 * copied (text and pictures, the last few dozen); "deskpad-clipboard --show" (Deskpad's Win+V) asks the one
 * running to show them by the pointer. Picking one puts it back on the clipboard and pastes it where the keyboard
 * was (a Ctrl+V, sent with XTest). Pinned ones stay, and are kept between sessions; the rest go with the session.
 * What a password manager marks as secret (x-kde-passwordManagerHint, as KeePassXC does) isn't noted. */
#define _GNU_SOURCE
#include "clip.h"
#include "config.h"
#include "i18n.h"
#include "image.h"
#include "ui.h"
#include "util.h"

#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/extensions/XTest.h>
#include <X11/extensions/Xfixes.h>
#include <X11/keysym.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#define W 360
#define H 440
#define ROW 58
#define MAX_ITEMS 40
#define MAX_TEXT (1u << 20)
#define MAX_PNG (16u << 20)
enum { M_PASTE = 1, M_EDIT, M_PIN, M_DELETE, M_CLEAR };

typedef struct {
	int png, pinned, w, h;
	unsigned id;
	char *data;
	size_t len;
} Item;

static Display *dpy;
static UiWindow *win;
static Widget *view, *edit_btn, *clear_btn;
static Item items[MAX_ITEMS];
static int nitems, sel, shown;
static unsigned next_id = 1;
static UiBar bar;
static Atom a_me, a_show, a_clipboard, a_targets, a_secret, a_prop;
static int xfixes_event, have_xtest;
static int fetching, again;
static long fetch_at;
static char state_dir[PATH_MAX];

static void hide_list(void);

/* ---------- the items ---------- */

static void thumb_name(const Item *it, char *out, size_t n)
{
	snprintf(out, n, "#clip/%u", it->id);
}

static void item_free(Item *it)
{
	if (it->png) {
		char name[32];
		thumb_name(it, name, sizeof name);
		icons_forget(name);
	}
	free(it->data);
}

static void remove_at(int i)
{
	item_free(&items[i]);
	memmove(items + i, items + i + 1, sizeof *items * (size_t)(nitems - i - 1));
	nitems--;
}

/* a picture's thumbnail, and its size: 0 when it's a picture */
static int make_thumb(Item *it)
{
	Image img;
	char name[32];
	if (image_read(it->data, it->len, &img) != 0)
		return -1;
	it->w = img.w, it->h = img.h;
	image_straight(&img);
	int side = img.w > img.h ? img.w : img.h;   /* (in a square of its longer side: not stretched) */
	uint32_t *sq = side <= 8192 ? calloc((size_t)side * (size_t)side, 4) : NULL;
	if (sq) {
		int ox = (side - img.w) / 2, oy = (side - img.h) / 2;
		for (int y = 0; y < img.h; y++)
			memcpy(sq + (size_t)(y + oy) * (size_t)side + ox, img.px + (size_t)y * (size_t)img.w, (size_t)img.w * 4);
		thumb_name(it, name, sizeof name);
		icons_register(name, 48, sq, side, side);
		free(sq);
	}
	free(img.px);
	return 0;
}

/* something copied: to the top (what was already there moves up instead of being there twice) */
static void add(int png, const char *data, size_t len, int pinned)
{
	if (!len || len > (png ? MAX_PNG : MAX_TEXT))
		return;
	for (int i = 0; i < nitems; i++)
		if (items[i].png == png && items[i].len == len && !memcmp(items[i].data, data, len)) {
			Item it = items[i];
			it.pinned |= pinned;
			memmove(items + 1, items, sizeof *items * (size_t)i);
			items[0] = it;
			return;
		}
	if (nitems == MAX_ITEMS) {   /* (full: the oldest that isn't pinned goes) */
		int old = -1;
		for (int i = nitems - 1; i >= 0 && old < 0; i--)
			if (!items[i].pinned)
				old = i;
		if (old < 0)
			return;
		remove_at(old);
	}
	Item it = {.png = png, .pinned = pinned, .id = next_id++, .len = len};
	it.data = malloc(len + 1);
	if (!it.data)
		return;
	memcpy(it.data, data, len);
	it.data[len] = 0;
	if (png && make_thumb(&it) != 0) {   /* (not a picture after all) */
		free(it.data);
		return;
	}
	memmove(items + 1, items, sizeof *items * (size_t)nitems);
	items[0] = it;
	nitems++;
}

/* the pinned ones, as files in the state folder (written whole whenever they change) */
static void pins_save(void)
{
	DIR *d = opendir(state_dir);
	struct dirent *de;
	char p[PATH_MAX + 300];
	while (d && (de = readdir(d)))
		if (!strncmp(de->d_name, "pin-", 4)) {
			snprintf(p, sizeof p, "%s/%s", state_dir, de->d_name);
			unlink(p);
		}
	if (d)
		closedir(d);
	int k = 0;
	for (int i = nitems - 1; i >= 0; i--) {   /* (oldest first: read back in that order, the newest ends on top) */
		if (!items[i].pinned)
			continue;
		snprintf(p, sizeof p, "%s/pin-%03d.%s", state_dir, k++, items[i].png ? "png" : "txt");
		FILE *f = fopen(p, "wb");
		if (f) {
			fchmod(fileno(f), 0600);
			fwrite(items[i].data, 1, items[i].len, f);
			fclose(f);
		}
	}
}

static int by_name(const struct dirent **a, const struct dirent **b)
{
	return strcmp((*a)->d_name, (*b)->d_name);
}

static void pins_load(void)
{
	struct dirent **list = NULL;
	int n = scandir(state_dir, &list, NULL, by_name);
	for (int i = 0; i < n; i++) {
		const char *name = list[i]->d_name, *ext = strrchr(name, '.');
		if (!strncmp(name, "pin-", 4) && ext && (!strcmp(ext, ".txt") || !strcmp(ext, ".png"))) {
			char p[PATH_MAX + 300];
			snprintf(p, sizeof p, "%s/%s", state_dir, name);
			FILE *f = fopen(p, "rb");
			struct stat st;
			if (f && fstat(fileno(f), &st) == 0 && st.st_size > 0 && (size_t)st.st_size <= MAX_PNG) {
				char *buf = malloc((size_t)st.st_size);
				if (buf && fread(buf, 1, (size_t)st.st_size, f) == (size_t)st.st_size)
					add(!strcmp(ext, ".png"), buf, (size_t)st.st_size, 1);
				free(buf);
			}
			if (f)
				fclose(f);
		}
		free(list[i]);
	}
	free(list);
}

/* ---------- watching the clipboard ---------- */

static void fetch(void);

static void fetched(void)
{
	fetching = 0;
	if (again) {
		again = 0;
		fetch();
	}
	if (shown)
		ui_redraw(win);
}

static void got_png(const char *data, size_t len)
{
	if (data && len)
		add(1, data, len, 0);
	fetched();
}

static void got_text(const char *s, size_t len)
{
	int blank = 1;
	for (size_t i = 0; s && i < len && blank; i++)
		blank = s[i] == ' ' || s[i] == '\n' || s[i] == '\t' || s[i] == '\r';
	if (s && len && !blank) {
		add(0, s, len, 0);
		fetched();
	} else if (clip_paste_png(got_png) != 0)   /* (no text: a picture, perhaps) */
		fetched();
}

static void fetch(void)
{
	if (fetching && now_ms() - fetch_at < 6000) {   /* (one at a time; an answer that never came is given up) */
		again = 1;
		return;
	}
	fetching = 1, again = 0;
	fetch_at = now_ms();
	if (clip_paste_text(got_text) != 0)
		fetching = 0;
}

/* ---------- pasting ---------- */

static void send_paste(void *arg)
{
	(void)arg;
	KeyCode ctrl = XKeysymToKeycode(dpy, XK_Control_L), v = XKeysymToKeycode(dpy, XK_v);
	if (!have_xtest || !ctrl || !v)   /* (it's on the clipboard all the same: Ctrl+V by hand) */
		return;
	XTestFakeKeyEvent(dpy, ctrl, True, CurrentTime);
	XTestFakeKeyEvent(dpy, v, True, CurrentTime);
	XTestFakeKeyEvent(dpy, v, False, CurrentTime);
	XTestFakeKeyEvent(dpy, ctrl, False, CurrentTime);
	XFlush(dpy);
}

static void choose(int i)
{
	if (i < 0 || i >= nitems)
		return;
	Item it = items[i];   /* (to the top, as the newest copy) */
	memmove(items + 1, items, sizeof *items * (size_t)i);
	items[0] = it;
	if (it.png)
		clip_set_png(it.data, it.len);
	else
		clip_set_text(it.data);
	hide_list();
	/* (once the window it was for has the keyboard again) */
	ui_timer(150, send_paste, NULL);
}

/* a picture in the screenshot editor again, to be cropped and drawn on. What's copied there comes back as the newest */
static void edit(int i)
{
	if (i < 0 || i >= nitems || !items[i].png)
		return;
	int fd = memfd_create("picture", MFD_CLOEXEC);
	if (fd < 0)
		return;
	for (size_t at = 0; at < items[i].len;) {
		ssize_t n = write(fd, items[i].data + at, items[i].len - at);
		if (n <= 0) {
			close(fd);
			return;
		}
		at += (size_t)n;
	}
	lseek(fd, 0, SEEK_SET);
	hide_list();
	if (fork() == 0) {
		setsid();
		dup2(fd, STDIN_FILENO);   /* (it's what it reads) */
		execlp("deskpad-screenshot", "deskpad-screenshot", "--edit", (char *)NULL);
		_exit(127);
	}
	close(fd);
}

/* ---------- the list ---------- */

/* the order shown: the pinned ones first, then the rest, each newest first */
static int order(int *out)
{
	int n = 0;
	for (int pass = 0; pass < 2; pass++)
		for (int i = 0; i < nitems; i++)
			if (items[i].pinned == !pass)
				out[n++] = i;
	return n;
}

static int item_of(int row);

static void draw_view(Widget *wd, Surface *s)
{
	fill(s->pm, wd->x, wd->y, wd->w, wd->h, C_WINDOW);
	bevel(s->pm, wd->x, wd->y, wd->w, wd->h, BEVEL_SUNKEN);
	int ix = wd->x + 2, iy = wd->y + 2, iw = wd->w - 4, ih = wd->h - 4, ord[MAX_ITEMS], n = order(ord);
	BFont *f = ui_font(0);
	const int now = item_of(sel), can = now >= 0 && items[now].png;
	if (edit_btn->disabled != !can)   /* (only a picture can be) */
		edit_btn->disabled = !can, ui_damage(edit_btn);
	if (!n) {
		const char *t = _("Nothing has been copied yet.");
		font_draw(f, s, ix + (iw - font_width(f, t, -1)) / 2, iy + 30, C_GRAYTEXT, t, -1);
		return;
	}
	bar.vis = ih, bar.total = n * ROW, bar.line = ROW, bar.owner = wd;
	ui_bar_clamp(&bar);
	int has_bar = bar.total > bar.vis;
	if (has_bar)
		iw -= UI_SCROLL_W;
	draw_clip(s, ix, iy, iw, ih);
	int lh = font_height(f) + 1;
	for (int k = 0; k < n; k++) {
		const Item *it = &items[ord[k]];
		int y = iy + k * ROW - bar.first, hot = k == sel;
		if (y + ROW < iy || y > iy + ih)
			continue;
		if (hot)
			fill(s->pm, ix, y, iw, ROW - 1, C_SELECT);
		line(s->pm, ix, y + ROW - 1, ix + iw, y + ROW - 1, C_FACE);
		RGB ink = hot ? C_SELTEXT : C_TEXT;
		int tx = ix + 8, tw = iw - 16 - (it->pinned ? 14 : 0);
		if (it->pinned) {   /* (a pin: its head and its point) */
			int px = ix + iw - 16, py = y + 8;
			fill(s->pm, px, py, 7, 5, hot ? C_SELTEXT : (RGB){200, 40, 40});
			line(s->pm, px + 3, py + 5, px + 3, py + 10, ink);
		}
		if (it->png) {
			char name[32], t[80];
			thumb_name(it, name, sizeof name);
			Picture p = icons_lookup(name, 48);
			int ty = y + (ROW - 48) / 2;
			if (p) {   /* (on white with a gray edge, whatever is selected: a picture's own colours) */
				int big = it->w > it->h ? it->w : it->h, pw = it->w * 48 / big, ph = it->h * 48 / big;
				pw = pw < 1 ? 1 : pw, ph = ph < 1 ? 1 : ph;
				int px = tx + (48 - pw) / 2, py = ty + (48 - ph) / 2;
				fill(s->pm, px - 1, py - 1, pw + 2, ph + 2, C_SHADOW);
				fill(s->pm, px, py, pw, ph, C_WINDOW);
				icons_draw(s, p, tx, ty, 48);
			}
			snprintf(t, sizeof t, _("Picture, %d x %d"), it->w, it->h);
			font_draw_fit(f, s, tx + 58, y + (ROW - lh) / 2 + font_ascent(f), tw - 58, ink, t);
		} else {
			const char *p = it->data + strspn(it->data, " \t\r\n");
			int lines = 0;   /* (its first three lines, each cut to fit, in the middle of the row) */
			for (const char *q = p; lines < 3 && *q; lines++) {
				q += strcspn(q, "\n");
				q += strspn(q, " \t\r\n");
			}
			int ty = y + (ROW - 1 - lines * lh) / 2;
			for (int l = 0; l < lines; l++) {
				size_t ll = strcspn(p, "\n");
				char buf[400];
				snprintf(buf, sizeof buf, "%.*s", (int)(ll < 390 ? ll : 390), p);
				for (char *c = buf; *c; c++)
					if (*c == '\t' || *c == '\r')
						*c = ' ';
				font_draw_fit(f, s, tx, ty + l * lh + font_ascent(f), tw, ink, buf);
				p += ll;
				p += strspn(p, " \t\r\n");
			}
		}
	}
	draw_unclip(s);
	if (has_bar)
		ui_scrollbar(s->pm, wd->x + wd->w - 2 - UI_SCROLL_W, iy, ih, bar.first, bar.vis, bar.total);
}

static void keep_in_view(void)
{
	if (sel * ROW < bar.first)
		bar.first = sel * ROW;
	if ((sel + 1) * ROW > bar.first + bar.vis)
		bar.first = (sel + 1) * ROW - bar.vis;
}

static int item_of(int row)
{
	int ord[MAX_ITEMS], n = order(ord);
	return row >= 0 && row < n ? ord[row] : -1;
}

static void pin_toggle(int row)
{
	int i = item_of(row);
	if (i < 0)
		return;
	items[i].pinned = !items[i].pinned;
	pins_save();
	int ord[MAX_ITEMS], n = order(ord);   /* (the row it went to stays the chosen one) */
	for (int k = 0; k < n; k++)
		if (ord[k] == i)
			sel = k;
	keep_in_view();
	ui_redraw(win);
}

static void delete_row(int row)
{
	int i = item_of(row);
	if (i < 0)
		return;
	int was = items[i].pinned;
	remove_at(i);
	if (was)
		pins_save();
	if (sel >= nitems)
		sel = nitems ? nitems - 1 : 0;
	ui_redraw(win);
}

static void clear_all(void)   /* (the pinned ones stay, as Windows' "Clear all" leaves them) */
{
	for (int i = nitems - 1; i >= 0; i--)
		if (!items[i].pinned)
			remove_at(i);
	sel = 0;
	bar.first = 0;
	ui_redraw(win);
}

static void menu_chosen(UiWindow *uw, int id)
{
	(void)uw;
	switch (id) {
	case M_PASTE: choose(item_of(sel)); break;
	case M_EDIT: edit(item_of(sel)); break;
	case M_PIN: pin_toggle(sel); break;
	case M_DELETE: delete_row(sel); break;
	case M_CLEAR: clear_all(); break;
	}
}

static int view_event(Widget *wd, XEvent *e)
{
	static int on_bar, pressed = -1;
	int iy = wd->y + 2, ih = wd->h - 4, n = nitems, has_bar = n * ROW > ih;
	if (e->type == MotionNotify) {
		if (on_bar)
			ui_bar_motion(&bar, e->xmotion.y - iy);
		return 1;
	}
	if (e->type == ButtonRelease) {
		if (on_bar)
			ui_bar_release(&bar);
		else if (e->xbutton.button == Button1 && e->xbutton.y >= iy && e->xbutton.y < iy + ih) {
			int row = (e->xbutton.y - iy + bar.first) / ROW;
			if (row == pressed && row >= 0 && row < n)
				choose(item_of(row));
		}
		on_bar = 0, pressed = -1;
		return 1;
	}
	if (e->type != ButtonPress)
		return 0;
	int b = (int)e->xbutton.button;
	int row = e->xbutton.y >= iy && e->xbutton.y < iy + ih ? (e->xbutton.y - iy + bar.first) / ROW : -1;
	if (b == Button4 || b == Button5) {
		bar.first += b == Button4 ? -ROW : ROW;
		ui_bar_clamp(&bar);
		ui_damage(wd);
		return 1;
	}
	if (has_bar && e->xbutton.x >= wd->x + wd->w - 2 - UI_SCROLL_W) {
		if (b == Button1) {
			on_bar = 1;
			ui_bar_press(&bar, e->xbutton.y - iy, ih);
		}
		return 1;
	}
	if (row < 0 || row >= n)
		return 1;
	sel = row;
	ui_damage(wd);
	if (b == Button1)
		pressed = row;
	else if (b == Button3) {
		int i = item_of(row);
		UiMenuItem m[] = {{.label = _("Paste"), .id = M_PASTE, .bold = 1},
		                  {.label = C_("a picture", "Edit"), .id = M_EDIT, .disabled = i < 0 || !items[i].png},
		                  {.label = i >= 0 && items[i].pinned ? _("Unpin") : _("Pin"), .id = M_PIN},
		                  {.label = _("Delete"), .id = M_DELETE},
		                  {.separator = 1},
		                  {.label = _("Clear All"), .id = M_CLEAR}};
		ui_menu(win, m, 6, e->xbutton.x_root, e->xbutton.y_root, menu_chosen);
	}
	return 1;
}

static int on_key(UiWindow *uw, KeySym sym, unsigned state)
{
	(void)uw;
	int n = nitems;
	switch (sym) {
	case XK_Escape: hide_list(); return 1;
	case XK_Up: sel = sel > 0 ? sel - 1 : 0; break;
	case XK_Down: sel = sel < n - 1 ? sel + 1 : sel; break;
	case XK_Home: sel = 0; break;
	case XK_End: sel = n ? n - 1 : 0; break;
	case XK_Page_Up: sel = sel > 5 ? sel - 5 : 0; break;
	case XK_Page_Down: sel = sel + 5 < n ? sel + 5 : n ? n - 1 : 0; break;
	case XK_Return:
	case XK_KP_Enter: choose(item_of(sel)); return 1;
	case XK_Delete: delete_row(sel); return 1;
	case XK_e:
	case XK_E:
		if (state & Mod1Mask)
			return 0;
		edit(item_of(sel));
		return 1;
	case XK_p:
	case XK_P:
		if (state & Mod1Mask)
			return 0;   /* (Alt+P: an access key's) */
		pin_toggle(sel);
		return 1;
	default: return 0;
	}
	keep_in_view();
	ui_damage(view);
	return 1;
}

static void edit_clicked(Widget *w)
{
	(void)w;
	edit(item_of(sel));
}

static void clear_clicked(Widget *w)
{
	(void)w;
	clear_all();
}

/* ---------- showing and hiding ---------- */

static void hide_list(void)
{
	if (!shown)
		return;
	shown = 0;
	XWithdrawWindow(dpy, win->xwin, DefaultScreen(dpy));
	XFlush(dpy);
}

static void show_list(void)
{
	Window r, c;
	int rx, ry, x, y, sw, sh;
	unsigned mask;
	XQueryPointer(dpy, DefaultRootWindow(dpy), &r, &c, &rx, &ry, &x, &y, &mask);
	rx = dlx(rx), ry = dlx(ry);
	ui_screen_size(&sw, &sh);
	x = rx + 12, y = ry + 12;
	if (x + W + 8 > sw)
		x = sw - W - 8;
	if (y + H + 60 > sh)
		y = sh - H - 60;
	XSizeHints *hints = XAllocSizeHints();
	if (hints) {   /* (where it's asked to be, by the pointer: the window manager lets it) */
		hints->flags = USPosition | PPosition | PMinSize | PMaxSize;
		hints->x = dpx(x), hints->y = dpx(y);
		hints->min_width = hints->max_width = W, hints->min_height = hints->max_height = H;
		ui_set_size_hints(win, hints);
		XFree(hints);
	}
	XMoveWindow(dpy, win->xwin, dpx(x < 0 ? 0 : x), dpx(y < 0 ? 0 : y));
	sel = 0;
	bar.first = 0;
	shown = 1;
	win->focus = view;
	ui_show(win);
	XRaiseWindow(dpy, win->xwin);
	ui_redraw(win);
}

static int hook(XEvent *e)
{
	if (e->type == xfixes_event + XFixesSelectionNotify) {
		XFixesSelectionNotifyEvent *n = (XFixesSelectionNotifyEvent *)e;
		/* (what it offers asked first: a secret is left alone) */
		if (n->selection == a_clipboard && n->owner != None)
			XConvertSelection(dpy, a_clipboard, a_targets, a_prop, win->xwin, CurrentTime);
		return 1;
	}
	if (e->type == SelectionNotify && e->xselection.requestor == win->xwin) {
		int secret = 0;
		if (e->xselection.property != None) {
			Atom type;
			int fmt;
			unsigned long n = 0, left;
			unsigned char *v = NULL;
			if (XGetWindowProperty(dpy, win->xwin, a_prop, 0, 256, True, AnyPropertyType, &type, &fmt, &n, &left, &v) ==
			        Success &&
			    v && fmt == 32)
				for (unsigned long i = 0; i < n && !secret; i++)
					secret = ((Atom *)v)[i] == a_secret;
			if (v)
				XFree(v);
		}
		if (!secret)
			fetch();
		return 1;
	}
	if (e->type == ClientMessage && e->xclient.message_type == a_show) {
		if (shown)
			hide_list();
		else
			show_list();
		return 1;
	}
	if (e->type == SelectionClear && e->xselectionclear.selection == a_me) {   /* (another took our place) */
		ui_quit();
		return 1;
	}
	/* (the keyboard gone elsewhere: the list goes, as a menu would) */
	if (e->type == FocusOut && shown && e->xfocus.window == win->xwin && e->xfocus.mode == NotifyNormal &&
	    e->xfocus.detail != NotifyInferior)
		hide_list();
	return clip_event(e);
}

static void closed(UiWindow *uw)   /* (its close button hides it: it goes on noting what's copied) */
{
	(void)uw;
	hide_list();
}

int main(int argc, char **argv)
{
	signal(SIGPIPE, SIG_IGN);
	signal(SIGCHLD, SIG_IGN);   /* (the editor's its own from when it's started) */
	int want_show = argc > 1 && !strcmp(argv[1], "--show");
	ui_set_class("deskpad-clipboard");
	if (ui_init()) {
		fprintf(stderr, "deskpad-clipboard: can't open the display\n");
		return 1;
	}
	dpy = ui_display();
	a_me = XInternAtom(dpy, "_DESKPAD_CLIPBOARD", False);
	a_show = XInternAtom(dpy, "_DESKPAD_CLIPBOARD_SHOW", False);
	a_clipboard = XInternAtom(dpy, "CLIPBOARD", False);
	a_targets = XInternAtom(dpy, "TARGETS", False);
	a_secret = XInternAtom(dpy, "x-kde-passwordManagerHint", False);
	a_prop = XInternAtom(dpy, "_DESKPAD_CLIPBOARD_TARGETS", False);
	Window running = XGetSelectionOwner(dpy, a_me);
	if (running != None) {   /* (one's already noting: it's the one that shows) */
		if (want_show) {
			XEvent e = {0};
			e.xclient.type = ClientMessage;
			e.xclient.window = running;
			e.xclient.message_type = a_show;
			e.xclient.format = 32;
			XSendEvent(dpy, running, False, NoEventMask, &e);
			XSync(dpy, False);
		}
		return 0;
	}
	const char *st = getenv("XDG_STATE_HOME"), *home = getenv("HOME");
	if (st && *st)
		snprintf(state_dir, sizeof state_dir, "%s/deskpad/clipboard", st);
	else
		snprintf(state_dir, sizeof state_dir, "%s/.local/state/deskpad/clipboard", home ? home : "");
	config_make_dirs(state_dir, 0755, 0700);

	win = ui_window(_("Clipboard"), W, H, 1);
	if (!win)
		return 1;
	win->on_close = closed;
	win->on_key = on_key;
	view = ui_add(win, UI_CUSTOM, 6, 6, W - 12, H - 12 - 57, "");
	view->draw = draw_view;
	view->event = view_event;
	const char *ed = C_("a picture", "Edit"), *all = _("Clear All");
	int bw = 88, ew = ui_text_w(ed, 0) + 16, aw = ui_text_w(all, 0) + 16;   /* (as wide as the longer of the two words needs) */
	bw = ew > bw ? ew : bw, bw = aw > bw ? aw : bw;
	ui_add(win, UI_LABEL, 8, H - 56, W - 24 - bw, 52, _("Enter pastes. E edits a picture, P pins or unpins, Delete removes. Pinned items are kept."));
	edit_btn = ui_add(win, UI_BUTTON, W - 8 - bw, H - 57, bw, 23, ed);
	edit_btn->on_change = edit_clicked;
	clear_btn = ui_add(win, UI_BUTTON, W - 8 - bw, H - 30, bw, 23, all);
	clear_btn->on_change = clear_clicked;
	XSetSelectionOwner(dpy, a_me, win->xwin, CurrentTime);
	XWindowAttributes wa;
	if (XGetWindowAttributes(dpy, win->xwin, &wa))   /* (told when the keyboard leaves it, besides what it's told) */
		XSelectInput(dpy, win->xwin, wa.your_event_mask | FocusChangeMask);
	int err;
	if (!XFixesQueryExtension(dpy, &xfixes_event, &err)) {
		fprintf(stderr, "deskpad-clipboard: the X server has no XFIXES: the clipboard can't be watched\n");
		return 1;
	}
	XFixesSelectSelectionInput(dpy, win->xwin, a_clipboard, XFixesSetSelectionOwnerNotifyMask);
	int ev, major, minor;
	have_xtest = XTestQueryExtension(dpy, &ev, &err, &major, &minor);
	clip_init(dpy);
	ui_event_hook(hook);
	pins_load();
	if (XGetSelectionOwner(dpy, a_clipboard) != None)   /* (what's on it now is the first of the history) */
		XConvertSelection(dpy, a_clipboard, a_targets, a_prop, win->xwin, CurrentTime);
	if (want_show)
		show_list();
	ui_run();
	return 0;
}
