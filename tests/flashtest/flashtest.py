#!/usr/bin/env python3
"""flashtest.py PROGRAMS WORK XSERVER: a window that wants to be looked at, on an X server of its own: its taskbar button flashes three
times and stays lit, till it's gone to or it no longer asks, whichever way it asks (the urgency hint, or the state others use); with
icons alone and with labels. Prints problems only."""
import os, subprocess, sys, time
from PIL import Image

PROGS, DIR, XSERVER = sys.argv[1:4]
part = ''


def say(*a):
    print(part + ':', *a, flush=True)


def run(*a):
    return subprocess.run([str(x) for x in a], capture_output=True, text=True, errors='replace').stdout


def until(what, secs=10):
    end = time.time() + secs
    while time.time() < end:
        if (got := what()):
            return got
        time.sleep(0.05)


def lit():   # (the title bar's colour, on the taskbar)
    subprocess.run(['import', '-window', 'root', '-crop', '1024x28+0+740', '+repage', DIR + '/bar.ppm'], check=False)
    im = Image.open(DIR + '/bar.ppm').convert('RGB')
    return sum(n for n, c in im.getcolors(1 << 20) if c == (10, 36, 106)) > 200


def watch(secs):   # (each change, and when)
    began, was, out = time.time(), None, []
    while (t := time.time() - began) < secs:
        now = lit()
        if now != was:
            out.append((round(t, 1), now))
        was = now
    return out


def asks(w, how, on):
    if how == 'hint':
        run('xdotool', 'set_window', '--urgency', on, w)
    else:
        run(sys.executable, '-c', STATE, w, on)


# (_NET_WM_STATE to the root, as a program asks for it)
STATE = '''
import ctypes, sys
X = ctypes.CDLL("libX11.so.6")
X.XOpenDisplay.restype = ctypes.c_void_p
X.XInternAtom.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_int]
X.XInternAtom.restype = ctypes.c_ulong
X.XDefaultRootWindow.argtypes = [ctypes.c_void_p]
X.XDefaultRootWindow.restype = ctypes.c_ulong
class M(ctypes.Structure):
    _fields_ = [("type", ctypes.c_int), ("serial", ctypes.c_ulong), ("send", ctypes.c_int), ("d", ctypes.c_void_p), ("window", ctypes.c_ulong),
                ("kind", ctypes.c_ulong), ("format", ctypes.c_int), ("l", ctypes.c_long * 5), ("pad", ctypes.c_long * 24)]
d = X.XOpenDisplay(None)
m = M(type=33, d=d, window=int(sys.argv[1]), kind=X.XInternAtom(d, b"_NET_WM_STATE", 0), format=32)
m.l[0], m.l[1], m.l[3] = int(sys.argv[2]), X.XInternAtom(d, b"_NET_WM_STATE_DEMANDS_ATTENTION", 0), 1
X.XSendEvent.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_int, ctypes.c_long, ctypes.c_void_p]
X.XSendEvent(d, X.XDefaultRootWindow(d), 0, 0x180000, ctypes.byref(m))
X.XSync.argtypes = [ctypes.c_void_p, ctypes.c_int]
X.XSync(d, 0)
'''

for buttons in ('icons', 'labels'):
    home = f'{DIR}/home-{buttons}'
    os.makedirs(home + '/c/deskpad'), os.makedirs(home + '/run', 0o700)
    open(home + '/c/deskpad/deskpad.conf', 'w').write(f'[taskbar]\nbuttons = {buttons}\n')
    r, w = os.pipe()
    x = subprocess.Popen([XSERVER, '-displayfd', str(w), '-screen', '0', '1024x768x24', '-nolisten', 'tcp', '-noreset'], pass_fds=(w,),
                         stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    os.close(w)
    os.environ.update(DISPLAY=':' + os.read(r, 16).decode().strip(), HOME=home, XDG_CONFIG_HOME=home + '/c', XDG_STATE_HOME=home + '/s',
                      XDG_CACHE_HOME=home + '/k', XDG_DATA_HOME=home + '/d', XDG_RUNTIME_DIR=home + '/run', LANG='en_US.UTF-8',
                      DESKPAD_NO_WELCOME='1', DESKPAD_PORTAL_ENV='1', PATH=PROGS + ':' + os.environ['PATH'])
    run('xprop', '-root', '-f', '_DESKPAD_AUTOSTARTED', '32c', '-set', '_DESKPAD_AUTOSTARTED', '1')
    wm = subprocess.Popen([PROGS + '/deskpad'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    until(lambda: run('xprop', '-root', '_NET_SUPPORTING_WM_CHECK').find('0x') > 0)
    ps, ids = [], []
    for p in ('calc', 'notepad'):
        ps.append(subprocess.Popen([f'{PROGS}/deskpad-{p}'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL))
        ids.append(until(lambda: next(iter(run('xdotool', 'search', '--onlyvisible', '--classname', f'deskpad-{p}').split()), None)))
        time.sleep(0.8)
    part = buttons
    if None in ids:
        say('the programs did not come up')
    elif lit():
        say('a button is lit before any window asks')
    else:
        for how in ('hint', 'state'):
            part = f'{buttons}, asked by {how}'
            asks(ids[0], how, 1)
            seen = watch(4.5)
            on = [s for _, s in seen]
            while on and not on[0]:   # (till the request got there)
                on.pop(0)
            if on != [True, False, True, False, True, False, True]:
                say('it does not flash three times and stay lit:', seen)
            if how == 'hint':   # (gone to: no more of it)
                run('xdotool', 'windowactivate', '--sync', ids[0])
            else:
                asks(ids[0], how, 0)
            if not until(lambda: not lit(), 2):
                say('it is still lit once', 'it is gone to' if how == 'hint' else 'it no longer asks')
            asks(ids[0], 'hint', 0)
            run('xdotool', 'windowactivate', '--sync', ids[1])
            time.sleep(0.5)
    for p in ps + [wm, x]:
        p.terminate()
    for p in ps + [wm, x]:
        p.wait()
