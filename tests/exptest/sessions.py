#!/usr/bin/env python3
"""sessions.py PROGRAMS FOLDER XSERVER: the folder windows that are open as the session ends, opened again in the next one (Folder
Options > View): turned on there; then one session after another, each on an X server of its own, that ends by logging off, or
is cut short. Prints problems only."""
import os, re, signal, stat, subprocess, sys, time

PROGS, DIR, XSERVER = sys.argv[1:4]
HOME, FILES = DIR + '/shome', DIR + '/sfiles'
CONF, LIST = HOME + '/c/deskpad', HOME + '/s/deskpad/folders'
for d in CONF, FILES:
    os.makedirs(d)
os.environ.update(HOME=HOME, XDG_CONFIG_HOME=HOME + '/c', XDG_CONFIG_DIRS=DIR + '/none',   # (none of the machine's own that start with a session)
                  XDG_STATE_HOME=HOME + '/s', XDG_DATA_HOME=HOME + '/d', XDG_CACHE_HOME=HOME + '/k', LANG='C.UTF-8',
                  PATH=PROGS + ':' + os.environ['PATH'], DESKPAD_WALLPAPERDIR=PROGS + '/theme/wallpapers/deskpad')
for v in ['LC_ALL', 'LANGUAGE', 'LC_MESSAGES']:
    os.environ.pop(v, None)
open(CONF + '/deskpad.conf', 'w').write('[desktops]\ncount = 3\n\n[desktop]\nicons = false\n')


def say(*a):
    print('sessions:', *a, flush=True)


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


def folder(name):
    os.makedirs(f'{FILES}/{name}', exist_ok=True)
    return f'{FILES}/{name}'


class Session:
    def __init__(self, **env):
        r, w = os.pipe()
        self.x = subprocess.Popen([XSERVER, '-displayfd', str(w), '-screen', '0', '1280x900x24', '-nolisten', 'tcp', '-noreset'], pass_fds=(w,), stdout=subprocess.DEVNULL,
                                  stderr=subprocess.DEVNULL)
        os.close(w)
        num = b''
        while not num.endswith(b'\n'):
            c = os.read(r, 16)
            if not c:
                sys.exit(say('the X server did not start') or 1)
            num += c
        os.close(r)
        os.environ['DISPLAY'] = ':' + num.decode().strip()
        self.env = {**os.environ, 'DESKPAD_SESSION_SOUND': '1', **env}
        self.start()

    def start(self):
        t = time.time()
        self.wm = subprocess.Popen([PROGS + '/deskpad'], stdout=subprocess.DEVNULL, stderr=open(DIR + '/sessions.log', 'ab'), env=self.env, start_new_session=True)
        if not until(lambda: '_NET_SUPPORTING_WM_CHECK(WINDOW)' in run('xprop', '-root', '_NET_SUPPORTING_WM_CHECK'), 10):
            say('the desktop did not come up')
        until(lambda: '_NET_WORKAREA(' in run('xprop', '-root', '_NET_WORKAREA'))
        time.sleep(1)
        return time.time() - t

    def log_off(self):
        run('deskpadctl', 'end-session logoff')
        if until(lambda: self.wm.poll() is not None, 12) is None:
            say('logging off: the session went on')
            self.wm.kill(), self.wm.wait()
        self.x.terminate(), self.x.wait()
        time.sleep(0.3)

    def cut(self):   # (all of it at once: the X server's gone)
        self.x.kill(), self.x.wait()
        until(lambda: self.wm.poll() is not None, 5) is None and (say('the X server gone, the desktop went on') or self.wm.kill())
        self.wm.wait()
        time.sleep(0.3)


