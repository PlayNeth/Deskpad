#!/usr/bin/env python3
"""padstest.py DESKPAD_PADS HIDE_HELPER SHIM: the controller service, with controllers that are made up (shim.c: their files are a folder's,
an input device is a pipe, the virtual pad's a socket) and a pretend pkexec. What games get, what's told to the real one, and that it's given
back whatever happens. No device of the machine's is looked at. Prints problems only."""
import binascii, os, shutil, signal, socket, struct, subprocess, sys, tempfile, time

PADS, HELPER, SHIM = map(os.path.abspath, sys.argv[1:4])
T = tempfile.mkdtemp()
ROOT = T + '/root'
KEY, ABS, MSC, FF, UINPUT = 1, 3, 4, 0x15, 0x101
SOUTH, EAST, NORTH, SELECT = 0x130, 0x131, 0x133, 0x13a
DEV = ROOT + '/dev/'


def check(ok, what):
    if not ok:
        print(what, flush=True)
    return ok


def soon(f, secs=3):
    end = time.time() + secs
    while time.time() < end:
        if f():
            return True
        time.sleep(0.02)
    return bool(f())


def put(path, text='', how='w'):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    open(path, how).write(text)


def ev(t, c, v):
    return struct.pack('<qqHHi', 0, 0, t, c, v)


SYN, DROPPED = ev(0, 0, 0), ev(0, 3, 0)


class Pad:   # (as hid-playstation makes one: three input devices and a hidraw)
    def __init__(self, n, bus=3, product=0x09cc, mac='aa:bb:cc:00:00:01', mode=0o600):
        self.n, self.hid = n, f'{ROOT}/sys/bus/hid/devices/{bus:04X}:054C:{product:04X}.{n:04X}'
        self.nodes = [f'/dev/input/event{n}0', f'/dev/input/js{n}', f'/dev/input/event{n}1', f'/dev/input/event{n}2', f'/dev/hidraw{n}']
        put(self.hid + '/uevent')
        os.makedirs(ROOT + '/sys/bus/hid/drivers/playstation', exist_ok=True)
        os.symlink(ROOT + '/sys/bus/hid/drivers/playstation', self.hid + '/driver')
        self.fd = {}
        for k, name in enumerate(('Wireless Controller', 'Wireless Controller Motion Sensors', 'Wireless Controller Touchpad')):
            i = f'{self.hid}/input/input{n}{k}'
            put(i + '/name', name + '\n'), put(i + '/uniq', mac.upper() + '\n'), put(f'{i}/event{n}{k}/dev')
            os.mkfifo(f'{DEV}input/event{n}{k}')
            self.fd[k] = os.open(f'{DEV}input/event{n}{k}', os.O_RDWR | os.O_NONBLOCK)
        put(f'{self.hid}/input/input{n}0/js{n}/dev'), put(f'{DEV}input/js{n}'), put(f'{self.hid}/hidraw/hidraw{n}/dev'), put(f'{DEV}hidraw{n}')
        self.state(0, 'axis 0 128\naxis 1 128\naxis 3 128\naxis 4 128\naxis 2 0\naxis 5 0\naxis 16 0\naxis 17 0\n')
        self.state(1, 'axis 0 0\naxis 1 8192\naxis 2 0\naxis 3 0\naxis 4 0\naxis 5 0\n'), self.state(2, 'axis 0 500\naxis 1 300\n')
        self.raw = open(f'{DEV}hidraw{n}', 'rb')   # (before it's hidden: then nobody but root may open it)
        for p in self.nodes:
            os.chmod(ROOT + p, mode)

    def state(self, k, text):
        open(f'{DEV}input/event{self.n}{k}.state', 'w').write(text)

    def says(self, k, *events):
        os.write(self.fd[k], b''.join(ev(*e) if isinstance(e, tuple) else e for e in events))

    def readable(self):
        return [os.stat(ROOT + p).st_mode & 0o400 != 0 for p in self.nodes if os.path.exists(ROOT + p)]

    def out(self):   # (unplugged)
        shutil.rmtree(self.hid)
        for k in range(3):
            put(f'{DEV}input/event{self.n}{k}.gone')
            self.says(k, SYN)
            os.unlink(f'{DEV}input/event{self.n}{k}'), os.unlink(f'{DEV}input/event{self.n}{k}.state')
        os.unlink(f'{DEV}input/js{self.n}'), os.unlink(f'{DEV}hidraw{self.n}')

    def close(self):
        self.raw.close()
        for f in self.fd.values():
            os.close(f)


