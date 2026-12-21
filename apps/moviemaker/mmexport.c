/* Movie Maker's rendering out (mmio.h), through FFmpeg's encoders and muxers. The pictures come in as the editor
 * draws them (BGRA, premultiplied but opaque) and are converted by swscale to what the encoder takes; the sound
 * comes in float, any amount at a time, and is cut into the encoder's frames, each stamped by the samples before
 * it (the pictures by their number), so the two meet by time in the muxer whatever order they arrive in. The file
 * is written under a hidden name beside where it goes (.name.part) and only takes its name once it's finished; a
 * PNG sequence is written straight into its folder, and taken away again if it's given up. */
#define _GNU_SOURCE
#include "mmio.h"
#include "i18n.h"

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/hwcontext.h>
#include <libavutil/opt.h>
#include <libswscale/swscale.h>

#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct {
	const char *mux, *ext;
	const char *video[3];   /* (the encoders, best first) */
	const char *hw[MM_HW_COUNT];   /* (the graphics cards', by MmHw) */
	const char *audio[4];
} Format;

#define HW(codec) {NULL, codec "_vaapi", codec "_qsv", codec "_nvenc"}
#define NO_HW {NULL}

/* (WebM takes AV1 as well as VP9: its AV1 has the cards' encoders too) */
static const Format formats[MM_FORMAT_COUNT] = {
	[MM_MP4_H264] = {"mp4", ".mp4", {"libx264"}, HW("h264"), {"aac"}},
	[MM_MP4_HEVC] = {"mp4", ".mp4", {"libx265"}, HW("hevc"), {"aac"}},
	[MM_WEBM_VP9] = {"webm", ".webm", {"libvpx-vp9"}, NO_HW, {"libopus", "opus"}},
	[MM_WEBM_AV1] = {"webm", ".webm", {"libsvtav1", "libaom-av1"}, HW("av1"), {"libopus", "opus"}},
	[MM_MKV_H264_FLAC] = {"matroska", ".mkv", {"libx264"}, HW("h264"), {"flac"}},
	[MM_MOV_PRORES] = {"mov", ".mov", {"prores_ks"}, NO_HW, {"pcm_s16le"}},
	[MM_GIF] = {"gif", ".gif", {"gif"}, NO_HW, {NULL}},
	[MM_PNG_SEQ] = {"image2", "", {"png"}, NO_HW, {NULL}},
	[MM_AUDIO_FLAC] = {"flac", ".flac", {NULL}, NO_HW, {"flac"}},
	[MM_AUDIO_MP3] = {"mp3", ".mp3", {NULL}, NO_HW, {"libmp3lame"}},
	[MM_AUDIO_WAV] = {"wav", ".wav", {NULL}, NO_HW, {"pcm_s16le"}},
	[MM_AUDIO_OGG] = {"ogg", ".ogg", {NULL}, NO_HW, {"libvorbis", "libopus", "opus"}},
};

struct MmExport {
	MmExportSettings s;
	const Format *fm;
	char *path, *tmp;       /* (tmp: where it's written; NULL for a PNG sequence) */
	int made_dir;
	AVFormatContext *oc;
	AVStream *vst, *ast;
	AVCodecContext *vc, *ac;
	AVPacket *pkt;
	AVFrame *vf, *hwf, *af;
	AVBufferRef *hw_dev;
	struct SwsContext *sws;
	int w, h;               /* (the encoder's: even when it needs them) */
	int64_t vcount, acount; /* (pictures and samples sent) */
	int chunk;              /* (samples in an encoder frame) */
	float *pend;            /* (sound waiting for a whole frame) */
	int plen, pcap;
	int failed;
	char encoder[32];
	char err[256];
};

const char *mm_format_ext(MmFormat f)
{
	return f >= 0 && f < MM_FORMAT_COUNT ? formats[f].ext : "";
}

int mm_format_has_video(MmFormat f)
{
	return f >= 0 && f < MM_FORMAT_COUNT && formats[f].video[0];
}

int mm_format_has_audio(MmFormat f)
{
	return f >= 0 && f < MM_FORMAT_COUNT && formats[f].audio[0];
}

static const char *first_encoder(const char *const *names, int n)
{
	for (int i = 0; i < n && names[i]; i++)
		if (avcodec_find_encoder_by_name(names[i]))
			return names[i];
	return NULL;
}

