/* Movie Maker: a video editor laid out as Vegas's. The project (project.c) is tracks of events on a timeline, each
 * event a stretch of a file (or a title, or a colour); a picture at any moment is the video tracks' events laid on
 * one another (render.c), the sound their audio tracks' mixed (mix.c); play.c plays them, the windows are main.c's
 * (the menus, the docked panels, the preview) and timeline.c's. mmio.h reads and writes the files. */
#ifndef DESKPAD_MM_H
#define DESKPAD_MM_H

#include "config.h"
#include "i18n.h"
#include "mmio.h"
#include "ui.h"

#include <stdint.h>

/* ---------- the project (project.c) ---------- */

typedef enum { EV_MEDIA, EV_TITLE, EV_COLOR } EvKind;
typedef enum { TR_VIDEO, TR_AUDIO } TrackKind;
typedef enum { TX_CROSSFADE, TX_DIP, TX_WIPE, TX_SLIDE, TX_IRIS, TX_COUNT } TransKind;   /* (where two overlap) */

#define ENV_MAX 32   /* (an envelope's points, at most) */

typedef struct {
	double t, v;         /* (seconds from the event's start; 0..1) */
} EnvPoint;

typedef struct {
	EvKind kind;
	char *path;            /* (EV_MEDIA: the file) */
	double start, length;  /* (on the timeline, seconds) */
	double offset;         /* (EV_MEDIA: where in the file it starts) */
	double fade_in, fade_out;
	double level;          /* (video: its opacity 0..1; audio: its gain, 1 = as it is) */
	int group;             /* (events moved together, a file's picture and its sound: 0 none) */
	int selected;
	TransKind trans;       /* (how it comes in over the one before, where they overlap) */
	char *text;            /* (EV_TITLE: lines split by \n) */
	uint32_t color;        /* (EV_TITLE: the text's; EV_COLOR: the colour; 0xRRGGBB) */
	uint32_t back;         /* (EV_TITLE: behind the text, 0xAARRGGBB: 0 transparent) */
	int size;              /* (EV_TITLE: the text's height, in the project's pixels) */
	/* (a picture's Pan/Crop, Vegas's: how far it's zoomed in (0 not, 1 twice as big...) and where the middle shown
	   is, off the picture's own middle (-0.5..0.5 of its size); [0] at the start, [1] at the end when pan_end:
	   moved from one to the other across the event) */
	double zoom[2], pan_x[2], pan_y[2];
	int pan_end;
	double pan_cut[2];     /* (split since: how much of the move was before its start, and is after its end, 0..1) */
	/* (a picture's Video FX: brightness, contrast and saturation -1..1, a blur 0..20 pixels at 1080 lines high,
	   sepia; all 0: none) */
	double fx_bright, fx_contrast, fx_sat, fx_blur;
	int fx_sepia;
	/* (its envelope: volume on an audio track, opacity on a video track; n_env 0: none, in time order. Points before 0
	   or past length are kept when it's trimmed or split) */
	int n_env;
	EnvPoint env[ENV_MAX];
	int id;                /* (while running: which one it is, wherever sorting puts it; not saved) */
} Event;

double env_value(const Event *e, double t);   /* (its envelope at t seconds from its start: 1 without one) */
void env_shift(Event *e, double by);          /* (its points' times, its start having moved: where they were on the timeline) */
void pan_at(const Event *e, double t, double *zoom, double *px, double *py);   /* (its Pan/Crop at t from its start) */
void pan_split(Event *left, Event *right, double at);   /* (both the whole event yet: each left its part of the move) */
void pan_whole(Event *e);     /* (its ends where the move is at its start and its end: a whole move of its own) */
int fx_any(const Event *e);
/* fx.c: an event's Video FX on a picture (w x h, premultiplied ARGB), at `scale` of the project's lines */
void fx_apply(const Event *e, uint32_t *px, int w, int h, double scale);

typedef struct {
	TrackKind kind;
	char name[64];
	double level;          /* (video: opacity; audio: volume, linear) */
	double pan;            /* (audio: -1 left .. 1 right) */
	int mute, solo;
	int height;            /* (on the timeline, pixels unscaled) */
	Event *ev;
	int nev, cap;          /* (kept sorted by start) */
} Track;

typedef struct {
	double t;
	char name[64];
} Marker;