class Service:
    running = None

    def __init__(self, conf='', args=(), session='1'):
        shutil.rmtree(ROOT + '/run', ignore_errors=True)
        put(ROOT + '/log'), put(ROOT + '/pkexec.log')
        self.session(session)
        self.conf(conf)
        if os.path.exists(ROOT + '/uinput.sock'):
            os.unlink(ROOT + '/uinput.sock')
        self.made = []
        self.srv = socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET)
        self.srv.bind(ROOT + '/uinput.sock'), self.srv.listen(9), self.srv.settimeout(3)
        env = {k: v for k, v in os.environ.items() if k not in ('DISPLAY', 'LD_PRELOAD')}
        self.p = subprocess.Popen([PADS], env={**env, 'PATH': T + '/bin:' + env['PATH'], 'PADS_ROOT': ROOT, 'LD_PRELOAD': SHIM, 'XDG_RUNTIME_DIR': T,
                                               'XDG_CONFIG_HOME': T + '/conf', 'HOME': T, 'XDG_SESSION_ID': '1'}, stderr=open(T + '/err', 'a'))
        Service.running = self.p

    def session(self, active):
        put(ROOT + '/run/systemd/sessions/1', f'UID=1000\nACTIVE={active}\n')

    def conf(self, conf):
        put(T + '/conf/deskpad/controllers.conf', '[service]\nenabled = true\n' + conf)

    def again(self, conf):
        self.conf(conf)
        self.p.send_signal(signal.SIGHUP)

    def device(self):   # (the next virtual device made)
        try:
            d = self.srv.accept()[0]
        except TimeoutError:
            check(False, 'no virtual device')
            d = socket.socketpair(socket.AF_UNIX, socket.SOCK_SEQPACKET)[0]
        d.settimeout(0.4)
        self.made.append(d)   # (closed, it would be gone)
        return d

    def log(self):
        return open(ROOT + '/log').read().split('\n')[:-1]

    def pkexec(self):
        return open(ROOT + '/pkexec.log').read().split('\n')[:-1]

    def told(self, what):
        try:
            for l in open(T + '/deskpad-pads.state'):
                if l.startswith(what + ' = '):
                    return l.split(' = ', 1)[1].strip()
        except OSError:
            pass

    def end(self, how=signal.SIGTERM):
        self.p.send_signal(how)
        self.p.wait(5)
        self.srv.close()


def reports(d, how_many=99):   # (what came, a list of events each)
    out = []
    try:
        while len(out) < how_many:
            m = d.recv(8192)
            if not m:
                break
            e = [struct.unpack('<HHi', m[i + 16:i + 24]) for i in range(0, len(m), 24)]
            check(e[-1] == (0, 0, 0), f'a report with no end: {e}')
            out.append(e[:-1])
    except TimeoutError:
        pass
    return out


def crc_ok(m):
    return struct.unpack('<I', m[-4:])[0] == binascii.crc32(b'\xa2' + m[:-4])


def raw(pad):
    pad.raw.seek(0)
    return pad.raw.read()


def gives_back(pad, what):
    check(soon(lambda: all(pad.readable())), f"{what}: the real controller isn't given back")


