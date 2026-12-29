/* A pretend sound server, in the place of common/sound.c: what it has is read from the file VOL_HAS names, again each time
 * it's changed, and what's asked of it is written to VOL_ASKED, a line each, and done.
 *   sink INDEX VOLUME NAME DESCRIPTION      input INDEX VOLUME ICON COMMAND NAME     default NAME */
#define _GNU_SOURCE
#include "sound.h"
#include "ui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static Sound has;
static void (*changed)(void);
static struct timespec was;

static void asked(const char *what, int a, unsigned b, int c)
{
	FILE *f = fopen(getenv("VOL_ASKED"), "a");
	if (f) {
		fprintf(f, "%s %d %u %d\n", what, a, b, c);
		fclose(f);
	}
}

static void look(void *arg)
{
	(void)arg;
	struct stat st;
	FILE *f = NULL;
	if (!stat(getenv("VOL_HAS"), &st) && (st.st_mtim.tv_sec != was.tv_sec || st.st_mtim.tv_nsec != was.tv_nsec))
		f = fopen(getenv("VOL_HAS"), "r");
	if (f) {
		char l[512];
		was = st.st_mtim;
		memset(&has, 0, sizeof has);
		has.connected = 1;
		while (fgets(l, sizeof l, f)) {
			Node n = {.channels = 2};
			l[strcspn(l, "\n")] = 0;
			if (sscanf(l, "sink %u %d %127s %127[^\n]", &n.index, &n.volume, n.name, n.desc) == 4 && has.nsinks < MAX_SINKS)
				has.sinks[has.nsinks++] = n;
			else if (sscanf(l, "input %u %d %63s %63s %127[^\n]", &n.index, &n.volume, n.icon, n.prog, n.desc) == 5 &&
			         has.ninputs < MAX_INPUTS)
				n.sink = 1, has.inputs[has.ninputs++] = n;
			else
				sscanf(l, "default %127s", has.default_sink);
		}
		fclose(f);
		changed();
	}
	ui_timer(50, look, NULL);
}

void sound_start(void (*changes)(void))
{
	changed = changes;
	look(NULL);
}

void sound_get(Sound *out) { *out = has; }

const Node *sound_default(const Sound *s)
{
	for (int i = 0; i < s->nsinks; i++)
		if (!strcmp(s->sinks[i].name, s->default_sink))
			return &s->sinks[i];
	return NULL;
}

static Node *of(int input, uint32_t index)
{
	Node *l = input ? has.inputs : has.sinks;
	for (int i = 0; i < (input ? has.ninputs : has.nsinks); i++)
		if (l[i].index == index)
			return &l[i];
	return NULL;
}

void sound_set_volume(int input, uint32_t index, int percent, int balance)
{
	Node *n = of(input, index);
	if (n && n->balance != balance)
		asked("balance", input, index, balance);
	else
		asked("volume", input, index, percent);
	if (n)
		n->volume = percent, n->balance = balance;
	changed();
}

void sound_set_mute(int input, uint32_t index, int mute)
{
	Node *n = of(input, index);
	asked("mute", input, index, mute);
	if (n)
		n->mute = mute;
	changed();
}

void sound_set_default(const char *name)
{
	unsigned at = 0;
	for (int i = 0; i < has.nsinks; i++)
		if (!strcmp(has.sinks[i].name, name))
			at = has.sinks[i].index;
	asked("default", 0, at, 0);
	snprintf(has.default_sink, sizeof has.default_sink, "%s", name);
	changed();
}

void sound_move(uint32_t input, uint32_t sink)
{
	Node *n = of(1, input);
	asked("move", 1, input, (int)sink);
	if (n)
		n->sink = sink;
	changed();
}
