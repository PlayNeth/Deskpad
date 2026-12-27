#!/usr/bin/env python3
"""fulltest.py PROGRAMS WORK XSERVER: windows that are full screen, on an X server of its own, with a pretend game (game.c, built in WORK):
where one is once it's a window again, whatever it asked for meanwhile and in whatever order; and the taskbar under it, not over, also when
it's always on top and another window of the game's is in front, and on the monitor it's on alone. Prints problems only."""
import os, re, subprocess, sys, time

PROGS, DIR, XSERVER = sys.argv[1:4]
W, H, BAR = 1024, 768, 28


def say(*a):
    print(*a, flush=True)


def run(*a):
    return subprocess.run([str(x) for x in a], capture_output=True, text=True, errors='replace').stdout


def until(what, secs=2):
    end = time.time() + secs
    while time.time() < end:
        if what():
            return True
        time.sleep(0.05)
    return False


class Game:
    def __init__(self, *box):
        self.p = subprocess.Popen([DIR + '/game'], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1)
        self.tell('big', *box)
        if not until(lambda: self.box() == list(box), 5):
            say(f'a window asks to be at {box}: it is at {self.box()}')
        self.what = ''

    def tell(self, *line):
        self.p.stdin.write(' '.join(map(str, line)) + '\n')
        self.p.stdout.readline()

    def box(self):
        return [int(v) for v in re.findall(r'(?:Absolute upper-left [XY]|Width|Height): +(-?\d+)', run('xwininfo', '-name', 'game'))]

    def is_at(self, what, *box):
        if not until(lambda: self.box() == list(box)):
            say(f'{what}: it is at {self.box()}, not {list(box)}')

    def end(self):
        self.p.kill(), self.p.wait()
        until(lambda: 'game' not in run('xwininfo', '-root', '-tree'))


def order():   # (the root's children, the topmost first: each one's name and box, those inside it too)
    out = []
    for l in run('xwininfo', '-root', '-tree').splitlines():
        m = re.match(r'^( +)0x[0-9a-f]+ (?:"(.*?)"|\(has no name\)).*?(\d+)x(\d+)\S+ +\+(-?\d+)\+(-?\d+)$', l)
        if m and len(m[1]) == 5:
            out.append([m[2], (int(m[5]), int(m[6]), int(m[3]), int(m[4]))])
        elif m and out and m[2] in ('game', 'small', 'pinned'):
            out[-1][0] = m[2]
    return out


def bar_is(over, what, bar=(0, H - BAR, W, BAR)):
    def there():
        o = order()
        g, b = next((i for i, v in enumerate(o) if v[0] == 'game'), None), next((i for i, v in enumerate(o) if v[1] == bar), None)
        return g is not None and b is not None and (b < g) == over
    if not until(there):
        say(f"{what}: the taskbar is {'under' if over else 'over'} it", [v for v in order() if v[0] or v[1] == bar])


home = DIR + '/home'
os.makedirs(home + '/c/deskpad')
open(home + '/c/deskpad/deskpad.conf', 'w').write('[taskbar]\nclock_24h = true\n')
r, w = os.pipe()
x = subprocess.Popen([XSERVER, '-displayfd', str(w), '-screen', '0', f'{W}x{H}x24', '-nolisten', 'tcp', '-noreset'], pass_fds=(w,), stdout=subprocess.DEVNULL,
                     stderr=subprocess.DEVNULL)
os.close(w)
os.environ.update(PATH=PROGS + ':' + os.environ['PATH'], DISPLAY=':' + os.read(r, 16).decode().strip(), HOME=home, XDG_CONFIG_HOME=home + '/c',
                  XDG_STATE_HOME=home + '/s', XDG_DATA_HOME=home + '/d', XDG_CACHE_HOME=home + '/k', LANG='en_US.UTF-8')