def buttons():
    pad = Pad(1)
    s = Service()
    v = s.device()
    check(soon(lambda: not any(pad.readable())), "the real controller isn't hidden")
    check(s.pkexec()[:1] == ['hide ' + ' '.join(pad.nodes)], f'what was asked to be hidden: {s.pkexec()[:1]}')
    check('event10 grab' in s.log(), "the real controller isn't grabbed")
    first = sum(reports(v), [])
    check((ABS, 0, 0) in first and (ABS, 2, 0) in first, f"how it is as it's connected isn't told: {first}")
    pad.says(0, (KEY, SOUTH, 1), SYN)
    check(reports(v) == [[(KEY, SOUTH, 1)]], 'cross')
    pad.says(0, (KEY, SOUTH, 0), SYN, (ABS, 0, 255), (ABS, 5, 200), (KEY, 0x139, 1), SYN, (ABS, 16, -1), SYN, (ABS, 16, 0), SYN)
    check(reports(v) == [[(KEY, SOUTH, 0)], [(ABS, 0, 32767), (ABS, 5, 200)], [(ABS, 16, -1)], [(ABS, 16, 0)]], 'several reports read at once: not each its own')
    # events lost (it wasn't read for a while): how it is now
    pad.state(0, 'axis 0 0\naxis 1 128\naxis 3 128\naxis 4 128\naxis 2 0\naxis 5 0\naxis 16 0\naxis 17 1\nkey 305\n')
    pad.says(0, (KEY, NORTH, 1), DROPPED, (KEY, SELECT, 1), SYN, (KEY, 0x13b, 1), SYN)
    got = sum(reports(v), [])
    check((KEY, EAST, 1) in got and (ABS, 0, -32768) in got and (ABS, 5, 0) in got and (ABS, 17, 1) in got, f'events lost: what changed meanwhile is never told ({got})')
    check((KEY, SELECT, 1) not in got and (KEY, 0x13b, 1) in got, f"events lost: a report's end taken for a whole one, or the next left out ({got})")
    held = {c: v_ for t, c, v_ in got if t == KEY}
    check(held.get(0x134) != 1, 'events lost: a button let go meanwhile is still down')
    # another layout, with a button down
    s.again('[layout]\nmap = circle:x\n')
    got = sum(reports(v), [])
    check((KEY, EAST, 0) in got and (KEY, 0x133, 1) in got, f"another layout with a button down: it's still down where it was ({got})")
    s.end()
    gives_back(pad, 'told to end')
    check(not os.path.exists(T + '/deskpad-pads.state'), 'its state file is left')
    pad.out(), pad.close()


def rumble():
    pad = Pad(1)
    s = Service()
    v = s.device()
    reports(v)
    for m in (ev(UINPUT, 1, 1000 * 16 + 3), ev(FF, 3, 1), ev(UINPUT, 1, 500 * 16 + 0), ev(FF, 0, 1), ev(UINPUT, 1, 2000 * 16 + 3), ev(FF, 3, 2), ev(FF, 0x60, 0x7fff), ev(UINPUT, 2, 3),
              ev(FF, 3, 1), ev(UINPUT, 1, 7 * 16 + 3), ev(FF, 9, 1), ev(FF, 3, 0)):
        v.send(m)
    want = ['effect 40 strong 1000', 'answered', 'write 21 40 1', 'effect 41 strong 500', 'answered', 'write 21 41 1', 'effect 40 strong 2000', 'answered', 'write 21 40 2',
            'write 21 96 32767', 'erase 40', 'answered', 'effect 42 strong 7', 'answered', 'write 21 42 0']
    got = lambda: [l.replace('event10 ', '') for l in s.log() if 'effect' in l or 'write' in l or 'erase' in l or l == 'answered']
    soon(lambda: len(got()) >= len(want))
    check(got() == want, f'rumble: {got()}')
    s.end()
    pad.out(), pad.close()


