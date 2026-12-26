/* FFmpeg's decoders opened, a graphics card's kind of frame asked for, and which way up a picture's shown: the same for
 * Media Player and Movie Maker. */
#ifndef DESKPAD_FFDEC_H
#define DESKPAD_FFDEC_H

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/display.h>
#include <libavutil/pixdesc.h>
#include <math.h>
#include <stdlib.h>

/* a stream's decoder, on the processor (threads: as many as there are processors); NULL: none */
static inline AVCodecContext *ff_open(AVStream *st, int threads)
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
		c->thread_count = 0;
		c->thread_type = FF_THREAD_FRAME | FF_THREAD_SLICE;
	}
	if (avcodec_open2(c, codec, NULL) < 0)
		avcodec_free_context(&c);
	return c;
}

/* the card's frames a decoder gives when it's handed a device of that type (AV_PIX_FMT_NONE: it can't) */
static inline enum AVPixelFormat ff_hw_format(const AVCodec *codec, enum AVHWDeviceType type)
{
	for (int i = 0;; i++) {
		const AVCodecHWConfig *cfg = avcodec_get_hw_config(codec, i);
		if (!cfg)
			return AV_PIX_FMT_NONE;
		if (cfg->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX && cfg->device_type == type)
			return cfg->pix_fmt;
	}
}

/* for a decoder's get_format: the one wanted when it's offered, else the first the processor does */
static inline enum AVPixelFormat ff_pick_format(const enum AVPixelFormat *fmts, enum AVPixelFormat want)
{
	for (const enum AVPixelFormat *p = fmts; *p != AV_PIX_FMT_NONE; p++)
		if (*p == want)
			return *p;
	for (const enum AVPixelFormat *p = fmts; *p != AV_PIX_FMT_NONE; p++)   /* (not on the card for this one: software) */
		if (!(av_pix_fmt_desc_get(*p)->flags & AV_PIX_FMT_FLAG_HWACCEL))
			return *p;
	return fmts[0];
}

/* a display matrix (phones' films) as EXIF's 1..8: read as ffmpeg's own command does, flips and all */
static inline int ff_matrix_orient(const int32_t *mx)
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

/* which way a picture's shown, as EXIF's 1..8: its own word for it (JPEG's EXIF, or a matrix), else its stream's.
   f NULL: the stream's */
static inline int ff_orient(const AVFrame *f, const AVStream *st)
{
	if (f) {
		const AVDictionaryEntry *o = av_dict_get(f->metadata, "Orientation", NULL, 0);
		if (o && atoi(o->value) >= 1 && atoi(o->value) <= 8)
			return atoi(o->value);
		const AVFrameSideData *sd = av_frame_get_side_data(f, AV_FRAME_DATA_DISPLAYMATRIX);
		if (sd && sd->size >= 9 * sizeof(int32_t))
			return ff_matrix_orient((const int32_t *)sd->data);
	}
#if LIBAVCODEC_VERSION_INT >= AV_VERSION_INT(60, 29, 100)
	const AVPacketSideData *sd = av_packet_side_data_get(st->codecpar->coded_side_data, st->codecpar->nb_coded_side_data,
	                                                     AV_PKT_DATA_DISPLAYMATRIX);
	if (sd && sd->size >= 9 * sizeof(int32_t))
		return ff_matrix_orient((const int32_t *)sd->data);
#else
	(void)st;
#endif
	return 1;
}

#endif
