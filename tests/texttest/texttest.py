#!/usr/bin/env python3
"""texttest.py PROGRAMS FOLDER XSERVER: Copy Text from Screen, used as it's meant to be, on an X server of its own, with a
pretend tesseract that writes down how it was called and what picture it got: the part dragged over is what it's given, grown,
gray, dark on light whatever it was; in the languages there are for the interface's; what it says is tidied, copied, said, and
stays; and it going wrong, taking long, being asked again, or not being there at all. The real one reads a line or two as well,
when there is one. Prints problems only."""
import glob, os, re, shutil, subprocess, sys, time
from PIL import Image, ImageDraw, ImageFont, ImageOps

PROGS, DIR, XSERVER = sys.argv[1:4]
REAL = shutil.which('tesseract')
W, H = 1024, 768
FAKE = r'''#!/usr/bin/env python3
import os, sys, time
D, a = %r, sys.argv[1:]
if '--list-langs' in a:
    langs = open(D + '/langs').read().split()
    print(f'List of available languages in "/usr/share/tessdata/" ({len(langs)}):', *langs, sep='\n')
    sys.exit()
open(D + '/calls', 'a').write(' '.join(a) + '\n')
open(D + '/picture', 'wb').write(open(a[0], 'rb').read())
print('Estimating nothing', file=sys.stderr)
time.sleep(float(open(D + '/wait').read()))
sys.stdout.buffer.write(open(D + '/text', 'rb').read())
sys.stdout.flush()
open(D + '/ended', 'a').write('.')
sys.exit(int(open(D + '/status').read()))
''' % DIR
what = ''


def say(*a):
    print(what + ':', *a, flush=True)


def run(*a, **k):
    try:
        return subprocess.run([str(x) for x in a], capture_output=True, text=True, errors='replace', timeout=20, **k).stdout
    except subprocess.TimeoutExpired:
        say(a[0], 'waited for ever')
        return ''


def until(f, secs=6):
    end = time.time() + secs
    while time.time() < end:
        got = f()
        if got:
            return got
        time.sleep(0.05)
    return None


def put(name, s):
    open(f'{DIR}/{name}', 'wb').write(s if isinstance(s, bytes) else s.encode())


def got(name):
    try:
        return open(f'{DIR}/{name}', errors='replace').read()
    except OSError:
        return ''


def clip():
    return run('xclip', '-o', '-selection', 'clipboard')