def given_back():
    pad = Pad(1)
    s = Service()
    s.device()
    soon(lambda: not any(pad.readable()))
    time.sleep(0.3)
    s.end(signal.SIGKILL)
    gives_back(pad, 'killed')
    # hidden by one that couldn't give it back at all: the next does, before anything
    for p in pad.nodes:
        os.chmod(ROOT + p, 0)
    s = Service('hide_real = false\n')
    s.device()
    gives_back(pad, 'left hidden by another')
    s.end()
    # hiding that goes wrong half way
    put(T + '/partial')
    s = Service()
    s.device()
    soon(lambda: any(l.startswith('hide') for l in s.pkexec()))
    gives_back(pad, 'hidden in part')
    check(soon(lambda: s.told('hidden') == 'false' and s.told('hide_error')), f"hidden in part: it says {s.told('hidden')}, {s.told('hide_error')}")
    os.unlink(T + '/partial')
    s.end()
    # unplugged while hidden, and plugged in again as other files, one of them read by nobody yet
    s = Service()
    v = s.device()
    soon(lambda: not any(pad.readable()))
    pad.out()
    d = Pad(2)
    w = s.device()
    check(soon(lambda: not any(d.readable())), "unplugged and plugged in again: it isn't hidden")
    reports(w)
    d.says(0, (KEY, SOUTH, 1), SYN)
    check(reports(w) == [[(KEY, SOUTH, 1)]], 'unplugged and plugged in again: it says nothing')
    # and a second one: its own virtual controller, which goes on when the first's gone
    e = Pad(3, mac='aa:bb:cc:00:00:02')
    x = s.device()
    reports(x)
    d.out()
    e.says(0, (KEY, EAST, 1), SYN)
    check(reports(x) == [[(KEY, EAST, 1)]], 'of two, one unplugged: the other says nothing')
    s.end(signal.SIGKILL)
    gives_back(e, 'the second one, killed')
    e.out()
    for p in (pad, d, e):
        p.close()


def not_yet():   # (plugged in while another session's in front: nothing's the user's)
    pad = Pad(1, mode=0)
    s = Service(session='0')
    time.sleep(0.8)
    check(not s.pkexec(), 'with another session in front, a password is asked for where nobody sees it')
    s.session('1')
    for p in pad.nodes:
        os.chmod(ROOT + p, 0o600)
    seen = lambda: 'event10 grab' in s.log()
    check(soon(seen, 7), "the session's in front again: the controller isn't taken")
    s.end()
    pad.out(), pad.close()


def told_to_it():   # (its reports: by model and connection)
    trig = '[layout]\nl2 = weapon 3 6 5 30\nr2 = resistance 4 1 8 30\n'
    usb = Pad(1, product=0x0ce6)
    s = Service(trig)
    s.device()
    soon(lambda: raw(usb))
    m = raw(usb)
    right, left = bytes([0x21, 0xf0, 0x03, 0, 0xf0, 0xff, 0x3f, 0, 0, 0, 0]), bytes([0x25, 0x48, 0, 4, 0, 0, 0, 0, 0, 0, 0])
    check(len(m) == 63 and m[:3] == b'\x02\x0c\x00' and m[11:22] == right and m[22:33] == left and not any(m[3:11] + m[33:]), f'a DualSense over USB, its triggers: {m.hex()}')
    s.end()
    check(raw(usb)[-63:][11:33] == (b'\x05' + bytes(10)) * 2, 'its triggers when the service ends')
    usb.out(), usb.close()
    bt = Pad(2, bus=5, product=0x0df2)
    s = Service(trig)
    s.device()
    s.again(trig.replace('weapon', 'vibration'))
    soon(lambda: len(raw(bt)) >= 156)
    m = raw(bt)
    a, b = m[:78], m[78:156]
    check(len(m) == 156 and a[0] == b[0] == 0x31 and a[2] == 0x10 and crc_ok(a) and crc_ok(b) and b[1] == a[1] + 0x10, f'a DualSense over Bluetooth, two reports: {m.hex()}')
    check(a[3:5] == b'\x0c\x00' and a[13:24] == right and b[24] == 0x26 and b[33] == 30, f'a DualSense over Bluetooth, its triggers: {m.hex()}')
    s.end()
    bt.out(), bt.close()
    ds4 = Pad(3, bus=5)
    s = Service('bt_poll_ms = 2\n')
    s.device()
    soon(lambda: raw(ds4))
    m = raw(ds4)
    check(len(m) == 78 and m[:2] == b'\x11\xc2' and crc_ok(m) and not any(m[2:74]), f'a DualShock 4 over Bluetooth, its rate: {m.hex()}')
    s.end()
    m = raw(ds4)[78:]
    check(len(m) == 78 and m[:2] == b'\x11\xc4' and crc_ok(m), "a DualShock 4 over Bluetooth: its rate isn't put back")
    ds4.out(), ds4.close()


