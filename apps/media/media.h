/* Media Player and Picture Viewer: FFmpeg's demuxers and decoders (VA-API's hardware decoding when there is one),
 * video frames converted into shared memory for MIT-SHM and drawn scaled with XRender, sound through PulseAudio
 * (the clock the pictures follow). engine.c plays a file; player.c is Media Player's window, viewer.c Picture
 * Viewer's, viz.c the visualization, thumb.c the thumbnails Explorer shows. */
#ifndef DESKPAD_MEDIA_H
#define DESKPAD_MEDIA_H

#include "i18n.h"
#include "ui.h"

#include <stdint.h>

/* ---- engine.c ---- */
typedef struct Media Media;

enum {
	MEDIA_HW = 1,        /* try VA-API */
	MEDIA_NO_AUDIO = 2,  /* (pictures: no sound, no subtitles) */
	MEDIA_ZERO_COPY = 4, /* (with MEDIA_HW: VA surfaces handed over as they are, for DRI3; media_slot_hw) */
};

#define MEDIA_SLOTS 4    /* frames decoded ahead, each in its own shared memory */
#define MEDIA_TRACKS 16

typedef struct {
	uint8_t *px;         /* BGRA (X's 32-bit ZPixmap), stride w * 4 */
	int shmid;           /* (-1: plain memory) */
	int w, h;
} MediaSlot;

typedef struct {
	int slot, serial;
	double pts, dur;     /* seconds */
} MediaFrame;

typedef struct MediaSub {
	double start, end;   /* seconds (end: INFINITY until the next one says) */
	char *text;          /* (lines split by \n) or NULL: a picture */
	uint32_t *px;        /* (a picture's: ARGB, premultiplied) */
	int x, y, w, h;      /* (a picture's place on a canvas of cw x ch) */
	int cw, ch;
	struct MediaSub *next;
} MediaSub;

typedef struct {
	char title[256], artist[256], album[256];
	double duration;               /* seconds (0: not known: a stream) */
	int has_video, has_audio;
	int w, h;                      /* the slots' size: the picture as decoded */
	double aspect;                 /* the picture's width over its height, as shown (non-square pixels too) */
	int orient;                    /* EXIF's 1..8: how to turn (and flip) it to show it upright */
	int still;                     /* a single picture (no time) */
	uint32_t *cover;               /* album art (ARGB), cover_w x cover_h; NULL: none */
	int cover_w, cover_h;
	int naudio, nsubs;             /* tracks to choose from */
	char audio_names[MEDIA_TRACKS][64], sub_names[MEDIA_TRACKS][64];
	char video_codec[32], audio_codec[32];
	int hw;                        /* VA-API decoding the video */
	double fps;
} MediaInfo;

/* wake_fd: written to (8 bytes) when a frame's ready and none was, or when playing ended; err: why not (NULL) */
Media *media_open(const char *path, int flags, int wake_fd, char *err, size_t errn);
void media_close(Media *m);
const MediaInfo *media_info(Media *m);
void media_play(Media *m, int on);
int media_playing(Media *m);
void media_seek(Media *m, double t);
double media_clock(Media *m);
int media_ended(Media *m);
int media_serial(Media *m);
void media_set_volume(Media *m, double v, int mute);   /* v 0..1 */
void media_set_audio(Media *m, int track);
int media_audio(Media *m);
void media_set_sub(Media *m, int track);              /* -1: none */
int media_sub(Media *m);
/* the frames ready, oldest first; one's slot belongs to the caller once taken, until released */
int media_frames(Media *m, MediaFrame *out, int max);
void media_take(Media *m, const MediaFrame *f);        /* (it and every one before it leave the queue) */
void media_release(Media *m, int slot);
const MediaSlot *media_slot(Media *m, int i);
/* a taken slot's VA surface (BGRX), when it holds one in place of pixels; and its use given up (DRI3 couldn't) */
struct AVFrame;
struct AVFrame *media_slot_hw(Media *m, int slot);
void media_zero_copy_off(Media *m);
/* the subtitles showing at t (at most max); the pointers stay good until media_close */
int media_subs_at(Media *m, double t, const MediaSub **out, int max);
/* EXIF's 1..8 for a decoded frame of a stream: JPEG's EXIF orientation, or a display matrix (phones' films) */
struct AVStream;
int media_orient(const struct AVFrame *f, const struct AVStream *st);
/* the last n samples heard (mono, -1..1), for the visualization; 0 when there's no sound playing */
int media_samples(Media *m, float *out, int n);

