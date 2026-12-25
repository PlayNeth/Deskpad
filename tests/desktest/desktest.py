#!/usr/bin/env python3
"""desktest.py PROGRAMS FOLDER XSERVER [PART...]: what's by the clock, used as it's meant to be, on an X server of its own:
Keep Awake, and the low disk space warning. Prints problems only."""
import os, re, subprocess, sys, time
from PIL import ImageGrab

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
    def __init__(self, conf, size='1024x768x24', args=(), **env):
        n = len(os.listdir(DIR))
        home = f'{DIR}/home{n}'
        self.conf = home + '/c/deskpad/deskpad.conf'
        os.makedirs(home + '/c/deskpad')
        open(self.conf, 'w').write(conf)
        open(LOG, 'w').close()
        r, w = os.pipe()
        self.x = subprocess.Popen([XSERVER, '-displayfd', str(w), '-screen', '0', size, '-nolisten', 'tcp', *args], pass_fds=(w,),
                                  stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        os.close(w)
        num = b''
        while not num.endswith(b'\n'):
            c = os.read(r, 16)
            if not c:
                sys.exit(say('the X server did not start') or 1)
            num += c
        os.environ.update(DISPLAY=':' + num.decode().strip(), HOME=home, XDG_CONFIG_HOME=home + '/c', XDG_STATE_HOME=home + '/s',
                          XDG_DATA_HOME=home + '/d', XDG_CACHE_HOME=home + '/k', LANG='en_US.UTF-8', DESKTEST_LOG=LOG)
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


for f in awake, lowdisk:
    if not PARTS or f.__name__ in PARTS:
        part = f.__name__
        try:
            f()
        except Exception as e:
            say('it broke off:', type(e).__name__, e)
