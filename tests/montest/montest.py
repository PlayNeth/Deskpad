#!/usr/bin/env python3
"""montest.py PROGRAMS FOLDER XSERVER: two monitors of different heights side by side (RandR's own, on an X server of its
own): the taskbar on the main one alone, what opens from it on that monitor too, windows filling what's free of each, what
programs are told of it, the main one changed with the screen's size as it was, the taskbar's other edges, and a taskbar on
each. Prints problems only."""
import os, re, subprocess, sys, time

PROGS, DIR, XSERVER = sys.argv[1:4]
BAR = 28
part = ''


def say(*a):
    print(part + ':', *a, flush=True)


def run(*a):
    return subprocess.run([str(x) for x in a], capture_output=True, text=True, errors='replace').stdout


def until(what, secs=6):
    t = time.time() + secs
    while time.time() < t:
        got = what()
        if got:
            return got
        time.sleep(0.05)
    return None


def windows():   # (the root's own children that are to be seen: where each is, how big, what it's called)
    out = []
    for m in re.finditer(r'^     (0x[0-9a-f]+) (.*?)\s+(\d+)x(\d+)[+-]-?\d+[+-]-?\d+\s+\+(-?\d+)\+(-?\d+)$', run('xwininfo', '-root', '-tree'), re.M):
        out.append((int(m[5]), int(m[6]), int(m[3]), int(m[4]), m[2], m[1]))
    return [w for w in out if 'IsViewable' in run('xwininfo', '-id', w[5])]


def at(x, y, w, h):   # (one exactly there)
    return next((v for v in windows() if v[:4] == (x, y, w, h)), None)


def expect(what, *box):
    if not until(lambda: at(*box)):
        say(f'{what}: nothing at {box}; there are', [v[:4] for v in windows() if v[2] > 8 and v[3] > 1])


def command(c):
    run('xprop', '-root', '-f', '_DESKPAD_COMMAND', '8u', '-set', '_DESKPAD_COMMAND', c)


def opened(what, do, inside):   # (what do() opens: all of it on that monitor)
    before = {v[5] for v in windows()}
    do()
    new = until(lambda: [v for v in windows() if v[5] not in before and v[2] > 40 and v[3] > 40])
    if not new:
        say(f'{what}: not opened')
        return None
    time.sleep(0.3)
    v = new[-1]
    x, y, w, h = inside
    if v[0] < x or v[1] < y or v[0] + v[2] > x + w or v[1] + v[3] > y + h:
        say(f'{what}: at {v[:4]}, not within {inside}')
    return v


def areas(name):
    v = [int(n) for n in re.findall(r'\d+', run('xprop', '-root', name).partition('=')[2])]
    return [tuple(v[i:i + 4]) for i in range(0, len(v), 4)]


def told(each, whole):
    got = until(lambda: sorted(areas('_GTK_WORKAREAS_D0')) == sorted(each)) and areas('_NET_WORKAREA')
    if not got:
        say('_GTK_WORKAREAS_D0:', areas('_GTK_WORKAREAS_D0'), 'not', each)
    elif got[0] != whole:
        say('_NET_WORKAREA:', got[0], 'not', whole)


def monitors(*boxes):   # (the first one the main one)
    for name in re.findall(r'^ \d+: \+?\*?(M\d)', run('xrandr', '--listmonitors'), re.M):
        run('xrandr', '--delmonitor', name)
    for i, (x, y, w, h) in enumerate(boxes):
        run('xrandr', '--setmonitor', ('' if i else '*') + f'M{i}', f'{w}/200x{h}/200+{x}+{y}', 'none' if i else 'screen')


def setting(**kv):
    open(CONF, 'w').write('[taskbar]\n' + ''.join(f'{k} = {v}\n' for k, v in kv.items()) + '[notifications]\nshow = true\n')
    command('reload')
    time.sleep(0.5)


def key(k):
    run('xdotool', 'key', k)


def click(x, y):
    run('xdotool', 'mousemove', x, y, 'click', 1)


