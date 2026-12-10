/* The sound server, through libpulse (PulseAudio itself, or PipeWire through pipewire-pulse): what it has
 * (devices, programs playing, recording devices, sound cards and their profiles), kept up to date in a thread
 * of libpulse's own and handed to the toolkit's loop. Used by the volume icon, Volume Control and the Control
 * Panel's Sounds and Multimedia. */
#ifndef DESKPAD_SOUND_H
#define DESKPAD_SOUND_H

#include <stdint.h>

#define MAX_SINKS 16
#define MAX_SOURCES 16
#define MAX_INPUTS 32
#define MAX_CARDS 16
#define MAX_PROFILES 24

/* a device (sink or source) or a program's sound (sink input), as the sound server last told */
typedef struct {
	uint32_t index;
	char name[128];      /* (a device's name: what the default is set by) */
	char desc[128];      /* "Built-in Audio Analog Stereo"; a program's name */
	char icon[64];
	int volume;          /* percent of normal (100: full; more is amplified) */
	int balance;         /* -100 (left) .. 100 (right); 0 for mono */
	int mute, channels;
	uint32_t sink;       /* (a program's: the device it plays on) */
	uint32_t card;       /* (a device's sound card, PA_INVALID_INDEX for none) */
} Node;

/* a sound card, and the ways it can be used (profiles: stereo, surround, a headset's music or calls...) */
typedef struct {
	uint32_t index;
	char name[128], desc[128];
	struct { char name[96], desc[128]; int available; } profiles[MAX_PROFILES];
	int nprofiles;
	char active[96];
} Card;

typedef struct {
	int connected;
	char server[128];    /* "pulseaudio", "PulseAudio (on PipeWire 1.2.7)" */
	Node sinks[MAX_SINKS], sources[MAX_SOURCES], inputs[MAX_INPUTS];
	int nsinks, nsources, ninputs;
	Card cards[MAX_CARDS];
	int ncards;
	char default_sink[128], default_source[128];
} Sound;

/* the connection, in a thread of its own; changes() is called (in the toolkit's loop) when what it knows
   changed: sound_get() copies it */
void sound_start(void (*changes)(void));
void sound_get(Sound *out);
void sound_set_volume(int input, uint32_t index, int percent, int balance);   /* input: a program's, or a device's */
void sound_set_mute(int input, uint32_t index, int mute);
void sound_move(uint32_t input, uint32_t sink);                             /* a program to another device */
void sound_set_default(const char *sink_name);
void sound_set_default_source(const char *source_name);
void sound_set_profile(uint32_t card, const char *profile);
const Node *sound_default(const Sound *s);          /* the default output (NULL: none) */
const Node *sound_default_source(const Sound *s);   /* the default recording device (NULL: none) */

#endif
