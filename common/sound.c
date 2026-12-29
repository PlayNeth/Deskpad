/* The sound server, through libpulse's threaded main loop: its callbacks run in libpulse's thread and keep
 * `live` up to date (under the loop's lock); a byte down a pipe tells the UI's loop, which copies it. What the
 * UI asks for (a volume, a mute) is sent with the lock held. Subscribed: devices, programs, the server (the
 * default device): nothing is polled. If the server goes (restarted, say), it's connected to again. */
#define _GNU_SOURCE
#include "sound.h"
#include "ui.h"

#include <fcntl.h>
#include <math.h>
#include <pulse/pulseaudio.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static pa_threaded_mainloop *loop;
static pa_context *ctx;
static Sound live;
static int wake[2] = {-1, -1};
static void (*changed_cb)(void);

static void poke(void)   /* (libpulse's thread: the UI's loop told) */
{
	char c = 1;
	if (write(wake[1], &c, 1) < 0) {
		/* (full: there's something to read already) */
	}
}

/* ---------- what the server says ---------- */

static void fill_node(Node *n, uint32_t index, const char *name, const char *desc, const char *icon,
                      const pa_cvolume *cv, const pa_channel_map *map, int mute)
{
	n->index = index;
	n->card = PA_INVALID_INDEX;
	snprintf(n->name, sizeof n->name, "%s", name ? name : "");
	snprintf(n->desc, sizeof n->desc, "%s", desc && *desc ? desc : name ? name : "");
	snprintf(n->icon, sizeof n->icon, "%s", icon ? icon : "");
	n->volume = (int)lround((double)pa_cvolume_max(cv) * 100.0 / PA_VOLUME_NORM);
	n->channels = cv->channels;
	n->balance = pa_channel_map_can_balance(map) ? (int)lround(pa_cvolume_get_balance(cv, map) * 100.0) : 0;
	n->mute = mute;
}

static Node *find(Node *list, int n, uint32_t index)
{
	for (int i = 0; i < n; i++)
		if (list[i].index == index)
			return &list[i];
	return NULL;
}

static void drop(Node *list, int *n, uint32_t index)
{
	for (int i = 0; i < *n; i++)
		if (list[i].index == index) {
			memmove(&list[i], &list[i + 1], (size_t)(*n - i - 1) * sizeof *list);
			(*n)--;
			return;
		}
}

static void sink_info(pa_context *c, const pa_sink_info *i, int eol, void *u)
{
	(void)c, (void)u;
	if (eol || !i)
		return;
	Node *n = find(live.sinks, live.nsinks, i->index);
	if (!n && live.nsinks < MAX_SINKS)
		n = &live.sinks[live.nsinks++];
	if (!n)
		return;
	fill_node(n, i->index, i->name, i->description, pa_proplist_gets(i->proplist, PA_PROP_DEVICE_ICON_NAME), &i->volume,
	          &i->channel_map, i->mute);
	n->card = i->card;
	poke();
}

static void source_info(pa_context *c, const pa_source_info *i, int eol, void *u)
{
	(void)c, (void)u;
	if (eol || !i)
		return;
	if (i->monitor_of_sink != PA_INVALID_INDEX) {   /* (what an output plays, to record: not a microphone) */
		drop(live.sources, &live.nsources, i->index);
		poke();
		return;
	}
	Node *n = find(live.sources, live.nsources, i->index);
	if (!n && live.nsources < MAX_SOURCES)
		n = &live.sources[live.nsources++];
	if (!n)
		return;
	fill_node(n, i->index, i->name, i->description, pa_proplist_gets(i->proplist, PA_PROP_DEVICE_ICON_NAME), &i->volume,
	          &i->channel_map, i->mute);
	n->card = i->card;
	poke();
}

static Card *find_card(uint32_t index)
{
	for (int i = 0; i < live.ncards; i++)
		if (live.cards[i].index == index)
			return &live.cards[i];
	return NULL;
}

static void drop_card(uint32_t index)
{
	for (int i = 0; i < live.ncards; i++)
		if (live.cards[i].index == index) {
			memmove(&live.cards[i], &live.cards[i + 1], (size_t)(live.ncards - i - 1) * sizeof *live.cards);
			live.ncards--;
			return;
		}
}

