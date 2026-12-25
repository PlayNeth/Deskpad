#!/usr/bin/env python3
"""exptest.py PROGRAMS FOLDER XSERVER [PART...]: Explorer's windows and the desktop's icons, driven as they're used, on an X server
of its own: pictures put on the desktop and into its slide show. Prints problems only."""
import os, re, subprocess, sys, time

PROGS, DIR, XSERVER = sys.argv[1:4]
PARTS = sys.argv[4:] or ['pictures']
HOME = DIR + '/home'
CONF = HOME + '/c/deskpad'
DESK = HOME + '/Desktop'
FILES = DIR + '/files'
for d in [CONF, DESK, FILES]:
    os.makedirs(d)
os.environ.update(HOME=HOME, XDG_CONFIG_HOME=HOME + '/c', XDG_STATE_HOME=HOME + '/s', XDG_DATA_HOME=HOME + '/d', XDG_CACHE_HOME=HOME + '/k', LANG='C.UTF-8',
                  PATH=PROGS + ':' + os.environ['PATH'], DESKPAD_WALLPAPERDIR=PROGS + '/theme/wallpapers/deskpad')
for v in ['LC_ALL', 'LANGUAGE', 'LC_MESSAGES']:
    os.environ.pop(v, None)


def say(*a):
    print(*a, flush=True)


def run(*a, **k):
    return subprocess.run([str(x) for x in a], capture_output=True, text=True, errors='replace', **k).stdout


def until(what, secs=8):
    t = time.time() + secs
    while time.time() < t:
        if what():
            return True
        time.sleep(0.05)
    return False


def key(*keys):   # (each after the other's been taken)
    for k in keys:
        run('xdotool', 'key', k)
        time.sleep(0.12)


def typed(text):
    run('xdotool', 'type', '--delay', '15', text)
    time.sleep(0.2)


def click(x, y, button=1, hold=None):
    run('xdotool', 'mousemove', x, y)
    if hold:
        run('xdotool', 'keydown', hold)
    run('xdotool', 'click', button)
    if hold:
        run('xdotool', 'keyup', hold)
    time.sleep(0.25)


def active():
    return run('xdotool', 'getactivewindow', 'getwindowname').strip()


def place():   # (the active window's: x, y, w, h)
    g = dict(re.findall(r'(\w+)=(-?\d+)', run('xdotool', 'getactivewindow', 'getwindowgeometry', '--shell')))
    return tuple(int(g[k]) for k in ('X', 'Y', 'WIDTH', 'HEIGHT'))


def write(path, text=''):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'wb') as f:
        f.write(text if isinstance(text, bytes) else text.encode())
    return path


def names(folder):
    return sorted(os.listdir(folder))


class Explorer:
    """a window of its own, on a folder, or with files of one selected (the first one the focused)"""
    def __init__(self, *paths):
        self.log = open(DIR + '/explorer.log', 'ab')
        self.p = subprocess.Popen([PROGS + '/deskpad-explorer', *paths], stdout=self.log, stderr=self.log)
        folder = paths[0] if os.path.isdir(paths[0]) else os.path.dirname(paths[0])
        self.name = os.path.basename(folder)
        self.front()

    def front(self):
        if not until(lambda: active() == self.name, 15):
            say(f'{self.name}: its window did not come up ("{active()}" is there)')
        time.sleep(0.5)

    def close(self):
        if self.p.poll() is None:
            self.p.terminate()
        self.p.wait()
        time.sleep(0.2)


def conf():
    out, part = {}, ''
    for l in open(CONF + '/deskpad.conf'):
        l = l.strip()
        if l.startswith('['):
            part = l.strip('[]')
        elif '=' in l:
            k, v = l.split('=', 1)
            out[part + '.' + k.strip()] = v.strip()
    return out


def settings(**more):
    s = {'desktop': 'color = #3a6ea5\nshow_documents = false\nshow_computer = false\nshow_trash = false\n'}
    for k, v in more.items():
        s[k] = s.get(k, '') + v + '\n'
    write(CONF + '/deskpad.conf', ''.join(f'[{k}]\n{v}\n' for k, v in s.items()))


def icon(i):   # (where the i-th on the desktop is, as they're first laid out)
    return 40, 22 + 74 * i


def shown():   # (which picture Deskpad says is there)
    m = re.search(r'= "(.*)"', run('xprop', '-root', '-notype', '_DESKPAD_WALLPAPER'))
    return os.path.basename(m[1]) if m else None


