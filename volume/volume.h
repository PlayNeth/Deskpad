/* deskpad-volume: the volume icon in the taskbar's tray, its slider, and Volume Control (Windows 2000's
 * sndvol32), on PulseAudio's client library (libpulse): PulseAudio itself, or PipeWire through pipewire-pulse. */
#ifndef DESKPAD_VOLUME_H
#define DESKPAD_VOLUME_H

#include "ui.h"
#include "config.h"
#include "i18n.h"
#include "sound.h"
#include "evsound.h"

/* mixer.c: Volume Control */
void mixer_open(void);
/* main.c: the Volume Change sound, once the volume's stopped moving (as Windows dinged when you let go) */
void volume_ding(void);
void mixer_update(const Sound *s);

#endif
