/* deskpad-screenrec: the encoders. Which ones FFmpeg has and which work on this computer, what each can be told
 * (its rate control modes, its quality range, its presets), which file formats take what, and the ffmpeg command
 * a recording comes to. */
#define _GNU_SOURCE
#include "i18n.h"
#include "screenrec.h"

#include <dirent.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

VideoEnc video_encs[] = {
	{.id = "libx264", .label = "H.264 (x264)", .family = F_X264, .codec = "h264"},
	{.id = "h264_vaapi", .label = "H.264 (VA-API)", .family = F_VAAPI, .codec = "h264"},
	{.id = "h264_nvenc", .label = "H.264 (NVENC)", .family = F_NVENC, .codec = "h264"},
	{.id = "h264_qsv", .label = "H.264 (Quick Sync)", .family = F_QSV, .codec = "h264"},
	{.id = "h264_amf", .label = "H.264 (AMF)", .family = F_AMF, .codec = "h264"},
	{.id = "h264_vulkan", .label = "H.264 (Vulkan Video)", .family = F_VULKAN, .codec = "h264"},
	{.id = "libx265", .label = "H.265 / HEVC (x265)", .family = F_X265, .codec = "hevc"},
	{.id = "hevc_vaapi", .label = "H.265 / HEVC (VA-API)", .family = F_VAAPI, .codec = "hevc"},
	{.id = "hevc_nvenc", .label = "H.265 / HEVC (NVENC)", .family = F_NVENC, .codec = "hevc"},
	{.id = "hevc_qsv", .label = "H.265 / HEVC (Quick Sync)", .family = F_QSV, .codec = "hevc"},
	{.id = "hevc_amf", .label = "H.265 / HEVC (AMF)", .family = F_AMF, .codec = "hevc"},
	{.id = "hevc_vulkan", .label = "H.265 / HEVC (Vulkan Video)", .family = F_VULKAN, .codec = "hevc"},
	{.id = "libsvtav1", .label = "AV1 (SVT-AV1)", .family = F_SVT, .codec = "av1"},
	{.id = "av1_vaapi", .label = "AV1 (VA-API)", .family = F_VAAPI, .codec = "av1"},
	{.id = "av1_nvenc", .label = "AV1 (NVENC)", .family = F_NVENC, .codec = "av1"},
	{.id = "av1_qsv", .label = "AV1 (Quick Sync)", .family = F_QSV, .codec = "av1"},
	{.id = "av1_amf", .label = "AV1 (AMF)", .family = F_AMF, .codec = "av1"},
	{.id = "av1_vulkan", .label = "AV1 (Vulkan Video)", .family = F_VULKAN, .codec = "av1"},
	{.id = "libvpx-vp9", .label = "VP9 (libvpx)", .family = F_VPX, .codec = "vp9"},
	{.id = "vp9_vaapi", .label = "VP9 (VA-API)", .family = F_VAAPI, .codec = "vp9"},
	{.id = "vp9_qsv", .label = "VP9 (Quick Sync)", .family = F_QSV, .codec = "vp9"},
};
const int nvideo_encs = sizeof video_encs / sizeof *video_encs;

AudioEnc audio_encs[] = {
	{.id = "libopus", .label = "Opus", .codec = "opus", .ext = "opus", .lossy = 1, .vbr = 1},
	{.id = "aac", .label = "AAC", .codec = "aac", .ext = "m4a", .lossy = 1},
	{.id = "libmp3lame", .label = "MP3", .codec = "mp3", .ext = "mp3", .lossy = 1, .vbr = 1},
	{.id = "libvorbis", .label = "Vorbis", .codec = "vorbis", .ext = "ogg", .lossy = 1, .vbr = 1},
	{.id = "flac", .label = "FLAC", .codec = "flac", .ext = "flac"},
	{.id = "pcm_s16le", .label = "PCM (16-bit)", .codec = "pcm", .ext = "wav"},
};
const int naudio_encs = sizeof audio_encs / sizeof *audio_encs;

