/* A music file's tags (title, artist, album...), read and written with TagLib, for the Audio page of Properties.
 * TagLib is looked for when it's first needed (libtag_c: its C interface): without it there's no such page. It
 * changes the tags where they are in the file, and leaves the sound, the cover and the tags it isn't asked about
 * as they were. */
#define _GNU_SOURCE
#include "explorer.h"

#include <dlfcn.h>
#include <stdio.h>
#include <string.h>

static struct {
	int tried;
	void *lib;
	void *(*file_new)(const char *path);
	int (*file_is_valid)(const void *file);
	void *(*file_tag)(const void *file);
	const void *(*file_audio)(const void *file);
	int (*file_save)(void *file);
	void (*file_free)(void *file);
	char *(*title)(const void *tag), *(*artist)(const void *tag), *(*album)(const void *tag),
	     *(*comment)(const void *tag), *(*genre)(const void *tag);
	unsigned (*year)(const void *tag), (*track)(const void *tag);
	void (*set_title)(void *tag, const char *s), (*set_artist)(void *tag, const char *s),
	     (*set_album)(void *tag, const char *s), (*set_comment)(void *tag, const char *s),
	     (*set_genre)(void *tag, const char *s);
	void (*set_year)(void *tag, unsigned v), (*set_track)(void *tag, unsigned v);
	int (*length)(const void *ap), (*bitrate)(const void *ap), (*samplerate)(const void *ap),
	    (*channels)(const void *ap);
	void (*free_strings)(void);
} tl;

int tags_available(void)
{
	if (tl.tried)
		return tl.lib != NULL;
	tl.tried = 1;
	static const char *const names[] = {"libtag_c.so.2", "libtag_c.so.0", "libtag_c.so"};
	void *lib = NULL;
	for (size_t i = 0; i < sizeof names / sizeof *names && !lib; i++)
		lib = dlopen(names[i], RTLD_NOW | RTLD_LOCAL);
	if (!lib)
		return 0;
	int ok = 1;
#define SYM(field, name) ok &= (*(void **)&tl.field = dlsym(lib, "taglib_" name)) != NULL
	SYM(file_new, "file_new");
	SYM(file_is_valid, "file_is_valid");
	SYM(file_tag, "file_tag");
	SYM(file_audio, "file_audioproperties");
	SYM(file_save, "file_save");
	SYM(file_free, "file_free");
	SYM(title, "tag_title");
	SYM(artist, "tag_artist");
	SYM(album, "tag_album");
	SYM(comment, "tag_comment");
	SYM(genre, "tag_genre");
	SYM(year, "tag_year");
	SYM(track, "tag_track");
	SYM(set_title, "tag_set_title");
	SYM(set_artist, "tag_set_artist");
	SYM(set_album, "tag_set_album");
	SYM(set_comment, "tag_set_comment");
	SYM(set_genre, "tag_set_genre");
	SYM(set_year, "tag_set_year");
	SYM(set_track, "tag_set_track");
	SYM(length, "audioproperties_length");
	SYM(bitrate, "audioproperties_bitrate");
	SYM(samplerate, "audioproperties_samplerate");
	SYM(channels, "audioproperties_channels");
	SYM(free_strings, "tag_free_strings");
#undef SYM
	if (!ok) {
		dlclose(lib);
		return 0;
	}
	tl.lib = lib;
	return 1;
}

static void take(char *out, size_t n, const char *s)
{
	snprintf(out, n, "%s", s ? s : "");
}

int tags_read(const char *path, Tags *t)
{
	memset(t, 0, sizeof *t);
	if (!tags_available())
		return 0;
	void *f = tl.file_new(path);
	if (!f)
		return 0;
	void *tag = tl.file_is_valid(f) ? tl.file_tag(f) : NULL;
	if (tag) {
		take(t->title, sizeof t->title, tl.title(tag));
		take(t->artist, sizeof t->artist, tl.artist(tag));
		take(t->album, sizeof t->album, tl.album(tag));
		take(t->comment, sizeof t->comment, tl.comment(tag));
		take(t->genre, sizeof t->genre, tl.genre(tag));
		t->year = tl.year(tag);
		t->track = tl.track(tag);
		const void *ap = tl.file_audio(f);
		if (ap) {
			t->seconds = tl.length(ap);
			t->kbps = tl.bitrate(ap);
			t->hz = tl.samplerate(ap);
			t->channels = tl.channels(ap);
		}
		tl.free_strings();
	}
	tl.file_free(f);
	return tag != NULL;
}

/* a tag set only when it's another: what was read of it may be the beginning of a longer one */
static void put(void *tag, char *(*get)(const void *), void (*set)(void *, const char *), const char *want, size_t n)
{
	char now[sizeof ((Tags *)0)->comment];
	take(now, n, get(tag));
	if (strcmp(now, want))
		set(tag, want);
}

int tags_write(const char *path, const Tags *t)
{
	if (!tags_available())
		return -1;
	void *f = tl.file_new(path);
	if (!f)
		return -1;
	void *tag = tl.file_is_valid(f) ? tl.file_tag(f) : NULL;
	int ok = 0;
	if (tag) {
		put(tag, tl.title, tl.set_title, t->title, sizeof t->title);
		put(tag, tl.artist, tl.set_artist, t->artist, sizeof t->artist);
		put(tag, tl.album, tl.set_album, t->album, sizeof t->album);
		put(tag, tl.comment, tl.set_comment, t->comment, sizeof t->comment);
		put(tag, tl.genre, tl.set_genre, t->genre, sizeof t->genre);
		if (tl.year(tag) != t->year)   /* (a whole date may be there, of which this is the year) */
			tl.set_year(tag, t->year);
		if (tl.track(tag) != t->track)
			tl.set_track(tag, t->track);
		ok = tl.file_save(f) != 0;
		tl.free_strings();
	}
	tl.file_free(f);
	return ok ? 0 : -1;
}
