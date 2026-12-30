#!/usr/bin/env python3
"""fonttest.py PROGRAMS WORK XSERVER: the Fonts folder, on an X server of its own with fonts made for it (makefont.py): a family
to a row in its own letters, its styles and the words typed written in each, those asked for, one shown, and the user's own
installed and deleted, and the system's not. Prints problems only."""
import os, shutil, subprocess, sys, time

sys.dont_write_bytecode = True
from makefont import font
from PIL import ImageGrab

PROGS, WORK, XSERVER = sys.argv[1:4]
SYS, HOME = WORK + '/fonts', WORK + '/home'
MINE = HOME + '/d/fonts'
started = []


def say(*a):
    print(*a, flush=True)


def run(*a):
    return subprocess.run([str(x) for x in a], capture_output=True, text=True, errors='replace').stdout


def until(what, secs=6):
    end = time.time() + secs
    while time.time() < end:
        if (got := what()):
            return got
        time.sleep(0.05)


def windows():   # (title: where it is)
    out = {}
    for w in run('xdotool', 'search', '--onlyvisible', '--classname', 'deskpad-fonts').split():
        g = dict(l.split('=') for l in run('xdotool', 'getwindowgeometry', '--shell', w).split() if '=' in l)
        if g:
            out.setdefault(run('xdotool', 'getwindowname', w).strip(), (w,) + tuple(int(g[k]) for k in ('X', 'Y', 'WIDTH', 'HEIGHT')))
    return out


def key(*k):
    run('xdotool', 'key', *k)
    time.sleep(0.25)


def focus(w):   # (there's no window manager to give it)
    run('xdotool', 'windowfocus', w, 'sleep', '0.1')


def click(x, y, b=1, times=1):
    run('xdotool', 'mousemove', AT[0] + x, AT[1] + y, 'sleep', '0.05', 'click', '--repeat', times, '--delay', 80, b)
    time.sleep(0.35)


def ink(x, y, w, h):   # (how far down and how wide what's written there goes)
    im = ImageGrab.grab((AT[0] + x, AT[1] + y, AT[0] + x + w, AT[1] + y + h), xdisplay=os.environ['DISPLAY']).convert('L')
    paper = im.getpixel((0, 0))
    box = im.point(lambda v: 255 if abs(v - paper) > 60 else 0).getbbox()
    return box or (0, 0, 0, 0)


def shows(what, want):   # (double-clicked or opened: one with that name, and it's closed)
    got = until(lambda: [t for t in windows() if t not in ('Fonts', '')])
    if not got or got[0] != want:
        say(f'{what}: "{got and got[0]}" opened, not "{want}"')
    if got:
        focus(windows()[got[0]][0])
        key('Escape')
        until(lambda: len(windows()) == 1)
        focus(MAIN)


def find(t):
    key('ctrl+f', 'ctrl+a')
    run('xdotool', 'type', '--delay', '5', t)
    time.sleep(0.3)


def message(answer):   # (a question or a message, answered; 1: there was one)
    others = lambda: [w for w in run('xdotool', 'search', '--onlyvisible', '--name', '^Fonts$').split() if w != MAIN]
    got = until(others, 3)
    if got:
        focus(got[0])
        key(answer)
        until(lambda: not others(), 3)
        focus(MAIN)
    return bool(got)


