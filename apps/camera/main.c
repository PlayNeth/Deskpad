/* deskpad-camera: Camera. What a webcam sees, in a window; Take Picture saves it as a JPEG in Pictures, Record
 * makes a video of it (with the microphone) in Videos. The camera is read through Video4Linux itself: the frames
 * come as Motion-JPEG (through libjpeg) or as plain YUYV, whichever the camera has at the size chosen, on a thread
 * of their own; the window shows the last one. A recording is FFmpeg's: the frames go to it down a pipe as they
 * come, and it encodes them (H.264 and AAC, in an MP4).
 *
 * DESKPAD_CAMERA_FAKE=1 stands a test pattern in for a camera (for looking at the window where there is none).
 */
#define _GNU_SOURCE
#include "config.h"
#include "draw.h"
#include "i18n.h"
#include "image.h"
#include "ui.h"
#include "sys.h"

#include <X11/keysym.h>
#include <dirent.h>
#ifdef __SSE2__
#include <emmintrin.h>
#endif
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/videodev2.h>
#include <poll.h>
#include <pthread.h>
#include <setjmp.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <jpeglib.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

enum { TOP = 40, BOTTOM = 66, PAD = 8, MAX_CAMS = 16, MAX_SIZES = 32, NBUF = 4 };

typedef struct { char dev[64], name[96]; } Camera;
typedef struct { int w, h; uint32_t fourcc; } Size;

static UiWindow *win;
static Widget *cam_c, *size_c, *mirror_k, *sound_k, *view, *photo_b, *record_b, *folder_b, *status_l;
static Camera cams[MAX_CAMS];
static int ncams;
static Size sizes[MAX_SIZES];
static int nsizes;
static int fake;

/* the camera's thread: it fills `frame`, and writes a byte down `wake` for each one */
static pthread_t thread;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static volatile int running, stop_asked;
static int cam_fd = -1, wake[2] = {-1, -1};
static Image frame;                /* the last frame (0xffRRGGBB), under `lock` */
static int cap_w, cap_h, mirrored;
static uint32_t cap_fourcc;
static volatile int cap_failed;    /* the camera stopped answering */
static struct { void *p; size_t len; } bufs[NBUF];
static int nbufs;

/* a recording: ffmpeg, the pipe the frames go down */
static pid_t rec_pid;
static volatile int rec_fd = -1, rec_ending;   /* (rec_ending: Stop's waiting for the frame that's going down it) */
static pthread_mutex_t rec_lock = PTHREAD_MUTEX_INITIALIZER;   /* (the pipe isn't shut while a frame is going down it) */
static char rec_path[PATH_MAX], last_saved[PATH_MAX], rec_log[PATH_MAX];
static time_t rec_began;

static void set_status(const char *t)
{
	if (strcmp(status_l->text, t)) {
		ui_set_text(status_l, t);
		ui_redraw(win);
	}
}

/* ----- the frames ----- */

static inline uint8_t clamp8(int v)
{
	return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
}

/* YUYV (two pixels in four bytes: their own brightnesses, one colour between them) to 0xffRRGGBB: BT.601, in
 * fixed point. Each value is shifted up seven bits and multiplied by its factor times 2^13, of which the high
 * sixteen bits are kept: the product with four bits after the point, every step within sixteen bits. `flip`: each
 * row written right to left. Eight pixels at a time with SSE2 where there is one (a 720p frame is a million of
 * them, thirty times a second); the rest of a row, and other processors, a pair at a time by the same arithmetic. */
enum { KY = 9535, KRV = 13074, KGU = 3211, KGV = 6660, KBU = 16523 };   /* 1.164, 1.596, 0.392, 0.813, 2.017 */

static inline int times(int v, int k)   /* (as _mm_mulhi_epi16 has it) */
{
	return (v * 128 * k) >> 16;
}

