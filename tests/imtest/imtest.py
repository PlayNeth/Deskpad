#!/usr/bin/env python3
"""imtest.py PROGRAMS FOLDER XSERVER [PART...]: typing with an input method (Chinese, Japanese...), and accents: an input
method of our own (server.c), made and unmade, stopped and let go on; and the real fcitx5, where it's installed with its Pinyin.
Prints problems only."""
import os, re, shutil, signal, subprocess, sys, time
from PIL import ImageGrab

PROGS, DIR, XSERVER = sys.argv[1:4]
PARTS = sys.argv[4:]
IM = ('XMODIFIERS', 'GTK_IM_MODULE', 'QT_IM_MODULE')
for v in IM + ('DESKPAD_INPUT_METHOD',):
    os.environ.pop(v, None)
os.environ.update(PATH=f'{DIR}/bin:{PROGS}:{os.environ["PATH"]}', DESKPAD_WALLPAPERDIR=PROGS + '/theme/wallpapers/deskpad')
MADE = DIR + '/made'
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


def key(*k):
    run('xdotool', 'key', '--delay', '40', *k)


def write(t):
    run('xdotool', 'type', '--delay', '40', t)


class Session:
    """an X server and the desktop on it"""
    def __init__(self, conf='', autostart='', path='', fresh=False, system='', **env):
        n = len(os.listdir(DIR))
        home = f'{DIR}/home{n}'
        os.makedirs(home + '/c/deskpad')
        os.makedirs(home + '/c/autostart')
        os.makedirs(home + '/d/applications')
        open(home + '/c/deskpad/deskpad.conf', 'w').write(conf)
        if autostart:
            open(home + '/c/autostart/im.desktop', 'w').write(f'[Desktop Entry]\nType=Application\nName=Input Method\nExec={autostart}\n')
        for n, exe in enumerate(system.split('; ') if system else []):   # (what the system starts, where fresh looks for it)
            os.makedirs(home + '/autostart', exist_ok=True)
            open(f'{home}/autostart/system{n}.desktop', 'w').write(f'[Desktop Entry]\nType=Application\nName=Of the system {n}\nExec={exe}\n')
        for i, name in enumerate(('\u304b\u304b', '\u00e3\u00e9')):   # (programs only what's typed here finds)
            open(f'{home}/d/applications/p{i}.desktop', 'w').write(f'[Desktop Entry]\nType=Application\nName={name}\nExec=touch {MADE}/found{i}\n')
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
                          XDG_DATA_HOME=home + '/d', XDG_CACHE_HOME=home + '/k', LANG=env.get('LANG', 'pt_BR.UTF-8'))
        if fresh:   # (what starts with the session does; nothing of the machine's own)
            os.environ['XDG_CONFIG_DIRS'] = home
        else:
            os.environ.pop('XDG_CONFIG_DIRS', None)
            run('xprop', '-root', '-f', '_DESKPAD_AUTOSTARTED', '32c', '-set', '_DESKPAD_AUTOSTARTED', '1')
        run('setxkbmap', '-layout', 'br')
        self.env = {**os.environ, **env}
        if path:
            self.env['PATH'] = path + ':' + self.env['PATH']
        os.makedirs(MADE, exist_ok=True)
        unmade()
        self.server = None
        self.wm = subprocess.Popen([PROGS + '/deskpad'], stdout=subprocess.DEVNULL, stderr=open(DIR + '/wm.log', 'a'), env=self.env, cwd=MADE, start_new_session=True)
        if not until(lambda: run('xdotool', 'search', '--classname', 'deskpad-actioncenter').strip(), 15):
            say('the desktop did not come up')
        time.sleep(1)

    def method(self, name='fcitx'):   # (ours, running)
        self.log = open(DIR + '/server.log', 'w+')
        self.server = subprocess.Popen([DIR + '/server', name], stdout=self.log)
        until(lambda: 'ready' in self.said())

    def said(self):
        return open(DIR + '/server.log').read()

    def spot(self):
        m = re.findall(r'^spot \d+ (-?\d+) (-?\d+)$', self.said(), re.M)
        return (int(m[-1][0]), int(m[-1][1])) if m else None

    def stop(self):
        if self.server:
            self.server.kill(), self.server.wait()
            self.server = None

    def end(self):
        if self.wm.poll() is not None:
            say('the desktop ended by itself')
        self.stop()
        self.wm.terminate(), self.wm.wait()
        self.x.terminate(), self.x.wait()
        time.sleep(0.3)


def run_box():
    key('super+r')
    w = until(lambda: run('xdotool', 'search', '--onlyvisible', '--classname', 'deskpad-run').split(), 4)
    if not w:
        say('Run did not open')
    time.sleep(0.4)
    return w and w[0]


