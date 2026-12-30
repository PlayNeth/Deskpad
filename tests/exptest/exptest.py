#!/usr/bin/env python3
"""exptest.py PROGRAMS FOLDER XSERVER [PART...]: Explorer's windows and the desktop's icons, driven as they're used, on an X server
of its own: pictures put on the desktop and into its slide show; several files renamed at once; a file's checksums
in its Properties; tabs that were closed, back; the Preview Pane; the boxes about files of long names. Prints problems only."""
import os, re, subprocess, sys, time
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'harness'))
sys.dont_write_bytecode = True   # (nothing left in the source)
from place import place

PROGS, DIR, XSERVER = sys.argv[1:4]
PARTS = sys.argv[4:] or ['pictures', 'rename', 'checksums', 'tabs', 'preview', 'longnames']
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


def spots():   # (the desktop's icons: each one's place)
    return {l.split(' ', 2)[2].strip(): tuple(map(int, l.split()[:2])) for l in open(CONF + '/desktop-icons')}


def icon(name):   # (where to click on it)
    until(lambda: os.path.exists(CONF + '/desktop-icons') and name in spots(), 4)
    x, y = spots()[name]
    return x + 38, y + 18


def desk_menu():   # (the desktop's own menu: how tall it is)
    click(900, 640, button=3)
    time.sleep(0.4)
    m = re.search(r'\n +0x\w+ .*?(\d+)x(\d+)\+', run('xwininfo', '-root', '-children'))   # (over all else)
    key('Escape')
    return int(m[2])


def shown():   # (which picture Deskpad says is there)
    m = re.search(r'= "(.*)"', run('xprop', '-root', '-notype', '_DESKPAD_WALLPAPER'))
    return os.path.basename(m[1]) if m else None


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
    click(*icon('desk.png'), button=3)
    key('Down', 'Down', 'Down', 'Return')
    if not until(lambda: conf().get('desktop.wallpaper') == DESK + '/desk.png' and shown() == 'desk.png'):
        say('from the desktop: the picture is', conf().get('desktop.wallpaper'), 'and', shown(), 'is there')
    if conf().get('slideshow.on') != 'false':
        say('from the desktop: the slide show is still on')
    click(*icon('desk.png'), button=3)
    key('Down', 'Down', 'Down', 'Down', 'Return')
    if not until(lambda: listed()[-1] == DESK + '/desk.png' and conf().get('slideshow.on') == 'true'):
        say('added from the desktop: the list is', listed(), 'and the show', conf().get('slideshow.on'))
    os.remove(DESK + '/desk.png')
    settings()
    run('deskpadctl', 'reload')
    time.sleep(0.8)