int mm_format_available(MmFormat f)
{
	if (f < 0 || f >= MM_FORMAT_COUNT)
		return 0;
	const Format *fm = &formats[f];
	if (!av_guess_format(fm->mux, NULL, NULL))
		return 0;
	if (fm->video[0] && !first_encoder(fm->video, 3))
		return 0;
	return !fm->audio[0] || first_encoder(fm->audio, 4);
}

const char *mm_hw_encoder(MmFormat f, MmHw k)
{
	return f >= 0 && f < MM_FORMAT_COUNT && k > MM_HW_OFF && k < MM_HW_COUNT ? formats[f].hw[k] : NULL;
}

/* (what each encoder is given: known here rather than asked of FFmpeg, whose way of saying changes between
   versions) */
static enum AVPixelFormat video_format(const char *enc)
{
	return !strcmp(enc, "prores_ks") ? AV_PIX_FMT_YUV422P10 : !strcmp(enc, "gif") ? AV_PIX_FMT_RGB8
	       : !strcmp(enc, "png") ? AV_PIX_FMT_RGB24
	       : strstr(enc, "_vaapi") || strstr(enc, "_qsv") || strstr(enc, "_nvenc") ? AV_PIX_FMT_NV12 : AV_PIX_FMT_YUV420P;
}

static enum AVSampleFormat audio_format(const char *enc)
{
	return !strcmp(enc, "flac") || !strcmp(enc, "pcm_s16le") ? AV_SAMPLE_FMT_S16
	       : !strcmp(enc, "libopus") ? AV_SAMPLE_FMT_FLT : AV_SAMPLE_FMT_FLTP;
}

static int clampi(double v, int lo, int hi)
{
	long r = lround(v);
	return r < lo ? lo : r > hi ? hi : (int)r;
}

static void fail(MmExport *e, const char *msg)
{
	if (!e->failed) {
		e->failed = 1;
		snprintf(e->err, sizeof e->err, "%s", msg);
	}
}

/* the video encoder's settings: quality as a constant rate factor (or quantizer), or a bit rate */
static void video_options(MmExport *e, AVCodecContext *c, const char *enc)
{
	int q = e->s.quality < 0 ? 0 : e->s.quality > 100 ? 100 : e->s.quality;
	int kbps = e->s.video_kbps > 0 ? e->s.video_kbps : 8000;
	char v[32];
	c->bit_rate = q ? 0 : (int64_t)kbps * 1000;
	if (!strcmp(enc, "libx264") || !strcmp(enc, "libx265")) {
		av_opt_set(c->priv_data, "preset", "fast", 0);
		if (q) {   /* (x264: 23 at 70, 11 at 100; x265 five more, its own default at 70) */
			snprintf(v, sizeof v, "%d", clampi((!strcmp(enc, "libx265") ? 56 : 51) - q * 0.4, 0, 51));
			av_opt_set(c->priv_data, "crf", v, 0);
		}
		if (!strcmp(enc, "libx265"))
			av_opt_set(c->priv_data, "x265-params", "log-level=error", 0);
	} else if (!strcmp(enc, "libvpx-vp9") || !strcmp(enc, "libaom-av1") || !strcmp(enc, "libsvtav1")) {
		if (q) {   /* (0..63: 32 at 70) */
			snprintf(v, sizeof v, "%d", clampi(63 - q * 0.45, 0, 63));
			av_opt_set(c->priv_data, "crf", v, 0);
		}
		if (!strcmp(enc, "libvpx-vp9")) {
			av_opt_set(c->priv_data, "deadline", "good", 0);
			av_opt_set(c->priv_data, "cpu-used", "4", 0);
			av_opt_set(c->priv_data, "row-mt", "1", 0);
		} else if (!strcmp(enc, "libaom-av1")) {
			av_opt_set(c->priv_data, "cpu-used", "6", 0);
			av_opt_set(c->priv_data, "row-mt", "1", 0);
		} else
			av_opt_set(c->priv_data, "preset", "8", 0);
	} else if (!strcmp(enc, "prores_ks")) {
		av_opt_set(c->priv_data, "profile", q >= 90 ? "hq" : "standard", 0);
		c->bit_rate = 0;
	} else if (strstr(enc, "_vaapi")) {
		if (q && !strncmp(enc, "av1", 3))   /* (AV1's quantizer index, 0..255: four times the rate factor above) */
			c->global_quality = clampi((63 - q * 0.45) * 4, 1, 255);
		else if (q)
			c->global_quality = clampi(51 - q * 0.4, 1, 51);   /* (the quantizer: as x264's rate factor) */
	} else if (strstr(enc, "_nvenc")) {
		av_opt_set(c->priv_data, "preset", "p5", 0);
		av_opt_set(c->priv_data, "tune", "hq", 0);
		av_opt_set(c->priv_data, "rc", "vbr", 0);
		if (q) {   /* (constant quality, as x264's rate factor; AV1's on its own 0..63, as the processor's AV1) */
			int av1 = !strncmp(enc, "av1", 3);
			snprintf(v, sizeof v, "%d", av1 ? clampi(63 - q * 0.45, 1, 63) : clampi(51 - q * 0.4, 1, 51));
			av_opt_set(c->priv_data, "cq", v, 0);
		}
	} else if (strstr(enc, "_qsv")) {
		if (q)   /* (intelligent constant quality: 1..51, as x264's rate factor, AV1's too) */
			c->global_quality = clampi(51 - q * 0.4, 1, 51);
		av_opt_set(c->priv_data, "look_ahead", "0", 0);   /* (H.264's only: the others haven't the option) */
	} else
		c->bit_rate = 0;
}

