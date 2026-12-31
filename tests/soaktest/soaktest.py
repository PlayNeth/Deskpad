#!/usr/bin/env python3
"""soaktest.py PROGRAMS WORK XSERVER [--minutes N] [--only PART,...] [-v]: what a desktop does over days, over and over in a few minutes,
on an X server and a bus of its own: menus, windows, notifications, the clipboard, locking, programs come and gone, what's by the clock (with
a pretend sound server and NetworkManager), controllers plugged in and out (padstest's). After each so many times it's counted what Deskpad's
programs that are always there hold: memory as malloc counts it, open files, threads, programs of theirs, what's theirs in the X server. What
grows by as much every time is a leak; what grows at first and then stops (caches, lists that have an end) isn't. Prints problems only.
--minutes: all of it round and round for so long (make soak; Ctrl+C ends it sooner), then what each held at first and at the end."""
import os, shutil, signal, socket, subprocess, sys, time
from PIL import Image, ImageChops, ImageGrab

PROGS, DIR, XSERVER = sys.argv[1:4]
TESTS = os.path.dirname(os.path.dirname(os.path.realpath(__file__)))
OPT = sys.argv[4:]
MINUTES = float(OPT[OPT.index('--minutes') + 1]) if '--minutes' in OPT else 0
ONLY = OPT[OPT.index('--only') + 1].split(',') if '--only' in OPT else []
LOUD = '-v' in OPT
BLOCKS, MORE = 3, 4   # (after the first, which is for what's only made once; and as many again before anything's called a leak)
problems = 0


def say(*a):
    global problems
    problems += 1
    print(*a, flush=True)


def run(*a, **k):
    return subprocess.run([str(x) for x in a], capture_output=True, text=True, errors='replace', **k).stdout


def x(*a):
    return run('xdotool', *a)


def key(*k):
    x('key', '--delay', 5, *k)


def until(what, secs=5):
    end = time.time() + secs
    while time.time() < end:
        if (got := what()):
            return got
        time.sleep(0.02)


# ---------- what's held ----------

ask = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
ask.bind(f'\0soaktest.{os.getpid()}'), ask.settimeout(3)


def heap(pid):
    try:
        ask.sendto(b'?', f'\0soak.{pid}')
        return int(ask.recv(64))
    except OSError:
        return None


def rss(pid):
    try:
        return next(int(l.split()[1]) for l in open(f'/proc/{pid}/status') if l.startswith('VmRSS')) * 1024
    except (OSError, StopIteration):
        return None


def held():   # {(program, what): how much}
    out, res = {}, {}
    for l in run(DIR + '/soak', 'res').splitlines():
        p, n, b = map(int, l.split())
        res[p] = [res.get(p, [0, 0])[0] + n, res.get(p, [0, 0])[1] + b]
    for name, p in PIDS.items():
        try:
            out[name, 'open files'] = len(os.listdir(f'/proc/{p}/fd'))
            out[name, 'threads'] = len(os.listdir(f'/proc/{p}/task'))
            out[name, 'children'] = len(open(f'/proc/{p}/task/{p}/children').read().split())
        except OSError:
            continue
        if name != 'the X server':
            out[name, 'bytes of memory'] = heap(p)
        if MINUTES:   # (the pages it has: what a leak costs, but they come and go by themselves too)
            out[name, 'bytes of memory in all'] = rss(p)
        if p in res:
            out[name, 'things in the X server'], out[name, 'bytes of pixmaps'] = res[p]
    return {k: v for k, v in out.items() if v is not None}


def settled():
    """what's held once it has stopped changing (the least of what's seen: a program may be in the middle of something)"""
    time.sleep(0.4)
    a = held()
    for _ in range(4):
        time.sleep(0.3)
        b = held()
        same, a = a == b, {k: min(v, a.get(k, v)) for k, v in b.items()}
        if same:
            break
    return a


# (by how much a time, for it to count: a byte more is nothing a program could leave behind)
LEAST = {'bytes of memory': 12, 'bytes of pixmaps': 32}


