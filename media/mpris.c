/* MPRIS: Media Player on the session bus (org.mpris.MediaPlayer2.deskpad_media.instance<pid>), so the
 * keyboard's media keys (deskpad-mediakey) and anything else that speaks MPRIS can play, pause, skip and seek
 * it, and see what's playing. player.c says how things are (player_mpris_state) and does what's asked. */
#include "media.h"
#include "bus.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define PATH "/org/mpris/MediaPlayer2"
#define ROOT "org.mpris.MediaPlayer2"
#define PLAYER "org.mpris.MediaPlayer2.Player"
#define NO_TRACK "/org/mpris/MediaPlayer2/TrackList/NoTrack"

static sd_bus *bus;
static MprisState last;      /* (what was said last; its path copied) */
static char last_path[4096];
static double last_at;       /* (when last.position was read: seconds, monotonic) */

static double now_s(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

static int64_t usec(double s)
{
	return (int64_t)llround(s * 1e6);
}

/* D-Bus takes UTF-8 only: a bad byte (a file name's, an old tag's) as '?' */
static void clean_utf8(char *out, size_t n, const char *s)
{
	size_t o = 0;
	const unsigned char *p = (const unsigned char *)s;
	while (*p && o + 4 < n) {
		int len = *p < 0x80 ? 1 : (*p & 0xe0) == 0xc0 && *p >= 0xc2 ? 2 : (*p & 0xf0) == 0xe0 ? 3 :
		          (*p & 0xf8) == 0xf0 && *p <= 0xf4 ? 4 : 0;
		for (int i = 1; i < len; i++)
			if ((p[i] & 0xc0) != 0x80)
				len = 0;
		if (len == 3 && ((p[0] == 0xe0 && p[1] < 0xa0) || (p[0] == 0xed && p[1] >= 0xa0)))
			len = 0;   /* (overlong; a surrogate) */
		if (len == 4 && ((p[0] == 0xf0 && p[1] < 0x90) || (p[0] == 0xf4 && p[1] >= 0x90)))
			len = 0;
		if (!len) {
			out[o++] = '?';
			p++;
			continue;
		}
		memcpy(out + o, p, (size_t)len);
		o += (size_t)len, p += len;
	}
	out[o] = 0;
}

static void file_uri(char *out, size_t n, const char *path)
{
	static const char hex[] = "0123456789ABCDEF";
	size_t o = (size_t)snprintf(out, n, "file://");
	for (const unsigned char *p = (const unsigned char *)path; *p && o + 4 < n; p++) {
		if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || strchr("/-._~", *p))
			out[o++] = (char)*p;
		else {
			out[o++] = '%';
			out[o++] = hex[*p >> 4];
			out[o++] = hex[*p & 15];
		}
	}
	out[o] = 0;
}

static void track_id(char *out, size_t n, const MprisState *st)
{
	if (st->info && st->track >= 0)
		snprintf(out, n, "/org/deskpad/media/track/%d", st->track);
	else
		snprintf(out, n, NO_TRACK);
}

/* ---------- org.mpris.MediaPlayer2 ---------- */

static int m_raise(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	player_mpris_do(MPRIS_RAISE);
	return sd_bus_reply_method_return(m, "");
}

static int m_quit(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	int r = sd_bus_reply_method_return(m, "");
	player_mpris_do(MPRIS_QUIT);
	return r;
}

static int p_true(sd_bus *b, const char *path, const char *iface, const char *prop, sd_bus_message *reply, void *ud,
                  sd_bus_error *err)
{
	return sd_bus_message_append(reply, "b", 1);
}

static int p_false(sd_bus *b, const char *path, const char *iface, const char *prop, sd_bus_message *reply, void *ud,
                   sd_bus_error *err)
{
	return sd_bus_message_append(reply, "b", 0);
}

