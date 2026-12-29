#!/usr/bin/env python3
"""pkgtest.py PROGRAMS FOLDER XSERVER: Add/Remove Programs' Add New Programs, on an X server of its own, with a pacman and a
yay that only say what they're told to (neither the machine's packages nor the network are touched): every package listed, a
group's, all of them again; the list narrowed down at each letter, by every word, in names and in what they do; the AUR asked
once what's typed is done, not at each letter, and an answer to something no longer typed left out; several ticked, in more than
one search, and put in together, the AUR's build scripts read first; several taken out together, and a set of programs going by
its package's name. Prints problems only."""
import os, subprocess, sys, time
from PIL import ImageGrab

PROGS, DIR, XSERVER = sys.argv[1:4]
PACKAGES = [('extra', 'vlc', 'A multimedia player and framework'), ('extra', 'mpv', 'A media player with a simple look'),
            ('core', 'bash', 'The GNU shell'), ('extra', 'gimp', 'Edits pictures'), ('extra', 'audacious', 'A lightweight audio player'),
            ('extra', 'gtk4', 'A toolkit for windows'), ('extra', 'krita', 'Paints pictures'), ('extra', 'libmedia++', 'Reads audio and video')]
GROUPS = {'pictures': ['gimp', 'krita'], 'shells': ['bash']}
FAKE = r'''#!/usr/bin/env python3
import sys, time
P, G = %r, %r
a = sys.argv[1:]
open(%r, 'a').write('pacman ' + ' '.join(a) + '\n')
if a[0] == '-Ss':
    print(''.join(f'{r}/{n} 1.0-1\n    {d}\n' for r, n, d in P), end='')
elif a[0] == '-Sg':
    for g in a[2:] or G:
        print('\n'.join(f'{g} {n}' for n in G[g]) if a[2:] else g)
elif a[0] == '-Si':
    print(''.join(f'Repository      : {r}\nName            : {n}\nVersion         : 1.0-1\nDescription     : {d}\n\n' for r, n, d in P if n in a[2:]), end='')
elif a[0] == '-Sp':
    print('x 1000')
elif a[0] == '-Rnsp':
    print('\n'.join(a[4:] + ['libonly']))
'''
YAY = r'''#!/usr/bin/env python3
import sys, time
open(%r, 'a').write('yay ' + ' '.join(sys.argv[1:]) + '\n')
if sys.argv[1] in ('-Gp', '-S'):
    print('pkgname=' + sys.argv[-1])
    sys.exit()
time.sleep(1)
w = sys.argv[3]
print(f'aur/{w}-git 2-1 (+12 0.50)\n    From the AUR\naur/{w}-bin 2-1 (+3 0.10)\n    From the AUR')
'''


def say(*a):
    print(*a, flush=True)


def run(*a):
    return subprocess.run([str(x) for x in a], capture_output=True, text=True, errors='replace').stdout


def rows():   # (how many the list shows: each with its icon at the left, 24 pixels a row, the first chosen by nobody)
    im = ImageGrab.grab(bbox=(AT[0] + 128, AT[1] + 38, AT[0] + 144, AT[1] + 38 + 24 * 15), xdisplay=os.environ['DISPLAY']).convert('RGB')
    return sum(any(im.getpixel((x, y)) != (255, 255, 255) for x in range(16) for y in range(k * 24 + 4, k * 24 + 20)) for k in range(15))


def shows(n, what, secs=3):
    end = time.time() + secs
    while time.time() < end:
        got = rows()
        if got == n:
            time.sleep(0.15)   # (and stays so)
            if rows() == n:
                return
        time.sleep(0.05)
    say(f'{what}: {got} packages, not {n}')


def asked():
    return [l for l in open(LOG).read().splitlines() if l.startswith('yay')]


def type_(t, wait=60):
    run('xdotool', 'type', '--delay', wait, t)


def click(x, y):
    run('xdotool', 'mousemove', AT[0] + x, AT[1] + y, 'click', 1)