/* hw: the MmHw it's one of (VA-API's takes the card's own frames; Quick Sync's and NVENC's take NV12 as it is) */
static int open_video_encoder(MmExport *e, const char *enc, int hw)
{
	const AVCodec *codec = avcodec_find_encoder_by_name(enc);
	AVCodecContext *c = codec ? avcodec_alloc_context3(codec) : NULL;
	if (!c)
		return -1;
	c->width = e->w, c->height = e->h;
	c->time_base = (AVRational){e->s.fps_den, e->s.fps_num};
	c->framerate = (AVRational){e->s.fps_num, e->s.fps_den};
	c->sample_aspect_ratio = (AVRational){1, 1};
	c->thread_count = 0;
	enum AVPixelFormat pf = video_format(enc);
	if (pf == AV_PIX_FMT_YUV420P || pf == AV_PIX_FMT_YUV422P10 || pf == AV_PIX_FMT_NV12) {
		int hd = e->h >= 720;   /* (BT.709 for HD, BT.601 otherwise, limited range: what players assume) */
		c->colorspace = hd ? AVCOL_SPC_BT709 : AVCOL_SPC_SMPTE170M;
		c->color_primaries = hd ? AVCOL_PRI_BT709 : AVCOL_PRI_SMPTE170M;
		c->color_trc = hd ? AVCOL_TRC_BT709 : AVCOL_TRC_SMPTE170M;
		c->color_range = AVCOL_RANGE_MPEG;
	}
	video_options(e, c, enc);
	if (!e->oc || e->oc->oformat->flags & AVFMT_GLOBALHEADER)   /* (no file: a trial, as an MP4's) */
		c->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
	if (hw == MM_HW_VAAPI) {   /* (frames uploaded to the card's surfaces) */
		AVBufferRef *frames = NULL;
		if (av_hwdevice_ctx_create(&e->hw_dev, AV_HWDEVICE_TYPE_VAAPI, NULL, NULL, 0) < 0 ||
		    !(frames = av_hwframe_ctx_alloc(e->hw_dev))) {
			avcodec_free_context(&c);
			av_buffer_unref(&e->hw_dev);
			return -1;
		}
		AVHWFramesContext *fc = (AVHWFramesContext *)frames->data;
		fc->format = AV_PIX_FMT_VAAPI;
		fc->sw_format = AV_PIX_FMT_NV12;
		fc->width = e->w, fc->height = e->h;
		fc->initial_pool_size = 20;
		if (av_hwframe_ctx_init(frames) < 0 || !(c->hw_frames_ctx = av_buffer_ref(frames))) {
			av_buffer_unref(&frames);
			avcodec_free_context(&c);
			av_buffer_unref(&e->hw_dev);
			return -1;
		}
		av_buffer_unref(&frames);
		c->pix_fmt = AV_PIX_FMT_VAAPI;
	} else
		c->pix_fmt = pf;
	if (avcodec_open2(c, codec, NULL) < 0) {
		avcodec_free_context(&c);
		av_buffer_unref(&e->hw_dev);
		return -1;
	}
	e->vc = c;
	snprintf(e->encoder, sizeof e->encoder, "%s", enc);
	return 0;
}

