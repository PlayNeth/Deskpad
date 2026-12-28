/* What the Preview Pane shows of a file, read where it can't hold the window up: a thread takes the last file asked
 * about (those before it that weren't begun are never read, and one that was is given up), and pictures, films, sounds
 * and documents are decoded by other processes again, as the thumbnails are (common/thumbs.c: the same cache, its bigger
 * sizes). A file whose disk doesn't answer keeps its thread, and another one takes the next. */
#define _GNU_SOURCE
#include "peek.h"
#include "image.h"
#include "textenc.h"
#include "util.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <stdatomic.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define MOST_TEXT (48 << 10)   /* (of a text: its first bytes) */
#define MOST_THREADS 4         /* (as many can wait for disks that don't answer) */
#define TAB 4

extern char **environ;

typedef struct {
	char path[PATH_MAX], type[128];
	int kind, w, h, gen;
} Ask;

typedef struct Got { Peek p; int gen; struct Got *next; } Got;

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t more = PTHREAD_COND_INITIALIZER;
static Ask *wanted;                /* (the one not begun yet) */
static Got *done;
static int nthreads, nidle, wake_fd[2] = {-1, -1};
static atomic_int gen;             /* (the last one's number) */
static void (*tell)(Peek *p);

void peek_free(Peek *p)
{
	free(p->pic.px), free(p->text);
	*p = (Peek){0};
}

static int unwanted(void *arg) { return ((const Ask *)arg)->gen != atomic_load(&gen); }

/* ---------- on the threads ---------- */

/* a picture as big as there's room for: from the cache, in the smallest of its sizes that will do */
static int read_picture(Ask *a, const char *maker, long long mtime, Thumb *t)
{
	int need = imax(a->w, imin(a->h, a->w * 3 / 2));
	for (int size = need <= 256 ? 256 : need <= 512 ? 512 : 1024;; size *= 2) {
		if (!thumbs_read(a->path, mtime, size, maker, unwanted, a, t))
			return 0;
		double k = t->full_w ? fmin(1, fmin((double)a->w / t->full_w, (double)a->h / t->full_h)) : 0;
		if (size >= 1024 || imax(t->full_w, t->full_h) * k <= imax(t->w, t->h) + 1)
			break;
		free(t->px);   /* (a tall one, in a tall pane: the next size up) */
	}
	if (!t->full_w && a->kind == K_IMAGE && !maker && image_size(a->path, &t->full_w, &t->full_h) == 0 &&
	    (t->full_w > t->full_h) != (t->w > t->h)) {   /* (another program's thumbnail, that doesn't say; a photo held upright) */
		int w = t->full_w;
		t->full_w = t->full_h, t->full_h = w;
	}
	for (size_t i = 0; i < (size_t)t->w * (size_t)t->h; i++) {
		uint32_t p = t->px[i], al = p >> 24;
		if (al < 255)
			t->px[i] = al << 24 | (p >> 16 & 255) * al / 255 << 16 | (p >> 8 & 255) * al / 255 << 8 | (p & 255) * al / 255;
	}
	return 1;
}

