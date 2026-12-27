#!/usr/bin/env python3
"""greettest.py PROGRAMS WORK XSERVER: the login screen (deskpad-greeter) as it is, on an X server of its own, LightDM's library pretended
(lightdm.c, built in WORK): nobody's password nor the machine's LightDM comes into it. A password right and wrong, the user and the
session it starts, who's chosen first next time; what's typed before PAM asks; a name typed in; the automatic log on called off by
somebody there; a picture that isn't a file; a helper that won't end; Hibernate failing not being why a password is wrong; users changing
while one types; PAM turning everybody down at once, or asking for two things together; somebody who needs no password, and the guest,
let in only when told to; pictures made to crash whoever reads them, or to take for ever. Prints problems only."""
import os, shutil, struct, subprocess, sys, time
from PIL import Image, ImageGrab

PROGS, WORK, XSERVER = sys.argv[1:4]
LOG, ERR = WORK + '/log', WORK + '/err'
started = []


def say(*a):
    print(*a, flush=True)


def run(*a):
    return subprocess.run([str(x) for x in a], capture_output=True, text=True, errors='replace').stdout


def log():
    return open(LOG).read().splitlines() if os.path.exists(LOG) else []


def has(line, secs=5):
    end = time.time() + secs
    while time.time() < end:
        if line in log():
            return True
        time.sleep(0.05)
    return False


def check(line, what, secs=5):
    if not has(line, secs):
        say(f'{what}: no "{line}" in', log())


class Greeter:
    def __init__(self, what, first='asks for ann', users='ann:Ann:%s/ann,bob:Bob:%s/bob', fresh=True, **env):
        self.what = what
        if os.path.exists(LOG):
            os.unlink(LOG)
        if fresh:
            shutil.rmtree(WORK + '/home/k', ignore_errors=True)
        self.p = subprocess.Popen([PROGS + '/deskpad-greeter'], stdout=subprocess.DEVNULL, stderr=open(ERR, 'a'),
                                  env={**os.environ, 'LD_PRELOAD': (os.environ.get('GREET_PRELOAD', '') + ' ' + WORK + '/lightdm.so').strip(), 'FAKE_LOG': LOG,
                                       'FAKE_USERS': users.replace('%s', WORK), **{'FAKE_' + k.upper(): str(v) for k, v in env.items()}})
        started.append(self.p)
        check(first, what + ': started', 8)
        end = time.time() + 5   # (it asks LightDM a moment before it's on the screen, with the keys)
        while run('xdotool', 'getwindowfocus', 'getwindowname').strip() in ('', 'None') and time.time() < end:
            time.sleep(0.05)

    def __enter__(self):
        return self

    def __exit__(self, *a):
        if self.p.poll() is not None:
            say(self.what + ': the login screen ended')
        self.p.kill(), self.p.wait()


def type_(t):
    run('xdotool', 'type', '--delay', 20, t)


def key(k):
    run('xdotool', 'key', k)


def answer(t):
    type_(t)
    key('Return')


def picture():   # (the users' side)
    return ImageGrab.grab(bbox=(536, 90, 976, 600), xdisplay=os.environ['DISPLAY']).convert('RGB').tobytes()


for d in 'home', 'ann', 'bob', 'bin':
    os.makedirs(WORK + '/' + d, exist_ok=True)
