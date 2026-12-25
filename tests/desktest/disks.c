/* disks FOLDER: which disks are watched, from a mount table and a /sys made up in FOLDER; and when they're said to be running
 * out of space (daemons/notify/disks.c). Prints problems only */
#define _GNU_SOURCE
#include "disks.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int bad;
static char root[600];
#define SAY(...) (printf(__VA_ARGS__), bad = 1)
#define MB (1024ull * 1024)
#define GB (1024 * MB)

static void put(const char *path, const char *text)   /* (a file in the made-up /sys, and the folders above it) */
{
	char p[1400];
	snprintf(p, sizeof p, "%s/%s", root, path);
	for (char *s = p + strlen(root) + 1; (s = strchr(s, '/')); s++)
		*s = 0, mkdir(p, 0700), *s = '/';
	FILE *f = text ? fopen(p, "w") : NULL;
	if (f)
		fputs(text, f), fclose(f);
}

static void device(const char *num, const char *folder)   /* (/sys/dev/block/8:1 -> its folder) */
{
	char p[1400], to[1300];
	put("sys/dev/block/", NULL);
	snprintf(to, sizeof to, "%s/%s", root, folder);
	snprintf(p, sizeof p, "%s/sys/dev/block/%s", root, num);
	if (symlink(to, p))
		SAY("no link for %s\n", num);
}

static void disks(const char *what, const char *table, const char *want)   /* (want: "FOLDER=DEVICE ..." in the table's order) */
{
	static Disk d[DISKS_MAX];
	char got[4096] = "";
	FILE *f = fmemopen((void *)table, strlen(table), "r");
	int n = disks_read(f, root, d, DISKS_MAX);
	fclose(f);
	for (int i = 0; i < n; i++)
		snprintf(got + strlen(got), sizeof got - strlen(got), "%s%s=%s", i ? " " : "", d[i].dir, d[i].dev);
	if (strcmp(got, want))
		SAY("%s: \"%s\" where it should be \"%s\"\n", what, got, want);
}

