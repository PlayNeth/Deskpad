/* What's deleted, put in the Recycle Bin: freedesktop.org's Trash, the user's own or that of the disk it's on. */
#define _GNU_SOURCE
#include "trash.h"
#include "config.h"
#include "util.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <sys/stat.h>
#include <unistd.h>

/* the top of the file system a path is on (its mount point): up from it while the device stays the same */
static int topdir_of(const char *path, char *out, size_t n, dev_t dev)
{
	char p[4096];
	if (!realpath(path, p))
		return -1;
	for (;;) {
		char *slash = strrchr(p, '/');
		if (!slash || slash == p) {   /* (up to the root) */
			struct stat st;
			if (stat("/", &st) == 0 && st.st_dev == dev)
				snprintf(p, sizeof p, "/");
			break;
		}
		*slash = 0;
		struct stat st;
		if (stat(p, &st) != 0 || st.st_dev != dev) {
			*slash = '/';
			break;
		}
	}
	snprintf(out, n, "%s", p);
	return 0;
}

/* A disk's Trash may be root's to begin with (a FAT or NTFS disk mounted without our uid: everything on it is),
 * and then others may be able to write in it too. Its files and info folders have to be folders: a link put in
 * their place would send what's thrown away somewhere else, and have Empty Recycle Bin empty that place. */
int trash_linked(const char *trash)
{
	static const char *const sub[] = {"files", "info"};
	for (int i = 0; i < 2; i++) {
		char p[4300];
		struct stat st;
		snprintf(p, sizeof p, "%s/%s", trash, sub[i]);
		if (lstat(p, &st) == 0 && !S_ISDIR(st.st_mode))
			return 1;
	}
	return 0;
}

/* the Trash for a file on another disk (the spec's): $topdir/.Trash/$uid if the administrator made
 * $topdir/.Trash (sticky, not a link), else $topdir/.Trash-$uid; 0 and its folder in out */
static int disk_trash(const char *path, dev_t dev, char *out, size_t n, char *top, size_t tn)
{
	char parent[4096];
	snprintf(parent, sizeof parent, "%s", path);
	char *slash = strrchr(parent, '/');
	if (slash)
		*(slash == parent ? slash + 1 : slash) = 0;
	if (topdir_of(slash ? parent : ".", top, tn, dev) != 0)
		return -1;
	const char *t = strcmp(top, "/") ? top : "";
	char shared[4200];
	struct stat st;
	snprintf(shared, sizeof shared, "%s/.Trash", t);
	if (lstat(shared, &st) == 0 && S_ISDIR(st.st_mode) && (st.st_mode & S_ISVTX)) {
		int k = snprintf(out, n, "%s/.Trash/%u", t, (unsigned)getuid());
		if (k > 0 && (size_t)k < n && (mkdir(out, 0700) == 0 || errno == EEXIST) &&
		    lstat(out, &st) == 0 && S_ISDIR(st.st_mode) && st.st_uid == getuid() && !trash_linked(out))
			return 0;
	}
	int k = snprintf(out, n, "%s/.Trash-%u", t, (unsigned)getuid());
	if (k < 0 || (size_t)k >= n)
		return -1;
	if (mkdir(out, 0700) != 0 && errno != EEXIST)
		return -1;
	if (lstat(out, &st) != 0 || !S_ISDIR(st.st_mode) ||
	    (st.st_uid != getuid() && !(st.st_uid == 0 && access(out, R_OK | W_OK | X_OK) == 0)) || trash_linked(out))
		return -1;   /* (someone else's, or a link: not to be trusted) */
	return 0;
}

int file_trash(const char *path, char *where, size_t wn)
{
	char trash[4096], files[4200], info[4200], top[4096] = "";
	config_data_path(trash, sizeof trash, "Trash");
	/* (a file on another disk goes to that disk's own Trash: moving it home would be a copy) */
	struct stat fst, hst;
	if (lstat(path, &fst) != 0)
		return -1;
	if (config_make_dirs(trash, 0700, 0700) == 0 && stat(trash, &hst) == 0 && hst.st_dev != fst.st_dev &&
	    disk_trash(path, fst.st_dev, trash, sizeof trash, top, sizeof top) != 0) {
		errno = EXDEV;
		return -1;
	}
	snprintf(files, sizeof files, "%s/files", trash);
	snprintf(info, sizeof info, "%s/info", trash);
	if (config_make_dirs(files, 0700, 0700) || config_make_dirs(info, 0700, 0700))
		return -1;
	const char *base = path_name(path);
	char abs[4096], esc[12288], date[32], pdir[4096], rdir[4096];
	snprintf(pdir, sizeof pdir, "%.*s", (int)(base - path), path);
	if (!*pdir)
		snprintf(pdir, sizeof pdir, ".");
	struct stat pst;
	if (stat(pdir, &pst) == 0 && stat(files, &hst) == 0 && pst.st_dev == hst.st_dev && pst.st_ino == hst.st_ino) {
		if (where)
			snprintf(where, wn, "%s", path);
		return 0;   /* (it's there already, with its record) */
	}
	/* a free name in both folders: the .trashinfo is made first, exclusively, to claim it */
	char name[1024], ipath[5400], fpath[5400];
	int fd = -1, bl = (int)strlen(base);
	if (bl > NAME_MAX - 15)   /* (room for ".9999" and ".trashinfo": its own name is in the record. Whole characters) */
		for (bl = NAME_MAX - 15; bl > 1 && ((unsigned char)base[bl] & 0xc0) == 0x80;)
			bl--;
	for (int k = 1; k < 10000 && fd < 0; k++) {
		if (k == 1)
			snprintf(name, sizeof name, "%.*s", bl, base);
		else
			snprintf(name, sizeof name, "%.*s.%d", bl, base, k);
		snprintf(ipath, sizeof ipath, "%s/%s.trashinfo", info, name);
		snprintf(fpath, sizeof fpath, "%s/%s", files, name);
		if (lstat(fpath, &hst) == 0)
			continue;
		fd = open(ipath, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
		if (fd < 0 && errno != EEXIST)
			return -1;
	}
	if (fd < 0)
		return -1;
	/* its own absolute path: the folder it's in resolved, then its name (a link is the link, not where it
	 * points) */
	if (!realpath(pdir, rdir) || snprintf(abs, sizeof abs, "%s/%s", strcmp(rdir, "/") ? rdir : "", base) >= (int)sizeof abs) {
		close(fd);
		unlink(ipath);
		return -1;
	}
	/* (in a disk's own Trash, the path is from the top of that disk) */
	const char *rel = abs;
	size_t tl = strlen(top);
	if (*top && strcmp(top, "/") && !strncmp(abs, top, tl) && abs[tl] == '/')
		rel = abs + tl + 1;
	url_escape(rel, esc, sizeof esc, "");
	time_t now = time(NULL);
	struct tm tm;
	localtime_r(&now, &tm);
	strftime(date, sizeof date, "%Y-%m-%dT%H:%M:%S", &tm);
	int written = dprintf(fd, "[Trash Info]\nPath=%s\nDeletionDate=%s\n", esc, date) >= 0, err = errno;
	if (close(fd) != 0 && written)
		written = 0, err = errno;
	if (!written) {
		unlink(ipath);
		errno = err;
		return -1;
	}
	if (rename(path, fpath) != 0) {
		int err = errno;
		unlink(ipath);
		errno = err;   /* (the caller offers deleting for good) */
		return -1;
	}
	if (where)
		snprintf(where, wn, "%s", fpath);
	return 0;
}
