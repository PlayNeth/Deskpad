/* Movie Maker's files read (mmio.h), through FFmpeg. Pictures: the decoder is kept where it is between calls, and
 * the last few frames it gave are kept as it gave them (references, not copies), each with where it starts and
 * where the next one does; a frame asked for is looked for there first, then decoded on to (playing forwards), and
 * only then sought: back to the key frame before it, and decoded forwards to it. Each frame is converted (swscale,
 * to BGRA) at the size asked for when it's handed out, turned if the file says it's shown turned. Sound: a second
 * reader of the same file (so the pictures' seeking doesn't move it), resampled to 48 kHz stereo into a buffer
 * whose first sample's place is known; a read that carries on from the last one just takes the next samples, any
 * other seeks a little before the place and drops what comes before it. Times are counted from the file's first
 * time stamp, pictures and sound alike, so they stay together. */
#define _GNU_SOURCE
#include "mmio.h"
#include "i18n.h"

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/display.h>
#include <libavutil/hwcontext.h>
#include <libavutil/pixdesc.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CACHE 8             /* decoded frames kept */
#define EPS 1e-3            /* (a time this close before a frame's start counts as in it: rounding in the caller's
                               sums, and Matroska's milliseconds; an eighth of a frame at most) */
#define SEEK_AHEAD 2.0      /* without an index: decode on rather than seek when it's this close ahead */
#define A_PREROLL 0.25      /* the sound sought this much before the place (decoders need a little to settle) */

typedef struct {
	AVFrame *f;             /* (software, as decoded) */
	double pts, end;        /* end: the next frame's start once it's known (NAN till then; INFINITY for the last) */
	double dur;             /* (the frame's own duration, for the last one's MmFrame) */
} Cached;

struct MmMedia {
	MmInfo info;
	char *path;
	AVFormatContext *fmt;   /* (the pictures', or the sound's when there are none) */
	double start;           /* (the file's first time stamp, seconds) */
	int vidx, aidx, orient; /* (orient: EXIF's 1..8) */
	double fdur, eps;       /* (a frame's length at the nominal rate; EPS for it) */
	/* pictures */
	AVCodecContext *vc;
	AVBufferRef *hw_dev;
	enum AVPixelFormat hw_fmt;   /* (the card's frames, when it's decoding: AV_PIX_FMT_NONE otherwise) */
	AVPacket *pkt;
	AVFrame *dec, *still;
	Cached cache[CACHE];    /* (in order of time) */
	int ncache;
	int v_live, v_eof, v_sent_eof, v_fresh, v_need_key;
	double v_last;          /* (where the last frame decoded starts) */
	double v_first;         /* (the first frame's start, once a seek from the beginning has shown it) */
	int v_first_known;
	struct SwsContext *sws;
	int sws_cs, sws_full;
	int sws_for[5];   /* (what it converts: from which size and format, to which size) */
	uint32_t *tmp;          /* (a converted frame before it's turned, or when its rows need padding) */
	size_t tmp_size;
	uint32_t *still_px;     /* (a still's last conversion, and its size) */
	int still_w, still_h;
	/* sound */
	AVFormatContext *afmt;  /* (fmt itself when there are no pictures) */
	AVCodecContext *ac;
	AVPacket *apkt;
	AVFrame *af;
	SwrContext *swr;
	AVChannelLayout swr_layout;
	int swr_rate, swr_fmt;
	float *abuf;            /* samples [apos, apos + alen) at abuf + 2 * aoff (stereo frames) */
	int64_t apos;
	int alen, aoff, acap;
	int64_t a_next;         /* (where the last read ended) */
	int a_live, a_eof, a_sent_eof, a_anchored;
	int broken;             /* (mm_broken) */
	int a_skip;             /* (input samples still to drop, to start on one that falls exactly on a 48 kHz sample) */
	double a_in_next;       /* (where the next decoded sound should start, at 48 kHz: gaps are filled) */
};

static void say(char *err, size_t errn, const char *msg)
{
	if (err && errn)
		snprintf(err, errn, "%s", msg);
}

static void name_copy(char *out, size_t n, const char *s)
{
	snprintf(out, n, "%.*s", (int)strcspn(s ? s : "", ","), s ? s : "");
}

static AVCodecContext *open_decoder(AVStream *st, int threads)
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
	if (threads) {
		c->thread_count = 0;   /* (as many as there are processors) */
		c->thread_type = FF_THREAD_FRAME | FF_THREAD_SLICE;
	}
	if (avcodec_open2(c, codec, NULL) < 0)
		avcodec_free_context(&c);
	return c;
}

static enum AVPixelFormat get_format(AVCodecContext *c, const enum AVPixelFormat *fmts)
{
	const MmMedia *m = c->opaque;
	for (const enum AVPixelFormat *p = fmts; *p != AV_PIX_FMT_NONE; p++)
		if (*p == m->hw_fmt)
			return *p;
	for (const enum AVPixelFormat *p = fmts; *p != AV_PIX_FMT_NONE; p++)   /* (not on the card for this one: software) */
		if (!(av_pix_fmt_desc_get(*p)->flags & AV_PIX_FMT_FLAG_HWACCEL))
			return *p;
	return fmts[0];
}

/* the card's frames a decoder gives when it's handed a device of that type (AV_PIX_FMT_NONE: it can't) */
static enum AVPixelFormat hw_format(const AVCodec *codec, enum AVHWDeviceType type)
{
	for (int i = 0;; i++) {
		const AVCodecHWConfig *cfg = avcodec_get_hw_config(codec, i);
		if (!cfg)
			return AV_PIX_FMT_NONE;
		if (cfg->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX && cfg->device_type == type)
			return cfg->pix_fmt;
	}
}

/* Quick Sync's decoder for a codec ("h264_qsv"): its own, beside FFmpeg's (which go to Intel's cards by VA-API) */
static const AVCodec *qsv_decoder(enum AVCodecID id)
{
	void *it = NULL;
	for (const AVCodec *c; (c = av_codec_iterate(&it));) {
		size_t n = strlen(c->name);
		if (c->id == id && av_codec_is_decoder(c) && n > 4 && !strcmp(c->name + n - 4, "_qsv"))
			return c;
	}
	return NULL;
}

/* (a kind of card found missing isn't looked for again: each file would wait on it otherwise) */
static const enum AVHWDeviceType hw_types[] = {AV_HWDEVICE_TYPE_VAAPI, AV_HWDEVICE_TYPE_CUDA, AV_HWDEVICE_TYPE_QSV};
static _Atomic int hw_missing[3];

/* the picture decoder: the graphics card's when asked for (VA-API, then NVDEC, then Quick Sync: the first that
   opens), the processor's otherwise. One that opens but can't do this file's profile falls back by itself, in
   get_format */
