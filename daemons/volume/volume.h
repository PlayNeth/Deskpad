/* deskpad-volume: the volume icon in the taskbar's tray, and the volumes that pop up from it (once Windows
 * 2000's sndvol32), on PulseAudio's client library (libpulse): PulseAudio itself, or PipeWire through pipewire-pulse. */
#ifndef DESKPAD_VOLUME_H
#define DESKPAD_VOLUME_H

#include "ui.h"
#include "config.h"
#include "i18n.h"
#include "sound.h"
#include "evsound.h"
#include "trayicon.h"

#define VOLUME_STEP 5   /* (the sliders' notches, and the wheel's: 5%) */

static inline int volume_snap(int v)   /* (to a slider's nearest notch) */
{
	v = (v + VOLUME_STEP / 2) / VOLUME_STEP * VOLUME_STEP;
	return v > 100 ? 100 : v < 0 ? 0 : v;
}

/* main.c: the Volume Change sound, once the volume's stopped moving (as Windows dinged when you let go) */
void volume_ding(void);
/* popup.c: the device it all plays on and its volume, and each program's; from the speaker's icon (NULL: by the pointer) */
void popup_open(const TrayIcon *icon, const Sound *s);
void popup_close(void);
int popup_there(void);
void popup_update(const Sound *s);
int popup_event(XEvent *e, Window icon);   /* (every X event, from the program's hook: 1 when it's done with) */

#endif
