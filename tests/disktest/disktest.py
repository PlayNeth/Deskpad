#!/usr/bin/env python3
"""disktest.py DRIVE DISKD [--steps N] [--seed S] [--mb MB] [--real]: Disk Management put to work on two scratch disks (files), at
random, with everything on them looked at after each step:
  - the partition table on the disk is what it should be, and Disk Management shows just that: every partition and all the
    space between
  - a partition that nothing was done to is the same to the last byte
  - the files on one that was resized or given another name are the same, its file system has no errors, and fits in it
  - what's refused or fails is said, and why, and changes nothing
What does it is a pretend UDisks (diskd.c and diskd.py), as an ordinary user, on the files themselves with the real programs:
sfdisk, mke2fs, resize2fs, ntfsresize... It fails now and then, partitions are gone for a moment when a table's written, a
volume becomes another one between a question and its answer, and it dies. --real: UDisks itself, as root, on loop devices and
a bus of its own (Disk Management is kept to those: drive.c). Prints problems only."""
import argparse, contextlib, hashlib, json, os, random, re, shutil, struct, subprocess, sys, time

ap = argparse.ArgumentParser()
ap.add_argument("drive")
ap.add_argument("diskd")
ap.add_argument("--real", action="store_true")
ap.add_argument("--steps", type=int, default=60)
ap.add_argument("--seed", type=int, default=random.randrange(1 << 30))
ap.add_argument("--mb", type=int, default=0)
ap.add_argument("-v", action="store_true")
A = ap.parse_args()
A.mb = A.mb or (700 if A.real else 260)
HERE = os.path.dirname(os.path.abspath(__file__))
R = random.Random(A.seed)
MiB = 1 << 20
W = os.path.join(os.environ["WORK"], "disktest")
shutil.rmtree(W, ignore_errors=True)
os.makedirs(W + "/m")
count = [0]
trail = []


def problem(*a):
    count[0] += 1
    print(*a, f"(seed {A.seed}; {'; '.join(trail[-3:])})", flush=True)


def sh(*c, ok=False, **k):
    r = subprocess.run(c, capture_output=True, text=True, **k)
    if r.returncode and not ok:
        raise RuntimeError(f"{' '.join(c)}: {r.returncode} {r.stderr or r.stdout}")
    return r


# ---------- the disks: files, each on a loop device ----------

class Disk:
    def __init__(self, n, mb):
        self.img = f"{W}/disk{n}.img"
        with open(self.img, "wb") as f:
            f.truncate(mb * MiB)
        self.dev = sh("losetup", "-P", "-f", "--show", self.img).stdout.strip() if A.real else f"/dev/pretend{n}"
        self.size = mb * MiB
        self.files = {}   # (where a partition starts: {file: sum}, or None when they can't be read here)

    def sync(self):
        if not A.real:
            return
        os.sync()
        sh("blockdev", "--flushbufs", self.dev, ok=True)
        sh("udevadm", "settle", ok=True)

    def table(self):
        """("gpt"/"dos"/None, [(kind, offset, size, node)])"""
        r = sh("sfdisk", "--json", self.img, ok=True)
        if r.returncode:
            return None, []
        t = json.loads(r.stdout)["partitiontable"]
        out, ext = [], []
        for p in t.get("partitions", []):
            k = "primary"
            if t["label"] == "dos":
                if p["type"].lower() in ("5", "f", "85"):
                    ext.append((p["start"] * 512, p["size"] * 512))
                    continue
                if int(re.search(r"(\d+)$", p["node"]).group(1)) > 4:
                    k = "logical"
            out.append((k, p["start"] * 512, p["size"] * 512, int(re.search(r"(\d+)$", p["node"]).group(1))))
        self.ext = ext
        return t["label"], sorted(out, key=lambda p: p[1])

    def node(self, n):
        return f"{self.dev}p{n}"

    @contextlib.contextmanager
    def volume(self, p, write=False):
        """a partition, for a program to work on: its device, or a copy of its bytes (put back when it's written)"""
        if A.real:
            yield self.node(p[3])
            return
        t = f"{W}/look.tmp"
        with open(self.img, "rb") as a, open(t, "wb") as b:
            a.seek(p[1])
            left = p[2]
            while left:
                x = a.read(min(MiB, left))
                b.seek(len(x), 1) if x.count(0) == len(x) else b.write(x)
                left -= len(x)
            b.truncate(p[2])
        yield t
        if write:
            with open(t, "rb") as a, open(self.img, "r+b") as b:
                b.seek(p[1])
                shutil.copyfileobj(a, b, MiB)
        os.remove(t)

    def region(self, off, size):
        h = hashlib.sha256()
        with open(self.img, "rb") as f:
            f.seek(off)
            while size:
                b = f.read(min(size, 1 << 22))
                h.update(b)
                size -= len(b)
        return h.hexdigest()

    def close(self):
        if A.real:
            sh("losetup", "-d", self.dev, ok=True)