static void from_yuyv(const uint8_t *src, size_t len, uint32_t *dst, int w, int h, int flip)
{
	if (len < (size_t)w * (size_t)h * 2)
		return;
	for (int y = 0; y < h; y++) {
		const uint8_t *s = src + (size_t)y * (size_t)w * 2;
		uint32_t *d = dst + (size_t)y * (size_t)w;
		int x = 0;
#ifdef __SSE2__
		const __m128i low = _mm_set1_epi16(0x00ff), low32 = _mm_set1_epi32(0x0000ffff), c16 = _mm_set1_epi16(16),
		              c128 = _mm_set1_epi16(128), half = _mm_set1_epi16(8), opaque = _mm_set1_epi8((char)0xff);
		for (; x + 8 <= w; x += 8, s += 16) {
			__m128i v = _mm_loadu_si128((const __m128i *)s);
			__m128i yy = _mm_slli_epi16(_mm_sub_epi16(_mm_and_si128(v, low), c16), 7);
			__m128i uv = _mm_srli_epi16(v, 8);   /* u0 v0 u1 v1 ...: each given to both its pixels */
			__m128i u32 = _mm_and_si128(uv, low32), v32 = _mm_srli_epi32(uv, 16);
			__m128i u = _mm_slli_epi16(_mm_sub_epi16(_mm_or_si128(u32, _mm_slli_epi32(u32, 16)), c128), 7);
			__m128i vv = _mm_slli_epi16(_mm_sub_epi16(_mm_or_si128(v32, _mm_slli_epi32(v32, 16)), c128), 7);
			__m128i yk = _mm_add_epi16(_mm_mulhi_epi16(yy, _mm_set1_epi16(KY)), half);
			__m128i r = _mm_srai_epi16(_mm_add_epi16(yk, _mm_mulhi_epi16(vv, _mm_set1_epi16(KRV))), 4);
			__m128i g = _mm_srai_epi16(_mm_sub_epi16(yk, _mm_add_epi16(_mm_mulhi_epi16(u, _mm_set1_epi16(KGU)),
			                                                           _mm_mulhi_epi16(vv, _mm_set1_epi16(KGV)))), 4);
			__m128i bl = _mm_srai_epi16(_mm_add_epi16(yk, _mm_mulhi_epi16(u, _mm_set1_epi16(KBU))), 4);
			__m128i bg = _mm_unpacklo_epi8(_mm_packus_epi16(bl, bl), _mm_packus_epi16(g, g));
			__m128i ra = _mm_unpacklo_epi8(_mm_packus_epi16(r, r), opaque);
			__m128i p0 = _mm_unpacklo_epi16(bg, ra), p1 = _mm_unpackhi_epi16(bg, ra);
			if (flip) {
				_mm_storeu_si128((__m128i *)(d + w - 8 - x), _mm_shuffle_epi32(p1, 0x1b));
				_mm_storeu_si128((__m128i *)(d + w - 4 - x), _mm_shuffle_epi32(p0, 0x1b));
			} else {
				_mm_storeu_si128((__m128i *)(d + x), p0);
				_mm_storeu_si128((__m128i *)(d + x + 4), p1);
			}
		}
#endif
		for (; x + 1 < w; x += 2, s += 4) {
			int u = s[1] - 128, v = s[3] - 128;
			int r = times(v, KRV), g = -(times(u, KGU) + times(v, KGV)), b = times(u, KBU);
			int y0 = times(s[0] - 16, KY) + 8, y1 = times(s[2] - 16, KY) + 8;
			uint32_t p0 = 0xff000000u | (uint32_t)clamp8((y0 + r) >> 4) << 16 | (uint32_t)clamp8((y0 + g) >> 4) << 8 |
			              clamp8((y0 + b) >> 4);
			uint32_t p1 = 0xff000000u | (uint32_t)clamp8((y1 + r) >> 4) << 16 | (uint32_t)clamp8((y1 + g) >> 4) << 8 |
			              clamp8((y1 + b) >> 4);
			if (flip)
				d[w - 1 - x] = p0, d[w - 2 - x] = p1;
			else
				d[x] = p0, d[x + 1] = p1;
		}
	}
}

typedef struct { struct jpeg_error_mgr mgr; jmp_buf out; } JpegErr;

static void jpeg_gave_up(j_common_ptr c)
{
	longjmp(((JpegErr *)c->err)->out, 1);
}

static void jpeg_quiet(j_common_ptr c, int level)
{
	(void)c, (void)level;   /* (cameras' JPEGs are full of things it warns of) */
}

/* a JPEG frame; 0 when it was read. libjpeg-turbo writes the pixels as they're kept, straight into the frame; any
 * other libjpeg gives red, green and blue, put together here. */
static int from_jpeg(const uint8_t *src, size_t len, uint32_t *dst, int w, int h, int flip)
{
	struct jpeg_decompress_struct d;
	JpegErr err;
	uint8_t *volatile row = NULL;
	d.err = jpeg_std_error(&err.mgr);
	err.mgr.error_exit = jpeg_gave_up;
	err.mgr.emit_message = jpeg_quiet;
	if (setjmp(err.out)) {
		jpeg_destroy_decompress(&d);
		free(row);
		return -1;
	}
	jpeg_create_decompress(&d);
	jpeg_mem_src(&d, src, (unsigned long)len);
	jpeg_read_header(&d, TRUE);
#if defined(JCS_ALPHA_EXTENSIONS) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
	const int straight = 1;
	d.out_color_space = JCS_EXT_BGRA;
#else
	const int straight = 0;
	d.out_color_space = JCS_RGB;
#endif
	d.dct_method = JDCT_IFAST;
	jpeg_start_decompress(&d);
	if ((int)d.output_width != w || (int)d.output_height != h || d.output_components != (straight ? 4 : 3) ||
	    (!straight && !(row = malloc((size_t)w * 3)))) {
		jpeg_destroy_decompress(&d);
		return -1;
	}
	while (d.output_scanline < d.output_height) {
		uint32_t *o = dst + (size_t)d.output_scanline * (size_t)w;
		uint8_t *r = straight ? (uint8_t *)o : row;
		jpeg_read_scanlines(&d, &r, 1);
		if (straight && flip) {
			for (int a = 0, b = w - 1; a < b; a++, b--) {
				uint32_t t = o[a];
				o[a] = o[b], o[b] = t;
			}
		} else if (!straight)
			for (int x = 0; x < w; x++)
				o[flip ? w - 1 - x : x] = 0xff000000u | (uint32_t)row[x * 3] << 16 | (uint32_t)row[x * 3 + 1] << 8 | row[x * 3 + 2];
	}
	jpeg_finish_decompress(&d);
	jpeg_destroy_decompress(&d);
	free(row);
	return 0;
}

