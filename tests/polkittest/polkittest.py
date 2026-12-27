#!/usr/bin/env python3
"""polkittest.py PROGRAMS WORK XSERVER: the password prompt (deskpad-polkit), with a pretend polkit on a bus of its own (polkitd.c, built in
WORK) and a pretend helper: nobody's password, nor the machine's polkit, comes into it. The right password lets a program through and
a wrong one doesn't, one request waits for the one before it, what's called off goes, only polkit may ask, a polkit that's
restarted takes its questions with it and is registered with again, and what PAM says when it asks nothing is shown.
Prints problems only."""
import os, queue, subprocess, sys, threading, time
from PIL import ImageGrab

PROGS, WORK, XSERVER = sys.argv[1:4]
HELPER = '''#!/bin/sh
read -r cookie
echo "$1 $cookie" >> "%s/helped"
case $cookie in
locked*) echo "PAM_TEXT_INFO The account is locked due to 3 failed logins."; echo FAILURE; exit 1;;
broken*) exit 1;;
twice*) echo "PAM_PROMPT_ECHO_OFF Password: "; read -r p; echo "PAM_PROMPT_ECHO_OFF Password: "; read -r p; echo SUCCESS; exit;;
silent*) echo "PAM_PROMPT_ECHO_OFF Password: "; read -r p; exit 1;;
esac
echo "PAM_PROMPT_ECHO_OFF Password: "
read -r p
echo "said $p" >> "%s/helped"
[ "$p" = "right one" ] && echo SUCCESS || echo FAILURE
'''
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
        got = what()
        if got:
            return got
        time.sleep(0.05)
    return None


def windows():
    return run('xdotool', 'search', '--onlyvisible', '--name', '^Authentication Required$').split()


def shown(what):
    if not until(windows):
        say(f'{what}: no prompt')
        return False
    run('xdotool', 'windowfocus', windows()[0])   # (there's no window manager to)
    time.sleep(0.4)   # (and the helper has asked)
    return True


def gone(what):
    if not until(lambda: not windows(), 3):
        say(f'{what}: the prompt stays')


def picture():   # (what it says under the password)
    g = dict(l.split('=') for l in run('xdotool', 'getwindowgeometry', '--shell', windows()[0]).splitlines() if '=' in l)
    x, y = int(g['X']), int(g['Y'])
    return ImageGrab.grab(bbox=(x + 56, y + 160, x + 396, y + 200), xdisplay=os.environ['DISPLAY']).convert('RGB')


def white():   # (the password box, as it's drawn: its middle, white when it can be typed in)
    g = dict(l.split('=') for l in run('xdotool', 'getwindowgeometry', '--shell', windows()[0]).splitlines() if '=' in l)
    x, y = int(g['X']) + 300, int(g['Y']) + 145
    return ImageGrab.grab(bbox=(x, y, x + 1, y + 1), xdisplay=os.environ['DISPLAY']).convert('RGB').getpixel((0, 0)) == (255, 255, 255)


def type_(t):
    run('xdotool', 'type', '--delay', 30, t)
    run('xdotool', 'key', 'Return')


os.makedirs(WORK + '/home', exist_ok=True)
open(WORK + '/helper', 'w').write(HELPER % (WORK, WORK))
os.chmod(WORK + '/helper', 0o755)
open(WORK + '/helped', 'w').close()
open(WORK + '/bus.conf', 'w').write(f'<busconfig><listen>unix:path={WORK}/bus</listen><auth>EXTERNAL</auth><policy context="default"><allow send_destination="*" '
                                    'eavesdrop="true"/><allow receive_sender="*"/><allow own="*"/><allow user="*"/></policy></busconfig>')
