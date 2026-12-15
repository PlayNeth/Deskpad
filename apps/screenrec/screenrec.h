/* deskpad-screenrec: what the window (main.c) and the encoders' side (encoders.c) share. */
#ifndef DESKPAD_SCREENREC_H
#define DESKPAD_SCREENREC_H

#include <limits.h>
#include <sys/types.h>

/* how an encoder is told what to aim for */
typedef enum {
	RC_CRF,   /* constant rate factor: a quality held, the bits it takes (the software encoders') */
	RC_CQP,   /* constant quantizer: the same coarseness for every frame */
	RC_ICQ,   /* the hardware encoders' quality mode (VA-API and Quick Sync's ICQ, NVENC's CQ) */
	RC_CBR,   /* constant bit rate */
	RC_VBR,   /* a bit rate on average, up to a maximum */
	NRC
} RateMode;

typedef enum { F_X264, F_X265, F_SVT, F_VPX, F_VAAPI, F_NVENC, F_QSV, NFAMILY } Family;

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
	int lossy;   /* it takes a bit rate */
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

/* a recording, as the window describes it */
typedef struct {
	char display[128];               /* the X display it's taken from */
	int x, y, w, h;                  /* the part of the screen */
	int fps, pointer;
	int out_h;                       /* the picture made this tall (0: left as it is) */
	int venc, rc, quality, kbps, max_kbps, preset, gop_seconds;
	int desktop_audio, microphone;
	int aenc, akbps, avbr, arate;
	int container;
	char path[PATH_MAX];
} Recording;

/* finds which encoders this FFmpeg has (0: there's no ffmpeg to run), and starts trying the hardware ones;
   encoders_poll says when the trials are over (1), having marked each */
int encoders_find(void);
int encoders_poll(void);
void encoders_abandon(void);

/* 0 when the file format takes both; 1: not this video, 2: not this audio */
int container_refuses(const Container *c, const VideoEnc *v, const AudioEnc *a);

/* the ffmpeg command for it (a malloc'd argv of malloc'd strings; NULL: out of memory) */
char **recording_argv(const Recording *r);
void recording_argv_free(char **argv);

#endif