/* the frame is in: the window told, and the recording given it (all of it, or the recording is over) */
static void frame_ready(void)
{
	pthread_mutex_lock(&rec_lock);
	int fd = rec_fd;
	if (fd >= 0) {
		const char *p = (const char *)frame.px;
		size_t left = (size_t)frame.w * (size_t)frame.h * 4;
		int waits = 0;
		while (left) {
			ssize_t k = write(fd, p, left);
			if (k < 0 && errno == EINTR)
				continue;
			if (k < 0 && errno == EAGAIN && (!rec_ending || ++waits < 20)) {   /* (full: ffmpeg is behind, or stuck) */
				struct pollfd pf = {fd, POLLOUT, 0};
				poll(&pf, 1, 100);
				continue;
			}
			if (k <= 0)
				break;
			p += k, left -= (size_t)k;
		}
	}
	pthread_mutex_unlock(&rec_lock);
	char one = 1;
	if (write(wake[1], &one, 1) < 0) {
		/* (the pipe is full: the window has frames to show already) */
	}
}

static void *capture(void *arg)
{
	(void)arg;
	int bad = 0;
	for (unsigned n = 0; !stop_asked; n++) {
		if (fake) {   /* bars going by, thirty times a second */
			pthread_mutex_lock(&lock);
			for (int y = 0; y < frame.h; y++)
				for (int x = 0; x < frame.w; x++) {
					int bar = ((x + (int)n * 4) / 80) % 7 + 1, lit = y < frame.h * 3 / 4 ? 200 : 90;
					frame.px[y * frame.w + (mirrored ? frame.w - 1 - x : x)] =
					    0xff000000u | (uint32_t)(bar & 4 ? lit : 20) << 16 | (uint32_t)(bar & 2 ? lit : 20) << 8 | (bar & 1 ? lit : 20);
				}
			pthread_mutex_unlock(&lock);
			frame_ready();
			usleep(33000);
			continue;
		}
		struct pollfd pf = {cam_fd, POLLIN, 0};
		int r = poll(&pf, 1, 500);
		if (r < 0 && errno != EINTR)
			break;
		if (r <= 0) {
			if (r == 0 && ++bad > 6)   /* (three seconds with nothing: unplugged, or taken by another program) */
				break;
			continue;
		}
		if (pf.revents & (POLLERR | POLLHUP | POLLNVAL))
			break;
		struct v4l2_buffer b = {.type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .memory = V4L2_MEMORY_MMAP};
		if (ioctl(cam_fd, VIDIOC_DQBUF, &b) != 0) {
			if (errno == EAGAIN || errno == EINTR)
				continue;
			break;
		}
		int ok = -1;
		if (b.index < (unsigned)nbufs && b.bytesused <= bufs[b.index].len) {
			pthread_mutex_lock(&lock);
			if (cap_fourcc == V4L2_PIX_FMT_MJPEG)
				ok = from_jpeg(bufs[b.index].p, b.bytesused, frame.px, frame.w, frame.h, mirrored);
			else
				from_yuyv(bufs[b.index].p, b.bytesused, frame.px, frame.w, frame.h, mirrored), ok = 0;
			pthread_mutex_unlock(&lock);
		}
		ioctl(cam_fd, VIDIOC_QBUF, &b);
		if (ok == 0) {
			bad = 0;
			frame_ready();
		}
	}
	if (!stop_asked) {
		cap_failed = 1;
		char one = 1;
		if (write(wake[1], &one, 1) < 0) {
		}
	}
	return NULL;
}

/* ----- the camera ----- */

static int xioctl(int fd, unsigned long req, void *arg)
{
	int r;
	do
		r = ioctl(fd, req, arg);
	while (r < 0 && errno == EINTR);
	return r;
}

