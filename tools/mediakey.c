/* deskpad-mediakey play-pause|stop|next|previous: a media key, sent over MPRIS (the session bus) to the player
 * it's meant for: the one playing, else one paused, else any (playerctld first when it's running: it knows
 * which was used last). Deskpad runs it for the keys (common/hotkeys.c); it works with any MPRIS player:
 * Media Player, the web browsers, Spotify, mpv with its plugin... */
#include "sdbus.h"

#include <stdio.h>
#include <string.h>

#define PREFIX "org.mpris.MediaPlayer2."
#define TIMEOUT 1000000   /* (µs: a player that hangs isn't waited for long) */

static sd_bus *bus;

/* 3 playing, 2 paused, 1 stopped or not saying */
static int rank(const char *name)
{
	sd_bus_message *m = NULL, *reply = NULL;
	const char *status = "";
	int r = 1;
	if (sd_bus_message_new_method_call(bus, &m, name, "/org/mpris/MediaPlayer2", "org.freedesktop.DBus.Properties",
	                                   "Get") >= 0 &&
	    sd_bus_message_append(m, "ss", "org.mpris.MediaPlayer2.Player", "PlaybackStatus") >= 0 &&
	    sd_bus_call(bus, m, TIMEOUT, NULL, &reply) >= 0 && sd_bus_message_read(reply, "v", "s", &status) > 0)
		r = !strcmp(status, "Playing") ? 3 : !strcmp(status, "Paused") ? 2 : 1;
	sd_bus_message_unref(reply);
	sd_bus_message_unref(m);
	return r;
}

int main(int argc, char **argv)
{
	static const char *const cmds[][2] = {
	    {"play-pause", "PlayPause"}, {"stop", "Stop"}, {"next", "Next"}, {"previous", "Previous"}};
	const char *method = NULL;
	for (size_t i = 0; argc == 2 && i < sizeof cmds / sizeof *cmds; i++)
		if (!strcmp(argv[1], cmds[i][0]))
			method = cmds[i][1];
	if (!method) {
		fprintf(stderr, "usage: deskpad-mediakey play-pause|stop|next|previous\n");
		return 2;
	}
	if (sd_bus_open_user(&bus) < 0)
		return 1;
	sd_bus_message *m = NULL, *reply = NULL;
	char best[256] = "";
	int best_rank = 0, best_ctld = 0;
	if (sd_bus_message_new_method_call(bus, &m, "org.freedesktop.DBus", "/org/freedesktop/DBus",
	                                   "org.freedesktop.DBus", "ListNames") >= 0 &&
	    sd_bus_call(bus, m, TIMEOUT, NULL, &reply) >= 0 && sd_bus_message_enter_container(reply, 'a', "s") > 0) {
		const char *name;
		while (sd_bus_message_read(reply, "s", &name) > 0) {
			if (strncmp(name, PREFIX, sizeof PREFIX - 1) || strlen(name) >= sizeof best)
				continue;
			int r = rank(name), ctld = !strcmp(name, PREFIX "playerctld");
			if (r > best_rank || (r == best_rank && ctld && !best_ctld)) {
				snprintf(best, sizeof best, "%s", name);
				best_rank = r, best_ctld = ctld;
			}
		}
	}
	sd_bus_message_unref(reply);
	sd_bus_message_unref(m);
	int ok = 0;
	if (*best) {
		m = reply = NULL;
		ok = sd_bus_message_new_method_call(bus, &m, best, "/org/mpris/MediaPlayer2", "org.mpris.MediaPlayer2.Player",
		                                    method) >= 0 &&
		     sd_bus_call(bus, m, TIMEOUT, NULL, &reply) >= 0;
		sd_bus_message_unref(reply);
		sd_bus_message_unref(m);
	}
	sd_bus_flush_close_unref(bus);
	return ok ? 0 : 1;
}
