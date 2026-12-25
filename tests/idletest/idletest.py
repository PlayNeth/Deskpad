#!/usr/bin/env python3
"""idletest.py PROGRAMS XSERVER_PID DESKTOP_PID: every program and applet opened and left alone, each of its tabs too, then with the
Start menu up over it: it, the desktop and the X server are to have next to nothing to do (two of them once answered each
other thousands of times a second, for as long as Task Manager was open: nothing to be seen but a busy graphics card). Prints problems only."""
import os, re, signal, subprocess, sys, time

PROGS, SERVER, DESKTOP = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
SECS = 1.5
WRITES, CPU = 150, 25   # (a second: how often one may write to another; and the most of a core, in percent)
# (these are at work as they're opened: what they show moves by itself)
BUSY = {'magnifier': 'follows the pointer', 'camera': 'shows a picture that moves', 'screenrec': 'shows what it records'}
TICK = os.sysconf('SC_CLK_TCK')


def x(*a):
    return subprocess.run(['xdotool', *map(str, a)], capture_output=True, text=True).stdout.split()


def done(pid):   # (what it has written, and its time so far)
    try:
        w = int(re.search(r'syscw: (\d+)', open(f'/proc/{pid}/io').read())[1])
        f = open(f'/proc/{pid}/stat').read().rsplit(')', 1)[1].split()
        return w, (int(f[11]) + int(f[12])) / TICK
    except (OSError, TypeError):
        return None


def look(what, pids):
    was, t = {n: done(p) for n, p in pids.items()}, time.time()
    time.sleep(SECS)
    t = time.time() - t
    bad = []
    for n, p in pids.items():
        now = done(p)
        if now and was[n]:
            w, c = (now[0] - was[n][0]) / t, 100 * (now[1] - was[n][1]) / t
            if '-v' in sys.argv:
                print(f'{what}: {n} {w:.0f} writes/s, {c:.0f}%')
            if w > WRITES or c > CPU:
                bad.append(f'{n} writes {w:.0f} times a second and takes {c:.0f}% of a core')
    return bad


def still(what, pids):   # (it may just have been finishing something: looked at again)
    for _ in range(3):
        bad = look(what, pids)
        if not bad:
            return
        time.sleep(1)
    print(what + ', left alone: ' + '; '.join(bad))


names = sorted(n[8:] for n in os.listdir(PROGS) if n.startswith('deskpad-') and '.' not in n and os.access(PROGS + '/' + n, os.X_OK)
               and os.path.isfile(PROGS + '/' + n))
SERVICES = {'lock', 'greeter', 'notify', 'polkit', 'pads', 'run', 'control', 'connections', 'volume', 'updates'}   # (no window of their own, or not theirs to open so)
APPLETS = 'access graphics admin datetime display folders controllers keyboard mouse power regional sounds system taskbar users fonts'.split()
both = {'the X server': SERVER, 'the desktop': DESKTOP}
still('the desktop alone', both)
os.environ.update(DESKPAD_CAMERA_FAKE='1', DESKPAD_SCANNER_FAKE='1', SHELL='/bin/sh', DESKPAD_HELPDIR=PROGS + '/help')
opened = 0
for name, cmd in [(n, [n]) for n in names if n not in SERVICES] + [('Control Panel', ['control'])] + [('Control Panel, ' + a, ['control', a]) for a in APPLETS]:
    if name in BUSY:
        continue
    p = subprocess.Popen([PROGS + '/deskpad-' + cmd[0], *cmd[1:]], stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True)
    for _ in range(80):
        time.sleep(0.1)
        if x('search', '--onlyvisible', '--pid', p.pid) or p.poll() is not None:
            break
    time.sleep(1)
    if p.poll() is None and x('search', '--onlyvisible', '--pid', p.pid):
        opened += 1
        all3 = {**both, 'it': p.pid}
        still(name, all3)
        if name == 'taskmgr':   # (what it shows on the others is drawn as time goes)
            for tab in 2, 3, 4:
                x('key', 'ctrl+Tab')
                time.sleep(0.5)
                still(f'{name}, tab {tab}', all3)
        x('key', 'super')   # (the Start menu over it)
        time.sleep(0.5)
        still(name + ', the Start menu over it', all3)
        x('key', 'Escape')
    try:
        os.killpg(p.pid, signal.SIGKILL)
    except ProcessLookupError:
        pass
    p.wait()
    time.sleep(0.3)
if opened < 30:
    print(f'only {opened} programs opened a window')
