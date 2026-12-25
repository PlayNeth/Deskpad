/* What can go from pacman's downloaded packages, for Disk Cleanup and Add/Remove Programs (deskpad-cleanup-helper works it
   out the same way: tests/cleantest) */
#ifndef DESKPAD_PKGCACHE_H
#define DESKPAD_PKGCACHE_H

/* pacman is at work: its lock is there (local: /var/lib/pacman/local, beside it), or it is among proc's programs (a
   download only, checkupdates' own database). What it has just downloaded isn't installed yet, and is about to be */
int pkgcache_busy(const char *local, const char *proc);
/* a thing in the cache that can go: a package of a version that isn't installed, name-version-release-arch.pkg.tar.* (.sig
   too), or a folder a download left behind, download-XXXXXX, which pacman makes and doesn't always take away */
int pkgcache_old(const char *path, const char *local);
int pkgcache_folders(const char *cache);   /* how many of those folders there are */

#endif
