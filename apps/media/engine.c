/* Playing a file: three threads. The reader reads packets (and decodes the subtitles, which are small) into a
 * queue for each decoder; the video decoder converts each frame into a free slot of shared memory (swscale, to
 * BGRA) and queues it for the window, which shows it when the clock reaches it; the sound decoder resamples to
 * 48 kHz stereo and writes to PulseAudio, and what PulseAudio has played is the clock. Without sound the clock is
 * the wall's. A seek bumps the serial: whatever was queued before it is dropped wherever it is. */
#define _GNU_SOURCE
#include "media.h"
#include "util.h"

#include <libavcodec/avcodec.h>
#include <libavfilter/avfilter.h>
#include <libavfilter/buffersink.h>
#include <libavfilter/buffersrc.h>
#include <libavformat/avformat.h>
#include <libavutil/display.h>
#include <libavutil/hwcontext.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
#include <pulse/simple.h>
#include <pulse/error.h>

#include <emmintrin.h>
#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <time.h>
#include <unistd.h>

#define RATE 48000
#define CHUNK 480                 /* frames written at a time: 10 ms (pause and seek are noticed between them) */
#define VIZ_N 4096                /* samples kept for the visualization */
#define MAX_BYTES (24 << 20)      /* the queues' fill: the reader waits past this... */
#define ENOUGH_V 48               /* ...or with this many video packets and */
#define ENOUGH_A 96               /* this many sound packets waiting */

enum { Q_PKT, Q_FLUSH, Q_EOF };

typedef struct QNode {
	AVPacket *pkt;
	int serial, kind;
	struct QNode *next;
} QNode;

typedef struct {
	QNode *first, *last;
	int n;
	int64_t bytes;
} Queue;

enum { S_FREE, S_BUSY, S_READY, S_HELD };

struct Media {
	MediaInfo info;
	AVFormatContext *fmt;
	int vidx, aidx, wake_fd, flags;
	int sub_streams[MEDIA_TRACKS], audio_streams[MEDIA_TRACKS];
	pthread_t reader, vthread, athread;
	int have_reader, have_v, have_a;
	pthread_mutex_t lock;
	pthread_cond_t cond;          /* (one for everything: each waiter looks again at what it waits for) */
	int abort, serial;
	/* seeking */
	int seek_req;
	double seek_to, seek_target;  /* (decoders drop what's before the target: the seek lands on a key frame) */
	int want_audio;               /* (another sound track: the sound decoder opens it at the next flush) */
	int eof, v_eof, a_eof;
	double start;                 /* (the file's first time stamp: times are counted from it) */
	double v_end;                 /* (where the last frame queued ends) */
	Queue vq, aq;
	/* video */
	MediaSlot slots[MEDIA_SLOTS];
	int slot_state[MEDIA_SLOTS];
	MediaFrame ready[MEDIA_SLOTS];
	int nready;
	AVBufferRef *hw_dev;
	/* VA-API without copies (MEDIA_ZERO_COPY): each frame turned to BGRX on the graphics card (its video
	   processor) and handed over as it is, a VA surface, for the window to show through DRI3 */
	AVFrame *hwf[MEDIA_SLOTS];
	int zc;
	AVRational vtb;
	/* the clock */
	int playing;
	double clock_base, clock_cap; /* the position at clock_time; never past clock_cap (what's been written) */
	double clock_time;
	int audio_out;                /* PulseAudio's playing the sound: the clock is its */
	int a_dry;                    /* ...but there's no more of it (or not for a while): the clock goes on by itself */
	float volume;
	int mute;
	/* the visualization: the last samples written, and where the next goes */
	float viz[VIZ_N];
	int viz_pos;
	double viz_latency;           /* (seconds written but not heard yet) */
	/* subtitles: one list per track (sorted by start) */
	MediaSub *subs[MEDIA_TRACKS];
	AVCodecContext *sub_ctx[MEDIA_TRACKS];
	int sub_track;
};

static void wake(Media *m)
{
	uint64_t one = 1;
	if (m->wake_fd >= 0 && write(m->wake_fd, &one, sizeof one) < 0) {
		/* (the pipe's full: the window is behind, and will look anyway) */
	}
}

/* ---------- the queues (under m->lock) ---------- */

static int q_put(Queue *q, AVPacket *pkt, int serial, int kind)
{
	QNode *n = calloc(1, sizeof *n);
	if (!n)
		return -1;
	n->pkt = pkt;
	n->serial = serial;
	n->kind = kind;
	if (q->last)
		q->last->next = n;
	else
		q->first = n;
	q->last = n;
	q->n++;
	q->bytes += pkt ? pkt->size : 0;
	return 0;
}

static QNode *q_get(Queue *q)
{
	QNode *n = q->first;
	if (!n)
		return NULL;
	q->first = n->next;
	if (!q->first)
		q->last = NULL;
	q->n--;
	q->bytes -= n->pkt ? n->pkt->size : 0;
	return n;
}

static void node_free(QNode *n)
{
	if (n) {
		av_packet_free(&n->pkt);
		free(n);
	}
}

static void q_clear(Queue *q)
{
	QNode *n;
	while ((n = q_get(q)))
		node_free(n);
}

/* ---------- the clock ---------- */

static double clock_now_locked(Media *m)
{
	double c = m->clock_base;
	if (m->playing)
		c += now_s() - m->clock_time;
	if (m->audio_out && !m->a_dry && c > m->clock_cap)
		c = m->clock_cap;   /* (PulseAudio's run out: the sound is behind, the pictures wait for it) */
	return c;
}

/* the sound over before the pictures, or missing for a stretch: nothing to wait for, so the clock goes on from where
   it is; and held to the sound again when there's more */
static void sound_dry_locked(Media *m, int dry)
{
	if (m->a_dry == dry)
		return;
	double c = clock_now_locked(m);
	m->clock_base = c;
	m->clock_time = now_s();
	if (!dry)
		m->clock_cap = c;
	m->a_dry = dry;
}

double media_clock(Media *m)
{
	pthread_mutex_lock(&m->lock);
	double c = clock_now_locked(m);
	pthread_mutex_unlock(&m->lock);
	return c;
}

static void clock_set_locked(Media *m, double t)
{
	m->clock_base = m->clock_cap = t;
	m->clock_time = now_s();
}

/* ---------- subtitles ---------- */

/* ASS's dialogue: the text after its eight fields, without {\tags}; \N and \n are line breaks */
static char *ass_text(const char *ass)
{
	const char *p = ass;
	for (int i = 0; i < 8 && p; i++)
		if ((p = strchr(p, ',')))
			p++;
	if (!p)
		p = ass;
	char *out = malloc(strlen(p) + 1), *o = out;
	if (!out)
		return NULL;
	while (*p) {
		if (*p == '{') {
			const char *e = strchr(p, '}');
			if (e) {
				p = e + 1;
				continue;
			}
		}
		if (*p == '\\' && (p[1] == 'N' || p[1] == 'n')) {
			*o++ = '\n';
			p += 2;
			continue;
		}
		if (*p == '\\' && p[1] == 'h') {
			*o++ = ' ';
			p += 2;
			continue;
		}
		if (*p != '\r')
			*o++ = *p;
		p++;
	}
	while (o > out && (o[-1] == '\n' || o[-1] == ' '))
		o--;
	*o = 0;
	return out;
}

static void sub_insert(Media *m, int track, MediaSub *s)
{
	MediaSub **pp = &m->subs[track];
	while (*pp && (*pp)->start <= s->start) {
		if (fabs((*pp)->start - s->start) < 0.001 &&
		    ((*pp)->text && s->text ? !strcmp((*pp)->text, s->text) : (*pp)->w == s->w && (*pp)->h == s->h)) {
			free(s->text);   /* (read again after a seek: had already) */
			free(s->px);
			free(s);
			return;
		}
		pp = &(*pp)->next;
	}
	/* (one open-ended before it ends where this starts: PGS and DVD subtitles say "until the next") */
	for (MediaSub *p = m->subs[track]; p && p->start < s->start; p = p->next)
		if (isinf(p->end) && (!p->next || p->next->start >= s->start))
			p->end = s->start;
	s->next = *pp;
	*pp = s;
}

