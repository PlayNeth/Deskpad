/* deskpad-explorer: the file explorer. */
#ifndef DESKPAD_EXPLORER_H
#define DESKPAD_EXPLORER_H

#include "ui.h"
#include "config.h"
#include "i18n.h"
#include "mime.h"

#include <sys/types.h>
#include <time.h>

typedef struct {
	char *name;
	int dir, link, hidden;
	off_t size;
	time_t mtime;
	const char *type;      /* mime type ("inode/directory" for folders) */
	const char *desc;      /* what it is, in words ("Text Document", "File Folder") */
	const char *icon;      /* the icon theme's name for it */
	int kind;              /* a K_*: what sort of file */
	char *path;            /* (a search's result: where it is; NULL for a folder's own) */
} Entry;

enum { K_FOLDER, K_FILE, K_TEXT, K_IMAGE, K_AUDIO, K_VIDEO, K_ARCHIVE, K_EXEC, K_DOCUMENT };
enum { SORT_NAME, SORT_SIZE, SORT_TYPE, SORT_DATE };

/* tags.c: a music file's tags */
typedef struct {
	char title[256], artist[256], album[256], genre[128], comment[512];
	unsigned year, track;              /* (0: none) */
	int seconds, kbps, hz, channels;   /* (what the sound is: read only) */
} Tags;
int tags_available(void);                         /* TagLib is installed */
int tags_read(const char *path, Tags *t);         /* 1 when it's a file TagLib knows */
int tags_write(const char *path, const Tags *t);  /* 0 ok (what `t` says of the sound is left out) */

/* fs.c */
int fs_list(const char *dir, int hidden, Entry **out);   /* how many; -1 (errno set) when it can't be read */
void fs_free(Entry *e, int n);
void fs_sort(Entry *e, int n, int by, int desc);
void fs_describe(const char *path, int is_dir, Entry *e);   /* type, desc, icon, kind for one file */
int fs_trash(const char *path);              /* 0 ok; -1 errno (EXDEV: not on the home's disk) */
int fs_no_trash(const char *path);           /* 1 for what has no Trash: a phone's, a camera's (gvfs's mounts) */
const char *fs_last_trashed(void);           /* where in the Trash the last one went */
int fs_delete(const char *path);             /* forever, folders and all */
void fs_trash_dir(char *out, size_t n);      /* the home Trash (files/ and info/ in it) */
void fs_trash_files(char *out, size_t n);    /* its files' folder, which stands for the Trash as a place to go to */
int fs_is_trash(const char *path);           /* (is it that one?) */
void fs_trash_make(void);                    /* (made, when it isn't there yet) */
int fs_trash_list(Entry **out);              /* all trashed items (home + mounted external media), with Entry.path set */
int fs_trash_has_files(void);                /* 1 when any Trash (home or a mounted local disk's) has files */
int fs_trash_info(const char *trashed, char *orig, size_t on, char *when, size_t wn);   /* where from, when */
int fs_restore(const char *trashed);         /* back where it was; -1 errno (EEXIST: taken) */
int fs_trash_forget(const char *trashed);    /* deleted for good, its record too */
int fs_empty_trash(void);
void fs_unique(const char *dir, const char *name, int copy, char *out, size_t n);   /* "Copy of x", "x (2)" */
void fs_numbered(const char *dir, const char *name, char *out, size_t n);   /* "x (1)", the first free */
int fs_new_file(const char *dir, const char *name, const char *tmpl, char *out, size_t n);   /* empty, or tmpl's copy */
/* copies (or moves) into dir, in the background: progress(done, total bytes, the file it's on) as it
 * goes, done(ok) when finished (or cancelled: fs_cancel). acts (NULL: all XF_AUTO): what's done with each where
 * dir has one of the same name */
enum { XF_AUTO,      /* a name of its own ("x (2)"; a copy into its own folder: "Copy of x") */
       XF_REPLACE,   /* over the one there (a folder onto a folder: into it, its files over theirs) */
       XF_SKIP,      /* left where it is */
       XF_KEEP };    /* both kept: this one renamed, "x (1)" (the first number free) */
int fs_transfer(char **paths, int n, const char *dir, int move, const unsigned char *acts,
                void (*done)(int ok, void *arg),
                void (*progress)(void *arg, long long done, long long total, const char *name), void *arg);
int fs_busy(void);
void fs_cancel(void);
void fs_size_text(off_t size, char *out, size_t n);   /* "12 KB", as Windows put it */