def fs_size(img, off, fs):
    """how large the file system says it is"""
    with open(img, "rb") as f:
        f.seek(off)
        b = f.read(80 * 1024)
    u = lambda fmt, at: struct.unpack_from(fmt, b, at)[0]
    if fs == "ext4":
        return u("<I", 1028) << (10 + u("<I", 1048))
    if fs == "vfat":
        return (u("<H", 19) or u("<I", 32)) * u("<H", 11)
    if fs == "exfat":
        return u("<Q", 72) << b[108]
    if fs == "ntfs":
        return u("<Q", 40) * u("<H", 11)
    if fs == "btrfs":
        return u("<Q", 65536 + 0x70)
    if fs == "xfs":
        return u(">I", 4) * u(">Q", 8)
    if fs == "f2fs":
        return u("<Q", 1024 + 36) * 4096
    return 0


FSCK = {"ext4": ["e2fsck", "-fn"], "vfat": ["fsck.fat", "-n"], "exfat": ["fsck.exfat", "-n"], "ntfs": ["ntfsresize", "-i", "-f"],
        "btrfs": ["btrfs", "check", "--readonly"], "xfs": ["xfs_repair", "-n"], "f2fs": ["fsck.f2fs", "--dry-run"]}
MOUNT = {"ext4": "ro,noload", "xfs": "ro,norecovery", "btrfs": "ro", "ntfs": "ro"}


def sound(d, p, fs):
    with d.volume(p) as v:
        r = sh(*FSCK[fs], v, ok=True)
    return None if r.returncode == 0 else (r.stdout + r.stderr).strip()[-300:]


GROW = {"ext4": ["resize2fs", "-f"], "vfat": ["vfat-resize"], "ntfs": ["ntfsresize", "-f"]}


def full(d, p, fs, size):
    """whether a file system smaller than its partition is as large as it can be: its own program makes it no larger (ext4 does
    without a last group that's too small to be one; FAT made small enough to be FAT16 can't be made large again)"""
    if fs not in GROW:
        return False
    with d.volume(p) as v:
        sh("cp", "--sparse=always", v, W + "/grow.tmp")
    if fs == "ext4":
        sh("e2fsck", "-fy", W + "/grow.tmp", ok=True)
    subprocess.run([*GROW[fs], W + "/grow.tmp"] + ([str(p[2])] if fs == "vfat" else []), input="y\n", text=True, capture_output=True)
    n = fs_size(W + "/grow.tmp", 0, fs)
    os.remove(W + "/grow.tmp")
    return n <= size + MiB


def digest(b):
    return hashlib.sha256(b).hexdigest()


def tree(top):
    return {os.path.relpath(os.path.join(r, n), top): digest(open(os.path.join(r, n), "rb").read())
            for r, _, names in os.walk(top) for n in names if os.path.isfile(os.path.join(r, n))}


def out_of(*c):
    return subprocess.run(c, capture_output=True).stdout


def files_of(d, p, fs):
    """{name: sum}; None: there's no way to them here"""
    if A.real and fs != "vfat":
        if fs not in MOUNT:
            return None
        r = sh("ntfs-3g" if fs == "ntfs" else "mount", *([] if fs == "ntfs" else ["-t", fs]), "-o", MOUNT[fs], d.node(p[3]), W + "/m", ok=True)
        if r.returncode:
            return {"(it can't be mounted)": r.stderr}
        out = tree(W + "/m")
        sh("umount", W + "/m")
        return out
    with d.volume(p) as v:
        if fs == "vfat":
            return {f.replace("::/", ""): digest(out_of("mtype", "-i", v, f))
                    for f in sh("mdir", "-/", "-b", "-i", v, ok=True).stdout.split("\n") if f and not f.endswith("/")}
        if fs == "ext4":
            t = f"{W}/got"
            shutil.rmtree(t, ignore_errors=True)
            os.makedirs(t)
            sh("debugfs", "-R", f"rdump / {t}", v, ok=True)
            return tree(t)
        if fs == "ntfs":
            return {f: digest(out_of("ntfscat", "-f", v, f)) for f in sh("ntfsls", "-f", v, ok=True).stdout.split("\n") if f.startswith("file")}
    return None