static void card_info(pa_context *c, const pa_card_info *i, int eol, void *u)
{
	(void)c, (void)u;
	if (eol || !i)
		return;
	Card *k = find_card(i->index);
	if (!k && live.ncards < MAX_CARDS)
		k = &live.cards[live.ncards++];
	if (!k)
		return;
	memset(k, 0, sizeof *k);
	k->index = i->index;
	const char *d = pa_proplist_gets(i->proplist, PA_PROP_DEVICE_DESCRIPTION);
	snprintf(k->name, sizeof k->name, "%s", i->name ? i->name : "");
	snprintf(k->desc, sizeof k->desc, "%s", d && *d ? d : k->name);
	for (uint32_t p = 0; p < i->n_profiles && k->nprofiles < MAX_PROFILES; p++) {
		const pa_card_profile_info2 *pi = i->profiles2 ? i->profiles2[p] : NULL;
		if (!pi)
			continue;
		snprintf(k->profiles[k->nprofiles].name, sizeof k->profiles[0].name, "%s", pi->name);
		snprintf(k->profiles[k->nprofiles].desc, sizeof k->profiles[0].desc, "%s", pi->description ? pi->description : pi->name);
		k->profiles[k->nprofiles].available = pi->available != 0;   /* (0: unavailable, a headset not connected) */
		k->nprofiles++;
	}
	if (i->active_profile2)
		snprintf(k->active, sizeof k->active, "%s", i->active_profile2->name);
	poke();
}

static void input_info(pa_context *c, const pa_sink_input_info *i, int eol, void *u)
{
	(void)c, (void)u;
	if (eol || !i)
		return;
	const char *role = pa_proplist_gets(i->proplist, PA_PROP_MEDIA_ROLE);
	int event = role && (!strcasecmp(role, "event") || !strcasecmp(role, "notification"));
	if (!i->has_volume || i->client == PA_INVALID_INDEX || event) {   /* (event sounds, monitors: not programs to show) */
		drop(live.inputs, &live.ninputs, i->index);
		poke();
		return;
	}
	const char *app = pa_proplist_gets(i->proplist, PA_PROP_APPLICATION_NAME);
	const char *icon = pa_proplist_gets(i->proplist, PA_PROP_APPLICATION_ICON_NAME);
	Node *n = find(live.inputs, live.ninputs, i->index);
	if (!n && live.ninputs < MAX_INPUTS)
		n = &live.inputs[live.ninputs++];
	if (!n)
		return;
	fill_node(n, i->index, i->name, app && *app ? app : i->name, icon, &i->volume, &i->channel_map, i->mute);
	const char *prog = pa_proplist_gets(i->proplist, PA_PROP_APPLICATION_PROCESS_BINARY);
	snprintf(n->prog, sizeof n->prog, "%s", prog ? prog : "");
	n->sink = i->sink;
	poke();
}

static void server_info(pa_context *c, const pa_server_info *i, void *u)
{
	(void)c, (void)u;
	if (!i)
		return;
	snprintf(live.default_sink, sizeof live.default_sink, "%s", i->default_sink_name ? i->default_sink_name : "");
	snprintf(live.default_source, sizeof live.default_source, "%s", i->default_source_name ? i->default_source_name : "");
	const char *name = i->server_name ? i->server_name : "", *ver = i->server_version ? i->server_version : "";
	if (strstr(name, "PipeWire") || !*ver)   /* ("PulseAudio (on PipeWire 1.2.7)": its version is in it) */
		snprintf(live.server, sizeof live.server, "%s", name);
	else
		snprintf(live.server, sizeof live.server, "%.60s %.60s", name, ver);
	poke();
}

static void done(pa_operation *o)
{
	if (o)
		pa_operation_unref(o);
}

static void subscribed(pa_context *c, pa_subscription_event_type_t t, uint32_t index, void *u)
{
	(void)u;
	int facility = t & PA_SUBSCRIPTION_EVENT_FACILITY_MASK, kind = t & PA_SUBSCRIPTION_EVENT_TYPE_MASK;
	if (facility == PA_SUBSCRIPTION_EVENT_SINK) {
		if (kind == PA_SUBSCRIPTION_EVENT_REMOVE) {
			drop(live.sinks, &live.nsinks, index);
			poke();
		} else
			done(pa_context_get_sink_info_by_index(c, index, sink_info, NULL));
	} else if (facility == PA_SUBSCRIPTION_EVENT_SINK_INPUT) {
		if (kind == PA_SUBSCRIPTION_EVENT_REMOVE) {
			drop(live.inputs, &live.ninputs, index);
			poke();
		} else
			done(pa_context_get_sink_input_info(c, index, input_info, NULL));
	} else if (facility == PA_SUBSCRIPTION_EVENT_SOURCE) {
		if (kind == PA_SUBSCRIPTION_EVENT_REMOVE) {
			drop(live.sources, &live.nsources, index);
			poke();
		} else
			done(pa_context_get_source_info_by_index(c, index, source_info, NULL));
	} else if (facility == PA_SUBSCRIPTION_EVENT_CARD) {
		if (kind == PA_SUBSCRIPTION_EVENT_REMOVE) {
			drop_card(index);
			poke();
		} else
			done(pa_context_get_card_info_by_index(c, index, card_info, NULL));
	} else if (facility == PA_SUBSCRIPTION_EVENT_SERVER)
		done(pa_context_get_server_info(c, server_info, NULL));
}

