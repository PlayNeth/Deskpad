/* Media Player's engine playing a file with nobody looking: each picture taken at its time, as the player takes them.
     playtest FILE SECONDS       played: it has to end by itself after about that many seconds, its last picture shown
     playtest FILE seeks         sought twice in a row, over and over: it has to be where the second one said
     playtest FILE says TEXT     its subtitle a second in, from the file beside it, has to be that */
#include "media.h"
#include "util.h"
#include <libavutil/log.h>
#include <math.h>
#include <unistd.h>

static int bad;
#define CHECK(c, ...) do { if (!(c)) { printf("%s: ", path_name(file)); printf(__VA_ARGS__); printf("\n"); bad = 1; } } while (0)

int main(int argc, char **argv)
{
	char err[256] = "";
	if (argc < 3)
		return 2;
	const char *file = argv[1];
	av_log_set_level(AV_LOG_QUIET);   /* (it says what it thinks of the damaged ones) */
	int seeks = !strcmp(argv[2], "seeks");
	Media *m = media_open(file, seeks ? MEDIA_NO_AUDIO : 0, -1, err, sizeof err);
	if (!m) {
		printf("%s: %s\n", path_name(file), err);
		return 1;
	}
	MediaFrame f[4];
	if (!strcmp(argv[2], "says") && argc > 3) {
		const MediaSub *s[4];
		int n = media_subs_at(m, 1, s, 4);
		CHECK(n == 1 && s[0]->text && !strcmp(s[0]->text, argv[3]), "its subtitle is \"%s\", not \"%s\"",
		      n && s[0]->text ? s[0]->text : "", argv[3]);
		media_close(m);
		return bad;
	}
	if (seeks) {
		int lost = 0;
		for (int i = 0; i < 100; i++) {
			media_seek(m, 1), usleep((unsigned)i * 4), media_seek(m, 4), usleep(30000);
			lost += media_clock(m) < 3.5;
			int n = media_frames(m, f, 4);
			if (n)
				media_take(m, &f[n - 1]), media_release(m, f[n - 1].slot);
		}
		CHECK(!lost, "%d seeks of 100 were lost", lost);
		media_close(m);
		return bad;
	}
	double length = atof(argv[2]), began, last = -1, was = 0, jump = 0;
	int ended = 0;
	media_play(m, 1);
	began = now_s();
	while (!(ended = media_ended(m)) && now_s() - began < length + 6) {
		double t = media_clock(m);
		int n = media_frames(m, f, 4), p = -1;
		for (int i = 0; i < n; i++)
			p = f[i].pts <= t + 0.003 ? i : p;
		if (p >= 0)
			media_take(m, &f[p]), media_release(m, f[p].slot), last = f[p].pts;
		jump = t - was > jump ? t - was : jump, was = t;
		usleep(2000);
	}
	double took = now_s() - began;
	CHECK(ended, "it never ended (at %.2f, its last picture at %.2f)", media_clock(m), last);
	/* (the end is heard some time after it's sent: a sound card that isn't one can have two seconds of it waiting) */
	CHECK(!ended || (took > length - 0.3 && took < length + 3.5), "it took %.2f seconds, not %.2f", took, length);
	CHECK(last < 0 || last > length - 0.2, "its last picture shown was at %.2f of %.2f", last, length);
	CHECK(jump < 1, "it jumped %.2f seconds ahead", jump);
	media_close(m);
	return bad;
}