static AVCodecContext *open_video(MmMedia *m, AVStream *st, int hw)
{
	const AVCodec *codec = avcodec_find_decoder(st->codecpar->codec_id);
	if (!codec)
		return NULL;
	for (int k = 0; hw && k < 3; k++) {
		const AVCodec *dec = hw_types[k] == AV_HWDEVICE_TYPE_QSV ? qsv_decoder(st->codecpar->codec_id) : codec;
		enum AVPixelFormat pf = dec ? hw_format(dec, hw_types[k]) : AV_PIX_FMT_NONE;
		if (pf == AV_PIX_FMT_NONE || hw_missing[k])
			continue;
		if (av_hwdevice_ctx_create(&m->hw_dev, hw_types[k], NULL, NULL, 0) < 0) {
			hw_missing[k] = 1;
			continue;
		}
		AVCodecContext *c = avcodec_alloc_context3(dec);
		if (c && avcodec_parameters_to_context(c, st->codecpar) >= 0) {
			c->pkt_timebase = st->time_base;
			c->hw_device_ctx = av_buffer_ref(m->hw_dev);
			c->opaque = m;
			c->get_format = get_format;
			c->extra_hw_frames = CACHE;   /* (the decoder's own surfaces aren't held: frames are copied out) */
			m->hw_fmt = pf;
			if (c->hw_device_ctx && avcodec_open2(c, dec, NULL) >= 0)
				return c;
		}
		m->hw_fmt = AV_PIX_FMT_NONE;
		avcodec_free_context(&c);
		av_buffer_unref(&m->hw_dev);
	}
	return open_decoder(st, 1);
}

/* a display matrix (phones' films) or EXIF's orientation (JPEG's) as EXIF's 1..8: the matrix read as ffmpeg's
   own command does, flips and all */
static int matrix_orient(const int32_t *mx)
{
	double theta = -av_display_rotation_get(mx);   /* (clockwise, in degrees) */
	if (isnan(theta))
		return 1;
	theta -= 360 * floor(theta / 360 + 0.9 / 360);
	if (fabs(theta - 90) < 1)
		return mx[3] > 0 ? 5 : 6;
	if (fabs(theta - 180) < 1)
		return mx[0] < 0 && mx[4] < 0 ? 3 : mx[0] < 0 ? 2 : mx[4] < 0 ? 4 : 1;
	if (fabs(theta - 270) < 1)
		return mx[3] < 0 ? 7 : 8;
	return fabs(theta) < 1 && mx[4] < 0 ? 4 : 1;
}

static int stream_orient(const AVStream *st)
{
#if LIBAVCODEC_VERSION_INT >= AV_VERSION_INT(60, 29, 100)
	const AVPacketSideData *sd = av_packet_side_data_get(st->codecpar->coded_side_data, st->codecpar->nb_coded_side_data,
	                                                     AV_PKT_DATA_DISPLAYMATRIX);
	if (sd && sd->size >= 9 * sizeof(int32_t))
		return matrix_orient((const int32_t *)sd->data);
#else
	(void)st;
#endif
	return 1;
}

static int frame_orient(const AVFrame *f, const AVStream *st)
{
	const AVDictionaryEntry *o = av_dict_get(f->metadata, "Orientation", NULL, 0);
	if (o && atoi(o->value) >= 1 && atoi(o->value) <= 8)
		return atoi(o->value);
	const AVFrameSideData *sd = av_frame_get_side_data(f, AV_FRAME_DATA_DISPLAYMATRIX);
	if (sd && sd->size >= 9 * sizeof(int32_t))
		return matrix_orient((const int32_t *)sd->data);
	return stream_orient(st);
}

/* the size shown: the sample aspect ratio applied (wider or narrower, the height kept), then turned */
static void shown_size(MmMedia *m, int w, int h, AVRational sar)
{
	if (sar.num > 0 && sar.den > 0 && sar.num != sar.den) {
		long sw = lround(w * av_q2d(sar));
		w = sw < 1 ? 1 : sw > 16384 ? 16384 : (int)sw;
	}
	m->info.w = m->orient >= 5 ? h : w;
	m->info.h = m->orient >= 5 ? w : h;
}

static int is_still(const AVFormatContext *fmt, const AVStream *st)
{
	const char *n = fmt->iformat->name;
	size_t len = strlen(n);
	if (!strcmp(n, "image2") || (len > 5 && !strcmp(n + len - 5, "_pipe")))
		return 1;
	return st->nb_frames == 1 && (avcodec_descriptor_get(st->codecpar->codec_id) &&
	                              avcodec_descriptor_get(st->codecpar->codec_id)->props & AV_CODEC_PROP_INTRA_ONLY);
}

static double ts_sec(MmMedia *m, const AVStream *st, int64_t ts)
{
	return ts * av_q2d(st->time_base) - m->start;
}

static int64_t sec_ts(MmMedia *m, const AVStream *st, double t)
{
	return llrint((t + m->start) / av_q2d(st->time_base));
}

/* the end of what's read (r: av_read_frame's word): the file's own, or an error under it? */
static void read_ended(MmMedia *m, const AVFormatContext *fmt, int r)
{
	if (r == AVERROR(EIO) || (fmt->pb && fmt->pb->error < 0 && fmt->pb->error != AVERROR_EOF))
		m->broken = 1;
}

int mm_broken(const MmMedia *m)
{
	return m && m->broken;
}

/* ---------- pictures ---------- */

static void cache_clear(MmMedia *m)
{
	for (int i = 0; i < m->ncache; i++)
		av_frame_free(&m->cache[i].f);
	m->ncache = 0;
}

static Cached *lookup(MmMedia *m, double t)
{
	for (int i = m->ncache - 1; i >= 0; i--) {
		Cached *c = &m->cache[i];
		if (c->pts <= t + m->eps)
			return t + m->eps < c->end ? c : NULL;   /* (NAN: the next frame isn't known yet) */
	}
	return NULL;
}

/* the decoded frame (in m->dec) kept: 0, 1 when it doesn't follow on and was dropped, -1 on an error */
static int video_keep(MmMedia *m)
{
	AVFrame *f = m->dec;
	AVStream *st = m->fmt->streams[m->vidx];
	double pts = f->best_effort_timestamp != AV_NOPTS_VALUE ? ts_sec(m, st, f->best_effort_timestamp)
	             : m->ncache ? m->v_last + m->fdur : 0;
	if (m->ncache && pts <= m->v_last + m->eps) {   /* (out of order or repeated: what a seek lands on, sometimes) */
		av_frame_unref(f);
		return 1;
	}
	AVFrame *keep = av_frame_alloc();
	if (!keep) {
		av_frame_unref(f);
		return -1;
	}
	if (av_pix_fmt_desc_get(f->format)->flags & AV_PIX_FMT_FLAG_HWACCEL) {   /* (the card's: copied out to the computer's memory) */
		int r = av_hwframe_transfer_data(keep, f, 0);
		if (r >= 0)
			r = av_frame_copy_props(keep, f);
		av_frame_unref(f);
		if (r < 0) {
			av_frame_free(&keep);
			return -1;
		}
	} else
		av_frame_move_ref(keep, f);
	double dur = keep->duration > 0 ? keep->duration * av_q2d(st->time_base) : m->fdur;
	if (m->ncache)
		m->cache[m->ncache - 1].end = pts;
	if (m->ncache == CACHE) {
		av_frame_free(&m->cache[0].f);
		memmove(m->cache, m->cache + 1, (CACHE - 1) * sizeof *m->cache);
		m->ncache--;
	}
	m->cache[m->ncache++] = (Cached){keep, pts, NAN, dur};
	m->v_last = pts;
	return 0;
}

