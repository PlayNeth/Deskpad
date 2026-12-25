#!/usr/bin/env python3
"""libtest.py PLAIN INST DIR XSERVER: the programs with the library most of them share (libdeskpad.so): how they're linked; the
library missing, broken or an older one; replaced while they run, as an update does; and many of them started at once.
PLAIN is a build, INST what "make install" made of it; all's done to copies in DIR. Prints problems only."""
import glob, os, random, re, shutil, signal, subprocess, sys, time

PLAIN, INST, DIR, XSERVER = sys.argv[1:5]
ALONE = ('deskpad', 'deskpad-lock', 'deskpad-greeter', 'deskpad-cmd')   # these must start whatever has become of the library
OPEN = 'calc notepad charmap clock paint write sheet show programs taskmgr sysinfo explorer control help fonts'.split()
random.seed(41)


def say(*a):
    print(*a, flush=True)


def out(*cmd):   # (in English, whatever the machine speaks: readelf and ldd translate what's looked for here)
    return subprocess.run(cmd, capture_output=True, text=True, errors='replace', env=dict(os.environ, LC_ALL='C', LANGUAGE='')).stdout


def elf(p):
    with open(p, 'rb') as f:
        return f.read(4) == b'\x7fELF'


# ---------- a copy, in another place than it was installed to ----------
TREE = DIR + '/moved here'
shutil.copytree(INST + '/usr/bin', TREE + '/bin', symlinks=True)
shutil.copytree(INST + '/usr/lib/deskpad', TREE + '/lib/deskpad', symlinks=True)
BIN, LIB = TREE + '/bin', TREE + '/lib/deskpad/libdeskpad.so'
progs = sorted(p for p in glob.glob(BIN + '/*') + glob.glob(TREE + '/lib/deskpad/*')
               if os.path.isfile(p) and not os.path.islink(p) and not p.endswith('.so') and elf(p))
users = []
for p in progs:
    # (the one installed on this machine is out of their reach: the last of the places they look in is spoilt)
    b = open(p, 'rb').read()
    n = re.sub(rb'(\$ORIGIN:\$ORIGIN/\.\./lib/deskpad:)([^\0]*)', lambda m: m[1] + b'/' + b'-' * (len(m[2]) - 1), b)
    if n != b:
        open(p, 'wb').write(n)
GOOD = DIR + '/good.so'
shutil.copy(LIB, GOOD)

# ---------- how they're linked ----------
def names(p, kinds, *how):
    return {l.split()[-1] for l in out('nm', *how, '--defined-only', p).splitlines() if len(l.split()) == 3 and l.split()[1] in kinds}


lib_fns = names(PLAIN + '/libdeskpad.so', 'T', '-D')
if len(lib_fns) < 100:
    say('libdeskpad.so has only', len(lib_fns), 'functions for others')
for p in progs + [LIB]:
    name, dyn, seg = os.path.basename(p), out('readelf', '-dW', p), out('readelf', '-lW', p)
    if 'TEXTREL' in dyn:
        say(name, 'has code that is changed when it loads (TEXTREL)')
    if re.search(r'^\s*(LOAD|GNU_STACK)\s.*\bRWE\b', seg, re.M):
        say(name, 'has memory both written and run')
    if p == LIB:
        if 'SONAME' not in dyn or '[libdeskpad.so]' not in dyn:
            say('the library has no name of its own')
        continue
    uses = 'Shared library: [libdeskpad.so]' in dyn
    if uses:
        users.append(p)
    if uses and name in ALONE:
        say(name, 'needs the library: it has to start without it')
    bad = [l.strip() for l in out('ldd', '-r', p).splitlines() if 'undefined symbol' in l or 'not found' in l]
    if bad:
        say(name, 'has something missing:', bad[0])
    own = names(PLAIN + '/' + name, 'T') & lib_fns if os.path.exists(PLAIN + '/' + name) else set()
    if uses and own:
        say(name, 'has functions of the same name as the library:', ' '.join(sorted(own)[:5]))
    if not uses and name not in ALONE and 'ui_run' in own:
        say(name, 'has a copy of the common code in it')
if len(users) < 30:
    say('only', len(users), 'programs use the library')