def growing(seen, times, what):
    steps = [b - a for a, b in zip(seen, seen[1:])]
    least = LEAST.get(what, 0.25) * times
    return min(steps) >= max(least, 0.6 * max(steps))   # (as much every time: what grows by less and less will stop)


def gone():
    dead = [n for n, p in PIDS.items() if not os.path.exists(f'/proc/{p}') or open(f'/proc/{p}/stat').read().rsplit(')', 1)[1].split()[0] == 'Z']
    for n in dead:
        say(f'{part}: {n} is gone')
        del PIDS[n]
    return dead


def screen():
    return ImageGrab.grab(xdisplay=os.environ['DISPLAY']).convert('RGB').crop((0, 0, 940, 768))   # (not the clock)


first = None


def seen():
    """something has come up on the screen (looked for once a part: a test that does nothing finds nothing)"""
    global first
    if first:
        until(lambda: ImageChops.difference(first, screen()).getbbox(), 3) or say(f'{part}: nothing is seen of it')
        first = None


def soak(name, times, fn):
    global part, first
    part, first = name, screen()
    began = time.time()
    fn(times)
    if first:
        say(f"{name}: it isn't looked whether anything comes of it")
    got = [settled()]
    if gone():
        return
    n = 0
    while n < BLOCKS + MORE:
        fn(times)
        got.append(settled())
        n += 1
        if gone():
            return
        if n >= BLOCKS:
            last = got[-BLOCKS:]
            bad = [k for k in last[-1] if all(k in s for s in last) and growing([s[k] for s in last], times, k[1])]
            if not bad:
                break
    if LOUD:
        print(f'  {name}: {n} x {times}, {time.time() - began:.0f} s')
        for k in got[-1]:
            v = [s.get(k, 0) for s in got]
            if v[-1] != v[1]:
                print(f'      {k[0]}, {k[1]}: {v}')
    for k in bad:
        v = [s[k] for s in last]
        say(f'{name}: {k[0]} has {(v[-1] - v[0]) / times / (BLOCKS - 1):.1f} {k[1]} more each time ({" ".join(map(str, v))}, {times} times between)')


# ---------- the session ----------

