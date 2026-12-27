#!/usr/bin/env python3
"""awaketest.py PROGRAMS WORK DESKTOP_PID: when the computer counts as left alone. A game controller (a pipe that's told what one says:
$DESKPAD_TEST_PADS) counts when it's played with, not when it lies there trembling, and wakes the desktop next to never; programs that ask
for the screen to stay on (org.freedesktop.ScreenSaver, the portal, logind's inhibitors) get it for as long as they're there, those
that ask for the computer alone get that. WORK has this folder's programs built, and gets the rest: buses of its own, a desktop in the place of
the one that's running. Under five minutes: the screen saver's shortest wait is one. Prints problems only."""
import os, signal, struct, subprocess, sys, time

PROGS, WORK, DESKTOP = sys.argv[1], sys.argv[2], int(sys.argv[3])
PADS, BIN, DPMS = WORK + '/pads', WORK + '/bin', WORK + '/dpms'
RUN = os.environ['XDG_RUNTIME_DIR']
KEEP_SCREEN, KEEP_UP, LOCK = 1, 2, 3   # (in what `state` says)
started = []


def bad(what):
    print(what, flush=True)


def check(ok, what):
    if not ok:
        bad(what)
    return ok


def state():
    return [int(n) for n in subprocess.run([WORK + '/state'], capture_output=True, text=True).stdout.split()]


def dpms():   # (on, level)
    try:
        return tuple(int(n) for n in open(DPMS).read().split())
    except (OSError, ValueError):
        return None


def soon(f, secs=3):   # (what's asked for isn't there at once)
    end = time.time() + secs
    while time.time() < end:
        if f():
            return True
        time.sleep(0.05)
    return bool(f())


def held(i, want, what):
    check(soon(lambda: state()[i] == want), what)


def run(*cmd, **kw):
    p = subprocess.Popen(cmd, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=open(WORK + '/log', 'a'), start_new_session=True, **kw)
    started.append(p)
    return p


def end(p, how=signal.SIGTERM):
    if p.poll() is None:
        p.send_signal(how)
        p.wait()


class Asker:   # (ask.c)
    def __init__(self, *a):
        self.p = subprocess.Popen([WORK + '/ask', *a], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1)
        started.append(self.p)
        self.p.stdout.readline()

    def __call__(self, line):
        self.p.stdin.write(line + '\n')
        return int(self.p.stdout.readline() or -1)


class Pad:
    def __init__(self, name):
        self.path = PADS + '/' + name
        os.mkfifo(self.path)
        self.fd = os.open(self.path, os.O_RDWR | os.O_NONBLOCK)

    def says(self, kind, number, value):
        os.write(self.fd, struct.pack('<IhBB', 0, value, kind, number))

    def button(self, n):
        self.says(1, n, 1)
        self.says(1, n, 0)

    def axis(self, n, v):
        self.says(2, n, v)

    def out(self):
        os.unlink(self.path)
        os.close(self.fd)


def counts(what, f, yes=True):
    time.sleep(1.2)
    was = state()[0]
    f()
    time.sleep(0.3)
    now = state()[0]
    check((now < 1000) == yes, f'{what}: {"still left alone" if yes else "somebody there"} ({was} ms before, {now} after)')


def wakes(pid):
    return int(next(l for l in open(f'/proc/{pid}/status') if l.startswith('voluntary')).split()[1])


def bus(name):
    path = os.environ[name].split('path=')[1]
    if os.path.exists(path):
        os.unlink(path)
    conf = WORK + '/' + os.path.basename(path) + '.conf'
    open(conf, 'w').write(f'<busconfig><listen>unix:path={path}</listen><auth>EXTERNAL</auth><policy context="default"><allow send_destination="*" '
                          'eavesdrop="true"/><allow receive_sender="*"/><allow own="*"/><allow user="*"/></policy></busconfig>')
    run('dbus-daemon', '--config-file=' + conf, '--nofork', '--nopidfile')
    soon(lambda: os.path.exists(path))


def desktop():
    p = run('./deskpad', cwd=PROGS, env={**os.environ, 'PATH': BIN + ':' + os.environ['PATH'], 'DESKPAD_TEST_PADS': PADS,
                                         'AWAKE_DPMS': DPMS, 'LD_PRELOAD': (WORK + '/dpms.so ' + os.environ.get('LD_PRELOAD', '')).strip()})
    time.sleep(4)
    return p


def notify():
    p = run(PROGS + '/deskpad-notify')
    time.sleep(1.5)
    return p


