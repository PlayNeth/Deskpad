/* Pictures read and written through FFmpeg: anything it decodes opens (PNG, JPEG, BMP, GIF, TIFF, WebP, the first
 * frame of a film...); PNG, JPEG, BMP, GIF, TIFF and WebP are written, by the file's extension. The pixels go
 * through swscale both ways (GIF's 256 colours dithered there). */
#define _GNU_SOURCE
#include "imgio.h"
#include "i18n.h"

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <emmintrin.h>
#include <libavutil/display.h>
#include <libavutil/imgutils.h>
#include <math.h>
#include <libavutil/opt.h>
#include <libswscale/swscale.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

static void quiet(void)   /* (FFmpeg's notes on stderr: only its errors) */
{
	static int done;
	if (!done)
		av_log_set_level(AV_LOG_ERROR), done = 1;
}

static void set_err(char *err, size_t n, const char *what, int code)
{
	quiet();
	if (!err || !n)
		return;
	if (code < 0) {
		char e[AV_ERROR_MAX_STRING_SIZE];
		av_strerror(code, e, sizeof e);
		snprintf(err, n, "%s: %s", what, e);
	} else
		snprintf(err, n, "%s", what);
}

/* EXIF's orientation (a photo's metadata) or a display matrix, as EXIF's 1..8 */
static int orientation(const AVFrame *f)
{
	const AVDictionaryEntry *o = av_dict_get(f->metadata, "Orientation", NULL, 0);
	if (o && atoi(o->value) >= 1 && atoi(o->value) <= 8)
		return atoi(o->value);
	const AVFrameSideData *sd = av_frame_get_side_data(f, AV_FRAME_DATA_DISPLAYMATRIX);
	if (!sd)
		return 1;
	double theta = -av_display_rotation_get((const int32_t *)sd->data);   /* (clockwise, in degrees) */
	int r = ((int)lround(theta / 90) % 4 + 4) % 4;
	return r == 1 ? 6 : r == 2 ? 3 : r == 3 ? 8 : 1;
}

/* the picture turned the way its orientation says it's to be seen (a phone's photo, held upright) */
static int upright(Image *im, int orient)
{
	/* where a point (u, v) of the picture as shown comes from in the picture as decoded (w x h):
	   s = a u + b v + c (w - 1), t = d u + e v + f (h - 1) */
	static const signed char table[9][6] = {
	    {1, 0, 0, 0, 1, 0}, {1, 0, 0, 0, 1, 0}, {-1, 0, 1, 0, 1, 0}, {-1, 0, 1, 0, -1, 1}, {1, 0, 0, 0, -1, 1},
	    {0, 1, 0, 1, 0, 0}, {0, 1, 0, -1, 0, 1}, {0, -1, 1, -1, 0, 1}, {0, -1, 1, 1, 0, 0},
	};
	if (orient <= 1 || orient > 8)
		return 0;
	const signed char *o = table[orient];
	int w = im->w, h = im->h, nw = orient >= 5 ? h : w, nh = orient >= 5 ? w : h;
	Image n;
	if (img_alloc(&n, nw, nh))
		return -1;
	for (int v = 0; v < nh; v++)
		for (int u = 0; u < nw; u++) {
			int sx = o[0] * u + o[1] * v + o[2] * (w - 1), sy = o[3] * u + o[4] * v + o[5] * (h - 1);
			n.px[(size_t)v * (size_t)nw + (size_t)u] = im->px[(size_t)sy * (size_t)w + (size_t)sx];
		}
	img_free(im);
	*im = n;
	return 0;
}