static void sub_decoded(Media *m, int track, AVSubtitle *sub, double pts, AVCodecContext *ctx)
{
	double start = pts + sub->start_display_time / 1000.0;
	double end = sub->end_display_time && sub->end_display_time != UINT32_MAX ? pts + sub->end_display_time / 1000.0
	                                                                          : INFINITY;
	pthread_mutex_lock(&m->lock);
	if (!sub->num_rects)   /* (an empty one: ends the one showing) */
		for (MediaSub *p = m->subs[track]; p; p = p->next)
			if (isinf(p->end) && p->start < start)
				p->end = start;
	for (unsigned i = 0; i < sub->num_rects; i++) {
		AVSubtitleRect *r = sub->rects[i];
		MediaSub *s = calloc(1, sizeof *s);
		if (!s)
			break;
		s->start = start;
		s->end = end;
		if (r->type == SUBTITLE_BITMAP && r->data[0] && r->data[1] && r->w > 0 && r->h > 0 && r->w <= 8192 && r->h <= 8192) {
			s->px = malloc((size_t)r->w * (size_t)r->h * 4);
			if (!s->px) {
				free(s);
				continue;
			}
			const uint32_t *pal = (const uint32_t *)r->data[1];
			uint32_t ppre[256];
			for (int k = 0; k < 256; k++) {
				uint32_t c = pal[k], a = c >> 24;
				ppre[k] = a << 24 | ((c >> 16 & 255) * a / 255) << 16 | ((c >> 8 & 255) * a / 255) << 8 |
				          (c & 255) * a / 255;
			}
			for (int y = 0; y < r->h; y++) {
				const uint8_t *row = r->data[0] + (size_t)y * (size_t)r->linesize[0];
				uint32_t *dst = s->px + (size_t)y * (size_t)r->w;
				for (int x = 0; x < r->w; x++)
					dst[x] = ppre[row[x]];
			}
			s->x = r->x, s->y = r->y, s->w = r->w, s->h = r->h;
			s->cw = ctx->width > 0 ? ctx->width : m->info.w;
			s->ch = ctx->height > 0 ? ctx->height : m->info.h;
		} else {
			s->text = r->ass ? ass_text(r->ass) : r->text ? strdup(r->text) : NULL;
			if (!s->text || !*s->text) {
				free(s->text);
				free(s);
				continue;
			}
		}
		sub_insert(m, track, s);
	}
	pthread_mutex_unlock(&m->lock);
}

static void sub_packet(Media *m, int track, AVPacket *pkt, AVRational tb, double start)
{
	AVCodecContext *c = m->sub_ctx[track];
	if (!c)
		return;
	AVSubtitle sub;
	int got = 0;
	if (avcodec_decode_subtitle2(c, &sub, &got, pkt) >= 0 && got) {
		double pts = (sub.pts != AV_NOPTS_VALUE ? sub.pts / (double)AV_TIME_BASE
		              : pkt->pts != AV_NOPTS_VALUE ? pkt->pts * av_q2d(tb) : 0) - start;
		if (sub.end_display_time == UINT32_MAX && pkt->duration > 0)   /* (text with no end of its own) */
			sub.end_display_time = (uint32_t)(pkt->duration * av_q2d(tb) * 1000 + sub.start_display_time);
		sub_decoded(m, track, &sub, pts, c);
		avsubtitle_free(&sub);
	}
}

static AVCodecContext *open_decoder(AVStream *st)
{
	const AVCodec *codec = avcodec_find_decoder(st->codecpar->codec_id);
	AVCodecContext *c = codec ? avcodec_alloc_context3(codec) : NULL;
	if (!c)
		return NULL;
	if (avcodec_parameters_to_context(c, st->codecpar) < 0) {
		avcodec_free_context(&c);
		return NULL;
	}
	c->pkt_timebase = st->time_base;
	if (avcodec_open2(c, codec, NULL) < 0)
		avcodec_free_context(&c);
	return c;
}

/* a subtitle file of the same name beside it (film.srt, film.en.srt...): read whole, as a track of its own */
static void external_subs(Media *m, const char *path)
{
	static const char *const exts[] = {".srt", ".ass", ".ssa", ".vtt", NULL};
	char dir[4096], base[1024];
	const char *slash = strrchr(path, '/');
	snprintf(dir, sizeof dir, "%.*s", slash ? (int)(slash - path) : 1, slash ? path : ".");
	snprintf(base, sizeof base, "%s", slash ? slash + 1 : path);
	char *dot = strrchr(base, '.');
	if (dot)
		*dot = 0;
	for (int e = 0; exts[e] && m->info.nsubs < MEDIA_TRACKS; e++) {
		char sp[6000];
		snprintf(sp, sizeof sp, "%s/%s%s", dir, base, exts[e]);
		AVFormatContext *f = NULL;
		if (access(sp, R_OK) != 0 || avformat_open_input(&f, sp, NULL, NULL) < 0)
			continue;
		int si = av_find_best_stream(f, AVMEDIA_TYPE_SUBTITLE, -1, -1, NULL, 0);
		AVCodecContext *c = si >= 0 ? open_decoder(f->streams[si]) : NULL;
		if (c) {
			int track = m->info.nsubs++;
			m->sub_streams[track] = -1;
			snprintf(m->info.sub_names[track], sizeof m->info.sub_names[0], "%.56s%s", base, exts[e]);
			m->sub_ctx[track] = c;
			AVPacket *pkt = av_packet_alloc();
			while (pkt && av_read_frame(f, pkt) >= 0) {
				if (pkt->stream_index == si)
					sub_packet(m, track, pkt, f->streams[si]->time_base, 0);
				av_packet_unref(pkt);
			}
			av_packet_free(&pkt);
		}
		avformat_close_input(&f);
	}
}

static void track_name(char *out, size_t n, AVStream *st, int i, const char *kind)
{
	const AVDictionaryEntry *lang = av_dict_get(st->metadata, "language", NULL, 0);
	const AVDictionaryEntry *title = av_dict_get(st->metadata, "title", NULL, 0);
	if (title && lang)
		snprintf(out, n, "%s (%s)", title->value, lang->value);
	else if (title || lang)
		snprintf(out, n, "%s", (title ? title : lang)->value);
	else
		snprintf(out, n, "%s %d", kind, i + 1);
}

int media_subs_at(Media *m, double t, const MediaSub **out, int max)
{
	int n = 0;
	pthread_mutex_lock(&m->lock);
	int tr = m->sub_track;
	if (tr >= 0 && tr < m->info.nsubs)
		for (MediaSub *s = m->subs[tr]; s && s->start <= t && n < max; s = s->next)
			if (t < s->end)
				out[n++] = s;
	pthread_mutex_unlock(&m->lock);
	return n;
}

/* ---------- video ---------- */

static enum AVPixelFormat get_format(AVCodecContext *c, const enum AVPixelFormat *fmts)
{
	(void)c;
	for (const enum AVPixelFormat *p = fmts; *p != AV_PIX_FMT_NONE; p++)
		if (*p == AV_PIX_FMT_VAAPI)
			return *p;
	for (const enum AVPixelFormat *p = fmts; *p != AV_PIX_FMT_NONE; p++)   /* (no VA-API for this one: software) */
		if (!(av_pix_fmt_desc_get(*p)->flags & AV_PIX_FMT_FLAG_HWACCEL))
			return *p;
	return fmts[0];
}

static int hw_capable(const AVCodec *codec)
{
	for (int i = 0;; i++) {
		const AVCodecHWConfig *cfg = avcodec_get_hw_config(codec, i);
		if (!cfg)
			return 0;
		if (cfg->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX && cfg->device_type == AV_HWDEVICE_TYPE_VAAPI)
			return 1;
	}
}

