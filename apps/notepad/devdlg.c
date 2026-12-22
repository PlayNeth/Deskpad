/* Developer mode's settings and dialogs: each language's commands to compile, build and run (Geany's way of
 * writing them: %f the file, %e its name without its extension, %d its folder; kept in notepad.conf only where
 * they differ from these), Build Settings to change them (with the tools found on this system), New from Template
 * (Deskpad's templates, and the files in ~/.local/share/deskpad/templates), and a little box asking for a name. */
#define _GNU_SOURCE
#include "notepad.h"
#include "browse.h"
#include "config.h"
#include "i18n.h"

#include <X11/Xutil.h>
#include <dirent.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* ---------- the commands ---------- */

static const char *const defaults[NLANG][3] = {
    [LANG_TEXT] = {"", "", ""},
    [LANG_C] = {"gcc -Wall -c \"%f\"", "gcc -Wall -O2 -o \"%e\" \"%f\"", "\"./%e\""},
    [LANG_CPP] = {"g++ -Wall -c \"%f\"", "g++ -Wall -O2 -o \"%e\" \"%f\"", "\"./%e\""},
    [LANG_PYTHON] = {"python3 -m py_compile \"%f\"", "", "python3 \"%f\""},
    [LANG_SHELL] = {"bash -n \"%f\"", "", "bash \"%f\""},
    [LANG_MAKE] = {"", "make", ""},
    [LANG_MARKDOWN] = {"", "pandoc -s \"%f\" -o \"%e.html\"", "xdg-open \"%e.html\""},
    [LANG_HTML] = {"", "", "xdg-open \"%f\""},
    [LANG_RUST] = {"rustc --emit=metadata \"%f\"", "rustc -O \"%f\"", "\"./%e\""},
    [LANG_INI] = {"", "", ""},
    [LANG_GO] = {"go vet \"%f\"", "go build \"%f\"", "go run \"%f\""},
};
static const char *const which_keys[3] = {"compile", "build", "run"};
static char cmds[NLANG][3][512];

void dev_cmds_load(void)
{
	char path[1024];
	config_path(path, sizeof path, "notepad.conf");
	Config *c = config_load(path);
	for (int l = 0; l < NLANG; l++) {
		char sec[48];
		snprintf(sec, sizeof sec, "build.%s", lang_id(l));
		for (int k = 0; k < 3; k++)
			snprintf(cmds[l][k], sizeof cmds[l][k], "%s", config_get(c, sec, which_keys[k], defaults[l][k]));
	}
	config_free(c);
}

const char *dev_cmd(int lang, int which)
{
	return lang >= 0 && lang < NLANG && which >= 0 && which < 3 ? cmds[lang][which] : "";
}

static void cmds_save(void)
{
	char path[1024];
	config_path(path, sizeof path, "notepad.conf");
	Config *c = config_load(path);
	for (int l = 0; l < NLANG; l++) {
		char sec[48];
		snprintf(sec, sizeof sec, "build.%s", lang_id(l));
		for (int k = 0; k < 3; k++)
			if (strcmp(cmds[l][k], defaults[l][k]))
				config_set(c, sec, which_keys[k], cmds[l][k]);
			else
				config_unset(c, sec, which_keys[k]);
	}
	config_save(c, path);
	config_free(c);
}

/* ---------- Build Settings ---------- */

static UiWindow *bs_win, *bs_owner;
static Widget *bs_lang, *bs_edit[3], *bs_save_first, *bs_make;
static char bs_cmds[NLANG][3][512];
static int bs_at;

static void bs_store(void)
{
	for (int k = 0; k < 3; k++)
		snprintf(bs_cmds[bs_at][k], sizeof bs_cmds[bs_at][k], "%s", bs_edit[k]->text);
}

static void bs_show(void)
{
	for (int k = 0; k < 3; k++) {
		ui_set_text(bs_edit[k], bs_cmds[bs_at][k]);
		bs_edit[k]->caret = (int)strlen(bs_cmds[bs_at][k]);
	}
	ui_redraw(bs_win);
}

