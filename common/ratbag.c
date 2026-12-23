/* libratbag's service (org.freedesktop.ratbag1, version 2 of what it speaks): see ratbag.h. Its objects are a tree
 * (the mice, each one's profiles, and those's stages, buttons and lights), read a level at a time as the answers
 * come. */
#include "ratbag.h"
#include "bus.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NAME "org.freedesktop.ratbag1"
#define ROOT "/org/freedesktop/ratbag1"
#define PROPS "org.freedesktop.DBus.Properties"
#define VERSION 2
#define WAIT 30   /* (seconds: a slow mouse being written to) */

/* ---------- reading ---------- */

typedef struct {
	RbMice *mice;
	int pending, version;
	char error[256];
	void (*done)(RbMice *, const char *, void *);
	void *arg;
} Load;

enum { O_MANAGER, O_DEVICE, O_PROFILE, O_STAGE, O_BUTTON, O_LED };
static const char *const ifaces[] = {NAME ".Manager", NAME ".Device", NAME ".Profile", NAME ".Resolution", NAME ".Button", NAME ".Led"};
typedef struct { Load *load; int kind; void *to; } Ask;   /* (an object asked about, and where what it says goes) */

static void ask(Load *l, int kind, const char *path, void *to);

/* a number of any of the kinds D-Bus has for these (a variant in a variant opened: Resolution's); 0 when it isn't one */
static int number(sd_bus_message *m, long *out)
{
	char type;
	const char *inside;
	if (sd_bus_message_peek_type(m, &type, &inside) <= 0)
		return 0;
	uint32_t u;
	int32_t i;
	int b;
	switch (type) {
	case 'u': return sd_bus_message_read(m, "u", &u) > 0 ? (*out = (long)u, 1) : 0;
	case 'i': return sd_bus_message_read(m, "i", &i) > 0 ? (*out = i, 1) : 0;
	case 'b': return sd_bus_message_read(m, "b", &b) > 0 ? (*out = b, 1) : 0;
	}
	return 0;
}

static int numbers(sd_bus_message *m, unsigned *out, int max)
{
	int n = 0;
	uint32_t u;
	if (sd_bus_message_enter_container(m, 'a', "u") <= 0)
		return 0;
	while (sd_bus_message_read(m, "u", &u) > 0)
		if (n < max)
			out[n++] = u;
	sd_bus_message_exit_container(m);
	return n;
}

static void text(sd_bus_message *m, char *out, size_t n)
{
	const char *s = NULL;
	if (sd_bus_message_read(m, "s", &s) > 0 && s)
		snprintf(out, n, "%s", s);
}

/* the objects a list names, each asked about: into base, size apart */
static int children(sd_bus_message *m, Load *l, int kind, void *base, size_t size, int max)
{
	int n = 0;
	const char *p;
	if (sd_bus_message_enter_container(m, 'a', "o") <= 0)
		return 0;
	while (sd_bus_message_read(m, "o", &p) > 0)
		if (n < max && strlen(p) < RB_PATH) {
			char *to = (char *)base + size * (size_t)n++;
			snprintf(to, RB_PATH, "%s", p);   /* (each one's path comes first in it) */
			ask(l, kind, to, to);
		}
	sd_bus_message_exit_container(m);
	return n;
}

static int by_value(const void *a, const void *b)
{
	unsigned x = *(const unsigned *)a, y = *(const unsigned *)b;
	return x < y ? -1 : x > y;
}

static void read_stage(RbStage *s, const char *key, sd_bus_message *m)
{
	long v = 0;
	if (!strcmp(key, "Resolution")) {   /* (a variant itself: a number, or two: across and down) */
		const char *inside;
		char type;
		int deeper = sd_bus_message_peek_type(m, &type, &inside) > 0 && type == 'v' && sd_bus_message_enter_container(m, 'v', inside) > 0;
		if (sd_bus_message_peek_type(m, &type, &inside) > 0 && type == 'r') {
			uint32_t x = 0, y = 0;
			if (sd_bus_message_read(m, "(uu)", &x, &y) > 0)
				s->dpi = x, s->split = 1;
		} else if (number(m, &v))
			s->dpi = (unsigned)v;
		if (deeper)
			sd_bus_message_exit_container(m);
	} else if (!strcmp(key, "Resolutions")) {
		enum { MOST = 4096 };
		unsigned *all = malloc(MOST * sizeof *all);
		int n = all ? numbers(m, all, MOST) : 0;
		if (n) {
			qsort(all, (size_t)n, sizeof *all, by_value);
			free(s->choices);
			s->choices = all, s->nchoices = n;
		} else
			free(all);
	} else if (!strcmp(key, "Capabilities")) {
		unsigned caps[8];
		for (int i = numbers(m, caps, 8); i-- > 0;)
			s->can_off |= caps[i] == 2;
	} else if (!strcmp(key, "IsActive") && number(m, &v))
		s->active = v != 0;
	else if (!strcmp(key, "IsDefault") && number(m, &v))
		s->first = v != 0;
	else if (!strcmp(key, "IsDisabled") && number(m, &v))
		s->off = v != 0;
}