def made(name, secs=4):
    return until(lambda: os.path.exists(f'{MADE}/{name}'), secs)


def unmade():   # (the folder stays: the desktop is in it, so its name, whatever letters are in it, needn't be typed)
    for f in os.listdir(MADE):
        os.remove(f'{MADE}/{f}')


def makes(typed, name, what):   # (Run told to make a file whose name has it: what was typed, for certain)
    run_box()
    write('touch ./')
    for t in typed:
        key(*t) if isinstance(t, tuple) else write(t)
    time.sleep(0.3)
    key('Return')
    if not made(name):
        say(f'{what}: "{name}" is not what was typed in Run, but {sorted(os.listdir(MADE))}')
        key('Escape')
    unmade()


def finds(typed, i, what):
    run('xdotool', 'mousemove', 30, 755, 'click', 1)
    time.sleep(0.8)
    for t in typed:
        key(*t) if isinstance(t, tuple) else write(t)
    time.sleep(0.6)
    key('Return')
    if not made(f'found{i}'):
        say(f'{what}: the Start menu did not find it')
        key('Escape', 'Escape', 'Escape')
    unmade()


def under_caret(s, win, what):   # (the spot told: the foot of the caret drawn there, dark, with nothing dark beside it)
    p = s.spot()
    if not p:
        return say(f'{what}: the input method was not told where the caret is')
    m = re.findall(r'Absolute upper-left [XY]: +(-?\d+)', run('xwininfo', '-id', win))
    x, y = int(m[0]) + p[0], int(m[1]) + p[1]
    im = ImageGrab.grab(bbox=(x - 3, y - 12, x + 5, y + 4), xdisplay=os.environ['DISPLAY']).convert('L')
    dark = [sum(im.getpixel((c, r)) < 90 for r in range(1, 9)) for c in range(8)]
    if dark[3] < 8 or dark[1] > 4:
        im.save(f'{DIR}/{what.replace(" ", "-")}.png')
        say(f'{what}: no caret above {p}, where the input method was told it is')
    return p


# ---------- told to every program ----------
def environment():
    def started(**k):
        s = Session(XDG_CONFIG_DIRS=DIR + '/nothing', **k)   # (the machine's own fcitx5 may start with every session)
        run_box()
        write("sh -c 'env >env.; mv env. env'")
        key('Return')
        made('env')
        try:
            e = dict(l.split('=', 1) for l in open(MADE + '/env').read().splitlines() if '=' in l)
        except OSError:
            e = say('nothing was started from Run') or {}
        s.end()
        return tuple(e.get(v, '') for v in IM)

    os.makedirs(DIR + '/fcitx', exist_ok=True)
    for p in ('fcitx5', 'ibus-daemon'):
        open(f'{DIR}/{"fcitx" if p == "fcitx5" else "bin"}/{p}', 'w').write('#!/bin/sh\n')
        os.chmod(f'{DIR}/{"fcitx" if p == "fcitx5" else "bin"}/{p}', 0o755)
    for want, k in (('fcitx', dict(autostart=DIR + '/fcitx/fcitx5')), ('ibus', dict(autostart='ibus-daemon -drx')), ('fcitx', dict(path=DIR + '/fcitx'))):
        got = started(**k)
        if got[0] != '@im=' + want or got[2] != want or got[1] not in (want, 'xim'):
            say(f'{k}: programs are told {got}, not {want}')
    mine = dict(XMODIFIERS='@im=mine', GTK_IM_MODULE='', QT_IM_MODULE='simple')
    if (got := started(path=DIR + '/fcitx', **mine)) != tuple(mine.values()):
        say(f'what is set already was changed: {got}')
    if (got := started(path=DIR + '/fcitx', GTK_IM_MODULE='ibus')) != ('@im=ibus', 'ibus', ''):
        say(f'with only GTK_IM_MODULE=ibus set: {got}')