/* the next frame out of the decoder into the cache: 0, 1 at the end, -1 on an error */
static int video_next(MmMedia *m)
{
	for (int bad = 0;;) {
		int r = avcodec_receive_frame(m->vc, m->dec);
		if (r == 0) {
			r = video_keep(m);
			if (r <= 0)
				return r;
			continue;
		}
		if (r == AVERROR_EOF || (r == AVERROR(EAGAIN) && m->v_sent_eof)) {
			m->v_eof = 1;
			if (m->ncache)
				m->cache[m->ncache - 1].end = INFINITY;
			return 1;
		}
		if (r != AVERROR(EAGAIN))
			return -1;
		r = av_read_frame(m->fmt, m->pkt);
		if (r == AVERROR(EAGAIN))
			continue;
		if (r < 0) {
			read_ended(m, m->fmt, r);
			avcodec_send_packet(m->vc, NULL);
			m->v_sent_eof = 1;
			continue;
		}
		/* (some demuxers' seeks land between key frames, MPEG-TS's: decoding starts at the next one) */
		int skip = m->v_need_key && !(m->pkt->flags & AV_PKT_FLAG_KEY) && m->v_need_key++ < 1000;
		if (m->pkt->stream_index == m->vidx && !skip) {
			m->v_need_key = 0;
			r = avcodec_send_packet(m->vc, m->pkt);
			if (r == AVERROR(ENOMEM) || (r < 0 && ++bad > 1000)) {   /* (a damaged packet is skipped; a stream of them isn't) */
				av_packet_unref(m->pkt);
				return -1;
			}
		}
		av_packet_unref(m->pkt);
	}
}

/* back before t: further each attempt (a key frame's decoding-order time can be before t while it shows after
   it), and from the very beginning the last time */
#define LAST_ATTEMPT 3
static int seek_to(AVFormatContext *fmt, int idx, int64_t ts, int64_t first)
{
	if (ts > first && av_seek_frame(fmt, idx, ts, AVSEEK_FLAG_BACKWARD) >= 0)
		return 0;
	/* (the beginning: asked for as a second before it, as some demuxers' searches land past a time asked for
	   exactly, MPEG-TS's among them; then exactly; then by bytes) */
	int64_t before = first - av_rescale_q(1, (AVRational){1, 1}, fmt->streams[idx]->time_base);
	if (av_seek_frame(fmt, idx, before, AVSEEK_FLAG_BACKWARD) >= 0)
		return 0;
	if (avformat_seek_file(fmt, idx, INT64_MIN, first, first, 0) >= 0)
		return 0;
	return av_seek_frame(fmt, idx, 0, AVSEEK_FLAG_BYTE);
}

static int64_t stream_first(AVFormatContext *fmt, AVStream *st)
{
	if (st->start_time != AV_NOPTS_VALUE)
		return st->start_time;
	if (fmt->start_time != AV_NOPTS_VALUE)
		return av_rescale_q(fmt->start_time, AV_TIME_BASE_Q, st->time_base);
	return 0;
}

static int video_seek(MmMedia *m, double t, int attempt)
{
	static const double back[LAST_ATTEMPT] = {0, 1, 4};
	AVStream *st = m->fmt->streams[m->vidx];
	int64_t first = stream_first(m->fmt, st);
	int64_t ts = attempt < LAST_ATTEMPT ? sec_ts(m, st, t - back[attempt]) : first;
	if (seek_to(m->fmt, m->vidx, ts, first) < 0)
		return -1;
	avcodec_flush_buffers(m->vc);
	cache_clear(m);
	m->v_live = m->v_fresh = m->v_need_key = 1;
	m->v_eof = m->v_sent_eof = 0;
	m->v_last = -INFINITY;
	return 0;
}

/* would seeking get there sooner than decoding on? (the index's key frame before t is past where we are) */
static int far_ahead(MmMedia *m, double t)
{
	AVStream *st = m->fmt->streams[m->vidx];
	int i = av_index_search_timestamp(st, sec_ts(m, st, t), AVSEEK_FLAG_BACKWARD);
	const AVIndexEntry *e = i >= 0 ? avformat_index_get_entry(st, i) : NULL;
	if (e)
		return ts_sec(m, st, e->timestamp) > m->v_last + m->eps;
	return t - m->v_last > SEEK_AHEAD;
}

static Cached *video_find(MmMedia *m, double t)
{
	int seek = !m->v_live || !m->ncache || t + m->eps < m->cache[0].pts || t + m->eps < m->v_last ||
	           (!m->v_eof && far_ahead(m, t));
	if (!seek && m->v_eof)   /* (past the end: the last) */
		return &m->cache[m->ncache - 1];
	for (int attempt = 0;;) {
		if (seek && video_seek(m, t, attempt) < 0)
			return NULL;
		seek = 0;
		for (;;) {
			int r = video_next(m);
			if (r < 0) {
				m->v_live = 0;
				return NULL;
			}
			if (r == 1) {
				if (m->ncache)
					return lookup(m, t) ? lookup(m, t) : &m->cache[m->ncache - 1];
				if (attempt < LAST_ATTEMPT) {   /* (sought past every frame) */
					attempt++;
					seek = 1;
					break;
				}
				m->v_live = 0;
				return NULL;
			}
			if (m->v_fresh) {   /* (the first frame since seeking: it must not start after t) */
				m->v_fresh = 0;
				Cached *c = &m->cache[m->ncache - 1];
				if (c->pts > t + m->eps) {
					if (attempt < LAST_ATTEMPT) {
						attempt++;
						seek = 1;
						break;
					}
					m->v_first = c->pts;   /* (before the first frame: the first) */
					m->v_first_known = 1;
					return c;
				}
			}
			Cached *c = lookup(m, t);
			if (c)
				return c;
		}
	}
}

