#!/usr/bin/env python3
"""greettest.py PROGRAMS WORK XSERVER: the login screen (deskpad-greeter) as it is, on an X server of its own, LightDM's library pretended
(lightdm.c, built in WORK): nobody's password nor the machine's LightDM comes into it. A password right and wrong, the user and the
session it starts, who's chosen first next time; what's typed before PAM asks; a name typed in; the automatic log on called off by
somebody there; a picture that isn't a file; a helper that won't end; Hibernate failing not being why a password is wrong; users changing
while one types. Prints problems only."""
import os, shutil, subprocess, sys, time
from PIL import ImageGrab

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