typedef struct {
	char path[4096];       /* ("" until saved) */
	int w, h, fps_num, fps_den;
	Track *tr;
	int ntr;
	Marker *mk;
	int nmk;
	char **media;          /* (the Project Media list: paths) */
	int nmedia;
	double loop_a, loop_b; /* (the loop region: a == b none) */
	int modified;
} Project;

extern Project P;
extern int mm_next_group;

void project_new(void);    /* (an empty project: two video tracks, two audio tracks, 1920x1080 29.97) */
void project_free(void);
int project_load(const char *path, char *err, size_t errn);   /* (-1: it couldn't be, and the project there is stays) */
int project_save(const char *path, char *err, size_t errn);
double project_length(void);            /* (where the last event ends) */
/* a copy of the tracks, events and size, for the threads that render and mix while the project is edited */
Project *project_snapshot(void);
void project_snapshot_free(Project *p);
double project_fps(void);
double frame_snap(double t);            /* (to the nearest frame) */

Track *track_add(TrackKind kind, int at);
void track_remove(int i);
Event *event_add(int track, const Event *e);   /* (a copy, strings duplicated; the track kept sorted) */
Event *event_find(int id, int *track, int *i);   /* (the one with that id, and where it is, each NULL when it isn't wanted) */
void event_remove(int track, int i);
void event_free_fields(Event *e);
void track_sort(Track *t);
void media_add(const char *path);
int media_find(const char *path);
void media_relink(const char *from, const char *to);   /* (Locate File: every use of it follows) */
extern int project_relinked;   /* (files found beside the project, not where it said, at the last load) */

/* undo: the whole project, written as it would be saved, before each change */
void undo_push(const char *what);
int undo(void);
int redo(void);
const char *undo_name(void);
const char *redo_name(void);
void undo_clear(void);

/* ---------- the files' pictures and sound, shared (cache.c) ---------- */

typedef struct {
	char *path;
	MmInfo info;
	int ok;                /* (opened: info is good) */
	char err[256];
	float *peaks;          /* (PEAKS_PER_SEC a second; NULL until worked out) */
	int npeaks;
	float peak_max;        /* (the loudest of them: quiet files' waveforms drawn bigger by it) */
} MediaInfo;

#define PEAKS_PER_SEC 100

MediaInfo *media_info(const char *path);   /* (opened once and kept; NULL: no memory) */
void cache_init(void (*changed)(void));    /* (changed: called on the toolkit's thread when peaks or thumbnails come in) */
void cache_free(void);
/* a small picture of the file at time t, height h: NULL until it's ready (then changed() is called) */
const MmFrame *cache_thumb(const char *path, double t, int h);

/* ---------- a picture of the project (render.c) ---------- */

/* the picture at time t, w x h (the project's shape; a preview's smaller), opaque 0xFFRRGGBB. The MmMedia it reads
   are its own: one Renderer to a thread */
typedef struct Renderer Renderer;
Renderer *renderer_new(int hw);
void renderer_free(Renderer *r);
int render_frame(Renderer *r, const Project *p, double t, uint32_t *out, int w, int h);
/* the first file that couldn't be opened, or read any more: its events are missing from the pictures since (NULL: none) */
const char *renderer_lost(const Renderer *r);

/* ---------- titles (titles.c) ---------- */

void titles_prepare(int w, int h);   /* (the toolkit's thread: every title drawn at that size, for the renderers) */
void titles_keep(int w, int h);      /* (that size's kept from here on: a render's; 0, 0: over) */
void titles_free(void);
const uint32_t *title_get(const Event *e, int w, int h);   /* (any thread: NULL until prepared; let go with title_put) */
void title_put(const uint32_t *px);
void title_dialog(UiWindow *owner, int track, double at, int edit_id);   /* (edit_id: an existing title's id, else 0) */
/* fxdlg.c: a video event's Pan/Crop (which 0) or Video FX (which 1) */
void event_fx_dialog(UiWindow *owner, int id, int which);

/* ---------- the sound of the project (mix.c) ---------- */

typedef struct Mixer Mixer;
Mixer *mixer_new(void);
void mixer_free(Mixer *m);
/* n frames from time t, interleaved stereo float; peak[2]: the loudest each side, for the meters */
void mix(Mixer *m, const Project *p, double t, float *out, int n, float peak[2]);
const char *mixer_lost(const Mixer *m);   /* (as renderer_lost, for the sound) */