const Container containers[] = {
	{"mkv", "Matroska (*.mkv)", NULL, NULL},
	{"mp4", "MP4 (*.mp4)", "h264 hevc av1 vp9", "aac opus mp3"},
	{"webm", "WebM (*.webm)", "vp9 av1", "opus vorbis"},
	{"mov", "QuickTime (*.mov)", "h264 hevc", "aac mp3 pcm"},
};
const int ncontainers = sizeof containers / sizeof *containers;

static const char *const x26x_presets[] = {"ultrafast", "superfast", "veryfast", "faster", "fast",
                                           "medium",    "slow",      "slower",   "veryslow"};
static const char *const svt_presets[] = {"12", "11", "10", "9", "8", "7", "6", "5", "4"};
static const char *const vpx_presets[] = {"8", "7", "6", "5", "4"};
static const char *const nvenc_presets[] = {"p1", "p2", "p3", "p4", "p5", "p6", "p7"};
static const char *const qsv_presets[] = {"veryfast", "faster", "fast", "medium", "slow", "slower", "veryslow"};
static const char *const amf_presets[] = {"speed", "balanced", "quality"};

#define M(m) (1u << (m))
static const FamilyInfo families[NFAMILY] = {
	[F_X264] = {M(RC_CRF) | M(RC_CQP) | M(RC_CBR) | M(RC_VBR), 0, 51, 23, x26x_presets, 9, 2},
	[F_X265] = {M(RC_CRF) | M(RC_CQP) | M(RC_CBR) | M(RC_VBR), 0, 51, 28, x26x_presets, 9, 2},
	[F_SVT] = {M(RC_CRF) | M(RC_VBR), 1, 63, 35, svt_presets, 9, 2},
	[F_VPX] = {M(RC_CRF) | M(RC_CBR) | M(RC_VBR), 0, 63, 31, vpx_presets, 5, 0},
	[F_VAAPI] = {M(RC_CQP) | M(RC_ICQ) | M(RC_CBR) | M(RC_VBR), 1, 51, 23, NULL, 0, 0},
	[F_NVENC] = {M(RC_CQP) | M(RC_ICQ) | M(RC_CBR) | M(RC_VBR), 0, 51, 23, nvenc_presets, 7, 3},
	[F_QSV] = {M(RC_CQP) | M(RC_ICQ) | M(RC_CBR) | M(RC_VBR), 1, 51, 23, qsv_presets, 7, 3},
	[F_AMF] = {M(RC_CQP) | M(RC_ICQ) | M(RC_CBR) | M(RC_VBR), 0, 51, 23, amf_presets, 3, 1},
	[F_VULKAN] = {M(RC_CQP) | M(RC_CBR) | M(RC_VBR), 0, 51, 23, NULL, 0, 0},
};
/* (a hardware AV1 encoder counts its quantizer to 255, where the others stop at 51) */
static const FamilyInfo av1_vaapi = {M(RC_CQP) | M(RC_ICQ) | M(RC_CBR) | M(RC_VBR), 1, 255, 110, NULL, 0, 0};
static const FamilyInfo av1_nvenc = {M(RC_CQP) | M(RC_ICQ) | M(RC_CBR) | M(RC_VBR), 0, 255, 110, nvenc_presets, 7, 3};
static const FamilyInfo av1_qsv = {M(RC_CQP) | M(RC_ICQ) | M(RC_CBR) | M(RC_VBR), 1, 255, 110, qsv_presets, 7, 3};
/* (...AMF's too, though its quality mode keeps to 51) */
static const FamilyInfo av1_amf = {M(RC_CQP) | M(RC_ICQ) | M(RC_CBR) | M(RC_VBR), 0, 255, 110, amf_presets, 3, 1};
static const FamilyInfo av1_vulkan = {M(RC_CQP) | M(RC_CBR) | M(RC_VBR), 0, 255, 110, NULL, 0, 0};
#undef M