/* (the answers: by encoder, as two formats can share one) */
static struct { char name[16]; int ok; } tried[16];
static int ntried;
static pthread_mutex_t tried_lock = PTHREAD_MUTEX_INITIALIZER;

int mm_hw_usable(MmFormat f, MmHw k)
{
	const char *enc = mm_hw_encoder(f, k);
	if (!enc || !avcodec_find_encoder_by_name(enc))
		return 0;
	pthread_mutex_lock(&tried_lock);
	for (int i = 0; i < ntried; i++)
		if (!strcmp(tried[i].name, enc)) {
			int ok = tried[i].ok;
			pthread_mutex_unlock(&tried_lock);
			return ok;
		}
	/* (a small picture, as a render's would be set up but with no file; FFmpeg's complaints about a card that isn't
	   there kept quiet) */
	MmExport *e = calloc(1, sizeof *e);
	int ok = 0;
	if (e) {
		e->s.quality = 75;
		e->s.fps_num = 30, e->s.fps_den = 1;
		e->w = 256, e->h = 144;
		int level = av_log_get_level();
		av_log_set_level(AV_LOG_QUIET);
		ok = open_video_encoder(e, enc, k) == 0;
		av_log_set_level(level);
		avcodec_free_context(&e->vc);
		av_buffer_unref(&e->hw_dev);
		free(e);
	}
	if (ntried < (int)(sizeof tried / sizeof *tried)) {
		snprintf(tried[ntried].name, sizeof tried[ntried].name, "%s", enc);
		tried[ntried++].ok = ok;
	}
	pthread_mutex_unlock(&tried_lock);
	return ok;
}

static int open_audio_encoder(MmExport *e, const char *enc)
{
	const AVCodec *codec = avcodec_find_encoder_by_name(enc);
	AVCodecContext *c = codec ? avcodec_alloc_context3(codec) : NULL;
	if (!c)
		return -1;
	c->sample_rate = MM_RATE;
	c->time_base = (AVRational){1, MM_RATE};
	c->sample_fmt = audio_format(enc);
	AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
	if (av_channel_layout_copy(&c->ch_layout, &stereo) < 0) {
		avcodec_free_context(&c);
		return -1;
	}
	int lossy = strcmp(enc, "flac") && strcmp(enc, "pcm_s16le");
	int kbps = e->s.audio_kbps > 0 ? e->s.audio_kbps : !strcmp(enc, "aac") || !strcmp(enc, "libmp3lame") ? 192 : 128;
	c->bit_rate = lossy ? (int64_t)kbps * 1000 : 0;
	if (!strcmp(enc, "opus"))
		c->strict_std_compliance = FF_COMPLIANCE_EXPERIMENTAL;   /* (FFmpeg's own Opus: only when libopus isn't there) */
	if (e->oc->oformat->flags & AVFMT_GLOBALHEADER)
		c->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
	if (avcodec_open2(c, codec, NULL) < 0) {
		avcodec_free_context(&c);
		return -1;
	}
	e->ac = c;
	e->chunk = c->frame_size > 0 ? c->frame_size : 1024;
	if (!e->vc)
		snprintf(e->encoder, sizeof e->encoder, "%s", enc);
	return 0;
}

/* a stream for an opened encoder */
static AVStream *add_stream(MmExport *e, AVCodecContext *c)
{
	AVStream *st = avformat_new_stream(e->oc, NULL);
	if (!st || avcodec_parameters_from_context(st->codecpar, c) < 0)
		return NULL;
	st->time_base = c->time_base;
	if (c->codec_type == AVMEDIA_TYPE_VIDEO) {
		st->avg_frame_rate = c->framerate;
		st->sample_aspect_ratio = c->sample_aspect_ratio;
	}
	return st;
}

/* the hidden name beside the file: dir/.name.part */
static char *part_name(const char *path)
{
	const char *slash = strrchr(path, '/');
	size_t dir = slash ? (size_t)(slash - path) + 1 : 0;
	size_t n = strlen(path) + 8;
	char *p = malloc(n);
	if (p)
		snprintf(p, n, "%.*s.%s.part", (int)dir, path, path + dir);
	return p;
}

