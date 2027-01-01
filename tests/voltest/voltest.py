#!/usr/bin/env python3
"""voltest.py SOURCE PROGRAMS WORK XSERVER: what a click on the speaker by the clock shows, on an X server of its own, with a
pretend sound server (fake.c) in the place of the real one; and that event sounds are heard one at a time (sounds.c, with a
pretend player, paplay.c). Prints problems only."""
import glob, os, shlex, subprocess, sys, time

SRC, PROGS, DIR, XSERVER = sys.argv[1:5]
HERE = os.path.dirname(os.path.realpath(__file__))
HAS, ASKED = DIR + '/has', DIR + '/asked'


def say(*a):
    print(*a, flush=True)


def run(*a):
    return subprocess.run([str(x) for x in a], capture_output=True, text=True, errors='replace').stdout


def until(what, secs=8):
    end = time.time() + secs
    while time.time() < end:
        if (got := what()):
            return got
        time.sleep(0.05)


flags = shlex.split(run('pkg-config', '--cflags', 'x11', 'freetype2'))
p = subprocess.run(['cc', '-std=gnu11', '-O1', '-g', '-fsanitize=address,undefined', '-I' + SRC + '/common', *flags, '-o',
                    DIR + '/volume', HERE + '/fake.c', *sorted(glob.glob(SRC + '/daemons/volume/*.c')), '-L' + PROGS, '-ldeskpad',
                    '-Wl,-rpath,' + PROGS, '-lX11', '-lXrender', '-lm'], capture_output=True, text=True)
if p.returncode:
    say('it does not build:', p.stderr[-1500:])
    sys.exit(1)



def one_sound():
    """a new sound stops the one before; one that says more (a device taken out) isn't stopped by "it's done" after it"""
    os.makedirs(DIR + '/bin', exist_ok=True), os.makedirs(DIR + '/run', mode=0o700, exist_ok=True)
    for c in (['cc', '-o', DIR + '/bin/paplay', HERE + '/paplay.c'],
              ['cc', '-std=gnu11', '-I' + SRC + '/common', '-o', DIR + '/sounds', HERE + '/sounds.c', '-L' + PROGS, '-ldeskpad', '-Wl,-rpath,' + PROGS]):
        if (p := subprocess.run(c, capture_output=True, text=True)).returncode:
            return say('it does not build:', p.stderr[-800:])
    for n in ('dialog-information', 'device-removed', 'message-new-instant', 'dialog-question'):
        os.makedirs(DIR + '/share/sounds/freedesktop/stereo', exist_ok=True)
        open(f'{DIR}/share/sounds/freedesktop/stereo/{n}.oga', 'w').close()
    env = dict(os.environ, PATH=DIR + '/bin:' + os.environ['PATH'], XDG_RUNTIME_DIR=DIR + '/run', HOME=DIR, XDG_CONFIG_HOME=DIR + '/none',
               XDG_DATA_HOME=DIR + '/none', XDG_DATA_DIRS=DIR + '/share', PLAYED=DIR + '/played')
    for what, want in ((['device_disconnect', '-150', 'asterisk', '-150', 'notification'], 'play device-removed.oga, end'),
                       (['notification', '-150', 'device_disconnect'], 'play message-new-instant.oga, cut, play device-removed.oga, end'),
                       (['/a.oga', '-150', '/b.oga', '-150', '/c.oga'], 'play a.oga, cut, play b.oga, cut, play c.oga, end'),
                       (['asterisk', '-900', 'asterisk'], 'play dialog-information.oga, end, play dialog-information.oga, end')):
        if os.path.exists(DIR + '/played'):
            os.remove(DIR + '/played')
        subprocess.run([DIR + '/sounds', *what], env=env)
        got = until(lambda: (t := open(DIR + '/played').read() if os.path.exists(DIR + '/played') else '').endswith('end\n') and
                    t.count('end') == want.count('end') and t, 3) or '?'
        time.sleep(0.2)
        got = ', '.join(open(DIR + '/played').read().split('\n')[:-1]) if got != '?' else got
        # (one that's stopped may say so only once the next has begun)
        parts = lambda t: ([w for w in t.split(', ') if w.startswith('play')], t.count('cut'), t.count('end'))
        if parts(got) != parts(want):
            say(f'the sounds {what}: {got}; it should be: {want}')