const FamilyInfo *family_info(const VideoEnc *e)
{
	if (!strcmp(e->codec, "av1")) {
		if (e->family == F_VAAPI)
			return &av1_vaapi;
		if (e->family == F_NVENC)
			return &av1_nvenc;
		if (e->family == F_QSV)
			return &av1_qsv;
		if (e->family == F_AMF)
			return &av1_amf;
		if (e->family == F_VULKAN)
			return &av1_vulkan;
	}
	return &families[e->family];
}

void quality_range(const VideoEnc *e, int rc, int *lo, int *hi, int *def)
{
	const FamilyInfo *fi = family_info(e);
	*lo = fi->qmin, *hi = fi->qmax, *def = fi->qdef;
	if (e->family == F_AMF && rc == RC_ICQ)   /* (QVBR's quality level, whatever the codec's quantizer goes to) */
		*lo = 1, *hi = 51, *def = 23;
}

static int listed(const char *list, const char *word)
{
	size_t n = strlen(word);
	for (const char *p = list; p && *p; p += strcspn(p, " "), p += strspn(p, " "))
		if (!strncmp(p, word, n) && (p[n] == ' ' || !p[n]))
			return 1;
	return !list;
}

const char *sound_ext(const AudioEnc *a, int tracks)
{
	return tracks > 1 ? "mka" : a->ext;
}

int container_refuses(const Container *c, const VideoEnc *v, const AudioEnc *a)
{
	if (!listed(c->video, v->codec))
		return 1;
	return a && !listed(c->audio, a->codec) ? 2 : 0;
}

/* ----- which encoders there are ----- */

/* the trial runs of the hardware encoders: each encodes two small frames to nowhere, all at once */
static struct { pid_t pid; int enc; char device[64]; } trials[64];
static int ntrials;
static time_t trials_began;

static int is_hw(const VideoEnc *e)
{
	return e->family == F_VAAPI || e->family == F_NVENC || e->family == F_QSV || e->family == F_AMF ||
	       e->family == F_VULKAN;
}

static void trial(int enc, const char *device)
{
	const VideoEnc *e = &video_encs[enc];
	if (ntrials >= (int)(sizeof trials / sizeof *trials))
		return;
	pid_t pid = fork();
	if (pid < 0)
		return;
	if (pid == 0) {
		int null = open("/dev/null", O_RDWR);
		if (null >= 0)
			dup2(null, 0), dup2(null, 1), dup2(null, 2);
		if (null > 2)
			close(null);
		if (e->family == F_VAAPI)
			execlp("ffmpeg", "ffmpeg", "-nostdin", "-loglevel", "quiet", "-vaapi_device", device, "-f", "lavfi", "-i",
			       "color=black:s=320x240:r=5", "-frames:v", "2", "-vf", "format=nv12,hwupload", "-c:v", e->id, "-f",
			       "null", "-", (char *)NULL);
		else if (e->family == F_VULKAN)
			execlp("ffmpeg", "ffmpeg", "-nostdin", "-loglevel", "quiet", "-init_hw_device", "vulkan=vk",
			       "-filter_hw_device", "vk", "-f", "lavfi", "-i", "color=black:s=320x240:r=5", "-frames:v", "2", "-vf",
			       "format=nv12,hwupload", "-c:v", e->id, "-f", "null", "-", (char *)NULL);
		else
			execlp("ffmpeg", "ffmpeg", "-nostdin", "-loglevel", "quiet", "-f", "lavfi", "-i",
			       "color=black:s=320x240:r=5", "-frames:v", "2", "-vf", "format=nv12", "-c:v", e->id, "-f", "null", "-",
			       (char *)NULL);
		_exit(127);
	}
	trials[ntrials].pid = pid;
	trials[ntrials].enc = enc;
	snprintf(trials[ntrials].device, sizeof trials[ntrials].device, "%s", device);
	ntrials++;
}

/* FFmpeg's major version (0: not one that says; a build from its repository, taken to be new) */
static int ffmpeg_major;