static void read_button(RbButton *b, const char *key, sd_bus_message *m)
{
	if (!strcmp(key, "ActionTypes")) {
		unsigned kinds[16];
		for (int i = numbers(m, kinds, 16); i-- > 0;)
			b->kinds |= kinds[i] <= RB_MACRO ? 1u << kinds[i] : 0;
	} else if (!strcmp(key, "Mapping") && sd_bus_message_enter_container(m, 'r', "uv") > 0) {
		uint32_t kind = RB_UNKNOWN, a, c;
		const char *inside;
		char type;
		long v = 0;
		if (sd_bus_message_read(m, "u", &kind) > 0 && sd_bus_message_peek_type(m, &type, &inside) > 0 && type == 'v' &&
		    sd_bus_message_enter_container(m, 'v', inside) > 0) {
			if (kind == RB_MACRO && sd_bus_message_enter_container(m, 'a', "(uu)") > 0) {
				while (sd_bus_message_read(m, "(uu)", &a, &c) > 0)
					if (b->map.nsteps < RB_KEYS)
						b->map.step[b->map.nsteps][0] = a, b->map.step[b->map.nsteps++][1] = c;
				sd_bus_message_exit_container(m);
			} else if (kind != RB_MACRO)
				number(m, &v);
			sd_bus_message_exit_container(m);
		}
		b->map.kind = kind;
		b->map.value = (unsigned)v;
		if (kind == RB_SPECIAL && b->map.value >= RB_SPECIAL_BASE)
			b->map.value -= RB_SPECIAL_BASE;
		sd_bus_message_exit_container(m);
	}
}

static void read_led(RbLed *d, const char *key, sd_bus_message *m)
{
	long v = 0;
	if (!strcmp(key, "Modes")) {
		unsigned modes[16];
		for (int i = numbers(m, modes, 16); i-- > 0;)
			d->modes |= modes[i] < 32 ? 1u << modes[i] : 0;
	} else if (!strcmp(key, "Color")) {
		uint32_t c[3] = {0};
		if (sd_bus_message_read(m, "(uuu)", &c[0], &c[1], &c[2]) > 0)
			for (int i = 0; i < 3; i++)
				d->rgb[i] = (unsigned char)(c[i] > 255 ? 255 : c[i]);
	} else if (!strcmp(key, "ColorDepth") && number(m, &v))
		d->depth = v == 1 ? 8 : v == 2 ? 1 : 0;
	else if (!strcmp(key, "Mode") && number(m, &v))
		d->mode = (unsigned)v;
	else if (!strcmp(key, "Brightness") && number(m, &v))
		d->bright = (unsigned)v;
	else if (!strcmp(key, "EffectDuration") && number(m, &v))
		d->ms = (unsigned)v;
}

static void read_profile(RbProfile *p, const char *key, sd_bus_message *m, Load *l)
{
	long v = 0;
	if (!strcmp(key, "Name"))
		text(m, p->name, sizeof p->name);
	else if (!strcmp(key, "Resolutions"))
		p->nstages = children(m, l, O_STAGE, p->stage, sizeof *p->stage, RB_STAGES);
	else if (!strcmp(key, "Buttons"))
		p->nbuttons = children(m, l, O_BUTTON, p->button, sizeof *p->button, RB_BUTTONS);
	else if (!strcmp(key, "Leds"))
		p->nleds = children(m, l, O_LED, p->led, sizeof *p->led, RB_LEDS);
	else if (!strcmp(key, "ReportRates"))
		p->nrates = numbers(m, p->rates, 16);
	else if (!strcmp(key, "Debounces"))
		p->ndebounces = numbers(m, p->debounces, 24);
	else if (!strcmp(key, "ReportRate") && number(m, &v))
		p->rate = (unsigned)v;
	else if (!strcmp(key, "Debounce") && number(m, &v))
		p->debounce = (int)v;
	else if (!strcmp(key, "AngleSnapping") && number(m, &v))
		p->snapping = (int)v;
	else if (!strcmp(key, "IsActive") && number(m, &v))
		p->active = v != 0;
	else if (!strcmp(key, "Disabled") && number(m, &v))
		p->off = v != 0;
}

