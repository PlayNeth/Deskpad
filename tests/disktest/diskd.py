#!/usr/bin/env python3
"""diskd.py FOLDER OBJECT INTERFACE.METHOD ARGUMENT...: what's asked of the pretend UDisks (diskd.c), done to the disks in the
folder (diskN.img) as UDisks does it, with the same programs. Without an object: the "state" file written.
As strict as the kernel is: nothing's done to a volume that's mounted but what can be, and what a program refuses fails.
In the folder too: "mounts" (a mounted partition a line), "fail" (METHOD: that one fails the next time; METHOD+: once it's
done; METHOD!: every time), "failed" (it has), "stale" (a partition made larger or smaller, and the size it had: what's told of it
until something has it looked at again, as UDisks does), "gap" (how long partitions are gone after a table's written, in ms), "asked" (all that was asked for)."""
import json, os, re, shutil, struct, subprocess, sys

W = sys.argv[1]
MiB = 1 << 20
UD = "org.freedesktop.UDisks2"
ROOT = "/org/freedesktop/UDisks2/block_devices/"


def say(*a):
    print(*a)
    state()
    sys.exit(0)


def error(t):
    say("error", " ".join(str(t).split())[:3000])


def run(*c, codes=(0,), inp=None):
    r = subprocess.run(c, capture_output=True, text=True, input=inp, env=dict(os.environ, LC_ALL="C.UTF-8" if "exfat" in c[0] else "C"))
    if r.returncode not in codes:
        error(f"Process reported exit code {r.returncode}: {r.stderr or r.stdout}")
    return r


def lines(name):
    try:
        return open(f"{W}/{name}").read().split("\n")
    except FileNotFoundError:
        return []


def table(img):
    r = subprocess.run(["sfdisk", "--json", img], capture_output=True, text=True)
    if r.returncode:
        return None, []
    t = json.loads(r.stdout)["partitiontable"]
    return t["label"], [(int(re.search(r"(\d+)$", p["node"]).group(1)), p["start"] * 512, p["size"] * 512, p["type"], p.get("uuid", ""))
                        for p in t.get("partitions", [])]


def probe(img, off, size):
    r = subprocess.run(["blkid", "-p", "-o", "udev", "-O", str(off), "-S", str(size), img], capture_output=True, text=True).stdout
    d = dict(l.split("=", 1) for l in r.split("\n") if "=" in l)
    label = re.sub(rb"\\x(..)", lambda m: bytes([int(m[1], 16)]), d.get("ID_FS_LABEL_ENC", "").encode()).decode(errors="replace")
    return d.get("ID_FS_TYPE", ""), d.get("ID_FS_USAGE", ""), label.rstrip(), d.get("ID_FS_UUID", "")


def state():
    out, mounts = [], dict(l.split(" ", 1) for l in lines("mounts") if l)
    stale = dict(l.split(" ", 1) for l in lines("stale") if l)

    def block(name, img, off, size, extra):
        fs, usage, label, uuid = probe(img, off, size)
        if name.count("p") == 1 and table(img)[0]:
            fs = usage = label = uuid = ""   # (a disk with partitions)
        size = stale.get(name, size)
        out.extend([f"obj {ROOT}{name}", f"if {UD}.Block", f"p Device ay /dev/{name}", "p Drive o /", f"p IdType s {fs}", f"p IdUsage s {usage}",
                    f"p IdLabel s {label}", f"p IdUUID s {uuid}", f"p Size t {size}", "p ReadOnly b 0", "p HintIgnore b 0", "p CryptoBackingDevice o /"])
        out.extend(extra)
        if usage == "filesystem":
            out.extend([f"if {UD}.Filesystem", f"p MountPoints aay {mounts.get(name, '')}"])

    def part(disk, n, off, size, typ, dos, ext):
        inside = any(a <= off < a + b for a, b in ext)
        return [f"if {UD}.Partition", f"p Number u {n}", f"p Type s {typ}", f"p Table o {ROOT}{disk}", f"p Offset t {off}", f"p Size t {size}",
                f"p IsContainer b {int(dos and typ.lower() in ('5', 'f', '85'))}", f"p IsContained b {int(dos and n > 4 and inside)}"]
    for f in sorted(os.listdir(W)):
        m = re.fullmatch(r"disk(\d+)\.img", f)
        if not m:
            continue
        name, img = f"pretend{m[1]}", f"{W}/{f}"
        label, parts = table(img)
        block(name, img, 0, os.path.getsize(img), [f"if {UD}.PartitionTable", f"p Type s {label}"] if label else [])
        ext = [(o, s) for n, o, s, t, u in parts if label == "dos" and t.lower() in ("5", "f", "85")]
        for n, o, s, t, u in parts:
            block(f"{name}p{n}", img, o, s, part(name, n, o, stale.get(f"{name}p{n}", s), t, label == "dos", ext))
    # the system's own disk: whatever's asked of it, Deskpad shouldn't have
    out.extend([f"obj {ROOT}pretend9", f"if {UD}.Block", "p Device ay /dev/pretend9", "p Drive o /", f"p Size t {500 << 30}", "p CryptoBackingDevice o /",
                f"if {UD}.PartitionTable", "p Type s gpt",
                f"obj {ROOT}pretend9p1", f"if {UD}.Block", "p Device ay /dev/pretend9p1", "p Drive o /", "p IdType s ext4", "p IdUsage s filesystem",
                "p IdUUID s 1-2-3", f"p Size t {499 << 30}", "p CryptoBackingDevice o /", *part("pretend9", 1, MiB, 499 << 30, "x", False, []),
                f"if {UD}.Filesystem", "p MountPoints aay /"])
    with open(f"{W}/state.new", "w") as f:
        f.write("\n".join(out) + "\n")
    os.rename(f"{W}/state.new", f"{W}/state")