one_sound()
OUTS = ['sink 1 65 spk Speakers', 'sink 2 40 hdmi HDMI', 'default spk']
PLAYS = ['input 11 80 web-browser firefox Firefox', 'input 12 100 none deskpad-media Media Player', 'input 13 45 none none Game',
         'input 14 50 none none A name that is cut short here', 'input 15 30 none none Radio', 'input 16 70 none none Podcast']


def has(*lines):   # (whole at once: it's looked at all the time)
    open(HAS + '.new', 'w').write('\n'.join(lines) + '\n')
    os.rename(HAS + '.new', HAS)
    time.sleep(0.4)


def asked():
    got = open(ASKED).read().split('\n')[:-1] if os.path.exists(ASKED) else []
    open(ASKED, 'w').close()
    return [tuple([l.split()[0]] + [int(x) for x in l.split()[1:]]) for l in got]


def windows(name):
    out = {}
    for w in run('xdotool', 'search', '--onlyvisible', '--classname', name).split():
        g = dict(l.split('=') for l in run('xdotool', 'getwindowgeometry', '--shell', w).split() if '=' in l)
        if g:
            out[w] = tuple(int(g[k]) for k in ('X', 'Y', 'WIDTH', 'HEIGHT'))
    return out


def pop():   # (its place and size; it has no title bar, so it ends right over the taskbar)
    return next((g for w, g in windows('deskpad-volume').items() if g[2] > 60 and not run('xprop', '-id', w, 'WM_STATE').count('window state')), None)


def click(x, y, button=1):
    run('xdotool', 'mousemove', x, y, 'sleep', '0.05', 'click', button)
    time.sleep(0.3)


CW, TOP = 96, 41   # (a column's width, in English, and where they begin)


