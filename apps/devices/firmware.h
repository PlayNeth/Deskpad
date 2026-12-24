/* The firmware a device runs, as far as the kernel lets anyone read it. */
#ifndef DESKPAD_DEVICES_FIRMWARE_H
#define DESKPAD_DEVICES_FIRMWARE_H

enum { FW_LINE = 160, FW_MAX = 64 };

/* what's known for the device whose folder in /sys this is, a line for each of its parts ("Video BIOS: 113-...", or
   the version alone when there's only the one), the main one first; how many (0: it doesn't say) */
int firmware_read(const char *sys, char line[][FW_LINE], int max);

#endif
