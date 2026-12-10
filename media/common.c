/* What Media Player and Picture Viewer share: a decoded frame put into a server pixmap (MIT-SHM straight from the
 * slot the decoder wrote, else XPutImage) and drawn from there scaled and turned by XRender; the wake-up pipe;
 * full screen; the time as text; the pointer hidden. */
#define _GNU_SOURCE
#include "media.h"

#include <X11/Xatom.h>
#include <X11/Xlib-xcb.h>
#include <X11/extensions/XShm.h>
#include <libavutil/frame.h>
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_drm.h>
#include <xcb/dri3.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/shm.h>
#include <unistd.h>

Display *dpy;
static int shm_event = -1;

/* a GC with no clip: the toolkit's own (draw_gc) is clipped to whatever widget it's drawing at the time */
GC plain_gc(void)
{
	static GC gc;
	if (!gc)
		gc = XCreateGC(dpy, DefaultRootWindow(dpy), 0, NULL);
	return gc;
}

void video_out_init(VideoOut *v, Media *m)
{
	memset(v, 0, sizeof *v);
	v->m = m;
	v->hw_held[0] = v->hw_held[1] = -1;
	const MediaInfo *in = media_info(m);
	v->w = in->w, v->h = in->h;
	if (v->w <= 0 || v->h <= 0)
		return;
	int scr = DefaultScreen(dpy);
	v->pm = XCreatePixmap(dpy, DefaultRootWindow(dpy), (unsigned)v->w, (unsigned)v->h, (unsigned)DefaultDepth(dpy, scr));
	XRenderPictFormat *f = XRenderFindVisualFormat(dpy, DefaultVisual(dpy, scr));
	v->pic = XRenderCreatePicture(dpy, v->pm, f, 0, NULL);
	XSetForeground(dpy, plain_gc(), BlackPixel(dpy, scr));
	XFillRectangle(dpy, v->pm, plain_gc(), 0, 0, (unsigned)v->w, (unsigned)v->h);
	/* (MIT-SHM: a local display, and the decoder's slots in shared memory) */
	int major, minor;
	Bool pixmaps;
	const char *name = DisplayString(dpy);
	int all_shm = 1;
	for (int i = 0; i < MEDIA_SLOTS; i++)
		if (media_slot(m, i)->shmid < 0)
			all_shm = 0;
	v->shm = XShmQueryVersion(dpy, &major, &minor, &pixmaps) && name && (name[0] == ':' || !strncmp(name, "unix:", 5)) &&
	         all_shm;
	if (v->shm) {
		shm_event = XShmGetEventBase(dpy) + ShmCompletion;
		v->segs = calloc(MEDIA_SLOTS, sizeof(XShmSegmentInfo));
		if (!v->segs)
			v->shm = 0;
	}
}

static void drop_imports(VideoOut *v)
{
	for (int i = 0; i < v->nimports; i++) {
		XRenderFreePicture(dpy, v->imports[i].pic);
		XFreePixmap(dpy, v->imports[i].pm);
	}
	v->nimports = 0;
	v->show = 0;
}

/* the VA surfaces held for the X server: given back (another way of showing frames takes over, or the end) */
static void release_hw(VideoOut *v)
{
	for (int k = 0; k < 2; k++)
		if (v->hw_held[k] >= 0) {
			media_release(v->m, v->hw_held[k]);
			v->hw_held[k] = -1;
		}
}

void video_out_free(VideoOut *v)
{
	if (v->m) {
		release_hw(v);
		for (int i = 0; i < MEDIA_SLOTS; i++)
			if (v->held[i]) {
				media_release(v->m, i);
				v->held[i] = 0;
			}
	}
	drop_imports(v);
	if (v->segs) {
		XShmSegmentInfo *segs = v->segs;
		XSync(dpy, False);   /* (the last puts done: their completions are moot now) */
		for (int i = 0; i < MEDIA_SLOTS; i++)
			if (v->seg_attached[i])
				XShmDetach(dpy, &segs[i]);
		XSync(dpy, False);
		free(v->segs);
	}
	if (v->pic)
		XRenderFreePicture(dpy, v->pic);
	if (v->pm)
		XFreePixmap(dpy, v->pm);
	memset(v, 0, sizeof *v);
}