/* ---------- playing (play.c) ---------- */

void play_init(void (*frame_ready)(void), void (*position)(double t));
void play_free(void);
void play_start(double from, int loop);
void play_stop(void);
int play_running(void);
const char *play_sound_error(void);   /* (why it plays silent; NULL when it has sound) */
double play_time(void);
/* the preview's picture at t (asked for when not playing: scrubbing, a click on the timeline) */
void preview_request(double t, int w, int h);
/* the latest picture made: its pixels (w x h) until the next call; NULL when none */
const uint32_t *preview_pixels(int *w, int *h, double *t);
void play_peaks(float peak[2]);   /* (the master's, lately) */
void play_project_changed(void);  /* (the project was edited: what was made ahead is redone) */
void play_set_hw_decode(int on);  /* (the preview's files decoded by the graphics card when it can) */

/* ---------- the timeline (timeline.c) ---------- */

Widget *timeline_new(UiWindow *uw);
Widget *transport_new(UiWindow *uw);   /* (Play, Pause, Stop and the rest: main.c puts it under the preview) */
void timeline_layout(int x, int y, int w, int h);
void timeline_changed(void);      /* (the project changed: redrawn) */
void timeline_set_wave_fit(int on);   /* (View > Fit Waveforms: each file's drawn to its loudest, up to 8 times) */
int timeline_wave_fit(void);
void timeline_set_cursor(double t, int follow);
double timeline_cursor(void);
void timeline_zoom(double factor);
int timeline_key(KeySym sym, unsigned state);
int timeline_hover(XEvent *e);   /* (the pointer moving over it unpressed: main.c's event hook passes it on) */
void timeline_on_cursor(void (*cb)(double t));
void timeline_on_edit(void (*cb)(void));
void timeline_drop_media(const char *path, int x, int y);   /* (dragged in from the media panel) */
void timeline_add_part(const char *path, double offset, double len);   /* (the Trimmer's: at the cursor) */
int timeline_overlay_track(double t0, double t1);   /* (a video track free then, else a new one on top) */
void timeline_delete(void);
void timeline_split(void);
int timeline_can_group(int on);      /* (there's something chosen to put in a group; on 0: in one, to take out) */
void timeline_group(int on);
void timeline_trim(int end);         /* (the chosen events' start, or end, brought to the cursor) */
int timeline_snapping(void);
void timeline_toggle(int snap);      /* (snapping; 0: the loop) */
void timeline_select_all(void);
int timeline_has_selection(void);
void timeline_copy(int cut);
void timeline_paste(void);
void timeline_fade(int in_out, double secs);

/* ---------- the Trimmer (trimmer.c) ---------- */

void trimmer_open(const char *path);   /* (one window: another file opened replaces what it shows) */
void trimmer_check(void);    /* (the project changed: closed when its file has left the project) */
void trimmer_close(void);
void trimmer_stop(void);     /* (the project plays: the Trimmer stops) */
void trimmer_redraw(void);   /* (the waveforms came in) */
void trimmer_free(void);

/* ---------- main.c ---------- */

void mm_changed(const char *what);   /* (an edit made: undo kept beforehand by the caller; the title, the preview) */
extern const char *const trans_names[TX_COUNT];   /* (the transitions, as they're said: for _()) */
void mm_status(const char *s);
Config *mm_conf(void);           /* (moviemaker.conf: config_free'd, or let go with mm_conf_save) */
void mm_conf_save(Config *c);
/* a picture's w x h pixels, its rows `stride` pixels apart, put in a window's drawing at x, y */
void mm_put(Surface *s, const uint32_t *px, int stride, int w, int h, int x, int y);
void mm_play(int on);       /* (playing from the cursor, the loop if it's on; or stopped) */
int mm_hw_decoding(void);   /* (Options > Use Hardware Decoding: for renders too) */
int timeline_looping(void);
const char *tc_format(double t, char *buf, size_t n);   /* ("00:00:09;18": hours, minutes, seconds, frames) */
int mm_shortcut(KeySym sym, unsigned state);   /* (Ctrl's and Alt's keys, from another window: the editor's) */

#endif
