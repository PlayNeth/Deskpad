/* The taskbar: drawn, along the bottom or a side, and on each further monitor. */
#include "taskbar_internal.h"

#include <stdio.h>
#include <time.h>

#define TASK_MAX_W 160

void tb_clock_text(char *out, size_t n)
{
	time_t t = time(NULL);
	struct tm tm;
	localtime_r(&t, &tm);
	(settings.clock_seconds ? i18n_clock_seconds : i18n_clock)(out, n, &tm, settings.clock_24h);
}

/* room for the clock's text whatever its digits are, so it doesn't move, nor what's beside it, as they change */
static int clock_text_w(const char *clk)
{
	char wide[40];
	int most = 0, w = 0;
	for (char c = '0'; c <= '9'; c++)
		if (font_width(font, &c, 1) > w)
			w = font_width(font, &c, 1), most = c;
	snprintf(wide, sizeof wide, "%s", clk);
	for (char *p = wide; *p; p++)
		if (*p >= '0' && *p <= '9')
			*p = (char)most;
	return font_width(font, wide, -1);
}

static int clock_x, clock_y, clock_w, clock_h;   /* (where its text is, as the bar was last drawn; no width: it isn't there) */

static void draw_clock(const char *clk)
{
	font_draw_fit(font, &tb_buf, clock_x, clock_y + (clock_h - font_height(font)) / 2 + font_ascent(font), clock_w, C_TEXT, clk);
}

void tb_clock_changed(const char *now)
{
	size_t i = 0;   /* (the same but for its digits: it's as wide as it was) */
	while (now[i] && (now[i] == tb_shown_clock[i] ||
	                  (now[i] >= '0' && now[i] <= '9' && tb_shown_clock[i] >= '0' && tb_shown_clock[i] <= '9')))
		i++;
	int same = !now[i] && !tb_shown_clock[i], hidden = !settings.show_clock || (settings.auto_hide && tb_hidden);
	if (!settings.clock_seconds || !same || !clock_w || !tb_bar || hidden) {
		if (hidden)   /* (nothing of it's to be seen: it's drawn when it is) */
			snprintf(tb_shown_clock, sizeof tb_shown_clock, "%s", now);
		else
			taskbar_draw();
		return;
	}
	snprintf(tb_shown_clock, sizeof tb_shown_clock, "%s", now);
	draw_at(0, 0, wm_pct);
	fill(tb_buf.pm, clock_x, clock_y, clock_w, clock_h, C_FACE);
	draw_clock(now);
	draw_at_end();
	wm_present_part(&tb_buf, tb_bar, tb_is_vertical() ? TASKBAR_SIDE_W : taskbar_mon()->w, wm_px(clock_x), wm_px(clock_y),
	                wm_px(clock_x + clock_w) - wm_px(clock_x), wm_px(clock_y + clock_h) - wm_px(clock_y));
}

/* a toolbar's start: an etched line, then the raised grip */
static int grip(Pixmap pm, int x, int by)
{
	line(pm, x, by + 1, x, by + TASK_H - 2, C_SHADOW);
	line(pm, x + 1, by + 1, x + 1, by + TASK_H - 2, C_HILIGHT);
	bevel(pm, x + 3, by + 2, 3, TASK_H - 4, BEVEL_THIN_OUT);
	return x + 9;
}

/* a window's taskbar icon: its own, the theme's, else a little window */
void tb_task_icon(Client *c, int x, int y)
{
	Picture p = c->icon ? c->icon : c->theme_icon;
	if (p) {
		icons_draw(&tb_buf, p, x, y, 16);
		return;
	}
	fill(tb_buf.pm, x, y, 16, 16, C_WINDOW);
	bevel(tb_buf.pm, x, y, 16, 16, BEVEL_THIN_OUT);
	fill(tb_buf.pm, x + 1, y + 1, 14, 3, c == active ? C_ACTIVE1 : C_INACTIVE1);
}