run('xprop', '-root', '-f', '_DESKPAD_AUTOSTARTED', '32c', '-set', '_DESKPAD_AUTOSTARTED', '1')
wm = subprocess.Popen([PROGS + '/deskpad'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True)
try:
    if not until(lambda: 'deskpad-actioncenter' in run('xwininfo', '-root', '-tree'), 15):
        say('the desktop did not come up')
    PLACE, FULL = (200, 150, 500, 400), (0, 0, W, H)

    def goes(what, *asks, to=PLACE):
        g = Game(*PLACE)
        g.tell('full', 1), g.is_at(what + ', full screen', *FULL)
        for a in asks:
            g.tell(*a)
        time.sleep(0.2)
        if g.box() != list(FULL):
            say(f'{what}: no longer full screen, before it asks to be: {g.box()}')
        g.tell('full', 0), g.is_at(what, *to)
        g.end()
    goes('nothing asked')
    goes('its place and size asked for first', ('ask', 100, 120, 640, 480), to=(100, 120, 640, 480))
    goes('its size alone', ('ask', '-', '-', 640, 480), to=(200, 150, 640, 480))
    goes('its place, then its size', ('ask', 100, 120, '-', '-'), ('ask', '-', '-', 640, 480), to=(100, 120, 640, 480))
    goes("the monitor's place and size asked for again", ('ask', 0, 0, W, H))
    goes("the monitor's place, then its size", ('ask', 0, 0, '-', '-'), ('ask', '-', '-', W, H))
    goes("the monitor's size alone", ('ask', '-', '-', W, H))
    goes('only one size now, another than it had', ('limits', 640, 480), to=(200, 150, 640, 480))
    goes("only one size while it's full screen, the monitor's", ('limits', W, H))
    goes('a size in the corner', ('ask', 0, 0, 640, 480), to=(4, 23, 640, 480))   # (its title bar on the screen)

    g = Game(*PLACE)
    bar_is(True, 'a window')
    g.tell('full', 1)
    bar_is(False, 'full screen')
    g.tell('above', 1), g.tell('small'), g.tell('front')
    until(lambda: any(v[0] == 'small' for v in order()))
    time.sleep(0.3)
    bar_is(False, "full screen and always on top, the game's other window in front")
    # (Alt+Esc sends the game to the back, and another that's always on top comes next: the taskbar isn't taken there with it,
    # under the ordinary window)
    g.tell('pinned')
    until(lambda: any(v[0] == 'pinned' for v in order()))
    run('xdotool', 'windowactivate', run('xdotool', 'search', '--name', '^game$').split()[0])
    time.sleep(0.4)
    run('xdotool', 'key', 'alt+Escape')
    time.sleep(0.5)
    now = [v[0] or ('bar' if v[1] == (0, H - BAR, W, BAR) else '') for v in order()]
    if not {'bar', 'small', 'game'} <= set(now) or now.index('small') > now.index('game'):
        say('Alt+Esc does not send the game to the back:', now[:8])
    elif now.index('bar') > now.index('small'):
        say('the game sent to the back: the taskbar went with it, under other windows', now[:8])
    g.tell('full', 0)
    bar_is(True, 'always on top, a window again')
    g.end()

    # (the game on the monitor beside the taskbar's, with something always on top over the bar)
    run('xrandr', '--setmonitor', '*A', '512/200x768/200+0+0', 'screen'), run('xrandr', '--setmonitor', 'B', '512/200x768/200+512+0', 'none')
    half = (0, H - BAR, 512, BAR)
    until(lambda: any(v[1] == half for v in order()))
    g = Game(600, 200, 300, 200)
    g.tell('full', 1), g.is_at('full screen on the other monitor', 512, 0, 512, 768)
    g.tell('above', 1), g.tell('small'), g.tell('front')
    until(lambda: any(v[0] == 'small' for v in order()))
    time.sleep(0.3)
    bar_is(True, 'full screen on the monitor the taskbar is not on', half)
    g.end()
    if wm.poll() is not None:
        say('Deskpad ended')
finally:
    wm.terminate(), wm.wait()
    x.terminate(), x.wait()
