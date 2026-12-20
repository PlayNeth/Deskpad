/* The kinds of archive, the tools that read and write them, their commands, and their listings read. */
#define _GNU_SOURCE
#include "archive.h"

#include <ctype.h>
#include <langinfo.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

/* ---------- the kinds, by name ---------- */

static const struct { const char *ext; int kind, comp; } exts[] = {
    /* (the longer endings first: ".tar.gz" before ".gz") */
    {".tar.gz", K_TAR, 'z'}, {".tar.bz2", K_TAR, 'j'}, {".tar.xz", K_TAR, 'J'}, {".tar.zst", K_TAR, 'Z'},
    {".tar.lz4", K_TAR, '4'}, {".tar.lzma", K_TAR, 'a'}, {".tar.lz", K_TAR, 'l'}, {".tar.Z", K_TAR, 'C'},
    {".tgz", K_TAR, 'z'}, {".tbz2", K_TAR, 'j'}, {".tbz", K_TAR, 'j'}, {".txz", K_TAR, 'J'}, {".tzst", K_TAR, 'Z'},
    {".tar", K_TAR, 0},
    {".zip", K_ZIP, 0}, {".jar", K_ZIP, 0}, {".apk", K_ZIP, 0}, {".xpi", K_ZIP, 0}, {".cbz", K_ZIP, 0},
    {".7z", K_7Z, 0}, {".rar", K_RAR, 0}, {".cbr", K_RAR, 0},
    {".iso", K_OTHER, 0}, {".cab", K_OTHER, 0}, {".rpm", K_OTHER, 0}, {".deb", K_OTHER, 0}, {".arj", K_OTHER, 0},
    {".lzh", K_OTHER, 0}, {".lha", K_OTHER, 0}, {".cpio", K_OTHER, 0}, {".wim", K_OTHER, 0}, {".xar", K_OTHER, 0},
    {".ar", K_OTHER, 0}, {".a", K_OTHER, 0}, {".cb7", K_7Z, 0},
    {".gz", K_SINGLE, 0}, {".bz2", K_SINGLE, 0}, {".xz", K_SINGLE, 0}, {".zst", K_SINGLE, 0}, {".lz4", K_SINGLE, 0},
    {".lzma", K_SINGLE, 0},
};
#define NEXTS (sizeof exts / sizeof *exts)

static int ext_of(const char *name)
{
	size_t n = strlen(name);
	for (size_t i = 0; i < NEXTS; i++) {
		size_t l = strlen(exts[i].ext);
		if (n > l && !strcasecmp(name + n - l, exts[i].ext))
			return (int)i;
	}
	return -1;
}

int arc_kind(const char *name, int *comp)
{
	int i = ext_of(name);
	if (comp)
		*comp = i < 0 ? 0 : exts[i].comp;
	return i < 0 ? K_NONE : exts[i].kind;
}

const char *arc_strip_ext(const char *name, char *out, size_t n)
{
	int i = ext_of(name);
	size_t len = strlen(name) - (i < 0 ? 0 : strlen(exts[i].ext));
	if (i < 0) {   /* (not an archive's ending: whatever ending it has) */
		const char *dot = strrchr(name, '.');
		if (dot && dot != name)
			len = (size_t)(dot - name);
	}
	snprintf(out, n, "%.*s", (int)len, name);
	return out;
}

/* ---------- the tools ---------- */

static int in_path(const char *prog)
{
	const char *path = getenv("PATH");
	char dirs[4096], p[4400];
	snprintf(dirs, sizeof dirs, "%s", path && *path ? path : "/usr/local/bin:/usr/bin:/bin");
	for (char *save = NULL, *d = strtok_r(dirs, ":", &save); d; d = strtok_r(NULL, ":", &save)) {
		snprintf(p, sizeof p, "%s/%s", d, prog);
		if (access(p, X_OK) == 0)
			return 1;
	}
	return 0;
}

/* GNU tar or not (bsdtar under tar's name has other switches, and lists another way: it's used as bsdtar then) */
static int tar_is_gnu(void)
{
	FILE *f = popen("tar --version 2>/dev/null", "r");
	char line[200] = "";
	if (f) {
		if (!fgets(line, sizeof line, f))
			line[0] = 0;
		pclose(f);
	}
	return strstr(line, "GNU") != NULL;
}