def put_files(d, p, fs):
    room = p[2] * R.choice((0.05, 0.2, 0.45))
    t = f"{W}/put"
    shutil.rmtree(t, ignore_errors=True)
    os.makedirs(t + "/a folder/another")
    n = 0
    while room > 0 and n < (40 if A.real else 14):
        k = min(R.choice((0, 100, 5000, 70_000, 900_000, 6_000_000)), int(room) + 1)
        with open(f"{t}/{R.choice(('', 'a folder/', 'a folder/another/'))}file {n}.bin", "wb") as f:
            f.write(R.randbytes(k))
        room -= k + 4096
        n += 1
    if fs == "vfat":
        with d.volume(p, True) as v:
            sh("mcopy", "-s", "-i", v, *[f"{t}/{x}" for x in os.listdir(t)], "::/", ok=True)   # (full: fine too)
    elif A.real and fs in MOUNT:
        sh("ntfs-3g" if fs == "ntfs" else "mount", *([] if fs == "ntfs" else ["-t", fs]), d.node(p[3]), W + "/m")
        try:
            shutil.copytree(t, W + "/m", dirs_exist_ok=True)
        except (shutil.Error, OSError):
            pass
        sh("umount", W + "/m")
    elif fs == "ext4":
        with d.volume(p, True) as v:
            sh("debugfs", "-w", "-f", "/dev/stdin", v, ok=True, input="mkdir \"a folder\"\nmkdir \"a folder/another\"\n" +
               "".join(f'write "{t}/{f}" "{os.path.basename(f)}"\n' for f in tree(t)))
    elif fs == "ntfs":
        with d.volume(p, True) as v:
            for f in tree(t):
                sh("ntfscp", "-f", v, f"{t}/{f}", os.path.basename(f), ok=True)
    d.sync()
    d.files[p[1]] = files_of(d, p, fs)


# ---------- UDisks, and Disk Management ----------

class Window:
    def __init__(self):
        env = dict(os.environ, DESKPAD_DISKS_ONLY="/dev/loop" if A.real else "/dev/pretend", LC_ALL="C.UTF-8", HOME=W)
        if A.real:
            env["DISKTEST_DIR"] = W
        self.p = subprocess.Popen([A.drive], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, env=env, bufsize=1)
        assert self.line() == "ready"

    def line(self):
        l = self.p.stdout.readline()
        if not l:
            raise RuntimeError(f"Disk Management has ended ({self.p.wait()})")
        return l.rstrip("\n")

    def do(self, command, yes=True, meanwhile=None):
        """what it said: ["msg ...", "ask ...", ...]"""
        if A.v:
            print("   >", command, file=sys.stderr)
        self.p.stdin.write(command + "\n")
        out = []
        while (l := self.line()) != "end":
            if A.v and not command.startswith("show"):
                print("   <", l, file=sys.stderr)
            out.append(l)
            if l.startswith("ask"):
                if meanwhile:
                    meanwhile()
                    meanwhile = None
                self.p.stdin.write("yes\n" if yes else "no\n")
        return out


def up():
    env = dict(os.environ)
    p = subprocess.Popen(["dbus-daemon", "--session", "--nofork", "--print-address"], stdout=subprocess.PIPE, text=True)
    os.environ["DBUS_SYSTEM_BUS_ADDRESS"] = p.stdout.readline().strip()
    return p


def udisks():
    if not A.real:
        sh("python3", HERE + "/diskd.py", W)
        p = subprocess.Popen([A.diskd, HERE + "/diskd.py", W])
        time.sleep(0.3)
        return p
    exe = next(x for x in ("/usr/libexec/udisks2/udisksd", "/usr/lib/udisks2/udisksd") if os.path.exists(x))
    p = subprocess.Popen([exe], stdout=open(W + "/udisksd.log", "a"), stderr=subprocess.STDOUT)
    for _ in range(100):
        if not sh("busctl", "--address=" + os.environ["DBUS_SYSTEM_BUS_ADDRESS"], "status", "org.freedesktop.UDisks2", ok=True).returncode:
            return p
        time.sleep(0.1)
    raise RuntimeError("udisksd isn't answering")


def expected(d):
    """what Disk Management should show of a disk, from the disk itself"""
    label, parts = d.table()
    if label is None:
        return label, []
    rows, end = [], d.size - (MiB if label == "gpt" else 0)

    def gap(a, b):
        if b - a < MiB:
            return
        for cs, sz in d.ext:
            ce = cs + sz
            if a < ce and b > cs:
                if a + MiB <= cs:
                    rows.append(("free", a, cs - a))
                x, y = max(a, cs), min(b, ce)
                if y - x >= (3 if y < ce else 2) * MiB:   # (each logical drive has the megabyte before it)
                    rows.append(("free-logical", x, y - x))
                if b >= ce + MiB:
                    rows.append(("free", ce, b - ce))
                return
        rows.append(("free", a, b - a))
    at = MiB
    for k, off, size, n in parts:
        gap(at, off)
        rows.append((k, off, size))
        at = max(at, off + size)
    gap(at, end)
    return label, sorted(rows, key=lambda r: r[1])


def shown(w):
    out, cur = {}, None
    for l in w.do("show"):
        f = l.split("\t", 7)
        if f[0] == "disk":
            cur = out[f[1]] = {"size": int(f[2]), "table": None if f[3] == "-" else f[3], "rows": []}
        elif f[0] == "part":
            cur["rows"].append({"kind": f[1], "off": int(f[2]), "size": int(f[3]), "dev": f[4], "fs": f[5], "mount": f[6], "label": f[7]})
    return out