open(WORK + '/bin/deskpad-osk', 'w').write('#!/bin/sh\ntrap "" TERM\necho up > "%s/osk"\nwhile :; do sleep 1; done\n' % WORK)
os.chmod(WORK + '/bin/deskpad-osk', 0o755)
r, w = os.pipe()
try:
    started.append(subprocess.Popen([XSERVER, '-displayfd', str(w), '-screen', '0', '1024x768x24', '-nolisten', 'tcp', '-noreset'], pass_fds=(w,),
                                    stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL))
    os.close(w)
    os.environ.update(DISPLAY=':' + os.read(r, 16).decode().strip(), HOME=WORK + '/home', XDG_CACHE_HOME=WORK + '/home/k', XDG_CONFIG_HOME=WORK + '/home/c',
                      LANG='en_US.UTF-8', DESKPAD_GREETER_CONF=WORK + '/none', PATH=WORK + '/bin:' + os.environ['PATH'])

    with Greeter('logging on') as g:
        time.sleep(0.3)
        answer('wrong')
        check('password [wrong]', 'a wrong password')
        time.sleep(0.6)
        if any(l.startswith('starts') for l in log()):
            say('a wrong password starts a session')
        wrong = picture()
        key('Down')
        check('asks for bob', 'Down')
        time.sleep(0.3)
        answer('right')
        check('starts deskpad', 'the right password')
    with Greeter('the next time', first='asks for bob', fresh=False):
        pass

    with Greeter('PAM slow to ask', slow=1200):
        type_('right')   # (before it's asked for)
        time.sleep(1.5)
        key('Return')
        check('password [right]', 'typed before PAM asked')

    with Greeter('a name typed in', slow=800, manual=1):
        key('Down'), key('Down')
        check('asks for a name', 'Other User')
        type_('carol')
        time.sleep(1)
        key('Return')
        check('name [carol]', 'a name typed before PAM asked')
        time.sleep(0.4)
        answer('right')
        check('starts deskpad', 'Other User')

    with Greeter('an automatic log on for nobody', auto=600, nobody=1):
        check('automatic', 'an automatic log on for nobody')
        time.sleep(0.3)
        answer('right')
        check('starts deskpad', 'an automatic log on for nobody, then a password')
    with Greeter('nobody there', auto=1500):
        check('automatic', 'nobody there')
        check('starts the default', "LightDM's automatic log on")
    with Greeter('after an automatic log on', fresh=False):   # (nobody chose anyone: the first is)
        if os.path.exists(WORK + '/home/k/deskpad-greeter/state'):
            say('an automatic log on is remembered as somebody chosen')
    with Greeter('somebody there', auto=2000):
        time.sleep(0.5)
        type_('ri')
        time.sleep(2)
        type_('ght')
        if 'automatic' in log():
            say('somebody typing: the automatic user logged on over them')
        key('Return')
        check('password [right]', 'typed past the automatic log on')

    with Greeter('users changing') as g:
        time.sleep(0.3)
        type_('rig')
        open(LOG + '.do', 'w').close()
        time.sleep(0.5)
        answer('ht')
        check('password [right]', 'the users changed while a password was typed')

    with Greeter('hibernating'):
        time.sleep(0.3)
        run('xdotool', 'mousemove', 80, 729, 'click', 1)
        time.sleep(0.5)
        for i in range(4):
            key('Down')
        key('Return')
        check('hibernate', 'Shut Down, Hibernate')
        run('xdotool', 'mousemove', 1, 1)
        time.sleep(0.4)
        answer('wrong')
        check('password [wrong]', 'a wrong password after that')
        time.sleep(0.6)
        if picture() != wrong:
            say("a wrong password after Hibernate failed isn't said to be one")

    os.mkfifo(WORK + '/bob/.face')
    with Greeter("a picture that's a pipe"):
        time.sleep(0.3)
        answer('right')
        check('starts deskpad', "a picture that's a pipe")
    os.unlink(WORK + '/bob/.face')

    # a BMP whose moves go round past the end of a number and back before its start, and one that never ends
    head = b'BM' + struct.pack('<IHHI', 0, 0, 0, 1078) + struct.pack('<IiiHHIIiiII', 40, 100, 100, 1, 8, 1, 0, 0, 0, 256, 0) + b'\x41\x42\x43\0' * 256
    with open(WORK + '/bob/.face', 'wb') as f:
        f.write(head + b'\0\2\xff\0' * 8421505 + b'\xff\1' * 100)
    with Greeter("a picture that's made to crash"):
        time.sleep(1.5)
        answer('right')
        check('starts deskpad', "a picture that's made to crash")
    Image.new('RGB', (3000, 3000), (90, 90, 90)).save(WORK + '/slow.jpg', progressive=True)
    d = open(WORK + '/slow.jpg', 'rb').read()
    last = d.rindex(b'\xff\xda')
    with open(WORK + '/ann/.face', 'wb') as f:
        f.write(d[:-2] + d[last:-2] * 20000 + b'\xff\xd9')
    Image.new('RGB', (60, 60), (250, 0, 0)).save(WORK + '/bob/.face', 'PNG')
    with Greeter('a picture that takes for ever'):
        answer('right')
        check('starts deskpad', 'a picture that takes for ever: logging on', 2)
        for i in range(80):   # (the one after it is read once it's had its time)
            if (250, 0, 0) in {c for _, c in ImageGrab.grab(bbox=(536, 90, 976, 600), xdisplay=os.environ['DISPLAY']).convert('RGB').getcolors(1 << 20)}:
                break
            time.sleep(0.1)
        else:
            say("a picture that takes for ever: the next user's isn't shown")
    os.unlink(WORK + '/ann/.face')

    with Greeter('turned down at once', refuse=1):
        time.sleep(1.5)
        n = log().count('asks for ann')
        if n > 1:
            say(f'PAM turns everybody down at once: asked {n} times in a second and a half')
        key('Return')
        time.sleep(0.4)
        if log().count('asks for ann') != n + 1:
            say('PAM turns everybody down at once: Enter does not try again')
    with Greeter('needs no password', first='asks for free', users='free:Ann:%s/ann,bob:Bob:%s/bob'):
        time.sleep(0.8)
        if any(l.startswith('starts') for l in log()):
            say('somebody who needs no password is logged on with nobody asking')
        key('Down')
        check('asks for bob', 'Down from somebody who needs no password')
        time.sleep(0.3)
        key('Up')
        time.sleep(0.5)
        key('Return')
        check('starts deskpad', 'somebody who needs no password')
    with Greeter('two questions at once', twice=1):
        time.sleep(0.3)
        answer('right')
        time.sleep(0.2)
        answer('123')
        check('password [123]', 'two questions at once')
        check('starts deskpad', 'two questions at once')
        if log()[1:3] != ['password [right]', 'password [123]']:
            say('two questions at once:', log())
    with Greeter('the guest', guest=1, check=500, users='ann:Ann:%s/ann'):
        time.sleep(0.3)
        answer('right')
        time.sleep(0.1)
        key('Down')
        time.sleep(1.2)
        if any(l.startswith('starts') for l in log()):
            say("the guest chosen: the user before's session starts")
        key('Return')
        check('guest', 'the guest')
        check('starts deskpad', 'the guest')
    with Greeter('an automatic log on that fails', auto=300, broken=1):   # (its session can't start: then somebody chooses another)
        check('starts the default', "LightDM's automatic log on, no session")
        time.sleep(0.4)
        run('xdotool', 'mousemove', 525, 729, 'click', 1)
        time.sleep(0.4)
        run('xdotool', 'mousemove', 500, 709, 'click', 1)   # (the list's second, above the box)
        time.sleep(0.4)
        run('xdotool', 'mousemove', 1, 1)
        answer('right')   # (the keys back in the password)
        check('password [right]', 'a session chosen, then the password')
        check('starts other', 'a session chosen once the automatic one failed')

    with Greeter('a helper that stays'):
        run('xdotool', 'mousemove', 220, 729, 'click', 1)
        time.sleep(0.5)
        key('Down'), key('Return')
        end = time.time() + 4
        while not os.path.exists(WORK + '/osk') and time.time() < end:
            time.sleep(0.1)
        if not os.path.exists(WORK + '/osk'):
            say('Accessibility, On-Screen Keyboard: not started')
        run('xdotool', 'mousemove', 1, 1)
        answer('right')
        check('starts deskpad', "the on-screen keyboard won't end: logging on", 4)
finally:
    for p in started[::-1]:
        p.kill(), p.wait()
    run('pkill', '-9', '-f', WORK + '/bin/deskpad-osk')
    for l in open(ERR).read().splitlines() if os.path.exists(ERR) else []:
        if 'runtime error' in l or 'AddressSanitizer' in l:
            say(l)