/* a decoded frame into the picture: BGRA in memory is our 0xAARRGGBB; see-through parts go over white */
static int take_frame(const AVFrame *f, Image *out)
{
	if (img_alloc(out, f->width, f->height))
		return -1;
	struct SwsContext *sws = sws_getContext(f->width, f->height, f->format, f->width, f->height, AV_PIX_FMT_BGRA,
	                                        SWS_BICUBIC | SWS_ACCURATE_RND | SWS_FULL_CHR_H_INT, NULL, NULL, NULL);
	if (!sws) {
		img_free(out);
		return -1;
	}
	/* (the frame's own colours: BT.709 for HD ones, BT.601 otherwise; limited or full range) */
	int cs = f->colorspace == AVCOL_SPC_BT709 ? SWS_CS_ITU709 : f->colorspace == AVCOL_SPC_BT2020_NCL ||
	         f->colorspace == AVCOL_SPC_BT2020_CL ? SWS_CS_BT2020 : SWS_CS_ITU601;
	int full = f->color_range == AVCOL_RANGE_JPEG || f->format == AV_PIX_FMT_YUVJ420P || f->format == AV_PIX_FMT_YUVJ422P ||
	           f->format == AV_PIX_FMT_YUVJ444P || f->format == AV_PIX_FMT_YUVJ440P;
	int *inv, *tab, sr, dr, br, co, sa;
	if (sws_getColorspaceDetails(sws, &inv, &sr, &tab, &dr, &br, &co, &sa) >= 0)
		sws_setColorspaceDetails(sws, sws_getCoefficients(cs), full, tab, 1, br, co, sa);
	uint8_t *dst[4] = {(uint8_t *)out->px};
	int ls[4] = {out->w * 4};
	sws_scale(sws, (const uint8_t *const *)f->data, f->linesize, 0, f->height, dst, ls);
	sws_freeContext(sws);
	/* see-through pixels over white, four at a time (most pictures have none: those four are skipped) */
	size_t n = (size_t)out->w * (size_t)out->h, i = 0;
	const __m128i z = _mm_setzero_si128(), k255 = _mm_set1_epi16(255), k128 = _mm_set1_epi16(128);
	const __m128i opaque = _mm_set1_epi32((int)0xff000000);
	for (; i + 4 <= n; i += 4) {
		__m128i p = _mm_loadu_si128((const __m128i *)(out->px + i));
		if (_mm_movemask_epi8(_mm_cmpeq_epi32(_mm_and_si128(p, opaque), opaque)) == 0xffff)
			continue;
		__m128i lo = _mm_unpacklo_epi8(p, z), hi = _mm_unpackhi_epi8(p, z);
		__m128i al = _mm_shufflehi_epi16(_mm_shufflelo_epi16(lo, 0xff), 0xff);   /* (each pixel's alpha, four times) */
		__m128i ah = _mm_shufflehi_epi16(_mm_shufflelo_epi16(hi, 0xff), 0xff);
		/* (c a + 255 (255 - a)) / 255, rounded */
		lo = _mm_add_epi16(_mm_add_epi16(_mm_mullo_epi16(lo, al), _mm_mullo_epi16(k255, _mm_sub_epi16(k255, al))), k128);
		hi = _mm_add_epi16(_mm_add_epi16(_mm_mullo_epi16(hi, ah), _mm_mullo_epi16(k255, _mm_sub_epi16(k255, ah))), k128);
		lo = _mm_srli_epi16(_mm_add_epi16(lo, _mm_srli_epi16(lo, 8)), 8);
		hi = _mm_srli_epi16(_mm_add_epi16(hi, _mm_srli_epi16(hi, 8)), 8);
		_mm_storeu_si128((__m128i *)(out->px + i), _mm_or_si128(_mm_packus_epi16(lo, hi), opaque));
	}
	for (; i < n; i++) {
		uint32_t p = out->px[i], a = p >> 24, o = 0xff000000;
		for (int sh = 0; sh < 24; sh += 8) {
			uint32_t t = (p >> sh & 255) * a + 255 * (255 - a) + 128;
			o |= ((t + (t >> 8)) >> 8) << sh;
		}
		out->px[i] = o;
	}
	return upright(out, orientation(f));
}

/* reading from memory (a picture pasted) */
typedef struct { const uint8_t *p; size_t n, at; } Mem;

static int mem_read(void *opaque, uint8_t *buf, int size)
{
	Mem *m = opaque;
	size_t left = m->n - m->at;
	if (!left)
		return AVERROR_EOF;
	if ((size_t)size > left)
		size = (int)left;
	memcpy(buf, m->p + m->at, (size_t)size);
	m->at += (size_t)size;
	return size;
}

static int64_t mem_seek(void *opaque, int64_t off, int whence)
{
	Mem *m = opaque;
	if (whence == AVSEEK_SIZE)
		return (int64_t)m->n;
	int64_t to = whence == SEEK_CUR ? (int64_t)m->at + off : whence == SEEK_END ? (int64_t)m->n + off : off;
	if (to < 0 || to > (int64_t)m->n)
		return -1;
	m->at = (size_t)to;
	return to;
}