static void find_cameras(void)
{
	ncams = 0;
	if (fake) {
		snprintf(cams[0].dev, sizeof cams[0].dev, "fake");
		snprintf(cams[0].name, sizeof cams[0].name, "%s", _("Test Pattern"));
		ncams = 1;
		return;
	}
	for (int i = 0; i < 64 && ncams < MAX_CAMS; i++) {
		char dev[64];
		struct v4l2_capability cap;
		snprintf(dev, sizeof dev, "/dev/video%d", i);
		int fd = open(dev, O_RDWR | O_NONBLOCK | O_CLOEXEC);
		if (fd < 0)
			continue;
		/* (a camera has two or more of these: the one that gives pictures, not the one with its extra data) */
		if (xioctl(fd, VIDIOC_QUERYCAP, &cap) == 0 &&
		    ((cap.capabilities & V4L2_CAP_DEVICE_CAPS ? cap.device_caps : cap.capabilities) & V4L2_CAP_VIDEO_CAPTURE)) {
			struct v4l2_fmtdesc first = {.type = V4L2_BUF_TYPE_VIDEO_CAPTURE};
			if (xioctl(fd, VIDIOC_ENUM_FMT, &first) == 0) {
				snprintf(cams[ncams].dev, sizeof cams[0].dev, "%s", dev);
				snprintf(cams[ncams].name, sizeof cams[0].name, "%.90s", (const char *)cap.card);
				ncams++;
			}
		}
		close(fd);
	}
}

static int by_area(const void *a, const void *b)
{
	const Size *x = a, *y = b;
	return y->w * y->h - x->w * x->h;
}

/* the sizes a camera has, the largest first: each once, as Motion-JPEG where it has it so (cameras give their
 * large sizes fast only that way) */
static void find_sizes(const char *dev)
{
	nsizes = 0;
	if (fake) {
		sizes[nsizes++] = (Size){640, 480, 0};
		sizes[nsizes++] = (Size){320, 240, 0};
		return;
	}
	int fd = open(dev, O_RDWR | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0)
		return;
	static const uint32_t wanted[2] = {V4L2_PIX_FMT_MJPEG, V4L2_PIX_FMT_YUYV};
	for (int f = 0; f < 2; f++) {
		struct v4l2_frmsizeenum fs = {.pixel_format = wanted[f]};
		for (; xioctl(fd, VIDIOC_ENUM_FRAMESIZES, &fs) == 0 && nsizes < MAX_SIZES; fs.index++) {
			int w, h, known = 0;
			if (fs.type == V4L2_FRMSIZE_TYPE_DISCRETE)
				w = (int)fs.discrete.width, h = (int)fs.discrete.height;
			else {   /* (any size in a range: the usual one, and no more asked) */
				w = 640, h = 480;
				if (fs.index)
					break;
			}
			for (int k = 0; k < nsizes; k++)
				known |= sizes[k].w == w && sizes[k].h == h;
			if (!known && w >= 160 && h >= 120 && w <= 4096 && h <= 4096)
				sizes[nsizes++] = (Size){w, h, wanted[f]};
		}
	}
	close(fd);
	qsort(sizes, (size_t)nsizes, sizeof *sizes, by_area);
}

static void stop_camera(void)
{
	if (running) {
		stop_asked = 1;
		pthread_join(thread, NULL);
		running = 0;
	}
	if (cam_fd >= 0) {
		enum v4l2_buf_type t = V4L2_BUF_TYPE_VIDEO_CAPTURE;
		xioctl(cam_fd, VIDIOC_STREAMOFF, &t);
		for (int i = 0; i < nbufs; i++)
			munmap(bufs[i].p, bufs[i].len);
		nbufs = 0;
		close(cam_fd);
		cam_fd = -1;
	}
	stop_asked = 0;
}