def windows():   # {its folders, the shown one marked: where it is, on which desktop, and how}
    out = {}
    m = re.search(r'# (.*)', run('xprop', '-root', '_NET_CLIENT_LIST'))
    for w in m[1].split(', ') if m else []:
        p = run('xprop', '-id', w, '-notype', '-f', '_DESKPAD_FOLDERS', '8x', '_DESKPAD_FOLDERS', '_NET_WM_DESKTOP', 'WM_STATE', '_NET_WM_STATE')
        got = re.search(r'_DESKPAD_FOLDERS = (.*)', p)
        if not got:
            t = run('xdotool', 'getwindowname', w).strip()
            out[f'window "{t}"'] = (w,)
            continue
        parts = bytes(int(v, 16) for v in got[1].split(', ')).split(b'\0')
        shown, tabs = int(parts[0]), [os.fsdecode(t) for t in parts[2::2]]
        g = [int(v) for v in re.findall(r'(?:Absolute upper-left [XY]|Width|Height): +(-?\d+)', run('xwininfo', '-id', w))]
        name = ' '.join(('*' if i + 1 == shown else '') + t.replace(FILES + '/', '') for i, t in enumerate(tabs))
        state = ('minimized' if 'Iconic' in p else '') + ('maximized' if 'MAXIMIZED' in p else '')
        out[name] = (w, tuple(g), int(re.search(r'_NET_WM_DESKTOP = (\d+)', p)[1]), state)
    return out


def there(names, secs=12):
    got = until(lambda: (w := windows()) and set(w) == set(names) and w, secs) if names else (time.sleep(3) or windows())
    if got is None or (not names and got):
        say('there should be', sorted(names), 'and there are', sorted(windows()))
    time.sleep(0.6)
    return got or windows()