static int load(const char *path, const void *data, size_t len, Image *out, char *err, size_t errn)
{
	quiet();
	AVFormatContext *fc = NULL;
	AVCodecContext *cc = NULL;
	AVIOContext *io = NULL;
	Mem mem = {data, len, 0};
	AVPacket *pkt = av_packet_alloc();
	AVFrame *f = av_frame_alloc();
	int ret = -1, r;
	if (!pkt || !f)
		goto done;
	if (data) {
		unsigned char *buf = av_malloc(65536);
		io = buf ? avio_alloc_context(buf, 65536, 0, &mem, mem_read, NULL, mem_seek) : NULL;
		fc = io ? avformat_alloc_context() : NULL;
		if (!fc) {
			if (!io)
				av_free(buf);
			set_err(err, errn, _("Not enough memory."), 0);
			goto done;
		}
		fc->pb = io;
	}
	AVDictionary *as_named = NULL;   /* ("img%02d.png" is that file, not the first of a numbered series) */
	av_dict_set(&as_named, "pattern_type", "none", 0);
	r = avformat_open_input(&fc, data ? NULL : path, NULL, &as_named);
	av_dict_free(&as_named);
	if (r < 0) {
		set_err(err, errn, data ? _("This is not a picture.") : path, r);
		goto done;
	}
	avformat_find_stream_info(fc, NULL);
	const AVCodec *codec = NULL;
	int si = av_find_best_stream(fc, AVMEDIA_TYPE_VIDEO, -1, -1, &codec, 0);
	if (si < 0 || !codec) {
		set_err(err, errn, _("This is not a picture."), 0);
		goto done;
	}
	cc = avcodec_alloc_context3(codec);
	if (!cc || avcodec_parameters_to_context(cc, fc->streams[si]->codecpar) < 0 || avcodec_open2(cc, codec, NULL) < 0) {
		set_err(err, errn, _("This picture's format can't be read."), 0);
		goto done;
	}
	int eof = 0;
	while (ret < 0) {
		if (!eof) {
			r = av_read_frame(fc, pkt);
			if (r < 0) {
				eof = 1;
				avcodec_send_packet(cc, NULL);   /* (what the decoder holds back: out now) */
			} else {
				if (pkt->stream_index == si)
					avcodec_send_packet(cc, pkt);
				av_packet_unref(pkt);
			}
		}
		r = avcodec_receive_frame(cc, f);
		if (r == 0) {
			ret = take_frame(f, out);
			if (ret < 0) {
				img_free(out);
				set_err(err, errn, _("Not enough memory."), 0);
			}
			break;
		}
		if (eof) {   /* (nothing more will come) */
			set_err(err, errn, _("This picture couldn't be read."), r == AVERROR(EAGAIN) ? 0 : r);
			break;
		}
	}
done:
	av_frame_free(&f);
	av_packet_free(&pkt);
	avcodec_free_context(&cc);
	avformat_close_input(&fc);
	if (io) {
		av_freep(&io->buffer);
		avio_context_free(&io);
	}
	return ret;
}

int imgio_load(const char *path, Image *out, char *err, size_t errn)
{
	return load(path, NULL, 0, out, err, errn);
}

int imgio_load_mem(const void *data, size_t len, Image *out, char *err, size_t errn)
{
	return load(NULL, data, len, out, err, errn);
}

/* ---------- writing ---------- */

static const struct { const char *ext; enum AVCodecID id; enum AVPixelFormat fmt; } kinds[] = {
	{"png", AV_CODEC_ID_PNG, AV_PIX_FMT_RGB24},
	{"jpg", AV_CODEC_ID_MJPEG, AV_PIX_FMT_YUVJ444P},
	{"jpeg", AV_CODEC_ID_MJPEG, AV_PIX_FMT_YUVJ444P},
	{"jpe", AV_CODEC_ID_MJPEG, AV_PIX_FMT_YUVJ444P},
	{"bmp", AV_CODEC_ID_BMP, AV_PIX_FMT_BGR24},
	{"dib", AV_CODEC_ID_BMP, AV_PIX_FMT_BGR24},
	{"gif", AV_CODEC_ID_GIF, AV_PIX_FMT_BGR8},
	{"tif", AV_CODEC_ID_TIFF, AV_PIX_FMT_RGB24},
	{"tiff", AV_CODEC_ID_TIFF, AV_PIX_FMT_RGB24},
	{"webp", AV_CODEC_ID_WEBP, AV_PIX_FMT_YUV420P},
};

int imgio_kind(const char *path)
{
	const char *dot = strrchr(path, '.'), *slash = strrchr(path, '/');
	if (!dot || (slash && dot < slash))
		return -1;
	for (int i = 0; i < (int)(sizeof kinds / sizeof *kinds); i++)
		if (!strcasecmp(dot + 1, kinds[i].ext))
			return i;
	return -1;
}