/* the beginning of a file that's text, as Notepad would read it; 0: it isn't text */
static int read_text(const Ask *a, Peek *p)
{
	int fd = open(a->path, O_RDONLY | O_NONBLOCK | O_NOCTTY | O_CLOEXEC);
	struct stat st;
	unsigned char *raw = NULL;
	char *t = NULL, *out = NULL;
	size_t n = 0, skip = 0, tn, bad = 0;
	int eol, ok = 0;
	if (fd >= 0 && fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && (raw = malloc(MOST_TEXT + 1)))
		while (n < MOST_TEXT + 1 && !unwanted((void *)(uintptr_t)a)) {   /* (one byte more: to know whether there's more) */
			ssize_t r = read(fd, raw + n, MOST_TEXT + 1 - n);
			if (r < 0 && errno == EINTR)
				continue;
			if (r <= 0)
				break;
			n += (size_t)r;
		}
	if (fd >= 0)
		close(fd);
	if (n > MOST_TEXT) {   /* (cut between two characters, not inside one) */
		p->cut = 1, n = MOST_TEXT;
		for (size_t back = 1; back <= 3 && raw[n - back] >= 0x80; back++)
			if (raw[n - back] >= 0xc0) {
				if ((raw[n - back] >= 0xf0 ? 4u : raw[n - back] >= 0xe0 ? 3u : 2u) > back && enc_valid_utf8(raw, n - back))
					n -= back;
				break;
			}
	}
	if (!n)
		goto end;
	int e = enc_guess(raw, n, &skip);
	if (e != ENC_UTF16LE && e != ENC_UTF16BE)
		for (size_t i = 0; i < n; i++)
			bad += !raw[i];
	if (!(t = malloc(n * 3 + 4)))
		goto end;
	tn = enc_to_utf8(raw, skip, n, e, t, &eol);
	/* (a program or a picture has control characters all over it, and what's called a text may have a few) */
	size_t odd = 0;
	for (size_t i = 0; i < tn; i++) {
		unsigned char c = (unsigned char)t[i];
		bad += (c < ' ' && !strchr("\n\t\f\b\033", c)) || c == 127;
		odd += c >= 0x80;
	}
	if (a->kind == K_TEXT ? bad > n / 10 : bad || (e == ENC_ANSI && odd > n / 2))
		goto end;
	if (!(out = malloc(tn * TAB + 1)))
		goto end;
	int len = 0, col = 0;
	for (size_t i = 0; i < tn; i++) {
		unsigned char c = (unsigned char)t[i];
		if (c == '\t')
			do
				out[len++] = ' ';
			while (++col % TAB);
		else {
			out[len++] = c == '\n' || (c >= ' ' && c != 127) ? (char)c : ' ';
			col = c == '\n' ? 0 : col + ((c & 0xc0) != 0x80);
		}
	}
	out[len] = 0;
	char *less = realloc(out, (size_t)len + 1);
	out = less ? less : out;
	p->what = PEEK_TEXT, p->text = out, p->len = len, ok = 1;
end:
	free(raw), free(t);
	return ok;
}

/* a line of what `deskpad-media --about` says */
static void about_line(Peek *p, const char *l, int *cover)
{
	if (!strncmp(l, "length ", 7))
		p->seconds = strtod(l + 7, NULL);
	else if (!strncmp(l, "cover ", 6))
		*cover = atoi(l + 6);
	else if (!strncmp(l, "title ", 6))
		snprintf(p->title, sizeof p->title, "%s", l + 6);
	else if (!strncmp(l, "artist ", 7))
		snprintf(p->artist, sizeof p->artist, "%s", l + 7);
}

/* what a sound is: Media Player says, in a process of its own, given ten seconds. 0: it can't be played */
static int read_sound(Ask *a, Peek *p, int *cover)
{
	int fds[2];
	if (pipe2(fds, O_CLOEXEC) != 0)
		return 0;
	char *argv[] = {"deskpad-media", "--about", a->path, NULL};
	posix_spawn_file_actions_t fa;
	posix_spawn_file_actions_init(&fa);
	posix_spawn_file_actions_adddup2(&fa, fds[1], 1);
	posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
	posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0);
	posix_spawn_file_actions_addclosefrom_np(&fa, 3);
	pid_t pid;
	int bad = posix_spawnp(&pid, argv[0], &fa, NULL, argv, environ);
	posix_spawn_file_actions_destroy(&fa);
	close(fds[1]);
	char buf[2048];
	size_t n = 0;
	int over = 0, status = 1;
	long long until = now_ms() + 10000;
	while (!bad && !over && !unwanted(a) && now_ms() < until) {
		struct pollfd f = {.fd = fds[0], .events = POLLIN};
		if (poll(&f, 1, 20) <= 0)
			continue;
		ssize_t r = read(fds[0], buf + n, sizeof buf - 1 - n);
		if (r > 0)
			n += (size_t)r;
		else if (r == 0 || errno != EINTR)
			over = 1;
	}
	close(fds[0]);
	if (bad)
		return 0;
	if (!over)
		kill(pid, SIGKILL);
	while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
		;
	if (!over || status)
		return 0;
	buf[n] = 0;
	for (char *save = NULL, *l = strtok_r(buf, "\n", &save); l; l = strtok_r(NULL, "\n", &save))
		about_line(p, l, cover);
	return 1;
}

/* is it one of Folio's: a PDF, a comic, or an office document (saved with a picture of itself, maybe)? */
static int is_document(const char *type)
{
	static const char *const begins[] = {"application/pdf", "application/x-pdf", "image/vnd.djvu", "image/x-djvu", "application/vnd.oasis.opendocument.",
		"application/vnd.openxmlformats-officedocument.", "application/vnd.comicbook+zip", "application/x-cbz"};
	for (int i = 0; i < LEN(begins); i++)
		if (!strncmp(type, begins[i], strlen(begins[i])))
			return 1;
	return 0;
}