/* in place, a pixel at a time: straight alpha to premultiplied (pictures with transparency only) */
static void premultiply(uint32_t *px, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		uint32_t p = px[i], a = p >> 24;
		if (a == 255)
			continue;
		if (!a) {
			px[i] = 0;
			continue;
		}
		uint32_t r = ((p >> 16 & 255) * a + 127) / 255, g = ((p >> 8 & 255) * a + 127) / 255, b = ((p & 255) * a + 127) / 255;
		px[i] = a << 24 | r << 16 | g << 8 | b;
	}
}

/* src (sw x sh, its rows stride pixels apart) into dst turned as EXIF's orientation says, a block at a time */
static void orient_copy(const uint32_t *src, int sw, int sh, ptrdiff_t stride, uint32_t *dst, int orient)
{
	int dw = orient >= 5 ? sh : sw, dh = orient >= 5 ? sw : sh;
	ptrdiff_t s0, dx, dy;   /* (where dst's first pixel comes from, and the steps along its rows and down) */
	ptrdiff_t last_row = (ptrdiff_t)(sh - 1) * stride;
	switch (orient) {
	case 2: s0 = sw - 1, dx = -1, dy = stride; break;
	case 3: s0 = last_row + sw - 1, dx = -1, dy = -stride; break;
	case 4: s0 = last_row, dx = 1, dy = -stride; break;
	case 5: s0 = 0, dx = stride, dy = 1; break;
	case 6: s0 = last_row, dx = -stride, dy = 1; break;
	case 7: s0 = last_row + sw - 1, dx = -stride, dy = -1; break;
	case 8: s0 = sw - 1, dx = stride, dy = -1; break;
	default: s0 = 0, dx = 1, dy = stride; break;
	}
	for (int by = 0; by < dh; by += 64)
		for (int bx = 0; bx < dw; bx += 64) {
			int ey = by + 64 < dh ? by + 64 : dh, ex = bx + 64 < dw ? bx + 64 : dw;
			for (int y = by; y < ey; y++) {
				const uint32_t *s = src + s0 + y * dy + bx * dx;
				uint32_t *d = dst + (size_t)y * dw + bx;
				for (int x = bx; x < ex; x++, s += dx)
					*d++ = *s;
			}
		}
}

/* the shown size fitted into maxw x maxh, keeping its shape: bigger or smaller (a 720p clip fills a 1080p
   project, as in any editor); 0 for one of them: by the other alone; both 0: as it is */
static void fit(const MmMedia *m, int maxw, int maxh, int *w, int *h)
{
	*w = m->info.w, *h = m->info.h;
	double s = 1;
	if (maxw > 0 && maxh > 0)
		s = fmin((double)maxw / *w, (double)maxh / *h);
	else if (maxw > 0)
		s = (double)maxw / *w;
	else if (maxh > 0)
		s = (double)maxh / *h;
	if (s != 1) {
		long nw = lround(*w * s), nh = lround(*h * s);
		*w = nw < 1 ? 1 : (int)nw;
		*h = nh < 1 ? 1 : (int)nh;
	}
}

static int tmp_reserve(MmMedia *m, size_t bytes)
{
	if (bytes <= m->tmp_size)
		return 0;
	free(m->tmp);
	m->tmp = aligned_alloc(64, (bytes + 63) & ~(size_t)63);
	m->tmp_size = m->tmp ? bytes : 0;
	return m->tmp ? 0 : -1;
}

/* f converted to w x h shown (BGRA: 0xAARRGGBB in memory order on little-endian), premultiplied and turned, into px */
static int convert_into(MmMedia *m, const AVFrame *f, int w, int h, uint32_t *px)
{
	int cw = m->orient >= 5 ? h : w, ch = m->orient >= 5 ? w : h;   /* (the size before turning) */
	const AVPixFmtDescriptor *desc = av_pix_fmt_desc_get(f->format);
	if (!desc)
		return -1;
	int rgb = desc->flags & (AV_PIX_FMT_FLAG_RGB | AV_PIX_FMT_FLAG_PAL) || desc->nb_components < 3;
	/* (a converter made again can sit where the last one did: told by what it's for, not by its address) */
	int want[5] = {f->width, f->height, f->format, cw, ch}, made = !m->sws || memcmp(want, m->sws_for, sizeof want) != 0;
	m->sws = sws_getCachedContext(m->sws, f->width, f->height, f->format, cw, ch, AV_PIX_FMT_BGRA,
	                              cw == f->width && ch == f->height ? SWS_BILINEAR : SWS_BICUBIC, NULL, NULL, NULL);
	if (!m->sws)
		return -1;
	memcpy(m->sws_for, want, sizeof want);
	if (!rgb) {   /* (the frame's own colours: BT.709 for HD, BT.601 otherwise; limited or full range) */
		int cs = f->colorspace == AVCOL_SPC_BT709 ? SWS_CS_ITU709
		         : f->colorspace == AVCOL_SPC_BT2020_NCL || f->colorspace == AVCOL_SPC_BT2020_CL ? SWS_CS_BT2020
		         : f->colorspace == AVCOL_SPC_UNSPECIFIED && f->height >= 720 ? SWS_CS_ITU709 : SWS_CS_ITU601;
		int full = f->color_range == AVCOL_RANGE_JPEG || f->format == AV_PIX_FMT_YUVJ420P ||
		           f->format == AV_PIX_FMT_YUVJ422P || f->format == AV_PIX_FMT_YUVJ444P;
		if (made || cs != m->sws_cs || full != m->sws_full) {
			sws_setColorspaceDetails(m->sws, sws_getCoefficients(cs), full, sws_getCoefficients(SWS_CS_DEFAULT), 1, 0,
			                         1 << 16, 1 << 16);
			m->sws_cs = cs, m->sws_full = full;
		}
	} else if (made)
		m->sws_cs = -1;
	/* (straight into the frame when it needn't be turned and its rows line up as swscale likes; else by way of tmp,
	   rows padded to 16 bytes) */
	int direct = m->orient == 1 && cw % 4 == 0;
	int stride = direct ? cw : (cw + 3) & ~3;
	uint32_t *dst = px;
	if (!direct) {
		if (tmp_reserve(m, (size_t)stride * ch * 4) < 0)
			return -1;
		dst = m->tmp;
	}
	uint8_t *dd[4] = {(uint8_t *)dst, NULL, NULL, NULL};
	int dl[4] = {stride * 4, 0, 0, 0};
	if (sws_scale(m->sws, (const uint8_t *const *)f->data, f->linesize, 0, f->height, dd, dl) != ch)
		return -1;
	if (desc->flags & AV_PIX_FMT_FLAG_ALPHA)
		for (int y = 0; y < ch; y++)
			premultiply(dst + (size_t)y * stride, cw);
	if (!direct)
		orient_copy(dst, cw, ch, stride, px, m->orient);
	return 0;
}