/* the camera chosen begun at the size chosen; 0 with the reason shown when it couldn't be */
static int start_camera(void)
{
	stop_camera();
	cap_failed = 0;
	if (cam_c->value < 0 || cam_c->value >= ncams || size_c->value < 0 || size_c->value >= nsizes) {
		set_status(_("No camera was found."));
		return 0;
	}
	const Camera *c = &cams[cam_c->value];
	Size sz = sizes[size_c->value];
	if (!fake) {
		cam_fd = open(c->dev, O_RDWR | O_NONBLOCK | O_CLOEXEC);
		struct v4l2_format fmt = {.type = V4L2_BUF_TYPE_VIDEO_CAPTURE};
		fmt.fmt.pix.width = (unsigned)sz.w, fmt.fmt.pix.height = (unsigned)sz.h;
		fmt.fmt.pix.pixelformat = sz.fourcc, fmt.fmt.pix.field = V4L2_FIELD_ANY;
		struct v4l2_requestbuffers rb = {.count = NBUF, .type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .memory = V4L2_MEMORY_MMAP};
		/* (a format that isn't one of ours given back, or no buffers: said as "not supported") */
		if (cam_fd < 0 || xioctl(cam_fd, VIDIOC_S_FMT, &fmt) != 0 ||
		    (fmt.fmt.pix.pixelformat != V4L2_PIX_FMT_MJPEG && fmt.fmt.pix.pixelformat != V4L2_PIX_FMT_YUYV &&
		     (errno = ENOTSUP)) ||
		    xioctl(cam_fd, VIDIOC_REQBUFS, &rb) != 0 || (rb.count < 1 && (errno = ENOTSUP))) {
			char t[256];
			snprintf(t, sizeof t, errno == EBUSY ? _("The camera is in use by another program.")
			                                     : _("The camera couldn't be started: %s"), strerror(errno));
			stop_camera();
			set_status(t);
			return 0;
		}
		sz.w = (int)fmt.fmt.pix.width, sz.h = (int)fmt.fmt.pix.height, sz.fourcc = fmt.fmt.pix.pixelformat;
		struct v4l2_streamparm sp = {.type = V4L2_BUF_TYPE_VIDEO_CAPTURE};   /* (thirty a second, where it can) */
		sp.parm.capture.timeperframe.numerator = 1, sp.parm.capture.timeperframe.denominator = 30;
		xioctl(cam_fd, VIDIOC_S_PARM, &sp);
		for (unsigned i = 0; i < rb.count && i < NBUF; i++) {
			struct v4l2_buffer b = {.type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .memory = V4L2_MEMORY_MMAP, .index = i};
			if (xioctl(cam_fd, VIDIOC_QUERYBUF, &b) != 0)
				break;
			void *p = mmap(NULL, b.length, PROT_READ | PROT_WRITE, MAP_SHARED, cam_fd, b.m.offset);
			if (p == MAP_FAILED)
				break;
			bufs[nbufs].p = p, bufs[nbufs++].len = b.length;
			xioctl(cam_fd, VIDIOC_QBUF, &b);
		}
		enum v4l2_buf_type t = V4L2_BUF_TYPE_VIDEO_CAPTURE;
		if (!nbufs || xioctl(cam_fd, VIDIOC_STREAMON, &t) != 0) {
			stop_camera();
			set_status(_("The camera couldn't be started."));
			return 0;
		}
	}
	pthread_mutex_lock(&lock);
	free(frame.px);
	frame.w = sz.w, frame.h = sz.h;
	frame.px = calloc((size_t)sz.w * (size_t)sz.h, sizeof *frame.px);
	pthread_mutex_unlock(&lock);
	if (!frame.px) {
		stop_camera();
		return 0;
	}
	cap_w = sz.w, cap_h = sz.h, cap_fourcc = sz.fourcc;
	mirrored = mirror_k->value;
	if (pthread_create(&thread, NULL, capture, NULL) != 0) {
		stop_camera();
		set_status(_("The camera couldn't be started."));
		return 0;
	}
	running = 1;
	set_status(_("Ready."));
	return 1;
}

/* ----- pictures and recordings ----- */

static void stamped(char *out, size_t n, const char *key, const char *fallback, const char *what, const char *ext)
{
	char dir[PATH_MAX - 128], stamp[64];
	time_t now = time(NULL);
	struct tm tm;
	if (!config_user_dir(key, fallback, dir, sizeof dir))
		snprintf(dir, sizeof dir, "%s", getenv("HOME") ? getenv("HOME") : "/tmp");
	mkdir(dir, 0755);
	localtime_r(&now, &tm);
	strftime(stamp, sizeof stamp, "%Y-%m-%d %H-%M-%S", &tm);
	snprintf(out, n, "%s/%s %s.%s", dir, what, stamp, ext);
	for (int k = 2; k < 100 && access(out, F_OK) == 0; k++)   /* (another of the same second) */
		snprintf(out, n, "%s/%s %s (%d).%s", dir, what, stamp, k, ext);
}

static void take_picture(Widget *w)
{
	(void)w;
	if (!running)
		return;
	char path[PATH_MAX], t[PATH_MAX + 64];
	stamped(path, sizeof path, "PICTURES", "Pictures", _("Photo"), "jpg");
	/* (a copy, so the camera isn't kept waiting while the file is written) */
	pthread_mutex_lock(&lock);
	int pw = frame.w, ph = frame.h;
	uint32_t *px = malloc((size_t)pw * (size_t)ph * sizeof *px);
	if (px)
		memcpy(px, frame.px, (size_t)pw * (size_t)ph * sizeof *px);
	pthread_mutex_unlock(&lock);
	FILE *f = px ? fopen(path, "wb") : NULL;
	uint8_t *row = px ? malloc((size_t)pw * 3) : NULL;
	int ok = 0;
	if (f && row) {
		struct jpeg_compress_struct c;
		JpegErr err;
		c.err = jpeg_std_error(&err.mgr);
		err.mgr.error_exit = jpeg_gave_up;
		if (!setjmp(err.out)) {
			jpeg_create_compress(&c);
			jpeg_stdio_dest(&c, f);
			c.image_width = (unsigned)pw, c.image_height = (unsigned)ph, c.input_components = 3, c.in_color_space = JCS_RGB;
			jpeg_set_defaults(&c);
			jpeg_set_quality(&c, 92, TRUE);
			jpeg_start_compress(&c, TRUE);
			for (int y = 0; y < ph; y++) {
				for (int x = 0; x < pw; x++) {
					uint32_t p = px[(size_t)y * (size_t)pw + (size_t)x];
					row[x * 3] = (uint8_t)(p >> 16), row[x * 3 + 1] = (uint8_t)(p >> 8), row[x * 3 + 2] = (uint8_t)p;
				}
				uint8_t *r = row;
				jpeg_write_scanlines(&c, &r, 1);
			}
			jpeg_finish_compress(&c);
			ok = 1;
		}
		jpeg_destroy_compress(&c);
	}
	if (f && fclose(f) != 0)
		ok = 0;
	free(row), free(px);
	if (ok) {
		const char *name = strrchr(path, '/');
		snprintf(last_saved, sizeof last_saved, "%s", path);
		snprintf(t, sizeof t, _("Saved %s."), name ? name + 1 : path);
		folder_b->disabled = 0;
	} else {
		unlink(path);
		snprintf(t, sizeof t, "%s", _("The picture couldn't be saved."));
	}
	set_status(t);
}