int encoders_find(void)
{
	char line[512];
	int any = 0;
	FILE *f = popen("ffmpeg -version 2>/dev/null", "r");   /* "ffmpeg version 6.1.1-3ubuntu5 ..." or "n7.1", "N-1234-g..." */
	if (f && fgets(line, sizeof line, f) && !strncmp(line, "ffmpeg version ", 15))
		ffmpeg_major = atoi(line[15] == 'n' ? line + 16 : line + 15);
	if (f)
		pclose(f);
	f = popen("ffmpeg -hide_banner -encoders 2>/dev/null", "r");
	while (f && fgets(line, sizeof line, f)) {
		char flags[16], name[64];   /* " V....D libx264   libx264 H.264 ..." */
		if (sscanf(line, " %15s %63s", flags, name) != 2 || (flags[0] != 'V' && flags[0] != 'A'))
			continue;
		for (int i = 0; i < nvideo_encs; i++)
			if (!strcmp(name, video_encs[i].id))
				video_encs[i].built = 1, any = 1;
		for (int i = 0; i < naudio_encs; i++)
			if (!strcmp(name, audio_encs[i].id))
				audio_encs[i].built = 1;
	}
	if (f)
		pclose(f);
	if (!any)
		return 0;
	const char *all = getenv("DESKPAD_SCREENREC_ALL");   /* (for looking at the window: every one taken to work) */
	char cards[8][64];
	int ncards = 0;
	DIR *d = opendir("/dev/dri");
	struct dirent *de;
	while (d && (de = readdir(d)) && ncards < 8)
		if (!strncmp(de->d_name, "renderD", 7))
			snprintf(cards[ncards++], sizeof cards[0], "/dev/dri/%.48s", de->d_name);
	if (d)
		closedir(d);
	for (int i = 0; i < nvideo_encs; i++) {
		VideoEnc *e = &video_encs[i];
		if (!e->built)
			continue;
		if (!is_hw(e) || (all && *all)) {
			e->ok = 1;
			if (e->family == F_VAAPI)
				snprintf(e->device, sizeof e->device, "%s", ncards ? cards[0] : "/dev/dri/renderD128");
		} else if (e->family == F_VAAPI)
			for (int c = 0; c < ncards; c++)
				trial(i, cards[c]);
		else
			trial(i, "");
	}
	trials_began = time(NULL);
	return 1;
}

int encoders_poll(void)
{
	int left = 0;
	for (int i = 0; i < ntrials; i++) {
		int status;
		if (!trials[i].pid)
			continue;
		if (waitpid(trials[i].pid, &status, WNOHANG) != trials[i].pid) {
			left++;
			continue;
		}
		trials[i].pid = 0;
		VideoEnc *e = &video_encs[trials[i].enc];
		if (WIFEXITED(status) && WEXITSTATUS(status) == 0 && !e->ok) {
			e->ok = 1;
			snprintf(e->device, sizeof e->device, "%s", trials[i].device);
		}
	}
	if (left && time(NULL) - trials_began > 10)   /* (a driver that hangs: it doesn't work) */
		encoders_abandon(), left = 0;
	return !left;
}

void encoders_abandon(void)
{
	for (int i = 0; i < ntrials; i++)
		if (trials[i].pid) {
			kill(trials[i].pid, SIGKILL);
			waitpid(trials[i].pid, NULL, 0);
			trials[i].pid = 0;
		}
}

/* ----- the command ----- */

/* how much sound PulseAudio hands over at a time: 10 ms of 48 kHz stereo, 16 bits a sample, in bytes */
enum { PULSE_PIECE = 48000 / 100 * 2 * 2 };

typedef struct { char **v; int n, cap, failed; } Args;

