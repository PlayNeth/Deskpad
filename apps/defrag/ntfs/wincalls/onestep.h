/* A change to an NTFS volume's own records, written so that there's never a moment when it's half there (onestep.c). */
#ifndef ONESTEP_H
#define ONESTEP_H

void onestep_begin(ntfs_volume *vol);

/* undo: what was written since is forgotten: 0. Otherwise it's put on the disk in an order that's safe: 1; when there's no
   such order, nothing's written: 0. -1: the disk (or the memory) failed */
int onestep_end(ntfs_volume *vol, int undo);

/* the runs of clusters that the volume's records themselves took meanwhile (a list's, the MFT's as it got longer), one at a
   time, each once; 0: no more */
int onestep_taken(long long *lcn, long long *count);

extern int onestep_stepped;       /* the one record that was in use was written, or half */
extern int onestep_mft_changed;   /* the MFT's own record was among it (undone, the one in memory isn't the disk's) */

#endif