static void rec_tick(void *arg);

/* the recording didn't come to anything: said, with what FFmpeg had to say of it */
static void recording_failed(void)
{
	char said[400] = "", t[700];
	FILE *f = fopen(rec_log, "r");
	if (f) {
		size_t n = fread(said, 1, sizeof said - 1, f);
		said[n] = 0;
		fclose(f);
	}
	unlink(rec_log);
	unlink(rec_path);
	while (*said && (said[strlen(said) - 1] == '\n' || said[strlen(said) - 1] == ' '))
		said[strlen(said) - 1] = 0;
	set_status(_("The recording couldn't be made."));
	snprintf(t, sizeof t, "%s\n\n%s", _("The recording couldn't be made."),
	         *said ? said : _("FFmpeg, which makes the video, couldn't be run. Install the ffmpeg package."));
	ui_message(_("Camera"), t);
}

static void stop_recording(void)
{
	if (rec_pid <= 0)
		return;
	int status = 0;
	rec_ending = 1;
	pthread_mutex_lock(&rec_lock);
	int fd = rec_fd;
	rec_fd = -1;
	pthread_mutex_unlock(&rec_lock);
	close(fd);   /* ffmpeg finishes the file when its input ends */
	for (int i = 0; i < 100 && waitpid(rec_pid, &status, WNOHANG) == 0; i++)
		usleep(50000);
	if (waitpid(rec_pid, &status, WNOHANG) == 0) {
		kill(rec_pid, SIGKILL);
		waitpid(rec_pid, &status, 0);
	}
	rec_pid = 0;
	ui_timer_cancel(rec_tick, NULL);
	struct stat st;
	char t[PATH_MAX + 64];
	ui_set_text(record_b, _("Record"));
	cam_c->disabled = size_c->disabled = mirror_k->disabled = sound_k->disabled = 0;
	if (WIFEXITED(status) && WEXITSTATUS(status) == 0 && stat(rec_path, &st) == 0 && st.st_size > 0) {
		const char *name = strrchr(rec_path, '/');
		snprintf(last_saved, sizeof last_saved, "%s", rec_path);
		snprintf(t, sizeof t, _("Saved %s."), name ? name + 1 : rec_path);
		folder_b->disabled = 0;
		unlink(rec_log);
		set_status(t);
	} else
		recording_failed();
	ui_redraw(win);
}

static void rec_tick(void *arg)
{
	(void)arg;
	if (rec_pid <= 0)
		return;
	if (waitpid(rec_pid, NULL, WNOHANG) == rec_pid) {   /* (it gave up by itself: no encoder, no room) */
		pthread_mutex_lock(&rec_lock);
		int fd = rec_fd;
		rec_fd = -1;
		pthread_mutex_unlock(&rec_lock);
		close(fd);
		rec_pid = 0;
		ui_set_text(record_b, _("Record"));
		cam_c->disabled = size_c->disabled = mirror_k->disabled = sound_k->disabled = 0;
		recording_failed();
		ui_redraw(win);
		return;
	}
	long s = (long)(time(NULL) - rec_began);
	char t[96];
	snprintf(t, sizeof t, _("Recording %ld:%02ld:%02ld"), s / 3600, s / 60 % 60, s % 60);
	set_status(t);
	ui_timer(500, rec_tick, NULL);
}