static void bs_lang_chosen(Widget *w)
{
	if (w->value < 0)
		return;
	bs_store();
	bs_at = w->value;
	bs_show();
}

static void bs_defaults(Widget *w)
{
	(void)w;
	for (int k = 0; k < 3; k++)
		snprintf(bs_cmds[bs_at][k], sizeof bs_cmds[bs_at][k], "%s", defaults[bs_at][k]);
	bs_show();
}

static void bs_ok(Widget *w)
{
	(void)w;
	bs_store();
	memcpy(cmds, bs_cmds, sizeof cmds);
	cmds_save();
	dev_set_option(0, bs_save_first->value);
	dev_set_option(1, bs_make->value);
	UiWindow *owner = bs_owner;
	ui_close(bs_win);
	if (owner)
		np_doc_changed(owner);   /* (its toolbar: what can be built now) */
}

static void bs_cancel(Widget *w)
{
	(void)w;
	ui_close(bs_win);
}

static void bs_gone(UiWindow *uw)
{
	(void)uw;
	bs_win = NULL, bs_owner = NULL;
}

void build_settings_dialog(UiWindow *owner, int lang)
{
	if (bs_win) {
		XRaiseWindow(ui_display(), bs_win->xwin);
		return;
	}
	const int W = 520, H = 470;
	bs_win = ui_window(_("Build Settings"), W, H, 1);
	if (!bs_win)
		return;
	bs_owner = owner;
	bs_win->on_destroy = bs_gone;
	memcpy(bs_cmds, cmds, sizeof cmds);
	bs_at = lang > LANG_TEXT && lang < NLANG ? lang : LANG_C;
	int y = 12;
	ui_add(bs_win, UI_LABEL, 12, y + 3, 80, 16, _("Language:"));
	bs_lang = ui_add(bs_win, UI_COMBO, 96, y, 160, 21, "");
	const char *langs[NLANG];
	for (int i = 0; i < NLANG; i++)
		langs[i] = lang_name(i);
	ui_set_items(bs_lang, langs, NLANG);
	bs_lang->value = bs_at;
	bs_lang->on_change = bs_lang_chosen;
	y += 32;
	ui_add(bs_win, UI_GROUP, 8, y, W - 16, 140, _("Commands"));
	const char *labels[3] = {_("Compile:"), _("Build:"), _("Run:")};
	for (int k = 0; k < 3; k++) {
		ui_add(bs_win, UI_LABEL, 20, y + 22 + k * 28, 80, 16, labels[k]);
		bs_edit[k] = ui_add(bs_win, UI_EDIT, 100, y + 19 + k * 28, W - 124, 21, "");
	}
	ui_add(bs_win, UI_LABEL, 20, y + 106, W - 44, 30,
	       _("%f: the file's name  ·  %e: the name without its extension  ·  %d: the file's folder. "
	         "The commands run in the file's folder."));
	y += 150;
	ui_add(bs_win, UI_LABEL, 12, y, W - 24, 16, _("Tools found on this system:"));
	Widget *tools = ui_add(bs_win, UI_LIST, 12, y + 18, W - 24, 140, "");
	tools->view = UI_VIEW_DETAILS;
	const char *cols[3] = {_("Program"), _("Path"), _("Version")};
	static const int cw[3] = {90, 270, 120}, right[3] = {0, 0, 0};
	ui_list_columns(tools, cols, cw, right, 3);
	static const char *const progs[] = {"gcc", "g++", "clang", "clang++", "make", "python3", "bash", "pandoc", "rustc", "go"};
	enum { NP = sizeof progs / sizeof *progs };
	char rows[NP][PATH_MAX + 200];
	const char *items[NP], *icons[NP];
	int missing[NP];
	for (int i = 0; i < NP; i++) {
		char path[PATH_MAX];
		missing[i] = !dev_tool_path(progs[i], path, sizeof path);
		if (missing[i])
			snprintf(rows[i], sizeof rows[i], "%s\t\xe2\x80\x94\t%s", progs[i], _("not installed"));
		else
			snprintf(rows[i], sizeof rows[i], "%s\t%s\t%s", progs[i], path, dev_tool_version(progs[i]));
		items[i] = rows[i];
		icons[i] = "application-x-executable";
	}
	ui_set_items(tools, items, NP);
	ui_set_item_icons(tools, icons, NP);
	for (int i = 0; i < NP; i++)
		if (missing[i])
			ui_list_dim(tools, i, 1);
	y += 168;
	bs_save_first = ui_add(bs_win, UI_CHECK, 12, y, W - 24, 18, _("Save the file before compiling, building or running it"));
	bs_save_first->value = dev_option(0);
	bs_make = ui_add(bs_win, UI_CHECK, 12, y + 22, W - 24, 18, _("Build with the folder's Makefile when it has one"));
	bs_make->value = dev_option(1);
	Widget *def = ui_add(bs_win, UI_BUTTON, 12, H - 35, 90, 23, _("Defaults"));
	def->on_change = bs_defaults;
	Widget *ok = ui_add(bs_win, UI_BUTTON, W - 12 - 75 - 6 - 75, H - 35, 75, 23, _("OK"));
	ok->is_default = 1;
	ok->on_change = bs_ok;
	Widget *c = ui_add(bs_win, UI_BUTTON, W - 12 - 75, H - 35, 75, 23, _("Cancel"));
	c->is_cancel = 1;
	c->on_change = bs_cancel;
	bs_show();
	bs_win->focus = bs_edit[0];
	if (owner)
		XSetTransientForHint(ui_display(), bs_win->xwin, owner->xwin);
	ui_show(bs_win);
}