# ---------- several renamed at once ----------
def rename():
    P = FILES + '/several'
    old = {'a.jpg': 'A', 'b.png': 'B', 'c.tar.gz': 'C', 'd.txt': 'D', 'Trip (2).txt': 'taken', 'z.jpg': 'Z'}
    for n, t in old.items():
        write(f'{P}/{n}', t)

    def there(what, want, folder=P):
        now = lambda: {n: open(f'{folder}/{n}').read() for n in names(folder)}
        if not until(lambda: now() == want, 4):
            say(f'{what}: there are {now()}, not {want}')

    e = Explorer(*[f'{P}/{n}' for n in ['b.png', 'a.jpg', 'c.tar.gz', 'd.txt']])
    key('F2'), typed('Trip'), key('Return')   # (over b.png: its extension isn't selected, so it stays)
    new = {'Trip.png': 'B', 'Trip (1).jpg': 'A', 'Trip (2).tar.gz': 'C', 'Trip (3).txt': 'D', 'Trip (2).txt': 'taken', 'z.jpg': 'Z'}
    there('four renamed', new)
    # (still selected, the same one focused: typed over again, they take each other's names; Escape leaves them)
    key('F2'), typed('No'), key('Escape')
    there('given up', new)
    key('F2'), key('Return')
    there('the name left as it was', new)
    key('F2'), key('ctrl+a'), typed('Trip (1).jpg'), key('Return')
    there('names among themselves', {'Trip (1).jpg': 'B', 'Trip (1) (1).jpg': 'A', 'Trip (1) (2).tar.gz': 'C', 'Trip (1) (3).txt': 'D', 'Trip (2).txt': 'taken', 'z.jpg': 'Z'})
    key('ctrl+z')
    there('undone', new)
    key('ctrl+z')
    there('undone again', old)
    # (a name that can't be, said once and nothing done; Rename from the menu, second from its end)
    key('Home', 'ctrl+a'), key('Menu', 'Up', 'Up', 'Return'), typed('a/b'), key('Return')
    if not until(lambda: active() == 'Rename', 3):
        say('a name with a / in it: nothing was said')
    key('Return')
    until(lambda: active() == e.name, 3)
    there('a name with a / in it', old)
    # (one gone meanwhile: the others are renamed, it's said once, and it can be undone)
    key('ctrl+a'), key('F2'), typed('Y')
    os.remove(P + '/d.txt')
    key('Return')
    if not until(lambda: active() == 'Rename', 3):
        say('one was gone, and nothing was said')
    key('Return')
    if not until(lambda: active() == e.name, 3):
        say(f'one was gone: after what was said, "{active()}"')
    if len([n for n in names(P) if n.startswith('Y')]) != 5:
        say('one was gone: there are', names(P))
    key('ctrl+z')
    del old['d.txt']
    there('one was gone, and undone', old)
    e.close()
    # (found by a search, in two folders: each in its own)
    S = FILES + '/found'
    for f, n in ('x', 'one.log'), ('y', 'two.log'), ('y', 'New (1).txt'):
        write(f'{S}/{f}/{n}', n)
    e = Explorer(S)
    key('ctrl+f'), typed('log'), key('Return'), time.sleep(1.2)
    run('xdotool', 'mousemove', *(a + b for a, b in zip(place(), (254, 183))))
    run('xdotool', 'click', 1), time.sleep(0.2)
    key('ctrl+a', 'F2'), typed('New'), key('Return'), time.sleep(0.5)
    got = {(f, n): open(f'{S}/{f}/{n}').read() for f in 'xy' for n in names(f'{S}/{f}')}
    if sorted(n for _, n in got) != ['New (1).log', 'New (1).txt', 'New.log'] or any(f == 'x' and t != 'one.log' for (f, _), t in got.items()):
        say('found in two folders: there are', got)
    e.close()

    # the desktop's: in the order they're seen, their places kept
    for n in ['p.txt', 'q.jpg', 'r.txt', 's.desktop']:
        write(f'{DESK}/{n}', n if n[0] != 's' else '[Desktop Entry]\nType=Application\nName=Shortcut\nExec=true\n')
    time.sleep(1.2)
    menu = desk_menu()
    click(*icon('p.txt')), click(*icon('r.txt'), hold='ctrl'), click(*icon('q.jpg'), hold='ctrl')   # (q.jpg the focused)
    was = spots()
    a, b = sorted(['p.txt', 'r.txt'], key=was.get)
    key('F2'), typed('Trip'), key('Return')
    link = open(DESK + '/s.desktop').read()
    there('on the desktop', {'Trip.jpg': 'q.jpg', 'Trip (1).txt': a, 'Trip (2).txt': b, 's.desktop': link}, DESK)
    time.sleep(0.6)
    now = spots()
    if [now.get(n) for n in ['Trip (1).txt', 'Trip.jpg', 'Trip (2).txt']] != [was[n] for n in [a, 'q.jpg', b]]:
        say('on the desktop: their places were', was, 'and are', now)
    if desk_menu() != menu:
        say('the desktop\'s menu is', desk_menu(), 'high once there is something to undo, and was', menu)
    # (a shortcut among them: not renamed so)
    click(*icon('Trip.jpg')), click(*icon('Trip (1).txt'), hold='ctrl'), click(*icon('Trip (2).txt'), hold='ctrl')
    click(*icon('s.desktop'), hold='ctrl')
    key('F2'), typed('x'), key('Escape')   # (no box: a letter goes to the icons)
    there('a shortcut among them', {'Trip.jpg': 'q.jpg', 'Trip (1).txt': a, 'Trip (2).txt': b, 's.desktop': link}, DESK)
    key('ctrl+z')
    there('undone on the desktop', {'p.txt': 'p.txt', 'q.jpg': 'q.jpg', 'r.txt': 'r.txt', 's.desktop': link}, DESK)
    time.sleep(0.6)
    if spots() != was:
        say('undone on the desktop: their places were', was, 'and are', spots())
    for n in names(DESK):
        os.remove(f'{DESK}/{n}')
    time.sleep(0.5)