/* xsel.c: the clipboard and drag and drop, with other programs */
typedef struct {
	/* a drag over the window at (x, y): 1 if it can drop there, with the folder it would go to in dir */
	int (*over)(int x, int y, char *dir, size_t n);
	void (*leave)(void);   /* (the drag went away, or dropped: the highlight off) */
	/* dropped (move 1, copy 0, or 2: as Windows did, move on the same disk and copy to another); 0: taken */
	int (*drop)(char **paths, int n, const char *dir, int move);
	void (*clip_lost)(void);   /* another program has the clipboard now */
} XselHooks;
void xsel_init(Window w, const XselHooks *hooks, int (*more_events)(XEvent *e));
void xsel_clip_set(char **paths, int n, int cut);   /* n 0: let it go */
int xsel_clip_mine(char ***paths, int *cut);       /* ours (how many), or 0 */
int xsel_clip_has_owner(void);
unsigned long xsel_clip_mark(void);                /* (another number once something else has been copied) */
int xsel_clip_get(void (*cb)(char **paths, int n, int cut));   /* asks another program; -1: nothing there */
int xsel_drag(char **paths, int n, void (*finished)(void));     /* (with the button held) */
void xsel_drag_preview(const char *icon, const char *label, int count);   /* (the ghost shown beside the cursor) */
void xsel_drag_ghost_visible(int on);                         /* (hidden while Desktop/Explorer draws its own overlay) */
int xsel_drag_is_copy(void);                                  /* (1 while Ctrl/copy action is active during our drag) */
void xsel_drag_ready(void (*fn)(void));   /* (called before the dragged paths are handed over) */
int xsel_dragging(char ***paths);                             /* ours being dragged: how many */
void xsel_free_paths(char **v, int n);
int xsel_wrap_label(BFont *f, const char *s, int maxw, char lines[][256], int max);
void xsel_handoff(void);   /* closing: what's on the clipboard stays there */

/* tree.c: the Folders bar */
Widget *tree_create(UiWindow *uw, void (*on_pick)(const char *path));
void tree_show_path(const char *path);
void tree_refresh(const char *path);
void tree_set_hidden(int on);
int tree_drop_at(int x, int y, char *dir, size_t n);
void tree_drop_off(void);
int tree_drop_expand(const char *path);   /* (a drag resting on it: its subfolders shown; 0: it has none) */
void tree_set_volumes(const char *const *names, const char *const *paths, const char *const *icons, int n);
/* a right-click in it: what was clicked (a path, "disk:<object>" for a disk that isn't mounted, COMPUTER, or the
   Trash's files folder) and what it is */
enum { TREE_FOLDER, TREE_PIN, TREE_QUICK, TREE_DRIVE, TREE_COMPUTER, TREE_TRASH };
void tree_set_context(void (*fn)(const char *path, int kind, int x_root, int y_root));
void tree_set_middle(void (*fn)(const char *path));   /* (a middle-click on a folder: opened in a new tab) */
/* Quick access: the folders pinned (the user's usual ones, and GTK's bookmarks, shared with other programs) */
int tree_pinned(const char *path);
int tree_pins(const char **paths, int max);   /* (Quick access's folders: their paths, for its view) */
void tree_show_quick(void);                   /* (Quick access chosen: its view is shown) */
int tree_trash_check(void);   /* (its icon: full or empty, as it is now): 1 when there's something in it */
void tree_pin(const char *path, int on);
void tree_visited(const char *path);          /* (gone to: first in History) */

/* options.c: what Folder Options sets for Explorer, and running Windows programs through Wine (or what's set) */
enum { WIN_EXE = 1, WIN_MSI, WIN_BAT };
void options_load(void);
int options_automount(void);   /* removable disks mounted when they're plugged in */
int windows_kind(const char *type, const char *name);   /* a WIN_*, or 0: not a Windows program */
int windows_run(const char *path, int kind, char *err, size_t en);   /* -1: why in err (may be empty) */

/* exeicon.c: Windows programs' own icons, read in the background (and kept in ~/.cache/deskpad) */
void exeicon_init(void (*on_arrived)(void));   /* on_arrived: some came in: ask again */
const char *exeicon_get(const char *path);     /* its icon's name for icons_lookup(); NULL: none (yet) */
void exeicon_forget_pending(void);             /* (another folder: the ones not read yet aren't wanted) */

/* View > Thumbnails' pictures: common/thumbs.c */
#include "thumbs.h"

/* disks.c: the disks, through UDisks2, and phones/portable devices through MTP (My Computer) */
#define MAX_VOLUMES 64
#define COMPUTER "computer:///"   /* (My Computer's place, as Explorer's history and tabs keep it) */
typedef struct {
	char obj[256], drive[256];        /* (UDisks' objects, or "mtp:usb:BBB,DDD" for an MTP device) */
	char device[32], mount[4096], fstype[32], name[192], icon_buf[64];
	const char *desc, *icon;          /* "Local Disk", "Removable Disk", "CD Drive", "Portable Device"; the icon's name */
	unsigned long long size;
	int mountable, removable, optical, ejectable, can_poweroff, empty, system, mtp;
} Volume;
enum { DISK_MOUNT, DISK_UNMOUNT, DISK_EJECT, DISK_POWEROFF };
typedef void (*DiskDone)(int ok, const char *text, void *arg);   /* text: where it's mounted, or what went wrong */
int disks_init(void (*on_changed)(void));   /* -1: no UDisks and no MTP devices */
void disks_refresh(void);                   /* (re-checks MTP devices and mounts; notifies if anything changed) */
int disks_ready(void);
int disks_list(const Volume **out);          /* (rebuilt as disks come and go: copy what's kept) */
int disks_space(const Volume *v, unsigned long long *total, unsigned long long *free_);   /* -1: not mounted */
int disks_do(const Volume *v, int what, DiskDone done, void *arg);
const Volume *disks_for_path(const char *path);