/* ---------- New from Template ---------- */

typedef struct {
	char name[128], ext[16], file[64];   /* (file: its default name, without the extension) */
	int lang;
	char *text;
} Tmpl;

static Tmpl *tmpls;
static int ntmpls;

static void tmpl_add(const char *name, const char *file, const char *ext, int lang, const char *text)
{
	Tmpl *t = realloc(tmpls, sizeof *t * (size_t)(ntmpls + 1));
	if (!t)
		return;
	tmpls = t;
	t = &tmpls[ntmpls];
	snprintf(t->name, sizeof t->name, "%s", name);
	snprintf(t->file, sizeof t->file, "%s", file);
	snprintf(t->ext, sizeof t->ext, "%s", ext);
	t->lang = lang;
	t->text = strdup(text);
	if (t->text)
		ntmpls++;
}

static void user_templates_dir(char *out, size_t n)
{
	const char *x = getenv("XDG_DATA_HOME");
	if (x && *x == '/')
		snprintf(out, n, "%s/deskpad/templates", x);
	else
		snprintf(out, n, "%s/.local/share/deskpad/templates", getenv("HOME") ? getenv("HOME") : "/tmp");
}

static void templates_load(void)
{
	for (int i = 0; i < ntmpls; i++)
		free(tmpls[i].text);
	free(tmpls);
	tmpls = NULL, ntmpls = 0;
	char hello[96];
	snprintf(hello, sizeof hello, "%s", _("Hello, world!"));
	char buf[2048];
	tmpl_add(_("Plain text"), _("notes"), ".txt", LANG_TEXT, "");
	snprintf(buf, sizeof buf, "#include <stdio.h>\n\nint main(void)\n{\n\tprintf(\"%s\\n\");\n\treturn 0;\n}\n", hello);
	tmpl_add(_("C program"), "main", ".c", LANG_C, buf);
	snprintf(buf, sizeof buf, "#include <iostream>\n\nint main()\n{\n\tstd::cout << \"%s\" << std::endl;\n\treturn 0;\n}\n", hello);
	tmpl_add(_("C++ program"), "main", ".cpp", LANG_CPP, buf);
	snprintf(buf, sizeof buf, "#!/usr/bin/env python3\n\"\"\"{name}\"\"\"\n\n\ndef main():\n    print(\"%s\")\n\n\nif __name__ == \"__main__\":\n    main()\n", hello);
	tmpl_add(_("Python script"), "main", ".py", LANG_PYTHON, buf);
	snprintf(buf, sizeof buf, "#!/bin/sh\n# {name}\nset -eu\n\necho \"%s\"\n", hello);
	tmpl_add(_("Shell script"), "script", ".sh", LANG_SHELL, buf);
	tmpl_add("Makefile", "Makefile", "", LANG_MAKE,
	         "CC ?= cc\nCFLAGS ?= -O2 -Wall\nPROG = main\nSRC = $(wildcard *.c)\n\n$(PROG): $(SRC)\n\t$(CC) $(CFLAGS) -o $@ $(SRC)\n\n"
	         "clean:\n\trm -f $(PROG)\n\n.PHONY: clean\n");
	snprintf(buf, sizeof buf, "# {name}\n\n%s\n\n## %s\n\n- \n", _("A few words about it."), _("Notes"));
	tmpl_add(_("Markdown document"), "README", ".md", LANG_MARKDOWN, buf);
	snprintf(buf, sizeof buf, "<!DOCTYPE html>\n<html>\n<head>\n\t<meta charset=\"utf-8\">\n\t<title>{name}</title>\n</head>\n<body>\n\t<h1>%s</h1>\n</body>\n</html>\n", hello);
	tmpl_add(_("HTML page"), "index", ".html", LANG_HTML, buf);
	snprintf(buf, sizeof buf, "fn main() {\n    println!(\"%s\");\n}\n", hello);
	tmpl_add(_("Rust program"), "main", ".rs", LANG_RUST, buf);
	snprintf(buf, sizeof buf, "package main\n\nimport \"fmt\"\n\nfunc main() {\n\tfmt.Println(\"%s\")\n}\n", hello);
	tmpl_add(_("Go program"), "main", ".go", LANG_GO, buf);
	/* (yours: each file in the folder, its name the template's) */
	char dir[PATH_MAX];
	user_templates_dir(dir, sizeof dir);
	DIR *d = opendir(dir);
	if (!d)
		return;
	char *names[200];
	int n = 0;
	struct dirent *de;
	while ((de = readdir(d)) && n < 200)
		if (de->d_name[0] != '.' && (names[n] = strdup(de->d_name)))
			n++;
	closedir(d);
	for (int i = 0; i < n; i++)
		for (int j = i + 1; j < n; j++)
			if (strcoll(names[j], names[i]) < 0) {
				char *t = names[i];
				names[i] = names[j], names[j] = t;
			}
	for (int i = 0; i < n; i++) {
		char p[PATH_MAX + 260];
		snprintf(p, sizeof p, "%s/%s", dir, names[i]);
		struct stat st;
		FILE *f = stat(p, &st) == 0 && S_ISREG(st.st_mode) && st.st_size < 256 * 1024 ? fopen(p, "rb") : NULL;
		if (f) {
			char *text = calloc(1, (size_t)st.st_size + 1);
			if (text && fread(text, 1, (size_t)st.st_size, f) == (size_t)st.st_size) {
				char base[128], ext[16] = "";
				snprintf(base, sizeof base, "%s", names[i]);
				char *dot = strrchr(base, '.');
				if (dot && dot != base && strlen(dot) < sizeof ext) {
					snprintf(ext, sizeof ext, "%s", dot);
					*dot = 0;
				}
				tmpl_add(base, base, ext, lang_detect(names[i], NULL), text);
			}
			free(text);
			fclose(f);
		}
		free(names[i]);
	}
}

