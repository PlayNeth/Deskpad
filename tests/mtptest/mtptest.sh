#!/bin/bash
# Explorer's MTP mounting against a fake sysfs and stand-in tools that log how they were called.
#   mtptest.sh CASE   CASE: gio (gvfs-mtp installed: gio is used), aft1 (aft only, one phone: no -D),
#                     aft2 (aft only, two phones: -D by USB id), aftsame (two of the same phone: -D by serial)
# Needs the harness's session (. harness/env.sh, its display and window manager, the programs on PATH, pt_BR).
# Prints the logged command line.
set -u
C=${1:-gio}; T=${WORK:-${TMPDIR:-/tmp}/deskpad-tests-$(id -un)}/mtptest; rm -rf $T; mkdir -p $T/sys $T/bin; mkdir -m 700 $T/mnt
phone() {   # sysname bus dev mfg product serial vid pid
	d=$T/sys/$1; mkdir -p $d $d:1.0
	echo $2 > $d/busnum; echo $3 > $d/devnum; echo 00 > $d/bDeviceClass
	echo "$4" > $d/manufacturer; echo "$5" > $d/product; echo "$6" > $d/serial; echo $7 > $d/idVendor; echo $8 > $d/idProduct
	echo 06 > $d:1.0/bInterfaceClass; echo 01 > $d:1.0/bInterfaceSubClass; echo 01 > $d:1.0/bInterfaceProtocol; echo MTP > $d:1.0/interface
}
phone 1-2 1 4 samsung "SAMSUNG_Android" R58T123 04e8 6860
case $C in aft2) phone 1-3 1 7 Google Pixel_8 39051FDJH 18d1 4ee1;; aftsame) phone 1-3 1 7 samsung "SAMSUNG_Android" R58T999 04e8 6860;; esac
for t in gio aft-mtp-mount; do printf '#!/bin/sh\necho "%s $*" >> %s/log\nexit 1\n' $t $T > $T/bin/$t; chmod +x $T/bin/$t; done
. "$(dirname "$(dirname "$(readlink -f "$0")")")/harness/win.sh"
G=0; [ $C = gio ] && G=1
DESKPAD_USB_SYS=$T/sys DESKPAD_UDEV_DATA=$T/none DESKPAD_MTP_DIR=$T/mnt DESKPAD_GIO_MTP=$G PATH=$T/bin:$PATH deskpad-explorer computer: > $T/out 2>&1 &
E=$!
sleep 3; win "Meu computador" >/dev/null || { echo "no window"; kill $E 2>/dev/null; exit 1; }
xdotool windowsize $WID 760 500; sleep 0.8; win "Meu computador" >/dev/null
# (the phone's row, from the window's own corner: where xdotool says the window is differs between its versions)
xdotool mousemove --window $WID 266 108 click --repeat 2 --delay 80 1; sleep 3
win "Explorer" >/dev/null && { xdotool key Return; sleep 0.5; }   # (the failure message: dismissed)
cat $T/log 2>/dev/null || echo "(nothing run)"
kill $E 2>/dev/null; wait $E 2>/dev/null; sleep 0.3