/* mtp.c: phones and portable players over MTP (used by disks.c) */
void mtp_init(void (*on_changed)(void));
void mtp_refresh(void);
int mtp_volumes(Volume *out, int max);
int mtp_do(const Volume *v, int what, DiskDone done, void *arg);
int mtp_is_obj(const char *obj);

/* imaging.c: scanners and cameras, for My Computer (SANE's scanimage, gPhoto2), opened in the Scanner and Camera Wizard */
typedef struct {
	int camera;
	char id[256], name[192];          /* (SANE's device, or gPhoto2's port; what it's called) */
} Imager;
int imaging_list(const Imager **out);   /* (looked for in the background the first time: My Computer's shown again) */
void imaging_refresh(void);
void imaging_open(const Imager *d);

/* open.c: opening files and launchers (.desktop files: their program, or address; an untrusted one asked about
   first); programs started on their own */
typedef struct {
	char type[32], name[256], exec[2048], url[2048], icon[512], dir[1024];
	int terminal, hidden;
} Launcher;
void explorer_launch(char *const argv[], const char *dir);
void explorer_open(const char *path);
int launcher_is(const char *path);                  /* a .desktop file */
int archive_is(const char *name);   /* (an archive, by its name's ending) */
void archive_run(const char *mode, char **paths, int n);   /* deskpad-archive --extract-here, --extract-to, --add */
int picture_is(const char *name);   /* (one the desktop can show, by its name's ending) */
void picture_to_desktop(const char *path);        /* its picture, in place of what was there */
void pictures_to_show(char **paths, int n);       /* into its slide show */
int launcher_read(const char *path, Launcher *l);   /* 0 when it's one */
void launcher_drop(const char *path, char **files, int n);   /* (files dropped on it: asked first when not trusted) */

/* progress.c: copies or moves into dir (was_cut: pasted after Cut), in the background, with the progress box
   when it takes a while; after(ok) once it's done. -1 when another is going on, or it couldn't start */
int xfer_start(char **paths, int n, const char *dir, int move, int was_cut, void (*after)(int ok));
int xfer_busy(void);   /* (one is going on, or being asked about) */

/* desktop.c: the desktop's icons (deskpad-explorer --desktop) */
int desktop_main(void);

/* driveprops.c: a disk's Properties (General: how full; Tools: Check Now, Optimize); where: its mount point, "/", or
   "disk:<UDisks object>" */
void drive_properties(const char *where);

/* search.c: files by name, in a folder and the ones under it, found in the background */
void search_start(const char *root, const char *query, int hidden, void (*on_found)(void));
void search_stop(void);
int search_take(char ***paths);   /* (what's come in since: the caller frees each, and the array) */
int search_running(void);

/* fm1.c: org.freedesktop.FileManager1 ("Show in Folder": a folder with the file selected), answered by the desktop's */
void fm1_start(void);


/* network.c: SMB / SFTP network shares (gio mount + sshfs fallback) */
int network_mount_uri(const char *uri, char *mount_out, size_t mount_n, char *err, size_t errn);
void network_open_dialog(UiWindow *owner, void (*on_mounted)(const char *path));

/* rename.c */
int fs_stem(const char *name);                       /* how much of it comes before the extension */
int fs_rename(const char *from, const char *to);     /* 0 ok; -1 errno (EEXIST: never over another) */
/* the first-th typed over, and the others the same with numbers: "Trip.jpg", "Trip (1).jpg"... now[i]: where each is after
   (the caller's to free; may be NULL). How many couldn't be (*err: why the first of them); -1: none was touched. One thing to undo */
int rename_several(char *const *paths, int n, int first, const char *want, char **now, int *err);
void rename_failed(int failed, int err);             /* (said, when it returned anything but 0) */

/* undo.c */
enum { UNDO_RENAME, UNDO_MOVE, UNDO_COPY, UNDO_DELETE, UNDO_NEW };
void undo_begin(int kind);
void undo_add(const char *from, const char *to);
void undo_end(void);
void undo_note(int kind, const char *from, const char *to);
void undo_transfer(char **paths, int n, const char *dir, int move);
void undo_transfer_done(void);
const char *undo_label(void);
extern void (*undo_reload)(void);
extern void (*undo_renamed)(const char *was, const char *is);
void undo_do(void);

/* ---- the window's and the desktop's (ops.c, menus.c) ---- */

/* the New menu's: a folder, a text document, or one of the files in the Templates folder (copied); read again each
   time the menu opens */
#define MAX_TEMPLATES 30
extern char *tmpl_path[MAX_TEMPLATES], *tmpl_label[MAX_TEMPLATES];
extern int ntmpl;
void templates_read(void);
/* "Copy as path": each in quotes, on its own line */
void copy_quoted(char *const *v, int n);

#endif