static void draw_sub_bars(void)
{
	for (int s = 0; s < tb_nsub_bars; s++) {
		SubBar *sb = &tb_sub_bars[s];
		if (!sb->w)
			continue;
		draw_at(0, 0, wm_pct);   /* (drawn in logical pixels: the text size's) */
		int lbw = wm_lg(sb->bw), lbh = wm_lg(sb->bh);
		surface_ensure(&sb->buf, lbw, lbh);
		sb->buf.mirror = wm_rtl;   /* (right to left: its buttons from the right) */
		Pixmap pm = sb->buf.pm;
		fill(pm, 0, 0, lbw, lbh, C_FACE);
		line(pm, 0, 0, lbw - 1, 0, C_LIGHT);
		line(pm, 0, 1, lbw - 1, 1, C_HILIGHT);
		int n = 0;
		for (Client *c = clients; c; c = c->next)
			if (client_on_desktop(c, cur_desktop) && monitor_of(c) == sb->mon)
				n++;
		int x = 4, avail = lbw - 8, bw = n ? avail / n : 0;
		if (bw > TASK_MAX_W)
			bw = TASK_MAX_W;
		sb->nt = 0;
		for (Client *c = clients; c && sb->nt < 64 && bw >= 24; c = c->next) {
			if (!client_on_desktop(c, cur_desktop) || monitor_of(c) != sb->mon)
				continue;
			int down = (c == active && !c->iconic);
			int w = bw - 3;
			if (down) {
				dither(pm, x, TOP_PAD, w, TASK_H);
				bevel(pm, x, TOP_PAD, w, TASK_H, BEVEL_PRESSED);
			} else
				bevel(pm, x, TOP_PAD, w, TASK_H, BEVEL_RAISED);
			if (c->attention)   /* (it wants to be looked at: in the title bar's colour) */
				fill(pm, x + 2, TOP_PAD + 2, w - 4, TASK_H - 4, C_ACTIVE1);
			Picture p = c->icon ? c->icon : c->theme_icon;
			if (p)
				icons_draw(&sb->buf, p, x + 4 + down, TOP_PAD + 3 + down, 16);
			BFont *tf = down ? font_bold : font;
			font_draw_fit(tf, &sb->buf, x + 24 + down, TOP_PAD + (TASK_H - font_height(tf)) / 2 + font_ascent(tf) + down,
			              w - 30, c->attention ? C_CAPTEXT : C_TEXT, c->title);
			sb->t[sb->nt] = c;
			sb->tx[sb->nt] = x;
			sb->tw[sb->nt] = w;
			sb->nt++;
			x += bw;
		}
		draw_at_end();
		wm_present(&sb->buf, sb->w, sb->bw, sb->bh);
	}
}

