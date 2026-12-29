/* Add/Remove Programs: what's installed (pacman's local database, read here), what can be added (pacman's
 * repositories, and the AUR through yay), and the updates. Changes go through pkexec deskpad-packages-helper;
 * the AUR's are built by yay, as the user, its pacman part through the same helper. */
#ifndef DESKPAD_PROGRAMS_H
#define DESKPAD_PROGRAMS_H

#include "i18n.h"
#include "job.h"
#include "ui.h"

#include <time.h>

typedef struct {
	char name[128], version[96], repo[32];   /* (repo "aur" for the AUR's, "" when not known) */
	char *desc;
	char *app, *icon;            /* its Start menu entry's name and icon (NULL: none) */
	long long size;              /* installed size, bytes */
	time_t installed_on;
	int explicit_;               /* installed on its own, not as a dependency */
	int installed;               /* (search results: already on the computer) */
	char newver[96];             /* (updates: the version it goes to) */
	int votes;                   /* (the AUR's) */
	double popularity;
	int out_of_date;
} Pkg;

typedef struct {
	Pkg *v;
	int n, cap;
} PkgList;

typedef struct {
	char name[96];
	int total, have;             /* its packages, and how many are installed */
} Group;

/* pkgdb.c */
void pkgs_free(PkgList *l);
Pkg *pkgs_add(PkgList *l);
const Pkg *pkgs_find(const PkgList *l, const char *name);   /* (by name, quickly: a sorted index kept) */
int pkgdb_installed(PkgList *out);                /* the local database, with each package's Start menu entry */
int pkgdb_groups(Group **out);                    /* pacman -Sg / -Qg */
int pkgdb_group_members(const char *group, PkgList *out);
/* a search's output (pacman -Ss, yay -Ssa) into the list; installed: what's on the computer, to mark */
void pkgdb_parse_search(const char *out, PkgList *l, const PkgList *installed);
void pkgdb_parse_updates(const char *out, PkgList *l, const char *repo);   /* "name old -> new" lines */
/* a command's words, each malloc'd (argv_free); NULL when there's no memory */
char **pkgdb_argv(const char *const *words);
char **pkgdb_check_argv(int aur);                 /* what asks the repositories, or the AUR, for the updates there are... */
int pkgdb_check_ok(int aur, int ok, int status, const char *out);   /* ...and whether it could tell */
int has_text(const char *s);                      /* (more than spaces) */
/* what's typed to look for: its words */
enum { MAX_WORDS = 32 };
typedef struct { char text[256], *v[MAX_WORDS]; int n; } Words;   /* (v: into text) */
void words_of(Words *w, const char *typed);
int pkgdb_matches(const Pkg *p, const Words *w);  /* (every one of them in its name, its title or its description) */
char **pkgdb_all_argv(void);                      /* what lists every package in the repositories... */
char **pkgdb_aur_argv(const Words *w);            /* ...and what looks for some in the AUR */
long long pkgdb_synced(void);                     /* (when the repositories' lists here last changed) */
int pkgdb_has(const char *prog);                  /* (in $PATH) */
int pkgdb_needs_restart(const char *name);        /* (the kernel, the graphics drivers, the C library...) */
/* what installing these would download: how many packages, how many bytes (-1: not known) */
long long pkgdb_download(const char *const *names, int n, int *count);
/* what removing them takes away, they and what came only for them (pacman -Rnsp): names, one per line; NULL when it can't
   be told */
char *pkgdb_removes(const char *const *names, int n);
char *pkgdb_run(char *const argv[], int *status); /* (a quick query: its output, all of it) */
char *pkgdb_line(char **rest);                    /* (the next line of such a text, cut off it; NULL: no more) */
void pkgdb_strip_color(char *s);
const char *pkgdb_helper(void);                   /* deskpad-packages-helper's path */
int pkgdb_orphans(char ***out);                   /* pacman -Qdtq: unused dependencies; caller frees each & array */
void pkgdb_local_dir(char *out, size_t n);        /* (what's installed: pacman's own database) */
void pkgdb_pacman_cache_dir(char *out, size_t n);
void pkgdb_yay_cache_dir(char *out, size_t n);
/* a check for updates just made (what the repositories' check and the AUR's said), kept for half an hour so the
   tray icon's check serves the window opened after it, and the window's the tray's: saved, and read back (1; the
   two texts malloc'd) while it's still good: recent, and no package installed or removed since */
void pkgdb_updates_save(const char *repo, const char *aur);
void pkgdb_updates_path(char *out, size_t n);   /* (the file the last check is kept in: the tray watches it) */
int pkgdb_updates_load(char **repo, char **aur, time_t *when);
long long pkgdb_dir_size(const char *dir);        /* total bytes in dir, recursively (-1 if missing) */
int pkgdb_vercmp(const char *a, const char *b);   /* two versions, as pacman orders them (alpm_pkg_vercmp) */
/* the bytes that cleaning pacman's cache frees, nothing removed: keep > 0, as paccache -rk<keep> and -ruk0 count
   it (that many of each installed package's newest kept, nothing of the others); 0, as pacman -Sc (the installed
   version of each kept, nothing else) */
long long pkgdb_cache_freeable(const char *dir, const PkgList *installed, int keep);
int pkgdb_clean_yay_cache(void);                  /* removes AUR build cache contents under yay's cache dir */