static void record_clicked(Widget *w)
{
	(void)w;
	if (rec_pid > 0) {
		stop_recording();
		return;
	}
	if (!running)
		return;
	int p[2];
	stamped(rec_path, sizeof rec_path, "VIDEOS", "Videos", _("Video"), "mp4");
	const char *run = getenv("XDG_RUNTIME_DIR");
	snprintf(rec_log, sizeof rec_log, "%s/deskpad-camera-%d.log", run && *run ? run : "/tmp", (int)getpid());
	/* the command, made before the child is (which, the camera's thread being about, does nothing but run it).
	   The frames are stamped as they arrive: a camera in dim light slows down, and the sound mustn't run ahead of
	   it. */
	char crop[64], full[32];
	const char *argv[40];
	int n = 0;
	snprintf(crop, sizeof crop, "crop=%d:%d:0:0,format=yuv420p", cap_w & ~1, cap_h & ~1);
	snprintf(full, sizeof full, "%dx%d", cap_w, cap_h);
	argv[n++] = "ffmpeg", argv[n++] = "-hide_banner", argv[n++] = "-loglevel", argv[n++] = "error", argv[n++] = "-y";
	argv[n++] = "-f", argv[n++] = "rawvideo", argv[n++] = "-pixel_format", argv[n++] = "bgra";
	argv[n++] = "-video_size", argv[n++] = full, argv[n++] = "-use_wallclock_as_timestamps", argv[n++] = "1";
	argv[n++] = "-i", argv[n++] = "pipe:0";
	if (sound_k->value)
		argv[n++] = "-f", argv[n++] = "pulse", argv[n++] = "-fragment_size", argv[n++] = "1920", argv[n++] = "-i",
		argv[n++] = "default";
	argv[n++] = "-vf", argv[n++] = crop, argv[n++] = "-c:v", argv[n++] = "libx264", argv[n++] = "-preset";
	argv[n++] = "veryfast", argv[n++] = "-crf", argv[n++] = "22", argv[n++] = "-fps_mode", argv[n++] = "cfr";
	argv[n++] = "-r", argv[n++] = "30";
	if (sound_k->value)
		argv[n++] = "-c:a", argv[n++] = "aac", argv[n++] = "-b:a", argv[n++] = "160k", argv[n++] = "-shortest";
	argv[n++] = rec_path, argv[n] = NULL;
	if (pipe2(p, O_CLOEXEC) != 0)
		return;
	rec_pid = fork();
	if (rec_pid == 0) {
		dup2(p[0], 0);
		int null = open("/dev/null", O_WRONLY), said = open(rec_log, O_WRONLY | O_CREAT | O_TRUNC, 0600);
		if (null >= 0)
			dup2(null, 1), close(null);
		if (said >= 0)   /* (what it says when it can't: shown) */
			dup2(said, 2), close(said);
		execvp("ffmpeg", (char *const *)argv);
		_exit(127);
	}
	close(p[0]);
	if (rec_pid < 0) {
		close(p[1]);
		rec_pid = 0;
		return;
	}
	rec_began = time(NULL);
	rec_ending = 0;
	fcntl(p[1], F_SETFL, O_NONBLOCK);
	pthread_mutex_lock(&rec_lock);
	rec_fd = p[1];
	pthread_mutex_unlock(&rec_lock);
	ui_set_text(record_b, _("Stop"));
	cam_c->disabled = size_c->disabled = mirror_k->disabled = sound_k->disabled = 1;
	rec_tick(NULL);
	ui_redraw(win);
}

static void show_folder(Widget *w)
{
	(void)w;
	if (!*last_saved)
		return;
	sys_spawn((char *const[]){"deskpad-explorer", last_saved, NULL});
}

/* ----- the window ----- */

static void view_draw(Widget *w, Surface *s)
{
	fill(s->pm, w->x, w->y, w->w, w->h, (RGB){0, 0, 0});
	pthread_mutex_lock(&lock);
	if (running && frame.px)
		image_draw(ui_display(), s->pm, &frame, FIT_FIT, w->x, w->y, w->w, w->h);
	pthread_mutex_unlock(&lock);
}

static void on_frame(void *arg)
{
	(void)arg;
	char junk[64];
	if (read(wake[0], junk, sizeof junk) < 0) {
	}
	if (cap_failed) {
		cap_failed = 0;
		if (rec_pid > 0)
			stop_recording();
		stop_camera();
		set_status(_("The camera stopped answering. It may have been unplugged."));
		photo_b->disabled = record_b->disabled = 1;
		ui_redraw(win);
		return;
	}
	ui_damage(view);
}

static void fill_sizes(void)
{
	const char *items[MAX_SIZES] = {0};
	static char text[MAX_SIZES][32];
	int pick = 0;
	if (cam_c->value >= 0 && cam_c->value < ncams)
		find_sizes(cams[cam_c->value].dev);
	else
		nsizes = 0;
	for (int i = 0; i < nsizes; i++) {
		snprintf(text[i], sizeof text[i], "%d x %d", sizes[i].w, sizes[i].h);
		items[i] = text[i];
	}
	for (pick = 0; pick < nsizes - 1 && (sizes[pick].w > 1280 || sizes[pick].h > 720); pick++)
		;   /* (the largest that's no more than 720p: the larger ones are slow on most cameras) */
	ui_set_items(size_c, items, nsizes);
	size_c->value = nsizes ? pick : -1;
}

static void restart(Widget *w)
{
	(void)w;
	int ok = start_camera();
	photo_b->disabled = record_b->disabled = !ok;
	ui_redraw(win);
}