def nonsense():   # (settings that make none, and the gyro as a mouse with them)
    pad = Pad(1)
    s = Service('emulate = \nbt_poll_ms = 99999999999999999999\nhide_real = maybe\n[layout]\nmap = cross circle:: :a nosuch:b square:nosuch ,,, triangle:a:b ' + 'x' * 5000 +
                '\ngyro_output = mouse\ngyro_mode = always\ngyro_sens = nan\ngyro_stick_speed = -5\nl2 = weapon -99999999999 x\nr2 = vibration 3 6 5 999\ntouch_click = 7\n'
                '[layout ]\n[layout ' + 'n' * 300 + ']\nmatch = ' + ',' * 300 + '\n' + ''.join(f'[layout l{i}]\nmatch = [\n' for i in range(200)))
    v, m = s.device(), s.device()
    reports(v)
    t = 1000
    for i in range(60):
        t += 4000
        pad.says(1, (ABS, 4, 60 * 1024 + i), (MSC, 5, t), SYN)
    dx = [x for r in reports(m) for _, _, x in r]
    check(dx and all(abs(x) < 50 for x in dx), f'the gyro with a sensitivity that\'s no number: {dx[:5]}')
    check(s.p.poll() is None, 'settings that make no sense: it ended')
    s.again('enabled = false\n')
    check(soon(lambda: s.p.poll() is not None), "turned off: it doesn't end")
    gives_back(pad, 'turned off')
    pad.out(), pad.close()


def idle():
    pad = Pad(1)
    s = Service()
    s.device()
    soon(lambda: not any(pad.readable()))
    for i in range(300):   # (its motion sensors never stop, till nobody listens to them)
        if 'event11 deaf 3' in s.log():
            break
        pad.says(1, (ABS, 3, i), (MSC, 5, i * 4000), SYN)
        time.sleep(0.004)
    check('event11 deaf 3' in s.log() and 'event11 deaf 4' in s.log(), 'with no gyro in use, its motion sensors wake it at every report')
    check(100 < int(s.told('rate') or 0) < 260, f"its rate: {s.told('rate')}")
    look = lambda: int(next(l for l in open(f'/proc/{s.p.pid}/status') if l.startswith('voluntary')).split()[1])
    time.sleep(1)
    n = look()
    time.sleep(5)
    check(look() - n < 4, f'a controller that lies still: {look() - n} wake-ups in 5 s')
    s.again('[layout]\ngyro_output = stick\n')
    check(soon(lambda: s.log()[-1:] == ['event11 heard 4']), "the gyro turned on: its sensors aren't listened to")
    s.end()
    pad.out(), pad.close()