static AVCodecContext *open_video(Media *m, AVStream *st, int hw)
{
	const AVCodec *codec = avcodec_find_decoder(st->codecpar->codec_id);
	AVCodecContext *c = codec ? avcodec_alloc_context3(codec) : NULL;
	if (!c || avcodec_parameters_to_context(c, st->codecpar) < 0) {
		avcodec_free_context(&c);
		return NULL;
	}
	c->pkt_timebase = st->time_base;
	if (hw && hw_capable(codec) && (m->hw_dev || av_hwdevice_ctx_create(&m->hw_dev, AV_HWDEVICE_TYPE_VAAPI, NULL, NULL, 0) == 0)) {
		c->hw_device_ctx = av_buffer_ref(m->hw_dev);
		c->get_format = get_format;
		m->info.hw = 1;
	} else {
		c->thread_count = 0;   /* (as many as there are processors) */
		c->thread_type = FF_THREAD_FRAME | FF_THREAD_SLICE;
	}
	if (avcodec_open2(c, codec, NULL) < 0) {
		avcodec_free_context(&c);
		m->info.hw = 0;
	}
	return c;
}

static int alloc_slots(Media *m, int w, int h)
{
	size_t size = (size_t)w * h * 4;
	for (int i = 0; i < MEDIA_SLOTS; i++) {
		MediaSlot *s = &m->slots[i];
		s->w = w, s->h = h;
		s->shmid = shmget(IPC_PRIVATE, size, IPC_CREAT | 0600);
		if (s->shmid >= 0) {
			s->px = shmat(s->shmid, NULL, 0);
			if (s->px == (void *)-1) {
				shmctl(s->shmid, IPC_RMID, NULL);
				s->shmid = -1;
				s->px = NULL;
			} else
				shmctl(s->shmid, IPC_RMID, NULL);   /* (gone with its last user, however this ends: Linux still lets
				                                       the X server attach it) */
		}
		if (!s->px) {
			s->px = aligned_alloc(64, (size + 63) & ~(size_t)63);
			if (!s->px)
				return -1;
		}
	}
	return 0;
}

static void free_slots(Media *m)
{
	for (int i = 0; i < MEDIA_SLOTS; i++) {
		MediaSlot *s = &m->slots[i];
		if (!s->px)
			continue;
		if (s->shmid >= 0)
			shmdt(s->px);
		else
			free(s->px);
		s->px = NULL;
	}
}

/* a slot back to the decoder (under m->lock): a VA surface it held goes back too */
static void slot_free_locked(Media *m, int i)
{
	m->slot_state[i] = S_FREE;
	av_frame_free(&m->hwf[i]);
}

const MediaSlot *media_slot(Media *m, int i)
{
	return i >= 0 && i < MEDIA_SLOTS ? &m->slots[i] : NULL;
}

/* EXIF's orientation (JPEG's metadata) or a display matrix (phones' films) as EXIF's 1..8 */
int media_orient(const AVFrame *f, const AVStream *st)
{
	const AVDictionaryEntry *o = av_dict_get(f->metadata, "Orientation", NULL, 0);
	if (o && atoi(o->value) >= 1 && atoi(o->value) <= 8)
		return atoi(o->value);
	const int32_t *matrix = NULL;
	const AVFrameSideData *sd = av_frame_get_side_data(f, AV_FRAME_DATA_DISPLAYMATRIX);
	if (sd)
		matrix = (const int32_t *)sd->data;
#if LIBAVCODEC_VERSION_INT >= AV_VERSION_INT(60, 29, 100)
	if (!matrix) {
		const AVPacketSideData *psd = av_packet_side_data_get(st->codecpar->coded_side_data, st->codecpar->nb_coded_side_data,
		                                                      AV_PKT_DATA_DISPLAYMATRIX);
		if (psd)
			matrix = (const int32_t *)psd->data;
	}
#else
	(void)st;
#endif
	if (!matrix)
		return 1;
	double theta = -av_display_rotation_get(matrix);   /* (clockwise, in degrees) */
	int r = ((int)lround(theta / 90) % 4 + 4) % 4;
	return r == 1 ? 6 : r == 2 ? 3 : r == 3 ? 8 : 1;
}

/* the converter, made again when what it converts changes; big pictures are converted by several threads, each a
   band of rows (swscale's own threading: the bands join without seams) */
typedef struct {
	struct SwsContext *c;
	int sw, sh, sfmt, dw, dh, cs, full;
} Conv;

static void noop_free(void *opaque, uint8_t *data)
{
	(void)opaque, (void)data;   /* (the slot's memory is the engine's) */
}

static void convert(AVFrame *f, MediaSlot *s, Conv *cv)
{
	/* (the frame's own colours: BT.709 for HD, BT.601 otherwise; limited or full range) */
	int cs = f->colorspace == AVCOL_SPC_BT709 ? SWS_CS_ITU709 : f->colorspace == AVCOL_SPC_BT2020_NCL ||
	         f->colorspace == AVCOL_SPC_BT2020_CL ? SWS_CS_BT2020 : f->colorspace == AVCOL_SPC_UNSPECIFIED && f->height >= 720
	         ? SWS_CS_ITU709 : SWS_CS_ITU601;
	int full = f->color_range == AVCOL_RANGE_JPEG || f->format == AV_PIX_FMT_YUVJ420P || f->format == AV_PIX_FMT_YUVJ422P ||
	           f->format == AV_PIX_FMT_YUVJ444P;
	if (!cv->c || cv->sw != f->width || cv->sh != f->height || cv->sfmt != f->format || cv->dw != s->w || cv->dh != s->h ||
	    cv->cs != cs || cv->full != full) {
		sws_freeContext(cv->c);
		cv->c = sws_alloc_context();
		if (!cv->c)
			return;
		long cpus = sysconf(_SC_NPROCESSORS_ONLN);
		int threads = (long)f->width * f->height >= 1280 * 720 ? (int)(cpus < 1 ? 1 : cpus > 8 ? 8 : cpus) : 1;
		av_opt_set_int(cv->c, "srcw", f->width, 0);
		av_opt_set_int(cv->c, "srch", f->height, 0);
		av_opt_set_int(cv->c, "src_format", f->format, 0);
		av_opt_set_int(cv->c, "dstw", s->w, 0);
		av_opt_set_int(cv->c, "dsth", s->h, 0);
		av_opt_set_int(cv->c, "dst_format", AV_PIX_FMT_BGRA, 0);
		av_opt_set_int(cv->c, "sws_flags", f->width == s->w && f->height == s->h ? SWS_BILINEAR : SWS_BICUBIC, 0);
		av_opt_set_int(cv->c, "threads", threads, 0);
		if (sws_init_context(cv->c, NULL, NULL) < 0) {
			sws_freeContext(cv->c);
			cv->c = NULL;
			return;
		}
		sws_setColorspaceDetails(cv->c, sws_getCoefficients(cs), full, sws_getCoefficients(SWS_CS_DEFAULT), 1, 0, 1 << 16,
		                         1 << 16);
		cv->sw = f->width, cv->sh = f->height, cv->sfmt = f->format, cv->dw = s->w, cv->dh = s->h, cv->cs = cs, cv->full = full;
	}
	/* (the slot as the frame to fill: swscale writes straight into the shared memory) */
	AVFrame *dst = av_frame_alloc();
	if (!dst)
		return;
	dst->format = AV_PIX_FMT_BGRA;
	dst->width = s->w, dst->height = s->h;
	dst->data[0] = s->px;
	dst->linesize[0] = s->w * 4;
	dst->buf[0] = av_buffer_create(s->px, (size_t)s->w * s->h * 4, noop_free, NULL, 0);
	if (dst->buf[0])
		sws_scale_frame(cv->c, dst, f);
	av_frame_free(&dst);
	/* (BGRA with no alpha in the source: swscale leaves it opaque, which XRender's 24-bit picture ignores) */
}

/* ---------- VA-API's video processor: a decoded surface to BGRX, on the graphics card ---------- */

#define ZC_FRAMES 3   /* (VA surfaces handed over at once: the window holds two, one waits) */