/* rows.c: the Windows 2000 list (a row each; the selected one taller, with its details and its button) */
typedef struct Rows Rows;
typedef struct {
	int (*count)(void);
	int (*height)(int i, int selected);
	int (*selectable)(int i);                     /* (NULL: all are; a heading isn't) */
	void (*draw)(Surface *s, int i, int selected, int x, int y, int w, int h);
	/* a click in row i at (x, y) within it; 1 when it was on something there (a button, a link) */
	int (*click)(int i, int x, int y, int w, int h);
	void (*changed)(int i);                       /* the selection moved */
	void (*activate)(int i);                      /* Enter, a double-click */
	const char *empty;                            /* (said when there's nothing) */
	int (*width)(int i);                          /* (how wide row i's content is: wider than the list, it scrolls
	                                                 sideways; NULL: it never does) */
} RowsKind;
Rows *rows_add(UiWindow *uw, int x, int y, int w, int h, const RowsKind *k);
Widget *rows_widget(Rows *r);
int rows_selected(Rows *r);
void rows_select(Rows *r, int i);
void rows_mark(Rows *r, int i);                   /* (the same, nobody told) */
void rows_reset(Rows *r);                         /* (new contents: the top, nothing chosen) */
void rows_set_empty(Rows *r, const char *text);
/* drawing a row's parts */
void rows_button(Surface *s, int x, int y, int w, int h, const char *label, int pressed, int disabled);
void rows_icon(Surface *s, const char *name, int x, int y, int size);

/* doc.c: a page of words with links in it, wrapped and scrolled */
typedef struct Doc Doc;
enum { DOC_PLAIN, DOC_BOLD, DOC_TITLE, DOC_DIM, DOC_IN, DOC_OUT };   /* (IN, OUT: the colours of what's put in and taken out) */
Doc *doc_add(UiWindow *uw, void (*click)(int link, const char *arg));
Widget *doc_widget(Doc *d);
void doc_clear(Doc *d, int top);                  /* (top: scrolled back up too) */
void doc_done(Doc *d);                            /* put together: drawn */
/* words from the stop x on (-1: after those before them); link: 0, or what click is called with, and arg */
void doc_put(Doc *d, int x, int style, const char *text, int link, const char *arg);
void doc_put_icon(Doc *d, int x, const char *icon, const char *text);
void doc_newline(Doc *d, int more);               /* (more: pixels besides a line's) */

/* catalog.c: the page of all the packages, to be ticked and unticked, and changed together */
struct Config;
void catalog_make(UiWindow *uw, const struct Config *cf);
void catalog_show(int yes);                       /* its page is the one shown, or no longer */
void catalog_layout(int x, int y, int w, int h);
void catalog_forget(void);                        /* what's installed is about to be read again... */
void catalog_reload(void);                        /* ...and has been */
void catalog_again(void);                         /* (the repositories' lists read again, whatever their date) */
void catalog_stop(void);
void catalog_save(struct Config *c);
RGB programs_link(void);
RGB programs_in(void);
RGB programs_out(void);

/* main.c, for the pages */
const PkgList *programs_installed(void);
void programs_reload(void);                       /* what's installed read again, and every page told */
void programs_status(const char *t);
void programs_size(long long bytes, char *out, int n);
void programs_save(void);

/* ticks.c: packages marked in a list, kept by name whatever the list shows now */
typedef struct {
	struct { char name[128]; int aur; } *v;   /* (aur: or whatever its list wants to know of it) */
	int n, cap;
} Ticks;
int ticks_at(const Ticks *t, const char *name);   /* (-1: it isn't) */
void ticks_set(Ticks *t, const char *name, int aur, int on);
void ticks_copy(Ticks *to, const Ticks *from);
const char **ticks_names(const Ticks *t, int aur, int *n);   /* (the AUR's: 1, the others: 0, all: -1; the array malloc'd) */
void ticks_say(const Ticks *t, char *out, size_t n);         /* ("vlc, mpv and 3 more") */

/* run.c: the changes, in a window that shows them going (interactive PTY for pacman/yay prompts) */
enum { RUN_INSTALL, RUN_REMOVE, RUN_UPGRADE, RUN_AUR_INSTALL, RUN_AUR_UPGRADE, RUN_CLEAN_CACHE };
/* names: what to install or remove (n of them); then: called when it's over (ok) */
void run_start(int what, const char *const *names, int n, const char *title, int also_aur,
               void (*then)(int ok));
int run_busy(void);
/* where those started with no title show how they're going (the others have a window of their own) */
void run_in(UiWindow *uw, Widget *now, Widget *bar, Widget *log, Widget *term);
void aur_review(const char *name, void (*go)(const char *name));   /* the build script shown first */
int aur_reviewing(void);

/* news.c: Arch Linux news feed (manual-intervention notices before upgrading) */
#define MAX_NEWS 10
typedef struct {
	char title[256];
	char link[512];
	char date[64];
	char summary[2048];
	int alert;   /* (recent or mentions manual intervention) */
} NewsItem;
void news_fetch(void (*on_done)(const NewsItem *items, int n, int ok));
void news_open_dialog(const NewsItem *items, int n);

/* tray.c: daily update check tray icon (deskpad-programs --tray) */
enum { TRAY_ON_UPDATES = 0, TRAY_ALWAYS = 1, TRAY_HIDE = 2 };
struct Config;
int tray_main(void);
int tray_mode_from_config(const struct Config *c);
void tray_sync_setting(int mode);   /* applies tray mode to a running daemon, or starts/stops it */
void tray_notify_updated(void);     /* tells a running tray daemon to re-check after updates */

#endif