static void connect_now(void);
static void retry_later(pa_context *old);

static void retry(pa_mainloop_api *a, pa_time_event *e, const struct timeval *tv, void *u)
{
	(void)tv;
	a->time_free(e);
	if (u)
		pa_context_unref(u);   /* (the one that failed: let go of here, outside its own callback) */
	connect_now();
}

/* connected again in a few seconds (old: the context that failed, let go of then) */
static void retry_later(pa_context *old)
{
	struct timeval tv;
	pa_mainloop_api *a = pa_threaded_mainloop_get_api(loop);
	a->time_new(a, pa_timeval_add(pa_gettimeofday(&tv), 3 * PA_USEC_PER_SEC), retry, old);
}

static void state(pa_context *c, void *u)
{
	(void)u;
	switch (pa_context_get_state(c)) {
	case PA_CONTEXT_READY:
		live.connected = 1;
		live.nsinks = live.ninputs = live.nsources = live.ncards = 0;
		pa_context_set_subscribe_callback(c, subscribed, NULL);
		done(pa_context_subscribe(c, PA_SUBSCRIPTION_MASK_SINK | PA_SUBSCRIPTION_MASK_SINK_INPUT | PA_SUBSCRIPTION_MASK_SOURCE |
		                          PA_SUBSCRIPTION_MASK_CARD | PA_SUBSCRIPTION_MASK_SERVER, NULL, NULL));
		done(pa_context_get_server_info(c, server_info, NULL));
		done(pa_context_get_sink_info_list(c, sink_info, NULL));
		done(pa_context_get_source_info_list(c, source_info, NULL));
		done(pa_context_get_card_info_list(c, card_info, NULL));
		done(pa_context_get_sink_input_info_list(c, input_info, NULL));
		poke();
		break;
	case PA_CONTEXT_FAILED:
	case PA_CONTEXT_TERMINATED: {   /* (the server went: tried again in a few seconds) */
		live.connected = 0;
		live.nsinks = live.ninputs = live.nsources = live.ncards = 0;
		poke();
		ctx = NULL;
		retry_later(c);
		break;
	}
	default:
		break;
	}
}

static void connect_now(void)   /* (libpulse's thread, or with the lock held) */
{
	pa_proplist *pl = pa_proplist_new();
	pa_proplist_sets(pl, PA_PROP_APPLICATION_NAME, "Deskpad");
	pa_proplist_sets(pl, PA_PROP_APPLICATION_ID, "org.deskpad.Volume");
	pa_proplist_sets(pl, PA_PROP_APPLICATION_ICON_NAME, "multimedia-volume-control");
	ctx = pa_context_new_with_proplist(pa_threaded_mainloop_get_api(loop), "Deskpad", pl);
	pa_proplist_free(pl);
	if (!ctx) {
		retry_later(NULL);
		return;
	}
	pa_context_set_state_callback(ctx, state, NULL);
	/* (no server yet, PipeWire still starting: it fails, and is tried again every few seconds; libpulse's own
	   waiting, NOFAIL, hears of a new server only over the session bus, which may not be there) */
	pa_context *c = ctx;
	if (pa_context_connect(c, NULL, PA_CONTEXT_NOFLAGS, NULL) < 0 && ctx == c) {
		/* (failed at once, and its state hasn't said so: else state() took care of it, and of trying again) */
		ctx = NULL;
		retry_later(c);
	}
}

/* ---------- the UI's side ---------- */

static void readable(void *arg)
{
	(void)arg;
	char buf[256];
	while (read(wake[0], buf, sizeof buf) > 0)
		;
	if (changed_cb)
		changed_cb();
}

void sound_start(void (*changes)(void))
{
	changed_cb = changes;
	if (loop)   /* (started already: a window opened again) */
		return;
	if (pipe2(wake, O_NONBLOCK | O_CLOEXEC) != 0 || !(loop = pa_threaded_mainloop_new()))
		return;
	ui_watch(wake[0], readable, NULL);
	pa_threaded_mainloop_lock(loop);
	connect_now();
	pa_threaded_mainloop_unlock(loop);
	pa_threaded_mainloop_start(loop);
}

