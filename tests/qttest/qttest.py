#!/usr/bin/env python3
"""qttest.py PROGRAMS WORK XSERVER: what Qt programs are told of their look (their environment), on an X server of its own: started from Run,
and from an Explorer that was open before the setting changed; what the user has set themselves left as it is; and what D-Bus and systemd
are told for those that they start (pretended ones write it down), and told to forget. Prints problems only."""
import os, re, subprocess, sys, time

PROGS, DIR, XSERVER = sys.argv[1:4]
THEME, STYLE = 'QT_QPA_PLATFORMTHEME', 'QT_STYLE_OVERRIDE'
for v in (THEME, STYLE, 'DESKPAD_QT', 'DESKPAD_LOCALEDIR'):
    os.environ.pop(v, None)
part = ''


def say(*a):
    print(part + ':', *a, flush=True)


def run(*a):
    return subprocess.run([str(x) for x in a], capture_output=True, text=True, errors='replace').stdout


def until(what, secs=6):
    end = time.time() + secs
    while time.time() < end:
        if (got := what()):
            return got
        time.sleep(0.05)


def script(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    open(path, 'w').write('#!/bin/sh\n' + text)
    os.chmod(path, 0o755)


def read(name):
    try:
        return open(f'{DIR}/{name}').read()
    except OSError:
        return ''


class Session:
    n = 0

    def __init__(self, what, conf='', **env):
        global part
        part = what
        Session.n += 1
        self.home = f'{DIR}/home{Session.n}'
        os.makedirs(self.home + '/c/deskpad'), os.makedirs(self.home + '/files'), os.makedirs(self.home + '/run', 0o700)
        script(self.home + '/files/look', f'echo "${THEME}|${STYLE}" > {DIR}/got.new; mv {DIR}/got.new {DIR}/got\n')
        open(self.home + '/files/look.desktop', 'w').write(f'[Desktop Entry]\nType=Application\nName=Look\nExec={self.home}/files/look\n')
        os.chmod(self.home + '/files/look.desktop', 0o755)
        r, w = os.pipe()
        self.x = subprocess.Popen([XSERVER, '-displayfd', str(w), '-screen', '0', '1024x768x24', '-nolisten', 'tcp', '-noreset'], pass_fds=(w,),
                                  stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        os.close(w)
        os.environ.update(DISPLAY=':' + os.read(r, 16).decode().strip(), HOME=self.home, XDG_CONFIG_HOME=self.home + '/c', XDG_STATE_HOME=self.home + '/s',
                          XDG_DATA_HOME=self.home + '/d', XDG_CACHE_HOME=self.home + '/k', XDG_RUNTIME_DIR=self.home + '/run', LANG='en_US.UTF-8')
        run('xprop', '-root', '-f', '_DESKPAD_AUTOSTARTED', '32c', '-set', '_DESKPAD_AUTOSTARTED', '1')
        self.conf(conf, tell=False)
        open(DIR + '/bus', 'w').close()
        self.p = subprocess.Popen([PROGS + '/deskpad'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True,
                                  env={**os.environ, 'PATH': f'{DIR}/bin:{PROGS}:{os.environ["PATH"]}', 'DESKPAD_NO_WELCOME': '1', 'DESKPAD_PORTAL_ENV': '1', **env})
        if not until(lambda: 'deskpad-actioncenter' in run('xwininfo', '-root', '-tree'), 15):
            say('the desktop did not come up')
        time.sleep(0.5)

    def conf(self, text, tell=True):
        open(self.home + '/c/deskpad/deskpad.conf', 'w').write('[appearance]\n' + text)
        if tell:
            self.command('reload')
            time.sleep(0.8)

    def command(self, c):
        run('xprop', '-root', '-f', '_DESKPAD_COMMAND', '8u', '-set', '_DESKPAD_COMMAND', c)

    def got(self, how, theme, style):
        if os.path.exists(DIR + '/got'):
            os.unlink(DIR + '/got')
        if how == 'Run':
            self.command('run')
            until(lambda: run('xdotool', 'search', '--onlyvisible', '--class', 'deskpad-run'))
            time.sleep(0.4)
            run('xdotool', 'type', '--delay', 15, self.home + '/files/look')
            run('xdotool', 'key', 'Return')
        else:
            run('xdotool', 'windowactivate', '--sync', self.explorer)
            time.sleep(0.2)
            run('xdotool', 'key', 'Return')
        is_ = (until(lambda: read('got')) or 'not started').strip()
        if is_ != f'{theme}|{style}':
            say(f'a program started from {how} has {is_}, not {theme}|{style}')

    def explore(self):   # (open from here on, its file chosen)
        self.command('run')
        until(lambda: run('xdotool', 'search', '--onlyvisible', '--class', 'deskpad-run'))
        time.sleep(0.4)
        run('xdotool', 'type', '--delay', 15, f'deskpad-explorer {self.home}/files')
        run('xdotool', 'key', 'Return')
        self.explorer = until(lambda: next(iter(run('xdotool', 'search', '--onlyvisible', '--name', '^files').split()), None))
        if not self.explorer:
            say('Explorer did not open')
        time.sleep(0.8)
        run('xdotool', 'type', 'look.d')
        time.sleep(1.2)   # (the letters typed are over)

    def told(self, *lines):
        want = '\n'.join(lines)
        if not until(lambda: read('bus').strip() == want, 3):
            say('D-Bus and systemd are told', repr(read('bus').strip()), 'not', repr(want))
        open(DIR + '/bus', 'w').close()

    def end(self, *lines):
        self.command('quit')
        try:
            self.p.wait(5)
        except subprocess.TimeoutExpired:
            say('it does not end'), self.p.kill()
        self.told(*lines)
        self.x.terminate(), self.x.wait()


script(DIR + '/bin/dbus-update-activation-environment', f'echo "bus $*" >> {DIR}/bus\n')
script(DIR + '/bin/systemctl', f'case "$*" in *environment*) echo "systemctl $*" >> {DIR}/bus;; esac\n')
BUS, FORGET = 'bus --systemd', 'systemctl --user unset-environment'

s = Session('as it comes')
s.told(f'{BUS} {THEME}=gtk3')
s.got('Run', 'gtk3', '')
s.explore()
s.got('Explorer', 'gtk3', '')
part = 'the classic look turned on'
s.conf('qt_classic = true\n')
s.told(f'{BUS} {STYLE}=Windows')
s.got('Run', 'gtk3', 'Windows')
s.got('Explorer', 'gtk3', 'Windows')
part = 'settings saved again, the same'
s.conf('qt_classic = true\n')
s.told()
part = 'and off, with no GTK theme either'
s.conf('gtk_theme = \n')
s.told(f'{BUS} {THEME}= {STYLE}=', f'{FORGET} {THEME} {STYLE}')
s.got('Run', '', '')
s.got('Explorer', '', '')
s.conf('qt_classic = true\n')
s.told(f'{BUS} {THEME}=gtk3 {STYLE}=Windows')
part = 'the session ended'
s.end(f'{BUS} {THEME}= {STYLE}=', f'{FORGET} {THEME} {STYLE}')

s = Session("the user's own gtk3, and the classic look", 'qt_classic = true\n', **{THEME: 'gtk3'})
s.told(f'{BUS} {STYLE}=Windows')
s.got('Run', 'gtk3', 'Windows')
s.end(f'{BUS} {STYLE}=', f'{FORGET} {STYLE}')
s = Session("the user's own style", 'qt_classic = true\n', **{STYLE: 'kvantum'})
s.told(f'{BUS} {THEME}=gtk3')
s.got('Run', 'gtk3', 'kvantum')
s.end(f'{BUS} {THEME}=', f'{FORGET} {THEME}')
s = Session('qt6ct', 'qt_classic = true\n', **{THEME: 'qt6ct'})   # (the style's chosen in it)
s.got('Run', 'qt6ct', '')
s.end()
s = Session('Deskpad started again', '', DESKPAD_QT='yy', **{THEME: 'gtk3', STYLE: 'Windows'})   # (what it said before isn't the user's)
s.got('Run', 'gtk3', '')
s.end(f'{BUS} {THEME}=gtk3', f'{BUS} {THEME}=', f'{FORGET} {THEME}')