const char *arc_tool(int backend)
{
	static const char *sevenz, *tar, *bsdtar, *unrar;
	static int looked;
	if (!looked) {
		looked = 1;
		static const char *const z[] = {"7zz", "7z", "7za", "7zr"};
		for (int i = 0; i < 4 && !sevenz; i++)
			if (in_path(z[i]))
				sevenz = z[i];
		if (in_path("bsdtar"))
			bsdtar = "bsdtar";
		if (in_path("tar")) {
			if (tar_is_gnu())
				tar = "tar";
			else if (!bsdtar)
				bsdtar = "tar";
		}
		if (in_path("unrar"))
			unrar = "unrar";
	}
	switch (backend) {
	case B_7Z: return sevenz;
	case B_TAR: return tar;
	case B_BSDTAR: return bsdtar;
	case B_UNRAR: return unrar;
	}
	return NULL;
}

int arc_backend(int kind)
{
	static const int order[][3] = {
	    [K_NONE] = {B_7Z, B_BSDTAR, B_NONE},  [K_ZIP] = {B_7Z, B_BSDTAR, B_NONE}, [K_7Z] = {B_7Z, B_BSDTAR, B_NONE},
	    [K_RAR] = {B_UNRAR, B_7Z, B_BSDTAR},  [K_TAR] = {B_TAR, B_BSDTAR, B_NONE}, [K_OTHER] = {B_7Z, B_BSDTAR, B_NONE},
	};
	if (kind == K_SINGLE)
		return B_SINGLE;
	for (int i = 0; i < 3; i++)
		if (order[kind][i] != B_NONE && arc_tool(order[kind][i]))
			return order[kind][i];
	return B_NONE;
}

int arc_can_change(const Archive *a)
{
	return (a->kind == K_ZIP || a->kind == K_7Z) && arc_tool(B_7Z) != NULL;
}

static const struct { const char *ext, *tool; } singles[] = {
    {".gz", "gzip"}, {".bz2", "bzip2"}, {".xz", "xz"}, {".zst", "zstd"}, {".lz4", "lz4"}, {".lzma", "xz"},
};

const char *arc_single_tool(const char *file)
{
	size_t n = strlen(file);
	for (size_t i = 0; i < sizeof singles / sizeof *singles; i++) {
		size_t l = strlen(singles[i].ext);
		if (n > l && !strcasecmp(file + n - l, singles[i].ext))
			return in_path(singles[i].tool) ? singles[i].tool : NULL;
	}
	return NULL;
}

void arc_free(Archive *a)
{
	for (int i = 0; i < a->n; i++) {
		free(a->e[i].path);
		free(a->e[i].raw);
	}
	free(a->e);
	a->e = NULL;
	a->n = a->cap = a->has_enc = 0;
}

/* ---------- commands ---------- */

typedef struct { char **v; int n, cap, bad; } Args;

static void arg(Args *a, const char *fmt, ...)
{
	if (a->n + 2 > a->cap) {
		int c = a->cap ? a->cap * 2 : 16;
		char **nv = realloc(a->v, (size_t)c * sizeof *nv);
		if (!nv) {
			a->bad = 1;
			return;
		}
		a->v = nv, a->cap = c;
	}
	va_list ap;
	va_start(ap, fmt);
	char *s = NULL;
	if (vasprintf(&s, fmt, ap) < 0)
		s = NULL;
	va_end(ap);
	if (!s) {
		a->bad = 1;
		return;
	}
	a->v[a->n++] = s;
	a->v[a->n] = NULL;
}

static char **args_done(Args *a)
{
	if (a->bad || !a->n) {
		argv_free(a->v);
		return NULL;
	}
	return a->v;
}

/* 7-Zip's switches every command has: yes to its questions, names in UTF-8, the password (reading: an empty one
   given when there's none, so it fails instead of asking; writing: none then, an empty one would be asked for) */
static void sevenz_common(Args *g, const Archive *a, int reading)
{
	arg(g, "-y");
	arg(g, "-sccUTF-8");
	arg(g, "-scsUTF-8");
	if (reading || *a->password)
		arg(g, "-p%s", a->password);
}

/* bsdtar, and for a ZIP in a code page, that code page; the names come out in the locale's, so in UTF-8 when the
   locale's isn't (a name a C locale can't hold would stop it) */
