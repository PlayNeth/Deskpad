/* deskpad-media --about FILE and --play FILE: a sound for Explorer's Preview Pane. The first prints what it is (its
 * length, title and artist, and whether there's a cover), the second plays it to its end with no window, by Media
 * Player's own engine and at its volume. Both are processes of their own, ended when they aren't wanted: a broken
 * file, or a disk that doesn't answer, holds up nobody but them. */
#include "media.h"
#include "config.h"
#include "util.h"

#include <libavformat/avformat.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

/* the demuxers a sound is read with: files that have it in them (no playlists, nothing that opens another file or an
   address) */
static const char demuxers[] =
    "aac,ac3,aiff,amr,ape,asf,au,avi,caf,dsf,dts,eac3,flac,loas,matroska,mov,mp3,mpc,mpc8,mpeg,mpegts,ogg,rm,tak,tta,voc,w64,wav,wv";

/* a sound opened (NULL: it isn't one) */
static AVFormatContext *sound_open(const char *path)
{
	struct stat st;
	AVFormatContext *fmt = NULL;
	AVDictionary *opt = NULL;
	if (stat(path, &st) != 0 || !S_ISREG(st.st_mode))   /* (a pipe would be waited on for good) */
		return NULL;
	av_dict_set(&opt, "protocol_whitelist", "file", 0);
	av_dict_set(&opt, "format_whitelist", demuxers, 0);
	int bad = avformat_open_input(&fmt, path, NULL, &opt) < 0;
	av_dict_free(&opt);
	if (bad || avformat_find_stream_info(fmt, NULL) < 0 || av_find_best_stream(fmt, AVMEDIA_TYPE_AUDIO, -1, -1, NULL, 0) < 0)
		avformat_close_input(&fmt);
	return fmt;
}

static void say(const AVFormatContext *fmt, const char *key)   /* (a tag, on a line of its own) */
{
	const AVDictionaryEntry *e = av_dict_get(fmt->metadata, key, NULL, 0);
	for (unsigned i = 0; !e && i < fmt->nb_streams; i++)   /* (Ogg's are its stream's) */
		e = av_dict_get(fmt->streams[i]->metadata, key, NULL, 0);
	if (!e || !utf8_is(e->value, strlen(e->value)))
		return;
	char t[256];
	text_whole(t, sizeof t, e->value, strlen(e->value));
	for (char *p = t; *p; p++)
		if ((unsigned char)*p < ' ')
			*p = ' ';
	if (*trimmed(t))
		printf("%s %s\n", key, trimmed(t));
}

int about_main(int argc, char **argv)
{
	av_log_set_level(AV_LOG_QUIET);
	struct rlimit cpu = {10, 11};   /* (as a thumbnail's: only being looked at) */
	setrlimit(RLIMIT_CPU, &cpu);
#ifndef __SANITIZE_ADDRESS__
	struct rlimit mem = {2048UL << 20, 2048UL << 20};
	setrlimit(RLIMIT_AS, &mem);
#endif
	AVFormatContext *fmt = argc > 0 ? sound_open(argv[0]) : NULL;
	if (!fmt)
		return 1;
	int cover = 0;
	for (unsigned i = 0; i < fmt->nb_streams; i++)
		cover |= (fmt->streams[i]->disposition & AV_DISPOSITION_ATTACHED_PIC) != 0;
	printf("length %.0f\ncover %d\n", fmt->duration > 0 ? fmt->duration / (double)AV_TIME_BASE : 0.0, cover);
	say(fmt, "title"), say(fmt, "artist");
	avformat_close_input(&fmt);
	return 0;
}

int play_main(int argc, char **argv)
{
	av_log_set_level(AV_LOG_QUIET);
	AVFormatContext *fmt = argc > 0 ? sound_open(argv[0]) : NULL;
	int fds[2];
	if (!fmt || wake_pipe(fds) != 0)
		return 1;
	avformat_close_input(&fmt);
	Media *m = media_open(argv[0], 0, fds[1], NULL, 0);
	if (!m)
		return 1;
	char path[1024];
	config_path(path, sizeof path, "deskpad.conf");
	Config *c = config_load(path);
	media_set_volume(m, config_int(c, "media", "volume", 80) / 100.0, config_bool(c, "media", "mute", 0));
	config_free(c);
	media_play(m, 1);
	while (!media_ended(m)) {
		struct pollfd p = {.fd = fds[0], .events = POLLIN};
		if (poll(&p, 1, 200) > 0)
			wake_drain(fds[0]);
	}
	media_close(m);
	return 0;
}