static void read_one(const Ask *a, const char *key, sd_bus_message *m)
{
	Load *l = a->load;
	long v = 0;
	switch (a->kind) {
	case O_MANAGER:
		if (!strcmp(key, "APIVersion") && number(m, &v))
			l->version = (int)v;
		else if (!strcmp(key, "Devices"))
			l->mice->n = children(m, l, O_DEVICE, l->mice->dev, sizeof *l->mice->dev, RB_DEVICES);
		break;
	case O_DEVICE: {
		RbDevice *d = a->to;
		if (!strcmp(key, "Name"))
			text(m, d->name, sizeof d->name);
		else if (!strcmp(key, "Model"))
			text(m, d->model, sizeof d->model);
		else if (!strcmp(key, "FirmwareVersion"))
			text(m, d->firmware, sizeof d->firmware);
		else if (!strcmp(key, "Profiles")) {
			for (int i = 0; i < RB_PROFILES; i++)   /* (what it doesn't say it can do, it can't) */
				d->profile[i].debounce = d->profile[i].snapping = -1;
			d->nprofiles = children(m, l, O_PROFILE, d->profile, sizeof *d->profile, RB_PROFILES);
		}
		break;
	}
	case O_PROFILE: read_profile(a->to, key, m, l); break;
	case O_STAGE: read_stage(a->to, key, m); break;
	case O_BUTTON: read_button(a->to, key, m); break;
	case O_LED: read_led(a->to, key, m); break;
	}
}

static void one_less(Load *l)
{
	if (--l->pending > 0)
		return;
	for (int i = 0; i < l->mice->n; i++)   /* (one bit a channel: as bright as it goes) */
		for (int k = 0; k < l->mice->dev[i].nprofiles; k++)
			for (int j = 0; j < l->mice->dev[i].profile[k].nleds; j++) {
				RbLed *d = &l->mice->dev[i].profile[k].led[j];
				for (int c = 0; d->depth == 1 && c < 3; c++)
					d->rgb[c] = d->rgb[c] ? 255 : 0;
			}
	if (l->version && l->version != VERSION && !*l->error)
		snprintf(l->error, sizeof l->error, "ratbagd: version %d", l->version);
	if (*l->error) {
		ratbag_free(l->mice);
		l->done(NULL, l->error[0] == '\n' ? "" : l->error, l->arg);
	} else
		l->done(l->mice, NULL, l->arg);
	free(l);
}

static int answered(sd_bus_message *m, void *data, sd_bus_error *err)
{
	(void)err;
	Ask *a = data;
	Load *l = a->load;
	const sd_bus_error *e = sd_bus_message_get_error(m);
	if (e) {
		if (!*l->error) {
			int none = a->kind == O_MANAGER && e->name && (strstr(e->name, "ServiceUnknown") || strstr(e->name, "NameHasNoOwner"));
			snprintf(l->error, sizeof l->error, "%s", none ? "\n" : e->message && *e->message ? e->message : e->name ? e->name : "?");
		}
	} else if (sd_bus_message_enter_container(m, 'a', "{sv}") > 0) {
		while (sd_bus_message_enter_container(m, 'e', "sv") > 0) {
			const char *key = NULL, *inside = NULL;
			char type;
			if (sd_bus_message_read(m, "s", &key) <= 0 || sd_bus_message_peek_type(m, &type, &inside) <= 0 ||
			    sd_bus_message_enter_container(m, 'v', inside) <= 0)
				break;
			read_one(a, key, m);
			while (sd_bus_message_at_end(m, 0) == 0 && sd_bus_message_skip(m, NULL) > 0)   /* (what wasn't wanted) */
				;
			sd_bus_message_exit_container(m);
			sd_bus_message_exit_container(m);
		}
		sd_bus_message_exit_container(m);
	}
	free(a);
	one_less(l);
	bus_kick();
	return 0;
}