static void bsdtar_head(Args *g, const Archive *a, const char *t)
{
	if (*a->charset && strcmp(nl_langinfo(CODESET), "UTF-8"))
		arg(g, "env"), arg(g, "LC_CTYPE=C.UTF-8"), arg(g, "LC_ALL=");
	arg(g, "%s", t);
	if (*a->charset)
		arg(g, "--options"), arg(g, "hdrcharset=%s", a->charset);
}

char **arc_list_cmd(const Archive *a)
{
	Args g = {0};
	const char *t = arc_tool(a->backend);
	switch (a->backend) {
	case B_7Z:
		arg(&g, "%s", t), arg(&g, "l"), arg(&g, "-slt"), arg(&g, "-ba");
		sevenz_common(&g, a, 1);
		arg(&g, "--"), arg(&g, "%s", a->file);
		break;
	case B_TAR:
		/* (names escaped as C escapes them, as bsdtar does of itself: one with a line break stays on its line) */
		arg(&g, "%s", t), arg(&g, "--numeric-owner"), arg(&g, "--quoting-style=escape"), arg(&g, "-tvf");
		arg(&g, "%s", a->file);
		break;
	case B_BSDTAR:
		bsdtar_head(&g, a, t), arg(&g, "--numeric-owner");
		if (*a->password)
			arg(&g, "--passphrase"), arg(&g, "%s", a->password);
		arg(&g, "-tvf"), arg(&g, "%s", a->file);
		break;
	case B_UNRAR:
		arg(&g, "%s", t), arg(&g, "lt"), arg(&g, "-p%s", *a->password ? a->password : "-"), arg(&g, "--");
		arg(&g, "%s", a->file);
		break;
	}
	return args_done(&g);
}

char **arc_extract_cmd(const Archive *a, const char *dest, const char *listfile)
{
	Args g = {0};
	const char *t = arc_tool(a->backend);
	switch (a->backend) {
	case B_7Z:
		arg(&g, "%s", t), arg(&g, "x");
		sevenz_common(&g, a, 1);
		arg(&g, "-bb1"), arg(&g, "-bsp0"), arg(&g, "-o%s", dest);
		if (listfile)
			arg(&g, "-spd"), arg(&g, "-i@%s", listfile);   /* (the names as they are: a file called * is that one) */
		arg(&g, "--"), arg(&g, "%s", a->file);
		break;
	case B_TAR:
		arg(&g, "%s", t), arg(&g, "-xvf"), arg(&g, "%s", a->file), arg(&g, "-C"), arg(&g, "%s", dest);
		arg(&g, "--no-same-owner");
		if (listfile)
			arg(&g, "--no-wildcards"), arg(&g, "--null"), arg(&g, "-T"), arg(&g, "%s", listfile);
		break;
	case B_BSDTAR:
		bsdtar_head(&g, a, t);
		if (*a->password)
			arg(&g, "--passphrase"), arg(&g, "%s", a->password);
		arg(&g, "-xvf"), arg(&g, "%s", a->file), arg(&g, "-C"), arg(&g, "%s", dest), arg(&g, "--no-same-owner");
		if (listfile)   /* (its patterns' * ? [ \\ escaped in the list: see arc_list_name) */
			arg(&g, "--null"), arg(&g, "-T"), arg(&g, "%s", listfile);
		break;
	case B_UNRAR:
		arg(&g, "%s", t), arg(&g, "x"), arg(&g, "-y"), arg(&g, "-o+"), arg(&g, "-p%s", *a->password ? a->password : "-");
		arg(&g, "--"), arg(&g, "%s", a->file);
		if (listfile)
			arg(&g, "@%s", listfile);
		arg(&g, "%s/", dest);
		break;
	case B_SINGLE: {
		const char *st = arc_single_tool(a->file);
		if (st)
			arg(&g, "%s", st), arg(&g, "-dc"), arg(&g, "--"), arg(&g, "%s", a->file);
		break;
	}
	}
	return args_done(&g);
}