def opened(path):
    n = len(windows())
    subprocess.Popen([PROGS + '/deskpad-explorer', path], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    if not until(lambda: len(windows()) > n):
        say(path, 'did not open')
    time.sleep(0.7)
    return run('xdotool', 'getactivewindow').strip()


def go_to(path):   # (in the window in front)
    run('xdotool', 'key', 'alt+d'), run('xdotool', 'key', 'ctrl+a'), run('xdotool', 'type', '--delay', '8', path), run('xdotool', 'key', 'Return')
    time.sleep(0.5)


# ---------- turned on in Folder Options ----------
s = Session()
opened(folder('one'))
time.sleep(5)
if os.path.exists(LIST):
    say('never turned on, and there is a list')
subprocess.Popen([PROGS + '/deskpad-control', 'folders'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
if until(lambda: 'Folder Options' in run('xdotool', 'getactivewindow', 'getwindowname')):
    time.sleep(0.5)
    g = [int(v) for v in re.findall(r'(?:Absolute upper-left [XY]|Width|Height): +(-?\d+)', run('xwininfo', '-id', run('xdotool', 'getactivewindow').strip()))]
    run('xdotool', 'mousemove', g[0] + 40, g[1] + 265, 'click', 1), time.sleep(0.3)
    run('xdotool', 'mousemove', g[0] + g[2] - 210, g[1] + g[3] - 20, 'click', 1), time.sleep(0.5)
else:
    say('Folder Options did not open')
if 'reopen = true' not in open(CONF + '/explorer.conf').read():
    say('Folder Options did not turn it on')
    open(CONF + '/explorer.conf', 'w').write('[view]\nreopen = true\n')
    run('deskpadctl', 'reload')

# ---------- several windows, and logging off ----------
odd = folder(' an odd\nname\\x ')
w = opened(folder('two'))
run('xdotool', 'windowmove', w, 333, 222, 'windowsize', w, 701, 433), time.sleep(0.4)
for t in 'three', 'four':
    run('xdotool', 'key', 'ctrl+t'), time.sleep(0.4), go_to(folder(t))
run('xdotool', 'key', 'ctrl+shift+Tab'), time.sleep(0.4)
w = opened(folder('big'))
run('xdotool', 'windowmove', w, 100, 90, 'windowsize', w, 555, 444), time.sleep(0.3), run('deskpadctl', 'maximize'), time.sleep(0.4)
opened(folder('small')), run('deskpadctl', 'minimize'), time.sleep(0.4)
w = opened(folder('gone'))
w = opened(folder('slow'))
opened(odd)
w = opened(folder('elsewhere'))
run('xdotool', 'set_desktop_for_window', w, 2), time.sleep(0.5)
opened('computer:///')
ALL = {'*one', 'two *three four', '*big', '*small', '*gone', '*slow', '*' + odd.replace(FILES + '/', ''), '*elsewhere', '*computer:///'}
was = there(ALL)
s.log_off()
if not os.path.exists(LIST):
    say('logged off, and there is no list')
elif stat.S_IMODE(os.stat(LIST).st_mode) != 0o600:
    say('others may read the list')
os.rmdir(FILES + '/gone')

# ---------- the next session: there they are, but for the one that's gone and the one that does not answer ----------
s = Session(LD_PRELOAD=DIR + '/slow.so')
if os.path.exists(LIST + '.open'):
    say('the list is still there after it was used')
now = there(ALL - {'*gone', '*slow'}, 5)
for k in now.keys() & was.keys():
    a, b = was[k][1:], now[k][1:]
    if k == '*small':   # (its place is asked for once it's back)
        a, b = a[1:], b[1:]
    if a != b:
        say(repr(k), 'was', a, 'and is', b)
order = [k for k in was if k in now]
if [k for k in now] != order:
    say('their order was', order, 'and is', list(now))
time.sleep(6)
there(ALL - {'*gone', '*slow'}, 5)   # (nothing said of them meanwhile either)
if '*small' in now:
    run('xdotool', 'windowactivate', now['*small'][0]), time.sleep(0.8)
    run('deskpadctl', 'close'), time.sleep(0.5)
if '*big' in now:   # (its own place, once it isn't maximized)
    run('xdotool', 'windowactivate', now['*big'][0]), time.sleep(0.5), run('deskpadctl', 'maximize'), time.sleep(0.6)
    if (g := windows()['*big'][1]) != (100, 90, 555, 444):
        say('no longer maximized, its place is', g)

# ---------- Deskpad started again, alone: nothing's opened twice ----------
left = set(windows())
s.wm.send_signal(signal.SIGKILL), s.wm.wait()
s.start()
there(left, 4), time.sleep(2), there(left, 2)

# ---------- cut short: as it was a few seconds before ----------
w = windows()
if '*big' in w:
    run('xdotool', 'windowactivate', w['*big'][0]), time.sleep(0.5), go_to(folder('later'))
time.sleep(5)
want = (left - {'*big'}) | {'*later'}
s.cut()
s = Session()
there(want)
if (g := windows().get('*later', (0, 0))[1]) != (100, 90, 555, 444):
    say('after a session cut short, a window is at', g)

# ---------- what's in the list isn't there: a disk that isn't mounted; and lists that make no sense ----------
s.log_off()
text = open(LIST).read()
open(LIST, 'w').write(text.replace('mount1 = /', 'mount1 = /not/mounted/', 1))
s = Session()
first = re.search(r'folder1 = (.*)', text)[1].replace(FILES + '/', '')
there({k for k in want if k != '*' + first})
s.log_off()
for bad in b'', b'\0\xff' * 5000, b'[window1]\nfolder1 = ' + b'a' * 100000 + b'\n[window2]\nfolder1 = relative\n[window3]\nplace = 1 2 3\n', b'[window1]\nshown = -99999999999\nplace = 99999999 -5 0 0\nfolder1 = /not/there\nfolder2 = /\nmount2 = /\ndesktop = 77\n':
    open(LIST, 'wb').write(bad)
    s = Session()
    there({'*/'} if b'folder2' in bad else set())
    if s.wm.poll() is not None:
        say('a broken list, and the desktop ended')
    s.log_off()

# ---------- turned off: nothing's kept ----------
s = Session()
opened(folder('one')), time.sleep(5)
if not os.path.exists(LIST):
    say('a session under way, and there is no list')
open(CONF + '/explorer.conf', 'w').write('[view]\nreopen = false\n')
run('deskpadctl', 'reload'), time.sleep(1)
if os.path.exists(LIST):
    say('turned off, the list is still there')
time.sleep(4)
s.log_off()
if os.path.exists(LIST):
    say('turned off, and as the session ended there was a list')