LOG = DIR + '/log'
open(LOG, 'w').close()
os.makedirs(DIR + '/bin'), os.makedirs(DIR + '/c/deskpad')
open(DIR + '/bin/pacman', 'w').write(FAKE % (PACKAGES, GROUPS, LOG))
open(DIR + '/bin/yay', 'w').write(YAY % LOG)
open(DIR + '/bin/pkexec', 'w').write('#!/bin/sh\nexec "$@"\n')
open(DIR + '/bin/deskpad-packages-helper', 'w').write(f'#!/bin/sh\necho "helper $*" >> {LOG}\n')   # (nothing's changed: it's written down)
for p in 'pacman', 'yay', 'pkexec', 'deskpad-packages-helper':
    os.chmod(f'{DIR}/bin/{p}', 0o755)
open(DIR + '/c/deskpad/programs.conf', 'w').write('[programs]\nsearch_aur = false\n')
os.makedirs(DIR + '/d/applications')   # (what's installed: a set of programs, and two)
for name, has in ('suite', 'abcde'), ('viewer', 'v'), ('zipper', 'z'):
    d = f'{DIR}/root/var/lib/pacman/local/{name}-1.0-1'
    os.makedirs(d)
    open(d + '/desc', 'w').write(f'%NAME%\n{name}\n\n%VERSION%\n1.0-1\n\n%DESC%\nSomething\n\n%SIZE%\n1000\n')
    open(d + '/files', 'w').write('%FILES%\n' + ''.join(f'usr/share/applications/{f}.desktop\n' for f in has))
    for f in has:
        open(f'{DIR}/d/applications/{f}.desktop', 'w').write(f'[Desktop Entry]\nType=Application\nName=A program, {f}\nExec={f}\n')