char **arc_test_cmd(const Archive *a)
{
	Args g = {0};
	const char *t = arc_tool(a->backend);
	switch (a->backend) {
	case B_7Z:
		arg(&g, "%s", t), arg(&g, "t");
		sevenz_common(&g, a, 1);
		arg(&g, "-bb1"), arg(&g, "-bsp0"), arg(&g, "--"), arg(&g, "%s", a->file);
		break;
	case B_TAR:   /* (read to its end: a damaged one stops with an error) */
		arg(&g, "%s", t), arg(&g, "-tf"), arg(&g, "%s", a->file);
		break;
	case B_BSDTAR:
		bsdtar_head(&g, a, t);
		if (*a->password)
			arg(&g, "--passphrase"), arg(&g, "%s", a->password);
		arg(&g, "-xOf"), arg(&g, "%s", a->file);   /* (every file read, written nowhere) */
		break;
	case B_UNRAR:
		arg(&g, "%s", t), arg(&g, "t"), arg(&g, "-p%s", *a->password ? a->password : "-"), arg(&g, "--");
		arg(&g, "%s", a->file);
		break;
	case B_SINGLE: {
		const char *st = arc_single_tool(a->file);
		if (st)
			arg(&g, "%s", st), arg(&g, "-t"), arg(&g, "--"), arg(&g, "%s", a->file);
		break;
	}
	}
	return args_done(&g);
}

char **arc_delete_cmd(const Archive *a, const char *listfile)
{
	Args g = {0};
	if (!arc_can_change(a))
		return NULL;
	arg(&g, "%s", arc_tool(B_7Z)), arg(&g, "d");
	sevenz_common(&g, a, 0);
	arg(&g, "-bsp0"), arg(&g, "-spd"), arg(&g, "-i@%s", listfile), arg(&g, "--"), arg(&g, "%s", a->file);
	return args_done(&g);
}

char **arc_add_cmd(const Archive *a, char *const *names, int n)
{
	Args g = {0};
	if (!arc_can_change(a))
		return NULL;
	arg(&g, "%s", arc_tool(B_7Z)), arg(&g, "a");
	sevenz_common(&g, a, 0);
	arg(&g, "-bb1"), arg(&g, "-bsp0"), arg(&g, "-t%s", a->kind == K_ZIP ? "zip" : "7z");
	arg(&g, "--"), arg(&g, "%s", a->file);
	for (int i = 0; i < n; i++)
		arg(&g, "%s", names[i]);
	return args_done(&g);
}

/* a path's folder and last part ("/a/b/c" -> "/a/b", "c") */
static void split(const char *path, char *dir, size_t dn, const char **base)
{
	const char *s = strrchr(path, '/');
	if (!s) {
		snprintf(dir, dn, ".");
		*base = path;
	} else {
		snprintf(dir, dn, "%.*s", s == path ? 1 : (int)(s - path), path);
		*base = s + 1;
	}
}

char **arc_create_cmd(const char *out, int kind, int comp, int level, const char *password, int enc_names,
                      char *const *paths, int n)
{
	Args g = {0};
	const char *z = arc_tool(B_7Z), *tar = arc_tool(B_TAR), *bsd = arc_tool(B_BSDTAR);
	if ((kind == K_ZIP || kind == K_7Z) && z) {
		static const int mx[4] = {0, 1, 5, 9};
		arg(&g, "%s", z), arg(&g, "a"), arg(&g, "-y"), arg(&g, "-sccUTF-8"), arg(&g, "-bb1"), arg(&g, "-bsp0");
		arg(&g, "-t%s", kind == K_ZIP ? "zip" : "7z"), arg(&g, "-mx=%d", mx[level & 3]);
		if (password && *password) {
			arg(&g, "-p%s", password);
			if (kind == K_7Z && enc_names)
				arg(&g, "-mhe=on");
		}
		arg(&g, "--"), arg(&g, "%s", out);
		for (int i = 0; i < n; i++)
			arg(&g, "%s", paths[i]);   /* (given whole: 7-Zip stores each from its last part on) */
		return args_done(&g);
	}
	if (password && *password)
		return NULL;   /* (only 7-Zip encrypts here) */
	if (kind == K_ZIP || kind == K_7Z || kind == K_TAR) {
		const char *t = kind == K_TAR && tar ? tar : bsd;
		if (!t)
			return NULL;
		arg(&g, "%s", t);
		if (kind != K_TAR)
			arg(&g, "--format"), arg(&g, "%s", kind == K_ZIP ? "zip" : "7zip");
		else
			switch (comp) {
			case 'z': arg(&g, "-z"); break;
			case 'j': arg(&g, "-j"); break;
			case 'J': arg(&g, "-J"); break;
			case 'Z': arg(&g, "--zstd"); break;
			case '4': arg(&g, "--lz4"); break;
			case 'a': arg(&g, "--lzma"); break;
			case 'l': arg(&g, "--lzip"); break;
			case 'C': arg(&g, "-Z"); break;
			}
		arg(&g, "-cvf"), arg(&g, "%s", out);
		for (int i = 0; i < n; i++) {
			char dir[PATH_MAX];
			const char *base;
			split(paths[i], dir, sizeof dir, &base);
			arg(&g, "-C"), arg(&g, "%s", dir);
			arg(&g, "%s%s", *base == '-' || *base == '@' ? "./" : "", base);
		}
		return args_done(&g);
	}
	return NULL;
}