# ---------- a file's checksums, in its Properties ----------
def checksums():
    import hashlib, signal
    from PIL import ImageGrab
    P = FILES + '/sums'
    data = b'a file, whole\n' * 5000
    small = write(P + '/small.bin', data)
    want = {n: hashlib.new(n, data).hexdigest() for n in ('md5', 'sha1', 'sha256')}
    children = lambda p: run('pgrep', '-P', p.pid).split()
    clip = lambda: run('xclip', '-o', '-selection', 'clipboard', timeout=5)

    def props(path, tab=1):
        p = subprocess.Popen([PROGS + '/deskpad-explorer', '--properties', path], stdout=log, stderr=log)
        if not until(lambda: active() == os.path.basename(path) + ' Properties', 15):
            say(f'{path}: its Properties did not come up ("{active()}" is there)')
        time.sleep(0.4)
        return p

    def end(p):
        key('Escape')
        if not until(lambda: p.poll() is not None, 5):
            say('Properties did not close')
            p.kill()
        p.wait()

    def look():   # (the mark beside what's said: green, red, or none)
        x, y, w, h = place()
        im = ImageGrab.grab(bbox=(x + 10, y + 275, x + 30, y + 299), xdisplay=os.environ['DISPLAY']).convert('RGB')
        px = [im.getpixel((i, j)) for i in range(im.width) for j in range(im.height)]
        return 'green' if (0, 128, 0) in px else 'red' if sum(r > 170 and g < 90 and b < 90 for r, g, b in px) > 20 else 'yellow' if sum(r > 200 and g > 170 and b < 110 for r, g, b in px) > 10 else None

    log = open(DIR + '/explorer.log', 'ab')
    p = props(small)
    if children(p):
        say('the checksums are worked out before their page is shown')
    key('ctrl+Tab'), time.sleep(0.8)
    x, y, w, h = place()
    for n, at in ('md5', 64), ('sha1', 109), ('sha256', 159):
        click(x + 104, y + at)
        key('ctrl+a', 'BackSpace', 'x', 'ctrl+x', 'ctrl+a', 'ctrl+c')   # (it's only read: none of these changes it)
        time.sleep(0.2)
        if clip() != want[n]:
            say(f'{n}: "{clip()}" was copied, not "{want[n]}"')
    for text, mark in ((want['sha256'], 'green'), ('SHA256: ' + want['sha256'].upper(), 'green'), (' ' + want['md5'] + '  small.bin', 'green'),
                       (want['sha1'][:-1] + ('0' if want['sha1'][-1] != '0' else '1'), 'red'), ('abc', 'yellow'), ('  ', None), (want['sha1'], 'green')):
        subprocess.run(['xclip', '-i', '-selection', 'clipboard'], input=text, text=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        click(x + 104, y + 262)
        key('ctrl+a', 'ctrl+v'), time.sleep(0.3)
        if look() != mark:
            say(f'"{text}" pasted: its mark is {look()}, not {mark}')
    end(p)

    # (a big one: said to be waiting, then compared; and closed half way: nothing goes on)
    big = P + '/big.bin'
    with open(big, 'wb') as f:
        f.truncate(3 << 30)
    p = props(big)
    key('ctrl+Tab')
    if not until(lambda: children(p), 4):
        say('a big file: nobody is reading it')
    kids = children(p)
    x, y, w, h = place()
    for k in kids:
        os.kill(int(k), signal.SIGSTOP)
    subprocess.run(['xclip', '-i', '-selection', 'clipboard'], input=want['md5'], text=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    click(x + 104, y + 262)
    key('ctrl+v'), time.sleep(0.3)
    if look():
        say('a big file, not read yet: a mark is there already,', look())
    for k in kids:
        os.kill(int(k), signal.SIGCONT)
    end(p)
    if not until(lambda: not any(os.path.exists('/proc/' + k) for k in kids), 3):
        say('closed half way: it is still being read')
    os.remove(big)
    # (several, or a folder: no such page. Ctrl+Tab goes nowhere, and nothing's started)
    p = props(P)
    key('ctrl+Tab'), time.sleep(0.4)
    if look():
        say('a folder has checksums')
    end(p)
    log.close()


# ---------- tabs that were closed, opened again ----------
def tabs():
    T = FILES + '/tabs'
    for n in ['home', 'inner', *(f't{i:02}' for i in range(14))]:
        os.makedirs(f'{T}/{n}')
    write(T + '/home/one.txt'), write(T + '/home/two.txt')
    os.makedirs(T + '/home/deeper')

    def at(name, what):
        if not until(lambda: active() == name, 3):
            say(f'{what}: "{active()}" is shown, not {name}')

    def go(path):   # (by the address)
        key('alt+d', 'ctrl+a'), typed(path), key('Return')
        at(os.path.basename(path), 'gone to')

    def order(what, want):   # (round all of them, from the one that's shown)
        got = [active()]
        for _ in range(20):
            key('ctrl+Tab')
            if active() == got[0]:
                break
            got.append(active())
        if got != want:
            say(f'{what}: the tabs are {got}, not {want}')

    e = Explorer(T + '/home')
    key('ctrl+shift+t')
    order('none was closed yet', ['home'])
    go(T + '/home/deeper')   # (some history)
    for n in 't00', 't01', 't02':
        key('ctrl+t'), go(f'{T}/{n}')
    order('four tabs', ['t02', 'deeper', 't00', 't01'])
    key('ctrl+Tab')
    key('ctrl+w'), at('t00', 'the first closed')
    key('ctrl+Tab', 'ctrl+w'), at('t02', 'the third closed')
    order('two closed', ['t02', 't00'])
    key('ctrl+shift+t'), at('t01', 'one back')
    key('ctrl+shift+t'), at('deeper', 'the other back')
    order('both back, in their places', ['deeper', 't00', 't01', 't02'])
    key('alt+Left'), at('home', 'its history with it')
    key('alt+Right'), at('deeper', 'and forward')
    # (one behind the shown one, closed with the middle button; back from the menu, the last there: up from none)
    x, y, w, h = place()
    bar = y + 103
    click(x + 254, bar, 2), at('deeper', 'one behind closed')
    order('one behind closed', ['deeper', 't01', 't02'])
    click(x + 64, bar, 3), key('Up', 'Return')
    at('t00', 'Reopen Closed Tab'), order('Reopen Closed Tab', ['t00', 't01', 't02', 'deeper'])
    # (none left: the last that can be chosen is Close Tab, for the one that was clicked)
    click(x + 64, bar, 3), key('Up', 'Return'), time.sleep(0.2)
    order('Close Tab, in the menu of one behind', ['t00', 't01', 't02'])
    key('ctrl+shift+t'), at('deeper', 'back again')
    # (its folder gone: said, and the one before it comes the next time)
    key('ctrl+w'), at('t00', 'closed')
    key('ctrl+w'), at('t01', 'closed too')
    os.rmdir(T + '/t00')
    key('ctrl+shift+t'), at('Explorer', 'its folder gone')
    key('Return'), at('t01', 'said')
    key('ctrl+shift+t'), at('deeper', 'the one before it')
    order('the one before it', ['deeper', 't01', 't02'])
    # (more than are kept: ten come back, the last ones)
    for i in range(3, 14):
        key('ctrl+t'), go(f'{T}/t{i:02}'), key('ctrl+w')
    for i in range(13, 3, -1):
        key('ctrl+shift+t'), at(f't{i:02}', 'many closed')
    key('ctrl+shift+t'), at('t04', 'no more are kept')
    if e.p.poll() is not None:
        say('tabs: Explorer ended with', e.p.returncode)
    e.close()


# ---------- the Preview Pane ----------
def preview():
    import ctypes, wave, zipfile
    from PIL import Image, ImageGrab
    P, MANY = FILES + '/preview', FILES + '/many'
    os.makedirs(P), os.makedirs(MANY)
    RED, GREEN, BLUE = (255, 0, 0), (0, 128, 0), (0, 0, 255)
    Image.new('RGB', (1600, 1000), RED).save(P + '/big.png')
    Image.new('RGB', (40, 30), GREEN).save(P + '/small.png')
    f = [Image.new('RGB', (300, 200), c) for c in (BLUE, RED, GREEN)]
    f[0].save(P + '/moves.gif', save_all=True, append_images=f[1:], duration=50)
    write(P + '/broken.png', open(P + '/big.png', 'rb').read()[:200])
    os.mkfifo(P + '/pipe.txt')
    write(P + '/text.txt', 'word ' * 4000)
    write(P + '/wide.txt', b'\xff\xfe' + ('\u2588' * 3000).encode('utf-16-le'))   # (UTF-16: solid blocks)
    write(P + '/data.bin', bytes(range(256)) * 40)
    Image.new('RGB', (200, 300), GREEN).save(P + '/page.pdf')
    Image.new('RGB', (100, 60), BLUE).save(DIR + '/inside.png')
    with zipfile.ZipFile(P + '/letter.odt', 'w') as z:
        z.writestr('mimetype', 'application/vnd.oasis.opendocument.text'), z.write(DIR + '/inside.png', 'Thumbnails/thumbnail.png')
    with wave.open(P + '/sound.wav', 'wb') as w:
        w.setparams((1, 2, 8000, 0, 'NONE', '')), w.writeframes(bytes(16000 * 60))
    im = Image.new('RGB', (64, 64), RED)
    for i in range(1500):
        im.save(f'{MANY}/{i:04}.png')
    Image.new('RGB', (64, 64), BLUE).save(MANY + '/last.png')
    made = lambda: sum(len(fs) for d, _, fs in os.walk(HOME + '/k/thumbnails'))
    setting = lambda k: (re.findall(rf'^{k} = (.*)$', open(CONF + '/explorer.conf').read(), re.M) or [None])[0] if os.path.exists(CONF + '/explorer.conf') else None

    def seen(left=None):   # (the pane's colors, but its edge: how many pixels of each. It's 220 wide, and ends above the details pane)
        x, y, w, h = place()
        im = ImageGrab.grab(bbox=(x + w - 214 if left is None else x + left, y + 96, x + w - 6, y + h - 90), xdisplay=os.environ['DISPLAY']).convert('RGB')
        return {c: n for n, c in im.getcolors(1 << 24)}

    def shows(what, name, test, secs=8):
        if name:
            pick(name)
        if not until(lambda: test(seen()), secs):
            say(f'preview, {what}: the pane has {sorted(seen().items(), key=lambda c: -c[1])[:4]}')

    def pick(name):   # (by its name typed; not one that begins as the one that's chosen does)
        time.sleep(1.1)
        typed(name[:4])

    def size(w, h):
        run('xdotool', 'windowsize', '--sync', run('xdotool', 'getactivewindow').strip(), w, h), time.sleep(0.5)

    e = Explorer(P)
    size(800, 560)
    pick('big.png')
    time.sleep(1)
    if seen().get(RED):
        say('preview: it is there before it was asked for')
    key('alt+p')
    shows('a big picture', None, lambda c: 24000 < c.get(RED, 0) < 26500)   # (200 x 125)
    if (setting('preview'), setting('preview_width')) != ('true', '220'):
        say('preview: the settings are', setting('preview'), setting('preview_width'))
    shows('a small picture, as big as it is', 'small.png', lambda c: c.get(GREEN) == 1200)
    shows('one that moves, still', 'moves.gif', lambda c: c.get(BLUE, 0) > 24000 and not c.get(RED))
    time.sleep(0.3)
    if not seen().get(BLUE):
        say('preview: one that moves, moves')
    grey = lambda c: sum(n for (r, g, b), n in c.items() if max(r, g, b) < 100)
    shows('a text', 'text.txt', lambda c: 3000 < grey(c) and not c.get(BLUE))
    n = made()
    shows('a text in UTF-16', 'wide.txt', lambda c: grey(c) > 40000)
    # (the same file, changed: read again)
    write(P + '/wide.txt', 'x\n')
    shows('a text that was changed', None, lambda c: grey(c) < 100)
    icon = lambda c: 20 < grey(c) < 3000 and c.get((255, 255, 255), 0) > 60000
    shows('no text', 'data.bin', icon)
    if made() != n:
        say('preview: texts are in the cache of thumbnails')
    shows('a broken picture', 'broken.png', icon)
    shows('a pipe', 'pipe.txt', icon)
    shows('an office document', 'letter.odt', lambda c: c.get(BLUE, 0) > 5000)
    try:
        ctypes.CDLL('libpoppler-glib.so.8')
        shows('a PDF', 'page.pdf', lambda c: sum(n for (r, g, b), n in c.items() if r < 9 and abs(g - 128) < 9 and b < 9) > 20000)
    except OSError:
        pass
    # (a sound: played by a process of its own, ended with a click, and with another file chosen)
    player = lambda: [p for p in run('pgrep', '-P', e.p.pid).split() if '--play' in open(f'/proc/{p}/cmdline').read()]
    pick('sound.wav'), time.sleep(1.5)
    x, y, w, h = place()
    for how in 'clicked', 'left':
        click(x + w - 110, y + h - 100)
        if not until(player, 4):
            say('preview: Play plays nothing')
        if how == 'clicked':
            click(x + w - 110, y + h - 100)
        else:
            key('Up')   # (the keys are still the list's)
        if not until(lambda: not player(), 4):
            say(f'preview: a sound that is {how} plays on')
    # (its edge dragged: as wide as that from then on, but not less than there's sense in)
    def drag(by):
        run('xdotool', 'mousemove', x + w - setw0 - 2, y + 200, 'mousedown', 1)
        for i in range(1, 9):
            run('xdotool', 'mousemove', x + w - setw0 - 2 + by * i // 8, y + 200)
        run('xdotool', 'mouseup', 1), time.sleep(0.4)
    setw = lambda: int(setting('preview_width'))
    for by, want in (-60, 280), (500, 120), (-100, 220):
        setw0 = setw()
        drag(by)
        if abs(setw() - want) > 2:
            say(f'preview: its edge dragged by {by}: {setw()} wide, not {want}')
    # (too narrow for it: not there, and back when there's room; in a tab, and in each view)
    pick('big.png')
    size(500, 560), size(310, 560)
    if seen(120).get(RED):
        say('preview: it is there in a window that is too narrow')
    size(800, 560)
    shows('the window wide again', None, lambda c: c.get(RED, 0) > 20000)
    key('ctrl+t')
    shows('in another tab', None, lambda c: not c.get(RED))
    shows('in another tab, a file', 'small.png', lambda c: c.get(GREEN) == 1200)
    key('ctrl+Tab')
    shows('the first tab again', None, lambda c: c.get(RED, 0) > 20000)
    key('ctrl+a')
    shows('all of them', None, lambda c: not c.get(RED) and grey(c) > 20)
    if e.p.poll() is not None:
        say('preview: Explorer ended with', e.p.returncode)
    e.close()
    # (an arrow held through many of them: what's passed by isn't read, and the last one is shown)
    e = Explorer(MANY)
    size(800, 560)
    key('Home'), time.sleep(1)
    n = made()
    run('xdotool', 'key', '--delay', '4', '--repeat', '600', 'Down')
    if not until(lambda: seen().get(RED, 0) == 64 * 64, 8):
        say('preview: after an arrow was held, the pane has', sorted(seen().items(), key=lambda c: -c[1])[:3])
    if made() - n > 60:
        say(f'preview: {made() - n} thumbnails were made of what was only passed by')
    key('End')
    shows('the last of many', None, lambda c: c.get(BLUE) == 64 * 64)
    key('alt+p')
    if setting('preview') != 'false':
        say('preview: put away, and it is remembered as', setting('preview'))
    e.close()


# ---------- a name as long as they get, in the copying box and in the one that asks: on its own lines ----------
def longnames():
    A, B = FILES + '/' + 'a long name of a folder, ' * 6, FILES + '/' + 'another long name of a folder ' * 6
    name = 'ror2-base-bossdamagebonus_assets_all_' + '453ca9c85f65ddd29987ef30d069258e' * 6 + '.bundle'
    write(f'{A}/{name}', bytes(60 << 20)), write(f'{A}/{name}s/x'), os.makedirs(f'{B}/{name}s')
    log = DIR + '/names.log'
    os.environ.update(DESKPAD_UI_CHECK='1', SLOW_COPY='1', LD_PRELOAD=DIR + '/slow.so')   # (the toolkit says what doesn't fit)
    p = [subprocess.Popen([PROGS + '/deskpad-explorer', d], stdout=subprocess.DEVNULL, stderr=open(log, 'a')) for d in (A, B)]
    for k in 'DESKPAD_UI_CHECK', 'SLOW_COPY', 'LD_PRELOAD':
        os.environ.pop(k)
    there = lambda title: run('xdotool', 'search', '--onlyvisible', '--name', title).split()
    until(lambda: there('^another long') and there('^a long'), 15), time.sleep(0.5)

    def to(title, *keys):
        run('xdotool', 'windowactivate', '--sync', there(title)[0]), time.sleep(0.4)
        key(*keys)
    for what, title in ('File', '^Copying'), ('File', 'File Replace$'), ('Folder', 'Folder Replace$'):
        to('^a long', 'End' if what == 'File' else 'Home', 'ctrl+c')   # (folders come first)
        to('^another long', 'ctrl+v')
        if not until(lambda: there(title), 6):
            say('long names: there is no window', title)
        time.sleep(1.2)
        if 'Copy' in title:
            until(lambda: not there(title), 8)
        else:
            key('Escape')
    for q in p:
        q.terminate(), q.wait()
    for l in open(log, errors='replace'):
        if 'label' in l or 'on top' in l or 'Sanitizer' in l:
            say('long names:', l.strip()[:160])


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