def helper():   # (what runs as root: only a controller's files, by their own names)
    put(ROOT + '/log')
    pad = Pad(1)
    put(T + '/hbin/id', '#!/bin/sh\necho 1000\n'), put(T + '/hbin/setfacl', f'#!/bin/sh\necho "$*" >> {T}/acl\n')
    os.chmod(T + '/hbin/id', 0o755), os.chmod(T + '/hbin/setfacl', 0o755)
    for cls, name, hid in (('input', 'event10', '0003:054C:09CC.0001'), ('input', 'js1', '0003:054C:09CC.0001'), ('hidraw', 'hidraw1', '0003:054C:09CC.0001'),
                           ('input', 'event7', '0003:046D:C52B.0003')):
        real = f'{ROOT}/sys/devices/{hid}/{name}'
        os.makedirs(real, exist_ok=True), os.makedirs(f'{ROOT}/sys/class/{cls}', exist_ok=True)
        os.symlink(real, f'{ROOT}/sys/class/{cls}/{name}')
    put(DEV + 'input/event7'), put(DEV + 'sda')

    def ask(*a, uid='1000'):
        put(T + '/acl')
        env = {**os.environ, 'PATH': T + '/hbin:' + os.environ['PATH'], 'DESKPAD_SYSROOT': ROOT + '/sys', 'DESKPAD_DEVROOT': ROOT + '/dev', 'PKEXEC_UID': uid}
        r = subprocess.run(['sh', HELPER, *a], env=env, capture_output=True, text=True).returncode
        return r, open(T + '/acl').read().split('\n')[:-1]
    n = [ROOT + p for p in ('/dev/input/event10', '/dev/input/js1', '/dev/hidraw1')]
    os.chmod(n[1], 0o664)
    check(ask('hide', *n) == (0, [f'-x u:1000 {p}' for p in n]) and os.stat(n[1]).st_mode & 0o777 == 0o660, 'the helper, hiding one')
    check(ask('show', *n) == (0, [f'-m u:1000:rw {p}' for p in n]), 'the helper, giving one back')
    for a in (['hide', DEV + 'input/event7'], ['hide', DEV + 'sda'], ['show', n[0], DEV + 'input/event7'], ['show', DEV + 'input/../input/event10'], ['show', DEV + 'input/event10/../event7'],
              ['show', DEV + 'input/event10 '], ['show', '/etc/passwd'], ['show', 'event10'], ['show', DEV + 'input/event99'], ['chmod', n[0]], ['hide'], [], ['hide'] + n * 3):
        r = ask(*a)
        check(r[0] != 0 and not r[1], f'the helper takes {a}')
    for uid in ('', '0', '1000:rwx', '-1'):
        r = ask('show', n[0], uid=uid)
        check(r[0] != 0 and not r[1], f"the helper takes {uid!r} for a user")
    pad.out(), pad.close()


try:
    put(T + '/bin/pkexec', f'''#!/bin/sh
shift; echo "$*" >> {ROOT}/pkexec.log
m=600; [ $1 = hide ] && m=0; [ $1 = hide ] && [ -e {T}/partial ] && set -- hide "$2" oops
shift
for n; do [ $n != oops ] || {{ echo "it went wrong"; exit 1; }}; chmod $m "{ROOT}$n"; done
''')
    os.chmod(T + '/bin/pkexec', 0o755)
    put(DEV + 'uinput'), put(DEV + 'input/x')
    for f in (buttons, rumble, given_back, not_yet, told_to_it, nonsense, idle, helper):
        if len(sys.argv) > 4 and f.__name__ not in sys.argv[4:]:
            continue
        try:
            f()
        except (OSError, subprocess.TimeoutExpired, StopIteration) as e:
            print(f'{f.__name__}: {e!r}')
        if Service.running and Service.running.poll() is None:   # (one that broke off: the next begins with none)
            Service.running.kill(), Service.running.wait()
        for d in ('sys', 'dev/input'):
            shutil.rmtree(f'{ROOT}/{d}', ignore_errors=True)
        put(DEV + 'input/x')
    err = [l for l in open(T + '/err') if 'Sanitizer' in l or 'runtime error' in l] if os.path.exists(T + '/err') else []
    print(''.join(err[:10]), end='')
finally:
    shutil.rmtree(T, ignore_errors=True)
