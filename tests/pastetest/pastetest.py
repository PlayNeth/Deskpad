#!/usr/bin/env python3
"""pastetest.py PROGRAMS FOLDER: the middle button, in a session that's running: it doesn't paste what's selected unless Mouse
Properties say so, in any program (middle.c), focused or not; the click itself, and the clipboard, are as they were. Prints
problems only."""
import os, re, subprocess, sys, time
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'harness'))
sys.dont_write_bytecode = True   # (nothing left in the source)
from place import place

PROGS, DIR = sys.argv[1:3]
CONF = os.environ['XDG_CONFIG_HOME'] + '/deskpad/deskpad.conf'
A, B = 200, 650   # (where each window is clicked)


def run(*a, **k):
    return subprocess.run([str(x) for x in a], capture_output=True, text=True, **k).stdout


def middle(x, y=260, button=2):
    run('xdotool', 'mousemove', x, y, 'click', button)
    time.sleep(0.5)


class Program:
    def __init__(self, name, *a):
        self.path = f'{DIR}/{name}.txt'
        self.p = subprocess.Popen([DIR + '/middle', name, *a], stdout=open(self.path, 'w'))
        time.sleep(0.8)
        self.at = 0

    def heard(self):   # (since it was last asked)
        l = open(self.path).read().splitlines()
        new, self.at = l[self.at:], len(l)
        return new

    def end(self):
        self.p.kill(), self.p.wait()


def expect(what, got, want):
    if got != want:
        print(f'{what}: {got}, not {want}', flush=True)


def setting(on):
    s = open(CONF).read() if os.path.exists(CONF) else ''
    s = re.sub(r'(?m)^middle_paste.*\n', '', s)
    os.makedirs(os.path.dirname(CONF), exist_ok=True)
    if on is not None:
        s = s.replace('[mouse]\n', f'[mouse]\nmiddle_paste = {on}\n', 1) if '[mouse]\n' in s else s + f'\n[mouse]\nmiddle_paste = {on}\n'
    open(CONF, 'w').write(s)
    run(PROGS + '/deskpadctl', 'reload')
    time.sleep(1)


def main():
    plain, nothing = {'press 2', 'release 2', 'got selected'}, {'press 2', 'release 2', 'got nothing'}
    for on in (None, 'true', 'false'):   # (as it comes; then turned on, and off again, with the desktop running)
        setting(on)
        want = plain if on == 'true' else nothing
        say = f'middle_paste {on}'
        into, has = Program('into', '100'), Program('has', '550', 'selected')
        middle(A)   # (the one behind: it comes to the front, too)
        expect(f'{say}, in a window behind', set(into.heard()), want)
        expect(f'{say}, the one selected in', has.heard(), [] if on == 'true' else ['lost'])
        has.end()
        has = Program('has', '550', 'selected')
        run('xdotool', 'mousemove', A, 260, 'click', 1)
        time.sleep(0.4)
        into.heard()
        middle(A)
        expect(f'{say}, in the window in front', set(into.heard()), want)
        middle(A)
        expect(f'{say}, a second time', set(into.heard()), want)
        has.end()
        has = Program('has', '550', 'selected')
        middle(B)
        got = has.heard()
        expect(f'{say}, in the window it is selected in', set(got), want if on == 'true' else want | {'lost'})
        if on != 'true' and got and got[0] != 'lost':
            print(f'{say}: the click came before the selection was let go of: {got}')
        run('xdotool', 'mousedown', 2, 'mousemove_relative', '--', -40, 0, 'mousemove_relative', '--', -40, 0, 'mouseup', 2)
        time.sleep(0.4)
        got = has.heard()
        if 'drag' not in got or 'release 2' not in got:
            print(f'{say}: a drag with the middle button does not reach the program: {got}')
        run('xdotool', 'mousemove', B, 260, 'click', 1, 'click', 3, 'click', 4)
        time.sleep(0.4)
        expect(f'{say}, the other buttons', [l for l in has.heard() if l[0] == 'p'], ['press 1', 'press 3', 'press 4'])
        # (the clipboard: nothing to do with it)
        subprocess.run(['xclip', '-selection', 'clipboard'], input=b'copied')
        has.end()
        has = Program('has', '550', 'selected')
        middle(A)
        if (c := run('timeout', '3', 'xclip', '-selection', 'clipboard', '-o')) != 'copied':
            print(f'{say}: the clipboard has {c!r} after a middle-click, not what was copied')
        into.end(), has.end()
        # (Deskpad's own Command Prompt)
        f = DIR + '/typed'
        subprocess.run(['xclip', '-selection', 'clipboard'], input=f'touch {f}'.encode())
        p = subprocess.Popen([PROGS + '/deskpad-cmd'], stderr=subprocess.DEVNULL)
        time.sleep(2)
        x, y = place()[:2]
        middle(x + 100, y + 100)
        time.sleep(0.5)
        run('xdotool', 'key', 'Return')   # (typed: bash takes the end of a line that's pasted as text)
        time.sleep(0.7)
        if os.path.exists(f) != (on == 'true'):
            print(f'{say}: a middle-click in the Command Prompt ' + ('pastes' if on != 'true' else 'does not paste'))
        if os.path.exists(f):
            os.remove(f)
        p.kill(), p.wait()
    setting(None)


main()