typedef struct {
	AVFilterGraph *g;
	AVFilterContext *src, *sink;
	int w, h;
	void *frames;   /* (the hw_frames_ctx it was set up for) */
} Vpp;

static void vpp_free(Vpp *v)
{
	avfilter_graph_free(&v->g);
	v->src = v->sink = NULL;
	v->frames = NULL;
}

static int vpp_setup(Vpp *v, const AVFrame *f)
{
	vpp_free(v);
	v->g = avfilter_graph_alloc();
	const AVFilter *buffer = avfilter_get_by_name("buffer"), *scale = avfilter_get_by_name("scale_vaapi"),
	               *sink = avfilter_get_by_name("buffersink");
	if (!v->g || !buffer || !scale || !sink || !f->hw_frames_ctx)
		return -1;
	char args[160];
	snprintf(args, sizeof args, "video_size=%dx%d:pix_fmt=%d:time_base=1/1:pixel_aspect=1/1", f->width, f->height,
	         AV_PIX_FMT_VAAPI);
	AVFilterContext *sc = NULL;
	AVBufferSrcParameters *par = av_buffersrc_parameters_alloc();
	if (!par || avfilter_graph_create_filter(&v->src, buffer, "in", args, NULL, v->g) < 0) {
		av_free(par);
		return -1;
	}
	par->format = AV_PIX_FMT_VAAPI;
	par->hw_frames_ctx = f->hw_frames_ctx;   /* (borrowed: set takes its own reference) */
	int r = av_buffersrc_parameters_set(v->src, par);
	av_free(par);
	if (r < 0 || !(sc = avfilter_graph_alloc_filter(v->g, scale, "bgrx")) ||
	    av_opt_set(sc, "format", "bgr0", AV_OPT_SEARCH_CHILDREN) < 0 || avfilter_init_str(sc, NULL) < 0 ||
	    avfilter_graph_create_filter(&v->sink, sink, "out", NULL, NULL, v->g) < 0 || avfilter_link(v->src, 0, sc, 0) < 0 ||
	    avfilter_link(sc, 0, v->sink, 0) < 0 || avfilter_graph_config(v->g, NULL) < 0) {
		vpp_free(v);
		return -1;
	}
	v->w = f->width, v->h = f->height;
	v->frames = f->hw_frames_ctx->data;
	return 0;
}

/* a decoded VA surface in, a BGRX one out (NULL: it can't) */
static AVFrame *vpp_run(Vpp *v, AVFrame *f)
{
	if ((!v->g || v->w != f->width || v->h != f->height || !f->hw_frames_ctx || v->frames != f->hw_frames_ctx->data) &&
	    vpp_setup(v, f) < 0)
		return NULL;
	AVFrame *out = av_frame_alloc();
	if (!out || av_buffersrc_add_frame_flags(v->src, f, AV_BUFFERSRC_FLAG_KEEP_REF) < 0 ||
	    av_buffersink_get_frame(v->sink, out) < 0 || out->format != AV_PIX_FMT_VAAPI) {
		av_frame_free(&out);
		return NULL;
	}
	return out;
}

static void video_frame(Media *m, AVFrame *f, AVFrame *sw, int serial, Conv *cv, Vpp *vpp)
{
	AVStream *st = m->fmt->streams[m->vidx];
	int64_t ts = f->best_effort_timestamp;
	double pts = ts != AV_NOPTS_VALUE ? ts * av_q2d(st->time_base) - m->start : 0;
	double dur = f->duration > 0 ? f->duration * av_q2d(st->time_base) : m->info.fps > 0 ? 1 / m->info.fps : 0.04;
	if (m->info.still)   /* (a JPEG's EXIF orientation comes with its frame) */
		m->info.orient = media_orient(f, st);
	pthread_mutex_lock(&m->lock);
	int skip = serial != m->serial || pts + dur < m->seek_target - 0.0005;
	int use_zc = m->zc;
	pthread_mutex_unlock(&m->lock);
	if (skip)
		return;
	AVFrame *src = f, *hw = NULL;
	if (f->format == AV_PIX_FMT_VAAPI && use_zc && !(hw = vpp_run(vpp, f))) {
		pthread_mutex_lock(&m->lock);   /* (the video processor can't: copies from here on) */
		m->zc = 0;
		pthread_mutex_unlock(&m->lock);
	}
	if (f->format == AV_PIX_FMT_VAAPI && !hw) {
		av_frame_unref(sw);
		if (av_hwframe_transfer_data(sw, f, 0) < 0)
			return;
		av_frame_copy_props(sw, f);
		src = sw;
	}
	pthread_mutex_lock(&m->lock);
	int s = -1, tokens = hw ? ZC_FRAMES : MEDIA_SLOTS;   /* (VA surfaces: fewer at once, their pool is small) */
	while (!m->abort && serial == m->serial) {
		for (int i = 0; i < tokens && s < 0; i++)
			if (m->slot_state[i] == S_FREE)
				s = i;
		if (s >= 0)
			break;
		pthread_cond_wait(&m->cond, &m->lock);
	}
	if (s < 0) {
		pthread_mutex_unlock(&m->lock);
		av_frame_free(&hw);
		return;
	}
	m->slot_state[s] = S_BUSY;
	m->hwf[s] = hw;   /* (shown as it is: nothing to convert) */
	pthread_mutex_unlock(&m->lock);
	if (!hw)
		convert(src, &m->slots[s], cv);
	pthread_mutex_lock(&m->lock);
	if (serial == m->serial && !m->abort && m->nready < MEDIA_SLOTS) {
		m->slot_state[s] = S_READY;
		m->ready[m->nready++] = (MediaFrame){s, serial, pts, dur};
		m->v_end = pts + dur;
		if (m->nready == 1)
			wake(m);
	} else
		slot_free_locked(m, s);
	pthread_cond_broadcast(&m->cond);
	pthread_mutex_unlock(&m->lock);
}

static void *video_thread(void *arg)
{
	Media *m = arg;
	AVCodecContext *c = open_video(m, m->fmt->streams[m->vidx], m->flags & MEDIA_HW);
	AVFrame *f = av_frame_alloc(), *sw = av_frame_alloc();
	Conv cv = {0};
	Vpp vpp = {0};
	int serial = 0, hw_errors = 0;
	while (f && sw) {   /* (no decoder for it: its packets are taken all the same, or the sound would wait behind them) */
		pthread_mutex_lock(&m->lock);
		while (!m->abort && !m->vq.first)
			pthread_cond_wait(&m->cond, &m->lock);
		if (m->abort) {
			pthread_mutex_unlock(&m->lock);
			break;
		}
		QNode *n = q_get(&m->vq);
		int stale = n->serial != m->serial;
		pthread_cond_broadcast(&m->cond);
		pthread_mutex_unlock(&m->lock);
		if (n->kind == Q_FLUSH) {
			if (c)
				avcodec_flush_buffers(c);
			serial = n->serial;
		} else if (!stale) {
			serial = n->serial;
			int r = c ? avcodec_send_packet(c, n->kind == Q_EOF ? NULL : n->pkt) : 0;
			if (r < 0 && r != AVERROR(EAGAIN) && r != AVERROR_EOF && m->info.hw && ++hw_errors > 8) {
				/* (VA-API keeps failing on this one: software from here on) */
				avcodec_free_context(&c);
				m->info.hw = 0;
				c = open_video(m, m->fmt->streams[m->vidx], 0);
			}
			while (c && avcodec_receive_frame(c, f) == 0) {
				video_frame(m, f, sw, serial, &cv, &vpp);
				av_frame_unref(f);
			}
			if (n->kind == Q_EOF) {
				if (c)
					avcodec_flush_buffers(c);
				pthread_mutex_lock(&m->lock);
				if (serial == m->serial) {
					m->v_eof = 1;
					wake(m);
				}
				pthread_mutex_unlock(&m->lock);
			}
		}
		node_free(n);
	}
	sws_freeContext(cv.c);
	vpp_free(&vpp);
	av_frame_free(&f);
	av_frame_free(&sw);
	avcodec_free_context(&c);
	pthread_mutex_lock(&m->lock);   /* (couldn't decode it: as if it had ended) */
	m->v_eof = 1;
	pthread_mutex_unlock(&m->lock);
	return NULL;
}