static XImage *image_for(const MediaSlot *s, int shm, XShmSegmentInfo *seg)
{
	int scr = DefaultScreen(dpy);
	XImage *im = shm ? XShmCreateImage(dpy, DefaultVisual(dpy, scr), (unsigned)DefaultDepth(dpy, scr), ZPixmap, NULL, seg,
	                                   (unsigned)s->w, (unsigned)s->h)
	                 : XCreateImage(dpy, DefaultVisual(dpy, scr), (unsigned)DefaultDepth(dpy, scr), ZPixmap, 0, NULL,
	                                (unsigned)s->w, (unsigned)s->h, 32, s->w * 4);
	if (im) {
		im->data = (char *)s->px;
		im->byte_order = LSBFirst;   /* (BGRA in memory: what an X server on this machine reads as 0xRRGGBB) */
	}
	return im;
}

int video_out_put(VideoOut *v, int slot)
{
	const MediaSlot *s = media_slot(v->m, slot);
	if (!v->pm || !s || s->w != v->w || s->h != v->h) {
		media_release(v->m, slot);
		return -1;
	}
	release_hw(v);
	v->show = 0;   /* (the frame put here: v->pic) */
	if (v->shm) {
		XShmSegmentInfo *seg = &((XShmSegmentInfo *)v->segs)[slot];
		if (!v->seg_attached[slot]) {
			seg->shmid = s->shmid;
			seg->shmaddr = (char *)s->px;
			seg->readOnly = True;
			if (!XShmAttach(dpy, seg)) {
				v->shm = 0;
				return video_out_put(v, slot);
			}
			v->seg_attached[slot] = 1;
		}
		XImage *im = image_for(s, 1, seg);
		if (!im) {
			media_release(v->m, slot);
			return -1;
		}
		XShmPutImage(dpy, v->pm, plain_gc(), im, 0, 0, 0, 0, (unsigned)s->w, (unsigned)s->h, True);
		im->data = NULL;
		XDestroyImage(im);
		v->held[slot] = 1;   /* (until the server says it's read it: ShmCompletion) */
		v->pending++;
		XFlush(dpy);
		return 0;
	}
	XImage *im = image_for(s, 0, NULL);
	if (im) {
		XPutImage(dpy, v->pm, plain_gc(), im, 0, 0, 0, 0, (unsigned)s->w, (unsigned)s->h);
		im->data = NULL;
		XDestroyImage(im);
	}
	media_release(v->m, slot);   /* (XPutImage copied it) */
	return im ? 0 : -1;
}

int video_out_event(VideoOut *v, XEvent *e)
{
	if (!v->segs || e->type != shm_event)
		return 0;
	XShmCompletionEvent *c = (XShmCompletionEvent *)e;
	XShmSegmentInfo *segs = v->segs;
	for (int i = 0; i < MEDIA_SLOTS; i++)
		if (v->held[i] && v->seg_attached[i] && segs[i].shmseg == c->shmseg) {
			v->held[i] = 0;
			v->pending--;
			media_release(v->m, i);
			break;
		}
	return 1;
}

/* EXIF's orientations: where a point (u, v) of the picture as shown comes from in the picture as decoded (w x h):
   s = a u + b v + c w, t = d u + e v + f h */
static const signed char orients[9][6] = {
    {1, 0, 0, 0, 1, 0},   /* (unused) */
    {1, 0, 0, 0, 1, 0},   /* 1: as it is */
    {-1, 0, 1, 0, 1, 0},  /* 2: mirrored */
    {-1, 0, 1, 0, -1, 1}, /* 3: upside down */
    {1, 0, 0, 0, -1, 1},  /* 4: flipped */
    {0, 1, 0, 1, 0, 0},   /* 5: transposed */
    {0, 1, 0, -1, 0, 1},  /* 6: a quarter turn clockwise */
    {0, -1, 1, -1, 0, 1}, /* 7: transverse */
    {0, -1, 1, 1, 0, 0},  /* 8: a quarter turn anticlockwise */
};

