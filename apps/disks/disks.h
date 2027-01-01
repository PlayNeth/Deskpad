/* Disk Management: the disks and their partitions as Windows 2000's Disk Management showed them, and each disk's
 * health (S.M.A.R.T.) as CrystalDiskInfo shows it. Everything goes through UDisks2 on the system bus, which asks
 * polkit (a password, where one's needed): nothing here runs as root. ud.c is what UDisks says and what it's asked
 * to do; main.c the window; smart.c the health window. */
#ifndef DESKPAD_DISKS_H
#define DESKPAD_DISKS_H
#include "ui.h"

#include <limits.h>
#include <stdint.h>

typedef struct {
	char path[200];
	char vendor[64], model[128], serial[64], revision[32], bus[16];
	uint64_t size;
	int rotation;          /* rpm; 0: no moving parts (an SSD); -1: not known */
	int removable, media_available, optical;
	/* ATA (SATA, and USB bridges that pass it on) */
	int ata, smart_supported, smart_enabled, failing, nfailing, nfailed_past;
	uint64_t smart_updated, power_on_s;   /* (updated: when, in seconds since 1970; 0: never) */
	double temp_k;
	int64_t bad_sectors;
	/* NVMe */
	int nvme, nv_temp_k;
	uint64_t nv_updated, nv_hours;
	char nv_warning[160], nv_rev[32];
} Drive;

typedef struct {
	char path[200], device[64], drive[200], usage[32], fstype[32], fsver[16], label[128], uuid[64], crypto[200];
	uint64_t size;
	int ro, hint_ignore;
	int has_table;
	char table_type[16];   /* "gpt", "dos" */
	int has_part;
	unsigned number;
	char ptype[64], table[200];
	uint64_t offset, psize;
	int container, contained;   /* (an extended partition; a logical drive in one) */
	int has_fs;
	char mount[PATH_MAX];
	int has_swap;
} Block;

/* ---------- ud.c ---------- */
int ud_init(void (*changed)(void));   /* -1: UDisks isn't answering */
void ud_refresh(void);                /* (read again now; changed() after) */
int ud_drives(const Drive **out);
int ud_blocks(const Block **out);
const Drive *ud_drive(const char *path);
const Block *ud_block(const char *path);

typedef void (*UdDone)(const char *error, void *arg);   /* error NULL: it worked */
int ud_mount(const char *block, UdDone done, void *arg);
int ud_unmount(const char *block, UdDone done, void *arg);
/* type: a file system ("ext4", "vfat"...), or a partition table ("gpt", "dos"); quick 0: the whole of it zeroed
   first */
int ud_format(const char *block, const char *type, const char *label, int quick, UdDone done, void *arg);
/* kind: "" (GPT), or "primary", "extended", "logical" (MBR) */
int ud_create(const char *table, uint64_t offset, uint64_t size, const char *kind, const char *fstype,
              const char *label, UdDone done, void *arg);
int ud_delete(const char *block, UdDone done, void *arg);
int ud_set_label(const char *block, const char *label, UdDone done, void *arg);
int ud_part_resize(const char *block, uint64_t size, UdDone done, void *arg);
/* looked at again: UDisks goes on with the size a partition had, when nothing tells it of the new one */
int ud_rescan(const char *block, UdDone done, void *arg);
int ud_fs_resize(const char *block, uint64_t size, UdDone done, void *arg);   /* (size 0: all of its partition) */
/* done(NULL) when it's sound, done("") when it has errors, done(message) when it couldn't be checked */
int ud_check(const char *block, UdDone done, void *arg);
int ud_repair(const char *block, UdDone done, void *arg);
/* the file systems that can be made here, of the ones offered: their UDisks names, and the names shown. -1: UDisks isn't
   answering */
int ud_fs_types(const char *ids[], const char *names[], int max);
/* what resizing this file system allows: 1 shrinking and 2 growing while it isn't mounted, 4 and 8 the same while it is;
   0: none */
int ud_can_resize(const char *fstype);

/* S.M.A.R.T. */
typedef struct {
	int id, flags, value, worst, threshold, unit;   /* (unit: 0 unknown, 1 a number, 2 ms, 3 sectors, 4 mK) */
	char name[64];
	long long pretty;
} AtaAttr;
typedef struct {
	int ok;
	int avail_spare, spare_thresh, percent_used, wctemp, cctemp;
	uint64_t data_read, data_written, busy_time, power_cycles, unsafe_shutdowns, media_errors, err_log_entries,
	         warning_temp_time, critical_temp_time;
} NvmeSmart;
int ud_smart_update(const Drive *d, UdDone done, void *arg);
int ud_ata_attrs(const Drive *d, AtaAttr *out, int max);   /* how many; -1: couldn't be read */
int ud_nvme_attrs(const Drive *d, NvmeSmart *out);         /* 0 when read */

/* ---------- main.c ---------- */
void size_text(uint64_t bytes, char *out, size_t n);   /* "465.76 GB", as Disk Management wrote sizes */
int disk_number(const char *block_path);                /* its "Disk N"; -1 */
UiWindow *main_window(void);

/* ---------- smart.c ---------- */
void health_open(const char *drive_path);   /* (NULL: the first disk that has it) */
void health_changed(void);                  /* (UDisks' news: shown again) */

#endif