def pads(wm):
    a, b = one, two
    counts('a button', lambda: a.button(0))
    counts('another controller, that one having just been played with', lambda: b.button(3))
    time.sleep(11)
    counts('a stick that was off its centre all along, a little further', lambda: a.axis(0, 12000), False)
    counts('a stick moved', lambda: a.axis(0, 32000))
    counts('a trigger', lambda: b.axis(2, 0), True) if not time.sleep(11) else None
    time.sleep(11)   # (its rest over: how it is now is what counts from here)
    counts('what a controller says of itself when too much was missed', lambda: (a.says(0x81, 0, 0), a.says(0x82, 0, 32000)), False)
    time.sleep(2)
    n = wakes(wm.pid)
    for i in range(400):   # (trembling)
        a.axis(0, 32000 - i % 9 * 300)
        time.sleep(0.01)
    n = wakes(wm.pid) - n
    check(state()[0] > 4000, 'a stick that trembles: somebody there')
    check(n < 40, f'a stick that trembles wakes the desktop {n} times in 4 s')
    time.sleep(2)
    n = wakes(wm.pid)
    for i in range(1000):
        a.axis(1, i * 3000 % 60000 - 30000)
        if i % 20 == 0:
            a.button(1)
        time.sleep(0.01)
    n = wakes(wm.pid) - n
    check(state()[0] < 11000, 'played for 10 s: left alone')
    check(n < 40, f'played with, a controller wakes the desktop {n} times in 10 s')
    time.sleep(11.5)
    n = wakes(wm.pid)
    time.sleep(8)
    n = wakes(wm.pid) - n
    check(n < 12, f'two controllers that lie still: the desktop wakes {n} times in 8 s')
    open(DPMS, 'w').write('1 3\n')
    counts('a button with the monitor off', lambda: b.button(0))
    check(dpms() == (1, 0), 'a button with the monitor off: it stays off')
    a.out()
    time.sleep(0.5)
    again = Pad('js0')
    time.sleep(1.8)
    counts('a controller unplugged and plugged in again', lambda: again.button(0))
    return again


def asks(nt):
    ask, other = Asker(), Asker()
    A, B = '/org/freedesktop/ScreenSaver', '/ScreenSaver'
    held(KEEP_SCREEN, 0, 'the screen is kept on, nobody having asked')
    c1, c2 = ask(f'inhibit {A} org.mozilla.firefox'), ask(f'inhibit {B} VLC media player')
    if not check(c1 > 0 and c2 > 0 and c1 != c2, f'two requests from one program: {c1} and {c2}'):
        return nt
    held(KEEP_SCREEN, 1, "a program asked: the screen isn't kept on")
    check(soon(lambda: dpms() == (0, 0)), f"a program asked: the monitor's still to be turned off ({dpms()})")
    ask(f'uninhibit {A} {c1}')
    time.sleep(0.3)
    held(KEEP_SCREEN, 1, "one of a program's two requests taken back: the screen isn't kept on")
    end(nt, signal.SIGKILL)
    held(KEEP_SCREEN, 0, 'deskpad-notify gone: the screen is kept on')
    nt = notify()
    held(KEEP_SCREEN, 1, "deskpad-notify started again: a request from before isn't kept")
    c3 = other(f'inhibit {A} another')
    check(c3 not in (0, c2), 'a request given a cookie another has')
    ask(f'uninhibit {A} {c2}')
    held(KEEP_SCREEN, 1, 'one program took its request back: the other lost its own')
    end(other.p, signal.SIGKILL)
    held(KEEP_SCREEN, 0, 'a program that crashed still keeps the screen on')
    check(soon(lambda: (dpms() or (0,))[0] == 1), "nobody asks any more: the monitor isn't to be turned off")
    check(state()[0] < 3000, "let go: the time left alone isn't counted from then")
    # the rest of it
    time.sleep(2.5)
    t = ask('get GetSessionIdleTime')
    check(2 <= t <= 9, f'GetSessionIdleTime: {t}')
    check(ask('get GetActive') == 0, 'GetActive, with no screen saver')
    ask('do SimulateUserActivity')
    check(state()[0] < 1000, 'SimulateUserActivity: still left alone')
    # logind's
    login = Asker('login')
    time.sleep(0.5)
    login('hold sleep:idle Impress block')
    held(KEEP_SCREEN, 1, "a logind inhibitor of idle: the screen isn't kept on")
    login('hold sleep:shutdown Updates block')
    held(KEEP_SCREEN, 0, "a logind inhibitor that isn't of idle keeps the screen on")
    login('none')
    # the portal's
    pt = run(PROGS + '/xdg-desktop-portal-deskpad')
    time.sleep(1)
    fe, h = Asker(), '/org/freedesktop/portal/desktop/request/1_1/t'
    check(fe(f'portal {h}1 org.example.Down 4') == 1, "the portal's Inhibit, for suspend: it fails")
    held(KEEP_UP, 1, "the portal's Inhibit, for suspend: the computer isn't kept up")
    check(state()[KEEP_SCREEN] == 0, "the portal's Inhibit, for suspend alone, keeps the screen on")
    fe(f'portal {h}2 org.example.Film 12')
    held(KEEP_SCREEN, 1, "the portal's Inhibit, for idle: the screen isn't kept on")
    check(ask(f'close {h}2') == 0, "a portal request closed by someone else")
    check(fe(f'portal {h}3 org.example.Doc 1') == 1, "the portal's Inhibit, for logging off: it fails")
    fe(f'close {h}2')
    held(KEEP_SCREEN, 0, "the portal's request closed: the screen is still kept on")
    held(KEEP_UP, 1, "one portal request closed: the other's gone too")
    end(fe.p, signal.SIGKILL)
    held(KEEP_UP, 0, "the portal crashed: the computer is still kept up")
    end(pt)
    return nt