void video_out_draw(VideoOut *v, Picture dst, const XRectangle *clip, int dx, int dy, int dw, int dh, int orient, int smooth)
{
	Picture pic = v->show ? v->show : v->pic;   /* (a VA surface's, or the frame put here) */
	int w = v->show ? v->show_w : v->w, h = v->show ? v->show_h : v->h;
	if (!pic || dw <= 0 || dh <= 0)
		return;
	if (orient < 1 || orient > 8)
		orient = 1;
	const signed char *o = orients[orient];
	int sw = orient >= 5 ? h : w, sh = orient >= 5 ? w : h;   /* (the picture as shown) */
	double kx = (double)sw / dw, ky = (double)sh / dh;
	XTransform t = {{{XDoubleToFixed(o[0] * kx), XDoubleToFixed(o[1] * ky), XDoubleToFixed(o[2] * w)},
	                 {XDoubleToFixed(o[3] * kx), XDoubleToFixed(o[4] * ky), XDoubleToFixed(o[5] * h)},
	                 {0, 0, XDoubleToFixed(1)}}};
	XRenderSetPictureTransform(dpy, pic, &t);
	XRenderSetPictureFilter(dpy, pic, smooth && (dw != sw || dh != sh || orient != 1) ? FilterBilinear : FilterNearest,
	                        NULL, 0);
	/* (only the part inside the clip: a rectangle starting off the drawable's edge isn't drawn right everywhere) */
	int x0 = dx > clip->x ? dx : clip->x, y0 = dy > clip->y ? dy : clip->y;
	int x1 = dx + dw < clip->x + clip->width ? dx + dw : clip->x + clip->width;
	int y1 = dy + dh < clip->y + clip->height ? dy + dh : clip->y + clip->height;
	if (x1 > x0 && y1 > y0)
		XRenderComposite(dpy, PictOpSrc, pic, None, dst, x0 - dx, y0 - dy, 0, 0, x0, y0, (unsigned)(x1 - x0),
		                 (unsigned)(y1 - y0));
}

int wake_pipe(int fds[2])
{
	return pipe2(fds, O_NONBLOCK | O_CLOEXEC);
}

void wake_drain(int fd)
{
	char buf[256];
	while (read(fd, buf, sizeof buf) > 0) {
	}
}

void set_fullscreen(UiWindow *uw, int on)
{
	Atom state = XInternAtom(dpy, "_NET_WM_STATE", False), full = XInternAtom(dpy, "_NET_WM_STATE_FULLSCREEN", False);
	XEvent e = {0};
	e.xclient.type = ClientMessage;
	e.xclient.window = uw->xwin;
	e.xclient.message_type = state;
	e.xclient.format = 32;
	e.xclient.data.l[0] = on ? 1 : 0;   /* (_NET_WM_STATE_ADD, _REMOVE) */
	e.xclient.data.l[1] = (long)full;
	e.xclient.data.l[3] = 1;
	XSendEvent(dpy, DefaultRootWindow(dpy), False, SubstructureRedirectMask | SubstructureNotifyMask, &e);
	XFlush(dpy);
}

void time_text(char *out, size_t n, double s)
{
	if (s < 0 || s != s)
		s = 0;
	long t = (long)s;
	if (t >= 3600)
		snprintf(out, n, "%ld:%02ld:%02ld", t / 3600, t / 60 % 60, t % 60);
	else
		snprintf(out, n, "%ld:%02ld", t / 60, t % 60);
}

void reset_idle(void)
{
	XResetScreenSaver(dpy);
}

void hide_pointer(Window w, int hide)
{
	static Cursor blank;
	if (hide && !blank) {
		char none[1] = {0};
		Pixmap p = XCreateBitmapFromData(dpy, w, none, 1, 1);
		XColor c = {0};
		blank = XCreatePixmapCursor(dpy, p, p, &c, &c, 0, 0);
		XFreePixmap(dpy, p);
	}
	if (hide)
		XDefineCursor(dpy, w, blank);
	else
		XUndefineCursor(dpy, w);
}

/* ---------- VA surfaces shown as they are: DRI3 makes a pixmap of the surface's own memory ---------- */

#define FOURCC(a, b, c, d) ((uint32_t)(a) | (uint32_t)(b) << 8 | (uint32_t)(c) << 16 | (uint32_t)(d) << 24)
#define MOD_LINEAR 0ULL
#define MOD_INVALID 0x00ffffffffffffffULL

int video_out_dri3(void)
{
	static int level = -1;
	if (level >= 0)
		return level;
	level = 0;
	xcb_connection_t *c = XGetXCBConnection(dpy);
	const xcb_query_extension_reply_t *ext = c ? xcb_get_extension_data(c, &xcb_dri3_id) : NULL;
	if (!ext || !ext->present)
		return 0;
	xcb_dri3_query_version_reply_t *r = xcb_dri3_query_version_reply(c, xcb_dri3_query_version(c, 1, 2), NULL);
	if (r) {
		level = r->major_version > 1 || r->minor_version >= 2 ? 2 : 1;
		free(r);
	}
	return level;
}