class Session:
    def __enter__(self):
        global PIDS
        self.all, home = [], DIR + '/home'
        os.makedirs(home + '/c/deskpad'), os.makedirs(home + '/run', 0o700), os.makedirs(home + '/Desktop')
        pics = home + '/pics'
        os.makedirs(pics)
        for i in range(4):
            Image.new('RGB', (640, 480), (60 * i, 90, 200 - 40 * i)).save(f'{pics}/{i}.png')
        open(home + '/c/deskpad/slideshow.list', 'w').write(''.join(f'{pics}/{i}.png\n' for i in range(4)))
        for i in range(12):
            open(f'{home}/Desktop/file{i}.txt', 'w').write('x')
        open(home + '/c/deskpad/deskpad.conf', 'w').write('[desktops]\ncount = 3\n[slideshow]\non = true\nevery = 3600\n[taskmgr]\nupdate_speed = 0\n[accessibility]\n')
        env = {k: v for k, v in os.environ.items() if k not in ('LD_PRELOAD', 'WAYLAND_DISPLAY')}
        env.update(HOME=home, XDG_CONFIG_HOME=home + '/c', XDG_RUNTIME_DIR=home + '/run', XDG_CACHE_HOME=home + '/k', XDG_DATA_HOME=home + '/d', XDG_STATE_HOME=home + '/s',
                   LD_LIBRARY_PATH=PROGS, LC_ALL='C.UTF-8', SHELL='/bin/sh', DESKPAD_NO_WELCOME='1', PATH=DIR + '/alone:' + os.environ['PATH'],
                   DBUS_SESSION_BUS_ADDRESS=f'unix:path={DIR}/bus', DBUS_SYSTEM_BUS_ADDRESS=f'unix:path={DIR}/bus',
                   DESKPAD_RFKILL=DIR + '/rfkill', DESKPAD_SYSFS=DIR, VOL_HAS=DIR + '/has', VOL_ASKED=DIR + '/asked')
        r, w = os.pipe()
        server = self.start([XSERVER, '-displayfd', str(w), '-screen', '0', '1024x768x24', '-nolisten', 'tcp', '-noreset'], env, pass_fds=[w])
        os.close(w)
        with os.fdopen(r) as f:   # (its whole line: closed sooner, the pipe would end the server)
            env['DISPLAY'] = ':' + f.readline().strip()
        open(DIR + '/bus.conf', 'w').write(f'<busconfig><type>session</type><listen>unix:path={DIR}/bus</listen><auth>EXTERNAL</auth><policy context="default">'
                                           '<allow send_destination="*" eavesdrop="true"/><allow eavesdrop="true"/><allow own="*"/></policy></busconfig>')
        self.start(['dbus-daemon', f'--config-file={DIR}/bus.conf', '--nofork', '--nopidfile'], env)
        os.environ.clear(), os.environ.update(env)
        # (malloc's little caches of what was freed count as memory in use, and fill slowly: none)
        self.env = dict(env, LD_PRELOAD=DIR + '/heap.so', GLIBC_TUNABLES='glibc.malloc.tcache_count=0')
        run('xprop', '-root', '-f', '_DESKPAD_AUTOSTARTED', '32c', '-set', '_DESKPAD_AUTOSTARTED', '1')
        PIDS = {'the X server': server.pid}
        time.sleep(0.3)
        for name, cmd in (('notifications', ['deskpad-notify']), ('the window manager', ['deskpad']), ('the desktop', ['deskpad-explorer', '--desktop']), ('the clipboard', ['deskpad-clipboard'])):
            PIDS[name] = self.start([PROGS + '/' + cmd[0], *cmd[1:]], self.env).pid
            time.sleep(1.2)
        r, w = os.pipe()
        self.net = subprocess.Popen([DIR + '/netd'], stdin=r, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True)
        self.all.append(self.net), os.close(r)
        self.says = w   # (it ends when nobody has anything more to say to it)
        os.write(w, b'wifi\tHome\t90\tKEY\nwifi\tOffice\t55\tKEY\nwifi\tCafe\t35\tOPEN\nsaved\tHome\nvpn\tWork\non\tHome\n')
        return self

    def start(self, cmd, env=None, **k):
        p = subprocess.Popen(cmd, env=env or self.env, cwd=PROGS, stdin=subprocess.DEVNULL, stdout=open(DIR + '/log', 'a'), stderr=subprocess.STDOUT, start_new_session=True, **k)
        self.all.append(p)
        return p

    def program(self, name, *cmd):   # (its window)
        p = self.start([PROGS + '/' + cmd[0], *cmd[1:]])
        w = until(lambda: x('search', '--onlyvisible', '--pid', p.pid).split(), 8)
        if not w:
            say(f"{name}: it didn't open")
            return None
        PIDS[name] = p.pid
        x('windowactivate', '--sync', w[-1])
        time.sleep(0.4)
        return w[-1]

    def end(self, name):
        p = PIDS.pop(name, None)
        for q in self.all:
            if q.pid == p:
                q.kill(), q.wait()

    def __exit__(self, *a):
        for p in reversed(self.all):
            try:
                os.killpg(p.pid, signal.SIGKILL)
            except ProcessLookupError:   # (gone, or not one with a group of its own)
                p.kill()
            p.wait()


def ctl(*a):
    run(PROGS + '/deskpadctl', *a)
    time.sleep(0.03)


def program_ends(p, secs=5):
    try:
        p.wait(secs)
    except subprocess.TimeoutExpired:
        say(f"{part}: a program didn't end"), p.kill(), p.wait()


# ---------- what's done ----------

def start_menu(n):
    for _ in range(n):
        ctl('start-menu'), time.sleep(0.05), key('Down', 'Down', 'Right'), seen(), key('Escape', 'Escape', 'Escape')