int media_frames(Media *m, MediaFrame *out, int max)
{
	pthread_mutex_lock(&m->lock);
	int n = 0;
	for (int i = 0; i < m->nready && n < max; i++)
		if (m->ready[i].serial == m->serial)
			out[n++] = m->ready[i];
	pthread_mutex_unlock(&m->lock);
	return n;
}

void media_take(Media *m, const MediaFrame *f)
{
	pthread_mutex_lock(&m->lock);
	int k = 0;
	for (int i = 0; i < m->nready; i++)
		if (m->ready[i].slot == f->slot) {
			k = i + 1;
			break;
		}
	for (int i = 0; i < k; i++)   /* (the ones before it: skipped, late) */
		if (m->ready[i].slot == f->slot)
			m->slot_state[f->slot] = S_HELD;
		else
			slot_free_locked(m, m->ready[i].slot);
	memmove(m->ready, m->ready + k, (m->nready - k) * sizeof *m->ready);
	m->nready -= k;
	pthread_cond_broadcast(&m->cond);
	pthread_mutex_unlock(&m->lock);
}

void media_release(Media *m, int slot)
{
	pthread_mutex_lock(&m->lock);
	if (slot >= 0 && slot < MEDIA_SLOTS && m->slot_state[slot] == S_HELD)
		slot_free_locked(m, slot);
	pthread_cond_broadcast(&m->cond);
	pthread_mutex_unlock(&m->lock);
}

/* ---------- sound ---------- */

/* the volume, on 16-bit samples, eight at a time: (s * v) >> 15, saturated */
static void scale_s16(int16_t *s, int n, int v)
{
	if (v >= 32768)
		return;
	__m128i vv = _mm_set1_epi16((short)v);
	int i = 0;
	for (; i + 8 <= n; i += 8) {
		__m128i x = _mm_loadu_si128((const __m128i *)(s + i));
		__m128i lo = _mm_mullo_epi16(x, vv), hi = _mm_mulhi_epi16(x, vv);
		__m128i a = _mm_srai_epi32(_mm_unpacklo_epi16(lo, hi), 15), b = _mm_srai_epi32(_mm_unpackhi_epi16(lo, hi), 15);
		_mm_storeu_si128((__m128i *)(s + i), _mm_packs_epi32(a, b));
	}
	for (; i < n; i++)
		s[i] = (int16_t)(s[i] * v >> 15);
}

/* what's written: kept (mono, as floats) for the visualization */
static void viz_keep(Media *m, const int16_t *s, int frames)
{
	const __m128 k = _mm_set1_ps(1.0f / 65536);
	const __m128i ones = _mm_set1_epi16(1);
	int i = 0;
	for (; i + 4 <= frames; i += 4) {
		/* (L + R of four frames: the pairs summed as 32-bit, to floats) */
		__m128i x = _mm_loadu_si128((const __m128i *)(s + 2 * i));
		__m128 v = _mm_mul_ps(_mm_cvtepi32_ps(_mm_madd_epi16(x, ones)), k);
		if (m->viz_pos + 4 <= VIZ_N) {
			_mm_storeu_ps(m->viz + m->viz_pos, v);
			m->viz_pos = (m->viz_pos + 4) & (VIZ_N - 1);
		} else {
			float tmp[4] __attribute__((aligned(16)));
			_mm_store_ps(tmp, v);
			for (int j = 0; j < 4; j++) {
				m->viz[m->viz_pos] = tmp[j];
				m->viz_pos = (m->viz_pos + 1) & (VIZ_N - 1);
			}
		}
	}
	for (; i < frames; i++) {
		m->viz[m->viz_pos] = (s[2 * i] + s[2 * i + 1]) / 65536.0f;
		m->viz_pos = (m->viz_pos + 1) & (VIZ_N - 1);
	}
}

int media_samples(Media *m, float *out, int n)
{
	pthread_mutex_lock(&m->lock);
	if (!m->audio_out || !m->playing || n <= 0 || n > VIZ_N / 2) {
		pthread_mutex_unlock(&m->lock);
		return 0;
	}
	/* (what's heard now: the newest written, less what PulseAudio still holds) */
	int back = (int)(m->viz_latency * RATE);
	if (back < 0)
		back = 0;
	if (back > VIZ_N - n)
		back = VIZ_N - n;
	int start = (m->viz_pos - back - n) & (VIZ_N - 1);
	int first = VIZ_N - start;
	if (first > n)
		first = n;
	memcpy(out, m->viz + start, (size_t)first * sizeof *out);
	if (first < n)
		memcpy(out + first, m->viz, (size_t)(n - first) * sizeof *out);
	pthread_mutex_unlock(&m->lock);
	return n;
}

typedef struct {
	AVCodecContext *c;
	SwrContext *swr;
	pa_simple *pa;
	int16_t *buf;
	int cap, idx;
	AVChannelLayout in_layout;
	int in_rate, in_fmt;
} Audio;

static void audio_open(Media *m, Audio *a, int idx)
{
	avcodec_free_context(&a->c);
	swr_free(&a->swr);
	a->idx = idx;
	if (a->idx >= 0)
		a->c = open_decoder(m->fmt->streams[a->idx]);
	pthread_mutex_lock(&m->lock);
	m->audio_out = a->pa && a->c;   /* (a kind of sound that can't be decoded: the wall's clock) */
	pthread_mutex_unlock(&m->lock);
}

static int resampler(Audio *a, const AVFrame *f)
{
	if (a->swr && a->in_rate == f->sample_rate && a->in_fmt == f->format &&
	    !av_channel_layout_compare(&a->in_layout, &f->ch_layout))
		return 0;
	swr_free(&a->swr);
	av_channel_layout_uninit(&a->in_layout);
	if (av_channel_layout_copy(&a->in_layout, &f->ch_layout) < 0)
		return -1;
	a->in_rate = f->sample_rate;
	a->in_fmt = f->format;
	AVChannelLayout out = AV_CHANNEL_LAYOUT_STEREO;
	if (swr_alloc_set_opts2(&a->swr, &out, AV_SAMPLE_FMT_S16, RATE, &f->ch_layout, f->format, f->sample_rate, 0, NULL) < 0 ||
	    swr_init(a->swr) < 0) {
		swr_free(&a->swr);
		return -1;
	}
	return 0;
}

/* frames (stereo, 16-bit) written to PulseAudio a chunk at a time; end: the position after the last. 0: given up (a
   seek, the end, PulseAudio gone) */
static int audio_write(Media *m, Audio *a, int16_t *s, int frames, double end, int serial)
{
	double start = end - (double)frames / RATE;
	for (int done = 0; done < frames;) {
		pthread_mutex_lock(&m->lock);
		while (!m->abort && !m->playing && serial == m->serial && !m->seek_req)
			pthread_cond_wait(&m->cond, &m->lock);
		int go = !m->abort && serial == m->serial && !m->seek_req;
		int v = m->mute ? 0 : (int)(m->volume * m->volume * m->volume * 32768);   /* (a cube: as loud as it looks) */
		pthread_mutex_unlock(&m->lock);
		if (!go)
			return 0;
		int k = frames - done < CHUNK ? frames - done : CHUNK;
		scale_s16(s + 2 * done, 2 * k, v);
		int err;
		if (pa_simple_write(a->pa, s + 2 * done, (size_t)k * 4, &err) < 0) {
			pthread_mutex_lock(&m->lock);   /* (PulseAudio gone: the wall's clock from here) */
			m->audio_out = 0;
			pthread_mutex_unlock(&m->lock);
			pa_simple_free(a->pa);
			a->pa = NULL;
			return 0;
		}
		done += k;
		pa_usec_t lat = pa_simple_get_latency(a->pa, &err);
		double lat_s = lat == (pa_usec_t)-1 ? 0.0 : lat / 1e6;
		pthread_mutex_lock(&m->lock);
		if (serial == m->serial) {
			double pos = start + (double)done / RATE;
			m->viz_latency = lat_s;
			viz_keep(m, s + 2 * (done - k), k);
			m->clock_cap = pos;
			if (m->playing) {   /* (heard now: what's written less what's still to be heard) */
				m->clock_base = pos - lat_s;
				m->clock_time = now_s();
				if (m->clock_base > pos)
					m->clock_base = pos;
			}
		}
		pthread_mutex_unlock(&m->lock);
	}
	return 1;
}