/* a template's text for a file: {name} its name without the extension, {date} today, {year} */
static char *tmpl_text(const Tmpl *t, const char *name)
{
	char date[32], year[8];
	time_t now = time(NULL);
	struct tm tm;
	localtime_r(&now, &tm);
	strftime(date, sizeof date, "%x", &tm);
	strftime(year, sizeof year, "%Y", &tm);
	size_t cap = strlen(t->text) * 2 + 1024, n = 0;
	char *o = malloc(cap);
	if (!o)
		return NULL;
	for (const char *p = t->text; *p;) {
		const char *put = NULL;
		size_t skip = 0;
		if (!strncmp(p, "{name}", 6))
			put = name, skip = 6;
		else if (!strncmp(p, "{date}", 6))
			put = date, skip = 6;
		else if (!strncmp(p, "{year}", 6))
			put = year, skip = 6;
		if (put) {
			size_t l = strlen(put);
			if (n + l + 1 >= cap) {
				char *no = realloc(o, cap = (n + l) * 2 + 64);
				if (!no)
					break;
				o = no;
			}
			memcpy(o + n, put, l);
			n += l, p += skip;
			continue;
		}
		if (n + 2 >= cap) {
			char *no = realloc(o, cap *= 2);
			if (!no)
				break;
			o = no;
		}
		o[n++] = *p++;
	}
	o[n] = 0;
	return o;
}