static void draw_vertical(void)
{
	draw_at(0, 0, wm_pct);   /* (drawn in logical pixels: the text size's) */
	int bw = L_TASKBAR_SIDE_W, bh = wm_lg(taskbar_mon()->h);
	surface_ensure(&tb_buf, bw, bh);
	tb_buf.mirror = wm_rtl;
	Pixmap pm = tb_buf.pm;
	fill(pm, 0, 0, bw, bh, C_FACE);
	if ((settings.tb_edge == EDGE_LEFT) != wm_rtl) {   /* (its edge toward the desktop, on whichever side it's drawn) */
		line(pm, bw - 2, 0, bw - 2, bh - 1, C_SHADOW);
		line(pm, bw - 1, 0, bw - 1, bh - 1, C_DKSHADOW);
	} else {
		line(pm, 0, 0, 0, bh - 1, C_LIGHT);
		line(pm, 1, 0, 1, bh - 1, C_HILIGHT);
	}
	int y = 4, ix = 4, iw = bw - 8;
	bevel(pm, ix, y, iw, TASK_H, tb_start_down ? BEVEL_PRESSED : BEVEL_RAISED);
	icons_show(&tb_buf, "deskpad", ix + 4 + tb_start_down, y + 4 + tb_start_down, 16);
	font_draw_fit(font_bold, &tb_buf, ix + 22 + tb_start_down, y + (TASK_H - font_height(font_bold)) / 2 + font_ascent(font_bold) + tb_start_down,
	              iw - 24, C_TEXT, _("Start"));
	y += TASK_H + 6;
	tb_pager_x0 = tb_pager_x1 = tb_pager_y0 = tb_pager_y1 = -1;
	if (num_desktops > 1) {
		tb_pager_x0 = ix;
		tb_pager_x1 = ix + iw;
		tb_pager_y0 = y;
		int pw = iw / num_desktops;
		if (pw < 14)
			pw = 14;
		for (int d = 0; d < num_desktops && ix + d * pw + pw <= bw - 2; d++) {
			int down = d == cur_desktop;
			int px = ix + d * pw;
			if (down)
				dither(pm, px, y, pw - 1, 18);
			bevel(pm, px, y, pw - 1, 18, down ? BEVEL_PRESSED : BEVEL_RAISED);
			char num[16];
			snprintf(num, sizeof num, "%d", d + 1);
			int tw = font_width(down ? font_bold : font, num, -1);
			font_draw(down ? font_bold : font, &tb_buf, px + (pw - 1 - tw) / 2 + down,
			          y + (18 - font_height(font)) / 2 + font_ascent(font) + down, C_TEXT, num, -1);
		}
		tb_pager_y1 = y + 18;
		y += 24;
	}
	char clk[40];
	tb_clock_text(clk, sizeof clk);
	snprintf(tb_shown_clock, sizeof tb_shown_clock, "%s", clk);
	int bot = bh - 4;
	clock_w = 0;
	if (settings.show_clock) {
		bot -= 22;
		bevel(pm, ix, bot, iw, 20, BEVEL_THIN_IN);
		int tw = clock_text_w(clk);
		clock_x = ix + (iw - tw > 8 ? (iw - tw) / 2 : 4), clock_w = iw - tw > 8 ? tw : iw - 8;
		clock_y = bot + 1, clock_h = 18;
		draw_clock(clk);
		tb_clock_x0 = ix, tb_clock_x1 = ix + iw, tb_clock_y0 = bot;
		bot -= 4;
	} else
		tb_clock_x0 = tb_clock_x1 = -1;
	tb_ngroups = 0;
	tb_ntasks = 0;
	for (Client *c = clients; c && tb_ntasks < 256 && y + TASK_H <= bot; c = c->next) {
		if (!client_on_desktop(c, cur_desktop))
			continue;
		int down = (c == active && !c->iconic) || c == tb_pressed_task;
		if (down) {
			if (c == active && !c->iconic && c != tb_pressed_task)
				dither(pm, ix, y, iw, TASK_H);
			bevel(pm, ix, y, iw, TASK_H, BEVEL_PRESSED);
		} else
			bevel(pm, ix, y, iw, TASK_H, BEVEL_RAISED);
		if (c->attention)
			fill(pm, ix + 2, y + 2, iw - 4, TASK_H - 4, C_ACTIVE1);
		tb_task_icon(c, ix + 3 + down, y + 3 + down);
		BFont *tf = (c == active && !c->iconic) ? font_bold : font;
		int tw = iw - 24;
		font_draw_fit(tf, &tb_buf, ix + 22 + down, y + (TASK_H - font_height(tf)) / 2 + font_ascent(tf) + down, tw,
		              c->attention ? C_CAPTEXT : C_TEXT, c->title);
		tb_tasks[tb_ntasks].c = c;
		tb_tasks[tb_ntasks].x = ix, tb_tasks[tb_ntasks].y = y, tb_tasks[tb_ntasks].w = iw, tb_tasks[tb_ntasks].h = TASK_H;
		tb_tasks[tb_ntasks].cut = font_width(tf, c->title, -1) > tw;
		tb_ntasks++;
		y += TASK_H + 3;
	}
	draw_at_end();
	wm_present(&tb_buf, tb_bar, TASKBAR_SIDE_W, taskbar_mon()->h);
	if (wm_rtl)   /* (the tray's icons, placed mirrored for the bar along the bottom, would land on this one's buttons) */
		tray_hide();
	draw_sub_bars();
}

static void draw_horizontal(int lsw);

void taskbar_draw(void)
{
	if (!tb_bar)
		return;
	if (settings.auto_hide && tb_hidden) {
		int x, y, w, h;
		tb_bar_rect(&x, &y, &w, &h);
		surface_ensure(&tb_buf, w, h);
		fill(tb_buf.pm, 0, 0, w, h, C_SHADOW);
		XCopyArea(dpy, tb_buf.pm, tb_bar, draw_gc(), 0, 0, (unsigned)w, (unsigned)h, 0, 0);
		draw_sub_bars();
		return;
	}
	if (tb_is_vertical()) {
		draw_vertical();
		return;
	}
	draw_at(0, 0, wm_pct);   /* (drawn in logical pixels: the text size's) */
	draw_horizontal(wm_lg(taskbar_mon()->w));
	draw_at_end();
	wm_present(&tb_buf, tb_bar, taskbar_mon()->w, TASKBAR_H);
	draw_sub_bars();
}

