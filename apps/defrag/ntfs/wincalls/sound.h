#ifndef DESKPAD_NTFS_SOUND_H
#define DESKPAD_NTFS_SOUND_H

/* whether a volume (an ntfs_volume) holds together: 1; 0: it has errors; -1: no memory; -2: told to stop meanwhile */
int volume_sound(void *volume, int (*stopped)(void *));

#endif