static UiWindow *tp_win, *tp_owner;
static Widget *tp_list, *tp_preview, *tp_name, *tp_folder, *tp_eol, *tp_enc;
static char tp_dir[PATH_MAX];
static int tp_name_typed;

static void tp_name_default(void)
{
	int i = tp_list->value;
	if (i < 0 || i >= ntmpls || tp_name_typed)
		return;
	ui_set_text(tp_name, tmpls[i].file);
	tp_name->caret = (int)strlen(tmpls[i].file);
	tp_name->all_selected = 1;
}

static void draw_preview(Widget *w, Surface *s)
{
	Pixmap pm = s->pm;
	RGB tc[NTC];
	theme_get(theme_current(), tc);
	fill(pm, w->x, w->y, w->w, w->h, tc[TC_BACK]);
	bevel(pm, w->x, w->y, w->w, w->h, BEVEL_SUNKEN);
	int i = tp_list ? tp_list->value : -1;
	if (i < 0 || i >= ntmpls)
		return;
	BFont *f = np_text_font() ? np_text_font() : ui_font(0);
	char nm[128];
	snprintf(nm, sizeof nm, "%.120s", tp_name->text);
	char *text = tmpl_text(&tmpls[i], nm);
	if (!text)
		return;
	draw_clip(s, w->x + 2, w->y + 2, w->w - 4, w->h - 4);
	int lh = font_height(f), y = w->y + 4, state = 0, tabw = font_width(f, "    ", 4) * 2;
	for (char *line = text; *line && y < w->y + w->h;) {
		char *e = strchr(line, '\n');
		int len = e ? (int)(e - line) : (int)strlen(line);
		SynRun runs[64];
		int nr = 1;
		runs[0] = (SynRun){0, SY_TEXT};
		if (syn_has(tmpls[i].lang))
			state = syn_line(tmpls[i].lang, line, len, state, runs, 64, &nr);
		int x = w->x + 6;
		for (int k = 0; k < nr; k++) {
			int a = runs[k].at, b = k + 1 < nr ? runs[k + 1].at : len;
			RGB c;
			int bold, italic;
			syn_style(tc, runs[k].style, &c, &bold, &italic);
			for (int p = a; p < b; p++) {   /* (a tab: to the next stop; the rest as it is, a run at a time) */
				if (line[p] == '\t') {
					x = w->x + 6 + ((x - w->x - 6) / tabw + 1) * tabw;
					continue;
				}
				int q = p;
				while (q < b && line[q] != '\t')
					q++;
				font_draw(f, s, x, y + font_ascent(f), c, line + p, q - p);
				x += font_width(f, line + p, q - p);
				p = q - 1;
			}
		}
		y += lh;
		if (!e)
			break;
		line = e + 1;
	}
	draw_unclip(s);
	free(text);
}