# ---------- an X server of its own ----------
r, w = os.pipe()
xs = subprocess.Popen([XSERVER, '-displayfd', str(w), '-screen', '0', '1024x768x24', '-nolisten', 'tcp', '-noreset'], pass_fds=(w,),
                      stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
os.close(w)
num = b''
while not num.endswith(b'\n'):
    c = os.read(r, 16)
    if not c:
        sys.exit(say('the X server did not start') or 1)
    num += c
os.environ['DISPLAY'] = ':' + num.decode().strip()
os.environ.pop('LD_LIBRARY_PATH', None)
if shutil.which('xprop'):   # (the machine's own autostart programs stay out of it)
    subprocess.run('xprop -root -f _DESKPAD_AUTOSTARTED 32c -set _DESKPAD_AUTOSTARTED 1'.split())
running = [xs]


def start(name, log, path=None):
    env = dict(os.environ, PATH=(path or BIN) + ':' + os.environ['PATH'])
    p = subprocess.Popen([BIN + '/' + name], env=env, cwd=os.environ['HOME'], stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=open(log, 'ab'), start_new_session=True)
    p.name = name
    running.append(p)
    return p


def end(p):
    if p.poll() is None:
        p.terminate()
        try:
            p.wait(5)
        except subprocess.TimeoutExpired:
            p.kill(), p.wait()


def windows(p):
    return out('xdotool', 'search', '--onlyvisible', '--pid', str(p.pid)).split()


def until(what, secs):
    t = time.time() + secs
    while time.time() < t:
        r = what()
        if r:
            return r
        time.sleep(0.1)
    return what()


def why(p, log):
    rc = p.poll()
    if rc is None:
        return 'still running'
    last = open(log, errors='replace').read().strip().splitlines()[-1:]
    return ('ended by ' + signal.Signals(-rc).name if rc < 0 else 'ended with %d' % rc) + (': ' + last[0][:150] if last else '')


def put(data):   # (as a package manager does: written beside it, then in its place)
    with open(LIB + '.new', 'wb') as f:
        f.write(data)
    os.chmod(LIB + '.new', 0o755)
    os.rename(LIB + '.new', LIB)


good = open(GOOD, 'rb').read()
subprocess.run(['strip', '-o', DIR + '/bare.so', GOOD], check=True)   # (half of one with debugging information in it still works)
bare = open(DIR + '/bare.so', 'rb').read()
STAND = DIR + '/stand-ins'
os.mkdir(STAND)
for p in progs:
    if os.path.basename(p) not in ALONE:
        with open(STAND + '/' + os.path.basename(p), 'w') as f:
            f.write('#!/bin/sh\nexit 0\n')
        os.chmod(f.name, 0o755)

# ---------- the library gone, broken, or an older one ----------
def older(b):   # (one that hasn't got something they use)
    if b.count(b'\0ui_window\0') < 1:
        say('the library has no ui_window')
    return b.replace(b'\0ui_window\0', b'\0ui_windoq\0')


def commands(what, log):
    """Command Prompt opened and used, under the desktop"""
    mark = DIR + '/typed'
    if os.path.exists(mark):
        os.remove(mark)
    os.environ['SHELL'] = '/bin/sh'   # (not the user's own, which may ask things, or say a lot, in a home folder that's new to it)
    c = start('deskpad-cmd', log)
    if not until(lambda: windows(c), 15):
        say('library %s: Command Prompt has no window (%s)' % (what, why(c, log)))
    else:
        time.sleep(1.5)
        for _ in range(3):
            subprocess.run(['xdotool', 'windowfocus', '--sync', windows(c)[0]], timeout=10, stderr=subprocess.DEVNULL)
            subprocess.run(['xdotool', 'type', '--delay', '25', 'echo yes > "%s"' % mark])
            subprocess.run(['xdotool', 'key', 'Return'])
            if until(lambda: os.path.exists(mark), 5):
                break
        else:
            pic = log[:-4] + '.png'
            if shutil.which('import'):
                subprocess.run(['import', '-window', 'root', pic])
            say('library %s: a command typed in Command Prompt was not run (its window %s, the keyboard with %s; the screen: %s)'
                % (what, ' '.join(windows(c)), out('xdotool', 'getwindowfocus').strip(), pic))
    end(c)


for what, b in (('missing', None), ('empty', b''), ('cut short', bare[:len(bare) // 2]), ('of zeros', b'\0' * len(good)), ('an older one', older(good))):
    if b is None:
        os.remove(LIB)
    else:
        put(b)
    log = DIR + '/%s.log' % what.replace(' ', '-')
    for p in users:
        try:
            r = subprocess.run([p], capture_output=True, timeout=10, stdin=subprocess.DEVNULL, cwd=os.environ['HOME'])
            if r.returncode == 0:
                say('library %s: %s says nothing is wrong' % (what, os.path.basename(p)))
            elif not r.stderr and r.returncode > 0:
                say('library %s: %s ends without saying why' % (what, os.path.basename(p)))
        except subprocess.TimeoutExpired:
            say('library %s: %s starts and stays' % (what, os.path.basename(p)))
    wm = start('deskpad', log)   # (what it starts by itself fails, and mustn't be started over and over)
    time.sleep(6)
    if wm.poll() is not None:
        say('library %s: the desktop did not stay up (%s)' % (what, why(wm, log)))
        continue
    commands(what, log)
    n = open(log, errors='replace').read().count('libdeskpad.so')
    time.sleep(4)
    more = open(log, errors='replace').read().count('libdeskpad.so') - n
    if n > 100 or more > 3:
        say('library %s: the desktop starts what fails again and again (%d times, %d more in 4 s)' % (what, n, more))
    lock = start('deskpad-lock', log)
    time.sleep(2.5)
    if lock.poll() is not None:
        say('library %s: the lock screen %s' % (what, why(lock, log)))
    os.killpg(lock.pid, signal.SIGKILL)   # (both its processes: with one killed, the other goes on keeping it locked)
    lock.wait()
    if wm.poll() is not None:
        say('library %s: the desktop %s' % (what, why(wm, log)))
    end(wm)
    if os.path.exists(BIN + '/deskpad-greeter'):
        try:
            r = subprocess.run([BIN + '/deskpad-greeter'], capture_output=True, timeout=4, stdin=subprocess.DEVNULL)
            if b'shared librar' in r.stderr or r.returncode < 0:
                say('library %s: the login screen does not start' % what)
        except subprocess.TimeoutExpired:
            pass
put(good)

# ---------- replaced while they run ----------
log = DIR + '/session.log'
wm = start('deskpad', log, STAND)
time.sleep(3)


def opened(names, what):
    ps = [start('deskpad-' + n, log, STAND) for n in names]
    for p in ps:
        if not until(lambda: windows(p) or p.poll() is not None, 30) or p.poll() is not None:
            say('%s: %s has no window (%s)' % (what, p.name, why(p, log)))
    return ps


def close(ps, what):
    """each told to close, as with its X: what still answers does"""
    for p in ps:
        if p.poll() is not None:
            say('%s: %s %s' % (what, p.name, why(p, log)))
            continue
        for _ in range(4):
            subprocess.run([DIR + '/libtest-plain', 'close'] + windows(p), timeout=20)
            if until(lambda: p.poll() is not None, 3):
                break
        if p.poll() is None:
            say('%s: %s does not close' % (what, p.name))
            end(p)
        elif p.returncode < 0:
            say('%s: %s %s' % (what, p.name, why(p, log)))


ps = opened(OPEN[:8], 'before the update')
for i in range(40):
    if i % 2:
        put(good)
    else:
        subprocess.run(['install', '-Dm755', GOOD, LIB], check=True)   # (as "make install" does)
    if i % 8 == 0:
        close(opened([random.choice(OPEN)], 'during the update'), 'during the update')
    for p in random.sample(ps, 2):
        for w in windows(p)[:1]:
            subprocess.run(['xdotool', 'windowactivate', w, 'windowsize', w, str(random.randint(300, 900)), str(random.randint(250, 650)), 'key', 'Tab', 'key', 'a', 'key', 'BackSpace'],
                           stderr=subprocess.DEVNULL, timeout=20)
time.sleep(1)
for p in ps:
    if p.poll() is not None:
        say('during the update: %s %s' % (p.name, why(p, log)))
    end(p)

# ---------- many at once ----------
for k in range(6):
    what = 'many at once, round %d' % (k + 1)
    ps = [start('deskpad-' + n, log, STAND) for n in random.sample(OPEN, len(OPEN))]
    dead = random.sample(ps, 4)
    for p in dead:   # (some killed while the others are still loading: the library isn't theirs to spoil)
        time.sleep(random.random() * 0.15)
        p.kill() if random.random() < 0.5 else p.terminate()
    for p in ps:
        if p not in dead and (not until(lambda: windows(p) or p.poll() is not None, 60) or p.poll() is not None):
            say('%s: %s has no window (%s)' % (what, p.name, why(p, log)))
    if k == 5:
        close([p for p in ps if p not in dead], what)
    for p in ps:
        end(p)
if wm.poll() is not None:
    say('the desktop', why(wm, log))
for p in reversed(running):
    end(p)
if open(GOOD, 'rb').read() != open(LIB, 'rb').read():
    say('the library is not what it was')
