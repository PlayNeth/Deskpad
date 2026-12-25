#!/usr/bin/env python3
"""emojitest.py PROGRAMS FOLDER: Emoji, in a session that's running: opened by its keys over a program that says what's typed in it
(typed.c), an emoji found and chosen, by the keys and by a click, gets there whole and alone, once; copied, it outlives the window; the keyboard's as it was after; and it goes when it
should. Prints problems only."""
import os, re, subprocess, sys, time

PROGS, DIR = sys.argv[1:3]
os.environ.update(PATH=PROGS + ':' + os.environ['PATH'], DESKPAD_EMOJIDIR=PROGS + '/data/emoji')
STATE = (os.environ.get('XDG_STATE_HOME') or os.environ['HOME'] + '/.local/state') + '/deskpad/emoji'
HEART, WAVE, FAMILY, FLAG = '\u2764\ufe0f', '\U0001f44b', '\U0001f469\u200d\U0001f680', '\U0001f1e7\U0001f1f7'


def run(*a):
    return subprocess.run([str(x) for x in a], capture_output=True, text=True, errors='replace').stdout


def until(what, secs=5):
    t = time.time() + secs
    while time.time() < t:
        got = what()
        if got:
            return got
        time.sleep(0.05)


def there():
    return run('xdotool', 'search', '--onlyvisible', '--classname', 'deskpad-emoji').split()


def key(*k):
    run('xdotool', 'key', '--delay', '40', *k)


def heard():
    new = open(DIR + '/typed.txt', errors='replace').read()[heard.at:]
    heard.at += len(new)
    return new.replace('\n', '')


heard.at = 0


def show(what):
    key('super+period')
    w = until(there)
    if not w:
        print(f'{what}: Emoji did not open')
    time.sleep(0.5)
    return w and w[0]


def pick(what, words, want, *keys):
    show(what)
    if words:
        run('xdotool', 'type', '--delay', '30', words)
        time.sleep(0.3)
    key(*keys, 'Return')
    if not until(lambda: not there(), 3):
        run('import', '-window', 'root', f'{DIR}/{what.replace(" ", "-")}.png')
        print(f'{what}: Emoji is still there')
    time.sleep(1)
    got = heard()
    if got != want:
        print(f'{what}: {got!r} was typed, not {want!r}')


def tone(n):
    lines = open(STATE).read().split('\n')
    open(STATE, 'w').write('\n'.join([f'tone {n}'] + lines[1:]))


p = subprocess.Popen([DIR + '/typed'], stdout=open(DIR + '/typed.txt', 'w'))
time.sleep(1)
run('xdotool', 'mousemove', 420, 200)
before = run('xmodmap', '-pke')
pick('by its name', 'coracao vermelho', HEART)
pick('by its name in English', 'waving hand', WAVE)
pick('one of several characters', 'mulher astronauta', FAMILY)
pick('a flag', 'bandeira brasil', FLAG)
tone(3)
pick('in a skin tone', 'waving hand', WAVE + '\U0001f3fd')
pick('one of several, in a skin tone', 'mulher astronauta', '\U0001f469\U0001f3fd\u200d\U0001f680')
tone(0)
key('Caps_Lock')
pick('with Caps Lock on', 'WAVING HAND', WAVE)
key('Caps_Lock')
heard()
if open(STATE).read().split('\n')[1:3] != [WAVE, FAMILY.replace('\U0001f469', '\U0001f469\U0001f3fd')]:
    print('the lately used:', open(STATE).read().split('\n'))
pick('the last one again', '', WAVE)
# (Enter held a while: nothing of it for the program; and a click)
show('Enter held')
run('xdotool', 'type', 'waving hand')
time.sleep(0.3)
run('xdotool', 'keydown', 'Return', 'sleep', '0.6', 'keyup', 'Return')
time.sleep(1.2)
if (got := heard()) != WAVE:
    print(f'Enter held: {got!r} was typed')
w = show('a click')
x, y = (int(v) for v in re.findall(r'Absolute upper-left [XY]: +(-?\d+)', run('xwininfo', '-id', w)))
run('xdotool', 'type', 'waving hand')
time.sleep(0.3)
run('xdotool', 'mousemove', x + 25, y + 85, 'click', 1)
time.sleep(1.3)
if (got := heard()) != WAVE:
    print(f'a click: {got!r} was typed')
time.sleep(1.5)
if run('xmodmap', '-pke') != before:
    print('the keyboard is not as it was before')
# (it goes: its keys again, Escape, a click elsewhere; and nothing's typed)
show('its keys again')
key('super+period')
if not until(lambda: not there(), 3):
    print('its keys pressed again: it is still there')
show('Escape')
key('Escape')
if not until(lambda: not there(), 3):
    print('Escape: it is still there')
show('a click elsewhere')
run('xdotool', 'mousemove', 80, 100, 'click', 1)
if not until(lambda: not there(), 3):
    print('a click elsewhere: it is still there')
key('a')
time.sleep(0.4)
if (got := heard()) != 'a':
    print(f'gone, and {got!r} is typed, not "a"')
# (the pointer where it's about to be: it's not taken for the keyboard going elsewhere; and Win+V, the same, with no window open)
p.send_signal(19)
run('xdotool', 'mousemove', 900, 700)
key('super+d')
time.sleep(0.6)
show('under the pointer')
time.sleep(0.6)
if not there():
    print('under the pointer: it went by itself')
key('Escape')
time.sleep(0.4)
clip = subprocess.Popen([PROGS + '/deskpad-clipboard'], stderr=subprocess.DEVNULL)
time.sleep(1)
key('super+v')
time.sleep(1.2)
if not run('xdotool', 'search', '--onlyvisible', '--classname', 'deskpad-clipboard').split():
    print('Win+V, under the pointer: it went by itself')
key('Escape')
clip.kill(), clip.wait()
p.send_signal(18)
run('xdotool', 'mousemove', 80, 100)
key('super+d')
time.sleep(0.6)
run('xdotool', 'click', 1)
time.sleep(0.4)
heard()
# (nothing found: Enter does nothing)
show('nothing found')
run('xdotool', 'type', 'zzzzzz')
key('Return')
time.sleep(0.5)
if not there():
    print('nothing found, and Enter closed it')
key('Escape', 'Escape')
time.sleep(0.5)
if (got := heard()):
    print(f'nothing found, and {got!r} was typed')
# (copied, and closed: it can still be pasted)
show('copied')
run('xdotool', 'type', 'waving hand')
time.sleep(0.3)
key('ctrl+c', 'Escape', 'Escape')
until(lambda: not there(), 3)
time.sleep(0.5)
if (got := run('xclip', '-o', '-selection', 'clipboard')) != WAVE:
    print(f'copied, and closed: the clipboard has {got!r}')
# (two monitors: it's whole on the one the pointer's on)
run('xrandr', '--setmonitor', 'one', '512/135x768/203+0+0', 'screen')
run('xrandr', '--setmonitor', 'two', '512/135x768/203+512+0', 'none')
if '512' in run('xrandr', '--listmonitors'):
    run('xdotool', 'mousemove', 400, 200)
    w = show('two monitors')
    x, wide = (int(v) for v in re.findall(r'(?:Absolute upper-left X|Width): +(-?\d+)', run('xwininfo', '-id', w)))
    if x + wide > 512:
        print(f'two monitors: it goes from {x} to {x + wide}, over both')
    key('Escape')
run('xrandr', '--delmonitor', 'one')
run('xrandr', '--delmonitor', 'two')
p.kill(), p.wait()