/* a PNG sequence's file name pattern: the folder with its %s doubled, then %06d.png */
static char *png_pattern(const char *dir)
{
	size_t n = strlen(dir) * 2 + 16;
	char *p = malloc(n), *o = p;
	if (!p)
		return NULL;
	for (const char *s = dir; *s; s++) {
		if (*s == '%')
			*o++ = '%';
		*o++ = *s;
	}
	if (o > p && o[-1] == '/')
		o--;
	snprintf(o, n - (size_t)(o - p), "/%%06d.png");
	return p;
}

static void remove_output(MmExport *e)
{
	if (e->tmp) {
		unlink(e->tmp);
		return;
	}
	if (e->s.format != MM_PNG_SEQ || !e->path)
		return;
	for (int64_t i = 1; i <= e->vcount + 1; i++) {
		char name[8192];
		snprintf(name, sizeof name, "%s/%06lld.png", e->path, (long long)i);
		unlink(name);
	}
	if (e->made_dir)
		rmdir(e->path);
}

static void export_free(MmExport *e)
{
	if (e->oc) {
		if (e->oc->pb)
			avio_closep(&e->oc->pb);
		avformat_free_context(e->oc);
	}
	avcodec_free_context(&e->vc);
	avcodec_free_context(&e->ac);
	av_packet_free(&e->pkt);
	av_frame_free(&e->vf);
	av_frame_free(&e->hwf);
	av_frame_free(&e->af);
	av_buffer_unref(&e->hw_dev);
	sws_freeContext(e->sws);
	free(e->pend);
	free(e->path);
	free(e->tmp);
	free(e);
}

MmExport *mm_export_open(const char *path, const MmExportSettings *s, char *err, size_t errn)
{
	MmExport *e = calloc(1, sizeof *e);
	if (!e || !(e->path = strdup(path)) || !(e->pkt = av_packet_alloc())) {
		snprintf(err, errn, "%s", _("There isn't enough memory."));
		if (e)
			export_free(e);
		return NULL;
	}
	e->s = *s;
	if (s->format < 0 || s->format >= MM_FORMAT_COUNT || !mm_format_available(s->format) ||
	    (mm_format_has_video(s->format) && (s->w <= 0 || s->h <= 0 || s->fps_num <= 0 || s->fps_den <= 0))) {
		snprintf(err, errn, "%s", _("This format can't be written on this computer."));
		export_free(e);
		return NULL;
	}
	e->fm = &formats[s->format];
	const Format *fm = e->fm;
	int even = s->format != MM_GIF && s->format != MM_PNG_SEQ;
	e->w = even ? s->w & ~1 : s->w;
	e->h = even ? s->h & ~1 : s->h;
	if (e->w < 2 && even)
		e->w = 2;
	if (e->h < 2 && even)
		e->h = 2;
	char *pattern = NULL;   /* (a PNG sequence's file names) */
	if (s->format == MM_PNG_SEQ) {
		if (mkdir(path, 0777) == 0)
			e->made_dir = 1;
		else if (errno != EEXIST) {
			snprintf(err, errn, "%s", _("This file can't be written."));
			export_free(e);
			return NULL;
		}
		pattern = png_pattern(path);
	} else
		e->tmp = part_name(path);
	const char *target = pattern ? pattern : e->tmp;
	const char *msg = _("This format can't be written on this computer.");
	if (!target || avformat_alloc_output_context2(&e->oc, NULL, fm->mux, target) < 0 || !e->oc) {
		msg = _("There isn't enough memory.");
		goto failed;
	}
	/* the encoders: the graphics card's first when asked for, falling back to the processor's when it won't open */
	if (fm->video[0]) {
		const char *hwe = mm_hw_encoder(s->format, (MmHw)s->hw);
		int ok = hwe && avcodec_find_encoder_by_name(hwe) && open_video_encoder(e, hwe, s->hw) == 0;
		for (int i = 0; !ok && i < 3 && fm->video[i]; i++)
			ok = open_video_encoder(e, fm->video[i], 0) == 0;
		if (!ok || !(e->vst = add_stream(e, e->vc)))
			goto failed;
		e->vf = av_frame_alloc();
		if (!e->vf)
			goto failed;
		e->vf->format = video_format(e->encoder);
		e->vf->width = e->w, e->vf->height = e->h;
		if (av_frame_get_buffer(e->vf, 0) < 0)
			goto failed;
		if (e->vc->pix_fmt == AV_PIX_FMT_VAAPI && !(e->hwf = av_frame_alloc()))
			goto failed;
	}
	if (fm->audio[0]) {
		int ok = 0;
		for (int i = 0; !ok && i < 4 && fm->audio[i]; i++)
			ok = avcodec_find_encoder_by_name(fm->audio[i]) && open_audio_encoder(e, fm->audio[i]) == 0;
		if (!ok || !(e->ast = add_stream(e, e->ac)) || !(e->af = av_frame_alloc()))
			goto failed;
	}
	msg = _("This file can't be written.");
	if (!(e->oc->oformat->flags & AVFMT_NOFILE) && avio_open(&e->oc->pb, target, AVIO_FLAG_WRITE) < 0)
		goto failed;
	AVDictionary *opt = NULL;
	if (!strcmp(fm->mux, "mp4") || !strcmp(fm->mux, "mov"))
		av_dict_set(&opt, "movflags", "+faststart", 0);   /* (the index at the front: plays while it downloads) */
	int r = avformat_write_header(e->oc, &opt);
	av_dict_free(&opt);
	if (r < 0)
		goto failed;
	free(pattern);
	return e;
failed:
	free(pattern);
	snprintf(err, errn, "%s", msg);
	mm_export_abort(e);
	return NULL;
}

