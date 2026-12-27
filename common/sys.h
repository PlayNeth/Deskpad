/* The system, as every program deals with it: programs started, and what's small to read. */
#ifndef DESKPAD_SYS_H
#define DESKPAD_SYS_H

#include <stddef.h>
#include <stdio.h>
#include <sys/types.h>

/* started on its own: not waited for, and it goes on when this one ends (argv[0] is looked for in PATH) */
void sys_spawn(char *const argv[]);
/* the same in a folder (NULL: this one's), once ready(arg) has been called in what's to become it (its environment):
   0 when it could be tried */
int sys_spawn_in(char *const argv[], const char *dir, void (*ready)(void *arg), void *arg);
void argv_free(char **argv);                              /* (one that's all malloc'd, and what's in it) */
/* a program started here told to end, and waited for: a second at most, then it's made to; *p is 0 after */
void sys_end(pid_t *p);
/* a file opened to read, of `most` bytes at most: only a file (another's picture or a launcher's icon may be a FIFO or a
   device, and hold up who reads it); NULL: it isn't one */
FILE *sys_open_file(const char *path, long long most);
int sys_read_int(const char *path);                       /* (a file's number; -1: there's none) */
/* one of the lines the kernel says a device's change with (KEY=value, each ended by a 0); NULL: it hasn't that one */
const char *uevent_field(const char *buf, size_t n, const char *key);
/* a name from the mount table as it is (a space is \040 there); in and out may be the same */
void mount_unescape(const char *in, char *out, size_t n);
/* a disk's name for show: its label, else its folder's name ("File System" for /), and the folder: "Games (/mnt/games)" */
void disk_name(const char *dev, const char *dir, char *out, size_t n);

#endif
