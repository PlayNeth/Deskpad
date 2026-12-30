#!/usr/bin/env python3
"""desktest.py PROGRAMS FOLDER XSERVER [PART...]: what's by the clock, used as it's meant to be, on an X server of its own:
the Action Center's buttons,
Keep Awake, the low disk space warning, the clock's seconds, the calendar's
weeks and the additional clocks; and Magnifier's Pick Color. Prints problems only."""
import colorsys, datetime, os, random, re, subprocess, sys, time, zoneinfo
from PIL import Image, ImageGrab

PROGS, DIR, XSERVER = sys.argv[1:4]
PARTS = sys.argv[4:]
os.environ.update(PATH=PROGS + ':' + os.environ['PATH'], DESKPAD_WALLPAPERDIR=PROGS + '/theme/wallpapers/deskpad')
LOG = DIR + '/log'
part = ''


def say(*a):
    print(part + ':', *a, flush=True)


def run(*a):
    return subprocess.run([str(x) for x in a], capture_output=True, text=True, errors='replace').stdout


def until(what, secs=8):
    t = time.time() + secs
    while time.time() < t:
        got = what()
        if got:
            return got
        time.sleep(0.05)
    return None


def windows():   # (every window there is that has a name for its class: where it is, and how big)
    w = {}
    for m in re.finditer(r'0x[0-9a-f]+ .*?: \("([^"]*)" "[^"]*"\)\s+(\d+)x(\d+)[+-]-?\d+[+-]-?\d+\s+\+(-?\d+)\+(-?\d+)', run('xwininfo', '-root', '-tree')):
        w.setdefault(m[1], []).append(tuple(int(v) for v in (m[4], m[5], m[2], m[3])))
    return w


def window(cls, secs=8, wide=20):
    return until(lambda: next((w for w in windows().get(cls, []) if w[2] >= wide and w[3] >= 16), None), secs)


def tray(name, secs=8):
    return window(name, secs, 16)


def sized(w, h, secs=5):   # (a window of that size, whatever it's called)
    return until(lambda: next((tuple(int(v) for v in m.groups()) for m in re.finditer(r'\s%dx%d[+-]-?\d+[+-]-?\d+\s+\+(-?\d+)\+(-?\d+)' % (w, h),
                                                                                    run('xwininfo', '-root', '-tree'))), None), secs)


def click(x, y, button=1, wait=0.4):
    run('xdotool', 'mousemove', int(x), int(y), 'click', button)
    time.sleep(wait)


def active():   # (where the window in front is, inside its frame)
    i = run('xwininfo', '-id', run('xdotool', 'getactivewindow').strip() or '0')
    return [int(v) for v in re.findall(r'(?:Absolute upper-left [XY]|Width|Height): +(-?\d+)', i)]


def screen(box=None):
    return ImageGrab.grab(bbox=box, xdisplay=os.environ['DISPLAY']).convert('RGB')


def has(color, box):   # (how many pixels there are of it, there)
    return next((n for n, c in screen(box).getcolors(1 << 24) if c == color), 0)