def search(n):   # (and what's typed there)
    for _ in range(n):
        ctl('start-menu'), time.sleep(0.05), key('c', 'a', 'l'), seen(), key('Escape', 'Escape')


def windows(n):
    p = S.start([DIR + '/soak', 'windows', str(n)])
    seen(), program_ends(p, 60)


def switching(n):
    a, b = (S.start([PROGS + '/deskpad-' + q]) for q in ('calc', 'charmap'))
    for q in a, b:
        until(lambda: x('search', '--onlyvisible', '--pid', q.pid).split(), 8)
    for _ in range(n):
        x('keydown', 'alt', 'key', 'Tab', 'sleep', '0.05', 'key', 'Tab'), seen(), x('keyup', 'alt'), ctl('minimize'), ctl('next'), ctl('maximize')
    for q in a, b:
        q.kill(), q.wait()


def desktop_menu(n):
    for _ in range(n):
        x('mousemove', 600, 500, 'click', 3), time.sleep(0.06), seen(), key('Escape')


def calendar(n):
    for _ in range(n):
        x('mousemove', CLOCK, 755, 'click', 1), time.sleep(0.05), seen(), key('Next', 'Escape')


def action_center(n):
    for _ in range(n):
        x('mousemove', 995, 755, 'click', 1), time.sleep(0.05), seen(), key('Escape')


def run_box(n):
    for _ in range(n):
        ctl('run'), time.sleep(0.05), key('n', 'o'), seen(), key('Escape')


def desktops(n):
    p = S.start([PROGS + '/deskpad-calc'])
    until(lambda: x('search', '--onlyvisible', '--pid', p.pid).split(), 8)
    for i in range(n):
        x('set_desktop', 1 + i % 2), time.sleep(0.02), x('set_desktop', 0), seen(), ctl('show-desktop'), ctl('show-desktop')
    p.kill(), p.wait()


def reloads(n):   # (as the Control Panel tells it to: the taskbar at another edge, and back)
    c = os.environ['XDG_CONFIG_HOME'] + '/deskpad/deskpad.conf'
    was = open(c).read()
    for _ in range(n):
        open(c, 'w').write(was + '[taskbar]\nedge = top\n'), ctl('reload'), time.sleep(0.05), seen()
        open(c, 'w').write(was), ctl('reload'), time.sleep(0.05)


def pictures(n):
    for _ in range(n):
        ctl('next-picture'), time.sleep(0.05), seen()


def notes(n):
    for i in range(n):
        run('busctl', '--address=' + os.environ['DBUS_SESSION_BUS_ADDRESS'], 'call', 'org.freedesktop.Notifications', '/org/freedesktop/Notifications', 'org.freedesktop.Notifications',
            'Notify', 'susssasa{sv}i', 'soak', 0, 'dialog-information', f'Note {i % 10}', 'Something happened', 2, 'default', 'Open', 0, 300 if first else 40)
        seen()