r, w = os.pipe()
x = subprocess.Popen([XSERVER, '-displayfd', str(w), '-screen', '0', '1024x768x24', '-nolisten', 'tcp', '-noreset'], pass_fds=(w,),
                     stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
os.close(w)
os.environ.update(DISPLAY=':' + os.read(r, 16).decode().strip(), HOME=DIR, XDG_CONFIG_HOME=DIR + '/c', XDG_CACHE_HOME=DIR + '/k', XDG_DATA_HOME=DIR + '/d',
                  PATH=DIR + '/bin:' + os.environ['PATH'], LANG='en_US.UTF-8', DESKPAD_SYSROOT=DIR + '/root', DESKPAD_HELPER_DIR=DIR + '/bin')
p = subprocess.Popen([PROGS + '/deskpad-programs', 'add'], stdout=subprocess.DEVNULL, stderr=open(DIR + '/err', 'w'))
try:
    AT = None
    end = time.time() + 10
    while not AT and time.time() < end:
        for i in run('xdotool', 'search', '--onlyvisible', '--name', 'Add/Remove Programs').split():
            g = dict(l.split('=') for l in run('xdotool', 'getwindowgeometry', '--shell', i).splitlines() if '=' in l)
            AT = int(g['X']), int(g['Y'])
        time.sleep(0.1)
    if not AT:
        sys.exit(say('the window did not open') or 1)
    n = len(PACKAGES)
    shows(n, 'opened')
    click(650, 57 + 10 + 20 + 10)   # (the first group, under All packages)
    shows(2, "a group's")
    click(650, 57 + 10)
    shows(n, 'All packages after it')
    click(650, 57 + 10 + 20 + 10)
    shows(2, 'the group again')
    click(300, 18)
    type_('p')   # (vlc and mpv in what they do; gimp, krita...: every one with a p in it)
    shows(sum('p' in (a + b).lower() for _, a, b in PACKAGES), 'a letter typed in a group')
    type_('layer')
    shows(3, '"player"')
    type_(' AUD')
    shows(1, '"player AUD"')
    run('xdotool', 'key', '--delay', 40, '--repeat', 10, 'BackSpace')
    shows(n, 'all of it erased')
    type_('++')   # (nothing's a sign of its own: a + is a +)
    shows(1, '"++"')
    type_('zz')
    shows(0, 'something there is none of')
    click(650, 57 + 10)
    shows(n, 'All packages after a search')
    if asked():
        say('the AUR was asked, and not to be:', asked())
    click(640, 18)   # (Search the AUR)
    click(300, 18)
    type_('gimp')
    shows(3, 'gimp and the AUR\'s two', 5)
    if len(asked()) != 1:
        say('typed once, the AUR was asked', asked())
    type_('x')
    time.sleep(0.9)
    type_('y')   # (while the AUR's being asked for gimpx)
    time.sleep(0.5)
    shows(0, 'an answer to something else came in', 1)
    shows(2, 'what the AUR has of the last one', 5)
    if not asked() or not asked()[-1].endswith(' gimpxy'):
        say('the AUR was asked', asked())
    # several ticked, found in two searches, one of them the AUR's
    def look(t):
        click(300, 18)
        run('xdotool', 'key', 'ctrl+a', 'BackSpace')
        type_(t)
        shows(3, t, 6)

    def tick(i):
        click(134, 38 + 24 * i + 12)
        time.sleep(0.2)

    def window(name):
        end = time.time() + 6
        while time.time() < end:
            for i in run('xdotool', 'search', '--onlyvisible', '--name', name).split():
                g = dict(l.split('=') for l in run('xdotool', 'getwindowgeometry', '--shell', i).splitlines() if '=' in l)
                if (g.get('WIDTH'), g.get('HEIGHT')) != ('760', '520'):
                    return [int(g[k]) for k in ('X', 'Y', 'WIDTH', 'HEIGHT')]
            time.sleep(0.1)
        say(f'"{name}" does not come')

    def did(*want):
        end = time.time() + 6
        while time.time() < end:
            got = [l for l in open(LOG).read().splitlines() if l.startswith('helper') or l.startswith('yay -S ')]
            if len(got) >= len(want):
                break
            time.sleep(0.1)
        if len(got) != len(want) or any(not g.startswith(a) or not g.endswith(b) for g, (a, b) in zip(got, want)):
            say('done:', got)

    look('gimp')
    tick(0), tick(1), tick(2), tick(2)   # (gimp, gimp-bin; gimp-git and not)
    look('krita')
    tick(0)
    click(500, 484)
    if (g := window('^Add/Remove Programs$')):   # (its question; the keys go where the pointer is: there's no window manager)
        run('xdotool', 'mousemove', g[0] + 20, g[1] + 20, 'sleep', '0.4', 'key', 'Return')
        g = window('from the AUR')
        time.sleep(0.8)
        if any('helper' in l for l in open(LOG)):
            say('it began before the build script was read')
        if g:
            run('xdotool', 'mousemove', g[0] + g[2] - 130, g[1] + g[3] - 23, 'click', 1)
        did(('helper install ', 'gimp krita'), ('yay -S --aur ', ' -- gimp-bin'))
    time.sleep(0.5)
    if (g := window('Installing Programs')):   # (what showed it, closed)
        run('xdotool', 'mousemove', g[0] + g[2] - 50, g[1] + g[3] - 23, 'click', 1)

    # two taken out, one of them the set, which comes after "A program, v"
    open(LOG, 'w').close()
    time.sleep(0.5)
    click(60, 50)
    time.sleep(0.8)
    tick(0), tick(2)
    click(710, 484)
    if (g := window('^Add/Remove Programs$')):   # (its question; the keys go where the pointer is: there's no window manager)
        run('xdotool', 'mousemove', g[0] + 20, g[1] + 20, 'sleep', '0.4', 'key', 'Return')
        did(('helper remove ', 'viewer suite'))
    if p.poll() is not None:
        say('the program ended')
finally:
    p.terminate(), p.wait()
    x.terminate(), x.wait()
    for l in open(DIR + '/err').read().splitlines()[:20]:
        if 'runtime error' in l or 'AddressSanitizer' in l:
            say(l)