static void audio_frame(Media *m, Audio *a, AVFrame *f, int serial)
{
	AVStream *st = m->fmt->streams[a->idx];
	double pts = f->best_effort_timestamp != AV_NOPTS_VALUE ? f->best_effort_timestamp * av_q2d(st->time_base) - m->start
	                                                          : NAN;
	if (resampler(a, f) < 0)
		return;
	int want = swr_get_out_samples(a->swr, f->nb_samples);
	if (want > a->cap) {
		int16_t *nb = realloc(a->buf, (size_t)want * 4);
		if (!nb)
			return;
		a->buf = nb;
		a->cap = want;
	}
	uint8_t *out[1] = {(uint8_t *)a->buf};
	int got = swr_convert(a->swr, out, a->cap, (const uint8_t **)f->extended_data, f->nb_samples);
	if (got <= 0)
		return;
	pthread_mutex_lock(&m->lock);
	double target = m->seek_target, cap = m->clock_cap;
	pthread_mutex_unlock(&m->lock);
	if (isnan(pts))
		pts = cap;
	/* (sound that begins after the pictures, or stops for a while: silence up to it, so the clock doesn't jump there.
	   Further than that is a file whose times start again) */
	double gap = pts - (cap > target ? cap : target);
	if (gap > 0.05 && gap < 60) {
		int16_t quiet[2 * CHUNK] = {0};
		for (int left = (int)(gap * RATE), k; left > 0; left -= k) {
			k = left < CHUNK ? left : CHUNK;
			if (!audio_write(m, a, quiet, k, pts - (double)(left - k) / RATE, serial))
				return;
		}
	}
	double end = pts + (double)got / RATE;
	int skip = 0;
	if (pts < target - 0.0005) {   /* (the seek landed before where it was asked to: up to there, dropped) */
		if (end <= target)
			return;
		skip = (int)((target - pts) * RATE);
		if (skip >= got)
			return;
	}
	audio_write(m, a, a->buf + 2 * skip, got - skip, end, serial);
}

static void *audio_thread(void *arg)
{
	Media *m = arg;
	Audio a = {0};
	pthread_mutex_lock(&m->lock);
	int init_aidx = m->aidx;
	pthread_mutex_unlock(&m->lock);
	AVFrame *f = av_frame_alloc();
	pa_sample_spec ss = {.format = PA_SAMPLE_S16LE, .rate = RATE, .channels = 2};
	pa_buffer_attr attr = {.maxlength = (uint32_t)-1, .tlength = RATE * 4 / 1000 * 80, .prebuf = (uint32_t)-1,
	                       .minreq = (uint32_t)-1, .fragsize = (uint32_t)-1};
	int err;
	a.pa = pa_simple_new(NULL, "Deskpad Media Player", PA_STREAM_PLAYBACK, NULL, *m->info.title ? m->info.title : "Media",
	                     &ss, NULL, &attr, &err);
	audio_open(m, &a, init_aidx);
	int serial = 0;
	while (f) {
		pthread_mutex_lock(&m->lock);
		while (!m->abort && !m->aq.first)
			pthread_cond_wait(&m->cond, &m->lock);
		if (m->abort) {
			pthread_mutex_unlock(&m->lock);
			break;
		}
		QNode *n = q_get(&m->aq);
		int stale = n->serial != m->serial;
		int cur_aidx = m->aidx;
		pthread_cond_broadcast(&m->cond);
		pthread_mutex_unlock(&m->lock);
		if (n->kind == Q_FLUSH) {
			serial = n->serial;
			if (cur_aidx != a.idx)
				audio_open(m, &a, cur_aidx);   /* (another track) */
			else if (a.c)
				avcodec_flush_buffers(a.c);
			if (a.pa)
				pa_simple_flush(a.pa, &err);
		} else if (!stale && a.c) {
			serial = n->serial;
			int r = avcodec_send_packet(a.c, n->kind == Q_EOF ? NULL : n->pkt);
			(void)r;
			while (avcodec_receive_frame(a.c, f) == 0) {
				if (a.pa)
					audio_frame(m, &a, f, serial);
				av_frame_unref(f);
			}
			if (n->kind == Q_EOF) {
				avcodec_flush_buffers(a.c);
				if (a.pa)
					pa_simple_drain(a.pa, &err);
				pthread_mutex_lock(&m->lock);
				if (serial == m->serial) {
					sound_dry_locked(m, 1);
					m->a_eof = 1;
					wake(m);
				}
				pthread_mutex_unlock(&m->lock);
			}
		} else if (n->kind == Q_EOF && !stale) {
			pthread_mutex_lock(&m->lock);
			m->a_eof = 1;
			wake(m);
			pthread_mutex_unlock(&m->lock);
		}
		node_free(n);
	}
	if (a.pa)
		pa_simple_free(a.pa);
	av_frame_free(&f);
	avcodec_free_context(&a.c);
	swr_free(&a.swr);
	av_channel_layout_uninit(&a.in_layout);
	free(a.buf);
	return NULL;
}

/* ---------- the reader ---------- */

static int full_locked(Media *m)
{
	return m->vq.bytes + m->aq.bytes > MAX_BYTES ||
	       ((m->vidx < 0 || m->vq.n >= ENOUGH_V) && (m->aidx < 0 || m->aq.n >= ENOUGH_A));
}

static void do_seek(Media *m)
{
	double t = m->seek_to;
	int64_t ts = (int64_t)(t * AV_TIME_BASE);
	if (m->fmt->start_time != AV_NOPTS_VALUE)
		ts += m->fmt->start_time;
	pthread_mutex_unlock(&m->lock);
	if (avformat_seek_file(m->fmt, -1, INT64_MIN, ts, ts, 0) < 0)
		av_seek_frame(m->fmt, -1, ts, AVSEEK_FLAG_BACKWARD);
	pthread_mutex_lock(&m->lock);
	m->serial++;
	q_clear(&m->vq);
	q_clear(&m->aq);
	if (m->aidx != m->want_audio) {   /* (another sound track: the old one's packets aren't read any more) */
		if (m->aidx >= 0)
			m->fmt->streams[m->aidx]->discard = AVDISCARD_ALL;
		m->fmt->streams[m->want_audio]->discard = AVDISCARD_DEFAULT;
		m->aidx = m->want_audio;
	}
	if (m->vidx >= 0)
		q_put(&m->vq, NULL, m->serial, Q_FLUSH);
	if (m->aidx >= 0)
		q_put(&m->aq, NULL, m->serial, Q_FLUSH);
	for (int i = 0; i < m->nready; i++)
		slot_free_locked(m, m->ready[i].slot);
	m->nready = 0;
	m->seek_target = t;
	m->v_end = t;
	m->eof = m->v_eof = m->a_eof = m->a_dry = 0;
	m->seek_req = m->seek_to != t;   /* (asked for another place meanwhile, the seek bar dragged on: there next) */
	if (!m->seek_req)
		clock_set_locked(m, t);
	pthread_cond_broadcast(&m->cond);
}

