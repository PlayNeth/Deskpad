#!/usr/bin/env python3
"""arctest.py PROGRAMS WORK XSERVER: Archives' progress, on an X server of its own: a ZIP with one large file extracted, and
one made, by a 7-Zip that's slow and says nothing till its end (a stand-in: the real one does the listing), must be seen going
on; cancelled, it leaves nothing behind. Prints problems only."""
import os, re, shutil, subprocess, sys, time, zipfile

sys.dont_write_bytecode = True
PROGS, WORK, XSERVER = sys.argv[1:4]
HERE = WORK + '/files'
MB = 60
started = []


def say(*a):
    print(*a, flush=True)


def run(*a):
    return subprocess.run([str(x) for x in a], capture_output=True, text=True, errors='replace').stdout


def windows():   # (id: title)
    return {w: run('xdotool', 'getwindowname', w).strip()
            for w in run('xdotool', 'search', '--onlyvisible', '--classname', 'deskpad-archive').split()}


def begin(*a):
    p = subprocess.Popen([PROGS + '/deskpad-archive', *a], stdout=subprocess.DEVNULL, stderr=open(WORK + '/err', 'a'))
    started.append(p)
    return p


def percents(p, till=101, secs=25):   # (those its window's title goes through, till that one or its end)
    seen, end = [], time.time() + secs
    while p.poll() is None and time.time() < end and (not seen or seen[-1] < till):
        for t in windows().values():
            if (m := re.match(r'(\d+)% - ', t)) and (not seen or seen[-1] != int(m[1])):
                seen.append(int(m[1]))
        time.sleep(0.04)
    return seen


def goes_on(what, seen):
    if len(seen) < 5 or seen != sorted(seen) or not [v for v in seen if 20 < v < 50] or not [v for v in seen if 50 < v < 90]:
        say(f'{what}: how far it is goes', seen)


os.makedirs(HERE)
os.makedirs(WORK + '/bin')
os.makedirs(WORK + '/home')
real = next(filter(None, map(shutil.which, ('7zz', '7z', '7za'))))
for name in '7zz', '7z', '7za':
    open(f'{WORK}/bin/{name}', 'w').write(f"""#!{sys.executable}
import os, sys, time
a = sys.argv[1:]
if a[0] not in ('x', 'a'):
    os.execv({real!r}, [{real!r}] + a)
if a[0] == 'x':
    out = open(next(v[2:] for v in a if v.startswith('-o')) + '/large.bin', 'wb', buffering=0)
    for i in range({MB}):
        out.write(bytes(1 << 20)), time.sleep(0.05)
else:
    into = open({HERE!r} + '/large.bin', 'rb', buffering=0)
    while into.read(1 << 20):
        time.sleep(0.05)
    open([v for v in a if v.endswith('.part')][0], 'wb').write(b'made')
print('- large.bin\\nEverything is Ok')
""")
    os.chmod(f'{WORK}/bin/{name}', 0o755)
with zipfile.ZipFile(HERE + '/one.zip', 'w', zipfile.ZIP_DEFLATED, compresslevel=1) as z:
    z.writestr('large.bin', bytes(MB << 20))
r, w = os.pipe()
started.append(subprocess.Popen([XSERVER, '-displayfd', str(w), '-screen', '0', '1024x768x24', '-nolisten', 'tcp', '-noreset'],
                                pass_fds=(w,), stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL))
os.close(w)
H = WORK + '/home'
os.environ.update(DISPLAY=':' + os.read(r, 16).decode().strip(), HOME=H, XDG_CONFIG_HOME=H + '/c', XDG_DATA_HOME=H + '/d',
                  XDG_CACHE_HOME=H + '/k', LANG='en_US.UTF-8', LANGUAGE='en', PATH=WORK + '/bin:' + os.environ['PATH'])
for k in 'LC_ALL', 'LC_MESSAGES':
    os.environ.pop(k, None)
try:
    # ---------- cancelled ----------
    p = begin('--extract-here', HERE + '/one.zip')
    seen = percents(p, 20)
    for w in windows():
        run('xdotool', 'windowfocus', w, 'sleep', '0.2', 'key', 'Escape')
    try:
        p.wait(6)
    except subprocess.TimeoutExpired:
        say('cancelled at', seen, 'and it is still there:', list(windows().values()))
        p.kill()
    if os.listdir(HERE) != ['one.zip']:
        say('cancelled, it leaves', sorted(os.listdir(HERE)))

    # ---------- to its end ----------
    p = begin('--extract-here', HERE + '/one.zip')
    goes_on('extracting', percents(p))
    if p.poll() is None or p.returncode:
        say('extracted, the program ends with', p.poll())
    if sorted(os.listdir(HERE)) != ['large.bin', 'one.zip'] or os.path.getsize(HERE + '/large.bin') != MB << 20:
        say('extracted, there are', sorted(os.listdir(HERE)))

    # ---------- made ----------
    p = begin('--add', HERE + '/large.bin')
    end = time.time() + 6
    while not windows() and time.time() < end:
        time.sleep(0.05)
    time.sleep(0.4)
    for w in windows():
        run('xdotool', 'windowfocus', w, 'sleep', '0.2', 'key', 'Return')
    goes_on('making one', percents(p))
    if p.poll() is None or p.returncode or 'large.zip' not in os.listdir(HERE):
        say('made, the program ends with', p.poll(), 'and there are', sorted(os.listdir(HERE)))
finally:
    for q in reversed(started):
        if q.poll() is None:
            q.terminate()
        q.wait()
err = open(WORK + '/err').read()
if 'Sanitizer' in err or 'runtime error' in err:
    say(err[-1500:])