# ---------- the fonts there are ----------
os.makedirs(SYS)
os.makedirs(MINE)
real = run('fc-match', '-f', '%{file}', 'sans')
shutil.copy(real, SYS + '/' + os.path.basename(real))   # (for the program's own words)
font(SYS + '/a1.ttf', 'Aaa Test', 'Regular')
font(SYS + '/a2.ttf', 'Aaa Test', 'Bold', 700, tall=300)   # (told apart by how tall they are)
font(SYS + '/a3.ttf', 'Aaa Test', 'Italic')
os.makedirs(SYS + '/again')
font(SYS + '/again/a1.otf', 'Aaa Test', 'Regular')   # (the same style in two files: one row)
font(SYS + '/m.ttf', 'Aab Mono', 'Regular', wide=lambda c: 600)
font(SYS + '/s.ttf', 'Aac Signs', 'Regular', letters=range(0x2701, 0x2720))
font(MINE + '/mine1.ttf', 'Aad Mine', 'Regular')
font(MINE + '/mine2.ttf', 'Aad Mine', 'Bold', 700)
font(MINE + '/one1.ttf', 'Aae One', 'Regular')
font(MINE + '/one2.ttf', 'Aae One', 'Bold', 700)
font(WORK + '/new.ttf', 'Aaf New', 'Regular')
open(WORK + '/fonts.conf', 'w').write(f'<?xml version="1.0"?><!DOCTYPE fontconfig SYSTEM "fonts.dtd"><fontconfig><dir>{SYS}</dir>'
                                      f'<dir>{MINE}</dir><cachedir>{WORK}/cache</cachedir></fontconfig>')
r, w = os.pipe()
started.append(subprocess.Popen([XSERVER, '-displayfd', str(w), '-screen', '0', '1024x768x24', '-nolisten', 'tcp', '-noreset'],
                                pass_fds=(w,), stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL))
os.close(w)
os.environ.update(DISPLAY=':' + os.read(r, 16).decode().strip(), HOME=HOME, XDG_CONFIG_HOME=HOME + '/c', XDG_DATA_HOME=HOME + '/d',
                  XDG_CACHE_HOME=HOME + '/k', FONTCONFIG_FILE=WORK + '/fonts.conf', LANG='en_US.UTF-8', LANGUAGE='en')
for k in 'LC_ALL', 'LC_MESSAGES':
    os.environ.pop(k, None)


def begin(*a):
    p = subprocess.Popen([PROGS + '/deskpad-fonts', *a], stdout=subprocess.DEVNULL, stderr=open(WORK + '/err', 'a'))
    started.append(p)
    return p


