#!/usr/bin/env python3
"""systest.py PROGRAMS FOLDER XSERVER: System Properties, on an X server of its own: what General and Network Identification
say, as their Copy buttons copy it, the network being one that's made up (shim.c): by cable, by Wi-Fi, through a bridge, with
VPNs, with none, and another one while it's looked at; the Taskbar's button that opens Keyboard at its Hot Keys; and what's underlined
as the pointer goes along the Control Panel's categories. Prints problems only."""
import os, shutil, subprocess, sys, time
from PIL import ImageGrab

PROGS, DIR, XSERVER = sys.argv[1:4]
HERE = os.path.dirname(os.path.realpath(__file__))
ROOT = DIR + '/root'


def say(*a):
    print(*a, flush=True)


def run(*a):
    try:
        return subprocess.run([str(x) for x in a], capture_output=True, text=True, errors='replace', timeout=20).stdout
    except subprocess.TimeoutExpired:
        return ''


def put(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    open(path, 'w').write(text)


def network(addresses, routes=(), dns='', resolved=None, ssid=None, **ifs):   # (ifs: name='wifi device', what it is)
    new = ROOT + '.new'
    os.makedirs(new)
    put(new + '/addresses', '\n'.join(addresses) + '\n')
    hexed = lambda ip: ''.join(f'{int(x):02X}' for x in reversed(ip.split('.')))
    put(new + '/proc/net/route', 'Iface\tDestination\tGateway\tFlags\tRefCnt\tUse\tMetric\tMask\tMTU\tWindow\tIRTT\n' + ''.join(
        f'{i}\t00000000\t{hexed(gw)}\t0003\t0\t0\t{m}\t00000000\t0\t0\t0\n' for i, gw, m in routes))
    put(new + '/etc/resolv.conf', dns)
    if resolved:
        put(new + '/run/systemd/resolve/resolv.conf', resolved)
    if ssid:
        put(new + '/ssid', ssid)
    for k, (name, what) in enumerate(ifs.items()):
        d = f'{new}/sys/class/net/{name}/'
        put(d + 'address', f'02:00:00:00:00:0{k + 1}\n')
        put(d + 'uevent', f'INTERFACE={name}\n' + ('DEVTYPE=wireguard\n' if 'wireguard' in what else ''))
        for has, f in ('wifi', 'phy80211'), ('device', 'device'), ('tun', 'tun_flags'):
            if has in what:
                put(d + f, '')
        for s in what.split():
            if s.isdigit():
                put(d + 'speed', s + '\n')
    old = ROOT + '.old'   # (whole at once: it's read at any time)
    if os.path.exists(ROOT):
        os.rename(ROOT, old)
    os.rename(new, ROOT)
    if os.path.exists(old):
        shutil.rmtree(old)


HOST = os.uname().nodename
WIFI = dict(addresses=['lo 127.0.0.1', 'wlan0 192.168.0.23', 'wlan0 fe80::1', 'docker0 172.17.0.1', 'wg0 10.8.0.2'],
            routes=[('wlan0', '192.168.0.1', 600)], dns='# made\nnameserver 127.0.0.53\noptions edns0\n',
            resolved='nameserver 192.168.0.1\nnameserver 1.1.1.1\n', ssid='Casa da Ana', wlan0='wifi device', docker0='', wg0='wireguard')
NETWORKS = [
    ('Wi-Fi, WireGuard and systemd-resolved', WIFI,
     ['Connection: Wireless (wlan0)', 'Wireless Network: Casa da Ana', 'IP address: 192.168.0.23', 'MAC Address: 02:00:00:00:00:01',
      'Gateway: 192.168.0.1', 'DNS servers: 192.168.0.1, 1.1.1.1', 'VPN: wg0, 10.8.0.2']),
    ('two ways out, the cable first, and a VPN with another way', dict(
        addresses=['wlan0 192.168.0.23', 'enp3s0 10.0.0.7', 'tun0 10.9.0.4'], ssid='Casa', dns='nameserver 9.9.9.9\n',
        routes=[('wlan0', '192.168.0.1', 600), ('enp3s0', '10.0.0.1', 100), ('tun0', '10.9.0.1', 50)],
        wlan0='wifi device', enp3s0='device 1000', tun0='tun'),
     ['Connection: Wired (enp3s0), 1000 Mbps', 'IP address: 10.0.0.7', 'MAC Address: 02:00:00:00:00:02',
      'Connection: Wireless (wlan0)', 'Wireless Network: Casa', 'IP address: 192.168.0.23', 'MAC Address: 02:00:00:00:00:01',
      'Gateway: 10.0.0.1', 'DNS servers: 9.9.9.9', 'VPN: tun0, 10.9.0.4']),
    ('a bridge, and IPv6 alone', dict(addresses=['br0 fe80::2', 'br0 2001:db8::7'], routes=[('br0', '10.0.0.1', 0)],
                                      dns='nameserver 2001:db8::1\n', br0='', enp3s0='device 1000'),
     ['Connection: Wired (br0)', 'IP address: 2001:db8::7', 'MAC Address: 02:00:00:00:00:01', 'Gateway: 10.0.0.1',
      'DNS servers: 2001:db8::1']),
    ('none', dict(addresses=['lo 127.0.0.1', 'enp3s0 fe80::3'], dns='nameserver 192.168.0.1\n', enp3s0='device'), ['Connection: Not connected']),
]


def click(x, y):
    run('xdotool', 'mousemove', AT[0] + x, AT[1] + y, 'sleep', '0.1', 'click', 1, 'sleep', '0.3')


def opened(p):   # (its newest window's place, once there's one it hadn't)
    for _ in range(100):
        ids = [i for i in run('xdotool', 'search', '--onlyvisible', '--pid', p.pid).split() if i not in seen]
        if ids:
            seen.append(ids[-1])
            time.sleep(0.5)
            g = dict(l.split('=') for l in run('xdotool', 'getwindowgeometry', '--shell', ids[-1]).splitlines() if '=' in l)
            return [int(g[k]) for k in ('X', 'Y', 'WIDTH', 'HEIGHT')]
        time.sleep(0.1)


def copied():
    subprocess.run(['xclip', '-selection', 'clipboard', '-i'], input=b'nothing')
    click(AT[2] - 50, AT[3] - 68)   # (Copy, over Cancel and the sheet's edge)
    return run('xclip', '-selection', 'clipboard', '-o').splitlines()


p = subprocess.run(['cc', '-shared', '-fPIC', '-O1', '-Wall', '-Wextra', '-o', DIR + '/shim.so', HERE + '/shim.c', '-ldl'], capture_output=True, text=True)
if p.returncode or p.stderr:
    say('the shim:', p.stderr[-1000:])
    sys.exit(1)
os.makedirs(DIR + '/home/c/deskpad')
r, w = os.pipe()
x = subprocess.Popen([XSERVER, '-displayfd', str(w), '-screen', '0', '1024x768x24', '-nolisten', 'tcp', '-noreset'], pass_fds=(w,),
                     stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
os.close(w)
H = DIR + '/home'
os.environ.update(DISPLAY=':' + os.read(r, 16).decode().strip(), HOME=H, XDG_CONFIG_HOME=H + '/c', XDG_CACHE_HOME=H + '/k', XDG_DATA_HOME=H + '/d',
                  LANG='en_US.UTF-8', PATH=PROGS + ':' + os.environ['PATH'], SYSTEST_ROOT=ROOT, DBUS_SYSTEM_BUS_ADDRESS='unix:path=/nonexistent')
network(**NETWORKS[0][1])
seen = []
p = subprocess.Popen([PROGS + '/deskpad-control', 'system'], stdout=subprocess.DEVNULL, stderr=open(DIR + '/err', 'w'),
                     env={**os.environ, 'LD_PRELOAD': os.environ.get('LD_PRELOAD', '') + ' ' + DIR + '/shim.so'})
try:
    AT = opened(p)
    if not AT:
        sys.exit(say('the window did not open') or 1)
    got = copied()
    if len(got) < 9 or not got[1].startswith('Deskpad ') or f'Computer name: {HOST}' not in got or f'Kernel: Linux {os.uname().release}' not in got \
            or [l for l in got[2:] if not l.partition(': ')[2]] or not any(l.startswith('Disk: ') for l in got):
        say('General copies', got)
    click(90, 18)   # (Network Identification)
    for i, (what, net, want) in enumerate(NETWORKS):
        if i:
            network(**net)
            time.sleep(3.6)   # (it's seen by itself)
        if (got := copied()) != [f'Computer name: {HOST}'] + want:
            say(f'{what}:', got)
    click(25, 18)   # (another tab, and back: read at once)
    network(**WIFI)
    time.sleep(3.6)
    click(90, 18)
    if (got := copied())[1:] != NETWORKS[0][2]:
        say('gone back to:', got)
    if p.poll() is not None:
        say('the program ended')
    p.terminate()
    p.wait()
    seen.clear()   # (another program's windows may have the same numbers)

    # Taskbar and Start Menu > Advanced > Hot Keys...
    p = subprocess.Popen([PROGS + '/deskpad-control', 'taskbar'], stdout=subprocess.DEVNULL, stderr=open(DIR + '/err', 'a'))
    if not (AT := opened(p)):
        sys.exit(say('the Taskbar\'s window did not open') or 1)
    click(75, 18)
    click(AT[2] - 60, 336)
    if not (AT := opened(p)) or 'Keyboard Properties' not in run('xdotool', 'getwindowname', seen[-1]):
        say('Hot Keys... opens nothing')
    else:
        page = lambda: ImageGrab.grab((AT[0] + 8, AT[1] + 32, AT[0] + AT[2] - 8, AT[1] + AT[3] - 40), xdisplay=os.environ['DISPLAY']).tobytes()
        run('xdotool', 'mousemove', 5, 760, 'sleep', '0.2')
        first = page()
        click(25, 18)
        if page() == first:
            say('Keyboard opens at Speed, not at Hot Keys')
        click(165, 18)
        run('xdotool', 'mousemove', 5, 760, 'sleep', '0.2')
        if page() != first:
            say('Keyboard does not open at Hot Keys')
    p.terminate()
    p.wait()
    seen.clear()

    # the Control Panel's categories: along the names under one, the pointer goes from each to the next, never back to the category's own
    p = subprocess.Popen([PROGS + '/deskpad-control'], stdout=subprocess.DEVNULL, stderr=open(DIR + '/err', 'a'))
    if not (AT := opened(p)):
        sys.exit(say('the Control Panel did not open') or 1)

    def underlined(x, y):   # (where the line is that's under the name pointed at: its left end and how far down)
        run('xdotool', 'mousemove', AT[0] + x, AT[1] + y)
        time.sleep(0.04)
        at = ImageGrab.grab((AT[0], AT[1], AT[0] + AT[2], AT[1] + AT[3]), xdisplay=os.environ['DISPLAY']).convert('RGB').load()
        for v in range(y - 40, min(y + 40, AT[3])):
            for u in range(150, AT[2] - 12, 6):
                if all(at[u + k, v] == (0x2a, 0x56, 0xc6) for k in range(12)):
                    while at[u - 1, v] == (0x2a, 0x56, 0xc6):
                        u -= 1
                    return u, v
    down = [(y, underlined(270, y)) for y in range(100, 200, 3)]
    name = next((w for y, w in down if w), None)
    line = next((y + 3 for y, w in down if name and w and w[1] > name[1]), None)
    if not line:
        say('nothing under the Control Panel\'s first category is underlined when it\'s pointed at:', name)
    else:
        along = [w and (w[0] if w[1] > name[1] else 'the category') for w in (underlined(x, line) for x in range(name[0] + 2, name[0] + 270, 2))]
        along = [w for k, w in enumerate(along) if k == 0 or w != along[k - 1]]
        along = along[:along.index(None)] if None in along else along   # (past its end, the next one's)
        if len(along) < 2 or 'the category' in along[:2] or 'the category' in along[:-1]:
            say('along the names under a category, what\'s underlined is, from left to right:', along)
    p.terminate()
    p.wait()
    seen.clear()

    # its picture of the taskbar, in a language where a window's name is long: it stays inside its button
    mo = DIR + '/loc/pt_BR/LC_MESSAGES'
    os.makedirs(mo)
    if 'pt_BR.utf8' in run('locale', '-a').splitlines() and \
            subprocess.run([sys.executable, HERE + '/../../tools/msgfmt.py', HERE + '/../../po/pt_BR.po', mo + '/deskpad.mo'],
                           stdout=subprocess.DEVNULL).returncode == 0:
        open(H + '/c/deskpad/deskpad.conf', 'w').write('[taskbar]\nbuttons = labels\n')
        p = subprocess.Popen([PROGS + '/deskpad-control', 'taskbar'], stdout=subprocess.DEVNULL, stderr=open(DIR + '/err', 'a'),
                             env={**os.environ, 'LANG': 'pt_BR.UTF-8', 'LANGUAGE': '', 'LC_ALL': '', 'DESKPAD_LOCALEDIR': DIR + '/loc'})
        if not (AT := opened(p)):
            sys.exit(say('the Taskbar\'s window did not open in Portuguese') or 1)
        im = ImageGrab.grab((AT[0], AT[1], AT[0] + AT[2], AT[1] + 160), xdisplay=os.environ['DISPLAY']).convert('L')
        at = im.load()
        bar = next(y for y in range(60, 140) if all(at[x, y] == 255 for x in range(30, 380)))   # (the line along its top)
        ends = [x for x in range(130, 330) if all(at[x, y] == 255 for y in range(bar + 6, bar + 17))]
        text = [x for x in range(130, 330) if any(at[x, y] < 60 for y in range(bar + 6, bar + 17))]
        if not ends or not text or max(text) > max(ends):
            say('in the Taskbar\'s picture, the button ends at', ends, 'and its name at', text[-1:])
finally:
    p.terminate()
    p.wait()
    x.terminate()
    x.wait()
err = open(DIR + '/err').read()
if 'Sanitizer' in err or 'runtime error' in err:
    say(err[-1500:])