def column(i):   # (0: the device's; the middle of it, across)
    x, y, w, h = pop()
    n = min((w - 20 - CW) // CW, 4) if w > 200 else 0
    inner = CW + (2 + n * CW if n else 0)
    return x + 10 + (w - 20 - inner) // 2 + CW // 2 + (2 + i * CW if i else 0), y + TOP


def slide(i, percent):
    x, y = column(i)
    click(x - 2, y + 38 + 90 - 85 * percent // 100)


def open_it():
    if not pop():
        time.sleep(0.5)   # (or it's a double-click)
        click(*speaker)
    return until(pop, 3)


def near(got, input_, index, percent):
    return any(a[:3] == ('volume', input_, index) and abs(a[3] - percent) <= 5 for a in got) and \
        all(a[:3] == ('volume', input_, index) for a in got)


home = DIR + '/home'
os.makedirs(home + '/c/deskpad'), os.makedirs(home + '/run', 0o700)
r, w = os.pipe()
x = subprocess.Popen([XSERVER, '-displayfd', str(w), '-screen', '0', '1024x768x24', '-nolisten', 'tcp', '-noreset'], pass_fds=(w,),
                     stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
os.close(w)
os.environ.update(DISPLAY=':' + os.read(r, 16).decode().strip(), HOME=home, XDG_CONFIG_HOME=home + '/c', XDG_STATE_HOME=home + '/s',
                  XDG_CACHE_HOME=home + '/k', XDG_DATA_HOME=home + '/d', XDG_RUNTIME_DIR=home + '/run', LANG='en_US.UTF-8',
                  DESKPAD_NO_WELCOME='1', DESKPAD_PORTAL_ENV='1', PATH=PROGS + ':' + os.environ['PATH'], VOL_HAS=HAS, VOL_ASKED=ASKED,
                  PULSE_SERVER='unix:' + DIR + '/nowhere', ASAN_OPTIONS='detect_leaks=0')   # (no sound of its own: there's no server to play it)
run('xprop', '-root', '-f', '_DESKPAD_AUTOSTARTED', '32c', '-set', '_DESKPAD_AUTOSTARTED', '1')
wm = subprocess.Popen([PROGS + '/deskpad'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
until(lambda: run('xprop', '-root', '_NET_SUPPORTING_WM_CHECK').find('0x') > 0)
time.sleep(1)
for k in run('pgrep', '-P', wm.pid, '-f', 'deskpad-volume').split():   # (Deskpad's own: this one takes its place)
    subprocess.run(['kill', k])
time.sleep(0.5)
has(*OUTS)
log = open(DIR + '/log', 'w+')
vol = subprocess.Popen([DIR + '/volume', '--tray'], stdout=log, stderr=log)
speaker = until(lambda: next(((g[0] + 8, g[1] + 8) for g in windows('deskpad-volume').values() if g[2] == 16 and g[1] > 700), None))


def tests():
    if not speaker:
        return say('no speaker by the clock')
    if not open_it():
        return say('a click on the speaker shows nothing')
    quiet = pop()
    asked()
    slide(0, 100)
    if not near(got := asked(), 0, 1, 100):
        say('the volume\'s slider, put to the top:', got)
    for long in ('sink 1 65 spk Family 17h/19h/1ah HD Audio Controller Analog Stereo',), ():   # (or none, and that's said)
        has(*long, 'default spk')
        if (g := pop()) and g[2] < (300 if long else 170):
            say('too narrow for the name of the device:' if long else 'too narrow to say there is none:', g)
    has(*OUTS, *PLAYS[:4])
    if (g := pop()) and g[2] <= quiet[2] + 100:
        return say('programs playing, and it is no wider:', quiet, g)
    has(*OUTS, *PLAYS[:3])
    three = pop()
    for i, index, percent in ((1, 11, 20), (2, 12, 50), (3, 13, 100), (0, 1, 30)):
        slide(i, percent)
        if not near(got := asked(), 1 if i else 0, index, percent):
            say(f'slider {i} put to {percent}%:', got)
    for i, index in ((0, 1), (2, 12)):
        cx, cy = column(i)
        click(cx - 18, cy + 165)
        if (got := asked()) != [('mute', 1 if i else 0, index, 1)]:
            say(f'Mute {i}:', got)
        click(cx + 32, cy + 209)   # (the balance, all the way right)
        got = asked()
        if [a[:3] for a in got] != [('balance', 1 if i else 0, index)] or got[0][3] < 80:
            say(f'balance {i}:', got)

    # one program to another device
    cx, cy = column(3)
    click(cx, cy + 240)
    click(cx, cy + 240 + 11 + 1 + 16 + 8)
    if (got := asked()) != [('move', 1, 13, 2)]:
        say('the third program put on HDMI:', got)
    if pop() != three:
        say('that changed its size or closed it')

    # a slider held while a program ends: nothing moves till it's let go
    cx, cy = column(3)
    run('xdotool', 'mousemove', cx - 2, cy + 80, 'mousedown', 1)
    has(*OUTS, PLAYS[0], PLAYS[2])
    if pop() != three:
        say('it changes size with a slider held')
    asked()
    run('xdotool', 'mousemove', cx - 2, cy + 43, 'sleep', '0.2', 'mouseup', 1)
    if not near(got := asked(), 1, 13, 100):
        say('the slider held moves another program\'s:', got)
    if not until(lambda: pop() and pop()[2] < three[2], 2):
        say('it keeps the column of a program that has ended')

    # the device: chosen, given up, and with another one plugged in while the list is open
    gx, gy, gw, gh = pop()
    click(gx + 60, gy + 20)
    has('sink 3 50 usb Headset', *OUTS, *PLAYS[:3])
    if pop() != (gx, gy, gw, gh):
        say('it changes size with the list of devices open')
    click(gx + 60, gy + 31 + 1 + 16 + 8)
    if (got := asked()) != [('default', 0, 2, 0)]:
        say('HDMI chosen:', got)
    time.sleep(0.3)
    if not pop():
        return say('choosing a device closes it')
    gx, gy, gw, gh = pop()
    click(gx + 60, gy + 20)
    click(300, 300)
    if not pop():
        say('a click beside the open list closes it all')
    else:
        click(300, 300)
        if pop():
            say('a click elsewhere does not close it, once its list has been open')

    # more than fit
    has(*OUTS, *PLAYS)
    open_it()
    asked()
    gx, gy, gw, gh = pop()
    if gx < 0 or gx + gw > 1024 or gw > three[2] + CW + 20:
        say('six programs make it too wide:', (gx, gy, gw, gh))
    cx, cy = column(4)
    slide(4, 90)
    if not near(got := asked(), 1, 14, 90):
        say('the fourth of six:', got)
    run('xdotool', 'mousemove', cx, cy + 25, 'sleep', '0.8')
    if not any(14 <= g[3] <= 26 and g[2] > CW and abs(g[1] - cy - 38) < 14 for g in shown()):
        say('a name cut short is not shown whole')
    click(cx + 38, cy + 267), click(cx + 38, cy + 267)   # (the scroll bar's right arrow)
    slide(4, 50), slide(0, 50)
    got = asked()
    if not near([a for a in got if a[1]], 1, 16, 50) or not near([a for a in got if not a[1]], 0, 1, 50):
        say('scrolled to the end, the last program\'s slider and the device\'s:', got)

    # one device: nothing to choose for a program
    tall = pop()[3]
    has(OUTS[0], OUTS[2], *PLAYS)
    if pop()[3] >= tall:
        say('one device alone, and the programs still have theirs to choose')

    # closed by the keys; a double-click leaves it there; shown by the program started again, and by itself with no speaker
    run('xdotool', 'key', 'Escape')
    if until(lambda: not pop(), 2) is None:
        say('Escape does not close it')
    has(*OUTS)
    run('xdotool', 'mousemove', *speaker, 'sleep', '0.6', 'click', '--repeat', 2, '--delay', 80, 1)
    if not until(pop, 2):
        say('a double-click leaves nothing there')
    time.sleep(0.5)
    click(*speaker)
    if pop():
        say('a click on the speaker does not close it')
    again = subprocess.run([DIR + '/volume'], stdout=log, stderr=log, timeout=10)
    if again.returncode or not (g := until(pop, 3)) or g[1] < 400:
        say('started again, it does not come from the speaker:', again.returncode, pop())
    run('xdotool', 'key', 'Escape')
    vol.terminate(), vol.wait()
    run('xdotool', 'mousemove', 300, 300)
    alone = subprocess.Popen([DIR + '/volume'], stdout=log, stderr=log)
    if not (g := until(pop, 3)) or not (g[0] < 300 < g[0] + g[2] and g[1] < 300 < g[1] + g[3]):
        say('alone, it is not by the pointer:', g)
    time.sleep(0.5)
    run('xdotool', 'key', 'Escape')
    try:
        if alone.wait(3):
            say('alone, it ends with', alone.returncode)
    except subprocess.TimeoutExpired:
        say('alone, closed, it does not end'), alone.kill()


def shown():   # (every window on the screen: tooltips have no name)
    out = []
    for l in run('xwininfo', '-root', '-children').split('\n'):
        f = l.split()
        if len(f) > 3 and f[0].startswith('0x') and 'IsViewable' in run('xwininfo', '-id', f[0]):
            size, at = f[-2], f[-1]
            w, rest = size.split('x')
            h = rest.replace('-', '+').split('+')[0]
            out.append((int(at.split('+')[1]), int(at.split('+')[2]), int(w), int(h)))
    return out


tests()
if vol.poll() not in (None, -15):
    say('it has ended:', vol.returncode)
for q in (vol, wm, x):
    q.terminate()
    q.wait()
log.seek(0)
for l in log.read().split('\n'):
    if l.strip() and 'onnect' not in l and 'requests (' not in l:   # (its sound, with no server to go to; the X server, gone)
        say(l)