static MmFrame *frame_new(int w, int h)
{
	MmFrame *fr = calloc(1, sizeof *fr);
	if (!fr)
		return NULL;
	size_t bytes = (size_t)w * h * 4;
	fr->px = aligned_alloc(64, (bytes + 63) & ~(size_t)63);
	if (!fr->px) {
		free(fr);
		return NULL;
	}
	fr->w = w, fr->h = h;
	return fr;
}

void mm_frame_free(MmFrame *f)
{
	if (f) {
		free(f->px);
		free(f);
	}
}

int mm_scale(const uint32_t *src, int sw, int sh, uint32_t *dst, int dw, int dh)
{
	struct SwsContext *c = sws_getContext(sw, sh, AV_PIX_FMT_BGRA, dw, dh, AV_PIX_FMT_BGRA, SWS_BICUBIC, NULL, NULL, NULL);
	if (!c)
		return -1;
	const uint8_t *sp[4] = {(const uint8_t *)src};
	uint8_t *dp[4] = {(uint8_t *)dst};
	int sl[4] = {sw * 4}, dl[4] = {dw * 4}, r = sws_scale(c, sp, sl, 0, sh, dp, dl);
	sws_freeContext(c);
	return r == dh ? 0 : -1;
}

MmFrame *mm_frame(MmMedia *m, double t, int maxw, int maxh)
{
	if (!m || !m->info.has_video)
		return NULL;
	int w, h;
	fit(m, maxw, maxh, &w, &h);
	MmFrame *fr = frame_new(w, h);
	if (!fr)
		return NULL;
	if (m->info.still) {   /* (kept converted: a big photo is slow to scale, and asked for every frame) */
		if (!m->still_px || m->still_w != w || m->still_h != h) {
			free(m->still_px);
			m->still_px = malloc((size_t)w * h * 4);
			if (!m->still_px || convert_into(m, m->still, w, h, m->still_px) < 0) {
				free(m->still_px);
				m->still_px = NULL;
				mm_frame_free(fr);
				return NULL;
			}
			m->still_w = w, m->still_h = h;
		}
		memcpy(fr->px, m->still_px, (size_t)w * h * 4);
		return fr;
	}
	if (!isfinite(t))
		t = 0;
	if (m->v_first_known && t < m->v_first)
		t = m->v_first;
	Cached *c = m->v_live ? lookup(m, t) : NULL;
	if (!c)
		c = video_find(m, t);
	if (!c || convert_into(m, c->f, w, h, fr->px) < 0) {
		mm_frame_free(fr);
		return NULL;
	}
	fr->pts = c->pts;
	fr->dur = isfinite(c->end) ? c->end - c->pts : c->dur;
	return fr;
}

/* a still decoded whole, there and then (its orientation may only be in the frame, as JPEG's EXIF is) */
static int decode_still(MmMedia *m)
{
	for (int sent_eof = 0;;) {
		int r = avcodec_receive_frame(m->vc, m->dec);
		if (r == 0) {
			m->still = av_frame_alloc();
			if (!m->still)
				return -1;
			av_frame_move_ref(m->still, m->dec);
			return 0;
		}
		if (r != AVERROR(EAGAIN) || sent_eof)
			return -1;
		if (av_read_frame(m->fmt, m->pkt) < 0) {
			avcodec_send_packet(m->vc, NULL);
			sent_eof = 1;
			continue;
		}
		if (m->pkt->stream_index == m->vidx)
			avcodec_send_packet(m->vc, m->pkt);
		av_packet_unref(m->pkt);
	}
}

/* ---------- opening ---------- */

MmMedia *mm_open(const char *path, int hw, MmInfo *info, char *err, size_t errn)
{
	MmMedia *m = calloc(1, sizeof *m);
	if (!m || !(m->path = strdup(path)) || !(m->pkt = av_packet_alloc()) || !(m->dec = av_frame_alloc())) {
		say(err, errn, _("There isn't enough memory."));
		mm_close(m);
		return NULL;
	}
	m->vidx = m->aidx = -1;
	m->hw_fmt = AV_PIX_FMT_NONE;
	m->sws_cs = -1;
	m->orient = 1;
	if (avformat_open_input(&m->fmt, path, NULL, NULL) < 0 || avformat_find_stream_info(m->fmt, NULL) < 0) {
		say(err, errn, _("This file can't be opened."));
		mm_close(m);
		return NULL;
	}
	AVFormatContext *fmt = m->fmt;
	m->vidx = av_find_best_stream(fmt, AVMEDIA_TYPE_VIDEO, -1, -1, NULL, 0);
	if (m->vidx >= 0 && fmt->streams[m->vidx]->disposition & AV_DISPOSITION_ATTACHED_PIC)
		m->vidx = -1;   /* (a song's cover: it's sound) */
	m->aidx = av_find_best_stream(fmt, AVMEDIA_TYPE_AUDIO, -1, m->vidx, NULL, 0);
	if (m->vidx < 0)
		m->vidx = -1;
	if (m->aidx < 0)
		m->aidx = -1;
	/* where times are counted from: the first picture's (sound a little before it is an encoder's priming, which
	   decoders drop: AAC's 21 ms in MPEG-TS, Opus's 6.5 ms in WebM; sound well before it counts), or the sound's,
	   never before 0 (a negative start is priming too) */
	double vs = NAN, as = NAN;
	if (m->vidx >= 0 && fmt->streams[m->vidx]->start_time != AV_NOPTS_VALUE)
		vs = fmt->streams[m->vidx]->start_time * av_q2d(fmt->streams[m->vidx]->time_base);
	if (m->aidx >= 0 && fmt->streams[m->aidx]->start_time != AV_NOPTS_VALUE)
		as = fmt->streams[m->aidx]->start_time * av_q2d(fmt->streams[m->aidx]->time_base);
	if (!isnan(vs))
		m->start = !isnan(as) && as < vs - 0.1 ? as : vs;
	else if (!isnan(as))
		m->start = as > 0 ? as : 0;
	else
		m->start = fmt->start_time != AV_NOPTS_VALUE && fmt->start_time > 0 ? fmt->start_time / (double)AV_TIME_BASE : 0;
	name_copy(m->info.container, sizeof m->info.container, fmt->iformat->name);
	if (fmt->duration != AV_NOPTS_VALUE && fmt->duration > 0)
		m->info.duration = fmt->duration / (double)AV_TIME_BASE;
	for (unsigned i = 0; i < fmt->nb_streams; i++)
		fmt->streams[i]->discard = (int)i == m->vidx || (m->vidx < 0 && (int)i == m->aidx) ? AVDISCARD_DEFAULT : AVDISCARD_ALL;

	if (m->vidx >= 0) {
		AVStream *st = fmt->streams[m->vidx];
		m->info.still = is_still(fmt, st);
		m->vc = open_video(m, st, hw && !m->info.still);
		if (!m->vc)
			m->vidx = -1;
		else {
			name_copy(m->info.vcodec, sizeof m->info.vcodec, avcodec_get_name(st->codecpar->codec_id));
			AVRational fr = st->avg_frame_rate.num > 0 && st->avg_frame_rate.den > 0 ? st->avg_frame_rate : st->r_frame_rate;
			if (!m->info.still && fr.num > 0 && fr.den > 0 && av_q2d(fr) < 1000) {
				m->info.fps_num = fr.num, m->info.fps_den = fr.den;
				m->fdur = 1 / av_q2d(fr);
			} else
				m->fdur = 1 / 25.0;
			m->eps = fmin(EPS, m->fdur / 8);
			int w = st->codecpar->width, h = st->codecpar->height;
			if (m->info.still) {
				if (decode_still(m) < 0) {
					say(err, errn, _("This file can't be opened."));
					mm_close(m);
					return NULL;
				}
				w = m->still->width, h = m->still->height;
				m->orient = frame_orient(m->still, st);
				m->info.duration = 0;
			} else
				m->orient = stream_orient(st);
			if (w <= 0 || h <= 0) {
				avcodec_free_context(&m->vc);
				av_frame_free(&m->still);
				m->vidx = -1;
				m->info.still = 0;
			} else {
				shown_size(m, w, h, av_guess_sample_aspect_ratio(fmt, st, m->still));
				m->info.has_video = 1;
				if (!m->info.still && m->info.duration <= 0 && st->duration != AV_NOPTS_VALUE)
					m->info.duration = st->duration * av_q2d(st->time_base);
			}
		}
	}
	if (m->aidx >= 0) {
		AVStream *st = fmt->streams[m->aidx];
		if (st->codecpar->sample_rate > 0 && avcodec_find_decoder(st->codecpar->codec_id)) {
			m->info.has_audio = 1;
			m->info.rate = st->codecpar->sample_rate;
			m->info.channels = st->codecpar->ch_layout.nb_channels;
			name_copy(m->info.acodec, sizeof m->info.acodec, avcodec_get_name(st->codecpar->codec_id));
			if (m->info.duration <= 0 && st->duration != AV_NOPTS_VALUE)
				m->info.duration = st->duration * av_q2d(st->time_base);
			if (m->info.still)
				m->info.duration = 0;
		} else
			m->aidx = -1;
	}
	if (!m->info.has_video && !m->info.has_audio) {
		say(err, errn, _("This file can't be opened."));
		mm_close(m);
		return NULL;
	}
	if (m->info.still)   /* (a picture's sound, if it had any, isn't wanted) */
		m->info.has_audio = 0, m->aidx = -1;
	if (info)
		*info = m->info;
	return m;
}

