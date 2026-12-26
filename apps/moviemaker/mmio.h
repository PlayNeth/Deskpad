/* Movie Maker's media: files read through FFmpeg (mmio.c), the picture rendered out to one (mmexport.c), and the
 * sound played (mmaudio.c). The editor itself (the project, the timeline, the windows) is in the other files and
 * only sees what's here.
 *
 * Times are seconds (double). Pictures are premultiplied 0xAARRGGBB, as common/comp.h's layers are, a row after
 * another with no padding unless a stride says so. Sound is 48000 Hz stereo, float, interleaved (L R L R ...).
 *
 * Threads: an MmMedia is used by one thread at a time (the editor opens a file once for the pictures and once for
 * the sound, each on its own thread); different MmMedia may be used at once on different threads. */
#ifndef DESKPAD_MMIO_H
#define DESKPAD_MMIO_H

#include <stddef.h>
#include <stdint.h>

#define MM_RATE 48000     /* (the sound everywhere: resampled to this) */
#define MM_CHANNELS 2

/* ---------- reading (mmio.c) ---------- */

typedef struct MmMedia MmMedia;

typedef struct {
	int has_video, has_audio;
	int still;              /* (a picture: PNG, JPEG, ...: one frame, shown for as long as the event lasts) */
	int w, h;               /* (as shown: rotation and the sample aspect ratio applied) */
	int fps_num, fps_den;   /* (the video's frame rate: 0/0 when not known or a still) */
	double duration;        /* (seconds; a still's: 0) */
	int rate, channels;     /* (the sound's, as in the file) */
	char vcodec[32], acodec[32], container[32];
} MmInfo;

/* the file opened (hw: decoded by the graphics card when it can, VA-API's, NVDEC's or Quick Sync's, whichever opens
   first; the processor otherwise); NULL, with err said in the user's language */
MmMedia *mm_open(const char *path, int hw, MmInfo *info, char *err, size_t errn);
void mm_close(MmMedia *m);

typedef struct {
	uint32_t *px;           /* (premultiplied 0xAARRGGBB, w x h, no padding) */
	int w, h;
	double pts, dur;        /* (where it starts in the file, and how long it lasts) */
} MmFrame;

/* the frame showing at time t (the last one starting at or before it; past the end, the last), scaled (keeping
   its shape, bigger or smaller) to fit maxw x maxh (0 for one: by the other; both 0: as it is). Frames near the last asked for are
   kept, so playing forwards or stepping one at a time doesn't seek again. NULL: none (no video, or an error).
   The frame is the caller's: mm_frame_free. */
MmFrame *mm_frame(MmMedia *m, double t, int maxw, int maxh);
void mm_frame_free(MmFrame *f);
/* a picture (such pixels as a frame's) made another size, into dst: 0, -1 on an error */
int mm_scale(const uint32_t *src, int sw, int sh, uint32_t *dst, int dw, int dh);

/* the disk (or the stick, or the network) stopped giving the file while it was being read: what mm_frame and mm_audio
   gave since isn't what's in it */
int mm_broken(const MmMedia *m);

/* n frames of sound (MM_RATE, MM_CHANNELS, interleaved float) from time t: the sound's own start taken into
   account, silence where the file has none (before its start, past its end, no audio stream). Reading on from
   where the last call ended doesn't seek. 0, or -1 on an error (out filled with silence then too). */
int mm_audio(MmMedia *m, double t, float *out, int n);

/* the file's loudness for drawing: peaks[i] the biggest absolute sample (0..1, both channels) over each
   1/per_second of it, from the start, count = ceil(duration * per_second). Reads the whole file: called on a
   thread of its own, with its own MmMedia. cancel: when it becomes non-zero, give up (-1). 0, or -1. */
int mm_peaks(MmMedia *m, int per_second, float **peaks, int *count, volatile int *cancel);

/* ---------- rendering out (mmexport.c) ---------- */

typedef enum {
	MM_MP4_H264, MM_MP4_HEVC, MM_WEBM_VP9, MM_WEBM_AV1, MM_MKV_H264_FLAC, MM_MOV_PRORES, MM_GIF, MM_PNG_SEQ,
	MM_AUDIO_FLAC, MM_AUDIO_MP3, MM_AUDIO_WAV, MM_AUDIO_OGG,
	MM_FORMAT_COUNT
} MmFormat;

/* the graphics card's encoders, beside the processor's */
typedef enum { MM_HW_OFF, MM_HW_VAAPI, MM_HW_QSV, MM_HW_NVENC, MM_HW_COUNT } MmHw;

typedef struct {
	MmFormat format;
	int w, h;               /* (even sizes for the video codecs that need them: mm_export_open rounds down) */
	int fps_num, fps_den;
	int quality;            /* (0..100: the encoder's CRF / quantizer from it; 0: from video_kbps instead) */
	int video_kbps;         /* (used when quality is 0) */
	int audio_kbps;         /* (lossy sound) */
	int hw;                 /* (an MmHw: that encoder tried first; the processor's when it won't open) */
} MmExportSettings;

typedef struct MmExport MmExport;

/* the extension a format's file has (".mp4"); its name for menus is the editor's to say */
const char *mm_format_ext(MmFormat f);
int mm_format_has_video(MmFormat f);
int mm_format_has_audio(MmFormat f);
/* can this computer's FFmpeg write it (its encoders built in)? */
int mm_format_available(MmFormat f);

/* a format's encoder of that kind ("hevc_nvenc"), NULL when it has none */
const char *mm_hw_encoder(MmFormat f, MmHw k);
/* can it be used on this computer: opened once, small, to see; the answer kept (the first ask for each encoder
   takes a moment) */
int mm_hw_usable(MmFormat f, MmHw k);

/* path: the file (PNG sequence: a folder, made if need be, frames named 000001.png ...). NULL with err */
MmExport *mm_export_open(const char *path, const MmExportSettings *s, char *err, size_t errn);
/* the next picture: w x h premultiplied (the editor's are opaque), stride pixels a row. 0 or -1 (err kept) */
int mm_export_video(MmExport *e, const uint32_t *px, int stride);
/* the sound going with the pictures so far: n frames, interleaved float. The two may arrive in any order and
   amounts; they're put together by time. 0 or -1 */
int mm_export_audio(MmExport *e, const float *pcm, int n);
/* everything written and the file finished. 0, or -1 with err (the unfinished file removed) */
int mm_export_close(MmExport *e, char *err, size_t errn);
/* given up: the unfinished file removed */
void mm_export_abort(MmExport *e);
/* which encoder it's using ("h264_nvenc", "libx264") */
const char *mm_export_encoder(const MmExport *e);

/* ---------- playing the sound (mmaudio.c) ---------- */

typedef struct MmOut MmOut;

/* the sound card opened (PulseAudio); pull is called on a thread of its own for n frames at a time (fill all of
   it: silence when there's nothing) */
MmOut *mm_out_open(void (*pull)(float *out, int n, void *arg), void *arg, char *err, size_t errn);
void mm_out_close(MmOut *o);
void mm_out_pause(MmOut *o, int paused);   /* (paused: pull isn't called, and what was queued is dropped) */
/* frames heard so far since opened or the last mm_out_reset, the latency taken away: the clock the pictures
   follow while playing */
int64_t mm_out_played(MmOut *o);
void mm_out_reset(MmOut *o);   /* (a jump: what's queued dropped, the count back to 0) */

#endif