class Part:
    """a partition's bytes in a file of their own, and back"""
    def __init__(self, img, off, size, back):
        self.img, self.off, self.size, self.back, self.f = img, off, size, back, f"{W}/part.tmp"

    def __enter__(self):
        copy(self.img, self.off, self.f, 0, self.size, True)
        return self.f

    def __exit__(self, t, v, tb):
        if self.back and t is not SystemExit:
            copy(self.f, 0, self.img, self.off, self.size, False)
        os.remove(self.f)


def copy(a, ao, b, bo, n, new):
    with open(a, "rb") as x, open(b, "wb" if new else "r+b") as y:
        if new:
            y.truncate(n)
        at = 0
        while at < n:   # (only where there's something, one way; all of it the other: what's zero now may not have been)
            if new:
                try:
                    d = os.lseek(x.fileno(), ao + at, os.SEEK_DATA) - ao
                except OSError:
                    break
                if d >= n:
                    break
                at = max(at, d)
            x.seek(ao + at)
            s = x.read(min(MiB, n - at))
            if not s:
                break
            if new or s.count(0) != len(s):
                y.seek(bo + at)
                y.write(s)
            else:
                zero(y, bo + at, len(s))
            at += len(s)


def zero(f, at, n):
    f.flush()
    f.seek(at)
    if f.read(n).count(0) != n:
        f.seek(at)
        f.write(bytes(n))


def unchecked(img, off):
    """whether an NTFS volume is marked to be checked by Windows (ntfsresize does that): the kernel doesn't mount it then"""
    with open(img, "rb") as f:
        f.seek(off)
        b = f.read(512)
        f.seek(off + int.from_bytes(b[48:56], "little") * (b[13] if b[13] < 129 else 1 << 256 - b[13]) * 512 + 3 * 1024)   # ($Volume)
        r = f.read(1024)
    at = int.from_bytes(r[20:22], "little")
    while at < 1000 and (t := int.from_bytes(r[at:at + 4], "little")) not in (0x70, 0xFFFFFFFF):
        at += int.from_bytes(r[at + 4:at + 8], "little") or 1024
    return at < 1000 and t == 0x70 and bool(r[at + int.from_bytes(r[at + 20:at + 22], "little") + 10] & 1)


def mkfs(f, typ, label):
    c = {"ext4": ["mke2fs", "-q", "-t", "ext4", "-F"], "vfat": ["mkfs.fat", "-I"], "exfat": ["mkfs.exfat"], "ntfs": ["mkntfs", "-q", "-F", "-f"],
         "btrfs": ["mkfs.btrfs", "-q", "-f"], "xfs": ["mkfs.xfs", "-q", "-f"]}[typ]
    o = {"vfat": "-n"}.get(typ, "-L")
    if typ == "vfat" and set(label) & set('"*/:<>?\\|') or typ == "xfs" and " " in label:
        error(f"Invalid label for {typ}")
    run(*c, *([o, label] if label else []), f)