# ---------- the one chosen, in Keyboard Properties ----------
def choice():
    bin = f'{DIR}/chosen'
    os.makedirs(bin)
    for p in ('fcitx5', 'ibus-daemon'):   # (each says it was started, and how)
        open(f'{bin}/{p}', 'w').write(f'#!/bin/sh\necho "$XMODIFIERS|$QT_IM_MODULE|$*" >>{MADE}/{p}\n')
        os.chmod(f'{bin}/{p}', 0o755)

    def ran():
        time.sleep(1)
        return {p: open(f'{MADE}/{p}').read().splitlines() for p in ('fcitx5', 'ibus-daemon') if os.path.exists(f'{MADE}/{p}')}

    for how, entry, env, want in (('fcitx', '', {}, {'fcitx5': ['@im=fcitx|fcitx|-d']}),
                                  ('ibus', '', {}, {'ibus-daemon': ['@im=ibus|ibus|-dx']}),
                                  ('ibus', 'fcitx5 --here', {}, {'ibus-daemon': ['@im=ibus|ibus|-dx']}),
                                  ('fcitx', 'fcitx5 --here', {}, {'fcitx5': ['@im=fcitx|fcitx|--here']}),
                                  ('ibus', '', {'XMODIFIERS': '@im=fcitx'}, {'ibus-daemon': ['@im=ibus|ibus|-dx']}),
                                  ('none', 'fcitx5 --here', {'QT_IM_MODULE': 'fcitx'}, {}),
                                  ('auto', 'fcitx5 --here', {}, {'fcitx5': ['@im=fcitx|fcitx|--here']}),
                                  ('auto', '', {}, {})):
        s = Session(conf=f'[keyboard]\ninput_method = {how}\n', autostart=entry, path=bin, fresh=True, **env)
        if (got := ran()) != want:
            say(f'{how} chosen, {entry or "nothing"} starting with the session, {env}: started {got}, not {want}')
        if how == 'none':
            os.makedirs(MADE, exist_ok=True)
            run_box()
            write("sh -c 'env >env.; mv env. env'")
            key('Return')
            made('env')
            e = open(MADE + '/env').read() if os.path.exists(MADE + '/env') else ''
            if 'XMODIFIERS=@im=none\n' not in e or 'QT_IM_MODULE' in e:
                say('none chosen, and programs are told of one')
        s.end()

    # (Automatic, and two that would start: the user's own before the system's, fcitx before ibus; and only that one)
    for entry, system, want in (('ibus-daemon --mine', 'fcitx5', {'ibus-daemon': ['@im=ibus|ibus|--mine']}),
                                ('fcitx5 --mine', 'ibus-daemon', {'fcitx5': ['@im=fcitx|fcitx|--mine']}),
                                ('', 'ibus-daemon --system; fcitx5 --system', {'fcitx5': ['@im=fcitx|fcitx|--system']}),
                                ('', 'ibus-daemon --system', {'ibus-daemon': ['@im=ibus|ibus|--system']})):
        s = Session(autostart=entry, system=system, path=bin, fresh=True)
        if (got := ran()) != want:
            say(f'Automatic, {entry or "nothing"} of the user\'s and {system} of the system\'s: started {got}, not {want}')
        s.end()

    s = Session(path=bin)   # (chosen as it's done by hand: the second of the list, OK)
    p = subprocess.Popen([PROGS + '/deskpad-control', 'keyboard'], env=s.env, stderr=subprocess.DEVNULL)
    w = until(lambda: run('xdotool', 'search', '--onlyvisible', '--pid', p.pid).split())
    time.sleep(1.5)
    key('ctrl+Tab')
    x, y = (int(v) for v in re.findall(r'Absolute upper-left [XY]: +(-?\d+)', run('xwininfo', '-id', w[-1])))
    run('xdotool', 'mousemove', x + 60, y + 330, 'click', 1)
    time.sleep(0.5)
    key('Down', 'Return')
    time.sleep(0.5)
    key('Return')
    until(lambda: p.poll() is not None, 4)
    if not re.search(r'^input_method *= *fcitx$', open(os.environ['XDG_CONFIG_HOME'] + '/deskpad/deskpad.conf').read(), re.M):
        say('fcitx5 was chosen in Keyboard Properties, and it is not what was saved')
    if p.poll() is None:
        ImageGrab.grab(xdisplay=os.environ['DISPLAY']).save(DIR + '/choice.png')
        say('Keyboard Properties did not close')
        p.kill(), p.wait()
    s.end()


# ---------- no input method: accents ----------
def accents():
    s = Session(XMODIFIERS='@im=none')
    makes([('dead_tilde', 'a'), ('dead_acute', 'e'), ('ccedilla',), 'x'], '\u00e3\u00e9\u00e7x', 'accents')
    finds([('dead_tilde', 'a'), ('dead_acute', 'e')], 1, 'accents')
    makes(['kan ', 'x'], 'kan', 'no input method')
    s.end()