static void tp_chosen(Widget *w)
{
	(void)w;
	tp_name_default();
	ui_redraw(tp_win);
}

static void tp_name_edited(Widget *w)
{
	(void)w;
	tp_name_typed = 1;
	ui_damage(tp_preview);
}

static void tp_folder_picked(const char *path)
{
	if (!tp_win || !path || !*path)
		return;
	snprintf(tp_dir, sizeof tp_dir, "%s", path);
	char t[PATH_MAX];
	snprintf(t, sizeof t, "%s", tp_dir);
	ui_set_text(tp_folder, t);
	ui_redraw(tp_win);
}

static void tp_browse(Widget *w)
{
	(void)w;
	folder_browse(tp_win, tp_dir, tp_folder_picked);
}

static void tp_open_dir(Widget *w)
{
	(void)w;
	char dir[PATH_MAX];
	user_templates_dir(dir, sizeof dir);
	char p[PATH_MAX];   /* (made, with the folders above it) */
	snprintf(p, sizeof p, "%s", dir);
	for (char *s = p + 1; *s; s++)
		if (*s == '/') {
			*s = 0;
			mkdir(p, 0755);
			*s = '/';
		}
	mkdir(p, 0755);
	if (fork() == 0) {
		setsid();
		execlp("deskpad-explorer", "deskpad-explorer", dir, (char *)NULL);
		execlp("xdg-open", "xdg-open", dir, (char *)NULL);
		_exit(127);
	}
}

static void tp_ok(Widget *w)
{
	(void)w;
	int i = tp_list->value;
	if (i < 0 || i >= ntmpls || !*tp_name->text)
		return;
	if (strchr(tp_name->text, '/')) {
		ui_message(_("New from Template"), _("A file's name can't have a / in it."));
		return;
	}
	char name[300], path[PATH_MAX + 320], base[300];
	snprintf(name, sizeof name, "%.250s", tp_name->text);
	/* (the template's extension added, unless the name has one) */
	if (*tmpls[i].ext && !strchr(name, '.'))
		snprintf(name + strlen(name), sizeof name - strlen(name), "%s", tmpls[i].ext);
	snprintf(base, sizeof base, "%s", name);
	char *dot = strrchr(base, '.');
	if (dot && dot != base)
		*dot = 0;
	snprintf(path, sizeof path, "%s/%s", tp_dir, name);
	if (access(path, F_OK) == 0) {
		ui_message(_("New from Template"), _("There's already a file with that name in this folder."));
		return;
	}
	char *text = tmpl_text(&tmpls[i], base);
	if (!text)
		return;
	UiWindow *owner = tp_owner;
	int eol = tp_eol->value >= 0 ? tp_eol->value : EOL_LF, enc = tp_enc->value >= 0 ? tp_enc->value : ENC_UTF8;
	int lang = tmpls[i].lang;
	ui_close(tp_win);
	if (owner)
		np_new_doc(owner, path, text, eol, enc, lang);
	free(text);
}

static void tp_cancel(Widget *w)
{
	(void)w;
	ui_close(tp_win);
}

static void tp_gone(UiWindow *uw)
{
	(void)uw;
	tp_win = NULL, tp_owner = NULL;
	tp_list = NULL;
}