static void read_file(Ask *a, Peek *p)
{
	struct stat st;
	if (stat(a->path, &st) != 0 || !S_ISREG(st.st_mode) || !st.st_size)   /* (a pipe or a device isn't opened: it may never answer) */
		return;
	int cover = 0;
	if (a->kind == K_AUDIO && read_sound(a, p, &cover)) {
		p->what = PEEK_SOUND;
		if (cover)
			read_picture(a, NULL, (long long)st.st_mtime, &p->pic);
		return;
	}
	int doc = is_document(a->type);
	if (doc || a->kind == K_IMAGE || a->kind == K_VIDEO) {
		if (read_picture(a, doc ? "deskpad-folio" : NULL, (long long)st.st_mtime, &p->pic)) {
			p->what = PEEK_PICTURE;
			p->seconds = a->kind == K_VIDEO ? p->pic.seconds : 0;
			return;
		}
		if (doc)
			return;
	}
	/* (the rest: by what's in it, whatever it's called. Not those whose text is for programs to read, though) */
	if (strcmp(a->type, "application/rtf") && strcmp(a->type, "text/rtf") && strcmp(a->type, "application/postscript"))
		read_text(a, p);
}

static void *run(void *arg)
{
	(void)arg;
	pthread_mutex_lock(&lock);
	for (;;) {
		nidle++;
		while (!wanted)
			pthread_cond_wait(&more, &lock);
		nidle--;
		Ask *a = wanted;
		wanted = NULL;
		pthread_mutex_unlock(&lock);
		Got *g = calloc(1, sizeof *g);
		if (g) {
			g->gen = a->gen;
			read_file(a, &g->p);
		}
		free(a);
		pthread_mutex_lock(&lock);
		if (!g)
			continue;
		g->next = done, done = g;
		if (write(wake_fd[1], "", 1) < 0) {
			/* (the pipe is full: the loop has something to read already) */
		}
	}
	return NULL;
}

/* ---------- on the toolkit's loop ---------- */

static void another(void *arg)   /* (a thread more, when none's free to take what's wanted) */
{
	(void)arg;
	pthread_t t;
	pthread_mutex_lock(&lock);
	if (wanted && !nidle && nthreads < MOST_THREADS && pthread_create(&t, NULL, run, NULL) == 0)
		pthread_detach(t), nthreads++;
	pthread_mutex_unlock(&lock);
}

static void arrived(void *arg)
{
	(void)arg;
	char t[64];
	while (read(wake_fd[0], t, sizeof t) > 0)
		;
	pthread_mutex_lock(&lock);
	Got *g = done;
	done = NULL;
	pthread_mutex_unlock(&lock);
	while (g) {
		Got *next = g->next;
		if (g->gen == atomic_load(&gen))
			tell(&g->p);
		peek_free(&g->p);
		free(g);
		g = next;
	}
}

void peek_init(void (*got)(Peek *p)) { tell = got; }

void peek_drop(void)
{
	atomic_fetch_add(&gen, 1);
	pthread_mutex_lock(&lock);
	free(wanted), wanted = NULL;
	pthread_mutex_unlock(&lock);
	ui_timer_cancel(another, NULL);
}

void peek_ask(const char *path, const char *type, int kind, int w, int h)
{
	peek_drop();
	if (wake_fd[0] < 0) {
		if (pipe2(wake_fd, O_NONBLOCK | O_CLOEXEC) != 0)
			return;
		ui_watch(wake_fd[0], arrived, NULL);
	}
	Ask *a = malloc(sizeof *a);
	if (!a)
		return;
	*a = (Ask){.kind = kind, .w = imax(w, 1), .h = imax(h, 1), .gen = atomic_load(&gen)};
	setf(a->path, sizeof a->path, "%s", path), setf(a->type, sizeof a->type, "%s", type ? type : "");
	pthread_mutex_lock(&lock);
	wanted = a;
	int none = !nthreads;
	pthread_cond_signal(&more);
	pthread_mutex_unlock(&lock);
	if (none)
		another(NULL);
	else   /* (the one before is given up at once: it's only a disk that doesn't answer that takes longer) */
		ui_timer(300, another, NULL);
}