static void *reader_thread(void *arg)
{
	Media *m = arg;
	AVPacket *pkt = av_packet_alloc();
	while (pkt) {
		pthread_mutex_lock(&m->lock);
		if (m->seek_req && !m->abort)
			do_seek(m);
		while (!m->abort && !m->seek_req && (m->eof || full_locked(m))) {
			if (!m->eof && m->aidx >= 0 && !m->aq.n)   /* (far ahead in the pictures, and no sound among them) */
				sound_dry_locked(m, 1);
			pthread_cond_wait(&m->cond, &m->lock);
		}
		int stop = m->abort, seek = m->seek_req;
		pthread_mutex_unlock(&m->lock);
		if (stop)
			break;
		if (seek)
			continue;
		int r = av_read_frame(m->fmt, pkt);
		if (r == AVERROR(EAGAIN))
			continue;
		pthread_mutex_lock(&m->lock);
		if (r < 0) {   /* (the end, or an error that ends it) */
			m->eof = 1;
			if (m->vidx >= 0)
				q_put(&m->vq, NULL, m->serial, Q_EOF);
			if (m->aidx >= 0)
				q_put(&m->aq, NULL, m->serial, Q_EOF);
			pthread_cond_broadcast(&m->cond);
			pthread_mutex_unlock(&m->lock);
			continue;
		}
		int si = pkt->stream_index, track = -1;
		for (int i = 0; i < m->info.nsubs; i++)
			if (m->sub_streams[i] == si)
				track = i;
		if (si == m->vidx || si == m->aidx) {
			if (si == m->aidx)
				sound_dry_locked(m, 0);
			AVPacket *p = av_packet_clone(pkt);
			if (p && q_put(si == m->vidx ? &m->vq : &m->aq, p, m->serial, Q_PKT) < 0)
				av_packet_free(&p);
			pthread_cond_broadcast(&m->cond);
		}
		pthread_mutex_unlock(&m->lock);
		if (track >= 0)
			sub_packet(m, track, pkt, m->fmt->streams[si]->time_base, m->start);
		av_packet_unref(pkt);
	}
	av_packet_free(&pkt);
	return NULL;
}

/* ---------- album art: decoded once, to ARGB ---------- */

static void decode_cover(Media *m, AVStream *st)
{
	AVCodecContext *c = open_decoder(st);
	AVFrame *f = av_frame_alloc();
	if (c && f && avcodec_send_packet(c, &st->attached_pic) >= 0 && (avcodec_send_packet(c, NULL), 1) &&
	    avcodec_receive_frame(c, f) == 0 && f->width > 0 && f->height > 0 && f->width <= 8192 && f->height <= 8192) {
		struct SwsContext *s = sws_getContext(f->width, f->height, f->format, f->width, f->height, AV_PIX_FMT_BGRA,
		                                      SWS_POINT, NULL, NULL, NULL);
		uint32_t *px = s ? malloc((size_t)f->width * f->height * 4) : NULL;
		if (px) {
			uint8_t *dst[4] = {(uint8_t *)px};
			int stride[4] = {f->width * 4};
			sws_scale(s, (const uint8_t *const *)f->data, f->linesize, 0, f->height, dst, stride);
			size_t n = (size_t)f->width * (size_t)f->height, i = 0;
			__m128i alpha = _mm_set1_epi32((int)0xff000000u);
			for (; i + 4 <= n; i += 4)
				_mm_storeu_si128((__m128i *)(px + i), _mm_or_si128(_mm_loadu_si128((const __m128i *)(px + i)), alpha));
			for (; i < n; i++)
				px[i] |= 0xff000000u;
			m->info.cover = px;
			m->info.cover_w = f->width;
			m->info.cover_h = f->height;
		}
		sws_freeContext(s);
	}
	av_frame_free(&f);
	avcodec_free_context(&c);
}

/* ---------- opening and closing ---------- */

static void meta(Media *m, const char *key, char *out, size_t n)
{
	const AVDictionaryEntry *e = av_dict_get(m->fmt->metadata, key, NULL, 0);
	if (!e && m->aidx >= 0)
		e = av_dict_get(m->fmt->streams[m->aidx]->metadata, key, NULL, 0);
	if (e)
		snprintf(out, n, "%s", e->value);
}

static int is_still(const AVFormatContext *f)
{
	const char *n = f->iformat->name;
	return strstr(n, "_pipe") || !strcmp(n, "image2") || !strcmp(n, "png") || !strcmp(n, "bmp");
}

Media *media_open(const char *path, int flags, int wake_fd, char *err, size_t errn)
{
	Media *m = calloc(1, sizeof *m);
	if (!m) {
		if (err && errn)
			snprintf(err, errn, "%s", strerror(ENOMEM));
		return NULL;
	}
	m->wake_fd = wake_fd;
	m->flags = flags;
	m->vidx = m->aidx = m->want_audio = -1;
	m->sub_track = -1;
	m->volume = 1;
	m->zc = (flags & MEDIA_ZERO_COPY) && (flags & MEDIA_HW);
	for (int i = 0; i < MEDIA_SLOTS; i++)
		m->slots[i].shmid = -1;
	pthread_mutex_init(&m->lock, NULL);
	pthread_cond_init(&m->cond, NULL);
	int r = avformat_open_input(&m->fmt, path, NULL, NULL);
	if (r >= 0)
		r = avformat_find_stream_info(m->fmt, NULL);
	if (r < 0) {
		if (err && errn)
			av_strerror(r, err, errn);
		media_close(m);
		return NULL;
	}
	m->info.orient = 1;
	m->vidx = av_find_best_stream(m->fmt, AVMEDIA_TYPE_VIDEO, -1, -1, NULL, 0);
	if (m->vidx >= 0 && m->fmt->streams[m->vidx]->disposition & AV_DISPOSITION_ATTACHED_PIC) {
		if (!(flags & MEDIA_NO_AUDIO)) {   /* (a song's cover: a picture to show, not a film) */
			decode_cover(m, m->fmt->streams[m->vidx]);
			m->vidx = -1;
		}
	}
	for (unsigned i = 0; i < m->fmt->nb_streams; i++) {
		AVStream *st = m->fmt->streams[i];
		st->discard = AVDISCARD_ALL;
		if (flags & MEDIA_NO_AUDIO)
			continue;
		if (st->codecpar->codec_type == AVMEDIA_TYPE_AUDIO && m->info.naudio < MEDIA_TRACKS) {
			track_name(m->info.audio_names[m->info.naudio], sizeof m->info.audio_names[0], st, m->info.naudio, _("Track"));
			m->audio_streams[m->info.naudio++] = (int)i;
		} else if (st->codecpar->codec_type == AVMEDIA_TYPE_SUBTITLE && m->info.nsubs < MEDIA_TRACKS) {
			AVCodecContext *c = open_decoder(st);
			if (!c)
				continue;
			int t = m->info.nsubs++;
			m->sub_ctx[t] = c;
			m->sub_streams[t] = (int)i;
			track_name(m->info.sub_names[t], sizeof m->info.sub_names[0], st, t, _("Subtitles"));
			st->discard = AVDISCARD_DEFAULT;
		} else if (st->codecpar->codec_type == AVMEDIA_TYPE_VIDEO && !(st->disposition & AV_DISPOSITION_ATTACHED_PIC) &&
		           m->vidx < 0 && !m->info.cover) {
			m->vidx = (int)i;
		}
	}
	if (!(flags & MEDIA_NO_AUDIO)) {
		m->aidx = av_find_best_stream(m->fmt, AVMEDIA_TYPE_AUDIO, -1, m->vidx, NULL, 0);
		if (m->aidx < 0)
			m->aidx = -1;
		m->want_audio = m->aidx;
	}
	if (m->vidx < 0 && m->aidx < 0) {
		if (err && errn)
			snprintf(err, errn, "%s", _("There's no sound or picture in it that can be played."));
		media_close(m);
		return NULL;
	}
	int embedded = m->info.nsubs;
	if (!(flags & MEDIA_NO_AUDIO))
		external_subs(m, path);
	/* (shown from the start: one the file marks to show, else a subtitle file put beside it; else none until chosen) */
	for (int i = 0; i < embedded && m->sub_track < 0; i++)
		if (m->fmt->streams[m->sub_streams[i]]->disposition & (AV_DISPOSITION_DEFAULT | AV_DISPOSITION_FORCED))
			m->sub_track = i;
	if (m->sub_track < 0 && m->info.nsubs > embedded)
		m->sub_track = embedded;
	m->info.has_video = m->vidx >= 0;
	m->info.has_audio = m->aidx >= 0;
	m->info.duration = m->fmt->duration > 0 ? m->fmt->duration / (double)AV_TIME_BASE : 0;
	m->start = m->fmt->start_time != AV_NOPTS_VALUE ? m->fmt->start_time / (double)AV_TIME_BASE : 0;
	m->info.still = m->vidx >= 0 && m->aidx < 0 && is_still(m->fmt);
	const char *slash = strrchr(path, '/');
	snprintf(m->info.title, sizeof m->info.title, "%s", slash ? slash + 1 : path);
	meta(m, "title", m->info.title, sizeof m->info.title);
	meta(m, "artist", m->info.artist, sizeof m->info.artist);
	meta(m, "album", m->info.album, sizeof m->info.album);
	if (m->aidx >= 0) {
		m->fmt->streams[m->aidx]->discard = AVDISCARD_DEFAULT;
		snprintf(m->info.audio_codec, sizeof m->info.audio_codec, "%s",
		         avcodec_get_name(m->fmt->streams[m->aidx]->codecpar->codec_id));
	}
	if (m->vidx >= 0) {
		AVStream *st = m->fmt->streams[m->vidx];
		st->discard = AVDISCARD_DEFAULT;
		int w = st->codecpar->width, h = st->codecpar->height;
		if (w <= 0 || h <= 0 || w > 16384 || h > 16384) {
			if (err && errn)
				snprintf(err, errn, "%s", _("The picture's size can't be read."));
			media_close(m);
			return NULL;
		}
		m->info.w = w, m->info.h = h;
		AVRational sar = av_guess_sample_aspect_ratio(m->fmt, st, NULL);
		m->info.aspect = (double)w / h * (sar.num > 0 && sar.den > 0 ? av_q2d(sar) : 1);
		AVRational fr = av_guess_frame_rate(m->fmt, st, NULL);
		m->info.fps = fr.num > 0 && fr.den > 0 ? av_q2d(fr) : 0;
		snprintf(m->info.video_codec, sizeof m->info.video_codec, "%s", avcodec_get_name(st->codecpar->codec_id));
		if (alloc_slots(m, w, h) < 0) {
			if (err && errn)
				snprintf(err, errn, "%s", strerror(ENOMEM));
			media_close(m);
			return NULL;
		}
		{   /* (a phone's film: turned as its display matrix says, before the first frame) */
			AVFrame dummy = {0};
			m->info.orient = media_orient(&dummy, st);
		}
		if (pthread_create(&m->vthread, NULL, video_thread, m) == 0)
			m->have_v = 1;
	}
	if (m->aidx >= 0 && pthread_create(&m->athread, NULL, audio_thread, m) == 0)
		m->have_a = 1;
	pthread_mutex_lock(&m->lock);
	clock_set_locked(m, 0);
	pthread_mutex_unlock(&m->lock);
	if (pthread_create(&m->reader, NULL, reader_thread, m) == 0)
		m->have_reader = 1;
	return m;
}