void mm_close(MmMedia *m)
{
	if (!m)
		return;
	cache_clear(m);
	avcodec_free_context(&m->vc);
	avcodec_free_context(&m->ac);
	av_buffer_unref(&m->hw_dev);
	av_packet_free(&m->pkt);
	av_packet_free(&m->apkt);
	av_frame_free(&m->dec);
	av_frame_free(&m->af);
	av_frame_free(&m->still);
	if (m->afmt && m->afmt != m->fmt)
		avformat_close_input(&m->afmt);
	avformat_close_input(&m->fmt);
	sws_freeContext(m->sws);
	swr_free(&m->swr);
	av_channel_layout_uninit(&m->swr_layout);
	free(m->tmp);
	free(m->still_px);
	free(m->abuf);
	free(m->path);
	free(m);
}

/* ---------- sound ---------- */

/* the sound's reader and decoder, the first time they're wanted */
static int audio_open(MmMedia *m)
{
	if (m->ac)
		return 0;
	if (m->aidx < 0)
		return -1;
	if (!m->apkt && !(m->apkt = av_packet_alloc()))
		return -1;
	if (!m->af && !(m->af = av_frame_alloc()))
		return -1;
	if (!m->afmt) {
		if (m->vidx < 0)
			m->afmt = m->fmt;
		else {   /* (a reader of its own, so the pictures' seeks don't move it) */
			if (avformat_open_input(&m->afmt, m->path, NULL, NULL) < 0)
				return -1;
			if (avformat_find_stream_info(m->afmt, NULL) < 0 || (unsigned)m->aidx >= m->afmt->nb_streams ||
			    m->afmt->streams[m->aidx]->codecpar->codec_type != AVMEDIA_TYPE_AUDIO) {
				avformat_close_input(&m->afmt);
				return -1;
			}
			for (unsigned i = 0; i < m->afmt->nb_streams; i++)
				m->afmt->streams[i]->discard = (int)i == m->aidx ? AVDISCARD_DEFAULT : AVDISCARD_ALL;
		}
	}
	m->ac = open_decoder(m->afmt->streams[m->aidx], 0);
	return m->ac ? 0 : -1;
}

/* the resampler, made again when what comes in changes. Mono goes to both sides at its own level (swresample's
   own mix would make it 3 dB quieter) */
static int audio_resampler(MmMedia *m, const AVFrame *f)
{
	if (m->swr && m->swr_rate == f->sample_rate && m->swr_fmt == f->format &&
	    !av_channel_layout_compare(&m->swr_layout, &f->ch_layout))
		return 0;
	swr_free(&m->swr);
	av_channel_layout_uninit(&m->swr_layout);
	if (av_channel_layout_copy(&m->swr_layout, &f->ch_layout) < 0)
		return -1;
	m->swr_rate = f->sample_rate;
	m->swr_fmt = f->format;
	AVChannelLayout out = AV_CHANNEL_LAYOUT_STEREO;
	if (swr_alloc_set_opts2(&m->swr, &out, AV_SAMPLE_FMT_FLT, MM_RATE, &f->ch_layout, f->format, f->sample_rate, 0, NULL) < 0)
		return -1;
	if (f->ch_layout.nb_channels == 1) {
		static const double both[2] = {1, 1};
		swr_set_matrix(m->swr, both, 1);
	}
	if (swr_init(m->swr) < 0) {
		swr_free(&m->swr);
		return -1;
	}
	return 0;
}

static int abuf_reserve(MmMedia *m, int more)
{
	if (m->aoff && m->aoff + m->alen + more > m->acap) {
		memmove(m->abuf, m->abuf + 2 * m->aoff, (size_t)m->alen * 2 * sizeof *m->abuf);
		m->aoff = 0;
	}
	if (m->alen + more <= m->acap)
		return 0;
	int cap = m->acap ? m->acap : 8192;
	while (cap < m->alen + more)
		cap *= 2;
	float *nb = realloc(m->abuf, (size_t)cap * 2 * sizeof *nb);
	if (!nb)
		return -1;
	m->abuf = nb;
	m->acap = cap;
	return 0;
}

