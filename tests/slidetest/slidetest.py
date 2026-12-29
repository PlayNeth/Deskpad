#!/usr/bin/env python3
"""slidetest.py PROGRAMS FOLDER XSERVER: the desktop's slide show, on an X server of its own: the pictures one after another, by
hand and by the clock; what isn't a picture or isn't there gone past; the same one after logging in again; nothing changed under a
full-screen program; a picture set from elsewhere ending it; and set up in Display Properties. Prints problems only."""
import os, re, shutil, subprocess, sys, time
from PIL import Image, ImageGrab
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'harness'))
sys.dont_write_bytecode = True   # (nothing left in the source)
from place import place

PROGS, DIR, XSERVER = sys.argv[1:4]
HOME = DIR + '/home'
CONF = HOME + '/c/deskpad'
PICS = DIR + '/pictures'
os.makedirs(CONF), os.makedirs(PICS)
os.environ.update(HOME=HOME, XDG_CONFIG_HOME=HOME + '/c', XDG_STATE_HOME=HOME + '/s', XDG_DATA_HOME=HOME + '/d', XDG_CACHE_HOME=HOME + '/k', LANG='C.UTF-8',
                  PATH=PROGS + ':' + os.environ['PATH'], DESKPAD_WALLPAPERDIR=PROGS + '/theme/wallpapers/deskpad')
COLORS = {'a red': (200, 0, 0), 'b green': (0, 160, 0), 'c not a picture': None, 'd not there': None, 'e blue': (0, 0, 220), 'f left out': (250, 250, 0)}
for n, c in COLORS.items():
    if c:   # (as big as a photo: it takes a while to read)
        Image.new('RGB', (4000, 3000), c).save(f'{PICS}/{n}.png')
    elif 'there' not in n:
        open(f'{PICS}/{n}.png', 'w').write('no')
SHOWN = ['a red', 'b green', 'e blue']


def say(*a):
    print(*a, flush=True)


def run(*a):
    return subprocess.run([str(x) for x in a], capture_output=True, text=True, errors='replace').stdout


def settings(on=True, every=3600, shuffle=False, more=''):
    open(CONF + '/deskpad.conf', 'w').write(f'[desktop]\ncolor = #3a6ea5\nicons = false\n\n[slideshow]\non = {str(on).lower()}\nevery = {every}\nshuffle = {str(shuffle).lower()}\n{more}')
    open(CONF + '/slideshow.list', 'w').write(''.join(('#' if 'left out' in n else '') + f'{PICS}/{n}.png\n' for n in COLORS))


def says():   # (which Deskpad says is there)
    m = re.search(r'= "(.*)"', run('xprop', '-root', '-notype', '_DESKPAD_WALLPAPER'))
    return os.path.basename(m[1])[:-4] if m else None


def seen():   # (which it is, from its color)
    c = ImageGrab.grab(xdisplay=os.environ['DISPLAY']).convert('RGB').getpixel((900, 500))
    return next((n for n, k in COLORS.items() if k and max(abs(a - b) for a, b in zip(c, k)) < 6), c)


def until(what, secs=8):
    t = time.time() + secs
    while time.time() < t:
        if what():
            return True
        time.sleep(0.05)
    return False