int arc_list_name(FILE *f, const Archive *a, const char *name)
{
	switch (a->backend) {
	case B_TAR:
		fprintf(f, "%s%c", name, 0);
		return 0;
	case B_BSDTAR:
		for (const char *s = name; *s; s++)
			fprintf(f, "%s%c", strchr("*?[]\\", *s) ? "\\" : "", *s);
		fputc(0, f);
		return 0;
	case B_UNRAR:
		if (strpbrk(name, "*?"))
			return -1;   /* (unrar has no way to take them as they are) */
		break;
	}
	if (strpbrk(name, "\r\n"))
		return -1;
	fprintf(f, "%s\n", name);
	return 0;
}

int arc_wants_password(const char *log)
{
	static const char *const says[] = {"Wrong password", "wrong password", "Cannot open encrypted archive",
	                                   "Enter password", "Passphrase required", "Incorrect passphrase",
	                                   "password is incorrect", "encrypted file"};
	for (size_t i = 0; log && i < sizeof says / sizeof *says; i++)
		if (strstr(log, says[i]))
			return 1;
	return 0;
}

/* ---------- listings ---------- */

static AEntry *entry_add(Archive *a, const char *path, size_t len)
{
	const char *raw = path;
	size_t rawlen = len;
	while (rawlen > 1 && raw[rawlen - 1] == '/')
		rawlen--;
	while (len > 1 && path[0] == '.' && path[1] == '/')   /* ("./a": a) */
		path += 2, len -= 2;
	while (len && path[0] == '/')
		path++, len--;
	while (len && path[len - 1] == '/')
		len--;
	if (!len || (len == 1 && path[0] == '.'))
		return NULL;
	if (a->n == a->cap) {
		int c = a->cap ? a->cap * 2 : 256;
		AEntry *ne = realloc(a->e, (size_t)c * sizeof *ne);
		if (!ne)
			return NULL;
		a->e = ne, a->cap = c;
	}
	AEntry *e = &a->e[a->n];
	memset(e, 0, sizeof *e);
	e->path = strndup(path, len);
	if (!e->path)
		return NULL;
	if (path != raw && !(e->raw = strndup(raw, rawlen))) {
		free(e->path);
		return NULL;
	}
	e->size = e->packed = -1;
	a->n++;
	return e;
}

static time_t when(int y, int mo, int d, int h, int mi, int s)
{
	struct tm tm = {.tm_year = y - 1900, .tm_mon = mo - 1, .tm_mday = d, .tm_hour = h, .tm_min = mi, .tm_sec = s,
	                .tm_isdst = -1};
	time_t t = mktime(&tm);
	return t == (time_t)-1 ? 0 : t;
}

static time_t when_iso(const char *s)   /* "2026-12-06 13:06:47..." (the seconds may be missing) */
{
	int y, mo, d, h = 0, mi = 0, sec = 0;
	if (sscanf(s, "%d-%d-%d %d:%d:%d", &y, &mo, &d, &h, &mi, &sec) < 3)
		return 0;
	return when(y, mo, d, h, mi, sec);
}

/* 7-Zip's -slt: "Key = value" lines, a blank one between files. -1: a name broke its line (7-Zip since 21 writes
   a line break in one as "_"; older ones as it is), so the list can't be trusted */