def copies(n):   # (and its history looked at now and then)
    for i in range(n):
        subprocess.run(['xclip', '-selection', 'clipboard', '-l', '3'], input=f'text number {i % 40}', text=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        time.sleep(0.03)
        if i % 8 == 0:
            run(PROGS + '/deskpad-clipboard', '--show'), time.sleep(0.1), seen(), key('Escape')


def files(n):
    d = os.environ['HOME'] + '/Desktop/'
    for i in range(n):
        open(d + 'new.txt', 'w').write('x'), time.sleep(0.05), seen(), os.rename(d + 'new.txt', d + 'other.txt'), time.sleep(0.05), os.unlink(d + 'other.txt'), time.sleep(0.05)


def programs(n):   # (Notepad's opens in the one that's there, if there's one)
    active = lambda: run('xprop', '-root', '_NET_ACTIVE_WINDOW')
    for i in range(n):
        was = active()
        p = S.start([PROGS + '/deskpad-' + ('calc', 'charmap', 'notepad', 'explorer')[i % 4]])
        until(lambda: active() not in (was, ''), 8) or say(f"{part}: it didn't open")
        now = active()
        seen(), time.sleep(0.6)   # (time for Task Manager to have seen it)
        ctl('close'), until(lambda: active() != now), program_ends(p)


def locks(n):
    for i in range(n):
        p = S.start([PROGS + '/deskpad-lock', '--saver', 'blank', '--no-password'])
        until(lambda: x('search', '--onlyvisible', '--classname', 'deskpad-lock').split(), 5)
        seen()
        for _ in range(20):
            key('space')
            try:
                p.wait(0.1)
                break
            except subprocess.TimeoutExpired:
                pass
        program_ends(p)


def inside(name, cmd, *does):
    """a program's own window, left open: what's done in it over and over"""
    def go(n):
        w = globals()['W'].get(name)
        if not w:
            w = W[name] = S.program(name, *cmd)
        if w:
            seen()
            for _ in range(n):
                for d in does:
                    d() if callable(d) else key(d)
                    time.sleep(0.03)
    return go


W = {}
HOVER = lambda: [x('mousemove', 60 + 40 * i, 130) for i in range(4)]


def bar_icon(name):   # (by the clock)
    def at():
        for l in run('xwininfo', '-root', '-tree').split('\n'):
            if f'"{name}"' in l and ' 16x16' in l:
                a, b = l.rsplit('+', 2)[1:]
                return int(a) + 8, int(b) + 8
    return until(at, 8)


def tray(name, cmd):   # (its pop-up)
    def go(n):
        if name not in PIDS:
            PIDS[name] = S.start([PROGS + '/' + cmd if cmd[0] != '/' else cmd, '--tray']).pid
            if not bar_icon(cmd.split('/')[-1] if cmd[0] == '/' else 'deskpad-network'):
                return say(f'{name}: no icon by the clock')
        at = bar_icon(cmd.split('/')[-1] if cmd[0] == '/' else 'deskpad-network')
        for i in range(n):
            # (other programs play, and it's louder)
            open(DIR + '/has.new', 'w').write(f'sink 1 {20 + i % 50} spk Speakers\ndefault spk\n' + ''.join(f'input {20 + i + k} 80 none none Game {k}\n' for k in range(1 + i % 3)))
            os.rename(DIR + '/has.new', DIR + '/has')
            x('mousemove', *at, 'click', 1), time.sleep(0.08), seen(), key('Escape')
    return go


def controllers(n):
    global P
    if 'P' not in globals():   # (padstest's own: its controllers, and the machine they're made up in)
        P = {'__name__': 'pads'}
        argv, sys.argv = sys.argv, ['', PROGS + '/deskpad-pads', '/nowhere', DIR + '/shim.so']
        exec(open(TESTS + '/padstest/padstest.py').read().split('\ndef buttons():')[0], P)
        sys.argv = argv
        P['put'](P['DEV'] + 'uinput'), P['put'](P['DEV'] + 'input/x')
        P['SHIM'] = f'{DIR}/shim.so:{DIR}/heap.so'
        P['put'](P['T'] + '/bin/pkexec', '#!/bin/sh\nexit 0\n'), os.chmod(P['T'] + '/bin/pkexec', 0o755)
        P['s'] = P['Service']('hide_real = false\n')
        S.all.append(P['s'].p)
        PIDS['the controllers'] = P['s'].p.pid
        time.sleep(0.3)
    global first
    first = None   # (nothing to be seen: the pretend one that games would have says it's there)
    KEY, ABS, SOUTH, SYN = (P[k] for k in ('KEY', 'ABS', 'SOUTH', 'SYN'))
    for i in range(n):
        pad = P['Pad'](1)
        v = P['s'].device()
        for k in range(5):
            pad.says(0, (KEY, SOUTH, k & 1), (ABS, 0, 40 * k), SYN)
        P['reports'](v, 2), pad.out(), pad.close(), v.close(), P['s'].made.clear()
        time.sleep(0.05)


CLOCK = 966
# (Explorer, Notepad and Task Manager first: they're left open, and see all the rest come and go)
PARTS = {'Explorer': (inside('Explorer', ['deskpad-explorer', os.path.abspath(DIR) + '/home'], 'F5', 'ctrl+t', 'alt+Up', 'alt+Left', 'ctrl+w', HOVER), 15),
         "Notepad's boxes": (inside('Notepad', ['deskpad-notepad'], 'ctrl+f', 'Escape', 'alt+f', 'Escape', 'Escape', 'ctrl+n', 'ctrl+w'), 12),
         'Task Manager': (inside('Task Manager', ['deskpad-taskmgr'], 'ctrl+Tab', lambda: time.sleep(0.15)), 16),
         'the Start menu': (start_menu, 16), 'the Start menu, searched': (search, 14), 'windows': (windows, 16), 'Alt+Tab': (switching, 14), "the desktop's menu": (desktop_menu, 16),
         'the calendar': (calendar, 16), 'the Action Center': (action_center, 16), 'Run': (run_box, 16), 'desktops': (desktops, 16), 'settings read again': (reloads, 15),
         'the slide show': (pictures, 15), 'notifications': (notes, 40), 'the clipboard': (copies, 40), 'files on the desktop': (files, 20), 'programs opened and closed': (programs, 12),
         'locking': (locks, 10),
         'the volume': (tray('the volume', DIR + '/deskpad-volume'), 16), 'the network': (tray('the network', 'deskpad-connections'), 16), 'controllers': (controllers, 12)}


def round_and_round(parts):
    """all of it for so many minutes; what each held after the first time and at the end, and whether it was still growing"""
    global part, first
    began, got = time.time(), []
    try:
        while time.time() < began + MINUTES * 60 or len(got) < 6:
            for part, (fn, times) in parts.items():
                first = None
                fn(times), gone()
            got.append(settled())
            if LOUD:
                print(f'  {len(got)}, {(time.time() - began) / 60:.0f} min: ' + ', '.join(f'{k[0]} {v // 1024} kB' for k, v in got[-1].items() if k[1] == 'bytes of memory'), flush=True)
    except KeyboardInterrupt:
        if len(got) < 6:
            return print('(ended too soon to tell)')
    late = got[len(got) // 3:]   # (after what's only made once; in quarters, the least of each)
    quarters = [late[len(late) * i // 4:len(late) * (i + 1) // 4] for i in range(4)]
    print(f'{len(got)} times round in {(time.time() - began) / 60:.0f} minutes. What each held after the first, and at the end:')
    for k in sorted(got[-1]):
        if not all(k in g for g in got):
            continue
        a, z, low = got[0][k], got[-1][k], [min(g[k] for g in q) for q in quarters]
        size = (lambda v: f'{v / 1024:,.0f} kB') if 'bytes' in k[1] else str
        # (the pages it has in all are only told: they come and go by the C library's own ways)
        up = 'in all' not in k[1] and all(n > m for m, n in zip(low, low[1:])) and low[3] - low[0] >= (max(16384, low[0] // 100) if 'bytes' in k[1] else 4)
        if a != z or up:
            print(f"  {k[0] + ':':22} {k[1].replace('bytes of ', ''):24} {size(a):>12} -> {size(z):>12}")
        if up:
            say(f'{k[0]} has more and more {k[1]}: ' + ', '.join(map(size, low)))


signal.signal(signal.SIGTERM, lambda *a: sys.exit(1))   # (told to end: what it started goes too)
shutil.rmtree(DIR + '/home', ignore_errors=True)
with Session() as S:
    parts = {k: v for k, v in PARTS.items() if not ONLY or k in ONLY}
    if MINUTES:
        round_and_round(parts)
    else:
        for name, (fn, times) in parts.items():
            soak(name, times, fn)
if 'P' in globals():
    shutil.rmtree(P['T'], ignore_errors=True)
sys.exit(problems > 0)