# ---------- one, in every place there is to type ----------
def composing():
    s = Session(XMODIFIERS='@im=fcitx')
    s.method()
    makes(['kan ', 'x', 'ka '], '\u6f22x\u304b', 'composing')
    finds(['ka ', 'ka '], 0, 'composing')
    makes(['kaa', ('BackSpace',), 'x'], 'x', 'a word given up')
    run_box()   # (a whole sentence at once)
    write("sh -c 'echo ")
    write('kkk ')
    write(">l.; mv l. l'")
    key('Return')
    got = made('l') and open(MADE + '/l').read().strip()
    if got != '\u304b' * 200:
        say(f'a long sentence: {len(got or "")} characters of 200 came to Run')
        key('Escape')
    unmade()
    w = run_box()
    write('ab')
    time.sleep(0.4)
    key('shift')   # (it's told with the next key)
    time.sleep(0.4)
    a = under_caret(s, w, 'Run')
    write('mmm')
    key('shift')
    time.sleep(0.4)
    b = under_caret(s, w, 'Run further on')
    if a and b and b[0] <= a[0]:
        say(f'in Run, the caret moved and the input method was not told: {a}, {b}')
    key('Escape')
    s.end()


def notepad(what, typed, conf='', **env):
    s = Session(conf=conf, XMODIFIERS='@im=fcitx', **env)
    s.method()
    p = subprocess.Popen([PROGS + '/deskpad-notepad'], env=s.env, stderr=subprocess.DEVNULL)
    w = until(lambda: run('xdotool', 'search', '--onlyvisible', '--classname', 'deskpad-notepad').split())
    time.sleep(1.5)
    write('ab')
    key('Return')
    for t in typed:
        write(t)
        time.sleep(0.3)
        under_caret(s, w[-1], what)
    if 'typed' not in s.said():
        say(f'{what}: nothing was composed in Notepad')
    key('ctrl+f')   # (a text box: the caret's in it now)
    time.sleep(1)
    write('ab')
    time.sleep(0.3)
    under_caret(s, run('xdotool', 'getactivewindow').strip() or w[-1], what + ', Find')
    p.kill(), p.wait()
    s.end()


def places():
    notepad('Notepad', ['mm', 'ka ', 'mm'])
    notepad('Notepad at 150%', ['mm', 'ka '], conf='[appearance]\ntext_size = 150\n')
    notepad('Notepad right to left', ['mm', 'ka '], LANG='ar_EG.UTF-8')


# ---------- one that hangs, goes, and comes back ----------
def trouble():
    s = Session(XMODIFIERS='@im=fcitx')
    s.method()
    makes(['ka '], '\u304b', 'before')
    s.server.send_signal(signal.SIGSTOP)
    t = time.time()
    makes(['abc'], 'abc', 'the input method hung')
    if time.time() - t > 14:
        say('typing in Run took too long with the input method hung')
    t = time.time()
    run_box()   # (the desktop goes on: a window's opened, moved and closed)
    key('Escape')
    if not until(lambda: not run('xdotool', 'search', '--onlyvisible', '--classname', 'deskpad-run').split(), 3) or time.time() - t > 4:
        say('the desktop waits for an input method that hangs')
    s.server.send_signal(signal.SIGCONT)
    time.sleep(1.5)
    makes(['x', 'ka '], 'x\u304b', 'the input method back from hanging')
    s.stop()
    makes([('dead_tilde', 'a'), 'kan'], '\u00e3kan', 'the input method gone')
    s.method()
    time.sleep(0.5)
    makes(['ka '], '\u304b', 'the input method started again')
    s.end()


# ---------- the real one ----------
def fcitx():
    if not shutil.which('fcitx5') or not shutil.which('dbus-run-session') or not any(os.path.exists(p + '/share/fcitx5/inputmethod/pinyin.conf') for p in ('/usr', '/usr/local')):
        return
    s = Session()
    os.makedirs(os.environ['XDG_CONFIG_HOME'] + '/fcitx5')
    open(os.environ['XDG_CONFIG_HOME'] + '/fcitx5/profile', 'w').write('[Groups/0]\nName=Default\nDefault Layout=us\nDefaultIM=pinyin\n\n[Groups/0/Items/0]\nName=keyboard-us\nLayout=\n\n'
                                                                      '[Groups/0/Items/1]\nName=pinyin\nLayout=\n\n[GroupOrder]\n0=Default\n')
    p = subprocess.Popen(['dbus-run-session', '--', 'fcitx5'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True)
    time.sleep(4)
    makes([('ctrl+space',), 'nihao', ' ', ('ctrl+space',)], '\u4f60\u597d', 'fcitx5')
    os.killpg(p.pid, signal.SIGTERM)
    p.wait()
    s.end()


for f in (environment, choice, accents, composing, places, trouble, fcitx):
    if not PARTS or f.__name__ in PARTS:
        part = f.__name__
        f()
if re.search('ERROR: \\w+Sanitizer|runtime error', open(DIR + '/wm.log').read()):
    say('the desktop has problems of its own: see wm.log')
