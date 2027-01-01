/* Event sounds, as Windows had them (Control Panel > Sounds and Multimedia > Sounds): a sound for starting and
 * leaving Deskpad, for messages, for windows opening, closing, minimizing, for a device plugged in or out...
 * deskpad.conf [sounds] EVENT = a name from the sound theme (the freedesktop.org theme's: dialog-warning...), a
 * file's path, or none; not there: the Deskpad Default scheme's. Found in Deskpad's own sound theme, then
 * freedesktop.org's; a name with a sound for each time of day (NAME-morning, -afternoon, -night: from 5:00, 12:00
 * and 18:00) plays the one for now. Played by paplay (PulseAudio, PipeWire), else pw-play, else aplay,
 * one at a time: a new one stops the one before. */
#ifndef DESKPAD_EVSOUND_H
#define DESKPAD_EVSOUND_H

#include <stddef.h>

typedef struct {
	const char *id;     /* deskpad.conf's key */
	const char *name;   /* (N_: translate it where shown) */
	const char *def;    /* the Deskpad Default scheme's: theme names, '|' between ones to try ("": none) */
} SoundEvent;

extern const SoundEvent sound_events[];
extern const int nsound_events;

/* the file for a theme name or a path (NULL/"none"/"": none); 1 when found */
int sound_find(const char *name, char *out, size_t n);
/* the sound an event has, as set (or its scheme's default); "" when none */
void sound_event_value(const char *id, char *out, size_t n);
void sound_play_file(const char *path);
void sound_play_note(const char *path);   /* (the same, but not over one that says more: a device taken out...) */
void sound_event(const char *id);   /* played, if it has a sound */
/* the same, the player a child of the caller's (one that ignores SIGCHLD: nothing to reap), so the caller can
   tell when it's done (kill(pid, 0)); its pid, 0 when there's no sound */
int sound_event_child(const char *id);
/* the sound theme's sounds, by name (sorted); how many */
int sound_theme_names(char (*out)[64], int max);

#endif