def main():
    if len(sys.argv) < 4:
        return state()
    path, method, args = sys.argv[2], sys.argv[3], sys.argv[4:]
    opts = dict(a.split("=", 1) for a in args if "=" in a)
    with open(f"{W}/asked", "a") as f:
        f.write(f"{os.path.basename(path)} {method} {' '.join(args)}\n")
    if method == "Manager.CanFormat":
        prog = {"ext4": "mke2fs", "vfat": "mkfs.fat", "exfat": "mkfs.exfat", "ntfs": "mkntfs", "btrfs": "mkfs.btrfs", "xfs": "mkfs.xfs"}.get(args[0], "none")
        print("ok (bs)", int(bool(shutil.which(prog))))
        sys.exit(0)
    if method == "Manager.CanResize":
        print("ok (bts)", *{"ext4": (1, 22), "ntfs": (1, 6), "vfat": (1, 6) if shutil.which("vfat-resize") else (0, 0)}.get(args[0], (0, 0)))
        sys.exit(0)
    m = re.fullmatch(r"pretend(\d+)(?:p(\d+))?", os.path.basename(path))
    img, n = f"{W}/disk{m[1]}.img", int(m[2]) if m[2] else 0
    if m[1] == "9":
        error("the system's disk was asked for")
    name = os.path.basename(path)
    mounts = dict(l.split(" ", 1) for l in lines("mounts") if l)
    label, parts = table(img)
    here = next((p for p in parts if p[0] == n), None)
    off, size = (here[1], here[2]) if n else (0, os.path.getsize(img))
    fail = "".join(lines("fail")[:1])
    if method != "Partition.Resize" and os.path.exists(f"{W}/stale"):
        os.remove(f"{W}/stale")
    if fail.rstrip("+!") == method:
        if not fail.endswith("!"):
            os.remove(f"{W}/fail")
        if not fail.endswith("+"):
            open(f"{W}/failed", "w").close()
            error("Something went wrong, as it was told to")

    def done(what="ok", gap=False):
        if gap and lines("gap"):
            print("gap", lines("gap")[0])
        if fail.rstrip("+") == method:   # (it may have failed by itself before it came to this)
            open(f"{W}/failed", "w").close()
            error("Something went wrong at the end, as it was told to")
        say(what)

    def sfdisk(text, *o):
        run("sfdisk", "--no-reread", "--no-tell-kernel", "-q", "-f", *o, img, inp=text)
    busy = [k for k in mounts if k == name or (not n and k.startswith(name + "p"))]
    fs = probe(img, off, size)[0]
    if method == "Filesystem.Mount":
        if busy:
            error("already mounted")
        if fs == "ntfs" and unchecked(img, off):
            error(f"Error mounting /dev/{name} at /run/media/{name}: wrong fs type, bad option, bad superblock on /dev/{name}, missing codepage or helper "
                  "program, or other error")
        d = f"{W}/mnt/{name}"
        os.makedirs(d, exist_ok=True)
        mounts[name] = d
        with open(f"{W}/mounts", "w") as f:
            f.writelines(f"{k} {v}\n" for k, v in mounts.items())
        done(f"ok s {d}")
    if method == "Filesystem.Unmount":
        mounts.pop(name, None) or error("not mounted")
        with open(f"{W}/mounts", "w") as f:
            f.writelines(f"{k} {v}\n" for k, v in mounts.items())
        done()
    if busy and method not in ("Filesystem.SetLabel", "Filesystem.Resize", "PartitionTable.CreatePartition", "PartitionTable.CreatePartitionAndFormat"):
        error(f"Device or resource busy: {method} of {name}, and it's mounted")
    if method == "Block.Format":
        if args[0] in ("gpt", "dos"):
            sfdisk(f"label: {args[0]}\n", "--wipe", "always")
            done(gap=True)
        with open(img, "r+b") as f:
            zero(f, off, size if opts.get("erase") == "zero" else min(size, 2 * MiB))
        with Part(img, off, size, True) as f:
            mkfs(f, args[0], opts.get("label", ""))
        done()
    if method.startswith("PartitionTable.Create"):
        o, s = int(args[0]), int(args[1])
        kind = opts.get("partition-type", "")
        inside = [(p[1], p[2]) for p in parts if label == "dos" and p[3].lower() in ("5", "f", "85")]
        o = (o + MiB - 1) // MiB * MiB
        if kind == "logical":
            c = next((c for c in inside if c[0] <= o < c[0] + c[1]), None) or error("no extended partition there")
            # (a megabyte before it is for its own record: the one before it ends, or the extended partition starts, no nearer)
            o = max([o, c[0] + MiB] + [p[1] + p[2] + MiB for p in parts if p[0] > 4 and p[1] < o])
            s = min(s, c[0] + c[1] - o)
        elif label == "dos" and len([p for p in parts if p[0] <= 4]) >= 4:
            error("Cannot create more than 4 primary partitions")
        end = os.path.getsize(img) - (MiB if label == "gpt" else 0)
        for p in parts:
            if p[1] > o and p[3].lower() not in ("5", "f", "85"):
                end = min(end, p[1] - (MiB if kind == "logical" and p[0] > 4 else 0))
            if p[1] <= o < p[1] + p[2] and not (kind == "logical" and p[3].lower() in ("5", "f", "85")):
                error(f"Requested start for the new partition {o} overlaps with existing partition")
        s = min(s, end - o) // MiB * MiB
        if s < MiB:
            error("no room for it")
        sfdisk(f"{o // 512},{s // 512}{',L' if label == 'dos' else ''}\n", "--append")
        new = next(p for p in table(img)[1] if p not in parts and p[1] == o)
        with open(img, "r+b") as f:
            zero(f, new[1], min(new[2], 2 * MiB))
        if method.endswith("Format"):
            with Part(img, new[1], new[2], True) as f:
                mkfs(f, args[4 + ("partition-type" in opts)] if "=" in args[4] else args[4], opts.get("label", ""))
        done(f"ok o {ROOT}{name}p{new[0]}", True)
    if method == "Partition.Delete":
        run("sfdisk", "--no-reread", "--no-tell-kernel", "-q", "-f", "--delete", img, str(n))
        done(gap=True)
    if method == "Partition.Resize":
        s = (int(args[0]) + MiB - 1) // MiB * MiB   # (rounded up, as UDisks does)
        after = min([p[1] for p in parts if p[1] >= off + size] + [os.path.getsize(img) - (MiB if label == "gpt" else 0)])
        if off + s > after:
            s = (after - off) // MiB * MiB
        sfdisk(f",{s // 512}\n", "-N", str(n))
        with open(f"{W}/stale", "w") as f:
            f.write(f"{name} {size}\n")
        done(gap=True)
    if method == "Filesystem.SetLabel":
        with Part(img, off, size, True) as f:
            c = {"ext4": ["e2label", f, args[0]], "vfat": ["fatlabel", f, args[0]] if args[0] else ["fatlabel", "-r", f], "exfat": ["exfatlabel", f, args[0]],
                 "ntfs": ["ntfslabel", "-f", f, args[0]], "btrfs": ["btrfs", "filesystem", "label", f, args[0]], "xfs": ["xfs_admin", "-L", args[0] or "--", f]}
            run(*c[fs])
        done()
    if method == "Filesystem.Resize":
        s = int(args[0]) or size
        if s > size:
            error("larger than its partition")
        with Part(img, off, size, True) as f:
            if fs == "ext4":
                run("resize2fs", *([] if not busy else ["-f"]), f, f"{s // 512}s")
            elif fs == "ntfs":
                run("ntfsresize", "-f", "-s", str(s), f, inp="y\n")
            elif fs == "vfat":
                run("vfat-resize", f, str(s))
            else:
                error(f"Resizing filesystem '{fs}' is not supported.")
        done()
    if method == "Block.Rescan":
        done()
    if method in ("Filesystem.Check", "Filesystem.Repair"):
        fix = method.endswith("Repair")
        with Part(img, off, size, fix) as f:
            c = {"ext4": ["e2fsck", "-f", "-y" if fix else "-n"], "vfat": ["fsck.fat", "-a" if fix else "-n"], "exfat": ["fsck.exfat", "-y" if fix else "-n"],
                 "ntfs": ["ntfsfix", *(["-d"] if fix else ["-n"])],
                 "btrfs": ["btrfs", "check", *(["--repair", "--force"] if fix else [])], "xfs": ["xfs_repair", *([] if fix else ["-n"])]}[fs]
            r = subprocess.run([*c, f], capture_output=True, text=True)
        done(f"ok b {int(r.returncode in ((0, 1) if fix else (0,)))}")
    error(f"No such method: {method}")


main()
