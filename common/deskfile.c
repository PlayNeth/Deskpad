/* A program's or a shortcut's .desktop file, its [Desktop Entry] read a key at a time. */
#include "deskfile.h"
#include "config.h"
#include "i18n.h"
#include "util.h"

#include <fcntl.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

int deskfile_open(DeskFile *d, const char *path)
{
	char lang[3][32];
	*d = (DeskFile){.f = fopen(path, "re")};
	if (!d->f)
		return 0;
	i18n_language_names(lang);
	for (int i = 0; i < 2; i++)
		snprintf(d->want[i], sizeof d->want[i], "Name[%s]", lang[i]);
	return 1;
}

int deskfile_next(DeskFile *d)
{
	while (getline(&d->line, &d->cap, d->f) >= 0) {   /* (a line whole, however long: a long Comment= can't make a key of its end) */
		char *s = trimmed(d->line);
		if (*s == '[') {
			d->in = !strcmp(s, "[Desktop Entry]");
			continue;
		}
		char *eq = strchr(s, '=');
		if (!d->in || !eq || *s == '#')
			continue;
		*eq = 0;
		d->key = trimmed(s), d->value = trimmed(eq + 1);
		if (strncmp(d->key, "Name", 4) || (d->key[4] && d->key[4] != '['))
			return 1;
		int rank = !d->key[4] ? 1 : !strcmp(d->key, d->want[0]) ? 3 : !strcmp(d->key, d->want[1]) ? 2 : 0;
		if (rank > d->rank) {
			d->rank = rank;
			deskfile_unescape(d->value);
			text_whole(d->name, sizeof d->name, d->value, strlen(d->value));
		}
	}
	free(d->line);
	fclose(d->f);
	d->line = NULL, d->f = NULL;
	return 0;
}

void deskfile_unescape(char *s)
{
	char *o = s;
	for (; *s; s++)
		if (*s == '\\' && s[1] && strchr("stnr\\", s[1])) {
			s++;
			*o++ = *s == 's' ? ' ' : *s == 'n' ? '\n' : *s == 't' ? '\t' : *s == 'r' ? '\r' : '\\';
		} else
			*o++ = *s;
	*o = 0;
}

int deskfile_copy(const char *from, const char *to, int trusted)
{
	struct stat st;
	char *text = stat(from, &st) == 0 && st.st_size <= 1 << 20 ? config_read_text(from, 1 << 20) : NULL;
	if (!text)
		return -1;
	mode_t mode = trusted < 0 ? st.st_mode & 0777 : trusted ? 0755 : 0644;
	int fd = open(to, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, mode), ok = 0;
	FILE *f = fd >= 0 ? fdopen(fd, "w") : NULL;
	if (f) {
		ok = fputs(text, f) >= 0;
		ok &= fclose(f) == 0;
	} else if (fd >= 0)
		close(fd);
	if (fd >= 0 && !ok)
		unlink(to);
	else if (ok && trusted > 0)
		chmod(to, mode);   /* (whatever the umask) */
	free(text);
	return ok ? 0 : -1;
}