static int parse_7z(Archive *a, const char *out)
{
	AEntry *e = NULL;
	int in = 0, bad = 0;   /* (in: within a file's lines) */
	for (const char *p = out; *p;) {
		size_t l = strcspn(p, "\n");
		const char *eq = memmem(p, l, " = ", 3);
		if (l == 1 && *p == '\r')
			l = 0;
		if (in && l && (!eq || (eq - p == 4 && !memcmp(p, "Path", 4))))
			bad = 1;   /* (a line that isn't a key's, or a second name, before the blank line) */
		in = l && (in || (eq && eq - p == 4 && !memcmp(p, "Path", 4)));
		if (!l)
			e = NULL;
		else if (eq) {
			size_t kl = (size_t)(eq - p), vl = l - kl - 3;
			const char *v = eq + 3;
			if (vl && v[vl - 1] == '\r')
				vl--;
			if (kl == 4 && !memcmp(p, "Path", 4))
				e = entry_add(a, v, vl);
			else if (e && kl == 6 && !memcmp(p, "Folder", 6))
				e->dir |= *v == '+';
			else if (e && kl == 10 && !memcmp(p, "Attributes", 10))
				e->dir |= *v == 'D' || (vl > 1 && v[0] == ' ' && v[1] == 'd') || (vl > 2 && !memcmp(v, "D ", 2));
			else if (e && kl == 4 && !memcmp(p, "Size", 4) && vl)
				e->size = atoll(v);
			else if (e && kl == 11 && !memcmp(p, "Packed Size", 11) && vl)
				e->packed = atoll(v);
			else if (e && kl == 8 && !memcmp(p, "Modified", 8) && vl)
				e->mtime = when_iso(v);
			else if (e && kl == 9 && !memcmp(p, "Encrypted", 9) && *v == '+')
				e->enc = a->has_enc = 1;
		}
		p += strcspn(p, "\n");
		p += *p == '\n';
	}
	return bad ? -1 : 0;
}

/* a name as tar and bsdtar list it, its C escapes undone (\\n, \\\\, \\303...): malloc'd, its length in *len */
static char *unescape(const char *s, size_t n, size_t *len)
{
	char *out = malloc(n + 1), *o = out;
	if (!out)
		return NULL;
	for (const char *e = s + n; s < e; s++) {
		if (*s != '\\' || s + 1 >= e) {
			*o++ = *s;
			continue;
		}
		const char *c = strchr("abfnrtv", s[1]);
		if (c && s[1]) {
			*o++ = "\a\b\f\n\r\t\v"[c - "abfnrtv"];
			s++;
		} else if (s[1] >= '0' && s[1] <= '7') {
			int v = 0, k = 0;
			for (s++; k < 3 && s < e && *s >= '0' && *s <= '7'; k++, s++)
				v = v * 8 + (*s - '0');
			*o++ = (char)v;
			s--;
		} else
			*o++ = *++s;   /* (\\, and whatever else is escaped: itself) */
	}
	*o = 0;
	*len = (size_t)(o - out);
	return out;
}

static const char *skip_sp(const char *p)
{
	while (*p == ' ')
		p++;
	return p;
}

static const char *skip_word(const char *p)
{
	while (*p && *p != ' ' && *p != '\n')
		p++;
	return p;
}

/* tar -tv, GNU's ("-rw-r--r-- 0/0  6 2026-12-06 13:06 a.txt") and bsdtar's ("-rw-r--r--  0 0  0  6 Dec  6 13:06
   a.txt", an older file's time a year): the mode, the size, the date, the name after one space */