home = DIR + '/home'
CONF = home + '/c/deskpad/deskpad.conf'
os.makedirs(home + '/c/deskpad')
open(CONF, 'w').write('[taskbar]\nclock_24h = true\n')
r, w = os.pipe()
x = subprocess.Popen([XSERVER, '-displayfd', str(w), '-screen', '0', '1600x768x24', '-nolisten', 'tcp', '-noreset'], pass_fds=(w,),
                     stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
os.close(w)
num = os.read(r, 16).decode().strip()
os.environ.update(PATH=PROGS + ':' + os.environ['PATH'], DISPLAY=':' + num, HOME=home, XDG_CONFIG_HOME=home + '/c', XDG_STATE_HOME=home + '/s',
                  XDG_DATA_HOME=home + '/d', XDG_CACHE_HOME=home + '/k', LANG='en_US.UTF-8')
# (XLibre 25's Xvfb leaves its output at 1280x1024 whatever the screen is, and the pointer can't leave that: made the screen's size)
if not re.search(r' 1600x768\+0\+0', run('xrandr')):
    run('xrandr', '--newmode', 'whole', 73, 1600, 1600, 1600, 1600, 768, 768, 768, 768), run('xrandr', '--addmode', 'screen', 'whole')
    run('xrandr', '--fb', '1600x768', '--output', 'screen', '--mode', 'whole')
    if not re.search(r' 1600x768\+0\+0', run('xrandr')):
        print("the X server's output can't be made 1600x768:", run('xrandr'))
run('xprop', '-root', '-f', '_DESKPAD_AUTOSTARTED', '32c', '-set', '_DESKPAD_AUTOSTARTED', '1')
wm = subprocess.Popen([PROGS + '/deskpad'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True)
L, R = (0, 0, 800, 768), (800, 0, 800, 600)   # (the main one the shorter, on the right)
try:
    part = 'one monitor'
    if not until(lambda: 'deskpad-actioncenter' in run('xwininfo', '-root', '-tree'), 15):
        say('the desktop did not come up')
    expect('taskbar', 0, 768 - BAR, 1600, BAR)
    until(lambda: any(v[:4] == (0, 0, 1600, 768) for v in windows()))   # (the desktop's icons)
    time.sleep(1)

    part = 'the main one on the right'
    monitors(R, L)
    expect('taskbar', 800, 600 - BAR, 800, BAR)
    told([L, (800, 0, 800, 600 - BAR)], (0, 0, 1600, 600 - BAR))
    free = (800, 0, 800, 600 - BAR + 2)   # (menus go two pixels over the bar's edge)
    v = opened('Start menu', lambda: click(825, 590), free)
    if v and v[1] + v[3] < 600 - BAR - 4:
        say('Start menu: it does not reach the bar', v[:4])
    key('Escape')
    opened('the taskbar\'s menu', lambda: run('xdotool', 'mousemove', 1150, 590, 'click', 3), (800, 0, 800, 600))
    key('Escape')
    opened('calendar', lambda: click(1600 - 45, 588), free)
    key('Escape')
    tray = re.search(r'"deskpad-actioncenter".*\+(\d+)\+(\d+)$', run('xwininfo', '-root', '-tree'), re.M)
    opened('Action Center', lambda: click(int(tray[1]) + 8, int(tray[2]) + 8), (800, 0, 800, 600 - BAR))
    key('Escape')
    opened('Run', lambda: command('run'), free)
    key('Escape')

    part = 'windows'
    pad = subprocess.Popen(['deskpad-notepad'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    win = until(lambda: re.findall(r'(0x[0-9a-f]+) .*\("deskpad-notepad"', run('xwininfo', '-root', '-tree')), 10)
    if not win:
        sys.exit(say('Notepad did not open'))
    run('xdotool', 'windowactivate', win[-1])

    def filled(what, x, y, w, h):   # (maximized: its sides past the edges, its bottom at what's free)
        run('xdotool', 'windowmove', win[-1], x + 60, y + 60)
        time.sleep(0.3)
        key('super+Up')
        def geo():
            i = run('xwininfo', '-id', win[-1])
            return [int(v) for v in re.findall(r'(?:Absolute upper-left [XY]|Width|Height): +(-?\d+)', i)]
        if not until(lambda: (lambda g: g[0] == x and g[2] == w and g[1] + g[3] == y + h)(geo())):
            say(f'{what}: maximized it is at {geo()}, not down to {y + h}')
        key('super+Down')
        time.sleep(0.3)
    filled('beside the taskbar\'s monitor', *L)
    filled('on the taskbar\'s monitor', 800, 0, 800, 600 - BAR)

    part = 'the main one on the left'
    monitors(L, R)   # (the screen's size as it was)
    expect('taskbar', 0, 768 - BAR, 800, BAR)
    told([(0, 0, 800, 768 - BAR), R], (0, 0, 1600, 768 - BAR))

    part = 'other edges'
    side = 0
    for edge in 'top', 'left', 'right':
        setting(edge=edge)
        bar = until(lambda: next((v for v in windows() if v[0] >= 0 and v[0] + v[2] <= 800 and (v[2] == 800) != (v[3] == 768) and min(v[2:4]) > 20), None))
        if not bar:
            say(edge, 'no taskbar on the main monitor')
            continue
        want = {'top': (0, 0), 'left': (0, 0), 'right': (800 - bar[2], 0)}[edge]
        if bar[:2] != want:
            say(edge, 'the taskbar is at', bar[:4])
        t = bar[3] if edge == 'top' else bar[2]
        own = {'top': (0, t, 800, 768 - t), 'left': (t, 0, 800 - t, 768), 'right': (0, 0, 800 - t, 768)}[edge]
        whole = {'top': (0, t, 1600, 768 - t), 'left': (t, 0, 1600 - t, 768), 'right': (0, 0, 1600, 768)}[edge]
        told([own, R], whole)
        opened(edge + ' Start menu', lambda: command('start-menu'), (own[0] - 2, own[1] - 2, own[2] + 4, own[3] + 4))
        key('Escape')

    part = 'a taskbar on each'
    setting(edge='bottom', multi_monitor='true')
    expect('the main one\'s', 0, 768 - BAR, 800, BAR)
    expect('the other\'s', 800, 600 - BAR, 800, BAR)
    told([(0, 0, 800, 768 - BAR), (800, 0, 800, 600 - BAR)], (0, 0, 1600, 768 - BAR))

    part = 'hidden'
    setting(edge='bottom', auto_hide='true')
    run('xdotool', 'mousemove', 400, 300)
    expect('its strip', 0, 766, 800, 2)
    told([L, R], (0, 0, 1600, 768))
    run('xdotool', 'mousemove', 400, 767)
    expect('the pointer on it', 0, 768 - BAR, 800, BAR)
    if wm.poll() is not None:
        say('Deskpad ended')
    pad.terminate()
finally:
    wm.terminate(), wm.wait()
    x.terminate(), x.wait()