static void which(void)
{
	put("sys/devices/pci/ata1/block/sda/removable", "0"), put("sys/devices/pci/ata1/block/sda/sda1/size", "9"), put("sys/devices/pci/ata1/block/sda/sda2/size", "9");
	put("sys/devices/pci/usb1/1-1/block/sdb/removable", "0"), put("sys/devices/pci/usb1/1-1/block/sdb/sdb1/size", "9");
	put("sys/devices/pci/ata2/block/sr0/removable", "1");
	put("sys/devices/platform/mmc0/block/mmcblk0/removable", "0"), put("sys/devices/platform/mmc0/block/mmcblk0/device/type", "MMC\n"), put("sys/devices/platform/mmc0/block/mmcblk0/mmcblk0p1/size", "9");
	put("sys/devices/platform/mmc1/block/mmcblk1/removable", "0"), put("sys/devices/platform/mmc1/block/mmcblk1/device/type", "SD\n"), put("sys/devices/platform/mmc1/block/mmcblk1/mmcblk1p1/size", "9");
	put("sys/devices/virtual/block/dm-0/removable", "0"), put("sys/devices/virtual/block/dm-1/removable", "0");
	put("sys/devices/virtual/block/dm-0/slaves/", NULL), put("sys/devices/virtual/block/dm-1/slaves/", NULL);
	char a[1400], b[1400];
	snprintf(a, sizeof a, "%s/sys/devices/pci/ata1/block/sda/sda2", root), snprintf(b, sizeof b, "%s/sys/devices/virtual/block/dm-0/slaves/sda2", root);
	int r = symlink(a, b);
	snprintf(a, sizeof a, "%s/sys/devices/pci/usb1/1-1/block/sdb/sdb1", root), snprintf(b, sizeof b, "%s/sys/devices/virtual/block/dm-1/slaves/sdb1", root);
	if (r | symlink(a, b))
		SAY("no slaves\n");
	device("8:0", "sys/devices/pci/ata1/block/sda"), device("8:1", "sys/devices/pci/ata1/block/sda/sda1"), device("8:2", "sys/devices/pci/ata1/block/sda/sda2");
	device("8:17", "sys/devices/pci/usb1/1-1/block/sdb/sdb1"), device("11:0", "sys/devices/pci/ata2/block/sr0");
	device("179:1", "sys/devices/platform/mmc0/block/mmcblk0/mmcblk0p1"), device("179:9", "sys/devices/platform/mmc1/block/mmcblk1/mmcblk1p1");
	device("254:0", "sys/devices/virtual/block/dm-0"), device("254:1", "sys/devices/virtual/block/dm-1");

#define TOP "25 1 8:1 / / rw,relatime shared:1 - ext4 /dev/sda1 rw\n"
	disks("nothing", "\n", "");
	disks("rubbish", "a b c\n25 1 8:1 / /\n - \n25 1 8:1 / / rw - \n25 1 8:1 / / rw - ext4\n", "");
	disks("the usual", TOP
	      "26 25 0:5 / /dev rw - devtmpfs dev rw\n27 25 0:20 / /proc rw - proc proc rw\n28 25 0:30 / /tmp rw - tmpfs tmpfs rw\n"
	      "29 25 8:2 / /home rw - xfs /dev/sda2 rw\n30 25 8:2 / /boot rw - vfat /dev/sda2 rw\n31 25 8:2 / /boot/efi rw - vfat /dev/sda2 rw\n"
	      "32 25 8:2 / /efi rw - vfat /dev/sda2 rw\n33 25 7:0 / /snap/core/1 ro - squashfs /dev/loop0 ro\n34 25 7:1 / /mnt/image rw - ext4 /dev/loop1 rw\n",
	      "/=/dev/sda1 /home=/dev/sda2");
	disks("others that begin so", TOP "30 25 8:2 / /bootcamp rw - ntfs3 /dev/sda2 rw\n", "/=/dev/sda1 /bootcamp=/dev/sda2");
	disks("read only", "25 1 8:1 / / ro,relatime - ext4 /dev/sda1 rw\n26 25 8:2 / /data rw - ext4 /dev/sda2 ro,errors=remount-ro\n"
	      "27 25 179:1 / /mail rw,rogue - ext4 /dev/mmcblk0p1 rw,ro_not\n", "/mail=/dev/mmcblk0p1");
	disks("what's taken out", TOP "26 25 8:17 / /mnt/usbdisk rw - ext4 /dev/sdb1 rw\n27 25 11:0 / /run/media/me/cd rw - udf /dev/sr0 rw\n"
	      "28 25 179:9 / /mnt/card rw - ext4 /dev/mmcblk1p1 rw\n29 25 179:1 / /srv rw - ext4 /dev/mmcblk0p1 rw\n"
	      "30 25 254:1 / /mnt/secret rw - ext4 /dev/mapper/usb rw\n31 25 254:0 / /var rw - ext4 /dev/mapper/var rw\n",
	      "/=/dev/sda1 /srv=/dev/mmcblk0p1 /var=/dev/mapper/var");
	disks("the system run from USB", "25 1 8:17 / / rw - ext4 /dev/sdb1 rw\n", "/=/dev/sdb1");
	disks("networks", TOP "26 25 0:50 / /net rw - nfs4 server:/x rw\n27 26 8:2 / /net/deep rw - ext4 /dev/sda2 rw\n28 25 0:51 / /win rw - cifs //pc/share rw\n"
	      "29 25 0:52 / /ssh rw - fuse.sshfs me@pc: rw\n30 29 179:1 / /ssh/a/b rw - ext4 /dev/mmcblk0p1 rw\n31 25 0:53 / /auto rw - autofs systemd-1 rw\n"
	      "32 31 254:0 / /auto rw - ext4 /dev/mapper/var rw\n", "/=/dev/sda1");
	disks("under one in memory", TOP "26 25 0:30 / /tmp rw - tmpfs tmpfs rw\n27 26 8:2 / /tmp/disk rw - ext4 /dev/sda2 rw\n", "/=/dev/sda1 /tmp/disk=/dev/sda2");
	disks("each once", "26 25 0:31 /@home /home rw - btrfs /dev/sda1 rw,subvol=/@home\n25 1 0:31 /@ / rw - btrfs /dev/sda1 rw,subvol=/@\n"
	      "27 25 0:31 /@log /var/log rw - btrfs /dev/sda1 rw\n28 25 8:2 / /data/games rw - ext4 /dev/sda2 rw\n29 25 8:2 /x /x rw - ext4 /dev/sda2 rw\n", "/=/dev/sda1 /x=/dev/sda2");
	disks("mounted over", TOP "26 25 8:2 / /data rw - ext4 /dev/sda2 rw\n27 26 0:30 / /data rw - tmpfs tmpfs rw\n", "/=/dev/sda1");
	disks("a pool", "25 1 0:31 / / rw - zfs tank/root rw\n26 25 0:32 / /home rw - zfs tank/home rw\n27 25 0:33 / /old rw - zfs rust rw\n", "/=tank /old=rust");
	disks("names", TOP "26 25 8:2 / /mnt/my\\040games\\134x rw - ext4 /dev/sda2 rw\n27 25 179:1 / /two\\012lines rw - ext4 /dev/mmcblk0p1 rw\n", "/=/dev/sda1 /mnt/my games\\x=/dev/sda2");
	char many[20000] = "";   /* (no more than there's room for) */
	for (int i = 0; i < 100; i++)
		snprintf(many + strlen(many), sizeof many - strlen(many), "%d 1 9:%d / /m%d rw - ext4 /dev/md%d rw\n", i + 30, i, i, i);
	static Disk d[DISKS_MAX];
	FILE *f = fmemopen(many, strlen(many), "r");
	if (disks_read(f, root, d, DISKS_MAX) != DISKS_MAX)
		SAY("a hundred disks: not %d of them\n", DISKS_MAX);
	fclose(f);
	unsigned seed = 1;
	for (int i = 0; i < 20000; i++) {   /* (a table with anything in it) */
		char t[600], *p = t;
		strcpy(t, TOP "26 25 8:2 / /mnt/my\\040games rw - ext4 /dev/sda2 rw\n");
		for (int k = rand_r(&seed) % 9 + 1; k; k--)
			p[(unsigned)rand_r(&seed) % strlen(TOP)] = "\\ /:-0\n9\001"[rand_r(&seed) % 9];
		f = fmemopen(t, strlen(t), "r");
		disks_read(f, root, d, DISKS_MAX);
		fclose(f);
	}
}