/* what's buffered before upto let go (the place of what follows stays known) */
static void abuf_drop(MmMedia *m, int64_t upto)
{
	if (upto <= m->apos)
		return;
	int k = upto - m->apos < m->alen ? (int)(upto - m->apos) : m->alen;
	m->aoff += k;
	m->alen -= k;
	m->apos += k;
	if (!m->alen)
		m->aoff = 0;
}

static void abuf_reset(MmMedia *m)
{
	m->alen = m->aoff = 0;
	m->a_anchored = 0;
}

static int abuf_silence(MmMedia *m, int n)
{
	if (abuf_reserve(m, n) < 0)
		return -1;
	memset(m->abuf + 2 * (m->aoff + m->alen), 0, (size_t)n * 2 * sizeof *m->abuf);
	m->alen += n;
	return 0;
}

/* resampled onto the end of the buffer (f NULL: what the resampler still holds, at the end) */
static int audio_append(MmMedia *m, const AVFrame *f)
{
	const uint8_t *const *in = f ? (const uint8_t *const *)f->extended_data : NULL;
	const uint8_t *part[64];
	int nin = f ? f->nb_samples : 0;
	if (f) {
		AVStream *st = m->afmt->streams[m->aidx];
		double at = f->best_effort_timestamp != AV_NOPTS_VALUE ? ts_sec(m, st, f->best_effort_timestamp) * MM_RATE : NAN;
		if (!m->a_anchored) {   /* (the first since seeking: it says where the buffer is) */
			m->a_anchored = 1;
			m->alen = m->aoff = 0;
			m->a_skip = 0;
			swr_free(&m->swr);   /* (no tail of what came before the seek) */
			if (isnan(at))
				m->apos = m->a_next;
			else {
				/* (resampled, an input sample lands between two output ones unless its number is a multiple of
				   in / gcd(in, 48000): 147 at 44.1 kHz. The first one kept is such a one, so that every sample
				   comes out where it would have reading from the start) */
				int64_t i0 = llround(at / MM_RATE * f->sample_rate), step = f->sample_rate / av_gcd(f->sample_rate, MM_RATE);
				m->a_skip = (int)((step - i0 % step) % step);
				m->apos = av_rescale(i0 + m->a_skip, MM_RATE, f->sample_rate);
			}
			m->a_in_next = m->apos;
		} else if (!isnan(at) && at - m->a_in_next > MM_RATE / 20) {   /* (a gap in the file's sound: silence) */
			int gap = at - m->a_in_next > MM_RATE * 10 ? MM_RATE * 10 : (int)(at - m->a_in_next);
			if (abuf_silence(m, gap) < 0)
				return -1;
			m->a_in_next += gap;
		}
		if (m->a_skip) {   /* (the start of it dropped) */
			int k = m->a_skip < nin ? m->a_skip : nin, ch = f->ch_layout.nb_channels;
			int planar = av_sample_fmt_is_planar(f->format), bps = av_get_bytes_per_sample(f->format);
			if (planar && ch > 64)
				return -1;
			m->a_skip -= k;
			nin -= k;
			if (!nin)
				return 0;
			for (int c = 0; c < (planar ? ch : 1); c++)
				part[c] = f->extended_data[c] + (size_t)k * bps * (planar ? 1 : ch);
			in = part;
		}
		if (audio_resampler(m, f) < 0)
			return -1;
		m->a_in_next += (double)nin * MM_RATE / f->sample_rate;
	}
	if (!m->swr)
		return 0;
	int want = swr_get_out_samples(m->swr, nin);
	if (want <= 0)
		return 0;
	if (abuf_reserve(m, want) < 0)
		return -1;
	uint8_t *out[1] = {(uint8_t *)(m->abuf + 2 * (m->aoff + m->alen))};
	int got = swr_convert(m->swr, out, want, (const uint8_t **)in, nin);
	if (got < 0)
		return -1;
	m->alen += got;
	return 0;
}

/* some more sound decoded into the buffer: 0, 1 at the end, -1 on an error */
static int audio_step(MmMedia *m)
{
	for (int bad = 0;;) {
		int r = avcodec_receive_frame(m->ac, m->af);
		if (r == 0) {
			r = audio_append(m, m->af);
			av_frame_unref(m->af);
			return r;
		}
		if (r == AVERROR_EOF || (r == AVERROR(EAGAIN) && m->a_sent_eof)) {
			if (!m->a_eof) {
				m->a_eof = 1;
				if (audio_append(m, NULL) < 0)
					return -1;
			}
			return 1;
		}
		if (r != AVERROR(EAGAIN))
			return -1;
		r = av_read_frame(m->afmt, m->apkt);
		if (r == AVERROR(EAGAIN))
			continue;
		if (r < 0) {
			read_ended(m, m->afmt, r);
			avcodec_send_packet(m->ac, NULL);
			m->a_sent_eof = 1;
			continue;
		}
		if (m->apkt->stream_index == m->aidx) {
			r = avcodec_send_packet(m->ac, m->apkt);
			if (r == AVERROR(ENOMEM) || (r < 0 && ++bad > 1000)) {
				av_packet_unref(m->apkt);
				return -1;
			}
		}
		av_packet_unref(m->apkt);
	}
}

/* to a little before s (at 48 kHz), the buffer's place found from what's decoded first; landed after s (an index
   that isn't exact), further back, and from the beginning at the last */
static int audio_seek(MmMedia *m, int64_t s)
{
	static const double back[] = {A_PREROLL, 2, 8};
	AVStream *st = m->afmt->streams[m->aidx];
	int64_t first = stream_first(m->afmt, st);
	double first_s = ts_sec(m, st, first) * MM_RATE;
	for (int attempt = 0; attempt <= 3; attempt++) {
		int64_t ts = attempt < 3 ? sec_ts(m, st, (double)s / MM_RATE - back[attempt]) : first;
		if (seek_to(m->afmt, m->aidx, ts, first) < 0)
			return -1;
		avcodec_flush_buffers(m->ac);
		abuf_reset(m);
		m->a_eof = m->a_sent_eof = 0;
		m->a_live = 1;
		m->a_next = s;
		while (!m->a_anchored && !m->a_eof)
			if (audio_step(m) < 0)
				return -1;
		if (!m->a_anchored || m->apos <= s || attempt == 3 || ts <= first || s < first_s)
			return 0;
	}
	return 0;
}

