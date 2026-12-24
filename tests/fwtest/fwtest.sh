#!/bin/bash
# Device Manager's firmware versions, read from folders made as the kernel makes them: what each gives, with sanitizers.
# Prints problems only
D=$(dirname "$(readlink -f "$0")")
R=${1:-$(dirname "$(dirname "$D")")}
T=$(mktemp -d)
f() { mkdir -p "$T/$(dirname "$1")"; printf "$2" > "$T/$1"; }   # f FILE TEXT

f board/bios_version '4.60 \n'; f board/bios_date '07/11/2024\n'; f board/ec_firmware_release '1.12\n'
f oddboard/bios_version '1\n'; f oddboard/bios_date '2024-07-11\n'
f cpu0/microcode/version '0xa50000f\n'
f gpu/vbios_version '113-CEZANNE-018\n'; f gpu/fw_version/smc_fw_version '0x00406900\n'; f gpu/fw_version/ce_fw_version '0x0000004f\n'
f gpu/fw_version/ta_ras_fw_version '0x1b000201\n'; f gpu/fw_version/uvd_fw_version '0x00000000\n'; f gpu/fw_version/other '7\n'; f gpu/fw_version/_fw_version '7\n'
f nvme0/firmware_rev 'S4JQ    \n'
f pcinvme/nvme/nvme0/firmware_rev 'S4JQ    \n'
f card/fwrev '0x8\n'
f sata/rev '1B6Q\n'; python3 - "$T/sata/vpd_pg89" "$T/short/vpd_pg89" "$T/bad/vpd_pg89" <<'P'
import os, sys
def swap(s): return b''.join(s[i:i + 2][::-1] for i in range(0, len(s), 2))
b = bytearray(572); b[1:4] = b'\x89\x02\x38'
b[60 + 46:60 + 54] = swap(b'SVT01B6Q')
for p, d in zip(sys.argv[1:], (b, b[:200], b[:106] + b'\xff\x01\x02\x03\x04\x05\x06\x07' + b[114:])):
    os.makedirs(os.path.dirname(p), exist_ok=True); open(p, 'wb').write(d)
P
f short/rev '1B6Q\n'; f bad/rev 'ABCD\n'
f stick/rev '1.00\n'
f mouse/bcdDevice '6701\n'; f mouse/idVendor '046d\n'; mkdir -p "$T/mouse/if0"
f hub/bcdDevice '0610\n'; f hub/idVendor '1d6b\n'
f key/id/bustype '0003\n'; f key/id/version '0111\n'
f old/id/bustype '0011\n'; f old/id/version 'ab83\n'
f pad/id/bustype '0005\n'; f pad/id/version '8100\n'; f pad/device/firmware_version '0x0110002a\n'
f wrong/bcdDevice 'zz\n'; f wrong/idVendor '1234\n'
f long/firmware_rev "$(printf 'x%.0s' $(seq 5000))\n"
f mei/fw_ver '0:16.1.25.2091\n0:16.1.25.2091\n0:16.0.15.1518\n'; f bolt/nvm_version '38.0\n'
f psp/tee_version '00.3c.00.7a\n'; f psp/bootloader_version '00.2d.00.6d\n'
mkdir "$T/none"
cat > "$T/want" <<'W'
board = BIOS: 4.60 (07/11/24) | Embedded controller: 1.12
oddboard = BIOS: 1 (2024-07-11)
cpu0 = Microcode: 0xa50000f
gpu = Video BIOS: 113-CEZANNE-018 | CE: 0x0000004f | SMC: 0x00406900 | TA RAS: 0x1b000201
nvme0 = S4JQ
pcinvme = S4JQ
card = 0x8
sata = SVT01B6Q
short = 1B6Q
bad = ABCD
stick = 1.00
mouse = Device release: 67.01
if0 = Device release: 67.01
hub =
key = Device release: 1.11
old =
pad = 0x0110002a
wrong =
mei = 16.1.25.2091
bolt = 38.0
psp = TEE: 00.3c.00.7a | Bootloader: 00.2d.00.6d
none =
W
cc -std=gnu11 -D_DEFAULT_SOURCE -O1 -g -fsanitize=address,undefined -Wall -Wextra -I"$R/common" -I"$R/apps/devices" $(pkg-config --cflags x11 xrender xext freetype2 fontconfig harfbuzz) "$D/fwtest.c" "$R/apps/devices/firmware.c" "$R/common/hwinfo.c" -o "$T/t" 2>&1 | grep -E "error|warning"
sed 's/ =.*//' "$T/want" | sed "s|^if0$|mouse/if0|; s|^|$T/|" | LC_ALL=C xargs "$T/t" > "$T/got" 2> "$T/err"
diff "$T/want" "$T/got" | grep '^[<>]' | sed 's/^</expected/; s/^>/got     /'
head -20 "$T/err"
[ "$("$T/t" "$T/long" 2>&1 | wc -c)" -lt 200 ] || echo "a very long version isn't cut"
rm -rf "$T"