try:
    p = begin()
    g = until(lambda: windows().get('Fonts'))
    if not g:
        sys.exit(say('the window did not open') or 1)
    MAIN, AT, W, H = g[0], g[1:3], g[3], g[4]
    focus(MAIN)
    time.sleep(0.4)
    L, ROW, R, TITLE, ST = 60, 58, 8 + W * 45 // 100 + 8, 54, 27   # (the lists: 58 down, the rows 31 high; the styles past the title)
    row = lambda i: ROW + 31 * i + 15
    style = lambda i: ROW + TITLE + ST * i + 13
    SAMPLE = R + 2 + 10 + 78 + 8

    # ---------- the rows ----------
    # in the families' own letters: blocks, all of one height (the signs' name is written in the program's)
    for i, own in (0, 1), (1, 1), (2, 0), (3, 1):
        x0, y0, x1, y1 = ink(12, ROW + 31 * i + 2, 90, 27)
        if (y1 - y0 in (12, 13)) != bool(own):
            say(f'row {i}: letters {y1 - y0} high, own {own}')
    for i, tall in (0, 12), (1, 12), (2, 5):   # (by weight and slant: Regular, Italic, Bold)
        x0, y0, x1, y1 = ink(SAMPLE, ROW + TITLE + ST * i + 2, 150, 23)
        if abs(y1 - y0 - tall) > 1:
            say(f'style {i}: its sample is {y1 - y0} high, not {tall}')
    if any(ink(SAMPLE, ROW + TITLE + ST * 3 + 2, 150, 20)):
        say('a fourth style: the same one said twice')

    # ---------- one shown ----------
    click(L, row(0), times=2)
    shows('double-click on the family', 'Aaa Test Regular')
    click(SAMPLE, style(2), times=2)
    shows('double-click on a style', 'Aaa Test Bold')
    click(L, row(1))
    key('Return')
    shows('Enter on the next', 'Aab Mono Regular')

    click(L, row(0))
    run('xdotool', 'type', '--delay', '20', 'aab')   # (its first letters)
    time.sleep(0.3)
    key('Return')
    shows('typed to', 'Aab Mono Regular')
    key('shift+F10')
    key('Down', 'Return')   # (its menu's first: Open)
    shows('from its menu, by the keyboard', 'Aab Mono Regular')

    # ---------- the words typed ----------
    foot = H - 26 - 4 - 23 - 8 - 21 + 10   # (Text:, over the buttons)
    before = ink(SAMPLE, style(0) - 11, 150, 23)
    click(W - 60, foot)
    key('ctrl+a')
    run('xdotool', 'type', 'abc')
    time.sleep(0.4)
    after = ink(SAMPLE, style(0) - 11, 150, 23)
    if not 25 < after[2] - after[0] < 35 or after == before:
        say('the sample typed:', before, after)

    # ---------- those asked for ----------
    find('mine')
    key('Tab', 'Tab')   # (past Show, to the list)
    key('Return')
    shows('found by its name', 'Aad Mine Regular')
    find('zzz')
    key('Delete')
    find('')
    find('MONO')
    click(L, row(0), times=2)
    shows('whatever its capitals', 'Aab Mono Regular')
    find(' ')
    key('BackSpace')

    # ---------- the system's stay; the user's own go ----------
    files = lambda d: sorted(f for _, _, fs in os.walk(d) for f in fs)
    there = files(SYS)
    click(L, row(0))
    key('Delete')
    if not message('Return'):
        say("nothing said about deleting one of the system's")
    if files(SYS) != there:
        say("the system's fonts:", files(SYS))
    click(L, row(3))
    key('Delete')
    message('Escape')
    if len(files(MINE)) != 4:
        say('deleted, though No was said:', files(MINE))
    key('Delete')
    message('Return') or say('not asked before a family is deleted')
    if not until(lambda: files(MINE) == ['one1.ttf', 'one2.ttf'], 2):
        say('the family deleted leaves', files(MINE))
    time.sleep(0.5)
    click(L, row(3))   # (the next has moved up: one of its styles alone)
    click(SAMPLE, style(1))
    key('Delete')
    message('Return')
    if not until(lambda: files(MINE) == ['one1.ttf'], 2):
        say('the style deleted leaves', files(MINE))

    # ---------- one that comes from elsewhere, and one installed ----------
    # (in the very second the folder was last looked at, as far as its time says)
    while not 0.03 < time.time() % 1 < 0.13:   # (files' times are a few ms behind the clock: not at the second's very start)
        time.sleep(0.01)
    os.utime(MINE)
    then = os.stat(MINE).st_mtime_ns
    key('F5')
    time.sleep(0.3)
    font(MINE + '/late.ttf', 'Aaaa First', 'Regular')
    os.utime(MINE, ns=(then, then))
    key('F5')
    time.sleep(0.6)
    find('aaaa')
    click(L, row(0), times=2)
    shows('one that came in the same second, after F5', 'Aaaa First Regular')
    p.terminate()
    p.wait()
    p = begin(WORK + '/new.ttf')
    g = until(lambda: windows().get('Aaf New Regular'))
    if not g:
        say('a font file given to it is not shown')
    else:
        AT = g[1:3]
        time.sleep(0.3)
        click(96 + 40, 8 + 11)   # (Install)
        if not until(lambda: 'new.ttf' in files(MINE), 3):
            say('the font shown is not installed:', files(MINE))
        elif open(MINE + '/new.ttf', 'rb').read() != open(WORK + '/new.ttf', 'rb').read():
            say('the font installed is not the same')
    if p.poll() is not None:
        say('the program ended:', p.returncode)
    p.terminate()
    p.wait()
    p = begin(SYS + '/again/a1.otf')   # (the other file of a style)
    if (g := until(lambda: windows().get('Aaa Test Regular'))):
        AT = g[1:3]
        time.sleep(0.3)
        click(96 + 40, 8 + 11)
        if 'a1.otf' in files(MINE):
            say('one that is there already is installed again')
finally:
    for q in reversed(started):
        q.terminate()
        q.wait()
err = open(WORK + '/err').read()
if 'Sanitizer' in err or 'runtime error' in err:
    say(err[-1500:])
