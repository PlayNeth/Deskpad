#!/usr/bin/env python3
"""calctest.py PROGRAMS FOLDER XSERVER: Calculator's Unit Conversion. Every unit against what it is by definition, worked out here
with fractions, to and from each other of its kind; numbers as they're typed; then the window, used. Prints problems only."""
import os, random, subprocess, sys, time
from fractions import Fraction as F

PROGS, DIR, XSERVER = sys.argv[1:4]
PI = F('3.14159265358979323846264338327950288')


def say(*a):
    print(*a, flush=True)


def units(lines, *args):
    p = subprocess.run([DIR + '/units', *args], input='\n'.join(lines), capture_output=True, text=True)
    if p.returncode or p.stderr:
        say('units: ended with an error', p.stderr[:1000])
    return p.stdout.splitlines()


# ---------- what they are by definition ----------
IN, LB, G, GAL, UKGAL = F('0.0254'), F('0.45359237'), F('9.80665'), 231 * F('2.54') ** 3 / 1000, F('4.54609')
FT, BTU, LBF, HG = 12 * IN, F('1055.05585262'), LB * G, F('13.5951') * G
OF = {
    'length': dict(nm=F(1, 10 ** 9), um=F(1, 10 ** 6), mm=F(1, 1000), cm=F(1, 100), m=1, km=1000, ft=FT, yd=3 * FT, mi=5280 * FT, nmi=1852, au=149597870700,
                   ly=299792458 * 86400 * F('365.25'), **{'in': IN}),
    'area': dict(mm2=F(1, 10 ** 6), cm2=F(1, 10 ** 4), m2=1, ha=10 ** 4, km2=10 ** 6, in2=IN ** 2, ft2=FT ** 2, yd2=9 * FT ** 2, ac=43560 * FT ** 2, mi2=(5280 * FT) ** 2),
    'volume': dict(ml=F(1, 1000), l=1, m3=1000, in3=IN ** 3 * 1000, ft3=FT ** 3 * 1000, tsp=GAL / 768, tbsp=GAL / 256, floz=GAL / 128, cup=GAL / 16, pt=GAL / 8, qt=GAL / 4,
                   gal=GAL, ukfloz=UKGAL / 160, ukpt=UKGAL / 8, ukgal=UKGAL),
    'weight': dict(mg=F(1, 10 ** 6), ct=F(2, 10 ** 4), g=F(1, 1000), kg=1, t=1000, oz=LB / 16, lb=LB, st=14 * LB, ton=2000 * LB, ukton=2240 * LB),
    'speed': dict(ms=1, kmh=F(1000, 3600), fts=FT, mph=5280 * FT / 3600, kn=F(1852, 3600)),
    'time': dict(us=F(1, 10 ** 6), ms=F(1, 1000), s=1, min=60, h=3600, d=86400, wk=7 * 86400, yr=F('365.25') * 86400),
    'energy': dict(j=1, kj=1000, cal=F('4.184'), kcal=4184, wh=3600, kwh=3600000, btu=BTU, ftlb=FT * LBF, ev=F('1.602176634e-19')),
    'power': dict(w=1, kw=1000, mw=10 ** 6, hp=550 * FT * LBF, ps=75 * G, btuh=BTU / 3600),
    'pressure': dict(pa=1, hpa=100, kpa=1000, bar=10 ** 5, atm=101325, mmhg=HG, inhg=F('25.4') * HG, psi=LBF / IN ** 2),
    'angle': dict(deg=1, rad=180 / PI, grad=F(9, 10), arcmin=F(1, 60), arcsec=F(1, 3600), turn=360),
    'data': dict(bit=F(1, 8), b=1, kb=10 ** 3, mb=10 ** 6, gb=10 ** 9, tb=10 ** 12, kib=2 ** 10, mib=2 ** 20, gib=2 ** 30, tib=2 ** 40, kbit=125, mbit=125 * 10 ** 3, gbit=125 * 10 ** 6),
}
MPG, UKMPG = 5280 * FT / 1000 / GAL, 5280 * FT / 1000 / UKGAL
BOTH = {   # (those that aren't only so many times each other: into the kind's own measure, and out of it)
    'temperature': dict(c=(lambda v: v, lambda v: v), f=(lambda v: (v - 32) * 5 / 9, lambda v: v * 9 / 5 + 32), k=(lambda v: v - F('273.15'), lambda v: v + F('273.15'))),
    'fuel': dict(kml=(lambda v: v, lambda v: v), l100=(lambda v: 100 / v, lambda v: 100 / v), mpg=(lambda v: v * MPG, lambda v: v / MPG), ukmpg=(lambda v: v * UKMPG, lambda v: v / UKMPG)),
}
for k, us in OF.items():
    BOTH[k] = {u: (lambda v, f=F(f): v * f, lambda v, f=F(f): v / f) for u, f in us.items()}