void templates_dialog(UiWindow *owner, const char *folder)
{
	if (tp_win) {
		XRaiseWindow(ui_display(), tp_win->xwin);
		return;
	}
	templates_load();
	const int W = 600, H = 430;
	tp_win = ui_window(_("New from Template"), W, H, 1);
	if (!tp_win)
		return;
	tp_owner = owner;
	tp_win->on_destroy = tp_gone;
	tp_name_typed = 0;
	if (folder)
		snprintf(tp_dir, sizeof tp_dir, "%s", folder);
	else if (!config_user_dir("DOCUMENTS", "Documents", tp_dir, sizeof tp_dir))
		snprintf(tp_dir, sizeof tp_dir, "%s", getenv("HOME") ? getenv("HOME") : "/");
	ui_add(tp_win, UI_LABEL, 12, 10, 260, 16, _("Choose a template:"));
	tp_list = ui_add(tp_win, UI_LIST, 12, 28, 270, 230, "");
	tp_list->view = UI_VIEW_DETAILS;
	tp_list->full_row = 1;
	const char *cols[2] = {_("Template"), _("Type")};
	static const int cw[2] = {160, 90}, right[2] = {0, 0};
	ui_list_columns(tp_list, cols, cw, right, 2);
	char **rows = calloc((size_t)ntmpls + 1, sizeof *rows);
	const char **icons = calloc((size_t)ntmpls + 1, sizeof *icons);
	int n = 0;
	for (int i = 0; rows && icons && i < ntmpls; i++) {
		char r[300], f[200];
		snprintf(r, sizeof r, "%s\t%s", tmpls[i].name, lang_name(tmpls[i].lang));
		snprintf(f, sizeof f, "x%s", tmpls[i].ext);
		rows[n] = strdup(r);
		icons[n] = tmpls[i].lang == LANG_MAKE ? "text-x-makefile" : tmpls[i].lang == LANG_C ? "text-x-csrc" :
		           tmpls[i].lang == LANG_CPP ? "text-x-c++src" : tmpls[i].lang == LANG_PYTHON ? "text-x-python" :
		           tmpls[i].lang == LANG_SHELL ? "application-x-shellscript" : tmpls[i].lang == LANG_MARKDOWN ? "text-x-readme" :
		           tmpls[i].lang == LANG_HTML ? "text-html" : tmpls[i].lang == LANG_RUST ? "text-x-rust" :
		           tmpls[i].lang == LANG_GO ? "text-x-source" : "text-x-generic";
		if (rows[n])
			n++;
	}
	if (rows && icons) {
		ui_set_items(tp_list, (const char *const *)rows, n);
		ui_set_item_icons(tp_list, icons, n);
	}
	for (int i = 0; rows && i < n; i++)
		free(rows[i]);
	free(rows);
	free(icons);
	tp_list->value = ntmpls > 1 ? 1 : 0;
	tp_list->on_change = tp_chosen;
	tp_list->on_activate = tp_ok;
	ui_add(tp_win, UI_LABEL, 294, 10, 200, 16, _("Preview:"));
	tp_preview = ui_add(tp_win, UI_CUSTOM, 294, 28, W - 306, 230, "");
	tp_preview->draw = draw_preview;
	tp_preview->keep_ltr = 1;   /* (code, as the page will show it) */
	int y = 270;
	ui_add(tp_win, UI_LABEL, 12, y + 3, 110, 16, _("File name:"));
	tp_name = ui_add(tp_win, UI_EDIT, 126, y, 220, 21, "");
	tp_name->on_change = tp_name_edited;
	tp_name->on_activate = tp_ok;
	y += 28;
	ui_add(tp_win, UI_LABEL, 12, y + 3, 110, 16, _("Save in:"));
	tp_folder = ui_add(tp_win, UI_EDIT, 126, y, W - 126 - 12 - 90, 21, tp_dir);
	tp_folder->disabled = 1;
	Widget *br = ui_add(tp_win, UI_BUTTON, W - 12 - 84, y - 1, 84, 23, _("Browse..."));
	br->on_change = tp_browse;
	y += 28;
	ui_add(tp_win, UI_LABEL, 12, y + 3, 110, 16, _("Line endings:"));
	tp_eol = ui_add(tp_win, UI_COMBO, 126, y, 150, 21, "");
	const char *eols[3] = {eol_name(0), eol_name(1), eol_name(2)};
	ui_set_items(tp_eol, eols, 3);
	tp_eol->value = EOL_LF;
	y += 28;
	ui_add(tp_win, UI_LABEL, 12, y + 3, 110, 16, _("Encoding:"));
	tp_enc = ui_add(tp_win, UI_COMBO, 126, y, 150, 21, "");
	const char *encs[NENC];
	for (int i = 0; i < NENC; i++)
		encs[i] = enc_name(i);
	ui_set_items(tp_enc, encs, NENC);
	tp_enc->value = ENC_UTF8;
	Widget *od = ui_add(tp_win, UI_BUTTON, 12, H - 35, 150, 23, _("Your Templates..."));
	od->on_change = tp_open_dir;
	Widget *ok = ui_add(tp_win, UI_BUTTON, W - 12 - 75 - 6 - 75, H - 35, 75, 23, _("OK"));
	ok->is_default = 1;
	ok->on_change = tp_ok;
	Widget *c = ui_add(tp_win, UI_BUTTON, W - 12 - 75, H - 35, 75, 23, _("Cancel"));
	c->is_cancel = 1;
	c->on_change = tp_cancel;
	tp_name_default();
	tp_win->focus = tp_list;
	if (owner)
		XSetTransientForHint(ui_display(), tp_win->xwin, owner->xwin);
	ui_show(tp_win);
}

