/* deskpad-media --thumbnail IN OUT SIZE: a picture's or a film's thumbnail, as the freedesktop.org thumbnail
 * spec has them (and its thumbnailers are called): at most SIZE on its longer side, a PNG with Thumb::URI and
 * Thumb::MTime. A film's frame from a tenth of the way in (past the titles), a song's cover, a picture as its
 * camera stood (EXIF). IN: a path or a file:// URI. */
#define _GNU_SOURCE
#include "media.h"

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libswscale/swscale.h>
#ifdef __SSE2__
#include <emmintrin.h>
#endif
#include <png.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

/* the demuxers a thumbnail is read with: films' and pictures' (no playlists, no concat lists, nothing that
   opens another file or an address) */
static const char demuxers[] =
    "matroska,mov,mp4,avi,flv,mpegts,mpeg,mpegvideo,asf,ogg,nut,rm,ivf,dv,mxf,wtv,obu,av1,h264,hevc,vvc,m4v,vc1,"
    "mjpeg,yuv4mpegpipe,image2,gif,apng,ico,jpegxl_anim,bmp_pipe,dds_pipe,dpx_pipe,exr_pipe,gif_pipe,hdr_pipe,"
    "j2k_pipe,jpeg_pipe,jpegls_pipe,jpegxl_pipe,pam_pipe,pbm_pipe,pcx_pipe,pfm_pipe,pgm_pipe,phm_pipe,photocd_pipe,"
    "png_pipe,ppm_pipe,psd_pipe,qoi_pipe,sgi_pipe,sunrast_pipe,svg_pipe,tiff_pipe,webp_pipe,xbm_pipe,xpm_pipe,"
    "xwd_pipe";

static int hexval(int c)
{
	return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

static void uri_to_path(const char *in, char *out, size_t n)
{
	if (strncmp(in, "file://", 7)) {
		snprintf(out, n, "%s", in);
		return;
	}
	const char *p = in + 7;
	if (*p != '/')   /* (file://host/path: the host's skipped) */
		p = strchr(p, '/') ? strchr(p, '/') : p;
	size_t k = 0;
	for (; *p && k + 1 < n; p++) {
		if (*p == '%' && hexval(p[1]) >= 0 && hexval(p[2]) >= 0) {
			out[k++] = (char)(hexval(p[1]) * 16 + hexval(p[2]));
			p += 2;
		} else
			out[k++] = *p;
	}
	out[k] = 0;
}

/* the URI the spec names the thumbnail by: file://, the path escaped as GLib does */
static void path_to_uri(const char *path, char *out, size_t n)
{
	size_t k = (size_t)snprintf(out, n, "file://");
	for (const unsigned char *p = (const unsigned char *)path; *p && k + 4 < n; p++)
		if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') ||
		    strchr("-_.!~*'()/&=:@+$,", *p))
			out[k++] = (char)*p;
		else
			k += (size_t)snprintf(out + k, n - k, "%%%02X", *p);
	out[k] = 0;
}

/* the first frame there is (after a seek, if one was asked for) */
static AVFrame *first_frame(AVFormatContext *fmt, int si, AVCodecContext *c)
{
	AVPacket *pkt = av_packet_alloc();
	AVFrame *f = av_frame_alloc();
	int got = 0, packets = 0;
	if (fmt->streams[si]->disposition & AV_DISPOSITION_ATTACHED_PIC) {
		got = avcodec_send_packet(c, &fmt->streams[si]->attached_pic) >= 0 && (avcodec_send_packet(c, NULL), 1) &&
		      avcodec_receive_frame(c, f) == 0;
	} else
		while (pkt && f && !got && packets++ < 2000 && av_read_frame(fmt, pkt) >= 0) {
			if (pkt->stream_index == si && avcodec_send_packet(c, pkt) >= 0)
				got = avcodec_receive_frame(c, f) == 0;
			av_packet_unref(pkt);
		}
	if (!got && f && avcodec_send_packet(c, NULL) >= 0)   /* (what's held back in the decoder) */
		got = avcodec_receive_frame(c, f) == 0;
	av_packet_free(&pkt);
	if (!got)
		av_frame_free(&f);
	return f;
}