/* the picture as one encoded packet of that kind */
static AVPacket *encode(const Image *im, int k, int quality, char *err, size_t errn)
{
	quiet();
	const AVCodec *codec = avcodec_find_encoder(kinds[k].id);
	if (!codec) {
		set_err(err, errn, _("This kind of picture can't be written here."), 0);
		return NULL;
	}
	AVCodecContext *cc = avcodec_alloc_context3(codec);
	AVFrame *f = av_frame_alloc();
	AVPacket *pkt = av_packet_alloc(), *res = NULL;
	struct SwsContext *sws = NULL;
	if (!cc || !f || !pkt)
		goto done;
	enum AVPixelFormat fmt = kinds[k].fmt;
	if (kinds[k].id == AV_CODEC_ID_MJPEG) {   /* (full-range 4:4:4 where the encoder takes it, else 4:2:0) */
		int ok = 0;
#if LIBAVCODEC_VERSION_INT >= AV_VERSION_INT(61, 13, 100)   /* (FFmpeg 7.1 on: the list is asked for) */
		const void *list = NULL;
		int nlist = 0;
		if (avcodec_get_supported_config(cc, codec, AV_CODEC_CONFIG_PIX_FORMAT, 0, &list, &nlist) >= 0 && list)
			for (int i = 0; i < nlist; i++)
				ok |= ((const enum AVPixelFormat *)list)[i] == fmt;
#else
		for (const enum AVPixelFormat *p = codec->pix_fmts; p && *p != AV_PIX_FMT_NONE; p++)
			ok |= *p == fmt;
#endif
		if (!ok)
			fmt = AV_PIX_FMT_YUVJ420P;
		cc->color_range = AVCOL_RANGE_JPEG;
		cc->flags |= AV_CODEC_FLAG_QSCALE;
		cc->global_quality = FF_QP2LAMBDA * (2 + (100 - quality) * 29 / 100);   /* (quality 100: qscale 2) */
	}
	if (kinds[k].id == AV_CODEC_ID_WEBP)
		av_opt_set_int(cc->priv_data, "quality", quality, 0);
	cc->width = im->w, cc->height = im->h;
	cc->pix_fmt = fmt;
	cc->time_base = (AVRational){1, 25};
	cc->strict_std_compliance = FF_COMPLIANCE_UNOFFICIAL;
	int r = avcodec_open2(cc, codec, NULL);
	if (r < 0) {
		set_err(err, errn, _("The picture couldn't be written"), r);
		goto done;
	}
	f->format = fmt, f->width = im->w, f->height = im->h;
	if (av_frame_get_buffer(f, 0) < 0)
		goto done;
	sws = sws_getContext(im->w, im->h, AV_PIX_FMT_BGRA, im->w, im->h, fmt,
	                     SWS_BICUBIC | SWS_ACCURATE_RND | SWS_FULL_CHR_H_INP |
	                         (fmt == AV_PIX_FMT_BGR8 ? SWS_ERROR_DIFFUSION : 0),
	                     NULL, NULL, NULL);
	if (!sws)
		goto done;
	const uint8_t *src[4] = {(const uint8_t *)im->px};
	int ls[4] = {im->w * 4};
	sws_scale(sws, src, ls, 0, im->h, f->data, f->linesize);
	if (avcodec_send_frame(cc, f) < 0 || avcodec_send_frame(cc, NULL) < 0)
		goto done;
	if ((r = avcodec_receive_packet(cc, pkt)) < 0) {
		set_err(err, errn, _("The picture couldn't be written"), r);
		goto done;
	}
	res = pkt;
	pkt = NULL;
done:
	if (!res && err && !*err)
		set_err(err, errn, _("Not enough memory."), 0);
	sws_freeContext(sws);
	av_packet_free(&pkt);
	av_frame_free(&f);
	avcodec_free_context(&cc);
	return res;
}