static void ask(Load *l, int kind, const char *path, void *to)
{
	sd_bus_message *m = bus_new_call(NAME, path, PROPS, "GetAll");
	Ask *a = m ? malloc(sizeof *a) : NULL;
	if (a)
		*a = (Ask){l, kind, to};
	if (a && sd_bus_message_append(m, "s", ifaces[kind]) >= 0 &&
	    sd_bus_call_async(sd_bus_message_get_bus(m), NULL, m, answered, a, WAIT * 1000000ull) >= 0)
		l->pending++;
	else {
		free(a);
		if (!*l->error)
			snprintf(l->error, sizeof l->error, "D-Bus");
	}
	sd_bus_message_unref(m);
}

void ratbag_find(void (*done)(RbMice *, const char *, void *), void *arg)
{
	Load *l = calloc(1, sizeof *l);
	RbMice *mice = calloc(1, sizeof *mice);
	if (mice)
		mice->dev = calloc(RB_DEVICES, sizeof *mice->dev);
	if (!l || !mice || !mice->dev) {
		free(l);
		ratbag_free(mice);
		done(NULL, "", arg);
		return;
	}
	l->mice = mice, l->done = done, l->arg = arg;
	l->pending = 1;   /* (this call's own: it can't end while it's being sent) */
	ask(l, O_MANAGER, ROOT, NULL);
	one_less(l);
	bus_kick();
}

void ratbag_free(RbMice *mice)
{
	if (!mice)
		return;
	for (int i = 0; mice->dev && i < RB_DEVICES; i++)
		for (int k = 0; k < RB_PROFILES; k++)
			for (int s = 0; s < RB_STAGES; s++)
				free(mice->dev[i].profile[k].stage[s].choices);
	free(mice->dev);
	free(mice);
}

unsigned ratbag_nearest(const RbStage *s, unsigned dpi)
{
	unsigned best = s->dpi, far = ~0u;
	for (int i = 0; i < s->nchoices; i++) {
		unsigned c = s->choices[i], d = c > dpi ? c - dpi : dpi - c;
		if (d < far)
			best = c, far = d;
	}
	return best;
}

/* ---------- writing ---------- */

typedef struct {
	int pending;
	char error[256];
	void (*done)(const char *, void *);
	void *arg;
} Save;

static void saved(const char *error, void *arg)
{
	Save *s = arg;
	if (error && !*s->error)
		snprintf(s->error, sizeof s->error, "%s", error);
	if (--s->pending > 0)
		return;
	s->done(*s->error ? s->error : NULL, s->arg);
	free(s);
}

static void send(Save *s, sd_bus_message *m, int r)
{
	s->pending++;
	if (r < 0)
		m = sd_bus_message_unref(m);
	if (!m || bus_send_async_for(m, WAIT, saved, s) < 0)
		saved("D-Bus", s);
}

static void call(Save *s, const char *path, int kind, const char *method)
{
	send(s, bus_new_call(NAME, path, ifaces[kind], method), 0);
}

/* a property set, to one plain value (type: its one letter) */
static void set(Save *s, const char *path, int kind, const char *prop, const char *type, long v)
{
	sd_bus_message *m = bus_new_call(NAME, path, PROPS, "Set");
	int r = -1;
	if (m) {
		r = sd_bus_message_append(m, "ss", ifaces[kind], prop);
		if (r >= 0)
			r = *type == 'b' ? sd_bus_message_append(m, "v", type, (int)(v != 0)) :
			    *type == 'i' ? sd_bus_message_append(m, "v", type, (int32_t)v) : sd_bus_message_append(m, "v", type, (uint32_t)v);
	}
	send(s, m, r);
}

static void set_dpi(Save *s, const RbStage *st)
{
	sd_bus_message *m = bus_new_call(NAME, st->path, PROPS, "Set");
	int r = -1;
	if (m) {   /* (the property is a variant: one in the one Set takes) */
		r = sd_bus_message_append(m, "ss", ifaces[O_STAGE], "Resolution");
		if (r >= 0)
			r = st->split ? sd_bus_message_append(m, "v", "v", "(uu)", (uint32_t)st->dpi, (uint32_t)st->dpi) :
			                sd_bus_message_append(m, "v", "v", "u", (uint32_t)st->dpi);
	}
	send(s, m, r);
}