/* RGBA (w x h) turned as EXIF says: a new buffer, its size in *ow, *oh */
static uint8_t *orient_px(const uint8_t *px, int w, int h, int o, int *ow, int *oh)
{
	int sw = o >= 5 ? h : w, sh = o >= 5 ? w : h;
	uint32_t *out = malloc((size_t)sw * (size_t)sh * 4);
	if (!out)
		return NULL;
	const uint32_t *src = (const uint32_t *)px;
	if (o == 2 || o == 3) {
		for (int v = 0; v < sh; v++) {
			const uint32_t *srow = src + (size_t)(o == 3 ? h - 1 - v : v) * (size_t)w;
			uint32_t *drow = out + (size_t)v * (size_t)sw;
			int u = 0;
#ifdef __SSE2__
			for (; u + 4 <= sw; u += 4) {
				__m128i p = _mm_loadu_si128((const __m128i *)(srow + w - 4 - u));
				_mm_storeu_si128((__m128i *)(drow + u), _mm_shuffle_epi32(p, _MM_SHUFFLE(0, 1, 2, 3)));
			}
#endif
			for (; u < sw; u++)
				drow[u] = srow[w - 1 - u];
		}
	} else if (o == 4) {
		for (int v = 0; v < sh; v++)
			memcpy(out + (size_t)v * (size_t)sw, src + (size_t)(h - 1 - v) * (size_t)w, (size_t)sw * 4);
	} else if (o == 6) {
		int y = 0;
#ifdef __SSE2__
		for (; y + 4 <= h; y += 4) {
			int x = 0;
			for (; x + 4 <= w; x += 4) {
				__m128i r0 = _mm_loadu_si128((const __m128i *)(src + (size_t)(y + 3) * (size_t)w + x));
				__m128i r1 = _mm_loadu_si128((const __m128i *)(src + (size_t)(y + 2) * (size_t)w + x));
				__m128i r2 = _mm_loadu_si128((const __m128i *)(src + (size_t)(y + 1) * (size_t)w + x));
				__m128i r3 = _mm_loadu_si128((const __m128i *)(src + (size_t)(y + 0) * (size_t)w + x));
				__m128i a0 = _mm_unpacklo_epi32(r0, r1), a1 = _mm_unpackhi_epi32(r0, r1);
				__m128i a2 = _mm_unpacklo_epi32(r2, r3), a3 = _mm_unpackhi_epi32(r2, r3);
				int dc = h - 4 - y;
				_mm_storeu_si128((__m128i *)(out + (size_t)(x + 0) * (size_t)sw + dc), _mm_unpacklo_epi64(a0, a2));
				_mm_storeu_si128((__m128i *)(out + (size_t)(x + 1) * (size_t)sw + dc), _mm_unpackhi_epi64(a0, a2));
				_mm_storeu_si128((__m128i *)(out + (size_t)(x + 2) * (size_t)sw + dc), _mm_unpacklo_epi64(a1, a3));
				_mm_storeu_si128((__m128i *)(out + (size_t)(x + 3) * (size_t)sw + dc), _mm_unpackhi_epi64(a1, a3));
			}
			for (int yy = y; yy < y + 4; yy++)
				for (int xx = x; xx < w; xx++)
					out[(size_t)xx * (size_t)sw + (size_t)(h - 1 - yy)] = src[(size_t)yy * (size_t)w + (size_t)xx];
		}
#endif
		for (; y < h; y++)
			for (int x = 0; x < w; x++)
				out[(size_t)x * (size_t)sw + (size_t)(h - 1 - y)] = src[(size_t)y * (size_t)w + (size_t)x];
	} else if (o == 8) {
		int y = 0;
#ifdef __SSE2__
		for (; y + 4 <= h; y += 4) {
			int x = 0;
			for (; x + 4 <= w; x += 4) {
				__m128i r0 = _mm_loadu_si128((const __m128i *)(src + (size_t)(y + 0) * (size_t)w + x));
				__m128i r1 = _mm_loadu_si128((const __m128i *)(src + (size_t)(y + 1) * (size_t)w + x));
				__m128i r2 = _mm_loadu_si128((const __m128i *)(src + (size_t)(y + 2) * (size_t)w + x));
				__m128i r3 = _mm_loadu_si128((const __m128i *)(src + (size_t)(y + 3) * (size_t)w + x));
				__m128i a0 = _mm_unpacklo_epi32(r0, r1), a1 = _mm_unpackhi_epi32(r0, r1);
				__m128i a2 = _mm_unpacklo_epi32(r2, r3), a3 = _mm_unpackhi_epi32(r2, r3);
				_mm_storeu_si128((__m128i *)(out + (size_t)(w - 1 - x) * (size_t)sw + y), _mm_unpacklo_epi64(a0, a2));
				_mm_storeu_si128((__m128i *)(out + (size_t)(w - 2 - x) * (size_t)sw + y), _mm_unpackhi_epi64(a0, a2));
				_mm_storeu_si128((__m128i *)(out + (size_t)(w - 3 - x) * (size_t)sw + y), _mm_unpacklo_epi64(a1, a3));
				_mm_storeu_si128((__m128i *)(out + (size_t)(w - 4 - x) * (size_t)sw + y), _mm_unpackhi_epi64(a1, a3));
			}
			for (int yy = y; yy < y + 4; yy++)
				for (int xx = x; xx < w; xx++)
					out[(size_t)(w - 1 - xx) * (size_t)sw + (size_t)yy] = src[(size_t)yy * (size_t)w + (size_t)xx];
		}
#endif
		for (; y < h; y++)
			for (int x = 0; x < w; x++)
				out[(size_t)(w - 1 - x) * (size_t)sw + (size_t)y] = src[(size_t)y * (size_t)w + (size_t)x];
	} else {
		for (int v = 0; v < sh; v++)
			for (int u = 0; u < sw; u++) {
				int s = o == 5 ? v : o == 7 ? w - 1 - v : u;
				int t = o == 5 ? u : o == 7 ? h - 1 - u : v;
				out[(size_t)v * (size_t)sw + (size_t)u] = src[(size_t)t * (size_t)w + (size_t)s];
			}
	}
	*ow = sw, *oh = sh;
	return (uint8_t *)out;
}