int imgio_save(const char *path, const Image *im, int quality, char *err, size_t errn)
{
	if (err && errn)
		*err = 0;
	int k = imgio_kind(path);
	if (k < 0) {
		set_err(err, errn, _("Pictures can be saved as PNG, JPEG, BMP, GIF, TIFF or WebP."), 0);
		return -1;
	}
	AVPacket *pkt = encode(im, k, quality, err, errn);
	if (!pkt)
		return -1;
	/* written beside the file, then renamed over it: a full disk never costs the picture that was there */
	char real[PATH_MAX], tmp[PATH_MAX + 32];
	const char *target = realpath(path, real) ? real : path;   /* (a link: what it points at) */
	snprintf(tmp, sizeof tmp, "%s.~%d", target, (int)getpid());
	struct stat st0;
	int had = stat(target, &st0) == 0;
	int ret = -1, e = 0;
	if (had && access(target, W_OK) != 0) {   /* (read only: not to be replaced by another either) */
		e = AVERROR(errno);
		set_err(err, errn, _("The file couldn't be written"), e);
		av_packet_free(&pkt);
		return -1;
	}
	if (kinds[k].id == AV_CODEC_ID_GIF || kinds[k].id == AV_CODEC_ID_WEBP) {   /* (their files have a container) */
		AVFormatContext *oc = NULL;
		if (avformat_alloc_output_context2(&oc, NULL, kinds[k].id == AV_CODEC_ID_GIF ? "gif" : "webp", NULL) >= 0) {
			AVStream *st = avformat_new_stream(oc, NULL);
			if (st) {
				st->codecpar->codec_type = AVMEDIA_TYPE_VIDEO;
				st->codecpar->codec_id = kinds[k].id;
				st->codecpar->width = im->w, st->codecpar->height = im->h;
				st->codecpar->format = kinds[k].fmt;
				st->time_base = (AVRational){1, 25};
				if ((e = avio_open(&oc->pb, tmp, AVIO_FLAG_WRITE)) >= 0) {
					if (kinds[k].id == AV_CODEC_ID_GIF)
						av_opt_set_int(oc->priv_data, "loop", -1, 0);   /* (a still GIF: not looping) */
					if (avformat_write_header(oc, NULL) >= 0) {
						pkt->stream_index = 0;
						pkt->pts = pkt->dts = 0;
						if (av_write_frame(oc, pkt) >= 0 && av_write_trailer(oc) >= 0)
							ret = 0;
					}
					avio_flush(oc->pb);
					if (oc->pb->error < 0)
						ret = -1, e = oc->pb->error;
					if (avio_closep(&oc->pb) < 0)
						ret = -1;
				}
			}
			avformat_free_context(oc);
		}
	} else {   /* (the packet is the whole file) */
		FILE *fp = fopen(tmp, "wb");
		if (fp) {
			ret = fwrite(pkt->data, 1, (size_t)pkt->size, fp) == (size_t)pkt->size ? 0 : -1;
			if (ret < 0)
				e = AVERROR(errno);
			if (fclose(fp) && !ret)
				ret = -1, e = AVERROR(errno);
		} else
			e = AVERROR(errno);
	}
	if (ret == 0 && had)
		chmod(tmp, st0.st_mode & 07777);   /* (the permissions it had) */
	if (ret == 0 && rename(tmp, target) != 0)
		ret = -1, e = AVERROR(errno);
	if (ret < 0) {
		unlink(tmp);
		if (err && !*err)
			set_err(err, errn, _("The file couldn't be written"), e < 0 ? e : AVERROR(EIO));
	}
	av_packet_free(&pkt);
	return ret;
}

int imgio_png(const Image *im, unsigned char **data, size_t *len)
{
	AVPacket *pkt = encode(im, 0, 100, NULL, 0);
	if (!pkt)
		return -1;
	*data = malloc((size_t)pkt->size);
	if (*data) {
		memcpy(*data, pkt->data, (size_t)pkt->size);
		*len = (size_t)pkt->size;
	}
	av_packet_free(&pkt);
	return *data ? 0 : -1;
}

/* ---------- stretching ---------- */

int imgio_scale(Image *dst, const Image *src, int w, int h, int smooth)
{
	if (img_alloc(dst, w, h))
		return -1;
	/* (smooth: bicubic, or area when shrinking a lot; else each pixel repeated, as Paint stretches) */
	int flags = !smooth ? SWS_POINT : (w < src->w / 2 || h < src->h / 2) ? SWS_AREA : SWS_BICUBIC;
	struct SwsContext *sws = sws_getContext(src->w, src->h, AV_PIX_FMT_BGRA, w, h, AV_PIX_FMT_BGRA,
	                                        flags | SWS_ACCURATE_RND | SWS_FULL_CHR_H_INT | SWS_FULL_CHR_H_INP, NULL,
	                                        NULL, NULL);
	if (!sws) {
		img_free(dst);
		return -1;
	}
	const uint8_t *s[4] = {(const uint8_t *)src->px};
	int sl[4] = {src->w * 4};
	uint8_t *d[4] = {(uint8_t *)dst->px};
	int dl[4] = {w * 4};
	sws_scale(sws, s, sl, 0, src->h, d, dl);
	sws_freeContext(sws);
	size_t i = 0, n = (size_t)w * (size_t)h;
	const __m128i opaque = _mm_set1_epi32((int)0xff000000u);
	for (; i + 4 <= n; i += 4)
		_mm_storeu_si128((__m128i *)(dst->px + i), _mm_or_si128(_mm_loadu_si128((const __m128i *)(dst->px + i)), opaque));
	for (; i < n; i++)   /* (opaque, as pictures are here) */
		dst->px[i] |= 0xff000000u;
	return 0;
}