class Session:
    """an X server and the desktop on it, with these settings (and environment)"""
    def __init__(self, conf, **env):
        n = len(os.listdir(DIR))
        home = f'{DIR}/home{n}'
        self.conf = home + '/c/deskpad/deskpad.conf'
        os.makedirs(home + '/c/deskpad')
        open(self.conf, 'w').write(conf)
        open(LOG, 'w').close()
        r, w = os.pipe()
        self.x = subprocess.Popen([XSERVER, '-displayfd', str(w), '-screen', '0', '1024x768x24', '-nolisten', 'tcp', '-noreset'], pass_fds=(w,),
                                  stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        os.close(w)
        num = b''
        while not num.endswith(b'\n'):
            c = os.read(r, 16)
            if not c:
                sys.exit(say('the X server did not start') or 1)
            num += c
        os.environ.update(DISPLAY=':' + num.decode().strip(), HOME=home, XDG_CONFIG_HOME=home + '/c', XDG_STATE_HOME=home + '/s',
                          XDG_DATA_HOME=home + '/d', XDG_CACHE_HOME=home + '/k', LANG=env.get('LANG', 'en_US.UTF-8'), DESKTEST_LOG=LOG)
        run('xprop', '-root', '-f', '_DESKPAD_AUTOSTARTED', '32c', '-set', '_DESKPAD_AUTOSTARTED', '1')
        self.env = {**os.environ, **env}
        if 'BEFORE' in env:   # (programs of ours in the place of Deskpad's)
            self.env['PATH'] = env['BEFORE'] + ':' + os.environ['PATH']
        self.start()

    def start(self):
        self.wm = subprocess.Popen([PROGS + '/deskpad'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, env=self.env, start_new_session=True)
        if not tray('deskpad-actioncenter', 15):
            say('the desktop did not come up')
        time.sleep(1)

    def end(self):
        self.wm.terminate(), self.wm.wait()
        self.x.terminate(), self.x.wait()   # (what the desktop started goes with it)
        time.sleep(0.5)


def log():
    return open(LOG).read().splitlines()


def notify_pid():
    for p in os.listdir('/proc'):
        if p.isdigit():
            try:
                if open(f'/proc/{p}/comm').read().strip() == 'deskpad-notify' and ('DISPLAY=' + os.environ['DISPLAY'] + '\0') in open(f'/proc/{p}/environ').read():
                    return int(p)
            except OSError:
                pass


def notify_gone():
    pid = notify_pid()
    if pid:
        os.kill(pid, 9)
        until(lambda: not notify_pid(), 3)
    return pid


# ---------- the Action Center's buttons ----------
def center():
    s = Session('[notifications]\nlow_disk = false\n')

    def panel():
        c = tray('deskpad-actioncenter')
        click(c[0] + 8, c[1] + 8)
        return until(lambda: next((w for w in windows().get('deskpad-actioncenter', []) if w[2] == 360), None)) or say('the Action Center did not open')

    # (Network and All Settings, in the last row: each opens its window)
    for what, at, cls in ('Network', 1, 'deskpad-connections'), ('All Settings', 3, 'deskpad-control'):
        if not (p := panel()):
            break
        click(p[0] + 50 + 86 * at, p[1] + p[3] - 40)
        if not window(cls, wide=200):
            say(f'{what}: no window came up')
    # (only the left button presses them)
    if p := panel():
        x, y = p[0] + 50 + 86 * 3, p[1] + p[3] - 40
        box = (x - 40, y - 28, x + 40, y + 28)
        run('xdotool', 'mousemove', x, y), time.sleep(0.4)
        up = screen(box).tobytes()
        for b, name in (3, 'right'), (2, 'middle'):
            run('xdotool', 'mousedown', b), time.sleep(0.3)
            if screen(box).tobytes() != up:
                say(f'the {name} button presses All Settings down')
            run('xdotool', 'mouseup', b), time.sleep(0.3)
            if screen(box).tobytes() != up:
                say(f'the {name} button let go of, All Settings stays down')
        run('xdotool', 'mousedown', 1), time.sleep(0.3)
        if screen(box).tobytes() == up:
            say('the left button does not press All Settings down')
        run('xdotool', 'mousemove', p[0] + 5, p[1] + 5, 'mouseup', 1, 'key', 'Escape')
    s.end()


# ---------- Keep Awake ----------
def awake():
    s = Session('[screensaver]\nname = blank\nwait_minutes = 2\n\n[power]\nmonitor_minutes = 3\nstandby_minutes = 4\n\n[notifications]\nlow_disk = false\n',
                LD_PRELOAD=DIR + '/shim.so', DESKTEST_FAST='1')

    def done():   # (what was done for being left alone)
        return [l for l in log() if l.startswith('run ')]

    def kept():   # (what was last said about the screen)
        return next((l for l in reversed(log()) if l.startswith('screen')), '')

    def tile(button=1):
        c = tray('deskpad-actioncenter')
        click(c[0] + 8, c[1] + 8)
        p = until(lambda: next((w for w in windows().get('deskpad-actioncenter', []) if w[2] == 360), None))
        if not p:
            say('the Action Center did not open')
            return
        click(p[0] + 50, p[1] + p[3] - 40, button)
        return p

    if kept() != 'screen off after 180':
        say('before it, the screen:', kept())
    tile()
    run('xdotool', 'key', 'Escape')
    cup = tray('deskpad-awake', 3)
    if not cup:
        say('turned on: no icon by the clock')
        return s.end()
    vol = tray('deskpad-volume')
    if vol and cup[0] > vol[0]:
        say('its icon is on the wrong side of the volume')
    if not until(lambda: kept() == 'screen kept on', 3):
        say('turned on, the screen:', kept())
    time.sleep(14)
    if done():
        say('turned on, and still:', done())
    # (the settings read again don't undo it, and Deskpad started again still knows of it)
    run('deskpadctl', 'reload'), time.sleep(1)
    if kept() != 'screen kept on':
        say('the settings read again, the screen:', kept())
    s.wm.terminate(), s.wm.wait()
    open(LOG, 'w').close()
    s.start()
    if kept() != 'screen kept on':
        say('Deskpad started again, the screen:', kept())
    # (its tooltip)
    cup = tray('deskpad-awake', 3)
    run('xdotool', 'mousemove', cup[0] + 8, cup[1] + 8), time.sleep(1.2)
    if not has((255, 255, 225), (0, 700, 1024, 740)):
        say('no tooltip on its icon')
    # (one click: off, and the time left alone starts from there)
    click(cup[0] + 8, cup[1] + 8)
    if not until(lambda: not windows().get('deskpad-awake'), 3):
        say('a click on its icon left it there')
    if not until(lambda: kept() == 'screen off after 180', 3):
        say('turned off, the screen:', kept())
    if not until(lambda: any('--saver' in l for l in done()) and any('suspend' in l for l in done()), 16):
        say('turned off and left alone, only this came:', done())
    # (for an hour, from the menu on the tile: 60 seconds here)
    run('xdotool', 'mousemove_relative', 5, 5)
    tile(3)
    if windows().get('deskpad-actioncenter', [(0, 0, 0)])[-1][2] == 360:
        say('the panel stayed under the menu')
    run('xdotool', 'key', 'Down', 'Down', 'Return')
    t = time.time()
    if not tray('deskpad-awake', 3):
        say('for an hour: not on')
    if not until(lambda: not windows().get('deskpad-awake'), 75):
        say('for an hour: on after more than one')
    elif time.time() - t < 50:
        say(f'for an hour: off after {time.time() - t:.0f} minutes')
    n = len(done())
    time.sleep(0.8)
    if len(done()) != n:
        say('over, and at once:', done()[n:])
    time.sleep(6)
    left = [int(l.split()[-1]) for l in log() if l.startswith('left alone')][-1]
    if left > 20000:
        say(f'over: the time left alone goes on from before ({left} ms)')
    # (whoever keeps it on is gone: it's off)
    run('xdotool', 'mousemove_relative', 5, 5)
    tile(), run('xdotool', 'key', 'Escape')
    if not until(lambda: kept() == 'screen kept on', 3):
        say('turned on again, the screen:', kept())
    if notify_gone():
        if not until(lambda: kept() == 'screen off after 180', 3):
            say('the notifications gone, the screen:', kept())
    s.end()


# ---------- the low disk space warning ----------
def lowdisk():
    mounts, space, stand_ins = DIR + '/mounts', DIR + '/space', DIR + '/bin'
    os.makedirs(stand_ins)
    open(mounts, 'w').write('25 1 8:1 / / rw - ext4 /dev/sda1 rw\n26 25 0:9 / /net rw - nfs4 pc:/x rw\n27 25 8:2 / /data rw - xfs /dev/sda2 rw\n28 25 0:8 / /tmp rw - tmpfs tmpfs rw\n')
    open(stand_ins + '/deskpad-cleanup', 'w').write(f'#!/bin/sh\necho "cleanup $*" >> {LOG}\n')
    os.chmod(stand_ins + '/deskpad-cleanup', 0o755)

    def left(root, data):
        open(space + '.new', 'w').write(f'/ 500000 {root}\n/data 40000 {data}\n/net 1000 1\n/tmp 1000 1\n')
        os.rename(space + '.new', space)

    def balloon():
        return has((255, 255, 225), (500, 300, 1024, 735)) > 5000

    def gone(secs=3):
        return until(lambda: not balloon(), secs)

    def kept():
        try:
            return open(s.env['XDG_STATE_HOME'] + '/deskpad/notifications').read()
        except OSError:
            return ''

    left(4000, 20000)
    s = Session('[notifications]\nlow_disk = false\n\n[tray]\nhidden = deskpad-clipboard\n', LD_PRELOAD=DIR + '/shim.so', DESKTEST_FAST='1',
                DESKTEST_MOUNTS=mounts, DESKTEST_SPACE=space, BEFORE=stand_ins)
    time.sleep(7)   # (half a minute, and five: a second each)
    if balloon() or any(l.startswith('asked') for l in log()):
        say('turned off, and it came, or the disks were asked:', log())
    # (turned on where it's set: said at once)
    p = subprocess.Popen([PROGS + '/deskpad-control', 'tray'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    if not until(lambda: 'Customize' in run('xdotool', 'getactivewindow', 'getwindowname')):
        say('Customize Notifications did not open')
    time.sleep(0.5)
    x, y, w, h = active()
    click(x + 20, y + h - 55), click(x + 340 - 130, y + h - 24)
    if not until(lambda: p.poll() is not None):
        say('Customize Notifications did not close')
        p.kill()
    p.wait()
    if 'low_disk = true' not in open(s.conf).read():
        say('it was not turned on in Customize Notifications')
    if not until(balloon):
        say('4 GB left of 500: nothing said')
        return s.end()
    time.sleep(0.3)
    screen().save(DIR + '/low.png')
    asked = {l for l in log() if l.startswith('asked')}
    if asked != {'asked of /', 'asked of /data'}:
        say('it asked:', sorted(asked))
    click(860, 670)
    if not gone():
        say('a click left the balloon there')
    if not until(lambda: 'cleanup /' in log(), 3):
        say('a click did not open Disk Cleanup for /:', [l for l in log() if 'cleanup' in l])
    time.sleep(6)
    if balloon():
        say('said a second time')
    left(100, 20000)
    if not until(balloon):
        say('100 MB left: nothing more said')
    left(400000, 20000)
    if not gone(8):
        say('room again: the balloon stayed')
    left(4500, 20000)
    if not until(balloon):
        say('low a second time: nothing said')
    # (logging in again: not that day; the day after)
    state = s.env['XDG_STATE_HOME'] + '/deskpad/lowdisk'
    for days in 0, 2:
        s.wm.terminate(), s.wm.wait(), notify_gone()
        said = open(state).read().split(' ', 2)
        open(state, 'w').write(' '.join([said[0], str(int(said[1]) - days * 86400), said[2]]))
        s.start()
        came = until(balloon, 7)
        if bool(came) != bool(days):
            say(f'logging in {days} days later:', 'nothing said' if days else 'said again')
    # (Do Not Disturb: only kept)
    left(400000, 20000)
    gone(8)
    c = tray('deskpad-actioncenter')
    click(c[0] + 8, c[1] + 8)
    p = until(lambda: next((w for w in windows().get('deskpad-actioncenter', []) if w[2] == 360), None))
    click(p[0] + 310, p[1] + p[3] - 100), run('xdotool', 'key', 'Escape')
    left(400000, 1000)
    if not until(lambda: '(/data)' in kept(), 9):
        say('Do Not Disturb: not kept in the Action Center')
    if balloon():
        say('Do Not Disturb: said all the same')
    s.end()


# ---------- the clock's seconds, and the calendar's weeks ----------
def weeks():
    y0 = datetime.date(1601, 1, 1)
    want, d = {}, y0
    while d.year < 9999:
        if 1970 <= d.year <= 2100 or (d.month == 1 and d.day < 8) or (d.month == 12 and d.day > 24) or (d.month == 2 and d.day > 26):
            want.setdefault(d.year, []).append(d.isocalendar()[1])
        d += datetime.timedelta(1)
    got = [[int(v) for v in l.split()] for l in open(DIR + '/weeks.txt')]
    for y, w in want.items():
        if got[y - 1601] != w:
            say(f'the weeks of {y} are not what they are in Python')
            break
    if got[-1] != [(datetime.date(2027, 1, 1) + datetime.timedelta(n - 1)).isocalendar()[1] for n in range(-40, 41)]:
        say('days counted past a month are in other weeks')


def clock():
    weeks()
    s = Session('[taskbar]\nclock_seconds = false\n\n[notifications]\nlow_disk = false\n', LD_PRELOAD=DIR + '/shim.so', DESKTEST_COPIES='1', DESKTEST_LAG='15')

    def copies(secs):   # (but for the tray's icons', which are other programs' windows)
        n = len(log())
        time.sleep(secs)
        return [tuple(int(v) for v in l.split()[1].split('x')) for l in log()[n:] if l.startswith('copied') and not l.endswith('16x16')]

    # (set in Taskbar and Start Menu Properties)
    if len(copies(3)) > 2:
        say('without seconds, the taskbar is drawn as time goes')
    p = subprocess.Popen([PROGS + '/deskpad-control', 'taskbar'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    if not until(lambda: 'Taskbar' in run('xdotool', 'getactivewindow', 'getwindowname')):
        say('Taskbar and Start Menu Properties did not open')
    time.sleep(0.6)
    x, y, w, h = active()
    click(x + 200, y + 352), click(x + 40, y + 374), click(x + 213, y + h - 21)
    if not until(lambda: p.poll() is not None):
        say('Taskbar and Start Menu Properties did not close')
        p.kill()
    p.wait()
    conf = open(s.conf).read()
    if 'clock_seconds = true' not in conf or 'week_numbers = true' not in conf:
        say('not turned on in Taskbar and Start Menu Properties:', [l for l in conf.splitlines() if 'clock' in l or 'week' in l])
        return s.end()
    time.sleep(1.5)

    # (each second, in the second: and only the clock is drawn)
    vol, center = tray('deskpad-volume'), tray('deskpad-actioncenter')
    box = ((vol or (850, 0))[0] + 18, 742, center[0] - 4, 766)
    was, bar, late, end = screen(box).tobytes(), screen((0, 741, box[0], 768)).tobytes(), [], time.time() + 6.3
    pid = s.wm.pid
    wrote, n = int(re.search(r'syscw: (\d+)', open(f'/proc/{pid}/io').read())[1]), len(log())
    while time.time() < end:
        now = screen(box).tobytes()
        if now != was:
            was = now
            late.append(time.time() % 1)
        time.sleep(0.01)
    wrote = (int(re.search(r'syscw: (\d+)', open(f'/proc/{pid}/io').read())[1]) - wrote - 3 * (len(log()) - n)) / 6.3
    if len(late) not in (6, 7) or sorted(late)[len(late) // 2] > 0.2:
        say('in 6 seconds it changed at these parts of a second:', ', '.join(f'{v:.2f}' for v in late))
    if screen((0, 741, box[0], 768)).tobytes() != bar:
        say('the rest of the taskbar moved as the clock went on')
    if wrote > 15:
        say(f'the desktop writes {wrote:.0f} times a second')
    got = copies(5)
    if not 4 <= len(got) <= 6 or any(w > 100 or h > 22 for w, h in got):
        say('in 5 seconds these were drawn:', got)
    run('xdotool', 'key', 'super')   # (under the Start menu too)
    time.sleep(1)
    a = screen(box).tobytes()
    time.sleep(1.5)
    if screen(box).tobytes() == a:
        say('the Start menu open: it stands still')
    run('xdotool', 'key', 'Escape')
    calendar(s, 'from Sunday', 6)
    conf = open(s.conf).read()   # (no clock at all: nothing to draw)
    open(s.conf, 'w').write(conf.replace('show_clock = true', 'show_clock = false'))
    run('deskpadctl', 'reload'), time.sleep(1)
    if len(copies(4)) > 1:
        say('the clock taken away, the taskbar is drawn as time goes')
    s.end()
    have = subprocess.run(['locale', '-a'], capture_output=True, text=True).stdout.lower()
    monday = next((l for l in ('de_DE', 'fr_FR', 'es_ES', 'it_IT', 'pl_PL', 'ru_RU') if l.lower() + '.utf8' in have), None)
    conf = '[taskbar]\nclock_seconds = true\nweek_numbers = true\n\n[notifications]\nlow_disk = false\n'
    if monday:
        s = Session(conf, LANG=monday + '.UTF-8')
        calendar(s, 'from Monday', 0)
        s.end()
    s = Session(conf, DESKPAD_RTL='1')   # (right to left: the clock at the left, the numbers at the calendar's right)
    calendar(s, 'right to left', 6, True)
    s.end()


def calendar(s, what, first, rtl=False):   # (first: the day its weeks start on, as Python counts them)
    c = tray('deskpad-actioncenter')
    click(c[0] + (45 if rtl else -30), c[1] + 8)
    at = sized(428, 200)
    if not at:
        say(what + ': the calendar did not open, or has no room for the weeks')
        return

    def ink(cell, row, full):   # (what's written there, as how dark each pixel is: the numbers' column is -1)
        x = 12 + 24 + cell * 26 if cell >= 0 else 12
        w = 26 if cell >= 0 else 21
        if rtl:
            x = 428 - x - w
        p = screen((at[0] + x, at[1] + 12 + 24 + 20 + row * 18, at[0] + x + w, at[1] + 12 + 24 + 20 + row * 18 + 17)).getchannel('R')
        p = p.point(lambda v: min(255, max(0, (255 - v) * 255 // (255 - full))))
        b = p.point(lambda v: 255 * (v > 40)).getbbox()
        return p.crop(b) if b else None

    def same(a, b):
        return a and b and a.size == b.size and max(abs(p - q) for p, q in zip(a.tobytes(), b.tobytes())) < 40

    today = datetime.date.today()
    y, m, seen, digits = today.year, today.month, 0, {}
    for _ in range(13):   # (a year on: every number a day can have too is held against how that day's is written)
        one = datetime.date(y, m, 1)
        start = one - datetime.timedelta((one.weekday() - first) % 7)
        cells = [start + datetime.timedelta(i) for i in range(42)]
        for i, d in enumerate(cells):
            if d.month == m and d != today and d.day not in digits:
                digits[d.day] = ink(i % 7, i // 7, 0)
        for row in range(6):
            week = next(d for d in cells[row * 7:row * 7 + 7] if d.weekday() == 3).isocalendar()[1]
            if week in digits:
                seen += 1
                if not same(ink(-1, row, 10), digits[week]):
                    say(f'{what}: {one:%B %Y}, line {row + 1} is not week {week}')
                    screen().save(f'{DIR}/{what}.png')
                    return
        run('xdotool', 'key', 'Next')
        time.sleep(0.3)
        y, m = (y, m + 1) if m < 12 else (y + 1, 1)
    if seen < 30:
        say(f'{what}: only {seen} numbers were looked at')
    screen().save(f'{DIR}/{what}.png')
    run('xdotool', 'key', 'Escape')


# ---------- the additional clocks ----------
def times():   # (each zone there is, at thousands of moments, against Python's; then their files broken)
    utc, r = datetime.timezone.utc, random.Random(4)
    names = [n for n in sorted(zoneinfo.available_timezones()) if os.path.exists('/usr/share/zoneinfo/' + n)]
    at = [r.randrange(0, 8 * 10 ** 9) for _ in range(300)]
    at += [int(datetime.datetime(y, m, d, h, tzinfo=utc).timestamp()) + s for y in (2025, 2028, 2037, 2038, 2100) for m in (3, 4, 9, 10, 11) for d in (1, 8, 25, 30)
           for h in (0, 1, 2, 7, 10, 16) for s in (-1, 0)]
    open(DIR + '/times', 'w').write('\n'.join(map(str, at)))
    p = subprocess.run([DIR + '/zones', DIR + '/times'], input='\n'.join(names + ['Mars/Olympus', '../zoneinfo/UTC', '/etc/localtime', 'zone.tab', 'Europe']),
                       capture_output=True, text=True, env={**os.environ, 'TZ': 'Asia/Kathmandu'})
    got = p.stdout.splitlines()
    if p.returncode or p.stderr or len(got) != len(names) + 5:
        return say('zones: ended with an error', p.stderr[:1000], got[-1:])
    if got[-5:] != ['none'] * 5:
        say('zones: one that is not there was found')
    for n, line in zip(names, got):
        z = zoneinfo.ZoneInfo(n)
        for t, g in zip(at, line.split()):
            d = datetime.datetime.fromtimestamp(t, z)
            if g != f"{int(d.utcoffset().total_seconds())}{'s' if d.dst() else ''}":
                say(f'{n}: at {t} ({d}) it is {g} from UTC')
                break
    p = subprocess.run([DIR + '/zones', 'break', '7'], input='America/New_York Europe/Dublin Africa/Casablanca Asia/Kolkata UTC', capture_output=True, text=True)
    if p.returncode or p.stderr:
        say('zones: a broken file brought it down:', p.stderr[:1000])


def others():
    times()
    conf = '[notifications]\nlow_disk = false\n'

    def ink(box):   # (what's written there, black on the windows' gray)
        p = screen(box).getchannel('R').point(lambda v: 255 * (v < 100))
        return p.crop(p.getbbox()) if p.getbbox() else None

    def calendar_at(w):
        c = tray('deskpad-actioncenter')
        click(c[0] - 30, c[1] + 8)
        return sized(w, 200, 3) if w else until(lambda: next((tuple(int(v) for v in m.groups()) for m in re.finditer(
            r'\s([4-9]\d\d)x200[+-]-?\d+[+-]-?\d+\s+\+(-?\d+)\+(-?\d+)', run('xwininfo', '-root', '-tree'))), None), 3)

    def tip():   # (how many lines it has)
        c = tray('deskpad-actioncenter')
        run('xdotool', 'mousemove', 300, 300), run('xdotool', 'mousemove', c[0] - 30, c[1] + 8), run('xdotool', 'mousemove_relative', 1, 0), time.sleep(1.2)
        p = screen((400, 600, 1024, 740)).point(lambda v: v)
        rows = [y for y in range(p.height) if sum(p.getpixel((x, y)) == (255, 255, 225) for x in range(p.width)) > 20]
        run('xdotool', 'mousemove', 300, 300), time.sleep(0.3)
        return round((len(rows) - 4) / 13) if rows else 0

    # (as it's written by the clock of a desktop that is there; and here it's always another day: 26 hours apart)
    s = Session(conf, TZ='Pacific/Kiritimati')
    c = tray('deskpad-actioncenter')
    there = lambda: ink((c[0] - 48, 744, c[0] - 8, 764))

    def clock_there():   # (and the minute it's of: not read as one turns)
        while not 0.5 < time.time() % 60 < 59:
            time.sleep(0.1)
        return there(), int(time.time() / 60)

    want, minute = clock_there()
    s.end()
    s = Session(conf, TZ='Etc/GMT+12')
    # (the taskbar's clock goes on as the minute turns, not a second after)
    turn, was = (int(time.time()) // 60 + 1) * 60, there()
    time.sleep(max(0, turn - time.time() - 1.25))
    run('xprop', '-root', '-f', '_DESKTEST', '8s', '-set', '_DESKTEST', 'x')   # (something to look at late in a second: it reckons again from there)
    if not until(lambda: time.time() >= turn and (n := there()) and n.tobytes() != was.tobytes(), turn + 3 - time.time()) or time.time() > turn + 0.45:
        say(f'the minute turned, the taskbar\'s clock goes on {time.time() - turn:.2f} s later')
    if tip() != 1:
        say('without other clocks, the tooltip is not the date alone')
    if not calendar_at(404):
        say('without other clocks, the calendar is not as wide as it was')
    run('xdotool', 'key', 'Escape')
    p = subprocess.Popen([PROGS + '/deskpad-control', 'datetime'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, env=s.env)
    if not until(lambda: 'Date/Time' in run('xdotool', 'getactivewindow', 'getwindowname')):
        say('Date/Time Properties did not open')
    time.sleep(0.6)
    run('xdotool', 'key', 'ctrl+Tab'), run('xdotool', 'key', 'ctrl+Tab'), time.sleep(0.4)
    x, y, w, h = active()
    click(x + 21, y + 86), click(x + 200, y + 111), run('xdotool', 'key', 'End', 'Return'), click(x + 200, y + 138)   # (the last there is: the most to the east)
    run('xdotool', 'type', 'Twenty letters is most of all'), time.sleep(0.3)
    click(x + 380, y + h - 20, wait=1)   # (Apply)
    got = [l for l in open(s.conf).read().splitlines() if l.startswith(('show1', 'zone1', 'name1', 'show2'))]
    if got != ['show1 = true', 'zone1 = Pacific/Kiritimati', 'name1 = Twenty letters is mo', 'show2 = false']:
        say('set in Date/Time Properties, it is kept as:', got)
        open(s.conf, 'a').write('\n[clocks]\nshow1 = true\nzone1 = Pacific/Kiritimati\nname1 = Twenty\n')
        run('deskpadctl', 'reload'), time.sleep(1)
    click(x + 300, y + h - 20)   # (Cancel)
    if tip() != 2:
        say('one more clock, and the tooltip has no line for it')
    if at := calendar_at(None):
        while not 0.5 < time.time() % 60 < 59:
            time.sleep(0.1)
        now = int(time.time() / 60)
        if at[0] < 520:
            say(f'one more clock, and the calendar is {at[0]} wide')
        shown = ink((at[1] + 490, at[2] + 93, at[1] + at[0] - 4, at[2] + 107))
        day = ink((at[1] + 490, at[2] + 108, at[1] + at[0] - 4, at[2] + 123))
        run('xdotool', 'key', 'Escape')
        if now != minute:   # (time has gone on: how it's written now)
            s.end()
            s = Session(conf, TZ='Pacific/Kiritimati')
            want, minute = clock_there()
            s.end()
            s = Session(conf + '\n[clocks]\nshow1 = true\nzone1 = Pacific/Kiritimati\nname1 = Twenty\n', TZ='Etc/GMT+12')
            if (at := calendar_at(None)) and int(time.time() / 60) == minute:
                shown = ink((at[1] + 490, at[2] + 93, at[1] + at[0] - 4, at[2] + 107))
            else:
                shown = want
            run('xdotool', 'key', 'Escape')
        if not shown or shown.size != want.size or shown.tobytes() != want.tobytes():
            say('the time there is not what the clock of a desktop there shows')
            want.save(DIR + '/want.png'), shown and shown.save(DIR + '/shown.png')
        if not day:
            say('it is another day there, and the weekday is not said')
    else:
        say('with one more clock, the calendar did not open')
    # (one whose zone the system has no more, and one with no name of its own; then none again)
    base = conf + '\n[clocks]\nshow1 = %s\nzone1 = Mars/Olympus\nshow2 = %s\nzone2 = Asia/Kolkata\n'
    for on, lines in ('true', 3), ('false', 1):
        open(s.conf, 'w').write(base % (on, on))
        run('deskpadctl', 'reload'), time.sleep(1)
        if (n := tip()) != lines:
            say(f'clocks {on}: the tooltip has {n} lines, not {lines}')
        if on == 'true' and (not (at := calendar_at(None)) or at[0] < 520):
            say('a zone that is gone: the calendar did not open with its clocks')
        run('xdotool', 'key', 'Escape')
    if s.wm.poll() is not None:
        say('the desktop ended')
    s.end()


# ---------- Magnifier's Pick Color ----------
def picker():
    pic = Image.new('RGB', (1024, 768))   # (no pixel like the one beside it)
    pic.putdata([((x * 7 + y * 13) % 256, (x * 31 + y * 3) % 256, (x * 5 + y * 101) % 256) for y in range(768) for x in range(1024)])
    pic.save(DIR + '/pixels.png')
    for size in 100, 150, 200:
        s = Session(f'[accessibility]\ntext_size = {size}\n\n[desktop]\nwallpaper = {DIR}/pixels.png\nwallpaper_mode = center\nicons = false\n\n[notifications]\nlow_disk = false\n')
        try:
            pick(s, size, pic)
        finally:
            s.end()


def pick(s, size, pic):
    if screen().getpixel((500, 400)) != pic.getpixel((500, 400)):
        return say('the picture made for it is not on the screen as it is')

    def clip():
        return run('xclip', '-o', '-selection', 'clipboard')

    def start(x, y):
        run('xdotool', 'mousemove', x, y)
        p = subprocess.Popen([PROGS + '/deskpad-magnifier', '--pick'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        lens = window('deskpad-colorlens')
        if not lens:
            say(f'at {size}%: nothing came up beside the pointer')
        time.sleep(0.5)
        return p, lens and window('deskpad-colorlens')   # (where it is, now that it's up)

    def code(x, y):
        return '#%02X%02X%02X' % pic.getpixel((x, y))

    subprocess.run(['xclip', '-selection', 'clipboard'], input=b'before', stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    for how in ['key', 'Escape'], ['click', 3]:
        p, lens = start(300, 300)
        run('xdotool', *how)
        if not until(lambda: p.poll() is not None, 3):
            say(f'{how[1]} did not give it up')
            p.kill()
        if clip() != 'before':
            say(f'given up with {how[1]}, the clipboard has {clip()}')
    for x, y in (411, 305), (0, 0), (1023, 640), (700, 700):   # (in the middle, in the corners: never over what's looked at)
        p, lens = start(x, y)
        if lens and (lens[0] < 0 or lens[1] < 0 or lens[0] + lens[2] > 1024 or lens[1] + lens[3] > 768 or
                     (lens[0] - 7 <= x < lens[0] + lens[2] + 7 and lens[1] - 7 <= y < lens[1] + lens[3] + 7)):
            say(f'at {size}%, {x} {y}: what it shows is at', lens)
        if lens:   # (its middle square is that pixel, and those beside it those there)
            for dx, dy in (0, 0), (-2, 1), (3, -4):
                if 0 <= x + dx < 1024 and 0 <= y + dy < 768:
                    at = [int(lens[k] + (3 + (6 + d) * 9 + 4.5) * size / 100) for k, d in ((0, dx), (1, dy))]
                    if screen().getpixel(tuple(at)) != pic.getpixel((x + dx, y + dy)):
                        say(f'at {size}%, {x} {y}: it shows another color {dx}, {dy} from there')
        if (x, y) == (411, 305):
            run('xdotool', 'key', 'Right', 'Right', 'Down'), time.sleep(0.3)
            x, y = x + 2, y + 1
        run('xdotool', 'click', 1)
        if not until(lambda: 'Pick Color' in run('xdotool', 'getactivewindow', 'getwindowname'), 4) or not until(lambda: clip() == code(x, y), 3):
            say(f'at {size}%: {code(x, y)} at {x} {y} came out as {clip()}')
        if (x, y) == (700, 700):
            time.sleep(0.4)
            wx, wy, w, h = active()
            r, g, b = pic.getpixel((x, y))
            hue, li, sat = colorsys.rgb_to_hls(r / 255, g / 255, b / 255)
            click(wx + w - 40 * size / 100, wy + 52 * size / 100)
            if clip() != f'rgb({r}, {g}, {b})':
                say('its RGB copied:', clip())
            click(wx + w - 40 * size / 100, wy + 80 * size / 100)
            got = [int(v) for v in re.findall(r'\d+', clip())]
            if not clip().startswith('hsl(') or len(got) != 3 or max(abs(a - b) for a, b in zip(got, (hue * 360, sat * 100, li * 100))) > 0.51:
                say(f'its HSL copied: {clip()}, not {hue * 360:.1f} {sat * 100:.1f} {li * 100:.1f}')
        run('xdotool', 'key', 'Escape')
        if not until(lambda: p.poll() is not None, 3):
            say('its window did not close')
            p.kill()
    # (its hot key, held down as it opens: one of it, whose Escape is its own once they're let go of)
    subprocess.run(['xclip', '-selection', 'clipboard'], input=b'before', stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    run('xdotool', 'mousemove', 300, 300, 'keydown', 'super', 'keydown', 'shift', 'keydown', 'c')
    if not window('deskpad-colorlens'):
        say('its hot key brought nothing up')
    time.sleep(1.8)
    if len(windows().get('deskpad-colorlens', [])) > 1:
        say('its hot key held down brought up several')
    run('xdotool', 'keyup', 'c', 'keyup', 'shift', 'keyup', 'super'), time.sleep(0.3)
    run('xdotool', 'key', 'Escape')
    if not until(lambda: 'deskpad-colorlens' not in windows(), 3):
        say('its hot key held down: Escape did not give it up')
        run('xdotool', 'click', 3)
    time.sleep(0.5)
    if clip() != 'before' or 'Pick Color' in run('xdotool', 'getactivewindow', 'getwindowname'):
        say('its hot key held down, and given up: there is', clip(), run('xdotool', 'getactivewindow', 'getwindowname').strip())
    # (picked twice: the first one's window goes, and the code stays when the last is closed)
    for x, y in (100, 100), (900, 640):
        run('xdotool', 'mousemove', x, y, 'key', 'super+shift+c')
        window('deskpad-colorlens'), time.sleep(0.4)
        run('xdotool', 'click', 1)
        if not until(lambda: clip() == code(x, y), 3):
            say(f'by its hot key, {code(x, y)} came out as {clip()}')
        time.sleep(0.6)
    n = sum(w[2] > 100 for w in windows().get('deskpad-pickcolor', []))
    if n != 1:
        say(f'picked twice, {n} windows of it')
    run('xdotool', 'key', 'Escape'), time.sleep(1)
    if 'deskpad-pickcolor' in windows() or clip() != code(900, 640):
        say(f'closed, the clipboard has {clip()}')
    # (from Magnifier's button)
    m = subprocess.Popen([PROGS + '/deskpad-magnifier'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    until(lambda: 'Magnifier' in run('xdotool', 'getactivewindow', 'getwindowname'))
    time.sleep(0.6)
    x, y, w, h = active()
    click(x + 420, y + 15)
    if not window('deskpad-colorlens'):
        say("Magnifier's button brought nothing up")
    run('xdotool', 'key', 'Escape')
    m.kill(), m.wait()


for f in center, awake, lowdisk, clock, others, picker:
    if not PARTS or f.__name__ in PARTS:
        part = f.__name__
        try:
            f()
        except Exception as e:
            say('it broke off:', type(e).__name__, e)
