#!/usr/bin/env python3
"""nettest.py PROGRAMS WORK XSERVER: what a click on the network's icon and on Bluetooth's shows, on an X server and a bus of
their own, with a pretend NetworkManager and BlueZ (netd.c, built in WORK): connecting with a key, a wrong one, a saved network,
a VPN, Wi-Fi and airplane mode, a device connected, the battery of one that only UPower or the kernel knows, and how the
pop-ups come and go. Prints problems only."""
import os, queue, subprocess, sys, threading, time
from PIL import ImageGrab

PROGS, WORK, XSERVER = sys.argv[1:4]
RADIO = WORK + '/rfkill'
started = []


def say(*a):
    print(*a, flush=True)


def run(*a):
    return subprocess.run([str(x) for x in a], capture_output=True, text=True, errors='replace').stdout


def start(*a, **k):
    p = subprocess.Popen(a, stderr=open(WORK + '/err', 'a'), **k)
    started.append(p)
    return p


def until(what, secs=6):
    end = time.time() + secs
    while time.time() < end:
        if (got := what()):
            return got
        time.sleep(0.05)


said = queue.Queue()


def heard(want, secs=4):   # (it's asked for that, and for nothing else but looking for networks again)
    end = time.time() + secs
    while (left := end - time.time()) > 0:
        try:
            l = said.get(timeout=left)
        except queue.Empty:
            break
        if l == want:
            return True
        if l != 'scan':
            say(f'asked for "{l}", not "{want}"')
            return False
    if want:
        say(f'not asked for "{want}"')
    return False


def silent(what):
    time.sleep(0.4)
    while not said.empty():
        if (l := said.get()) != 'scan':
            say(f'{what}: asked for "{l}"')


def windows(name):
    out = []
    for w in run('xdotool', 'search', '--onlyvisible', '--classname' if name[0] != '=' else '--name', name if name[0] != '=' else f'^{name[1:]}$').split():
        g = dict(l.split('=') for l in run('xdotool', 'getwindowgeometry', '--shell', w).split() if '=' in l)
        if g:
            out.append((w,) + tuple(int(g[k]) for k in ('X', 'Y', 'WIDTH', 'HEIGHT')))
    return out


def icon(name):
    for l in run('xwininfo', '-root', '-tree').split('\n'):
        if f'"{name}"' in l and ' 16x16' in l:
            x, y = l.rsplit('+', 2)[1:]
            return int(x) + 8, int(y) + 8


def pop():   # (the window with no title bar)
    return next((g[1:] for g in windows('deskpad-connections') if g[3] > 60 and 'window state' not in run('xprop', '-id', g[0], 'WM_STATE')), None)


def click(x, y, times=1):
    run('xdotool', 'mousemove', x, y, 'sleep', '0.05', 'click', '--repeat', times, '--delay', 80, 1)
    time.sleep(0.35)


def at(dx, dy, times=1):   # (in the pop-up: from its left or, negative, its right; its top or its foot)
    x, y, w, h = pop()
    click(x + dx + (w if dx < 0 else 0), y + dy + (h if dy < 0 else 0), times)


def row(i, times=1):
    at(60, 74 + 18 * i + 9, times)


def note(i):   # (what's said at the right of a row)
    x, y, w, h = pop()
    b = (x + w - 100, y + 74 + 18 * i + 1, x + w - 32, y + 74 + 18 * i + 17)
    return ImageGrab.grab(b, xdisplay=os.environ['DISPLAY']).convert('L').point(lambda v: 255 * (v > 128)).tobytes()


BUTTON, TICK, FOOT = (-40, 184), (20, 184), (20, -11 - 36)   # (under the list, on its right and left; Wi-Fi's box, with airplane mode's under it)


