/* deskpad-screenrec: what the window (main.c) and the encoders' side (encoders.c) share. */
#ifndef DESKPAD_SCREENREC_H
#define DESKPAD_SCREENREC_H

#include <X11/Xlib.h>
#include <limits.h>
#include <stddef.h>
#include <sys/types.h>

/* how an encoder is told what to aim for */
typedef enum {
	RC_CRF,   /* constant rate factor: a quality held, the bits it takes (the software encoders') */
	RC_CQP,   /* constant quantizer: the same coarseness for every frame */
	RC_ICQ,   /* the hardware encoders' quality mode (VA-API and Quick Sync's ICQ, NVENC's CQ, AMF's QVBR) */
	RC_CBR,   /* constant bit rate */
	RC_VBR,   /* a bit rate on average, up to a maximum */
	NRC
} RateMode;

typedef enum { F_X264, F_X265, F_SVT, F_VPX, F_VAAPI, F_NVENC, F_QSV, F_AMF, F_VULKAN, NFAMILY } Family;

typedef struct {
	const char *id;      /* FFmpeg's name for it: "h264_vaapi" */
	const char *label;   /* "H.264 (VA-API)" */
	Family family;
	const char *codec;   /* "h264", "hevc", "av1", "vp9": what a file format is asked about */
	int built;           /* this FFmpeg has it */
	int ok;              /* ...and it works here (a hardware one: a trial run encoded two frames) */
	char device[64];     /* (VA-API: the card it worked on) */
} VideoEnc;

/* what a family of encoders can be told */
typedef struct {
	unsigned modes;                 /* (1 << RC_...) of each mode it has */
	int qmin, qmax, qdef;           /* the quality number's range, lower being better */
	const char *const *presets;     /* fastest first; NULL: it has none */
	int npresets, preset_def;
} FamilyInfo;

typedef struct {
	const char *id, *label, *codec;
	const char *ext;   /* the kind of file it makes by itself, with no picture: "opus", "m4a" */
	int lossy;         /* it takes a bit rate */
	int vbr;     /* ...and can be left to vary it */
	int built;
} AudioEnc;

typedef struct {
	const char *ext, *label;
	const char *video, *audio;   /* the codecs it holds, between spaces (NULL: any) */
} Container;

extern VideoEnc video_encs[];
extern const int nvideo_encs;
extern AudioEnc audio_encs[];
extern const int naudio_encs;
extern const Container containers[];
extern const int ncontainers;

const FamilyInfo *family_info(const VideoEnc *e);
/* the quality number's range in a mode, and the usual one */
void quality_range(const VideoEnc *e, int rc, int *lo, int *hi, int *def);

/* a recording, as the window describes it */
typedef struct {
	int sound_only;                  /* no picture: what follows of one, down to the sound, isn't looked at */
	char display[128];               /* the X display it's taken from */
	int x, y, w, h;                  /* the part of the screen */
	int fps, pointer;
	int out_h;                       /* the picture made this tall (0: left as it is) */
	int venc, rc, quality, kbps, max_kbps, preset, gop_seconds;
	int desktop_audio, microphone;
	int separate;                    /* (both: a track each, where they'd be mixed into one) */
	int aenc, akbps, avbr, arate;
	int container;
	char path[PATH_MAX];
} Recording;

/* finds which encoders this FFmpeg has (0: there's no ffmpeg to run), and starts trying the hardware ones;
   encoders_poll says when the trials are over (1), having marked each */
int encoders_find(void);
int encoders_poll(void);
void encoders_abandon(void);

/* the extension of a recording with no picture: the sound encoder's own kind of file, or Matroska's for sound
   when there are two tracks to hold (few of the others can) */
const char *sound_ext(const AudioEnc *a, int tracks);
/* 0 when the file format takes both; 1: not this video, 2: not this audio */
int container_refuses(const Container *c, const VideoEnc *v, const AudioEnc *a);

/* the ffmpeg command for it (a malloc'd argv of malloc'd strings; NULL: out of memory) */
char **recording_argv(const Recording *r);
/* ...and the one that makes one file of a paused recording's parts (list: their names, as FFmpeg's concat reads
   them) */
char **joining_argv(const Recording *r, const char *list);
void recording_argv_free(char **argv);

/* ----- the recording under way (record.c) ----- */

typedef enum {
	REC_IDLE,
	REC_COUNTDOWN,   /* about to begin */
	REC_RECORDING,
	REC_PAUSING,     /* the part before the pause being finished */
	REC_PAUSED,
	REC_FINISHING    /* the file being finished: the last part, then the parts joined */
} RecState;

RecState rec_state(void);
/* begins it, in that many seconds (r->path: the file it will be) */
void rec_start(const Recording *r, int delay);
void rec_pause(void);   /* ...or goes on, when it's paused */
void rec_stop(void);    /* (while it counts down: called off) */
long rec_seconds(void);
void rec_describe(char *out, size_t n);   /* how it's going, in a line */
int rec_event(XEvent *e);                 /* (the tray icon's; 1: it was) */
void rec_abandon(void);
/* (main.c's) the state changed, or half a second went by; it ended: the file saved (NULL: none), what went wrong
   (NULL: nothing) */
void rec_changed(void);
void rec_ended(const char *saved, const char *error);

/* ----- the bar shown over a game (overlay.c) ----- */

void overlay_show(void);
void overlay_hide(void);
int overlay_shown(void);
void overlay_update(void);
int overlay_event(XEvent *e);
/* (main.c's) what its buttons do, where it goes, and that it's gone */
void bar_record(void);
void bar_pause(void);
void bar_settings(void);
void bar_hidden(void);
void pointer_monitor(int *x, int *y, int *w, int *h);   /* the monitor the pointer is on */

#endif
