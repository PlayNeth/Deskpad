/* What the kernel says of the hardware (/sys, /proc), and its names from hwdata's lists (pci.ids, usb.ids):
 * for Device Manager and System Information. */
#ifndef DESKPAD_HWINFO_H
#define DESKPAD_HWINFO_H

#include <stddef.h>

/* a file's first line, its ends' spaces taken off (sysfs's attributes); 0 when there's none or it's empty */
int hw_read(const char *path, char *out, size_t n);
/* ...the path made as printf makes it */
int hw_readf(char *out, size_t n, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
/* a number in a file ("0x8086", "1234"); `none` when there's none */
unsigned long hw_number(const char *path, unsigned long none);
/* the last part of where a link points (a device's "driver": its name); 0 when it isn't a link */
int hw_link_name(const char *path, char *out, size_t n);

/* a disk's firmware, from its device's folder (/sys/block/sda/device); 0 when it doesn't say */
int hw_disk_firmware(const char *dev, char *out, size_t n);

/* the BIOS's date (it's kept as 05/14/2025, whatever the country), as dates are written here; from the folder that has it
   (/sys/class/dmi/id); 0 when there's none */
int hw_bios_date(const char *dmi, char *out, size_t n);

/* names from the lists: the maker's, and the device's of that maker (either out may be NULL). 1: the device was
   found, 0: not (the maker's may have been) */
int hw_pci_name(unsigned vendor, unsigned device, char *vname, size_t vn, char *dname, size_t dn);
int hw_usb_name(unsigned vendor, unsigned product, char *vname, size_t vn, char *dname, size_t dn);
/* a PCI class's name (class << 8 | subclass), as pci.ids has it ("VGA compatible controller"); 0 when unknown */
int hw_pci_class_name(unsigned cls, char *out, size_t n);

/* a monitor's name from its EDID: its own (the name descriptor), else the maker's three letters and the product
   number; 0 when it isn't an EDID */
int hw_edid_name(const unsigned char *edid, size_t n, char *out, size_t on);

#endif