void sound_get(Sound *out)
{
	if (!loop) {
		memset(out, 0, sizeof *out);
		return;
	}
	pa_threaded_mainloop_lock(loop);
	*out = live;
	pa_threaded_mainloop_unlock(loop);
}

const Node *sound_default(const Sound *s)
{
	for (int i = 0; i < s->nsinks; i++)
		if (!strcmp(s->sinks[i].name, s->default_sink))
			return &s->sinks[i];
	return s->nsinks ? &s->sinks[0] : NULL;
}

/* the volume as it is (its balance kept, or set), at `percent` */
static void make_volume(pa_cvolume *cv, const pa_channel_map *map, int percent, int balance)
{
	pa_volume_t v = (pa_volume_t)((double)PA_VOLUME_NORM * (percent < 0 ? 0 : percent) / 100.0 + 0.5);
	pa_cvolume_set(cv, cv->channels, v);
	if (balance && pa_channel_map_can_balance(map))
		pa_cvolume_set_balance(cv, map, balance / 100.0);
}

typedef struct { int percent, balance; } Want;

static void set_sink(pa_context *c, const pa_sink_info *i, int eol, void *u)
{
	Want *w = u;
	if (!eol && i) {
		pa_cvolume cv = i->volume;
		make_volume(&cv, &i->channel_map, w->percent, w->balance);
		done(pa_context_set_sink_volume_by_index(c, i->index, &cv, NULL, NULL));
	}
	if (eol)
		pa_xfree(w);
}

static void set_input(pa_context *c, const pa_sink_input_info *i, int eol, void *u)
{
	Want *w = u;
	if (!eol && i) {
		pa_cvolume cv = i->volume;
		make_volume(&cv, &i->channel_map, w->percent, w->balance);
		done(pa_context_set_sink_input_volume(c, i->index, &cv, NULL, NULL));
	}
	if (eol)
		pa_xfree(w);
}

/* (the channels, and how they're laid out, are asked for first: the volume is set for each of them) */
void sound_set_volume(int input, uint32_t index, int percent, int balance)
{
	if (!loop)
		return;
	pa_threaded_mainloop_lock(loop);
	Want *w = pa_xnew(Want, 1);
	w->percent = percent;
	w->balance = balance;
	pa_operation *o = !ctx || pa_context_get_state(ctx) != PA_CONTEXT_READY ? NULL :
	                  input ? pa_context_get_sink_input_info(ctx, index, set_input, w) :
	                          pa_context_get_sink_info_by_index(ctx, index, set_sink, w);
	if (!o)
		pa_xfree(w);
	done(o);
	pa_threaded_mainloop_unlock(loop);
}

void sound_set_mute(int input, uint32_t index, int mute)
{
	if (!loop)
		return;
	pa_threaded_mainloop_lock(loop);
	if (ctx && pa_context_get_state(ctx) == PA_CONTEXT_READY)
		done(input ? pa_context_set_sink_input_mute(ctx, index, mute, NULL, NULL)
		           : pa_context_set_sink_mute_by_index(ctx, index, mute, NULL, NULL));
	pa_threaded_mainloop_unlock(loop);
}

void sound_move(uint32_t input, uint32_t sink)
{
	if (!loop)
		return;
	pa_threaded_mainloop_lock(loop);
	if (ctx && pa_context_get_state(ctx) == PA_CONTEXT_READY)
		done(pa_context_move_sink_input_by_index(ctx, input, sink, NULL, NULL));
	pa_threaded_mainloop_unlock(loop);
}

void sound_set_default(const char *sink_name)
{
	if (!loop)
		return;
	pa_threaded_mainloop_lock(loop);
	if (ctx && pa_context_get_state(ctx) == PA_CONTEXT_READY)
		done(pa_context_set_default_sink(ctx, sink_name, NULL, NULL));
	pa_threaded_mainloop_unlock(loop);
}

void sound_set_default_source(const char *source_name)
{
	if (!loop)
		return;
	pa_threaded_mainloop_lock(loop);
	if (ctx && pa_context_get_state(ctx) == PA_CONTEXT_READY)
		done(pa_context_set_default_source(ctx, source_name, NULL, NULL));
	pa_threaded_mainloop_unlock(loop);
}

void sound_set_profile(uint32_t card, const char *profile)
{
	if (!loop)
		return;
	pa_threaded_mainloop_lock(loop);
	if (ctx && pa_context_get_state(ctx) == PA_CONTEXT_READY)
		done(pa_context_set_card_profile_by_index(ctx, card, profile, NULL, NULL));
	pa_threaded_mainloop_unlock(loop);
}