def tests():
    until(lambda: icon('deskpad-network') and icon('deskpad-bluetooth') and icon('deskpad-volume'), 15)
    time.sleep(1)   # (each that comes moves the others along)
    net, bt = icon('deskpad-network'), icon('deskpad-bluetooth')
    if not net or not bt:
        return say('no icons by the clock:', net, bt)
    click(*net)
    if not until(pop, 3):
        return say('a click on the network shows nothing')
    heard('scan')
    whole = pop()
    if whole[0] + whole[2] > 1024 or whole[1] + whole[3] > net[1] - 8:
        say('it is not over its icon:', whole, net)

    # a key: too short, wrong, right
    row(1)
    at(*BUTTON)
    silent('no key typed')
    at(130, 184)
    run('xdotool', 'type', 'short')
    at(*BUTTON)
    silent('a key too short')
    run('xdotool', 'key', 'ctrl+a')
    run('xdotool', 'type', 'wrong key')
    time.sleep(0.3)
    at(*BUTTON)
    heard('new Neighbour wrong key')
    heard('delete Neighbour', 8)
    if not until(lambda: windows('=Wireless Networks')) or pop():
        say('a wrong key: it is not said, or what is said is behind the pop-up')
    run('xdotool', 'key', 'Return')
    time.sleep(0.5)
    if windows('=Wireless Networks'):
        say('the message has no keyboard')
        run('xdotool', 'windowkill', windows('=Wireless Networks')[0][0])
    click(*net)
    row(1, 2)   # (a double-click: to its key)
    run('xdotool', 'type', 'right one 1')
    time.sleep(0.2)
    run('xdotool', 'key', 'Return')
    heard('new Neighbour right one 1')
    time.sleep(1.5)
    if not pop():
        return say('it goes once it is connected')
    at(-50, 28)   # (Disconnect, at the top)
    heard('leave')
    time.sleep(0.6)

    # what's typed for one that goes out of range isn't another's
    row(2)
    at(130, 184)
    run('xdotool', 'type', 'secret for it')
    time.sleep(0.2)
    netd('gone\tFlat')
    time.sleep(0.8)
    run('xdotool', 'key', 'Return')
    silent('the network chosen went, its key typed')

    # more than are seen at once: scrolled down, they stay so as they're read again
    for i in range(8):
        netd(f'wifi\tFar {i}\t{20 - i}\tOPEN')
    time.sleep(0.8)
    x, y = pop()[:2]
    run('xdotool', 'mousemove', x + 60, y + 120, 'click', '--repeat', 5, '--delay', 60, 5)
    netd('wifi\tFar 0\t19\tOPEN')
    time.sleep(0.8)
    row(4, 2)
    heard('new Far 7 ')
    time.sleep(1.3)
    for i in range(8):
        netd(f'gone\tFar {i}')
    time.sleep(0.8)
    at(-50, 28)
    heard('leave')
    time.sleep(0.6)

    # a saved one: whether by itself, and connected by a double-click; an open one
    names = {'Office': 2, 'Cafe': 3}   # (by strength, now that none's in use)
    row(names['Office'])
    at(*TICK)
    heard('auto Office 0')
    time.sleep(0.6)
    row(names['Office'], 2)
    heard('activate Office')
    time.sleep(1.3)
    row(names['Cafe'])
    at(*BUTTON)
    heard('new Cafe ')
    time.sleep(1.3)

    # a VPN
    at(20, 214 + 9 + 18)
    heard('activate Work')
    time.sleep(1.3)
    at(20, 214 + 9 + 18)
    heard('end Work')
    time.sleep(0.8)

    # the cable's in: it's what's said, and the wireless one's left from the list
    netd('wire\t1')
    time.sleep(1.2)
    row(0)
    at(*BUTTON)
    heard('leave')
    time.sleep(0.6)

    # Wi-Fi off and on, airplane mode
    before = pop()
    at(20, -11 - 27)
    heard('radio 0')
    if not until(lambda: pop() and pop()[3] < before[3] - 90, 3):
        say('Wi-Fi off, and its list is still there:', before, pop())
    at(20, -11 - 27)
    heard('radio 1')
    if not until(lambda: pop() and pop()[3] == before[3], 3):
        say('Wi-Fi on again, and it is not as it was:', before, pop())
    at(20, -11 - 9)
    if not until(lambda: open(RADIO, 'rb').read()[5:7] == b'\3\1', 2):
        say('airplane mode asks nothing of the radios:', open(RADIO, 'rb').read())

    # the other icon: one click, and its own is there instead
    click(*bt)
    if not until(lambda: pop() and pop() != before and pop()[3] < before[3], 2):
        return say('a click on Bluetooth\'s icon, with the network\'s open:', pop())
    row(2)
    at(*BUTTON)
    heard('connect Mouse')
    at(*BUTTON)
    silent('connecting, and asked again')
    time.sleep(1.6)
    row(0)   # (it comes first, connected)
    at(*BUTTON)
    heard('disconnect Mouse')
    time.sleep(0.5)
    tall = pop()[3]
    at(20, -11 - 11)
    heard('power 0')
    if not until(lambda: pop() and pop()[3] < tall - 90, 2):
        say('Bluetooth off, and its list is still there')
    at(20, -11 - 11)
    heard('power 1')
    time.sleep(0.8)

    # a controller whose battery BlueZ doesn't know: UPower does, and without it the kernel; as the mouse's is said, that BlueZ knows
    netd('up\tMouse')
    netd('bt\tPad\tinput-gaming\t-1')
    netd('up\tPad')
    time.sleep(1)
    row(4)   # (Mouse, Pad, Controller, Headset: neither of the two chosen)
    row(3)
    if note(0) == note(1):
        say('the battery of a controller that nothing says the level of')
    netd('level\tPad\t90')
    if not until(lambda: note(0) == note(1), 3):
        say("a controller's battery, that UPower knows: it isn't said")
    netd('level\tPad\t45')
    if not until(lambda: note(0) != note(1), 3):
        say("a controller's battery changes: it's still what it was")
    plain = note(1)
    os.makedirs(SYS + '/pad/device')
    open(SYS + '/pad/device/uevent', 'w').write('DRIVER=playstation\nHID_UNIQ=02:00:00:00:ab:04\n')
    open(SYS + '/pad/capacity', 'w').write('90\n')
    netd('upower\t0')
    if not until(lambda: note(0) == note(1), 3):
        say("a controller's battery, with no UPower: the kernel isn't asked")
    netd('upower\t1')
    if not until(lambda: note(1) == plain, 3):
        say('UPower came back, and it is not asked')

    # Bluetooth Devices: each with the picture of its kind
    at(-50, -11 - 12)
    w = until(lambda: windows('=Bluetooth Devices'), 3)
    if not w or pop():
        say('Settings: no window, or the pop-up is still there')
    if w:
        time.sleep(0.5)
        x, y = w[0][1] - 4, w[0][2] - 22   # (xdotool counts the frame twice)
        pad, headset = (ImageGrab.grab((x + 14, y + 57 + 16 * i, x + 32, y + 73 + 16 * i), xdisplay=os.environ['DISPLAY']).tobytes() for i in (2, 3))
        if pad == headset:
            say('Bluetooth Devices: a controller and a headset have the same picture')
        run('xdotool', 'key', 'Escape')
        time.sleep(0.5)
    click(*bt)
    at(60, 184)
    if not until(lambda: windows('=Add a Device'), 3) or pop():
        say('Add a Device: no window, or the pop-up is still there')
    run('xdotool', 'key', 'Escape')
    time.sleep(0.4)
    if windows('=Add a Device'):
        say('Add a Device has no keyboard')

    # how it goes
    click(*net)
    run('xdotool', 'key', 'Escape')
    if until(lambda: not pop(), 2) is None:
        say('Escape does not close it')
    time.sleep(0.5)
    click(*net, 2)
    if not pop():
        say('a double-click leaves nothing there')
    time.sleep(0.5)
    click(*net)
    if pop():
        say('a click on the icon does not close it')
    time.sleep(0.5)
    click(*net)
    click(300, 300)
    if pop():
        say('a click elsewhere does not close it')
    time.sleep(0.3)
    click(*net)
    at(-50, -11 - 18)
    if not until(lambda: windows('=Network Connections'), 3) or pop():
        say('Network Connections: no window, or the pop-up is still there')
    # another of the program's windows has the keyboard: the pop-up takes it all the same
    time.sleep(0.5)
    other = windows('=Network Connections')
    if other:
        run('xdotool', 'windowfocus', other[0][0], 'sleep', '0.2')
        click(*net)
        run('xdotool', 'key', 'Escape')
        time.sleep(0.3)
        if pop() or not windows('=Network Connections'):
            say('Escape goes to the window behind the pop-up:', pop(), windows('=Network Connections'))
    # Add a Device, with its window there already
    click(*bt)
    at(60, 184)
    until(lambda: windows('=Add a Device'), 3)
    time.sleep(0.4)
    click(*bt)
    at(60, 184)
    if pop():
        say('Add a Device, there already: the pop-up stays')
    silent('all closed')