def look(w, disks, what, but=None, before=None):
    """after a step: the table shown is the disk's, and all but the partition at (disk, offset) is as it was"""
    s = None
    for d in disks:
        d.sync()
    for _ in range(30):   # (UDisks learns of a change a little after it's made)
        s = shown(w)
        if all(d.dev in s and s[d.dev]["table"] == expected(d)[0] and
               [(r["kind"], r["off"], r["size"]) for r in s[d.dev]["rows"] if r["kind"] not in ("raw", "whole")] == expected(d)[1] for d in disks):
            break
        time.sleep(0.1)
    for d in disks:
        label, rows = expected(d)
        got = [(r["kind"], r["off"], r["size"]) for r in s.get(d.dev, {"rows": []})["rows"] if r["kind"] not in ("raw", "whole")]
        if got != rows:
            problem(f"{what}: it shows {got}, and the disk has {rows}")
    if before:
        now = snapshot(disks, s)
        for k, v in before.items():
            if k in now and "in use" in (v[2], now[k][2]):
                v, now[k] = v[:2], now[k][:2]
            if k != but and now.get(k) != v:
                problem(f"{what}: the partition at {k[1] // MiB} MB of {k[0]} isn't what it was{'' if k in now else ' (it is gone)'}")
        for k in now:
            if k not in before and k != but:
                problem(f"{what}: there's a partition at {k[1] // MiB} MB of {k[0]} that wasn't there")
    return s


def snapshot(disks, s):
    """every partition: what kind, how large, and the sum of all its bytes (but for one that's mounted: that one's in use)"""
    used = {(dev, r["off"]) for dev, x in s.items() for r in x["rows"] if r["mount"] != "-"}
    return {(d.dev, p[1]): (p[0], p[2], "in use" if A.real and (d.dev, p[1]) in used else d.region(p[1], p[2])) for d in disks for p in d.table()[1]}


def part_at(d, off):
    return next((p for p in d.table()[1] if p[1] == off), None)


def said(out):
    return [l[4:] for l in out if l.startswith("msg ")]


def probe_label(d, off):
    return sh("blkid", "-p", "-s", "LABEL", "-o", "value", "-O", str(off), d.img, ok=True).stdout.strip()