def engine():
    have = [l.split(' ', 1)[0] for l in units([], 'all')]
    if sorted(have) != sorted(f'{k}.{u}' for k in BOTH for u in BOTH[k]):
        say('not the units there are meant to be:', set(have) ^ {f'{k}.{u}' for k in BOTH for u in BOTH[k]})
    r, ask, want = random.Random(5), [], []
    for k, us in BOTH.items():
        for a in us:
            for b in us:
                for n in ['1', '0.1', '12.5', '37', '98.6', '123456789'] + [f'{r.uniform(-1000, 1000):.4f}'] * (k != 'fuel'):
                    ask.append(f'{k}.{a} {k}.{b} {n}'), want.append(F(n) if a == b else us[b][1](us[a][0](F(n))))
    got = units(ask)
    if len(got) != len(want):
        return say('it stopped half way')
    for q, g, w in zip(ask, got, want):
        try:
            v = F(g)
        except ValueError:
            say(f'{q}: {g}')
            continue
        # (15 digits, all of them right; a temperature's as far as the numbers it comes from go)
        off = F(6, 10 ** 15) * max(abs(w), 100 if q.startswith('temp') else 0)
        if abs(v - w) > off:
            say(f'{q}: {g}, not {float(w)!r}')
        digits = g.lstrip('-0.').split('e')[0].replace('.', '')
        if len(digits) > 18 or (abs(w) < 10 ** 15 and len(digits) > 15):
            say(f'{q}: {g} has too many digits')
    for q, w in {'length.mi length.km 1': '1.609344', 'length.km length.mi 1.609344': '1', 'length.cm length.m 30': '0.3', 'length.in length.cm 1': '2.54',
                 'temperature.c temperature.f 100': '212', 'temperature.f temperature.c 32': '0', 'temperature.f temperature.c -40': '-40', 'temperature.f temperature.k -459.67': '0',
                 'temperature.k temperature.f 0': '-459.67', 'temperature.c temperature.k 0.1': '273.25', 'temperature.k temperature.c 273.15': '0',
                 'weight.lb weight.kg 1': '0.45359237', 'weight.oz weight.g 1': '28.349523125', 'volume.gal volume.l 1': '3.785411784', 'data.tib data.b 1': '1099511627776',
                 'data.gb data.gib 1': '0.931322574615479', 'data.kb data.kib 1024': '1000', 'length.ly length.km 1': '9460730472580.8', 'length.ly length.m 1': '9460730472580800',
                 'length.ly length.nm 1': '9.4607304725808e+24', 'length.nm length.m 1': '0.000000001', 'length.nm length.km 1': '1e-12', 'time.yr time.d 1': '365.25',
                 'fuel.l100 fuel.kml 8': '12.5', 'fuel.kml fuel.l100 0': 'none', 'fuel.l100 fuel.mpg 0': 'none', 'length.m length.cm 0': '0', 'length.m length.cm -0': '0',
                 'speed.kmh speed.ms 36': '10', 'angle.turn angle.rad 0.5': '3.14159265358979', 'power.hp power.w 1': '745.69987158227'}.items():
        if units([q]) != [w]:
            say(f'{q}: {units([q])}, not {w}')
    # (typed: the point the locale has, and its thousands' mark)
    typed = {'. ,': {'1234.5': '1234.5', '1,234.5': '1234.5', '1,234': '1234', '1,5': '1.5', '1,234,567.25': '1234567.25', '12,34,567': '1234567', '.5': '0.5', '5.': '5', '-3': '-3', '+3': '3',
                     '\u22123.5': '-3.5', '1e3': '1000', '2.5E-3': '0.0025', '1_000': '1000', '1,23,4': 'none', '1.2.3': 'none', '1.234,5': 'none', '': 'none', '-': 'none', '.': 'none',
                     'abc': 'none', '1a': 'none', '5-3': 'none', '1e': 'none', '1e5.5': 'none', '1e99999': 'none', 'nan': 'none', 'inf': 'none', '0x10': 'none', '--5': 'none', '1' * 200: 'none'},
             ', .': {'1234,5': '1234.5', '1.234,5': '1234.5', '1.234.567': '1234567', '1.5': '1.5', '1.234': '1.234', '0,1': '0.1', '1,2,3': 'none'},
             ', \u202f': {'1\u202f234,5': '1234.5', '1_234,5': '1234.5', '1\u00a0234': '1234'}, ". \u2019": {'1\u2019234.5': '1234.5', "1'234.5": '1234.5'}}
    for marks, these in typed.items():
        got = units([f'= {marks} {t or "_"}' for t in these])
        for (t, w), g in zip(these.items(), got):
            if g != w:
                say(f'typed "{t[:20]}" where {marks} are the marks: {g}, not {w}')


# ---------- the window ----------
def run(*a):
    return subprocess.run([str(x) for x in a], capture_output=True, text=True, errors='replace').stdout


def until(what, secs=8):
    t = time.time() + secs
    while time.time() < t:
        got = what()
        if got:
            return got
        time.sleep(0.05)
    return None


