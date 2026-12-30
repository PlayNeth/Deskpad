/* Archives: opening, extracting and making zip, 7z, rar, tar and the other kinds, with the usual tools doing the
 * work (7-Zip, tar, bsdtar, unrar and the compressors). backend.c knows the kinds and the tools' commands and reads
 * their listings; progress.c shows how far a tool is (common/job.c runs it); main.c is the window, its dialogs and what Explorer's
 * menu starts. */
#ifndef DESKPAD_ARCHIVE_H
#define DESKPAD_ARCHIVE_H
#include "job.h"
#include "ui.h"

#include <limits.h>
#include <stddef.h>
#include <stdio.h>
#include <time.h>

/* the kinds, as far as what can be done with them goes */
enum {
	K_NONE,     /* (by its name, not an archive: the tools are asked anyway) */
	K_ZIP,      /* zip and what's a zip inside (jar, apk...) */
	K_7Z,
	K_RAR,
	K_TAR,      /* tar, alone or compressed (comp: 0, or the compressor's letter for tar: z j J Z...) */
	K_SINGLE,   /* one file compressed: .gz .bz2 .xz .zst .lz4 .lzma */
	K_OTHER,    /* read only: iso, cab, rpm, deb, arj, lzh, cpio, wim... */
};
enum { B_NONE = -1, B_7Z, B_TAR, B_BSDTAR, B_UNRAR, B_SINGLE };

typedef struct {
	char *path;            /* inside the archive: "docs/a.txt" (no "./" before, no "/" after) */
	char *raw;             /* as the tool names it ("./docs/a.txt"), when that's not the same; else NULL */
	int dir, enc;
	long long size, packed;   /* (-1: not told) */
	time_t mtime;          /* (0: not told) */
} AEntry;

typedef struct {
	char file[PATH_MAX];
	int kind, comp, backend;
	AEntry *e;
	int n, cap;
	int has_enc;           /* something in it needs the password */
	char password[256];
	char charset[16];      /* a ZIP's names' code page, when they're in one (read by bsdtar then); "": UTF-8 */
} Archive;

/* ---------- backend.c ---------- */
int arc_kind(const char *name, int *comp);
const char *arc_strip_ext(const char *name, char *out, size_t n);   /* "a.tar.gz" -> "a" */
int arc_backend(int kind);                 /* the tool that reads this kind here; B_NONE: none installed */
const char *arc_tool(int backend);         /* its program ("7zz"); NULL: not installed */
int arc_can_change(const Archive *a);      /* files can be added to it and deleted from it */
void arc_free(Archive *a);                 /* (its entries) */
/* the commands: argv, malloc'd (argv_free). listfile: the names wanted, as arc_list_name writes them (NULL:
   everything) */
char **arc_list_cmd(const Archive *a);
char **arc_extract_cmd(const Archive *a, const char *dest, const char *listfile);
char **arc_test_cmd(const Archive *a);
char **arc_delete_cmd(const Archive *a, const char *listfile);
char **arc_add_cmd(const Archive *a, char *const *names, int n);   /* (whole paths, or names from where it's run) */
/* a new archive at `out` (written under another name first: the kind is said, not read from the name); the
   paths' last parts are what's stored. level 0..3: store, fast, normal, best. NULL: no tool here makes this kind */
char **arc_create_cmd(const char *out, int kind, int comp, int level, const char *password, int enc_names,
                      char *const *paths, int n);
/* one name put in a listfile, as this archive's tool takes it: literally, wildcards and all. -1: it can't be (unrar
   with a * or ? in it) */
int arc_list_name(FILE *f, const Archive *a, const char *name);
/* a listing read (the tool's whole output): 0, the entries in a; -1: a name in it broke its line, so it can't be
   trusted */
int arc_parse(Archive *a, const char *out);
int arc_wants_password(const char *log);   /* (what the tool said: the password is missing or wrong) */
/* for a single compressed file: the program, and the name inside */
const char *arc_single_tool(const char *file);

/* ---------- zipnames.c ---------- */
/* the code pages old ZIPs' names come in: iconv's name, and what it's called in the View menu */
typedef struct { const char *name, *label; } ZipCharset;
#define NZIP_CHARSETS 6
extern const ZipCharset zip_charsets[NZIP_CHARSETS];
/* a ZIP whose names (some, unmarked) aren't UTF-8: 1, and the code page they read best in; 0: they're all UTF-8 */
int zip_guess_charset(const char *file, char *cs, size_t csn);
int utf8_valid(const unsigned char *s, size_t n);

/* ---------- progress.c ---------- */
/* the progress window: what's being done, to what, which way the files go; total lines expected (0: unknown, a moving bar) */
enum { WAY_NONE, WAY_OUT, WAY_IN };   /* (out of the archive, into it) */
void progress_open(UiWindow *owner, const char *title, const char *text, int way, int total, void (*cancel)(void));
/* how far it is known by the bytes the job has read or written, of so many (0: they aren't known, and nothing changes); its
   file is one inside the folder `in`, or with none, one whose path doesn't begin with `not` */
enum { BY_READ, BY_WRITTEN };
void progress_measure(const Job *j, int by, long long total, const char *in, const char *not);
void progress_ended(void);   /* (the job's gone; the window goes on to the next) */
void progress_step(const char *line);
void progress_close(void);

#endif
