/* Explorer's copies, moves, renames and Recycle Bin (its fs.c, all of it in reach) in a folder of the test's own: links
   that point nowhere, a folder into itself, names as long as they can be, a disk that fails halfway. Problems only. */
#define _GNU_SOURCE
#include "fs.c"

static int bad;
#define CHECK(c, what) check((c) != 0, __LINE__, what)

static void check(int ok, int line, const char *what)
{
	if (!ok)
		fprintf(stderr, "explorer.c:%d %s\n", line, what), bad = 1;
}

static int failing;   /* (readdir gives a few names, then an error) */
struct dirent *__real_readdir(DIR *d);
struct dirent *__wrap_readdir(DIR *d);
struct dirent *__wrap_readdir(DIR *d)
{
	static int n;
	if (failing && ++n > 3) {
		errno = EIO;
		return NULL;
	}
	return __real_readdir(d);
}

void undo_add(const char *a, const char *b) { (void)a, (void)b; }
void undo_begin(int k) { (void)k; }
void undo_end(void) {}

static void put(const char *path, const char *s)
{
	FILE *f = fopen(path, "w");
	if (f)
		fputs(s, f), fclose(f);
}

static int holds(const char *path, const char *s)
{
	char b[64] = "";
	FILE *f = fopen(path, "r");
	if (f)
		(void)!fread(b, 1, sizeof b - 1, f), fclose(f);
	return f && !strcmp(b, s);
}

static void waited(void)   /* (a copy goes on in a process of its own) */
{
	int st;
	if (child <= 0)
		return;
	waitpid(child, &st, 0);
	child = -1;
	close(child_fd), ui_unwatch(child_fd);
}

int main(int argc, char **argv)
{
	char root[1024], a[PATH_MAX], b[PATH_MAX], *one[] = {a};
	struct stat st;
	if (argc < 2 || chdir(argv[1]) != 0 || !getcwd(root, sizeof root))
		return 2;
	setenv("XDG_DATA_HOME", root, 1);
	int quiet = open("/dev/null", O_WRONLY), out = dup(1);
	dup2(quiet, 1);   /* (the copies say how far they are) */

	mkdir("s", 0755), mkdir("d", 0755);
	put("s/x", "new"), CHECK(symlink("/nowhere", "d/x") == 0, "no link could be made");
	snprintf(a, sizeof a, "%s/s/x", root), snprintf(b, sizeof b, "%s/d", root);
	fs_transfer(one, 1, b, 1, NULL, NULL, NULL, NULL), waited();
	CHECK(lstat("d/x", &st) == 0 && S_ISLNK(st.st_mode), "a link that points nowhere was moved over");

	mkdir("a", 0755), mkdir("a/sub", 0755), put("a/f", "f"), CHECK(symlink("a", "la") == 0, "no link could be made");
	snprintf(a, sizeof a, "%s/a", root), snprintf(b, sizeof b, "%s/la/sub", root);
	fs_transfer(one, 1, b, 0, NULL, NULL, NULL, NULL), waited();
	CHECK(access("a/sub/a/sub/a", F_OK) != 0, "a folder was copied into itself, through a link");

	char name[256];
	memset(name, 'n', 240), name[240] = 0;
	snprintf(a, sizeof a, "%s/s/%s", root, name), snprintf(b, sizeof b, "%s/d/%s", root, name);
	put(a, "new"), put(b, "old");
	CHECK(replace_one(a, b, 0) == 0 && holds(b, "new"), "a file of a very long name couldn't be replaced");

	memset(name, 'n', 252), name[252] = 0;
	snprintf(a, sizeof a, "%s/s/%s", root, name), put(a, "longer");
	CHECK(fs_trash(a) == 0 && access(a, F_OK) != 0, "a file of a very long name can't go to the Recycle Bin");
	char gone[5000];
	snprintf(gone, sizeof gone, "%s", fs_last_trashed());
	CHECK(fs_restore(gone) == 0 && holds(a, "longer"), "nor come back from it");

	snprintf(a, sizeof a, "%s/s/%s", root, "100%2d \xc3\xa7 #1.txt"), put(a, "doc");
	CHECK(fs_trash(a) == 0, "a name with % and accents can't go to the Recycle Bin");
	snprintf(gone, sizeof gone, "%s", fs_last_trashed());
	put(a, "another");   /* (one of its name there again) */
	fs_restore(gone);
	CHECK(holds(a, "another"), "one put back took the place of the one that's there now");

	char deep[PATH_MAX];
	size_t n = (size_t)snprintf(deep, sizeof deep, "%s/deep", root);
	mkdir(deep, 0755);
	for (int k = 0; k < 8; k++) {
		deep[n++] = '/';
		for (int i = 0; i < 100; i++)
			deep[n++] = '\xc3', deep[n++] = '\xa9';
		deep[n] = 0, mkdir(deep, 0755);
	}
	strcpy(deep + n, "/f"), put(deep, "deep");
	CHECK(fs_trash(deep) == 0, "a file far down can't go to the Recycle Bin");
	snprintf(gone, sizeof gone, "%s", fs_last_trashed());
	CHECK(fs_restore(gone) == 0 && holds(deep, "deep"), "nor come back where it was");

	mkdir("m", 0755);
	for (int i = 0; i < 9; i++)
		snprintf(a, sizeof a, "m/%d", i), put(a, "m");
	failing = 1;
	int r = copy_tree("m", "mcopy");
	failing = 0;
	CHECK(r != 0, "a folder that couldn't be read to its end counts as copied (moved, it'd be deleted)");
	dup2(out, 1);
	return bad;
}