/* what an encoder has ready, into the file (frame NULL: the encoder emptied, at the end) */
static int encode(MmExport *e, AVCodecContext *c, AVStream *st, const AVFrame *frame)
{
	int r = avcodec_send_frame(c, frame);
	if (r < 0 && !(r == AVERROR_EOF && !frame)) {
		fail(e, _("This file can't be written."));
		return -1;
	}
	for (;;) {
		r = avcodec_receive_packet(c, e->pkt);
		if (r == AVERROR(EAGAIN) || r == AVERROR_EOF)
			return 0;
		if (r < 0) {
			fail(e, _("This file can't be written."));
			return -1;
		}
		if (c->codec_type == AVMEDIA_TYPE_VIDEO && e->pkt->duration <= 0)
			e->pkt->duration = 1;
		av_packet_rescale_ts(e->pkt, c->time_base, st->time_base);
		e->pkt->stream_index = st->index;
		r = av_interleaved_write_frame(e->oc, e->pkt);
		av_packet_unref(e->pkt);
		if (r < 0) {
			fail(e, _("This file can't be written."));
			return -1;
		}
	}
}

int mm_export_video(MmExport *e, const uint32_t *px, int stride)
{
	if (e->failed)
		return -1;
	if (!e->vc)
		return 0;
	if (av_frame_make_writable(e->vf) < 0) {
		fail(e, _("There isn't enough memory."));
		return -1;
	}
	enum AVPixelFormat pf = e->vf->format;
	struct SwsContext *old = e->sws;
	e->sws = sws_getCachedContext(e->sws, e->w, e->h, AV_PIX_FMT_BGRA, e->w, e->h, pf, SWS_BICUBIC, NULL, NULL, NULL);
	if (!e->sws) {
		fail(e, _("There isn't enough memory."));
		return -1;
	}
	if (e->sws != old && e->vc->colorspace != AVCOL_SPC_UNSPECIFIED) {
		int cs = e->vc->colorspace == AVCOL_SPC_BT709 ? SWS_CS_ITU709 : SWS_CS_ITU601;
		sws_setColorspaceDetails(e->sws, sws_getCoefficients(SWS_CS_DEFAULT), 1, sws_getCoefficients(cs), 0, 0, 1 << 16,
		                         1 << 16);
	}
	const uint8_t *src[4] = {(const uint8_t *)px, NULL, NULL, NULL};
	int sl[4] = {stride * 4, 0, 0, 0};
	sws_scale(e->sws, src, sl, 0, e->h, e->vf->data, e->vf->linesize);
	e->vf->pts = e->vcount++;
	e->vf->duration = 1;
	if (e->hwf) {   /* (onto one of the card's surfaces) */
		av_frame_unref(e->hwf);
		if (av_hwframe_get_buffer(e->vc->hw_frames_ctx, e->hwf, 0) < 0 || av_hwframe_transfer_data(e->hwf, e->vf, 0) < 0) {
			fail(e, _("This file can't be written."));
			return -1;
		}
		e->hwf->pts = e->vf->pts;
		e->hwf->duration = 1;
		return encode(e, e->vc, e->vst, e->hwf);
	}
	return encode(e, e->vc, e->vst, e->vf);
}

