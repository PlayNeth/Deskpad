/* deskpad-scanner: the Scanner and Camera Wizard (see main.c). What its parts share. */
#ifndef DESKPAD_SCANNER_H
#define DESKPAD_SCANNER_H

#include "image.h"
#include "job.h"
#include "ui.h"

#include <limits.h>
#include <stdint.h>

/* the wizard's pages, in the order they come */
enum { PG_WELCOME, PG_DEVICE, PG_SCAN, PG_CAMERA, PG_NAME, PG_WORK, PG_FINISH, NPAGES };

enum { WIN_W = 560, WIN_H = 420, BANNER_W = 164, HEADER_H = 58, FOOTER_H = 46 };
#define BODY_Y (HEADER_H + 12)   /* (where an interior page's own controls begin) */
#define BODY_BOTTOM (WIN_H - FOOTER_H - 10)

/* a scanner (SANE's device name) or a camera (gPhoto2's port, its model the name) */
typedef struct {
	int camera;
	char id[256], name[192];
} Device;

#define MAX_DEVICES 32

/* main.c */
extern UiWindow *win;
extern int fake;               /* DESKPAD_SCANNER_FAKE: a scanner and a camera of our own, for trying it out */
extern int quitting;            /* (the window's gone: the tools stopped and waited for, nothing more begun) */
extern char self_exe[PATH_MAX];
extern char work_dir[PATH_MAX - 64];   /* (our temporary folder: previews, thumbnails; gone when we are) */
extern Device device;          /* the one chosen */
void page_add(int page, Widget *w);
void wizard_update(void);      /* (Back and Next enabled as the page's state says now) */
void wizard_go(int page);
int wizard_page(void);
/* the work's done (or not): to the Finish page with what was copied, or (cancelled) back to the name page */
void wizard_work_done(int copied, int failed, int cancelled, const char *error);
/* a tool's command line, made for job_run: scanimage or gphoto2, or (fake) ourselves standing in for it */
char **tool_args(const char *tool, ...);   /* (the arguments after the tool, NULL after them) */
char **args_more(char **argv, ...);        /* (more on the end, NULL after them) */
int tool_installed(const char *tool);
/* "<dir>/<name> 001.<ext>": the first number free from *next on (that number + 1 left in *next) */
void numbered_name(const char *dir, const char *name, const char *ext, int *next, char *out, size_t n);
void open_folder(const char *dir);

/* devices.c: finding them (in the background) */
void devices_page(void);      /* the page's controls */
void devices_find(void);       /* (again: Refresh) */
void devices_entered(void);
int devices_busy(void);
int devices_chosen(void);      /* (one is chosen on the page: Next can go on) */
void devices_preselect(const Device *d);   /* (from the command line: chosen, and kept in the list) */
void devices_cancel(void);
/* what a tool said went wrong: its line with "error" in it, else its last (progress aside) */
void tool_error(const char *out, char *err, size_t n);
const char *line_field(const char *line, int n, char *out, size_t size);   /* (its n-th word, from 0) */

/* scan.c: the scanner's page, and the scan */
void scan_page(void);
void scan_entered(void);       /* (the page is shown: the scanner's options asked for, once per scanner) */
int scan_busy(void);
int scan_start(const char *dir, const char *name, int jpeg);   /* 0: started */
void scan_cancel(void);
void scan_forget(void);        /* (another scanner chosen: its preview and options forgotten) */

/* camera.c: the camera's page (its pictures, ticked to be copied), and the copying */
void camera_page(void);
void camera_entered(void);
int camera_busy(void);
int camera_ticked(void);       /* (how many are ticked) */
int camera_start(const char *dir, const char *name, int delete_after);
void camera_cancel(void);
void camera_forget(void);

/* name page and work page (main.c): what's being done, said as it goes */
void work_status(const char *file, const char *text);
void work_progress(int value, int max);

/* helper.c: what runs in a child of ours, not on the window's time: the stand-ins for scanimage and gphoto2
   (fake), and pictures turned to JPEG or turned round. -1: argv isn't one of these. */
int helper_main(int argc, char **argv);
int picture_save(const char *path, const uint32_t *px, int w, int h, int gray);   /* by its extension; 0 ok */
void fake_camera_ready(void);   /* (its pictures made, where there are none) */

#endif