/* ---------- asking for a name ---------- */

static UiWindow *an_win, *an_owner;
static Widget *an_edit;
static void (*an_given)(const char *, void *);
static void *an_arg;

static void an_ok(Widget *w)
{
	(void)w;
	char name[512];
	snprintf(name, sizeof name, "%s", an_edit->text);
	void (*cb)(const char *, void *) = an_given;
	void *arg = an_arg;
	an_given = NULL;
	ui_close(an_win);
	if (cb)
		cb(name, arg);
}

static void an_cancel(Widget *w)
{
	(void)w;
	an_given = NULL;
	ui_close(an_win);
}

static void an_gone(UiWindow *uw)
{
	(void)uw;
	an_win = NULL, an_owner = NULL, an_given = NULL;
}

void ask_name(UiWindow *owner, const char *title, const char *label, const char *initial,
              void (*given)(const char *name, void *arg), void *arg)
{
	if (an_win)
		ui_close(an_win);
	an_win = ui_window(title, 320, 100, 1);
	if (!an_win)
		return;
	an_owner = owner;
	an_win->on_destroy = an_gone;
	an_given = given, an_arg = arg;
	ui_add(an_win, UI_LABEL, 10, 10, 300, 16, label);
	an_edit = ui_add(an_win, UI_EDIT, 10, 28, 300, 21, initial);
	/* (the name chosen, but not its extension: what's usually typed over) */
	const char *dot = strrchr(initial, '.');
	ui_edit_select(an_edit, 0, dot && dot != initial ? (int)(dot - initial) : (int)strlen(initial));
	an_edit->on_activate = an_ok;
	Widget *ok = ui_add(an_win, UI_BUTTON, 320 - 10 - 75 - 6 - 75, 66, 75, 23, _("OK"));
	ok->is_default = 1;
	ok->on_change = an_ok;
	Widget *c = ui_add(an_win, UI_BUTTON, 320 - 10 - 75, 66, 75, 23, _("Cancel"));
	c->is_cancel = 1;
	c->on_change = an_cancel;
	an_win->focus = an_edit;
	if (owner)
		XSetTransientForHint(ui_display(), an_win->xwin, owner->xwin);
	ui_show(an_win);
}

void dev_dialogs_forget(UiWindow *owner)
{
	if (bs_win && bs_owner == owner)
		ui_close(bs_win);
	if (tp_win && tp_owner == owner)
		ui_close(tp_win);
	if (an_win && an_owner == owner)
		ui_close(an_win);
}