static void set_button(Save *s, const RbButton *b)
{
	sd_bus_message *m = bus_new_call(NAME, b->path, PROPS, "Set");
	const RbMap *a = &b->map;
	const char *inside = a->kind == RB_MACRO ? "a(uu)" : "u";
	int r = -1;
	if (m && (r = sd_bus_message_append(m, "ss", ifaces[O_BUTTON], "Mapping")) >= 0 &&
	    (r = sd_bus_message_open_container(m, 'v', "(uv)")) >= 0 && (r = sd_bus_message_open_container(m, 'r', "uv")) >= 0 &&
	    (r = sd_bus_message_append(m, "u", (uint32_t)a->kind)) >= 0 && (r = sd_bus_message_open_container(m, 'v', inside)) >= 0) {
		if (a->kind == RB_MACRO) {
			r = sd_bus_message_open_container(m, 'a', "(uu)");
			for (int i = 0; r >= 0 && i < a->nsteps; i++)
				r = sd_bus_message_append(m, "(uu)", (uint32_t)a->step[i][0], (uint32_t)a->step[i][1]);
			if (r >= 0)
				r = sd_bus_message_close_container(m);
		} else
			r = sd_bus_message_append(m, "u", (uint32_t)(a->value + (a->kind == RB_SPECIAL ? RB_SPECIAL_BASE : 0)));
		for (int i = 0; r >= 0 && i < 3; i++)
			r = sd_bus_message_close_container(m);
	}
	send(s, m, r);
}

static void set_color(Save *s, const RbLed *d)
{
	sd_bus_message *m = bus_new_call(NAME, d->path, PROPS, "Set");
	uint32_t c[3];
	for (int i = 0; i < 3; i++)   /* (one bit a channel: on or off) */
		c[i] = d->depth == 1 ? d->rgb[i] > 127 : d->rgb[i];
	int r = m ? sd_bus_message_append(m, "ssv", ifaces[O_LED], "Color", "(uuu)", c[0], c[1], c[2]) : -1;
	send(s, m, r);
}

static int same_map(const RbMap *a, const RbMap *b)
{
	return a->kind == b->kind && a->value == b->value && a->nsteps == b->nsteps &&
	       !memcmp(a->step, b->step, (size_t)a->nsteps * sizeof *a->step);
}

void ratbag_save(const RbDevice *was, const RbDevice *now, void (*done)(const char *, void *), void *arg)
{
	Save *s = calloc(1, sizeof *s);
	if (!s) {
		done("", arg);
		return;
	}
	s->done = done, s->arg = arg;
	s->pending = 1;
	for (int k = 0; k < now->nprofiles; k++) {
		const RbProfile *a = &was->profile[k], *b = &now->profile[k];
		if (a->rate != b->rate)
			set(s, b->path, O_PROFILE, "ReportRate", "u", (long)b->rate);
		if (a->debounce != b->debounce)
			set(s, b->path, O_PROFILE, "Debounce", "i", b->debounce);
		if (a->snapping != b->snapping)
			set(s, b->path, O_PROFILE, "AngleSnapping", "i", b->snapping);
		for (int i = 0; i < b->nstages; i++)   /* (turned on before one is chosen, off after) */
			if (a->stage[i].off && !b->stage[i].off)
				set(s, b->stage[i].path, O_STAGE, "IsDisabled", "b", 0);
		for (int i = 0; i < b->nstages; i++) {
			if (a->stage[i].dpi != b->stage[i].dpi)
				set_dpi(s, &b->stage[i]);
			if (!a->stage[i].active && b->stage[i].active)
				call(s, b->stage[i].path, O_STAGE, "SetActive");
			if (!a->stage[i].first && b->stage[i].first)
				call(s, b->stage[i].path, O_STAGE, "SetDefault");
		}
		for (int i = 0; i < b->nstages; i++)
			if (!a->stage[i].off && b->stage[i].off)
				set(s, b->stage[i].path, O_STAGE, "IsDisabled", "b", 1);
		for (int i = 0; i < b->nbuttons; i++)
			if (!same_map(&a->button[i].map, &b->button[i].map))
				set_button(s, &b->button[i]);
		for (int i = 0; i < b->nleds; i++) {
			const RbLed *d = &a->led[i], *e = &b->led[i];
			if (d->mode != e->mode)
				set(s, e->path, O_LED, "Mode", "u", (long)e->mode);
			if (memcmp(d->rgb, e->rgb, 3))
				set_color(s, e);
			if (d->bright != e->bright)
				set(s, e->path, O_LED, "Brightness", "u", (long)e->bright);
			if (d->ms != e->ms)
				set(s, e->path, O_LED, "EffectDuration", "u", (long)e->ms);
		}
		if (!a->active && b->active)
			call(s, b->path, O_PROFILE, "SetActive");
	}
	if (s->pending > 1)
		call(s, now->path, O_DEVICE, "Commit");
	saved(NULL, s);
}