/* the surface's pixmap: made the first time it's seen (its memory exported by VA-API as a DMA-BUF, imported by
   the X server), the same one when the decoder's pool hands the surface out again */
static VideoImport *import(VideoOut *v, AVFrame *f)
{
	void *surface = f->data[3], *pool = f->hw_frames_ctx ? f->hw_frames_ctx->data : NULL;
	for (int i = 0; i < v->nimports; i++)
		if (v->imports[i].surface == surface && v->imports[i].pool == pool)
			return &v->imports[i];
	if (v->nimports == MAX_IMPORTS)   /* (a new pool: the old surfaces are gone) */
		drop_imports(v);
	int level = video_out_dri3();
	AVFrame *drm = av_frame_alloc();
	if (!drm || !level)
		goto fail;
	drm->format = AV_PIX_FMT_DRM_PRIME;
	if (av_hwframe_map(drm, f, AV_HWFRAME_MAP_READ) < 0)   /* (it waits for the surface to be finished) */
		goto fail;
	const AVDRMFrameDescriptor *d = (const AVDRMFrameDescriptor *)drm->data[0];
	if (d->nb_objects != 1 || d->nb_layers != 1 || d->layers[0].nb_planes != 1 ||
	    (d->layers[0].format != FOURCC('X', 'R', '2', '4') && d->layers[0].format != FOURCC('A', 'R', '2', '4')))
		goto fail;
	uint64_t mod = d->objects[0].format_modifier;
	uint32_t pitch = (uint32_t)d->layers[0].planes[0].pitch, offset = (uint32_t)d->layers[0].planes[0].offset;
	int plain = mod == MOD_INVALID || mod == MOD_LINEAR;
	if ((!plain || offset) && level < 2)   /* (DRI3 before 1.2: one buffer, no layout of its own, no offset) */
		goto fail;
	int fd = fcntl(d->objects[0].fd, F_DUPFD_CLOEXEC, 3);   /* (xcb sends it and closes it) */
	if (fd < 0)
		goto fail;
	xcb_connection_t *c = XGetXCBConnection(dpy);
	XFlush(dpy);   /* (Xlib's requests before xcb's, in order) */
	Pixmap pm = xcb_generate_id(c);
	xcb_void_cookie_t ck = level >= 2 ? xcb_dri3_pixmap_from_buffers_checked(
	                                        c, pm, DefaultRootWindow(dpy), 1, (uint16_t)f->width, (uint16_t)f->height,
	                                        pitch, offset, 0, 0, 0, 0, 0, 0, 24, 32, mod == MOD_INVALID ? MOD_INVALID : mod, &fd)
	                                  : xcb_dri3_pixmap_from_buffer_checked(c, pm, DefaultRootWindow(dpy),
	                                                                        (uint32_t)d->objects[0].size, (uint16_t)f->width,
	                                                                        (uint16_t)f->height, (uint16_t)pitch, 24, 32, fd);
	xcb_generic_error_t *err = xcb_request_check(c, ck);
	if (err) {
		free(err);
		goto fail;
	}
	av_frame_free(&drm);
	VideoImport *im = &v->imports[v->nimports++];
	im->pm = pm;
	im->pic = XRenderCreatePicture(dpy, pm, XRenderFindVisualFormat(dpy, DefaultVisual(dpy, DefaultScreen(dpy))), 0, NULL);
	im->surface = surface, im->pool = pool;
	im->w = f->width, im->h = f->height;
	return im;
fail:
	av_frame_free(&drm);
	return NULL;
}

int video_out_put_hw(VideoOut *v, int slot, AVFrame *f)
{
	VideoImport *im = f ? import(v, f) : NULL;
	if (!im) {
		media_release(v->m, slot);
		return -1;
	}
	/* (the one before last goes back to the decoder: the X server has drawn it by the time this one's drawn) */
	if (v->hw_held[1] >= 0)
		media_release(v->m, v->hw_held[1]);
	v->hw_held[1] = v->hw_held[0];
	v->hw_held[0] = slot;
	v->show = im->pic;
	v->show_w = im->w, v->show_h = im->h;
	return 0;
}