static void parse_tar(Archive *a, const char *out)
{
	static const char months[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
	time_t now = time(NULL);
	struct tm nowtm;
	localtime_r(&now, &nowtm);
	for (const char *p = out; *p;) {
		size_t l = strcspn(p, "\n");
		const char *end = p + l, *q = p;
		char type = *q;
		const char *next = end + (*end == '\n');
		if (l < 12 || !strchr("-dlhbcps", type) || !strchr("-r", q[1])) {
			p = next;
			continue;   /* (something the tool said, not a file) */
		}
		q = skip_sp(skip_word(q));
		const char *w2 = q, *w2e = skip_word(q);
		long long size = -1;
		time_t t = 0;
		int ok = 0;
		if (memchr(w2, '/', (size_t)(w2e - w2))) {   /* GNU: owner/group */
			q = skip_sp(w2e);
			size = strchr(q, ',') && strchr(q, ',') < skip_word(q) ? 0 : atoll(q);
			q = skip_sp(skip_word(q));
			if (strchr(q, ',') && strchr(q, ',') < skip_word(q))   /* (a device's "major, minor") */
				q = skip_sp(skip_word(q));
			int y, mo, d, h, mi;
			if (sscanf(q, "%d-%d-%d %d:%d", &y, &mo, &d, &h, &mi) == 5) {
				t = when(y, mo, d, h, mi, 0);
				q = skip_word(skip_sp(skip_word(q)));
				ok = 1;
			}
		} else {   /* bsdtar: links owner group size month day time-or-year */
			q = skip_sp(skip_word(skip_sp(skip_word(skip_sp(w2e)))));
			size = atoll(q);
			q = skip_sp(skip_word(q));
			char mon[4] = "";
			int d = 0;
			if (q + 3 <= end && sscanf(q, "%3s %d", mon, &d) == 2 && strstr(months, mon)) {
				int mo = (int)(strstr(months, mon) - months) / 3 + 1;
				q = skip_sp(skip_word(skip_sp(skip_word(q))));
				int h = 0, mi = 0, y = nowtm.tm_year + 1900;
				if (sscanf(q, "%d:%d", &h, &mi) == 2) {
					if (mo > nowtm.tm_mon + 1 || (mo == nowtm.tm_mon + 1 && d > nowtm.tm_mday + 1))
						y--;   /* (no year: within the last months, so not ahead of now) */
				} else
					y = atoi(q), h = mi = 0;
				t = when(y, mo, d, h, mi, 0);
				q = skip_word(q);
				ok = 1;
			}
		}
		if (ok && q < end && *q == ' ') {
			q++;
			size_t nl = (size_t)(end - q);
			const char *arrow = type == 'l' ? memmem(q, nl, " -> ", 4) : type == 'h' ? memmem(q, nl, " link to ", 9) : NULL;
			if (arrow)
				nl = (size_t)(arrow - q);
			size_t ul;
			char *name = unescape(q, nl, &ul);
			AEntry *e = name ? entry_add(a, name, ul) : NULL;
			free(name);
			if (e) {
				e->dir = type == 'd';
				e->size = e->dir ? 0 : size;
				e->mtime = t;
			}
		}
		p = next;
	}
}

/* unrar lt: "  Name: x", "  Type: File", "  Size: 20"... a blank line between files (-1: as parse_7z) */
static int parse_unrar(Archive *a, const char *out)
{
	AEntry *e = NULL;
	int in = 0, bad = 0;
	for (const char *p = out; *p;) {
		size_t l = strcspn(p, "\n");
		const char *k = skip_sp(p), *colon = memmem(k, l - (size_t)(k - p), ": ", 2);
		if (l == 1 && *p == '\r')
			l = 0;
		int name = colon && colon - k == 4 && !memcmp(k, "Name", 4);
		if (in && l && (!colon || name))
			bad = 1;
		in = l && (in || name);
		if (!l)
			e = NULL;
		else if (colon) {
			size_t kl = (size_t)(colon - k), vl = l - (size_t)(colon + 2 - p);
			const char *v = colon + 2;
			if (kl == 4 && !memcmp(k, "Name", 4))
				e = entry_add(a, v, vl);
			else if (e && kl == 4 && !memcmp(k, "Type", 4))
				e->dir = !strncmp(v, "Directory", 9);
			else if (e && kl == 4 && !memcmp(k, "Size", 4))
				e->size = atoll(v);
			else if (e && kl == 11 && !memcmp(k, "Packed size", 11))
				e->packed = atoll(v);
			else if (e && kl == 5 && !memcmp(k, "mtime", 5))
				e->mtime = when_iso(v);
			else if (e && kl == 5 && !memcmp(k, "Flags", 5) && memmem(v, vl, "encrypted", 9))
				e->enc = a->has_enc = 1;
		}
		p += strcspn(p, "\n");
		p += *p == '\n';
	}
	return bad ? -1 : 0;
}

int arc_parse(Archive *a, const char *out)
{
	arc_free(a);
	int r = 0;
	switch (a->backend) {
	case B_7Z: r = parse_7z(a, out); break;
	case B_TAR:
	case B_BSDTAR: parse_tar(a, out); break;
	case B_UNRAR: r = parse_unrar(a, out); break;
	}
	return r;
}