def locks(nt):   # (what a password manager hears)
    ears = open(WORK + '/heard', 'w+')
    p = subprocess.Popen([WORK + '/ask', 'listen'], stdout=ears)
    started.append(p)
    ask = Asker()
    time.sleep(0.5)

    def heard(want, what):   # (each at both paths, and nothing else)
        lines = sorted(f'{path} {v}' for v in want for path in ('/ScreenSaver', '/org/freedesktop/ScreenSaver'))
        got = lambda: open(WORK + '/heard').read().split('\n')[1:-1]
        soon(lambda: len(got()) >= len(lines))
        time.sleep(0.4)
        check(sorted(got()) == lines, f'{what}: ActiveChanged {got()}, not {lines}')
        ears.seek(0), ears.truncate(), ears.write('1\n'), ears.flush()

    def up():
        run(PROGS + '/deskpad-lock', '--saver', 'blank', '--no-password')
        soon(lambda: state()[LOCK] == 1)

    def down():
        subprocess.run([WORK + '/state', 'end'])
        soon(lambda: state()[LOCK] == 0)
    up()
    heard([1], 'the screen saver up')
    check(ask('get GetActive') == 1, 'GetActive, with the screen saver up')
    end(nt, signal.SIGKILL)
    nt = notify()
    heard([], 'deskpad-notify started again, nothing having changed')
    end(nt, signal.SIGKILL)
    down()
    nt = notify()
    heard([0], 'the screen saver gone while deskpad-notify was')
    check(ask('get GetActive') == 0, 'GetActive, with the screen saver gone')
    up(), heard([1], 'the screen saver up again')
    down(), heard([0], 'the screen saver gone')
    end(p)
    return nt


def saver(wm, nt, pad):   # (really left alone, for the one minute the screen saver waits)
    ask = Asker()
    ask('inhibit /ScreenSaver Film')
    held(KEEP_SCREEN, 1, "a program asked: the screen isn't kept on")
    end(wm)
    wm = desktop()   # (the one that's to know of it)
    check(dpms() and dpms()[0] == 0, "Deskpad started again: the monitor's to be turned off, a program having asked for it not to be")
    time.sleep(70)
    check(state()[LOCK] == 0, 'a program asked for the screen to stay on, and the screen saver came up')
    end(ask.p, signal.SIGKILL)
    time.sleep(30)
    check(state()[LOCK] == 0, 'the screen saver came up as soon as it was let go')
    pad.button(2)
    time.sleep(45)
    check(state()[LOCK] == 0, 'the screen saver came up over a game')
    if check(soon(lambda: state()[LOCK] == 1, 30), "the screen saver doesn't come up at all"):
        time.sleep(1.5)
        ask = Asker()
        check(ask('get GetActive') == 1, 'GetActive, with the screen saver up')
        pad.button(2)
        check(soon(lambda: state()[LOCK] == 0), "a controller's button: the screen saver stays")
    return wm


try:
    os.makedirs(PADS, exist_ok=True), os.makedirs(BIN, exist_ok=True), os.makedirs(RUN, 0o700, exist_ok=True)
    for f in os.listdir(PADS):
        os.unlink(PADS + '/' + f)
    for f in os.listdir(PROGS):   # (what the desktop starts: nothing but the screen saver)
        if f.startswith('deskpad-') and '.' not in f:
            open(BIN + '/' + f, 'w').write('#!/bin/sh\n' + (f'exec "{PROGS}/{f}" "$@"\n' if f == 'deskpad-lock' else 'exit 0\n'))
            os.chmod(BIN + '/' + f, 0o755)
    conf = os.environ['XDG_CONFIG_HOME'] + '/deskpad/deskpad.conf'
    was = open(conf).read() if os.path.exists(conf) else None
    os.makedirs(os.path.dirname(conf), exist_ok=True)
    open(conf, 'w').write('[deskpad]\nwelcomed = true\n[power]\nmonitor_minutes = 5\n[screensaver]\nname = blank\nwait_minutes = 1\npassword = false\n')
    if DESKTOP:
        os.kill(DESKTOP, signal.SIGTERM)
        time.sleep(1)
    bus('DBUS_SESSION_BUS_ADDRESS'), bus('DBUS_SYSTEM_BUS_ADDRESS')
    one, two = Pad('js0'), Pad('js1')
    for k in ((0x81, 0, 0), (0x82, 0, 9000), (0x82, 1, 0)):
        one.says(*k)
    two.says(0x82, 2, -32767)
    wm = desktop()
    time.sleep(3)
    pad = pads(wm)
    nt = notify()
    nt = asks(nt)
    nt = locks(nt)
    if '-q' not in sys.argv:
        wm = saver(wm, nt, pad)
    check(wm.poll() is None, 'the desktop is gone')
    check(nt.poll() is None, 'deskpad-notify is gone')
finally:
    subprocess.run([WORK + '/state', 'end'])   # (it isn't the desktop's to take with it)
    for p in started[::-1]:
        end(p)
    if was is not None:
        open(conf, 'w').write(was)
