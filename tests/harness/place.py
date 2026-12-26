"""where a window is on the screen, for the tests that click in one: import place (its folder is put in sys.path)"""
import re, subprocess


def place(win=None):
    """x, y, w, h of the window (the active one when it isn't said), inside its frame; None: there's no such window. By xwininfo: older
    versions of xdotool (3.20160805, Debian's and Ubuntu's) say a place that's off by the frame"""
    out = lambda *a: subprocess.run(a, capture_output=True, text=True, errors='replace').stdout
    win = str(win or out('xdotool', 'getactivewindow').strip() or '0')
    g = re.findall(r'(?:Absolute upper-left [XY]|Width|Height): +(-?\d+)', out('xwininfo', '-id', win))
    return tuple(int(v) for v in g) if len(g) == 4 else None