home = WORK + '/home'
os.makedirs(home + '/c/deskpad'), os.makedirs(home + '/run', 0o700)
SYS = WORK + '/sys/class/power_supply'   # (the kernel's batteries: another device's)
os.makedirs(SYS + '/hid-02:00:00:00:cd:04-battery')
open(SYS + '/hid-02:00:00:00:cd:04-battery/capacity', 'w').write('90\n')
open(RADIO, 'wb').write(bytes([0, 0, 0, 0, 1, 0, 0, 0]))   # (a radio, on)
open(WORK + '/bus.conf', 'w').write(f'<busconfig><listen>unix:path={WORK}/bus</listen><auth>EXTERNAL</auth><policy context="default"><allow send_destination="*" '
                                    'eavesdrop="true"/><allow receive_sender="*"/><allow own="*"/><allow user="*"/></policy></busconfig>')
r, w = os.pipe()
x = subprocess.Popen([XSERVER, '-displayfd', str(w), '-screen', '0', '1024x768x24', '-nolisten', 'tcp', '-noreset'], pass_fds=(w,),
                     stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
os.close(w)
os.environ.update(DISPLAY=':' + os.read(r, 16).decode().strip(), HOME=home, XDG_CONFIG_HOME=home + '/c', XDG_STATE_HOME=home + '/s',
                  XDG_CACHE_HOME=home + '/k', XDG_DATA_HOME=home + '/d', XDG_RUNTIME_DIR=home + '/run', LANG='en_US.UTF-8',
                  DESKPAD_NO_WELCOME='1', DESKPAD_PORTAL_ENV='1', PATH=PROGS + ':' + os.environ['PATH'], DESKPAD_RFKILL=RADIO, DESKPAD_SYSFS=WORK,
                  DBUS_SYSTEM_BUS_ADDRESS=f'unix:path={WORK}/bus', DBUS_SESSION_BUS_ADDRESS='unix:path=/nonexistent')
start('dbus-daemon', '--config-file=' + WORK + '/bus.conf', '--nofork')
until(lambda: os.path.exists(WORK + '/bus'))
nd = start(WORK + '/netd', stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)


def netd(line):
    nd.stdin.write(line + '\n')
    nd.stdin.flush()


if nd.stdout.readline() != 'ready\n':
    say('the pretend NetworkManager does not start')
    sys.exit(1)
threading.Thread(target=lambda: [said.put(l.rstrip('\n')) for l in nd.stdout], daemon=True).start()
for l in ('wifi\tHome\t90\tKEY', 'wifi\tNeighbour\t70\tKEY', 'wifi\tOffice\t55\tKEY', 'wifi\tCafe\t35\tOPEN', 'wifi\tFlat\t60\tKEY', 'saved\tHome', 'saved\tOffice', 'vpn\tMine',
          'vpn\tWork', 'on\tHome', 'on\tMine', 'bt\tController\tinput-gaming\t80', 'bt\tHeadset\taudio-headset\t65', 'bt\tMouse\tinput-mouse\t90'):
    netd(l)
run('xprop', '-root', '-f', '_DESKPAD_AUTOSTARTED', '32c', '-set', '_DESKPAD_AUTOSTARTED', '1')
wm = start(PROGS + '/deskpad', stdout=subprocess.DEVNULL)   # (it starts the icons' program)
tests()
if not icon('deskpad-network'):
    say('the icons are gone: it has ended')
for q in [wm, *started[::-1], x]:
    q.terminate()
    q.wait()
err = open(WORK + '/err').read()
for l in err.split('\n'):
    if 'Sanitizer' in l or 'runtime error' in l or 'X Error' in l:
        say(l)