def verify_fs(d, off, fs, what, files):
    p = part_at(d, off)
    if not p:
        problem(f"{what}: there's no partition at {off}")
        return
    n = fs_size(d.img, off, fs)
    if n > p[2]:
        problem(f"{what}: the file system ({n}) is larger than its partition ({p[2]})")
    if n < p[2] - max(2 * MiB, p[2] // 50) and "resize" in what and not full(d, p, fs, n):
        problem(f"{what}: the file system ({n}) doesn't fill its partition ({p[2]})")
    bad = sound(d, p, fs)
    if bad:
        problem(f"{what}: {fs} has errors: {bad}")
    now = files_of(d, p, fs)
    if files is not None and now != files:
        lost = [k for k in files if (now or {}).get(k) != files[k]]
        problem(f"{what}: the files aren't the same: {lost[:4]} of {len(files)}")
    d.files[off] = now


ITEM = {"open": 5, "mount": 6, "unmount": 7, "format": 8, "label": 9, "resize": 10, "delete": 11, "check": 12, "new": 14, "init": 15}
LABELS = ["", "DATA", "My disk", "Ação", "x" * 11, "with 'quotes'", "a;b|c", "$HOME"]


def put(name, text):
    with open(f"{W}/{name}", "w") as f:
        f.write(text)


def ask(d, off, *what):
    """asked of the pretend UDisks behind Disk Management's back"""
    p = part_at(d, off)
    return sh("python3", HERE + "/diskd.py", W, f"/x/{os.path.basename(d.node(p[3]))}", *what)


def refusable(fs, lab, mb):
    """1: the label or the size won't do, and that's known before anything's done; 2: so small that it's only then known"""
    if fs == "vfat" and (len(lab) > 11 or not lab.isascii() or set(lab) & set('"*/:<>?\\|')) or fs == "xfs" and (" " in lab or len(lab) > 12) or fs == "exfat" and len(lab) > 11:
        return 1
    if fs == "xfs" and mb < 300 or fs == "btrfs" and mb < 110:
        return 1
    return 2 if mb < {"f2fs": 60, "ntfs": 8, "vfat": 40}.get(fs, 8) else 0


def others(w, disks):
    """the system's own disk isn't touched, and UDisks can end at any time"""
    for at, c in ((MiB, "format ext4 1 X"), (MiB, "delete"), (-1, "init gpt"), (MiB, "unmount")):
        trail.append(f"the system's disk: {c}")
        w.do(f"at /dev/pretend9 {at}")
        out = w.do(c)
        if not any("The system is running from this volume" in m for m in said(out)):
            problem(f"it said {out}")
    w.do(f"at /dev/pretend9 {MiB}")
    w.do("resize 100000")
    if "pretend9" in open(W + "/asked").read().replace("pretend9p1 Filesystem.Check", ""):
        problem(f"asked of the system's disk: {[l for l in open(W + '/asked') if 'pretend9' in l]}")


def reasons(w, d):
    """an NTFS volume that can't be made smaller: why is said (ntfsresize tells of much else before it comes to that)"""
    def resized(what, mb, word):
        trail.append(what)
        w.do(f"at {d.dev} {MiB}")
        out = w.do(f"resize {mb}")
        if not any(word in m for m in said(out)):
            problem(f"{what}: {said(out)}")
        if part_at(d, MiB)[2] != size:   # (as it was)
            problem(f"{what}: it's {part_at(d, MiB)[2]} now")

    sh("rm", "-f", W + "/fail"), put("gap", "0"), put("mounts", "")
    os.truncate(d.img, 0), os.truncate(d.img, d.size)
    sh("sfdisk", "-q", d.img, input=f"label: gpt\nstart=2048, size={110 * 2048}\n")
    sh("python3", HERE + "/diskd.py", W)
    d.sync()
    for _ in range(50):   # (UDisks learns of it a little after)
        if any(r["off"] == MiB and r["kind"] == "primary" for r in shown(w)[d.dev]["rows"]):
            break
        time.sleep(0.1)
    w.do(f"at {d.dev} {MiB}")
    if said(out := w.do("format ntfs 1 A", True)) or "no dialog" in out:
        problem(f"an NTFS volume made for this: {out}")
    p = part_at(d, MiB)
    size = p[2]
    put_files(d, p, "ntfs")
    resized("an NTFS volume made too small", 1, "take up")
    # mounted, and made smaller: it's mounted again after (ntfsresize leaves it marked to be checked, and the kernel won't have that)
    trail.append(what := "a mounted NTFS volume made smaller")
    w.do(f"at {d.dev} {MiB}")
    out = w.do("mount") + w.do(f"at {d.dev} {MiB}") + w.do("resize 80")
    size = part_at(d, MiB)[2]
    if said(out) or size != 80 * MiB or next(r["mount"] for r in shown(w)[d.dev]["rows"] if r["off"] == MiB) == "-":
        problem(f"{what}: {said(out)}, it's {size}, {shown(w)[d.dev]['rows']}")
    w.do(f"at {d.dev} {MiB}"), w.do("unmount")
    # one that's marked to be checked isn't mounted, and it's said what to do
    trail.append(what := "an NTFS volume that Windows is to check, mounted")
    ask(d, MiB, "Filesystem.Resize", str(78 * MiB))
    w.do(f"at {d.dev} {MiB}")
    out = w.do("mount")
    if not any("Start Windows" in m for m in said(out)):
        problem(f"{what}: {said(out)}")
    ask(d, MiB, "Filesystem.Resize", "0")
    # where a file's clusters are makes no sense
    with open(d.img, "r+b") as f:
        f.seek(MiB)
        boot = f.read(512)
        mft = MiB + int.from_bytes(boot[48:56], "little") * boot[13] * 512
        for n in range(64, 200):
            f.seek(mft + n * 1024)
            r = f.read(1024)
            at = int.from_bytes(r[20:22], "little")
            while r[:4] == b"FILE" and at < 1000 and (t := int.from_bytes(r[at:at + 4], "little")) not in (0x80, 0xFFFFFFFF):
                at += int.from_bytes(r[at + 4:at + 8], "little") or 1024
            if r[:4] == b"FILE" and at < 480 and t == 0x80 and r[at + 8]:
                f.seek(mft + n * 1024 + at + int.from_bytes(r[at + 32:at + 34], "little"))
                f.write(b"\0")
                break
        else:
            raise SystemExit("no file with clusters of its own")
    resized("a damaged NTFS volume made smaller", 40, "only Windows can repair")
    w.do(f"at {d.dev} {MiB}")
    out = w.do("check", False)
    if not any("chkdsk" in m for m in said(out)):   # (ntfsfix finds nothing wrong with it)
        problem(f"a damaged NTFS volume checked: {out}")


def ended(w, d, daemon):
    """UDisks ends: whatever's asked for then is told, and the window goes on"""
    s = shown(w)
    daemon.kill(), daemon.wait()
    trail.append("UDisks has ended")
    rows = s[d.dev]["rows"]
    for r in rows:
        w.do(f"at {d.dev} {r['off']}")
        for c in ("new 5 ext4 A",) if r["kind"].startswith("free") else ("format ext4 1 A", "label A", "delete", "check", "mount", "resize 5"):
            if r["fs"] == "-" and c in ("label A", "check", "mount") or r["mount"] != "-" and c in ("check", "mount"):
                continue
            if r["kind"] == "raw" or c == "resize 5" and r["fs"] == "-" and r["size"] // MiB == 5:   # (nothing to do it to, or nothing to do)
                continue
            if not said(w.do(c)):
                problem(f"{c} with no UDisks: nothing's said")


def main():
    bus, daemon, disks, w = up(), None, [], None
    try:
        disks = [Disk(0, A.mb), Disk(1, A.mb // 2)]
        sh("udevadm", "settle", ok=True)
        daemon = udisks()
        w = Window()
        # (one that the kernel can't mount is made, but UDisks can't give it to its user, and says so)
        kernel = open("/proc/filesystems").read()
        types = [t for t in ("ext4", "vfat", "exfat", "ntfs", "btrfs", "xfs", "f2fs") if t in ("ntfs", "vfat", "exfat") or t in kernel]
        if not A.real:
            types = [t for t, x in (("ext4", "mke2fs resize2fs debugfs e2label"), ("vfat", "mkfs.fat fatlabel mcopy"), ("exfat", "mkfs.exfat fsck.exfat exfatlabel"),
                                    ("ntfs", "mkntfs ntfsresize ntfscp ntfscat ntfslabel"), ("btrfs", "mkfs.btrfs btrfs")) if all(map(shutil.which, x.split()))]
        types *= 3 if len(types) < 3 else 1
        for step in range(A.steps):
            d = R.choice(disks)
            if not A.real:
                put("gap", R.choice(("0", "30", "400", "1500")))
                if os.path.exists(W + "/fail"):
                    os.remove(W + "/fail")
            s = shown(w)
            if R.random() < 0.08 and all(r["mount"] == "-" for r in s[d.dev]["rows"]):
                # another program's work: an MBR disk with an extended partition, logical drives in it and room round about
                a, b, c = sorted(R.sample(range(20, d.size // MiB - 40, 4), 3))
                trail.append(what := f"{d.dev} partitioned by another program: {a} {b} {c}")
                if A.real:
                    sh("wipefs", "-a", "-q", d.dev), sh("blkdiscard", "-z", "-f", d.dev)
                else:
                    os.truncate(d.img, 0), os.truncate(d.img, d.size)
                sh("sfdisk", "--no-reread", "--no-tell-kernel", "-q", "-f", d.dev if A.real else d.img, input="label: dos\n" + "".join(
                    f"start={x * 2048}, size={n * 2048}, type={t}\n" for x, n, t in (
                        (1, R.randint(4, a - 1), 83), (a, d.size // MiB - a - R.choice((0, 10)), 5), (a + 1 + R.choice((0, 5)), R.randint(2, max(2, b - a - 8)), 83))))
                if A.real:
                    sh("partx", "-d", d.dev, ok=True), sh("partx", "-a", d.dev, ok=True), sh("udevadm", "trigger", "-c", "change", d.dev)
                else:
                    sh("python3", HERE + "/diskd.py", W)
                d.files = {}
                s = look(w, disks, what)
            before = snapshot(disks, s)
            label, parts = d.table()
            row = R.choice([None] * (1 if label else 30) + s[d.dev]["rows"])
            if row is None or row["kind"] in ("raw", "whole"):
                if label and R.random() < 0.9 or not label and step and R.random() < 0.2:
                    continue
                kind, yes = R.choice(("gpt", "gpt", "dos")), R.random() < 0.8
                w.do(f"at {d.dev} -1")
                trail.append(what := f"init {d.dev} {kind} {'yes' if yes else 'no'}")
                out = w.do(f"init {kind}", yes)
                if said(out):
                    problem(f"{what}: {said(out)}")
                asked_ = any(l.startswith("ask") for l in out)
                if yes or not asked_:
                    if d.table() != (kind, []):
                        problem(f"{what}: the disk has {d.table()}")
                    d.files = {}
                    before = {k: v for k, v in before.items() if k[0] != d.dev}
                look(w, disks, what, None, before)
                continue
            off = row["off"]
            w.do(f"at {d.dev} {off}")
            can = {int(l.split()[1]) for l in w.do("menu") if l.startswith("item")}
            if row["kind"].startswith("free"):
                fs, lab = R.choice(types), R.choice(LABELS)
                top = row["size"] // MiB
                if row["kind"] == "free-logical":
                    top -= 1 + any(q[0] == "logical" and q[1] == off + row["size"] for q in parts)
                mb = R.choice((top, R.randint(1, max(1, top)), R.randint(1, max(1, min(top, 300)))))
                trail.append(what := f"new {row['kind']} at {off // MiB} of {top}: {mb} MB {fs} '{lab}'")
                out = w.do(f"new {mb} {fs} {lab}")
                p = next((p for p in d.table()[1] if (d.dev, p[1]) not in before), None)
                if said(out) or "refused" in out:
                    what += f" ({said(out)})"
                    if p:   # (made, but not its file system: too small for it, say)
                        before[(d.dev, p[1])] = snapshot(disks, shown(w))[(d.dev, p[1])]
                        d.files[p[1]] = None
                    look(w, disks, what, None, before)
                    if not refusable(fs, lab, mb) and not (label == "dos" and row["kind"] == "free" and len([q for q in parts if q[0] == "primary"] + d.ext) >= 4):
                        problem(what)
                    elif refusable(fs, lab, mb) == 1 and p:
                        problem(f"{what}: it could have been refused, and there's a partition now")
                    continue
                if not p:
                    problem(f"{what}: nothing came of it")
                    continue
                if not (off <= p[1] <= off + 2 * MiB and mb * MiB - MiB <= p[2] <= mb * MiB + MiB):
                    problem(f"{what}: it's {p[2]} at {p[1]}")
                look(w, disks, what, (d.dev, p[1]), before)
                verify_fs(d, p[1], fs, what, None)
                put_files(d, p, fs)
                continue
            p = part_at(d, off)
            fs = row["fs"]
            op = R.choice(["format", "label", "resize", "resize", "resize", "delete", "check", "mount"])
            if ITEM[op] not in can:
                continue
            files = d.files.get(off)
            number = lambda r: int(re.search(r"(\d+)$", r["dev"]).group(1))
            if op == "delete" and row["kind"] == "logical" and any(
                    r["kind"] == "logical" and number(r) > number(row) and r["mount"] != "-" for r in s[d.dev]["rows"]):
                # the ones after it would be renumbered on the disk, and the kernel can't do that with one in use
                trail.append(what := f"delete {row['dev']}, and a logical drive after it is mounted")
                out = w.do("delete", True)
                if not any("Unmount" in m for m in said(out)) or any(l.startswith("ask") for l in out):
                    problem(f"{what}: {out}")
                look(w, disks, what, None, before)
                continue
            if not A.real and op in ("delete", "format") and row["mount"] == "-" and R.random() < 0.25:
                # what was chosen becomes another volume while it's asked about: Yes isn't for that one
                trail.append(what := f"{op} {row['dev']} {fs}, and it's another volume when Yes comes")
                w.do(f"at {d.dev} {off}")
                out = w.do("delete" if op == "delete" else f"format ext4 1 OLD", True, lambda: ask(d, off, "Block.Format", "ext4", "label=OTHER"))
                if not said(out) or probe_label(d, off) != "OTHER":
                    problem(f"{what}: {said(out)}, and it's '{probe_label(d, off)}'")
                look(w, disks, what, (d.dev, off), before)
                d.files[off] = files_of(d, p, "ext4")
                continue
            if not A.real and R.random() < 0.2 and row["mount"] == "-" and op in ("delete", "format", "label", "resize"):
                # one of the steps fails, or says it did once it's done: it must be said, and nothing lost but what was to go
                step_ = R.choice({"delete": ["Partition.Delete"], "format": ["Block.Format"], "label": ["Filesystem.SetLabel"],
                                  "resize": ["Filesystem.Repair", "Filesystem.Resize", "Partition.Resize"]}[op]) + R.choice(("", "+"))
                if step_ == "Partition.Resize":   # (it's tried again: it's to fail every time)
                    step_ += "!"
                room = next((r["size"] for r in s[d.dev]["rows"] if r["off"] == off + p[2] and r["kind"].startswith("free")), 0)
                mb = R.choice((max(1, p[2] // MiB * 3 // 4), (p[2] + room) // MiB))
                sh("rm", "-f", W + "/failed")
                put("fail", step_)
                trail.append(what := f"{op} {row['dev']} {fs}{f' from {p[2] // MiB} to {mb}' if op == 'resize' else ''}, and {step_} fails")
                out = w.do({"delete": "delete", "format": "format ext4 1 NEW", "label": "label NEW", "resize": f"resize {mb}"}[op], True)
                happened = os.path.exists(W + "/failed")
                q = part_at(d, off)
                again = step_ == "Partition.Resize+" and q and q[2] // MiB == mb   # (gone for a moment as it failed: asked again, and done)
                if happened and not again and not any("Something went wrong" in m for m in said(out)):
                    problem(f"{what}: it isn't said: {out}")
                gone = op == "delete" and step_.endswith("+") and happened
                if gone:
                    d.files.pop(off, None)
                    del before[(d.dev, off)]
                look(w, disks, what, None if gone else (d.dev, off), before)
                if op == "format":
                    d.files[off] = None
                elif not gone and fs in FSCK and (happened or op == "resize"):
                    # (one that was made smaller before its partition couldn't be has all of it again)
                    verify_fs(d, off, fs, what if step_.endswith("!") and happened else what.replace("resize", "size"), files)
                continue
            if op == "delete":
                yes = R.random() < 0.7
                trail.append(what := f"delete {row['dev']} {fs} {'yes' if yes else 'no'}")
                out = w.do("delete", yes)
                if said(out):
                    problem(f"{what}: {said(out)}")
                if yes and part_at(d, off):
                    problem(f"{what}: it's still there")
                if yes:
                    d.files.pop(off, None)
                    del before[(d.dev, off)]
                look(w, disks, what, None, before)
            elif op == "format":
                yes, new, lab, quick = R.random() < 0.7, R.choice(types), R.choice(LABELS), R.random() < 0.7
                trail.append(what := f"format {row['dev']} {fs} as {new} '{lab}' {'yes' if yes else 'no'}")
                out = w.do(f"format {new} {int(quick)} {lab}", yes)
                if said(out) or "refused" in out or not yes:
                    if said(out) and not refusable(new, lab, p[2] // MiB):
                        problem(f"{what}: {said(out)}")
                    what += f" ({said(out)})"
                    look(w, disks, what, (d.dev, off) if yes and "refused" not in out else None, before)
                    if yes and "refused" not in out:
                        d.files[off] = None
                    continue
                look(w, disks, what, (d.dev, off), before)
                if part_at(d, off)[2] != p[2]:
                    problem(f"{what}: its size was {p[2]}, and is {part_at(d, off)[2]}")
                verify_fs(d, off, new, what, None)
                put_files(d, part_at(d, off), new)
            elif op == "label":
                lab = R.choice(LABELS)
                trail.append(what := f"label {row['dev']} {fs} '{lab}'")
                out = w.do(f"label {lab}")
                what += f" ({said(out)})" if said(out) else ""
                s = look(w, disks, what, None if "refused" in out else (d.dev, off), before)
                now = next(r["label"] for r in s[d.dev]["rows"] if r["off"] == off)
                if not said(out) and now != lab and not (fs == "vfat" and now.upper() == lab.upper()):
                    problem(f"{what}: it's '{now}'")
                if fs in FSCK and row["mount"] == "-":
                    verify_fs(d, off, fs, what, files)
            elif op == "check":
                trail.append(what := f"check {row['dev']} {fs}")
                out = w.do("check", False)
                if row["mount"] != "-":
                    if not any("Unmount the volume first" in m for m in said(out)):
                        problem(f"{what}, mounted: {out}")
                    continue
                # (one that a failed step left smaller than its partition isn't right, and for ntfsfix that's an error)
                short = fs == "ntfs" and fs_size(d.img, off, fs) < p[2] - MiB
                if not any("No errors" in m for m in said(out)) and fs not in ("exfat", "f2fs") and not short:
                    problem(f"{what}: {out}")
                look(w, disks, what, (d.dev, off), before)
                if fs in FSCK:
                    verify_fs(d, off, fs, what, files)
            elif op == "mount":
                if fs not in MOUNT:
                    continue
                trail.append(what := f"mount {row['dev']} {fs}")
                out = w.do("mount")
                if said(out):
                    problem(f"{what}: {said(out)}")
                look(w, disks, what, (d.dev, off), before)
                w.do(f"at {d.dev} {off}")
                if R.random() < 0.6:   # (some things are done to it as it is)
                    trail.append(f"unmount {row['dev']}")
                    if said(o := w.do("unmount")):
                        problem(f"unmount {row['dev']}: {said(o)}")
                look(w, disks, what, (d.dev, off), before)
            else:
                # (Btrfs volumes this small can't be: they're refused before anything's done)
                nxt = next((r for r in s[d.dev]["rows"] if r["off"] == off + p[2]), None)
                grow = nxt["size"] if nxt and nxt["kind"] == ("free-logical" if row["kind"] == "logical" else "free") else 0
                top = (p[2] + grow - (MiB if grow and any(q[0] == "logical" and q[1] == off + p[2] + grow for q in parts) else 0)) // MiB
                mb = R.choice((top, top, R.randint(1, top), R.randint(max(1, p[2] // MiB // 2), top), p[2] // MiB))
                trail.append(what := f"resize {row['dev']} {fs} {'mounted ' if row['mount'] != '-' else ''}from {p[2] // MiB} to {mb} of {top}")
                out = w.do(f"resize {mb}")
                what += f" ({said(out)})" if said(out) else ""
                if said(out) and fs in ("ntfs", "ext4") and mb < p[2] // MiB and not any("take up" in m or "Type a size" in m for m in said(out)):
                    problem(f"{what}: it isn't said that there's no room for its files")   # (ntfsresize tells of much else first)
                s = look(w, disks, what, None if "refused" in out or "no dialog" in out else (d.dev, off), before)
                if (then := next(r["mount"] != "-" for r in s[d.dev]["rows"] if r["off"] == off)) != (row["mount"] != "-"):
                    problem(f"{what}: it's {'mounted' if then else 'unmounted'} now, and wasn't")
                q = part_at(d, off)
                if not said(out) and "refused" not in out and "no dialog" not in out and abs(q[2] - mb * MiB) > MiB:
                    problem(f"{what}: it's {q[2] / MiB} MB")
                if fs in FSCK and row["mount"] == "-":
                    verify_fs(d, off, fs, what if q[2] != p[2] and not said(out) else what.replace("resize", "size"), files)
        if not A.real:
            others(w, disks)
            if "ntfs" in types:
                reasons(w, disks[1])
            ended(w, disks[0], daemon)
        if A.v:
            print(f"{step + 1} steps, seed {A.seed}, {count[0]} problems", file=sys.stderr)
    finally:
        if w:
            w.p.kill()
        for m in open("/proc/self/mounts").read().split("\n"):
            if m and any(m.startswith(d.dev) for d in disks):
                sh("umount", m.split()[1].replace("\\040", " "), ok=True)
        if daemon:
            daemon.poll() is None and daemon.terminate()
            daemon.wait()
        for d in disks:
            d.close()
        bus.terminate()
    return bool(count[0])


sys.exit(main())