void media_close(Media *m)
{
	if (!m)
		return;
	pthread_mutex_lock(&m->lock);
	m->abort = 1;
	pthread_cond_broadcast(&m->cond);
	pthread_mutex_unlock(&m->lock);
	if (m->have_reader)
		pthread_join(m->reader, NULL);
	if (m->have_v)
		pthread_join(m->vthread, NULL);
	if (m->have_a)
		pthread_join(m->athread, NULL);
	q_clear(&m->vq);
	q_clear(&m->aq);
	for (int i = 0; i < MEDIA_SLOTS; i++)
		av_frame_free(&m->hwf[i]);
	free_slots(m);
	for (int t = 0; t < MEDIA_TRACKS; t++) {
		for (MediaSub *s = m->subs[t], *nx; s; s = nx) {
			nx = s->next;
			free(s->text);
			free(s->px);
			free(s);
		}
		avcodec_free_context(&m->sub_ctx[t]);
	}
	free(m->info.cover);
	av_buffer_unref(&m->hw_dev);
	avformat_close_input(&m->fmt);
	pthread_mutex_destroy(&m->lock);
	pthread_cond_destroy(&m->cond);
	free(m);
}

const MediaInfo *media_info(Media *m)
{
	return &m->info;
}

void media_play(Media *m, int on)
{
	pthread_mutex_lock(&m->lock);
	if (!on == !m->playing) {
		pthread_mutex_unlock(&m->lock);
		return;
	}
	double c = clock_now_locked(m);
	m->playing = on;
	m->clock_base = c;
	m->clock_time = now_s();
	if (!m->audio_out)
		m->clock_cap = c;
	pthread_cond_broadcast(&m->cond);
	pthread_mutex_unlock(&m->lock);
}

int media_playing(Media *m)
{
	pthread_mutex_lock(&m->lock);
	int p = m->playing;
	pthread_mutex_unlock(&m->lock);
	return p;
}

void media_seek(Media *m, double t)
{
	if (t < 0)
		t = 0;
	if (m->info.duration > 0 && t > m->info.duration)
		t = m->info.duration;
	pthread_mutex_lock(&m->lock);
	m->seek_req = 1;
	m->seek_to = t;
	m->eof = 0;   /* (the reader, waiting at the end, takes it) */
	clock_set_locked(m, t);
	pthread_cond_broadcast(&m->cond);
	pthread_mutex_unlock(&m->lock);
}

int media_ended(Media *m)
{
	pthread_mutex_lock(&m->lock);
	int e = !m->seek_req && m->eof && (m->vidx < 0 || (m->v_eof && !m->nready)) && (m->aidx < 0 || m->a_eof);
	if (e && m->vidx >= 0)   /* (the last picture's own time) */
		e = m->info.still || clock_now_locked(m) >= m->v_end;
	else if (e && !m->audio_out)   /* (sound with nothing to play it on: as long as it is) */
		e = clock_now_locked(m) >= m->info.duration;
	pthread_mutex_unlock(&m->lock);
	return e;
}

struct AVFrame *media_slot_hw(Media *m, int slot)
{
	pthread_mutex_lock(&m->lock);
	AVFrame *f = slot >= 0 && slot < MEDIA_SLOTS && m->slot_state[slot] == S_HELD ? m->hwf[slot] : NULL;
	pthread_mutex_unlock(&m->lock);
	return f;
}

void media_zero_copy_off(Media *m)
{
	pthread_mutex_lock(&m->lock);
	m->zc = 0;
	pthread_mutex_unlock(&m->lock);
}

int media_serial(Media *m)
{
	pthread_mutex_lock(&m->lock);
	int s = m->serial;
	pthread_mutex_unlock(&m->lock);
	return s;
}

void media_set_volume(Media *m, double v, int mute)
{
	pthread_mutex_lock(&m->lock);
	m->volume = (float)(v < 0 ? 0 : v > 1 ? 1 : v);
	m->mute = mute;
	pthread_mutex_unlock(&m->lock);
}

void media_set_audio(Media *m, int track)
{
	if (track < 0 || track >= m->info.naudio)
		return;
	double t = media_clock(m);
	pthread_mutex_lock(&m->lock);
	m->want_audio = m->audio_streams[track];   /* (the reader switches to it as it seeks) */
	pthread_mutex_unlock(&m->lock);
	media_seek(m, t);   /* (from where it is: the new track decoded from there) */
}

int media_audio(Media *m)
{
	pthread_mutex_lock(&m->lock);
	int a = -1;
	for (int i = 0; i < m->info.naudio; i++)
		if (m->audio_streams[i] == m->want_audio)
			a = i;
	pthread_mutex_unlock(&m->lock);
	return a;
}

void media_set_sub(Media *m, int track)
{
	pthread_mutex_lock(&m->lock);
	m->sub_track = track >= 0 && track < m->info.nsubs ? track : -1;
	pthread_mutex_unlock(&m->lock);
}

int media_sub(Media *m)
{
	pthread_mutex_lock(&m->lock);
	int t = m->sub_track;
	pthread_mutex_unlock(&m->lock);
	return t;
}