def before(s='before'):   # (something on the clipboard, and nothing written down)
    subprocess.run(['xclip', '-selection', 'clipboard'], input=s.encode(), stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    for f in 'calls', 'picture', 'ended':
        put(f, '')


def covered():   # (the editor's window, over the whole screen)
    return re.search(r'"deskpad-screenshot":.*\s%dx%d\+0\+0' % (W, H), run('xwininfo', '-root', '-tree'))


def program(*args, **env):
    return subprocess.Popen([PROGS + '/deskpad-screenshot', *args], stdout=subprocess.DEVNULL, stderr=open(DIR + '/errors', 'a'), env={**os.environ, **env})


def start(*args, **env):
    p = program(*(args or ('--text',)), **env)
    if not until(covered):
        say('it did not come up over the screen')
    time.sleep(0.3)
    return p


def drag(x0, y0, x1, y1):
    run('xdotool', 'mousemove', x0, y0, 'mousedown', 1, 'mousemove', (x0 + x1) // 2, (y0 + y1) // 2, 'mousemove', x1, y1, 'mouseup', 1)


def ended(p, secs=6):
    if until(lambda: p.poll() is not None, secs) is None:
        say('it did not end')
        p.kill()


def said():   # (what notifications were asked for since: title, body)
    return re.findall(r'uint32 0\n\s+string "[^"]*"\n\s+string "([^"]*)"\n\s+string "([^"]*)"', got('bus'))


def told(title, body=None, count=1):
    if not until(lambda: len(said()) >= count, 3) or said()[-1][0] != title or (body is not None and said()[-1][1] != body):
        say(f'{title!r}, {body!r} was to be said, not', said()[-1:])


class Desk:
    """the desktop with a picture on it, and a bus that writes down what's said"""
    def __init__(self, home):
        self.home = f'{DIR}/{home}'
        for d in 'c/deskpad', 'run':
            os.makedirs(f'{self.home}/{d}')
        os.chmod(self.home + '/run', 0o700)
        put(home + '/c/deskpad/deskpad.conf', f'[desktop]\nwallpaper = {DIR}/screen.png\nwallpaper_mode = center\nicons = false\n\n[notifications]\nlow_disk = false\n')
        r, w = os.pipe()
        self.x = subprocess.Popen([XSERVER, '-displayfd', str(w), '-screen', '0', f'{W}x{H}x24', '-nolisten', 'tcp', '-noreset'], pass_fds=(w,),
                                  stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        os.close(w)
        n = os.read(r, 16).decode().strip()
        os.environ.update(DISPLAY=':' + n, HOME=self.home, XDG_CONFIG_HOME=self.home + '/c', XDG_STATE_HOME=self.home + '/s', XDG_DATA_HOME=self.home + '/d',
                          XDG_CACHE_HOME=self.home + '/k', XDG_RUNTIME_DIR=self.home + '/run', DBUS_SESSION_BUS_ADDRESS=f'unix:path={self.home}/run/bus',
                          LANG='pt_BR.UTF-8', LANGUAGE='pt_BR', DESKPAD_LOCALEDIR=DIR,   # (its own words in English: what's said is read)
                          PATH=f'{DIR}/bin:{PROGS}:' + os.environ['PATH'])
        self.bus = subprocess.Popen(['dbus-daemon', '--session', '--nofork', '--address=' + os.environ['DBUS_SESSION_BUS_ADDRESS']],
                                    stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        until(lambda: os.path.exists(self.home + '/run/bus'))
        self.ear = subprocess.Popen(['dbus-monitor', '--session', "type='method_call',member='Notify'"], stdout=open(DIR + '/bus', 'wb'), stderr=subprocess.DEVNULL)
        run('xprop', '-root', '-f', '_DESKPAD_AUTOSTARTED', '32c', '-set', '_DESKPAD_AUTOSTARTED', '1')
        self.wm = subprocess.Popen([PROGS + '/deskpad'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True)
        time.sleep(3)

    def end(self):
        for p in self.wm, self.ear, self.bus, self.x:
            p.terminate(), p.wait()


def left():   # (of the screen, in the session's folder or /tmp)
    return glob.glob(os.environ['XDG_RUNTIME_DIR'] + '/deskpad-text*') + glob.glob('/tmp/deskpad-text*')


def picture(box, dark):   # (what tesseract was given, against what was on the screen there)
    raw = open(DIR + '/picture', 'rb').read()
    if not raw.startswith(b'P5'):
        return say('no picture of its kind:', raw[:20])
    open(DIR + '/given.pgm', 'wb').write(raw)
    im = Image.open(DIR + '/given.pgm')
    w, h = box[2] - box[0], box[3] - box[1]
    if im.size != (3 * w + 32, 3 * h + 32):
        return say('a part', (w, h), 'came as', im.size)
    was = Image.open(DIR + '/screen.png').crop(box).convert('L')
    was = ImageOps.invert(was) if dark else was
    small = im.crop((16, 16, im.width - 16, im.height - 16)).resize((w, h), Image.BOX)
    off = sum(abs(a - b) for a, b in zip(small.tobytes(), was.tobytes())) / (w * h)
    if off > 12:
        say(f'what it got is another picture than what was there ({off:.0f} off)')
    if im.getpixel((2, 2)) != was.getpixel((1, 1)) or im.getpixel((2, 2)) < 128:
        say('the margin round it is', im.getpixel((2, 2)), 'and what is written on', was.getpixel((1, 1)))


def screen():   # (light, dark, a gray in the middle, each with something on it)
    im = Image.new('RGB', (W, H), (236, 233, 216))
    d = ImageDraw.Draw(im)
    file = run('fc-match', '-f', '%{file}', 'Sans')
    font = ImageFont.truetype(file, 13)
    for y, ground, ink in (40, 'white', 'black'), (140, (10, 36, 106), 'white'), (240, (120, 120, 120), (250, 250, 250)):
        d.rectangle((40, y, 440, y + 59), fill=ground)
        d.text((52, y + 8), 'Check that the folder can be written to', fill=ink, font=font)
        d.text((52, y + 30), 'and choose another name', fill=ink, font=font)
    im.save(DIR + '/screen.png')


LIGHT, DARK, GRAY = (40, 40, 440, 100), (40, 140, 440, 200), (40, 240, 440, 300)
os.makedirs(DIR + '/bin', exist_ok=True)
put('bin/tesseract', FAKE), os.chmod(DIR + '/bin/tesseract', 0o755)
put('langs', 'eng\nosd\npor\n'), put('wait', '0'), put('status', '0')
screen()
desk = Desk('home')
try:
    # what it's given and what comes of what it says
    for what, box, dark in ('dark on light', LIGHT, 0), ('light on dark', DARK, 1), ('light on gray', GRAY, 1):
        before()
        n = len(said())
        put('text', '\n \nPrimeira linha  \nsegunda <b> & \r\n\n\n\n   terceira ção\t\n \n\f')
        p = start()
        drag(*box)
        ended(p)
        if clip() != 'Primeira linha\nsegunda <b> &\n\n   terceira ção':
            say('the clipboard has', repr(clip()))
        told('Text copied', 'Primeira linha\nsegunda &lt;b&gt; &amp;\n   terceira ção', n + 1)
        a = got('calls').split()
        if len(a) != 6 or a[1:] != ['stdout', '--dpi', '288', '-l', 'por+eng']:
            say('it was called with', a)
        picture(box, dark)
        if left():
            say('left behind:', left())

    # the languages
    for what, lang, there, want in (('Chinese', 'zh_TW', 'chi_sim chi_tra eng', 'chi_tra+eng'), ('Chinese, simplified', 'zh_CN', 'chi_sim chi_tra eng', 'chi_sim+eng'),
                                    ('German without its data', 'de', 'eng fra osd', 'eng'), ('English', 'en_GB', 'eng por', 'eng'),
                                    ('Japanese with only others', 'ja', 'deu equ fra jpn_vert osd por spa', 'deu+fra+por')):
        put('langs', there), put('text', 'x\n\f'), before()
        n = len(said())
        p = start(LANGUAGE=lang)
        drag(*LIGHT)
        ended(p)
        if got('calls').split()[-1:] != [want]:
            say('it was to read', want, 'and read', got('calls').split()[-1:])
        lacks = {'de': 'deu', 'ja': 'jpn'}.get(lang)
        told('Text copied', 'x' + (f'\nFor text in your language, install tesseract-data-{lacks}.' if lacks else ''), n + 1)
    put('langs', 'eng\npor\n')

    # nothing there, and it going wrong
    for what, text, status, title in ('no text', ' \n\n\f', 0, 'No text found'), ('an error', 'half', 1, "The text couldn't be read"):
        put('text', text), put('status', str(status)), before()
        n = len(said())
        p = start()
        drag(*LIGHT)
        ended(p)
        told(title, 'Estimating nothing' if status else None, n + 1)
        if clip() != 'before':
            say('the clipboard has', repr(clip()))
    put('status', '0')
    what = 'a lot of text'
    put('text', 'çãé\n' * 300000), before()
    p = start()
    drag(*LIGHT)
    ended(p, 10)
    c = clip()
    if len(c.encode()) > 1 << 20 or len(c) < 500000 or c.replace('çãé\n', '') not in ('çãé', ''):
        say(len(c), 'letters copied, ending in', repr(c[-6:]))

    # given up
    put('text', 'x')
    for what, how in ('Escape', ['key', 'Escape']), ('the right button', ['click', 3]):
        before()
        n = len(said())
        p = start()
        run('xdotool', 'mousemove', 200, 200, *how)
        ended(p)
        if got('calls') or clip() != 'before' or len(said()) > n:
            say('not quietly:', got('calls'), clip(), said()[n:])

    # asked again while it's reading: the first is let go of
    what = 'asked again'
    before(), put('wait', '3'), put('text', 'the first')
    p = start()
    drag(*LIGHT)
    until(lambda: got('calls'))
    q = start()
    put('wait', '0'), put('text', 'the second')
    ended(p, 1)
    drag(*DARK)
    ended(q)
    time.sleep(3)
    if clip() != 'the second' or got('calls').count('\n') != 2 or got('ended') != '.':
        say('there is', repr(clip()), 'after', got('calls').count('\n'), 'readings,', len(got('ended')), 'of them to their end')

    # by its hot key, held down as it comes up; a click takes a window (here: the desktop, all of the screen)
    what = 'the hot key'
    before(), put('text', 'by the key')
    run('xdotool', 'mousemove', 600, 500, 'keydown', 'super', 'keydown', 'shift', 'keydown', 't')
    if not until(covered):
        say('it brought nothing up')
    time.sleep(1.5)
    run('xdotool', 'keyup', 't', 'keyup', 'shift', 'keyup', 'super')
    time.sleep(0.3)
    run('xdotool', 'click', 1)
    if not until(lambda: clip() == 'by the key'):
        say('the clipboard has', repr(clip()))
    time.sleep(0.5)
    if got('calls').count('\n') != 1 or covered():
        say(got('calls').count('\n'), 'readings', covered() and 'and it is still there')
    if not got('picture').startswith('P5\n%d %d\n' % (3 * W + 32, 3 * H + 32)):
        say('the picture was', got('picture')[:14])

    # from the editor: its key; and from its window, closed before it's read
    what = 'the editor'
    before(), put('text', 'from the editor')
    p = start('--region')
    drag(*DARK)
    run('xdotool', 'key', 'ctrl+t')
    ended(p)
    if clip() != 'from the editor':
        say('the clipboard has', repr(clip()))
    picture(DARK, 1)
    what = 'the window'
    before(), put('text', 'from the window'), put('wait', '1.5')
    p = program()
    if not until(lambda: 'Screenshot' in run('xdotool', 'getactivewindow', 'getwindowname')):
        say('it did not come up')
    time.sleep(0.4)
    run('xdotool', 'key', 'Return')
    until(covered), time.sleep(0.3)
    drag(*LIGHT)
    run('xdotool', 'key', 'ctrl+t')
    until(lambda: got('calls')), time.sleep(0.4)
    run('xdotool', 'key', 'Escape')
    ended(p)
    if clip() != 'from the window':
        say('closed as it was read, the clipboard has', repr(clip()))
    put('wait', '0')

    # nothing to read with
    for what in 'no data', 'no tesseract':
        put('langs', 'osd\n'), before()
        if what == 'no tesseract':
            os.remove(DIR + '/bin/tesseract')
            path = f'{DIR}/some'   # (a PATH with nothing but itself, so that a real one isn't found)
            os.makedirs(path), os.symlink(PROGS + '/deskpad-screenshot', path + '/deskpad-screenshot')
        else:
            path = os.environ['PATH']
        for args in ['--text'], ['--region']:
            if args == ['--region']:
                p = start(*args, PATH=path)
                drag(*LIGHT)
                run('xdotool', 'key', 'ctrl+t')
                ended(p)
            else:
                p = program(*args, PATH=path)
            w = until(lambda: re.search(r'\("deskpad-copytext" "Deskpad"\)\s+(\d+)x(\d+)', run('xwininfo', '-root', '-tree')))
            time.sleep(0.3)
            if not w or int(w[1]) < 200:
                say(args[0], 'nothing says so')
            if covered():
                say(args[0], 'a part of the screen is asked for all the same')
            run('xdotool', 'key', 'Return')
            if not until(lambda: 'deskpad-copytext' not in run('xwininfo', '-root', '-tree'), 3):
                say(args[0], 'what says so does not close')
            ended(p)
        if got('calls') or clip() != 'before':
            say('there is', got('calls'), clip())

    # the real one
    what = 'the real tesseract'
    if REAL and 'eng' in run(REAL, '--list-langs').split():
        for box in LIGHT, DARK, GRAY:
            before()
            p = start(LANGUAGE='en')
            drag(*box)
            ended(p, 60)
            if clip().split() != 'Check that the folder can be written to and choose another name'.split():
                say('it read', repr(clip()))
    what = 'at the end'
    if left():
        say('left behind:', left())
    for l in re.findall('.*(?:ERROR: |runtime error).*', got('errors')):   # (a sanitized build's)
        say(l)
finally:
    desk.end()