static void arg(Args *a, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void arg(Args *a, const char *fmt, ...)
{
	char s[PATH_MAX + 256];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(s, sizeof s, fmt, ap);
	va_end(ap);
	if (a->n + 2 > a->cap) {
		char **v = realloc(a->v, (size_t)(a->cap ? a->cap * 2 : 64) * sizeof *v);
		if (!v) {
			a->failed = 1;
			return;
		}
		a->v = v;
		a->cap = a->cap ? a->cap * 2 : 64;
	}
	if (!(a->v[a->n] = strdup(s))) {
		a->failed = 1;
		return;
	}
	a->v[++a->n] = NULL;
}

/* what the encoder is to aim for, each family in its own words */
static void rate_args(Args *a, const Recording *r, const VideoEnc *e)
{
	int q = r->quality, k = r->kbps, m = r->max_kbps > r->kbps ? r->max_kbps : r->kbps;
	switch (e->family) {
	case F_X264:
		if (r->rc == RC_CRF)
			arg(a, "-crf"), arg(a, "%d", q);
		else if (r->rc == RC_CQP)
			arg(a, "-qp"), arg(a, "%d", q);
		else if (r->rc == RC_CBR) {
			arg(a, "-b:v"), arg(a, "%dk", k), arg(a, "-minrate"), arg(a, "%dk", k), arg(a, "-maxrate"), arg(a, "%dk", k);
			arg(a, "-bufsize"), arg(a, "%dk", k), arg(a, "-x264-params"), arg(a, "nal-hrd=cbr");
		} else
			arg(a, "-b:v"), arg(a, "%dk", k), arg(a, "-maxrate"), arg(a, "%dk", m), arg(a, "-bufsize"), arg(a, "%dk", 2 * m);
		break;
	case F_X265:
		if (r->rc == RC_CRF)
			arg(a, "-crf"), arg(a, "%d", q), arg(a, "-x265-params"), arg(a, "log-level=error");
		else if (r->rc == RC_CQP)
			arg(a, "-qp"), arg(a, "%d", q), arg(a, "-x265-params"), arg(a, "log-level=error");
		else if (r->rc == RC_CBR) {
			arg(a, "-b:v"), arg(a, "%dk", k), arg(a, "-x265-params");
			arg(a, "log-level=error:strict-cbr=1:vbv-maxrate=%d:vbv-bufsize=%d", k, k);
		} else {
			arg(a, "-b:v"), arg(a, "%dk", k), arg(a, "-x265-params");
			arg(a, "log-level=error:vbv-maxrate=%d:vbv-bufsize=%d", m, 2 * m);
		}
		break;
	case F_SVT:
		if (r->rc == RC_CRF)
			arg(a, "-crf"), arg(a, "%d", q);
		else
			arg(a, "-b:v"), arg(a, "%dk", k);
		break;
	case F_VPX:
		if (r->rc == RC_CRF)
			arg(a, "-crf"), arg(a, "%d", q), arg(a, "-b:v"), arg(a, "0");
		else if (r->rc == RC_CBR)
			arg(a, "-b:v"), arg(a, "%dk", k), arg(a, "-minrate"), arg(a, "%dk", k), arg(a, "-maxrate"), arg(a, "%dk", k);
		else
			arg(a, "-b:v"), arg(a, "%dk", k), arg(a, "-maxrate"), arg(a, "%dk", m);
		arg(a, "-deadline"), arg(a, "realtime"), arg(a, "-row-mt"), arg(a, "1");
		break;
	case F_VAAPI:
		arg(a, "-rc_mode");
		if (r->rc == RC_CQP)
			arg(a, "CQP"), arg(a, "-qp"), arg(a, "%d", q);
		else if (r->rc == RC_ICQ)
			arg(a, "ICQ"), arg(a, "-global_quality"), arg(a, "%d", q);
		else if (r->rc == RC_CBR)
			arg(a, "CBR"), arg(a, "-b:v"), arg(a, "%dk", k), arg(a, "-maxrate"), arg(a, "%dk", k);
		else
			arg(a, "VBR"), arg(a, "-b:v"), arg(a, "%dk", k), arg(a, "-maxrate"), arg(a, "%dk", m);
		break;
	case F_NVENC:
		arg(a, "-rc");
		if (r->rc == RC_CQP)
			arg(a, "constqp"), arg(a, "-qp"), arg(a, "%d", q);
		else if (r->rc == RC_ICQ)
			arg(a, "vbr"), arg(a, "-cq"), arg(a, "%d", q), arg(a, "-b:v"), arg(a, "0");
		else if (r->rc == RC_CBR) {
			arg(a, "cbr"), arg(a, "-b:v"), arg(a, "%dk", k), arg(a, "-maxrate"), arg(a, "%dk", k);
			arg(a, "-bufsize"), arg(a, "%dk", k);
		} else {
			arg(a, "vbr"), arg(a, "-b:v"), arg(a, "%dk", k), arg(a, "-maxrate"), arg(a, "%dk", m);
			arg(a, "-bufsize"), arg(a, "%dk", 2 * m);
		}
		arg(a, "-tune"), arg(a, "hq");
		break;
	case F_QSV:
		if (r->rc == RC_CQP)
			arg(a, "-q:v"), arg(a, "%d", q);
		else if (r->rc == RC_ICQ)
			arg(a, "-global_quality"), arg(a, "%d", q);
		else if (r->rc == RC_CBR)
			arg(a, "-b:v"), arg(a, "%dk", k), arg(a, "-maxrate"), arg(a, "%dk", k), arg(a, "-bufsize"), arg(a, "%dk", k);
		else
			arg(a, "-b:v"), arg(a, "%dk", k), arg(a, "-maxrate"), arg(a, "%dk", m), arg(a, "-bufsize"), arg(a, "%dk", 2 * m);
		break;
	case F_AMF:
		/* (AMD's own: a quantizer for each kind of frame, B frames' where the codec's encoder has them; its
		   quality mode is QVBR, which also wants a bit rate to stay near) */
		arg(a, "-rc");
		if (r->rc == RC_CQP) {
			arg(a, "cqp"), arg(a, "-qp_i"), arg(a, "%d", q), arg(a, "-qp_p"), arg(a, "%d", q);
			if (strcmp(e->codec, "hevc"))
				arg(a, "-qp_b"), arg(a, "%d", q);
		} else if (r->rc == RC_ICQ) {
			arg(a, "qvbr"), arg(a, "-qvbr_quality_level"), arg(a, "%d", q < 1 ? 1 : q > 51 ? 51 : q);
			arg(a, "-b:v"), arg(a, "%dk", k), arg(a, "-maxrate"), arg(a, "%dk", m);
		} else if (r->rc == RC_CBR) {
			arg(a, "cbr"), arg(a, "-b:v"), arg(a, "%dk", k), arg(a, "-maxrate"), arg(a, "%dk", k);
			arg(a, "-bufsize"), arg(a, "%dk", k);
		} else {
			arg(a, "vbr_peak"), arg(a, "-b:v"), arg(a, "%dk", k), arg(a, "-maxrate"), arg(a, "%dk", m);
			arg(a, "-bufsize"), arg(a, "%dk", 2 * m);
		}
		break;
	case F_VULKAN:
		arg(a, "-rc_mode");
		if (r->rc == RC_CQP)
			arg(a, "cqp"), arg(a, "-qp"), arg(a, "%d", q);
		else if (r->rc == RC_CBR)
			arg(a, "cbr"), arg(a, "-b:v"), arg(a, "%dk", k), arg(a, "-maxrate"), arg(a, "%dk", k);
		else
			arg(a, "vbr"), arg(a, "-b:v"), arg(a, "%dk", k), arg(a, "-maxrate"), arg(a, "%dk", m);
		break;
	default:
		break;
	}
}

/* (the two tracks' names, as a player lists them: MP4 and QuickTime keep a track's name as its handler's) */
static void track_names(Args *a)
{
	const char *const names[2] = {_("Computer"), _("Microphone")};
	for (int i = 0; i < 2; i++) {
		arg(a, "-metadata:s:a:%d", i), arg(a, "title=%s", names[i]);
		arg(a, "-metadata:s:a:%d", i), arg(a, "handler_name=%s", names[i]);
	}
}

/* the sound's encoder and what it's told: stereo, the sample rate, the bit rate or the quality it comes to */
static void sound_args(Args *a, const Recording *r, const AudioEnc *ae)
{
	int rate = !strcmp(ae->codec, "opus") ? 48000 : r->arate;   /* (Opus has no 44.1 kHz) */
	arg(a, "-c:a"), arg(a, "%s", ae->id), arg(a, "-ac"), arg(a, "2"), arg(a, "-ar"), arg(a, "%d", rate);
	if (ae->lossy) {
		/* (left to vary: MP3 and Vorbis count quality on scales of their own, set here by the rate meant) */
		int k = r->akbps, mp3 = k >= 256 ? 0 : k >= 192 ? 2 : k >= 160 ? 4 : k >= 128 ? 5 : k >= 96 ? 7 : 9,
		    vorbis = k >= 320 ? 9 : k >= 256 ? 8 : k >= 192 ? 6 : k >= 160 ? 5 : k >= 128 ? 4 : k >= 96 ? 2 : 0;
		if (r->avbr && !strcmp(ae->codec, "mp3"))
			arg(a, "-q:a"), arg(a, "%d", mp3);
		else if (r->avbr && !strcmp(ae->codec, "vorbis"))
			arg(a, "-q:a"), arg(a, "%d", vorbis);
		else
			arg(a, "-b:a"), arg(a, "%dk", k);
		if (!strcmp(ae->codec, "opus"))
			arg(a, "-vbr"), arg(a, r->avbr ? "on" : "off");
	}
}

char **recording_argv(const Recording *r)
{
	const VideoEnc *e = &video_encs[r->venc];
	const FamilyInfo *fi = family_info(e);
	const AudioEnc *ae = &audio_encs[r->aenc];
	int naudio = (r->desktop_audio != 0) + (r->microphone != 0), pic = !r->sound_only;
	Args a = {0};
	arg(&a, "ffmpeg"), arg(&a, "-hide_banner"), arg(&a, "-nostdin"), arg(&a, "-y");
	arg(&a, "-loglevel"), arg(&a, "error");
	if (pic && e->family == F_VAAPI)
		arg(&a, "-vaapi_device"), arg(&a, "%s", e->device);
	else if (pic && e->family == F_VULKAN)
		arg(&a, "-init_hw_device"), arg(&a, "vulkan=vk"), arg(&a, "-filter_hw_device"), arg(&a, "vk");
	/* (before FFmpeg 7 an input waits on the others with room for eight packets, and the screen isn't read while it
	   waits for the sound: given room for a thousand. Since 7 each input has a thread and the option is gone) */
	int old = ffmpeg_major > 0 && ffmpeg_major < 7;
	if (pic) {
		if (old)
			arg(&a, "-thread_queue_size"), arg(&a, "1024");
		arg(&a, "-f"), arg(&a, "x11grab");
		arg(&a, "-framerate"), arg(&a, "%d", r->fps), arg(&a, "-draw_mouse"), arg(&a, "%d", r->pointer != 0);
		arg(&a, "-video_size"), arg(&a, "%dx%d", r->w, r->h);
		arg(&a, "-i"), arg(&a, "%s+%d,%d", r->display, r->x, r->y);
	}
	/* the sound: what the computer plays (the default output's monitor) and the microphone; when both, mixed into
	   one track or kept as two, each with its name */
	/* (asked for in small pieces, ten milliseconds of it at a time: left to the sound server, the sound comes a
	   tenth of a second or more at once, and FFmpeg holds the picture back to wait for it; the screen isn't read
	   meanwhile, and the frames that were due are lost) */
	/* (with no picture to keep time with, the sound is timed by counting it, not by the clock as each piece
	   arrives: pieces that come late or together would otherwise be written with their times out of order) */
	const char *const sources[2] = {r->desktop_audio ? "@DEFAULT_MONITOR@" : NULL, r->microphone ? "default" : NULL};
	for (int i = 0; i < 2; i++) {
		if (!sources[i])
			continue;
		if (old)
			arg(&a, "-thread_queue_size"), arg(&a, "1024");
		arg(&a, "-f"), arg(&a, "pulse"), arg(&a, "-fragment_size"), arg(&a, "%d", PULSE_PIECE);
		if (!pic)
			arg(&a, "-wallclock"), arg(&a, "0");
		arg(&a, "-i"), arg(&a, "%s", sources[i]);
	}
	/* (the sound's inputs come after the picture's, when there is one) */
	if (naudio == 2 && r->separate) {
		if (pic)
			arg(&a, "-map"), arg(&a, "0:v");
		arg(&a, "-map"), arg(&a, "%d:a", pic), arg(&a, "-map"), arg(&a, "%d:a", pic + 1);
		track_names(&a);
	} else if (naudio == 2) {
		arg(&a, "-filter_complex");
		arg(&a, "[%d:a][%d:a]amix=inputs=2:duration=longest:normalize=0[a]", pic, pic + 1);
		if (pic)
			arg(&a, "-map"), arg(&a, "0:v");
		arg(&a, "-map"), arg(&a, "[a]");
	}
	if (pic) {
		/* the picture: to the size asked, to the colours video is in (BT.709, the narrow range), to what the
		   encoder takes (the hardware ones: NV12, and VA-API and Vulkan have it sent up to the card) */
		char size[64] = "";
		if (r->out_h > 0 && r->out_h < r->h)
			snprintf(size, sizeof size, "w=-2:h=%d:flags=bicubic:", r->out_h);
		const char *fmt = e->family == F_VAAPI || e->family == F_VULKAN ? "format=nv12,hwupload"
		                  : is_hw(e) ? "format=nv12" : "format=yuv420p";
		arg(&a, "-vf"), arg(&a, "scale=%sout_color_matrix=bt709:out_range=limited,%s", size, fmt);
		arg(&a, "-c:v"), arg(&a, "%s", e->id);
		rate_args(&a, r, e);
		if (fi->presets && r->preset >= 0 && r->preset < fi->npresets)
			arg(&a, e->family == F_VPX ? "-cpu-used" : e->family == F_AMF ? "-quality" : "-preset"),
			    arg(&a, "%s", fi->presets[r->preset]);
		arg(&a, "-g"), arg(&a, "%d", r->fps * (r->gop_seconds > 0 ? r->gop_seconds : 2));
		/* (a frame for every tick of the frame rate, the last one again where the screen wasn't read in time: an
		   even pace, which editors expect of a recording) */
		arg(&a, "-fps_mode"), arg(&a, "cfr");
		arg(&a, "-colorspace"), arg(&a, "bt709"), arg(&a, "-color_primaries"), arg(&a, "bt709");
		arg(&a, "-color_trc"), arg(&a, "bt709"), arg(&a, "-color_range"), arg(&a, "tv");
	}
	if (naudio)
		sound_args(&a, r, ae);
	arg(&a, "-progress"), arg(&a, "pipe:1"), arg(&a, "%s", r->path);
	if (a.failed) {
		recording_argv_free(a.v);
		return NULL;
	}
	return a.v;
}

/* the parts are put end to end as they are, nothing encoded again. (Sound alone is encoded again, which takes
 * no time to speak of: a sound encoder begins each part from silence, and two parts put together as they are
 * click where they meet) */
char **joining_argv(const Recording *r, const char *list)
{
	Args a = {0};
	arg(&a, "ffmpeg"), arg(&a, "-hide_banner"), arg(&a, "-nostdin"), arg(&a, "-y"), arg(&a, "-loglevel"), arg(&a, "error");
	arg(&a, "-f"), arg(&a, "concat"), arg(&a, "-safe"), arg(&a, "0"), arg(&a, "-i"), arg(&a, "%s", list);
	arg(&a, "-map"), arg(&a, "0");
	if (r->sound_only)
		sound_args(&a, r, &audio_encs[r->aenc]);
	else
		arg(&a, "-c"), arg(&a, "copy");
	if (r->desktop_audio && r->microphone && r->separate)
		track_names(&a);
	arg(&a, "%s", r->path);
	if (a.failed) {
		recording_argv_free(a.v);
		return NULL;
	}
	return a.v;
}

void recording_argv_free(char **argv)
{
	for (char **p = argv; p && *p; p++)
		free(*p);
	free(argv);
}