def keys(*k):
    for one in k:
        run('xdotool', 'key', one)
        time.sleep(0.05)
    time.sleep(0.2)


def window():
    home, locale = DIR + '/home', next((l for l in ('pt_BR', 'de_DE', 'fr_FR', 'es_ES') if l.lower() + '.utf8' in run('locale', '-a').lower()), None)
    os.makedirs(home + '/c')
    r, w = os.pipe()
    x = subprocess.Popen([XSERVER, '-displayfd', str(w), '-screen', '0', '1024x768x24', '-nolisten', 'tcp', '-noreset'], pass_fds=(w,), stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    os.close(w)
    num = b''
    while not num.endswith(b'\n'):
        c = os.read(r, 16)
        if not c:
            return say('the X server did not start')
        num += c
    os.environ.update(DISPLAY=':' + num.decode().strip(), HOME=home, XDG_CONFIG_HOME=home + '/c', XDG_STATE_HOME=home + '/s', XDG_DATA_HOME=home + '/d', XDG_CACHE_HOME=home + '/k')
    os.environ.pop('LC_ALL', None)
    run('xprop', '-root', '-f', '_DESKPAD_AUTOSTARTED', '32c', '-set', '_DESKPAD_AUTOSTARTED', '1')
    wm = subprocess.Popen([PROGS + '/deskpad'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True)
    time.sleep(2)

    def calc(lang):
        p = subprocess.Popen([PROGS + '/deskpad-calc'], stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, env={**os.environ, 'LANG': lang, 'LANGUAGE': 'en'}, text=True)
        main = until(lambda: 'Calculator' in run('xdotool', 'getactivewindow', 'getwindowname') and run('xdotool', 'getactivewindow').strip())
        time.sleep(0.6)
        return p, main

    def other(main):   # (its other window, in front)
        return until(lambda: (a := run('xdotool', 'getactivewindow').strip()) and a != main and a, 4)

    def copied(*k):
        subprocess.run(['xclip', '-selection', 'clipboard'], input=b'-', stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        keys(*k)
        return until(lambda: (t := run('xclip', '-o', '-selection', 'clipboard')) != '-' and t, 3)

    def shows(main):   # (the number the calculator shows)
        run('xdotool', 'windowactivate', main), time.sleep(0.4)
        return copied('ctrl+c')

    try:
        # (from its keyboard: 12 there, kilometers to miles; the units the other way round; the result taken back, and gone on with)
        p, main = calc('C.UTF-8')
        keys('1', '2', 'ctrl+u')
        if not other(main):
            return say('Ctrl+U did not open Unit Conversion')
        time.sleep(0.4)
        order = 5   # (how many Tabs Copy is from the number: its unit, the result, its unit, Swap)
        t = copied(*['Tab'] * order, 'space')
        if t != '7.45645430684801':
            say('12 kilometers are', t, 'miles')
        keys(*['shift+Tab'] * order)
        keys('ctrl+a')
        run('xdotool', 'type', '10.5'), time.sleep(0.3)
        got = copied(*['Tab'] * order, 'space')
        if got != '6.52439751849201':
            say('10.5 kilometers are', got, 'miles')
        keys('shift+Tab', 'space', 'Tab')   # (Swap)
        if (got := copied('space')) != '16.898112':
            say('swapped, 10.5 miles are', got, 'kilometers')
        keys('Tab', 'space')   # (Use in Calculator)
        if (got := shows(main)) != '16.898112' and got != '16.898112.':
            say('taken back, the calculator shows', got)
        keys('plus', '1', 'equal')
        if not (got := shows(main)) or not got.startswith('17.898112'):
            say('and with 1 more', got)
        p.terminate()
        err = p.communicate()[1]
        if 'Sanitizer' in err:
            say(err[:2000])
        # (opened again: the units it had last; numbers with the user's comma)
        if locale:
            p, main = calc(locale + '.UTF-8')
            keys('ctrl+u')
            if not other(main):
                return say('Unit Conversion did not open again')
            time.sleep(0.4)
            keys('BackSpace')
            run('xdotool', 'type', '10,5'), time.sleep(0.3)
            if (got := copied(*['Tab'] * order, 'space')) != '16,898112':
                say(f'in {locale}, 10,5 miles are', got, 'kilometers')
            keys(*['shift+Tab'] * order), keys('ctrl+a')
            run('xdotool', 'type', '1x'), time.sleep(0.3)
            if (got := copied('ctrl+a', *['Tab'] * 2, 'ctrl+a', 'ctrl+c')) not in (None, ''):   # (the result: empty)
                say('"1x" is a number:', got)
            p.terminate(), p.wait()
            conf = open(home + '/c/deskpad/calc.conf').read()
            if 'length_from = mi' not in conf or 'length_to = km' not in conf:
                say('swapped, it is not remembered:', conf)
    finally:
        wm.terminate(), wm.wait(), x.terminate(), x.wait()


engine()
window()