r, w = os.pipe()
xs = subprocess.Popen([XSERVER, '-displayfd', str(w), '-screen', '0', '1024x768x24', '-nolisten', 'tcp'], pass_fds=(w,), stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
os.close(w)
num = b''
while not num.endswith(b'\n'):
    c = os.read(r, 16)
    if not c:
        sys.exit(say('the X server did not start') or 1)
    num += c
os.environ['DISPLAY'] = ':' + num.decode().strip()
run('xprop', '-root', '-f', '_DESKPAD_AUTOSTARTED', '32c', '-set', '_DESKPAD_AUTOSTARTED', '1')
settings()
wm = subprocess.Popen([PROGS + '/deskpad'], stdout=subprocess.DEVNULL, stderr=open(DIR + '/wm.log', 'wb'))
time.sleep(3)


# ---------- pictures: on the desktop, and in its slide show ----------
def pictures():
    from PIL import Image
    P = FILES + '/pictures'
    os.makedirs(P)
    for n, c in {'a': 'red', 'b': 'green', 'c': 'blue'}.items():
        Image.new('RGB', (300, 200), c).save(f'{P}/{n}.png')
    write(P + '/notes.txt', 'no picture')
    listed = lambda: open(CONF + '/slideshow.list').read().split('\n')[:-1] if os.path.exists(CONF + '/slideshow.list') else None

    def menu(files, downs, what):   # (the item so far down their menu chosen)
        e = Explorer(*[f'{P}/{f}' for f in files])
        key('Menu', *['Down'] * downs, 'Return')
        time.sleep(0.8)
        if active() != e.name:
            say(f'{what}: "{active()}" came up')
            key('Escape')
        e.close()

    settings(desktop='wallpaper = /nowhere.png\nfit = tile', slideshow='on = true\nevery = 600')
    run('deskpadctl', 'reload')
    menu(['b.png'], 3, 'Set as Desktop Background')
    c = conf()
    if (c.get('desktop.wallpaper'), c.get('desktop.fit'), c.get('slideshow.on'), c.get('slideshow.every')) != (P + '/b.png', 'fill', 'false', '600'):
        say('Set as Desktop Background: the settings are', c)
    if not until(lambda: shown() == 'b.png'):
        say('Set as Desktop Background:', shown(), 'is on the desktop')
    settings(desktop='fit = center')
    menu(['c.png'], 3, 'Set as Desktop Background, centered')
    if conf().get('desktop.fit') != 'center':
        say('Set as Desktop Background: laid out as', conf().get('desktop.fit'), 'and not as it was')
    # (the first: only listed; another: the show begins)
    menu(['a.png'], 4, 'Add to Slide Show')
    if listed() != [P + '/a.png'] or conf().get('slideshow.on') == 'true':
        say('one picture added: the list is', listed(), 'and the show', conf().get('slideshow.on'))
    menu(['b.png', 'c.png'], 3, 'Add to Slide Show, two')
    if listed() != [f'{P}/{n}.png' for n in 'abc'] or conf().get('slideshow.on') != 'true':
        say('two more added: the list is', listed(), 'and the show', conf().get('slideshow.on'))
    if not until(lambda: shown() in ('a.png', 'b.png')):
        say('two more added:', shown(), 'is on the desktop')
    # (one listed but not shown is shown then; and one that's no picture among them: nothing of the kind is offered)
    write(CONF + '/slideshow.list', f'{P}/a.png\n#{P}/c.png\n')
    menu(['c.png'], 4, 'Add to Slide Show, again')
    if listed() != [P + '/a.png', P + '/c.png']:
        say('one that was listed and not shown, added: the list is', listed())
    before = conf(), listed()
    e = Explorer(P + '/a.png', P + '/notes.txt')
    key('Menu', *['Down'] * 3)   # (Add to Archive... it is)
    key('Escape'), time.sleep(0.2)
    e.close()
    if (conf(), listed()) != before:
        say('a picture and a text: something was changed')
    # (and on the desktop)
    Image.new('RGB', (300, 200), 'yellow').save(DESK + '/desk.png')
    time.sleep(1)
    click(*icon(0), button=3)
    key('Down', 'Down', 'Down', 'Return')
    if not until(lambda: conf().get('desktop.wallpaper') == DESK + '/desk.png' and shown() == 'desk.png'):
        say('from the desktop: the picture is', conf().get('desktop.wallpaper'), 'and', shown(), 'is there')
    if conf().get('slideshow.on') != 'false':
        say('from the desktop: the slide show is still on')
    click(*icon(0), button=3)
    key('Down', 'Down', 'Down', 'Down', 'Return')
    if not until(lambda: listed()[-1] == DESK + '/desk.png' and conf().get('slideshow.on') == 'true'):
        say('added from the desktop: the list is', listed(), 'and the show', conf().get('slideshow.on'))
    os.remove(DESK + '/desk.png')
    settings()
    run('deskpadctl', 'reload')
    time.sleep(0.8)


for part in PARTS:
    globals()[part]()
if wm.poll() is not None:
    say('the desktop did not stay up')
else:
    wm.terminate(), wm.wait()
xs.terminate(), xs.wait()
for f in ['explorer.log', 'wm.log']:
    for l in open(DIR + '/' + f, errors='replace') if os.path.exists(DIR + '/' + f) else []:
        if 'ERROR: AddressSanitizer' in l or 'runtime error' in l:
            say(f + ':', l.strip())