static int write_png(const char *out, const uint8_t *px, int w, int h, const char *uri, long long mtime)
{
	FILE *f = fopen(out, "wb");
	if (!f)
		return -1;
	png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
	png_infop info = png ? png_create_info_struct(png) : NULL;
	if (!info || setjmp(png_jmpbuf(png))) {
		png_destroy_write_struct(&png, &info);
		fclose(f);
		unlink(out);
		return -1;
	}
	png_init_io(png, f);
	png_set_IHDR(png, info, (png_uint_32)w, (png_uint_32)h, 8, PNG_COLOR_TYPE_RGBA, PNG_INTERLACE_NONE,
	             PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
	char mt[32];
	snprintf(mt, sizeof mt, "%lld", mtime);
	png_text text[3] = {{.compression = PNG_TEXT_COMPRESSION_NONE, .key = "Thumb::URI", .text = (char *)uri},
	                    {.compression = PNG_TEXT_COMPRESSION_NONE, .key = "Thumb::MTime", .text = mt},
	                    {.compression = PNG_TEXT_COMPRESSION_NONE, .key = "Software", .text = "Deskpad"}};
	png_set_text(png, info, text, 3);
	png_write_info(png, info);
	for (int y = 0; y < h; y++)
		png_write_row(png, px + (size_t)y * w * 4);
	png_write_end(png, info);
	png_destroy_write_struct(&png, &info);
	return fclose(f) == 0 ? 0 : -1;
}

int thumb_main(int argc, char **argv)
{
	if (argc < 3) {
		fprintf(stderr, "usage: deskpad-media --thumbnail IN OUT SIZE\n");
		return 2;
	}
	av_log_set_level(AV_LOG_QUIET);
	/* (a file only being looked at in a folder: a bomb gets 2 GB and 10 s of the processor, then it's stopped) */
	struct rlimit cpu = {10, 11};
	setrlimit(RLIMIT_CPU, &cpu);
#ifndef __SANITIZE_ADDRESS__   /* (AddressSanitizer's own shadow memory is far more than that) */
	struct rlimit mem = {2048UL << 20, 2048UL << 20};
	setrlimit(RLIMIT_AS, &mem);
#endif
	char path[4096], uri[12288];
	uri_to_path(argv[0], path, sizeof path);
	int size = argc > 2 ? atoi(argv[2]) : 128;
	size = size < 16 ? 16 : size > 1024 ? 1024 : size;
	struct stat st;
	if (stat(path, &st) != 0 || !S_ISREG(st.st_mode))
		return 1;
	path_to_uri(path, uri, sizeof uri);
	AVFormatContext *fmt = NULL;
	AVDictionary *opt = NULL;
	av_dict_set(&opt, "protocol_whitelist", "file", 0);
	av_dict_set(&opt, "format_whitelist", demuxers, 0);
	av_dict_set(&opt, "pattern_type", "none", 0);   /* (image2: this file, not a numbered run of others) */
	int bad = avformat_open_input(&fmt, path, NULL, &opt) < 0;
	av_dict_free(&opt);
	if (bad || avformat_find_stream_info(fmt, NULL) < 0) {
		avformat_close_input(&fmt);
		return 1;
	}
	int si = -1;
	for (unsigned i = 0; i < fmt->nb_streams; i++)   /* (a song's cover first) */
		if (fmt->streams[i]->disposition & AV_DISPOSITION_ATTACHED_PIC)
			si = (int)i;
	if (si < 0)
		si = av_find_best_stream(fmt, AVMEDIA_TYPE_VIDEO, -1, -1, NULL, 0);
	if (si < 0) {
		avformat_close_input(&fmt);
		return 1;
	}
	AVStream *s = fmt->streams[si];
	const AVCodec *codec = avcodec_find_decoder(s->codecpar->codec_id);
	AVCodecContext *c = codec ? avcodec_alloc_context3(codec) : NULL;
	if (c)
		c->thread_count = 2;   /* (one frame: each thread more is only more memory) */
	if (!c || avcodec_parameters_to_context(c, s->codecpar) < 0 || avcodec_open2(c, codec, NULL) < 0) {
		avcodec_free_context(&c);
		avformat_close_input(&fmt);
		return 1;
	}
	for (unsigned i = 0; i < fmt->nb_streams; i++)
		if ((int)i != si)
			fmt->streams[i]->discard = AVDISCARD_ALL;
	double dur = fmt->duration > 0 ? fmt->duration / (double)AV_TIME_BASE : 0;
	if (!(s->disposition & AV_DISPOSITION_ATTACHED_PIC) && dur > 4) {   /* (a film: a tenth of the way in) */
		int64_t ts = (int64_t)(dur * 0.1 * AV_TIME_BASE) + (fmt->start_time != AV_NOPTS_VALUE ? fmt->start_time : 0);
		if (avformat_seek_file(fmt, -1, INT64_MIN, ts, ts, 0) < 0)
			av_seek_frame(fmt, -1, ts, AVSEEK_FLAG_BACKWARD);
	}
	AVFrame *f = first_frame(fmt, si, c);
	int rc = 1;
	if (f && f->width > 0 && f->height > 0) {
		double aspect = (double)f->width / f->height;
		AVRational sar = av_guess_sample_aspect_ratio(fmt, s, f);
		if (sar.num > 0 && sar.den > 0)
			aspect *= av_q2d(sar);
		int o = media_orient(f, s);
		/* (scaled before turning: the turn swaps the sides) */
		int lw = o >= 5 ? f->height : (int)lround(f->height * aspect), lh = o >= 5 ? (int)lround(f->height * aspect) : f->height;
		double k = fmin(1.0, (double)size / (lw > lh ? lw : lh));
		int tw = (int)lround((o >= 5 ? lh : lw) * k), th = (int)lround((o >= 5 ? lw : lh) * k);
		tw = tw < 1 ? 1 : tw, th = th < 1 ? 1 : th;
		struct SwsContext *sws = sws_getContext(f->width, f->height, f->format, tw, th, AV_PIX_FMT_RGBA, SWS_AREA, NULL,
		                                        NULL, NULL);
		uint8_t *px = sws ? malloc((size_t)tw * th * 4) : NULL;
		if (px) {
			uint8_t *dst[4] = {px};
			int stride[4] = {tw * 4};
			sws_scale(sws, (const uint8_t *const *)f->data, f->linesize, 0, f->height, dst, stride);
			if (o == 1) {
				rc = write_png(argv[1], px, tw, th, uri, (long long)st.st_mtime) == 0 ? 0 : 1;
			} else {
				int ow, oh;
				uint8_t *up = orient_px(px, tw, th, o, &ow, &oh);
				if (up)
					rc = write_png(argv[1], up, ow, oh, uri, (long long)st.st_mtime) == 0 ? 0 : 1;
				free(up);
			}
			free(px);
		}
		sws_freeContext(sws);
	}
	av_frame_free(&f);
	avcodec_free_context(&c);
	avformat_close_input(&fmt);
	return rc;
}