def desk():
    p = subprocess.Popen([PROGS + '/deskpad'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                         env={**os.environ, 'LD_PRELOAD': os.environ.get('LD_PRELOAD', '') + ' ' + DIR + '/opened.so', 'OPENED': DIR + '/opened'})
    time.sleep(2.5)
    if p.poll() is not None:
        say('the desktop did not stay up')
    return p


def expect(name, what, secs=8):
    if not until(lambda: says() == name and seen() == name, secs):
        say(f'{what}: {name} was to be there; Deskpad says {says()}, and it looks like {seen()}')


r, w = os.pipe()
xs = subprocess.Popen([XSERVER, '-displayfd', str(w), '-screen', '0', '1024x768x24', '-nolisten', 'tcp', '-noreset'], pass_fds=(w,), stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
os.close(w)
num = b''
while not num.endswith(b'\n'):
    c = os.read(r, 16)
    if not c:
        sys.exit(say('the X server did not start') or 1)
    num += c
os.environ['DISPLAY'] = ':' + num.decode().strip()
run('xprop', '-root', '-f', '_DESKPAD_AUTOSTARTED', '32c', '-set', '_DESKPAD_AUTOSTARTED', '1')

# ---------- one after another ----------
settings()
wm = desk()
expect('a red', 'at first')
for n in ['b green', 'e blue', 'a red', 'b green']:
    run('deskpadctl', 'next-picture')
    expect(n, 'the next one')
for _ in range(12):   # (asked again and again, while they're being read)
    run('deskpadctl', 'next-picture')
time.sleep(2)
if says() not in SHOWN or seen() != says():
    say(f'asked for many: Deskpad says {says()}, and it looks like {seen()}')

# ---------- logging in again: the one that was there ----------
was = says()
wm.terminate(), wm.wait()
wm = desk()
expect(was, 'after logging in again')
state = open(HOME + '/s/deskpad/slideshow').read().split(' ', 2)
wm.terminate(), wm.wait()
open(HOME + '/s/deskpad/slideshow', 'w').write(' '.join([str(int(state[0]) - 7200)] + state[1:]))   # (its time long up)
wm = desk()
expect(SHOWN[(SHOWN.index(was) + 1) % 3], 'after logging in later')

# ---------- by the clock, and not under a full-screen program ----------
settings(every=10)
run('deskpadctl', 'reload')
was = says()
time.sleep(1)
if says() != was:
    say('the settings read again: the picture changed')
if not until(lambda: says() != was, 14):
    say('every 10 seconds: the same picture after 14')
p = subprocess.Popen([PROGS + '/deskpad-media'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
if until(lambda: run('xdotool', 'search', '--onlyvisible', '--pid', p.pid)):
    time.sleep(1)
    win = run('xdotool', 'getactivewindow').strip()
    subprocess.run(['xprop', '-id', win, '-f', '_NET_WM_STATE', '32a'], capture_output=True)
    run('xdotool', 'windowstate', '--add', 'FULLSCREEN', win)
    time.sleep(1)
    if 'FULLSCREEN' in run('xprop', '-id', win, '_NET_WM_STATE'):
        was = says()
        time.sleep(13)
        if says() != was:
            say('the picture changed under a full-screen program')
p.kill(), p.wait()
if not until(lambda: says() != was, 14):
    say('the full-screen program gone: the same picture still')

# ---------- shuffled: each of them before any comes again ----------
settings(shuffle=True)
run('deskpadctl', 'reload'), time.sleep(1)
got = []
for _ in range(24):
    was = says()
    run('deskpadctl', 'next-picture')
    if not until(lambda: says() != was):
        say('shuffled: the same picture twice running')
        break
    got.append(says())
if set(got) != set(SHOWN):
    say('shuffled: only', ', '.join(sorted(set(got))))

# ---------- another picture set ----------
settings(on=False)
s = open(CONF + '/deskpad.conf').read().replace('color =', f'wallpaper = {PICS}/f left out.png\ncolor =')
open(CONF + '/deskpad.conf', 'w').write(s)
run('deskpadctl', 'reload')
expect('f left out', 'the slide show over')
run('deskpadctl', 'next-picture'), time.sleep(1)
expect('f left out', 'the slide show over, and the next asked for')

# ---------- Display Properties: a folder of pictures, and several from the file box ----------
os.remove(CONF + '/slideshow.list')
p = subprocess.Popen([PROGS + '/deskpad-control', 'display'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def window(name):
    until(lambda: name in run('xdotool', 'getactivewindow', 'getwindowname'), 10)
    time.sleep(0.6)
    return place()


def click(x, y, *more):
    run('xdotool', 'mousemove', x, y, *more, 'click', 1)
    time.sleep(0.5)


def kept():
    return [l.strip() for l in open(CONF + '/slideshow.list')]


x, y, w, h = window('Display Properties')
click(x + 264, y + 315)
x, y, w, h = window('Slide Show')
click(x + w - 56, y + 237), click(x + w - 56, y + 237)   # (all of them, as the last one chosen wasn't; then none...)
click(x + w - 56, y + 150)   # (...Add...: the file box)
bx, by, bw, bh = window('Add Pictures')
run('xdotool', 'type', PICS), time.sleep(0.3)
run('xdotool', 'key', 'Return'), time.sleep(1)
run('xdotool', 'keydown', 'ctrl')
click(bx + 234, by + 91), click(bx + 234, by + 107)
run('xdotool', 'keyup', 'ctrl')
click(bx + bw - 49, by + bh - 50)
x, y, w, h = window('Slide Show')
click(x + w - 128, y + h - 22)
x, y, w, h = window('Display Properties')
click(x + 194, y + h - 18)
if not os.path.exists(CONF + '/slideshow.list'):
    say('Display Properties: no list was saved')
else:
    ticked = [os.path.basename(l)[:-4] for l in kept() if l[0] != '#']
    if ticked != ['a red', 'b green']:
        say('Display Properties: the pictures chosen are', ticked)
    if sum(l[0] == '#' for l in kept()) < 8:
        say("Display Properties: Deskpad's pictures, their marks taken off, aren't kept as such")
if not until(lambda: says() in ('a red', 'b green') and seen() == says()):   # (the one that was on last, if it's among them)
    say(f'chosen in Display Properties: Deskpad says {says()}, and it looks like {seen()}')
end = time.time() + 5
while p.poll() is None and time.time() < end:
    time.sleep(0.1)
if p.poll() is None:
    p.kill()
wm.terminate(), wm.wait()
xs.terminate(), xs.wait()
if os.path.exists(DIR + '/opened'):
    say(open(DIR + '/opened').readline().strip())