static void camera_chosen(Widget *w)
{
	fill_sizes();
	restart(w);
}

static void look_again(void)
{
	const char *items[MAX_CAMS];
	stop_camera();
	find_cameras();
	for (int i = 0; i < ncams; i++)
		items[i] = cams[i].name;
	ui_set_items(cam_c, items, ncams);
	cam_c->value = ncams ? 0 : -1;
	camera_chosen(NULL);
}

static void layout(UiWindow *uw)
{
	view->x = PAD, view->y = TOP, view->w = uw->w - 2 * PAD, view->h = uw->h - TOP - BOTTOM;
	int by = uw->h - BOTTOM + 8;
	photo_b->y = record_b->y = folder_b->y = by;
	folder_b->x = uw->w - PAD - folder_b->w;
	status_l->y = by + 32, status_l->w = uw->w - 2 * PAD;
	mirror_k->x = uw->w - PAD - mirror_k->w;
	sound_k->x = mirror_k->x - sound_k->w - 8;
}

static int key(UiWindow *uw, KeySym sym, unsigned state)
{
	(void)uw, (void)state;
	if (sym == XK_F5 && rec_pid <= 0) {
		look_again();
		return 1;
	}
	int own = win->focus && win->focus->type == UI_CHECK;   /* (Space is what ticks it) */
	if (sym == XK_space && !own && !photo_b->disabled) {
		take_picture(NULL);
		return 1;
	}
	return 0;
}

static void closing(UiWindow *uw)
{
	stop_recording();
	stop_camera();
	Config *c;
	char path[1024];
	config_path(path, sizeof path, "deskpad.conf");
	c = config_load(path);
	config_set_bool(c, "camera", "mirror", mirror_k->value);
	config_set_bool(c, "camera", "sound", sound_k->value);
	config_save(c, path);
	config_free(c);
	ui_close(uw);
}

int main(void)
{
	signal(SIGPIPE, SIG_IGN);
	fake = getenv("DESKPAD_CAMERA_FAKE") != NULL;
	ui_set_class("deskpad-camera");
	setenv("DESKPAD_UNSCALED", "1", 0);   /* (its pictures are the screen's pixels: not scaled, yet) */
	if (ui_init()) {
		fprintf(stderr, "deskpad-camera: can't open the display\n");
		return 1;
	}
	if (pipe2(wake, O_CLOEXEC | O_NONBLOCK) != 0)
		return 1;
	win = ui_window(_("Camera"), 680, 600, 0);
	if (!win)
		return 1;
	ui_window_icon_named(win, "deskpad-camera");
	ui_main_window(win);
	win->on_resize = layout;
	win->on_key = key;
	win->on_close = closing;
	char path[1024];
	config_path(path, sizeof path, "deskpad.conf");
	Config *c = config_load(path);
	int clw = ui_text_w(_("Camera:"), 0) + 4;   /* (the boxes after the label, however long) */
	clw = clw < 60 ? 60 : clw;
	ui_add(win, UI_LABEL, PAD, 13, clw, 16, _("Camera:"));
	cam_c = ui_add(win, UI_COMBO, PAD + clw + 2, 10, 200, 21, "");
	cam_c->on_change = camera_chosen;
	size_c = ui_add(win, UI_COMBO, PAD + clw + 210, 10, 110, 21, "");
	size_c->on_change = restart;
	sound_k = ui_add(win, UI_CHECK, 0, 12, ui_text_w(_("Record sound"), 0) + 22, 18, _("Record sound"));
	sound_k->value = config_bool(c, "camera", "sound", 1);
	mirror_k = ui_add(win, UI_CHECK, 0, 12, ui_text_w(_("Mirror"), 0) + 22, 18, _("Mirror"));
	mirror_k->value = config_bool(c, "camera", "mirror", 0);
	mirror_k->on_change = restart;
	config_free(c);
	view = ui_add(win, UI_CUSTOM, 0, 0, 10, 10, "");
	view->draw = view_draw;
	view->keep_ltr = 1;   /* (what the camera sees, the right way round, in a window laid out right to left) */
	photo_b = ui_add(win, UI_BUTTON, PAD, 0, 110, 23, _("Take Picture"));
	photo_b->on_change = take_picture;
	photo_b->is_default = 1;
	record_b = ui_add(win, UI_BUTTON, PAD + 116, 0, 90, 23, _("Record"));
	record_b->on_change = record_clicked;
	folder_b = ui_add(win, UI_BUTTON, 0, 0, 130, 23, _("Show in Folder"));
	folder_b->on_change = show_folder;
	folder_b->disabled = 1;
	status_l = ui_add(win, UI_LABEL, PAD, 0, 10, 16, "");
	layout(win);
	ui_watch(wake[0], on_frame, NULL);
	look_again();
	ui_show(win);
	ui_run();
	stop_recording();
	stop_camera();
	return 0;
}