static void says(DiskState *s, const char *what, unsigned long long total, unsigned long long avail, int want)
{
	int got = disk_step(s, total, avail, 1000);
	if (got != want)
		SAY("%s: %llu MB left of %llu MB: %d, not %d\n", what, avail / MB, total / MB, got, want);
}

static void when(void)
{
	DiskState s = {.dir = "/"};
	says(&s, "large", 500 * GB, 40 * GB, DISK_FINE), says(&s, "large", 500 * GB, 5 * GB, DISK_FINE);
	says(&s, "large", 500 * GB, 5 * GB - 1, DISK_LOW), says(&s, "large again", 500 * GB, 4 * GB, DISK_FINE);
	says(&s, "about the limit", 500 * GB, 5 * GB + MB, DISK_FINE), says(&s, "about the limit", 500 * GB, 5 * GB - MB, DISK_FINE);
	says(&s, "critical", 500 * GB, 199 * MB, DISK_CRITICAL), says(&s, "critical again", 500 * GB, 0, DISK_FINE);
	says(&s, "about 200 MB", 500 * GB, 210 * MB, DISK_FINE), says(&s, "about 200 MB", 500 * GB, 190 * MB, DISK_FINE);
	says(&s, "only low again", 500 * GB, GB, DISK_FINE), says(&s, "critical a second time", 500 * GB, 100 * MB, DISK_CRITICAL);
	says(&s, "room again", 500 * GB, 7 * GB, DISK_FINE), says(&s, "low a second time", 500 * GB, 4 * GB, DISK_LOW);
	says(&s, "room again", 500 * GB, 100 * GB, DISK_FINE), says(&s, "full at once", 500 * GB, 0, DISK_CRITICAL);
	memset(&s, 0, sizeof s);
	says(&s, "small", 20 * GB, 3 * GB, DISK_FINE), says(&s, "small", 20 * GB, 2 * GB - MB, DISK_LOW);
	says(&s, "small, a little more", 20 * GB, 2 * GB + 400 * MB, DISK_FINE), says(&s, "and less", 20 * GB, 2 * GB - MB, DISK_FINE);
	memset(&s, 0, sizeof s);
	says(&s, "a boot partition", 500 * MB, 0, DISK_FINE), says(&s, "no size", 0, 0, DISK_FINE);

	/* (kept between sessions, for a day) */
	char p[700];
	snprintf(p, sizeof p, "%s/state/lowdisk", root);
	DiskState a[4] = {{"/", DISK_LOW, 5000}, {"/mnt/my games ", DISK_CRITICAL, 90000}, {"/fine", DISK_FINE, 90000}, {"/ahead", DISK_LOW, 100001}}, b[DISKS_MAX];
	disks_save(p, a, 4);
	int n = disks_load(p, b, DISKS_MAX, 100000);
	if (n != 1 || strcmp(b[0].dir, a[1].dir) || b[0].said != DISK_CRITICAL || b[0].when != 90000)
		SAY("kept: %d read back\n", n);
	n = disks_load(p, b, DISKS_MAX, 5000 + 24 * 3600 - 1);
	if (n != 2 || strcmp(b[0].dir, "/"))
		SAY("kept for a day: %d read back\n", n);
	if ((n = disks_load(p, b, DISKS_MAX, 4000)))   /* (said in what's now the future: the clock was set back) */
		SAY("the clock set back: %d read back\n", n);
	FILE *f = fopen(p, "w");
	fputs("\n1\n1 2\n1 99999 \n3 99999 /x\n-1 99999 /x\n1 99999 relative\n1 99999999999999999999999 /x\nx 1 /\n", f), fclose(f);
	if ((n = disks_load(p, b, DISKS_MAX, 100000)))
		SAY("rubbish kept: %d read back\n", n);
	if (disks_load("/nowhere/at/all", b, DISKS_MAX, 1))
		SAY("no file, and something read\n");
}

int main(int argc, char **argv)
{
	snprintf(root, sizeof root, "%s", argc > 1 ? argv[1] : ".");
	which();
	when();
	return bad;
}