r, w = os.pipe()
try:
    start(XSERVER, '-displayfd', str(w), '-screen', '0', '1024x768x24', '-nolisten', 'tcp', '-noreset', pass_fds=(w,), stdout=subprocess.DEVNULL)
    os.close(w)
    os.environ.update(DISPLAY=':' + os.read(r, 16).decode().strip(), DBUS_SYSTEM_BUS_ADDRESS=f'unix:path={WORK}/bus', HOME=WORK + '/home',
                      XDG_CONFIG_HOME=WORK + '/home/c', XDG_CACHE_HOME=WORK + '/home/k', LANG='en_US.UTF-8', DESKPAD_POLKIT_HELPER=WORK + '/helper')
    start('dbus-daemon', '--config-file=' + WORK + '/bus.conf', '--nofork', '--nopidfile')
    until(lambda: os.path.exists(WORK + '/bus'))
    pk = start(WORK + '/polkitd', stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1)
    heard = queue.Queue()
    threading.Thread(target=lambda: [heard.put(l.strip()) for l in pk.stdout], daemon=True).start()

    def tell(line):
        pk.stdin.write(line + '\n')

    def hears(want, what, secs=5):
        try:
            got = heard.get(timeout=secs)
        except queue.Empty:
            got = 'nothing'
        if got != want:
            say(f'{what}: polkit hears "{got}", not "{want}"')

    CANCELLED = 'org.freedesktop.PolicyKit1.Error.Cancelled'
    hears('here', 'the pretend polkit')
    agent = start(PROGS + '/deskpad-polkit', stdout=subprocess.DEVNULL)
    hears('registered', 'started')

    tell('ask one Something needs permission')
    if shown('asked'):
        type_('right one')
    hears('one ok', 'the right password')
    gone('the right password')

    tell('ask two Something else')
    if shown('asked again'):
        type_('wrong')
        time.sleep(0.8)
        if not windows():
            say('a wrong password closes the prompt')
        if not heard.empty():
            say('a wrong password: polkit hears', heard.get())
        type_('right one')
    hears('two ok', 'the right password after a wrong one')

    tell('ask three The third')
    tell('ask four The fourth')
    if shown('two at once'):
        run('xdotool', 'key', 'Escape')
    hears('three ' + CANCELLED, 'Escape')
    if shown('the one that waited'):
        type_('right one')
    hears('four ok', 'the one that waited')

    tell('ask five The fifth')
    shown('one to be called off')
    tell('stop five')
    hears('five ' + CANCELLED, 'called off by polkit')
    gone('called off by polkit')

    tell('ask off A')
    tell('ask next B')
    if shown('one to be called off, one waiting'):
        run('xdotool', 'type', '--delay', 10, 'right')
        n = len(open(WORK + '/helped').read().splitlines())
        tell('stop off')
        hears('off ' + CANCELLED, 'called off while one types')
        until(windows)
        run('xdotool', 'windowfocus', windows()[0])
        for k in 'abcdefg':   # (still for the one before, and past the first second)
            run('xdotool', 'key', k)
            time.sleep(0.2)
        type_('right one')
        time.sleep(0.3)
        got = [l for l in open(WORK + '/helped').read().splitlines()[n:] if l.startswith('said')]
        if got or not heard.empty():
            say('what was typed for the one called off answers the next:', got)
        time.sleep(1)
        if not white():
            say('the next one: its password box is drawn as if it took nothing')
        type_('right one')
    hears('next ok', 'the one that takes its place')

    tell('ask twice-1 The same words')
    if shown('two questions'):
        before = picture().tobytes()
        type_('one')
        time.sleep(0.5)
        if picture().tobytes() != before:
            say('a second question: "Checking..." stays')
        type_('two')
    hears('twice-1 ok', 'two questions')

    tell('stranger')
    hears('stranger org.freedesktop.DBus.Error.AccessDenied', 'a program that is not polkit asks')
    if windows():
        say('a program that is not polkit gets a prompt')

    tell('ask silent-1 The helper goes, a password given')
    if shown('the helper goes'):
        before = picture().tobytes()
        type_('right one')
        time.sleep(1)
        if picture().tobytes() == before:
            say('the helper goes with the password: nothing is said')
        run('xdotool', 'key', 'Escape')
    hears('silent-1 ' + CANCELLED, 'the helper goes, and Escape')

    said = {}
    for k in 'locked', 'broken':   # (each: turned down three times without a question)
        tell(f'ask {k} The same words')
        if shown(k):
            time.sleep(1)
            said[k] = picture().tobytes()
            run('xdotool', 'key', 'Escape')
        hears(f'{k} {CANCELLED}', k)
    if said.get('locked') == said.get('broken'):
        say("PAM's reason (an account that's locked) isn't shown: only that the helper couldn't be run")

    tell('ask six The sixth')
    tell('ask seven The seventh')
    shown('before polkit goes')
    tell('leave')
    gone('polkit gone')
    time.sleep(0.3)
    while not heard.empty():   # (what it answers then is nobody's)
        heard.get()
    tell('come')
    hears('registered', 'polkit back')
    tell('ask eight The eighth')
    if shown('asked by the new polkit'):
        type_('right one')
    hears('eight ok', 'the new polkit')

    if agent.poll() is not None:
        say('deskpad-polkit ended')
    lines = open(WORK + '/helped').read().splitlines()
    if any(l.split()[0] not in ('said', run('id', '-un').strip()) for l in lines):
        say('the helper was run for somebody else:', lines)
finally:
    for p in started[::-1]:
        p.terminate(), p.wait()
    for l in open(WORK + '/err').read().splitlines():
        if 'runtime error' in l or 'AddressSanitizer' in l:
            say(l)
