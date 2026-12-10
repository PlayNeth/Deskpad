/* org.freedesktop.FileManager1 on the session bus: how browsers and other programs ask the file manager to show
 * a file ("Show in Folder", a download's "Open Containing Folder"): its folder with it selected, as Windows'
 * Explorer /select did. The desktop's Explorer (always running in a Deskpad session) answers, opening a window:
 *   ShowItems(uris, startup)           each folder, with the items in it selected
 *   ShowFolders(uris, startup)         the folders themselves
 *   ShowItemProperties(uris, startup)  their Properties
 * Without it, programs fall back on opening the folder alone. */
#define _GNU_SOURCE
#include "explorer.h"
#include "bus.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NAME "org.freedesktop.FileManager1"
#define PATH "/org/freedesktop/FileManager1"
#define MAX_ITEMS 64

static int hexval(int c)
{
	return isdigit(c) ? c - '0' : tolower(c) - 'a' + 10;
}

/* "file:///a%20b" (or a plain path): "/a b"; 0 for anything else (another computer's, another scheme) */
static int to_path(const char *uri, char *out, size_t n)
{
	const char *p = uri;
	if (!strncmp(p, "file://", 7))
		p += 7;
	else if (*p != '/')
		return 0;
	if (*p != '/')   /* (file://host/...) */
		return 0;
	size_t k = 0;
	for (; *p && k + 1 < n; p++) {
		if (*p == '%' && isxdigit((unsigned char)p[1]) && isxdigit((unsigned char)p[2])) {
			char c = (char)(hexval((unsigned char)p[1]) * 16 + hexval((unsigned char)p[2]));
			if (!c)
				return 0;
			out[k++] = c;
			p += 2;
		} else
			out[k++] = *p;
	}
	out[k] = 0;
	while (k > 1 && out[k - 1] == '/')   /* (a folder's "/" at the end) */
		out[--k] = 0;
	return k > 0;
}

/* the uris as paths (malloc'd, NULL-ended): how many */
static int read_paths(sd_bus_message *m, char **out)
{
	int n = 0;
	if (sd_bus_message_enter_container(m, 'a', "s") < 0)
		return 0;
	const char *u;
	while (sd_bus_message_read(m, "s", &u) > 0)
		if (n < MAX_ITEMS) {
			char p[4096];
			if (to_path(u, p, sizeof p) && (out[n] = strdup(p)))
				n++;
		}
	sd_bus_message_exit_container(m);
	out[n] = NULL;
	return n;
}

static void free_paths(char **v, int n)
{
	for (int i = 0; i < n; i++)
		free(v[i]);
}

static int show_items(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	(void)ud, (void)err;
	char *p[MAX_ITEMS + 1];
	int n = read_paths(m, p);
	/* one window a folder: its items given together (the first opens it, the rest are selected with it) */
	int *done = calloc((size_t)(n ? n : 1), sizeof *done);
	for (int i = 0; done && i < n; i++) {
		if (done[i])
			continue;
		const char *slash = strrchr(p[i], '/');
		size_t dl = slash ? (size_t)(slash - p[i]) : 0;
		char *argv[MAX_ITEMS + 2];
		int k = 0;
		argv[k++] = "deskpad-explorer";
		for (int j = i; j < n; j++) {
			const char *s2 = strrchr(p[j], '/');
			if (!done[j] && s2 && (size_t)(s2 - p[j]) == dl && !strncmp(p[j], p[i], dl)) {
				argv[k++] = p[j];
				done[j] = 1;
			}
		}
		argv[k] = NULL;
		explorer_launch(argv, NULL);
	}
	free(done);
	free_paths(p, n);
	return sd_bus_reply_method_return(m, "");
}

static int show_folders(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	(void)ud, (void)err;
	char *p[MAX_ITEMS + 1];
	int n = read_paths(m, p);
	for (int i = 0; i < n; i++) {
		char *argv[] = {"deskpad-explorer", p[i], NULL};
		explorer_launch(argv, NULL);
	}
	free_paths(p, n);
	return sd_bus_reply_method_return(m, "");
}

static int show_properties(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	(void)ud, (void)err;
	char *p[MAX_ITEMS + 1];
	int n = read_paths(m, p);
	for (int i = 0; i < n; i++) {   /* (each its own: they may be in different folders) */
		char *argv[] = {"deskpad-explorer", "--properties", p[i], NULL};
		explorer_launch(argv, NULL);
	}
	free_paths(p, n);
	return sd_bus_reply_method_return(m, "");
}

static const sd_bus_vtable vtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("ShowFolders", "ass", "", show_folders, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("ShowItems", "ass", "", show_items, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("ShowItemProperties", "ass", "", show_properties, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_VTABLE_END};

void fm1_start(void)
{
	sd_bus *b = bus_session();
	if (!b || sd_bus_add_object_vtable(b, NULL, PATH, NAME, vtable, NULL) < 0)
		return;
	/* (Deskpad's in its own session; another file manager's may take it after, and gives it back when it goes) */
	sd_bus_request_name(b, NAME, SD_BUS_NAME_REPLACE_EXISTING | SD_BUS_NAME_ALLOW_REPLACEMENT | SD_BUS_NAME_QUEUE);
	bus_kick();
}