static void draw_horizontal(int lsw)
{
	surface_ensure(&tb_buf, lsw, L_TASKBAR_H);
	tb_buf.mirror = wm_rtl;   /* (right to left: Start at the right end, the clock at the left, as Arabic Windows has it) */
	Pixmap pm = tb_buf.pm;
	fill(pm, 0, 0, lsw, L_TASKBAR_H, C_FACE);
	if (settings.tb_edge == EDGE_TOP) {
		line(pm, 0, L_TASKBAR_H - 2, lsw - 1, L_TASKBAR_H - 2, C_SHADOW);
		line(pm, 0, L_TASKBAR_H - 1, lsw - 1, L_TASKBAR_H - 1, C_DKSHADOW);
	} else {
		line(pm, 0, 0, lsw - 1, 0, C_LIGHT);
		line(pm, 0, 1, lsw - 1, 1, C_HILIGHT);
	}
	int by = settings.tb_edge == EDGE_TOP ? 2 : TOP_PAD;

	/* Start */
	bevel(pm, 2, by, START_W, TASK_H, tb_start_down ? BEVEL_PRESSED : BEVEL_RAISED);
	icons_show(&tb_buf, "deskpad", 5 + tb_start_down, by + 4 + tb_start_down, 16);
	font_draw(font_bold, &tb_buf, 25 + tb_start_down, by + (TASK_H - font_height(font_bold)) / 2 + font_ascent(font_bold) + tb_start_down,
	          C_TEXT, _("Start"), -1);

	/* the notification area: sunken, tray icons, the clock, then the Action Center's icon */
	char clk[40];
	tb_clock_text(clk, sizeof clk);
	snprintf(tb_shown_clock, sizeof tb_shown_clock, "%s", clk);
	int room = settings.show_clock ? clock_text_w(clk) + 22 : 0, icons_w = tray_width();   /* (the clock's) */
	int tail_w = tray_tail_width() ? tray_tail_width() + (room ? 4 : 8) : 0;
	int area_w = room + tail_w + (icons_w ? icons_w + (room ? 4 : 8) : 0);
	int right = lsw - DESK_W - 2;   /* (the show desktop button takes the far right) */
	int area_x = right - area_w, clock_r = right - tail_w;
	tb_area_right = right;
	tb_clock_x0 = room ? clock_r - room : -1, tb_clock_x1 = clock_r, tb_clock_y0 = 0;
	clock_x = clock_r - room + 11, clock_w = room ? room - 22 : 0, clock_y = by + 1, clock_h = TASK_H - 2;
	if (area_w) {   /* (no clock and no icons: no notification area at all) */
		bevel(pm, area_x, by, area_w, TASK_H, BEVEL_THIN_IN);
		if (room)
			draw_clock(clk);
	} else
		area_x = right;

	/* virtual desktop pager (shown when > 1 desktop) */
	tb_pager_x0 = tb_pager_x1 = tb_pager_y0 = tb_pager_y1 = -1;
	int tasks_end = area_x - 4;
	if (num_desktops > 1) {
		int pw = 20, total_pw = num_desktops * pw + 2;
		tb_pager_x0 = area_x - 6 - total_pw;
		tb_pager_x1 = area_x - 6;
		tb_pager_y0 = by;
		tb_pager_y1 = by + TASK_H;
		tasks_end = tb_pager_x0 - 4;
		for (int d = 0; d < num_desktops; d++) {
			int px = tb_pager_x0 + d * pw, down = d == cur_desktop;
			if (down)
				dither(pm, px, by, pw - 2, TASK_H);
			bevel(pm, px, by, pw - 2, TASK_H, down ? BEVEL_PRESSED : BEVEL_RAISED);
			char num[16];
			snprintf(num, sizeof num, "%d", d + 1);
			BFont *pf = down ? font_bold : font;
			int tw = font_width(pf, num, -1);
			font_draw(pf, &tb_buf, px + (pw - 2 - tw) / 2 + down,
			          by + (TASK_H - font_height(pf)) / 2 + font_ascent(pf) + down, C_TEXT, num, -1);
		}
	}

	/* show desktop: a narrow button against the right edge, split from the clock by an etched line */
	int dx = lsw - DESK_W;
	line(pm, dx - 1, by, dx - 1, by + TASK_H - 1, C_SHADOW);
	line(pm, dx, by, dx, by + TASK_H - 1, C_HILIGHT);
	if (tb_desk_pressed && tb_desk_hover)
		bevel(pm, dx + 1, by, DESK_W - 1, TASK_H, BEVEL_THIN_IN);
	else if (tb_desk_hover)
		bevel(pm, dx + 1, by, DESK_W - 1, TASK_H, BEVEL_THIN_OUT);
	tray_place(area_x + (room || !tail_w ? 4 : 6), by + 3, right - tail_w + (room ? 0 : 4));

	if (settings.modern) {   /* a button per program, pinned ones first */
		tb_ntasks = 0;
		tb_draw_groups(pm, 2 + START_W + 8, tasks_end, by);
		return;
	}

	/* classic: Quick Launch, its own toolbar after Start, when anything is pinned */
	tb_ngroups = 0;
	int x = grip(pm, 2 + START_W + 4, by);
	int idx[MAX_PINNED], nql = tb_npinned && settings.show_quick_launch ? tb_ql_visible(idx) : 0;
	tb_ql_x = x;
	for (int i = 0; i < nql; i++) {
		const char *name = NULL, *cmd = NULL, *icon = NULL;
		apps_find(tb_pinned[idx[i]], &name, &cmd, &icon);
		int down = i == tb_ql_pressed && i == tb_ql_hover;
		if (down)
			bevel(pm, x, by, QL_W, TASK_H, BEVEL_THIN_IN);
		else if (i == tb_ql_hover)   /* flat until the pointer is over it, as Windows' toolbars */
			bevel(pm, x, by, QL_W, TASK_H, BEVEL_THIN_OUT);
		MenuItem it = {.icon_name = icon, .icon = MENU_ICON_APP};
		menu_draw_icon(&it, &tb_buf, x + (QL_W - 16) / 2 + down, by + (TASK_H - 16) / 2 + down);
		x += QL_W;
	}
	if (nql)
		x = grip(pm, x + 3, by);

	/* one button per window on the current desktop, as wide as fits (up to 160) */
	int n = 0;
	for (Client *c = clients; c; c = c->next)
		if (client_on_desktop(c, cur_desktop))
			n++;
	int avail = tasks_end - x;
	int bw = n ? avail / n : 0;
	if (bw > TASK_MAX_W)
		bw = TASK_MAX_W;
	tb_ntasks = 0;
	for (Client *c = clients; c && tb_ntasks < 256 && bw >= 24; c = c->next) {
		if (!client_on_desktop(c, cur_desktop))
			continue;
		int down = (c == active && !c->iconic) || c == tb_pressed_task;
		int w = bw - 3;
		if (down) {
			if (c == active && !c->iconic && c != tb_pressed_task)
				dither(pm, x, by, w, TASK_H);
			bevel(pm, x, by, w, TASK_H, BEVEL_PRESSED);
		} else {
			bevel(pm, x, by, w, TASK_H, BEVEL_RAISED);
		}
		if (c->attention)
			fill(pm, x + 2, by + 2, w - 4, TASK_H - 4, C_ACTIVE1);
		tb_task_icon(c, x + 4 + down, by + 3 + down);
		BFont *tf = (c == active && !c->iconic) ? font_bold : font;
		int tw = w - 30;
		font_draw_fit(tf, &tb_buf, x + 24 + down, by + (TASK_H - font_height(tf)) / 2 + font_ascent(tf) + down, tw,
		              c->attention ? C_CAPTEXT : C_TEXT, c->title);
		tb_tasks[tb_ntasks].c = c;
		tb_tasks[tb_ntasks].x = x, tb_tasks[tb_ntasks].y = by, tb_tasks[tb_ntasks].w = w, tb_tasks[tb_ntasks].h = TASK_H;
		tb_tasks[tb_ntasks].cut = font_width(tf, c->title, -1) > tw;
		tb_ntasks++;
		x += bw;
	}
}