int mm_audio(MmMedia *m, double t, float *out, int n)
{
	if (n <= 0)
		return 0;
	memset(out, 0, (size_t)n * MM_CHANNELS * sizeof *out);
	if (!m || m->aidx < 0)
		return 0;
	if (audio_open(m) < 0)
		return -1;
	double want = isfinite(t) ? t * MM_RATE : 0;
	int64_t s;
	if (m->a_live && fabs(want - m->a_next) < 0.5)
		s = m->a_next;   /* (carrying on) */
	else {
		s = llround(want);
		if (m->info.duration > 0 && s > (m->info.duration + 1) * MM_RATE) {   /* (well past the end: no need to look) */
			m->a_live = 0;
			return 0;
		}
		/* (a little way on from what's buffered is decoded to; anywhere else is sought) */
		if (!m->a_live || s < m->apos || (!m->a_eof && s > m->apos + m->alen + MM_RATE / 2))
			if (audio_seek(m, s) < 0) {
				m->a_live = 0;
				return -1;
			}
	}
	while (!m->a_eof && m->apos + m->alen < s + n) {
		abuf_drop(m, s);
		if (audio_step(m) < 0) {
			memset(out, 0, (size_t)n * MM_CHANNELS * sizeof *out);
			m->a_live = 0;
			return -1;
		}
	}
	int64_t from = s > m->apos ? s : m->apos, to = s + n < m->apos + m->alen ? s + n : m->apos + m->alen;
	if (to > from)
		memcpy(out + 2 * (from - s), m->abuf + 2 * (m->aoff + (from - m->apos)), (size_t)(to - from) * 2 * sizeof *out);
	abuf_drop(m, s + n);
	m->a_next = s + n;
	return 0;
}

/* ---------- loudness ---------- */

static float sample_abs(const uint8_t *p, enum AVSampleFormat fmt)
{
	switch (fmt) {
	case AV_SAMPLE_FMT_U8: return fabsf((*p - 128) / 128.0f);
	case AV_SAMPLE_FMT_S16: return fabsf(*(const int16_t *)p / 32768.0f);
	case AV_SAMPLE_FMT_S32: return fabsf(*(const int32_t *)p / 2147483648.0f);
	case AV_SAMPLE_FMT_S64: return fabsf((float)(*(const int64_t *)p / 9223372036854775808.0));
	case AV_SAMPLE_FMT_FLT: return fabsf(*(const float *)p);
	case AV_SAMPLE_FMT_DBL: return (float)fabs(*(const double *)p);
	default: return 0;
	}
}

/* each sample frame's loudest channel into its bucket, read straight from the decoder's own format (no resampling:
   the file's own rate) */
static void peaks_frame(const AVFrame *f, int64_t pos, int per_second, float *peaks, int count)
{
	enum AVSampleFormat packed = av_get_packed_sample_fmt(f->format);
	int planar = av_sample_fmt_is_planar(f->format), bps = av_get_bytes_per_sample(f->format);
	int ch = f->ch_layout.nb_channels, rate = f->sample_rate;
	if (bps <= 0 || ch <= 0 || rate <= 0)
		return;
	for (int i = 0; i < f->nb_samples;) {
		int64_t at = pos + i;
		if (at < 0) {   /* (before the file's start: up to it) */
			i += -at < f->nb_samples - i ? (int)-at : f->nb_samples - i;
			continue;
		}
		int64_t b = at * per_second / rate;
		if (b >= count)
			return;
		int64_t next = ((b + 1) * rate + per_second - 1) / per_second;   /* (the bucket's end, in samples) */
		int stop = next - pos < f->nb_samples ? (int)(next - pos) : f->nb_samples;
		if (stop <= i)
			stop = i + 1;
		float mx = peaks[b];
		for (; i < stop; i++)
			for (int c = 0; c < ch; c++) {
				const uint8_t *p = planar ? f->extended_data[c] + (size_t)i * bps : f->extended_data[0] + ((size_t)i * ch + c) * bps;
				float v = sample_abs(p, packed);
				if (v > mx)
					mx = v;
			}
		peaks[b] = mx > 1 ? 1 : mx;
	}
}

int mm_peaks(MmMedia *m, int per_second, float **peaks, int *count, volatile int *cancel)
{
	*peaks = NULL;
	*count = 0;
	if (!m || per_second <= 0)
		return -1;
	int n = m->info.duration > 0 ? (int)ceil(m->info.duration * per_second) : 0;
	if (m->aidx < 0) {   /* (no sound: silence, as long as the file) */
		*peaks = calloc(n ? n : 1, sizeof **peaks);
		*count = n;
		return *peaks ? 0 : -1;
	}
	if (audio_open(m) < 0)
		return -1;
	float *pk = calloc(n ? n : 1, sizeof *pk);
	if (!pk)
		return -1;
	AVStream *st = m->afmt->streams[m->aidx];
	int64_t first = stream_first(m->afmt, st);
	int ok = seek_to(m->afmt, m->aidx, first, first) >= 0;
	avcodec_flush_buffers(m->ac);
	m->a_live = 0;   /* (the sound's reading starts again wherever it's next asked for) */
	abuf_reset(m);
	int64_t pos = 0;
	int anchored = 0, sent_eof = 0;
	while (ok) {
		if (cancel && *cancel) {
			ok = 0;
			break;
		}
		int r = avcodec_receive_frame(m->ac, m->af);
		if (r == 0) {
			AVFrame *f = m->af;
			if (!anchored || (f->best_effort_timestamp != AV_NOPTS_VALUE &&
			                  fabs(ts_sec(m, st, f->best_effort_timestamp) * f->sample_rate - pos) > f->sample_rate / 20)) {
				anchored = 1;   /* (the start, or a gap: where it is from its time stamp) */
				if (f->best_effort_timestamp != AV_NOPTS_VALUE)
					pos = llround(ts_sec(m, st, f->best_effort_timestamp) * f->sample_rate);
			}
			if (!m->info.duration && f->sample_rate > 0) {   /* (no duration known: as long as it turns out) */
				int need = (int)(((pos + f->nb_samples) * per_second + f->sample_rate - 1) / f->sample_rate);
				if (need > n) {
					float *np = realloc(pk, (size_t)need * sizeof *np);
					if (!np) {
						ok = 0;
						break;
					}
					memset(np + n, 0, (size_t)(need - n) * sizeof *np);
					pk = np;
					n = need;
				}
			}
			peaks_frame(f, pos, per_second, pk, n);
			pos += f->nb_samples;
			av_frame_unref(f);
			continue;
		}
		if (r == AVERROR_EOF || (r == AVERROR(EAGAIN) && sent_eof))
			break;
		if (r != AVERROR(EAGAIN)) {
			ok = 0;
			break;
		}
		r = av_read_frame(m->afmt, m->apkt);
		if (r == AVERROR(EAGAIN))
			continue;
		if (r < 0) {
			avcodec_send_packet(m->ac, NULL);
			sent_eof = 1;
			continue;
		}
		if (m->apkt->stream_index == m->aidx && avcodec_send_packet(m->ac, m->apkt) == AVERROR(ENOMEM))
			ok = 0;
		av_packet_unref(m->apkt);
	}
	avcodec_flush_buffers(m->ac);
	if (!ok) {
		free(pk);
		return -1;
	}
	*peaks = pk;
	*count = n;
	return 0;
}