static int p_identity(sd_bus *b, const char *path, const char *iface, const char *prop, sd_bus_message *reply,
                      void *ud, sd_bus_error *err)
{
	char s[256];
	clean_utf8(s, sizeof s, _("Media Player"));
	return sd_bus_message_append(reply, "s", s);
}

static int p_entry(sd_bus *b, const char *path, const char *iface, const char *prop, sd_bus_message *reply, void *ud,
                   sd_bus_error *err)
{
	return sd_bus_message_append(reply, "s", "deskpad-media");
}

static int p_schemes(sd_bus *b, const char *path, const char *iface, const char *prop, sd_bus_message *reply,
                     void *ud, sd_bus_error *err)
{
	return sd_bus_message_append(reply, "as", 1, "file");
}

static int p_types(sd_bus *b, const char *path, const char *iface, const char *prop, sd_bus_message *reply, void *ud,
                   sd_bus_error *err)
{
	return sd_bus_message_append(reply, "as", 0);
}

static const sd_bus_vtable root_vtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("Raise", "", "", m_raise, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("Quit", "", "", m_quit, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_PROPERTY("CanQuit", "b", p_true, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("CanRaise", "b", p_true, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("HasTrackList", "b", p_false, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("Identity", "s", p_identity, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("DesktopEntry", "s", p_entry, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("SupportedUriSchemes", "as", p_schemes, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("SupportedMimeTypes", "as", p_types, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_VTABLE_END};

/* ---------- org.mpris.MediaPlayer2.Player ---------- */

static int do_method(sd_bus_message *m, int what)
{
	player_mpris_do(what);
	mpris_update();
	return sd_bus_reply_method_return(m, "");
}

static int m_play(sd_bus_message *m, void *ud, sd_bus_error *err) { return do_method(m, MPRIS_PLAY); }
static int m_pause(sd_bus_message *m, void *ud, sd_bus_error *err) { return do_method(m, MPRIS_PAUSE); }
static int m_play_pause(sd_bus_message *m, void *ud, sd_bus_error *err) { return do_method(m, MPRIS_PLAY_PAUSE); }
static int m_stop(sd_bus_message *m, void *ud, sd_bus_error *err) { return do_method(m, MPRIS_STOP); }
static int m_next(sd_bus_message *m, void *ud, sd_bus_error *err) { return do_method(m, MPRIS_NEXT); }
static int m_previous(sd_bus_message *m, void *ud, sd_bus_error *err) { return do_method(m, MPRIS_PREVIOUS); }

/* to a place: past the end is the next one, as the specification has it */
static void seek_to(const MprisState *st, double t)
{
	if (st->info && st->info->duration > 0 && t > st->info->duration)
		player_mpris_do(MPRIS_NEXT);
	else
		player_mpris_seek(t < 0 ? 0 : t);
	mpris_update();
}

static int m_seek(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	int64_t off;
	int r = sd_bus_message_read(m, "x", &off);
	if (r < 0)
		return r;
	MprisState st;
	player_mpris_state(&st);
	if (st.can_seek)
		seek_to(&st, st.position + off / 1e6);
	return sd_bus_reply_method_return(m, "");
}

static int m_set_position(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	const char *id;
	int64_t to;
	int r = sd_bus_message_read(m, "ox", &id, &to);
	if (r < 0)
		return r;
	MprisState st;
	char cur[64];
	player_mpris_state(&st);
	track_id(cur, sizeof cur, &st);
	/* (another track's id, or a place outside this one: ignored, as the specification says) */
	if (st.can_seek && !strcmp(id, cur) && to >= 0 && to <= usec(st.info->duration))
		seek_to(&st, to / 1e6);
	return sd_bus_reply_method_return(m, "");
}

static int m_open_uri(sd_bus_message *m, void *ud, sd_bus_error *err)
{
	return sd_bus_error_set(err, "org.mpris.MediaPlayer2.Player.Error.NotSupported", "Opening addresses isn't supported");
}

static int p_status(sd_bus *b, const char *path, const char *iface, const char *prop, sd_bus_message *reply, void *ud,
                    sd_bus_error *err)
{
	MprisState st;
	player_mpris_state(&st);
	return sd_bus_message_append(reply, "s", st.status == 1 ? "Playing" : st.status == 2 ? "Paused" : "Stopped");
}

static int p_rate(sd_bus *b, const char *path, const char *iface, const char *prop, sd_bus_message *reply, void *ud,
                  sd_bus_error *err)
{
	return sd_bus_message_append(reply, "d", 1.0);
}

static int p_metadata(sd_bus *b, const char *path, const char *iface, const char *prop, sd_bus_message *reply,
                      void *ud, sd_bus_error *err)
{
	MprisState st;
	player_mpris_state(&st);
	char id[64];
	track_id(id, sizeof id, &st);
	int r = sd_bus_message_open_container(reply, 'a', "{sv}");
	if (r >= 0)
		r = sd_bus_message_append(reply, "{sv}", "mpris:trackid", "o", id);
	if (r >= 0 && st.info) {
		const MediaInfo *in = st.info;
		char s[1024];
		if (in->duration > 0)
			r = sd_bus_message_append(reply, "{sv}", "mpris:length", "x", usec(in->duration));
		clean_utf8(s, sizeof s, in->title);
		if (r >= 0 && *s)
			r = sd_bus_message_append(reply, "{sv}", "xesam:title", "s", s);
		clean_utf8(s, sizeof s, in->artist);
		if (r >= 0 && *s)
			r = sd_bus_message_append(reply, "{sv}", "xesam:artist", "as", 1, s);
		clean_utf8(s, sizeof s, in->album);
		if (r >= 0 && *s)
			r = sd_bus_message_append(reply, "{sv}", "xesam:album", "s", s);
		if (r >= 0 && st.path) {
			char uri[3 * 4096 + 8];
			file_uri(uri, sizeof uri, st.path);
			r = sd_bus_message_append(reply, "{sv}", "xesam:url", "s", uri);
		}
	}
	return r < 0 ? r : sd_bus_message_close_container(reply);
}

static int p_volume(sd_bus *b, const char *path, const char *iface, const char *prop, sd_bus_message *reply, void *ud,
                    sd_bus_error *err)
{
	MprisState st;
	player_mpris_state(&st);
	return sd_bus_message_append(reply, "d", st.volume);
}

static int set_volume(sd_bus *b, const char *path, const char *iface, const char *prop, sd_bus_message *value,
                      void *ud, sd_bus_error *err)
{
	double v;
	int r = sd_bus_message_read(value, "d", &v);
	if (r < 0)
		return r;
	player_mpris_volume(isfinite(v) ? v < 0 ? 0 : v > 1 ? 1 : v : 1);
	mpris_update();
	return 0;
}

static int p_position(sd_bus *b, const char *path, const char *iface, const char *prop, sd_bus_message *reply,
                      void *ud, sd_bus_error *err)
{
	MprisState st;
	player_mpris_state(&st);
	return sd_bus_message_append(reply, "x", usec(st.position));
}

/* CanGoNext, CanGoPrevious, CanPlay, CanPause, CanSeek */
static int p_can(sd_bus *b, const char *path, const char *iface, const char *prop, sd_bus_message *reply, void *ud,
                 sd_bus_error *err)
{
	MprisState st;
	player_mpris_state(&st);
	int v = !strcmp(prop, "CanGoNext") ? st.can_next : !strcmp(prop, "CanGoPrevious") ? st.can_prev :
	        !strcmp(prop, "CanSeek") ? st.can_seek : st.can_play;
	return sd_bus_message_append(reply, "b", v);
}

#define CHANGES SD_BUS_VTABLE_PROPERTY_EMITS_CHANGE
static const sd_bus_vtable player_vtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("Next", "", "", m_next, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("Previous", "", "", m_previous, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("Pause", "", "", m_pause, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("PlayPause", "", "", m_play_pause, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("Stop", "", "", m_stop, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("Play", "", "", m_play, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("Seek", "x", "", m_seek, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("SetPosition", "ox", "", m_set_position, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("OpenUri", "s", "", m_open_uri, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_SIGNAL("Seeked", "x", 0),
    SD_BUS_PROPERTY("PlaybackStatus", "s", p_status, 0, CHANGES),
    SD_BUS_PROPERTY("Rate", "d", p_rate, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("MinimumRate", "d", p_rate, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("MaximumRate", "d", p_rate, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("Metadata", "a{sv}", p_metadata, 0, CHANGES),
    SD_BUS_WRITABLE_PROPERTY("Volume", "d", p_volume, set_volume, 0, CHANGES),
    SD_BUS_PROPERTY("Position", "x", p_position, 0, 0),   /* (asked for: never announced, Seeked says the jumps) */
    SD_BUS_PROPERTY("CanGoNext", "b", p_can, 0, CHANGES),
    SD_BUS_PROPERTY("CanGoPrevious", "b", p_can, 0, CHANGES),
    SD_BUS_PROPERTY("CanPlay", "b", p_can, 0, CHANGES),
    SD_BUS_PROPERTY("CanPause", "b", p_can, 0, CHANGES),
    SD_BUS_PROPERTY("CanSeek", "b", p_can, 0, CHANGES),
    SD_BUS_PROPERTY("CanControl", "b", p_true, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_VTABLE_END};

void mpris_start(void)
{
	bus = bus_session();
	if (!bus)
		return;
	char name[96];
	snprintf(name, sizeof name, ROOT ".deskpad_media.instance%ld", (long)getpid());
	if (sd_bus_add_object_vtable(bus, NULL, PATH, ROOT, root_vtable, NULL) < 0 ||
	    sd_bus_add_object_vtable(bus, NULL, PATH, PLAYER, player_vtable, NULL) < 0 ||
	    sd_bus_request_name(bus, name, 0) < 0) {
		bus = NULL;
		return;
	}
	player_mpris_state(&last);
	if (last.path)
		snprintf(last_path, sizeof last_path, "%s", last.path);
	last_at = now_s();
	bus_kick();
}

void mpris_update(void)
{
	if (!bus)
		return;
	MprisState st;
	player_mpris_state(&st);
	double now = now_s();
	const char *changed[10];
	int n = 0;
	int same_track = st.info == last.info && st.track == last.track && !strcmp(st.path ? st.path : "", last_path);
	if (st.status != last.status)
		changed[n++] = "PlaybackStatus";
	if (!same_track)
		changed[n++] = "Metadata";
	if (st.volume != last.volume)
		changed[n++] = "Volume";
	if (st.can_next != last.can_next)
		changed[n++] = "CanGoNext";
	if (st.can_prev != last.can_prev)
		changed[n++] = "CanGoPrevious";
	if (st.can_play != last.can_play) {
		changed[n++] = "CanPlay";
		changed[n++] = "CanPause";
	}
	if (st.can_seek != last.can_seek)
		changed[n++] = "CanSeek";
	changed[n] = NULL;
	if (n)
		sd_bus_emit_properties_changed_strv(bus, PATH, PLAYER, (char **)changed);
	/* a jump: further than playing on (or standing still) would have gone */
	double expect = last.position + (last.status == 1 ? now - last_at : 0);
	int seeked = same_track && st.info && fabs(st.position - expect) > 1.0;
	if (seeked)
		sd_bus_emit_signal(bus, PATH, PLAYER, "Seeked", "x", usec(st.position));
	last = st;
	snprintf(last_path, sizeof last_path, "%s", st.path ? st.path : "");
	last_at = now;
	if (n || seeked)
		bus_kick();
}
