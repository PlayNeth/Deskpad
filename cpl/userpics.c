/* Account pictures: the picture login screens and the like show for a user. Kept by AccountsService
 * (org.freedesktop.Accounts: SetIconFile copies the picture to /var/lib/AccountsService/icons; polkit lets you
 * change your own, and asks an administrator's password for someone else's), and your own also as ~/.face, for
 * the ones that look there (SDDM, LightDM's greeters). Without AccountsService: only your own, as ~/.face. */
#define _GNU_SOURCE
#include "cpl.h"
#include "icons.h"
#include "image.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define ACCOUNTS "org.freedesktop.Accounts"

static int user_object(const char *user, char *out, size_t n)
{
	sd_bus *b = bus_system();
	sd_bus_message *r = NULL;
	const char *path = NULL;
	int ok = b && sd_bus_call_method(b, ACCOUNTS, "/org/freedesktop/Accounts", ACCOUNTS, "FindUserByName", NULL, &r,
	                                 "s", user) >= 0 && sd_bus_message_read(r, "o", &path) >= 0;
	if (ok)
		snprintf(out, n, "%s", path);
	sd_bus_message_unref(r);
	return ok;
}

int userpic_service(void)
{
	char p[256];
	return user_object("root", p, sizeof p);
}

static int is_picture(const char *path)
{
	struct stat st;
	return *path && stat(path, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0 && access(path, R_OK) == 0;
}

int userpic_get(const char *user, const char *home, int me, char *out, size_t n)
{
	char obj[256];
	*out = 0;
	if (user_object(user, obj, sizeof obj) &&
	    bus_get_string(ACCOUNTS, obj, ACCOUNTS ".User", "IconFile", out, n) == 0 && is_picture(out))
		return 1;
	if (me && home) {   /* (no AccountsService, or it has none: ~/.face) */
		snprintf(out, n, "%s/.face", home);
		if (is_picture(out))
			return 1;
	}
	*out = 0;
	return 0;
}

/* a picture as an icon (the middle square of it), for lists: its name for icons_lookup; NULL when it can't
   be read */
const char *userpic_icon(const char *path)
{
	static char name[640];
	if (!path || !*path)
		return NULL;
	struct stat st;
	if (stat(path, &st) != 0)
		return NULL;
	/* (its time in the name: AccountsService keeps a user's picture at the same path whatever it is) */
	snprintf(name, sizeof name, "#face:%lld:%s", (long long)st.st_mtime, path);
	if (icons_lookup(name, 16))
		return name;
	Image img;
	if (image_load(path, &img) != 0)
		return NULL;
	int side = img.w < img.h ? img.w : img.h, x0 = (img.w - side) / 2, y0 = (img.h - side) / 2;
	uint32_t *sq = malloc(sizeof *sq * (size_t)side * (size_t)side);
	if (!sq) {
		free(img.px);
		return NULL;
	}
	for (int y = 0; y < side; y++)
		for (int x = 0; x < side; x++) {
			uint32_t p = img.px[(size_t)(y0 + y) * (size_t)img.w + (size_t)(x0 + x)], a = p >> 24;
			if (a && a < 255) {   /* (the icons want it straight, not premultiplied) */
				uint32_t r = ((p >> 16) & 0xff) * 255 / a;
				uint32_t g = ((p >> 8) & 0xff) * 255 / a;
				uint32_t b = (p & 0xff) * 255 / a;
				if (r > 255) r = 255;
				if (g > 255) g = 255;
				if (b > 255) b = 255;
				p = a << 24 | r << 16 | g << 8 | b;
			}
			sq[(size_t)y * (size_t)side + (size_t)x] = p;
		}
	free(img.px);
	static const int sizes[] = {16, 32, 48};
	for (int i = 0; i < 3; i++)
		icons_register(name, sizes[i], sq, side, side);
	free(sq);
	return name;
}

static int by_base(const void *a, const void *b)
{
	const char *x = strrchr((const char *)a, '/'), *y = strrchr((const char *)b, '/');
	return strcasecmp(x ? x + 1 : (const char *)a, y ? y + 1 : (const char *)b);
}

int userpic_stock(char (*out)[512], int max)
{
	static const char *const dirs[] = {"/usr/share/pixmaps/faces", "/usr/share/plasma/avatars",
	                                   "/usr/share/sddm/faces", "/usr/share/deskpad/faces"};
	static const char *const exts[] = {".png", ".jpg", ".jpeg", NULL};
	int n = 0;
	for (size_t d = 0; d < sizeof dirs / sizeof *dirs; d++) {
		DIR *dir = opendir(dirs[d]);
		struct dirent *de;
		while (dir && (de = readdir(dir)) && n < max) {
			if (de->d_name[0] == '.' || !file_has_ext(de->d_name, exts))
				continue;
			snprintf(out[n], 512, "%s/%s", dirs[d], de->d_name);
			if (is_picture(out[n]))
				n++;
		}
		if (dir)
			closedir(dir);
	}
	qsort(out, (size_t)n, sizeof *out, by_base);
	return n;
}

/* ~/.face: a copy of the picture (none: removed) */
static int copy_face(const char *home, const char *path)
{
	char face[1024];
	snprintf(face, sizeof face, "%s/.face", home);
	if (!path || !*path)
		return unlink(face) == 0 || access(face, F_OK) != 0 ? 0 : -1;
	FILE *in = fopen(path, "rb");
	if (!in)
		return -1;
	char tmp[1100];
	snprintf(tmp, sizeof tmp, "%s.new", face);
	FILE *o = fopen(tmp, "wb");
	char buf[65536];
	size_t k;
	int ok = o != NULL;
	while (ok && (k = fread(buf, 1, sizeof buf, in)) > 0)
		ok = fwrite(buf, 1, k, o) == k;
	fclose(in);
	if (o && fclose(o) != 0)
		ok = 0;
	if (ok && rename(tmp, face) == 0)
		return 0;
	unlink(tmp);
	return -1;
}

int userpic_set(const char *user, const char *home, int me, const char *path,
                void (*done)(const char *error, void *arg), void *arg)
{
	if (me && home && copy_face(home, path) != 0 && !userpic_service())
		return -1;
	char obj[256];
	if (!user_object(user, obj, sizeof obj)) {
		if (!me)
			return -1;
		done(NULL, arg);   /* (~/.face was all there is) */
		return 0;
	}
	return bus_call_async(ACCOUNTS, obj, ACCOUNTS ".User", "SetIconFile", done, arg, "s", path ? path : "");
}
