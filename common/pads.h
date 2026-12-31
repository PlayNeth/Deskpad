/* Game controllers: every joystick the kernel has (/dev/input/js*), and for PlayStation ones (DualShock 4,
 * DualSense: the kernel's hid-playstation or hid-sony) their light bar, player lights and battery, through
 * the kernel's LEDs (ported from XControl). The settings: deskpad.conf [controllers] lightbar (#rrggbb),
 * brightness (0..100), player_lights (auto, off, 1..4); Deskpad puts them on a controller when it's
 * connected. Writing the LEDs needs 70-deskpad-controllers.rules (installed with Deskpad). */
#ifndef DESKPAD_PADS_H
#define DESKPAD_PADS_H

#define PADS_MAX 16

typedef struct {
	char name[128];
	char js[32];            /* /dev/input/jsN */
	char key[64];           /* its MAC address (the same over USB and Bluetooth), else its js node */
	int playstation;        /* a DualShock 4 or DualSense with the kernel's driver */
	int dualsense;
	int bluetooth;
	char leds[4][300];      /* red, green, blue, global (DualShock 4); or [0] the rgb:indicator (DualSense) */
	int rgb;                /* (DualSense: one multicolor LED) */
	char players[5][300];   /* the DualSense's player lights, left to right */
	int nplayers;
	char battery[300];      /* its power_supply folder, or "" */
} Pad;

/* whether these are the numbers of a DualShock 4 (or its USB adapter) or a DualSense */
int pads_playstation(unsigned vendor, unsigned product);
int pads_find(Pad *out, int max);
/* the battery: percent (-1: none), and its status ("Charging", "Discharging"...) */
int pads_battery(const Pad *p, char *status, int n);
int pads_lightbar_writable(const Pad *p);
/* "#rrggbb" at brightness 0..100; 0 on success */
int pads_set_lightbar(const Pad *p, const char *color, int brightness);
int pads_set_player(const Pad *p, int player);   /* 1..4, 0: off */
/* the saved settings put on every PlayStation controller (player numbers in the order they're found) */
void pads_apply_saved(void);

#endif