/* n samples from the front of what's waiting, into one of the encoder's frames */
static int audio_frame(MmExport *e, const float *pcm, int n)
{
	AVFrame *f = e->af;
	av_frame_unref(f);
	f->format = e->ac->sample_fmt;
	f->nb_samples = n;
	f->sample_rate = MM_RATE;
	if (av_channel_layout_copy(&f->ch_layout, &e->ac->ch_layout) < 0 || av_frame_get_buffer(f, 0) < 0) {
		fail(e, _("There isn't enough memory."));
		return -1;
	}
	switch (f->format) {
	case AV_SAMPLE_FMT_FLTP: {
		float *l = (float *)f->data[0], *r = (float *)f->data[1];
		for (int i = 0; i < n; i++)
			l[i] = pcm[2 * i], r[i] = pcm[2 * i + 1];
		break;
	}
	case AV_SAMPLE_FMT_S16: {
		int16_t *o = (int16_t *)f->data[0];
		for (int i = 0; i < 2 * n; i++) {
			float v = pcm[i] * 32767.0f;
			o[i] = v >= 32767 ? 32767 : v <= -32768 ? -32768 : (int16_t)lrintf(v);
		}
		break;
	}
	default:
		memcpy(f->data[0], pcm, (size_t)n * 2 * sizeof *pcm);
		break;
	}
	f->pts = e->acount;
	e->acount += n;
	return encode(e, e->ac, e->ast, f);
}

int mm_export_audio(MmExport *e, const float *pcm, int n)
{
	if (e->failed)
		return -1;
	if (!e->ac || n <= 0)
		return 0;
	if (e->plen + n > e->pcap) {
		int cap = e->pcap ? e->pcap : 8192 > 2 * e->chunk ? 8192 : 2 * e->chunk;
		while (cap < e->plen + n)
			cap *= 2;
		float *np = realloc(e->pend, (size_t)cap * 2 * sizeof *np);
		if (!np) {
			fail(e, _("There isn't enough memory."));
			return -1;
		}
		e->pend = np;
		e->pcap = cap;
	}
	memcpy(e->pend + 2 * e->plen, pcm, (size_t)n * 2 * sizeof *pcm);
	e->plen += n;
	int done = 0;
	while (e->plen - done >= e->chunk) {
		if (audio_frame(e, e->pend + 2 * done, e->chunk) < 0)
			return -1;
		done += e->chunk;
	}
	if (done) {
		memmove(e->pend, e->pend + 2 * done, (size_t)(e->plen - done) * 2 * sizeof *e->pend);
		e->plen -= done;
	}
	return 0;
}

int mm_export_close(MmExport *e, char *err, size_t errn)
{
	if (!e->failed && e->ac && e->plen > 0) {   /* (the last, short frame: padded with silence if the encoder needs) */
		int caps = e->ac->codec->capabilities, n = e->plen;
		if (!(caps & (AV_CODEC_CAP_SMALL_LAST_FRAME | AV_CODEC_CAP_VARIABLE_FRAME_SIZE))) {
			memset(e->pend + 2 * n, 0, (size_t)(e->chunk - n) * 2 * sizeof *e->pend);   /* (pcap is at least two frames) */
			n = e->chunk;
		}
		audio_frame(e, e->pend, n);
		e->plen = 0;
	}
	if (!e->failed && e->vc)
		encode(e, e->vc, e->vst, NULL);
	if (!e->failed && e->ac)
		encode(e, e->ac, e->ast, NULL);
	if (!e->failed && av_write_trailer(e->oc) < 0)
		fail(e, _("This file can't be written."));
	if (e->oc->pb && avio_closep(&e->oc->pb) < 0)
		fail(e, _("This file can't be written."));
	if (!e->failed && e->tmp && rename(e->tmp, e->path) < 0)
		fail(e, _("This file can't be written."));
	int r = e->failed ? -1 : 0;
	if (r < 0) {
		snprintf(err, errn, "%s", e->err);
		remove_output(e);
	}
	export_free(e);
	return r;
}

void mm_export_abort(MmExport *e)
{
	if (!e)
		return;
	if (e->oc && e->oc->pb)
		avio_closep(&e->oc->pb);
	remove_output(e);
	export_free(e);
}

const char *mm_export_encoder(const MmExport *e)
{
	return e ? e->encoder : "";
}