/* ---- shared by the two windows (common.c) ---- */
extern Display *dpy;
typedef struct {
	Picture pic;         /* (a VA surface's, imported through DRI3: kept while the surface lives) */
	Pixmap pm;
	void *surface, *pool;
	int w, h;
} VideoImport;

#define MAX_IMPORTS 24

typedef struct {
	Pixmap pm;           /* the frame, as decoded (slot's size) */
	Picture pic;
	int w, h;
	Picture show;        /* what's drawn: pic, or the VA surface's picture (show_w x show_h) */
	int show_w, show_h;
	VideoImport imports[MAX_IMPORTS];
	int nimports;
	int hw_held[2];      /* (the VA surfaces shown last and before it: held till the X server's done with them) */
	int seg_attached[MEDIA_SLOTS];
	void *segs;          /* (XShmSegmentInfo[MEDIA_SLOTS]) */
	int shm, pending;    /* MIT-SHM usable; ShmCompletion events still to come */
	int held[MEDIA_SLOTS];
	Media *m;
} VideoOut;
void video_out_init(VideoOut *v, Media *m);
void video_out_free(VideoOut *v);
int video_out_put(VideoOut *v, int slot);              /* the slot's frame into v->pm (released once it's copied) */
int video_out_dri3(void);                              /* DRI3 to import VA surfaces with (1.2 or later: 2) */
int video_out_put_hw(VideoOut *v, int slot, struct AVFrame *f);   /* a VA surface shown as it is; -1: it can't */
int video_out_event(VideoOut *v, XEvent *e);            /* ShmCompletion: 1 when it was one */
/* v->pic drawn into (dx, dy, dw, dh) of dst, turned by EXIF orientation `orient`, scaled to fit that rectangle;
   only what's inside clip */
void video_out_draw(VideoOut *v, Picture dst, const XRectangle *clip, int dx, int dy, int dw, int dh, int orient,
                    int smooth);
GC plain_gc(void);                                    /* (uploads: not clipped as the toolkit's is) */
int wake_pipe(int fds[2]);
void wake_drain(int fd);
void set_fullscreen(UiWindow *uw, int on);
void time_text(char *out, size_t n, double s);       /* "1:05", "1:02:03" */
void reset_idle(void);                                /* (the screen saver kept away while a film plays) */
void hide_pointer(Window w, int hide);

/* ---- viz.c ---- */
#define VIZ_STYLES 6
extern const char *const viz_names[VIZ_STYLES];   /* (N_: Bars, Scope, Swirl, Plasma, Kaleidoscope, Tunnel) */
void viz_draw(Surface *s, int x, int y, int w, int h, const float *samples, int n, int style);
void viz_reset(void);

/* ---- player.c, viewer.c, thumb.c ---- */
int player_main(int argc, char **argv);
int viewer_main(int argc, char **argv);
int thumb_main(int argc, char **argv);   /* --thumbnail IN OUT SIZE (freedesktop's thumbnailer arguments) */

/* ---- mpris.c: MPRIS, so the media keys (and anything else that speaks it) can drive Media Player ---- */
typedef struct {
	int status;                    /* 0 stopped, 1 playing, 2 paused */
	const char *path;              /* what's open (NULL: nothing) */
	const MediaInfo *info;
	int track;                     /* (its place in the playlist) */
	double position, volume;       /* seconds; 0..1 */
	int can_next, can_prev, can_play, can_seek;
} MprisState;
enum { MPRIS_PLAY, MPRIS_PAUSE, MPRIS_PLAY_PAUSE, MPRIS_STOP, MPRIS_NEXT, MPRIS_PREVIOUS, MPRIS_RAISE, MPRIS_QUIT };
void mpris_start(void);
void mpris_update(void);           /* (cheap: what changed since, if anything, announced) */
/* player.c's side */
void player_mpris_state(MprisState *st);
void player_mpris_do(int what);
void player_mpris_seek(double t);  /* seconds */
void player_mpris_volume(double v);

#endif
