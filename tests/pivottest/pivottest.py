#!/usr/bin/env python3
"""pivottest.py PROGRAM FOLDER [HOW MANY [SEED]]: pivot tables made here the way Excel writes them (an .xlsx whose table and
cache are of some old rows, and whose source has others), refreshed by PROGRAM (pivottest.c), and compared with the same table
worked out here from the new rows: its cells, and the parts of the file it's saved in. Then those that must be left alone, and
broken files. Prints a line for each problem."""
import datetime, math, os, random, re, statistics, subprocess, sys, zipfile
import xml.etree.ElementTree as ET
from fractions import Fraction
from xml.sax.saxutils import escape, quoteattr as qa

NS = '{http://schemas.openxmlformats.org/spreadsheetml/2006/main}'
MAIN = 'xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main" xmlns:r="http://schemas.openxmlformats.org/officeDocument/2006/relationships"'
REL = 'http://schemas.openxmlformats.org/officeDocument/2006/relationships'
TYPE = 'application/vnd.openxmlformats-officedocument.spreadsheetml.'
FN = {'sum': 'sum', 'count': 'countA', 'average': 'avg', 'max': 'max', 'min': 'min', 'product': 'product', 'countNums': 'count', 'stdDev': 'stdDev', 'stdDevp': 'stdDevP', 'var': 'var', 'varp': 'varP'}
NAMES = {'sum': 'Sum', 'average': 'Average', 'max': 'Maximum', 'count': 'Count'}
problems = 0


def bad(what):
    global problems
    problems += 1
    print(what)


class Err(str):
    pass


def col(c):
    s = ''
    c += 1
    while c:
        c, k = divmod(c - 1, 26)
        s = chr(65 + k) + s
    return s


def same(v):   # (what two values are the same item by)
    return ('s', v.lower()) if type(v) is str else (type(v).__name__, v)


def value(rows, f, fn):
    v = [r[f] for r in rows if r[f] is not None]
    if not v:
        return None
    n = [x for x in v if isinstance(x, (int, float)) and not isinstance(x, bool)]
    if fn == 'count':
        return len(v)
    if fn == 'countNums':
        return len(n)
    for x in v:
        if isinstance(x, Err):
            return x
    if fn == 'sum':
        return math.fsum(n)
    if fn in ('max', 'min'):
        return (max if fn == 'max' else min)(n) if n else 0
    if fn == 'product':
        return math.prod(n) if n else 0
    if fn == 'average':
        return math.fsum(n) / len(n) if n else Err('#DIV/0!')
    if len(n) < (2 if fn in ('stdDev', 'var') else 1):
        return Err('#DIV/0!')
    f_ = {'stdDev': statistics.stdev, 'stdDevp': statistics.pstdev, 'var': statistics.variance, 'varp': statistics.pvariance}[fn]
    return float(f_([Fraction(x) for x in n]))


class Table:
    """spec: names, rows, cols (field numbers, -2: the values), data [(field, function)], page {field: item or None}, form {field:
    'compact' | 'outline' | 'tabular'}, top, subs {field: [functions]}, hidden {field: set}, shut {field: set}, sort {field:
    'ascending' | 'descending'}, by {field: which data field}, gap, fill, grand (bottom, right), empty (what empty cells say)"""

    def __init__(self, spec, old, new=None):
        self.s, self.old, self.new = spec, old, new
        n = len(spec['names'])
        self.shared, self.items = [], []
        for f in range(n):
            seen, l = set(), []
            for r in old + (new or []):
                if same(r[f]) not in seen:
                    seen.add(same(r[f])), l.append(r[f])
            nold = len({same(r[f]) for r in old})
            order = sorted(range(nold), key=lambda i: self.rank(l[i]))
            if new:
                order += range(nold, len(l))
            if spec['sort'].get(f):
                blank = [i for i in order if l[i] is None]
                order = sorted((i for i in order if l[i] is not None), key=lambda i: self.rank(l[i]), reverse=spec['sort'][f] == 'descending') + blank
            self.shared.append(l), self.items.append(order)
            self.nold = getattr(self, 'nold', []) + [nold]
        self.data = new if new is not None else old
        self.build()

    @staticmethod
    def rank(v):
        return (4,) if v is None else (3, v) if isinstance(v, Err) else (2, v) if isinstance(v, bool) else (0, v) if isinstance(v, (int, float)) else (0, serial(v)) if isinstance(v, datetime.date) else (1, v.lower())

    def hid(self, f):
        """a field's items that aren't shown: those that are hidden, and with them any that are new"""
        h = {same(v) for v in self.s['hidden'].get(f, ())}
        return h | {same(v) for v in self.shared[f][self.nold[f]:]} if h else h

    def build(self):
        s = self.s
        rows = self.data
        for f in range(len(s['names'])):
            h = self.hid(f)
            rows = [r for r in rows if same(r[f]) not in h]
            if s['page'].get(f) is not None:
                rows = [r for r in rows if same(r[f]) == same(s['page'][f][0])]
        self.shown = rows
        self.place = [{same(self.shared[f][i]): k for k, i in enumerate(o)} for f, o in enumerate(self.items)]
        self.rl, self.cl = self.lines(s['rows'], True), self.lines(s['cols'], False)
        if rows:
            self.labels()

    def kids(self, rows, f):
        by = {}
        for r in rows:
            by.setdefault(same(r[f]), []).append(r)
        k = list(by.items())
        if f in self.s['by']:
            g, fn = self.s['data'][self.s['by'][f]]
            up = self.s['sort'][f] == 'ascending'

            def key(x):
                v = value(x[1], g, fn)
                none = v is None or isinstance(v, Err)
                return (none, 0 if none else v if up else -v, self.place[f][x[0]])
            return sorted(k, key=key)
        return sorted(k, key=lambda x: self.place[f][x[0]])

    def lines(self, axis, down):
        """(kind, path, the rows it's of, data field or None, function or None, it has values)"""
        s, out = self.s, []
        nd = len(s['data'])
        real = [f for f in axis if f != -2]
        if not axis:
            return [('item', (), self.shown, None, None, True)]

        def go(l, path, rows, d):
            f = axis[l]
            kids = [(i, rows) for i in range(nd)] if f == -2 else self.kids(rows, f)
            deeper = [g for g in axis[l + 1:] if g != -2]
            inner = -2 in axis[l + 1:]
            for k, rr in kids:
                p, dd = path + (k,), k if f == -2 else d
                shut = f != -2 and l < len(axis) - 1 and k in {same(v) for v in s['shut'].get(f, ())}
                form = s['form'].get(f, 'compact')
                subs = s['subs'].get(f, [None]) if deeper and f != -2 else []
                if l == len(axis) - 1 or shut:
                    out.append(('item', p, rr, dd, None, True))
                else:
                    head = down and form != 'tabular'
                    top = head and s['top'] and subs == [None] and not inner
                    if head:
                        out.append(('item', p, rr, dd, None, top))
                    go(l + 1, p, rr, dd)
                    for fn in [] if top else subs:
                        for i in range(nd) if inner else [dd]:
                            out.append(('sub', p, rr, i, fn, True))
                if down and s['gap'] and f != -2 and l < len(axis) - 1:
                    out.append(('blank', p, [], None, None, False))
        go(0, (), self.shown, None)
        if real and s['grand'][0 if down else 1]:
            for i in range(nd) if -2 in axis else [None]:
                out.append(('grand', (), self.shown, i, None, True))
        return out

    def name(self, d):
        f, fn = self.s['data'][d]
        return '%s of %s' % (NAMES.get(fn, fn), self.s['names'][f])

    def text(self, f, k):
        v = next((v for v in self.shared[f] if same(v) == k))
        return '(blank)' if v is None else v

    def label(self, axis, line, l):
        kind, path, _, d, fn, _ = line
        if kind == 'grand':
            return 'Total ' + self.name(d) if -2 in axis else 'Grand Total'
        v = self.name(path[l]) if axis[l] == -2 else self.text(axis[l], path[l])
        if kind == 'sub':
            multi = d is not None and -2 in axis[l + 1:]
            v = '%s %s' % (v.strftime('%Y-%m-%d') if isinstance(v, datetime.date) else str(v).upper() if v is True else v, self.name(d) if multi else NAMES[fn] if fn else 'Total')
        return v

    def labels(self):
        s = self.s
        c, self.at = 0, []
        for l, f in enumerate(s['rows']):
            c += l > 0 and s['form'].get(s['rows'][l - 1], 'compact') != 'compact'
            self.at.append(c)
        self.left = c + 1 if s['rows'] else 1
        nc = len(s['cols'])
        self.head = nc + (1 if any(f != -2 for f in s['cols']) or not nc else 0)
        w, h = self.left + len(self.cl), self.head + len(self.rl)
        g = [[None] * w for _ in range(h)]
        g[0][0] = self.name(0) if len(s['data']) == 1 and nc else None
        for l, f in enumerate(s['rows']):   # (the captions of its fields)
            g[self.head - 1][self.at[l]] = g[self.head - 1][self.at[l]] or ('Row Labels' if s['form'].get(s['rows'][0], 'compact') == 'compact' else 'Values' if f == -2 else s['names'][f])
        if not nc:
            g[0][self.left] = self.name(0) if len(s['data']) == 1 else None
        elif self.head > nc:
            g[0][self.left] = 'Column Labels'
        if not s['rows']:
            g[self.head][0] = self.name(0)
        self.r = [[0] * len(self.rl), [0] * len(self.cl)]
        for side, (axis, ls) in enumerate(((s['rows'], self.rl), (s['cols'], self.cl))):
            was = ()
            for i, ln in enumerate(ls):
                kind, path = ln[0], ln[1]
                if kind == 'blank' or not axis:
                    continue
                a = 0
                while kind == 'item' and a < len(path) - 1 and path[:a + 1] == was[:a + 1]:
                    a += 1
                a = len(path) - 1 if kind == 'sub' else a
                self.r[side][i] = max(a, 0)
                was = path if kind != 'grand' else was
                for l in range(a, max(len(path), 1)):
                    if side:
                        g[self.head - nc + l][self.left + i] = self.label(axis, ln, l)
                    else:
                        g[self.head + i][self.at[l]] = self.label(axis, ln, l)
                for l in range(a) if not side and s['fill'] else ():
                    if axis[l] != -2 and self.at[l] < self.at[a]:
                        g[self.head + i][self.at[l]] = self.text(axis[l], path[l])
        for i, r in enumerate(self.rl):
            for k, c_ in enumerate(self.cl):
                if r[0] == 'blank' or not r[5] or not c_[5]:
                    continue
                here = r[2] if c_[0] == 'grand' or not s['cols'] else self.both(r[2], c_)
                d = r[3] if r[3] is not None else c_[3] if c_[3] is not None else 0
                f, fn = s['data'][d]
                v = value(here, f, r[4] or c_[4] or fn)
                g[self.head + i][self.left + k] = s['empty'] if v is None else v
        self.grid = g

    def both(self, rows, line):
        for f, k in zip(self.s['cols'], line[1]):
            if f != -2:
                rows = [r for r in rows if same(r[f]) == k]
        return rows

    # ---- its parts ----
    def ref(self):
        return 'B3:%s%d' % (col(len(self.grid[0])), len(self.grid) + 2)

    def xml(self):
        s = self.s
        o = ['<?xml version="1.0" encoding="UTF-8" standalone="yes"?>\n<pivotTableDefinition %s name="P&amp;1" cacheId="7" dataCaption="Values" updatedVersion="5" outline="1" outlineData="1" indent="0"' % MAIN]
        o.append('%s%s%s%s>' % (' compactData="0"' if -2 in s['rows'] and s['form'].get(-2, 'compact') != 'compact' else '', '' if s['grand'][0] else ' colGrandTotals="0"', '' if s['grand'][1] else ' rowGrandTotals="0"',
                                ' missingCaption="%s"' % s['empty'] if s['empty'] is not None else ''))
        if s['form'].get(-2) == 'tabular':
            o[1] = ' outlineData="0"' + o[1]
            o[0] = o[0].replace(' outlineData="1"', '')
        o.append('<location ref="%s" firstHeaderRow="1" firstDataRow="%d" firstDataCol="%d"/><pivotFields count="%d">' % (self.ref(), self.head, self.left, len(s['names'])))
        for f in range(len(s['names'])):
            ax = 'axisRow' if f in s['rows'] else 'axisCol' if f in s['cols'] else 'axisPage' if f in s['page'] else None
            form, subs = s['form'].get(f, 'compact'), s['subs'].get(f, [None])
            o.append('<pivotField%s%s showAll="0"%s%s%s%s%s%s%s>' % (' axis="%s"' % ax if ax else '', ' dataField="1"' if f in [d[0] for d in s['data']] else '', '' if form == 'compact' else ' compact="0"',
                     ' outline="0"' if form == 'tabular' else '', '' if s['top'] else ' subtotalTop="0"', ' defaultSubtotal="0"' if None not in subs else '', ' insertBlankRow="1"' if s['gap'] else '',
                     ' sortType="%s"' % s['sort'][f] if s['sort'].get(f) else '', ' multipleItemSelectionAllowed="1"' if s['hidden'].get(f) and ax == 'axisPage' else ''))
            if ax:
                hid, shut = {same(v) for v in s['hidden'].get(f, ())}, {same(v) for v in s['shut'].get(f, ())}
                o.append('<items count="%d">' % (len(self.items[f]) + len(subs)))
                for i in self.items[f]:
                    k = same(self.shared[f][i])
                    o.append('<item%s%s x="%d"/>' % (' h="1"' if k in hid else '', ' sd="0"' if k in shut else '', i))
                o.append(''.join('<item t="%s"/>' % (FN[t] if t else 'default') for t in subs) + '</items>')
            if f in s['by']:
                o.append('<autoSortScope><pivotArea dataOnly="0" outline="0" fieldPosition="0"><references count="1"><reference field="4294967294" count="1" selected="0"><x v="%d"/></reference></references></pivotArea></autoSortScope>' % s['by'][f])
            if s['fill']:
                o.append('<extLst><ext uri="{2946ED86-A175-432a-8AC1-64E0C546D7DE}" xmlns:x14="http://schemas.microsoft.com/office/spreadsheetml/2009/9/main"><x14:pivotField fillDownLabels="1"/></ext></extLst>')
            o.append('</pivotField>')
        o.append('</pivotFields>')
        for side, (axis, ls, tag) in enumerate(((s['rows'], self.rl, 'row'), (s['cols'], self.cl, 'col'))):
            if axis:
                o.append('<%sFields count="%d">%s</%sFields>' % (tag, len(axis), ''.join('<field x="%d"/>' % f for f in axis), tag))
            o.append('<%sItems count="%d">' % (tag, len(ls)))
            for i, (kind, path, _, d, fn, _) in enumerate(ls):
                a = self.r[side][i]
                t = {'item': '', 'sub': ' t="%s"' % (FN[fn] if fn else 'default'), 'grand': ' t="grand"', 'blank': ' t="blank"'}[kind]
                x = [(p if axis[l] == -2 else self.place[axis[l]][p]) for l, p in enumerate(path)]
                a = len(path) - 1 if kind == 'blank' else a
                o.append('<i%s%s%s>%s</i>' % (t, ' r="%d"' % a if a else '', ' i="%d"' % d if d else '', '<x/>' if kind == 'grand' else ''.join('<x v="%d"/>' % v if v else '<x/>' for v in x[a:])))
            o.append('</%sItems>' % tag)
        if s['page']:
            o.append('<pageFields count="%d">%s</pageFields>' % (len(s['page']), ''.join('<pageField fld="%d"%s hier="-1"/>' % (f, ' item="%d"' % self.place[f][same(v[0])] if v else '') for f, v in s['page'].items())))
        o.append('<dataFields count="%d">%s</dataFields>' % (len(s['data']), ''.join('<dataField name="%s" fld="%d"%s baseField="0" baseItem="0"/>' % (self.name(i), f, '' if fn == 'sum' else ' subtotal="%s"' % fn) for i, (f, fn) in enumerate(s['data']))))
        o.append(s.get('more', '') + '<pivotTableStyleInfo name="PivotStyleLight16" showRowHeaders="1" showColHeaders="1"/>' + s.get('after', '') + '</pivotTableDefinition>')
        return ''.join(o)

    def cache(self):
        o = ['<?xml version="1.0" encoding="UTF-8" standalone="yes"?>\n<pivotCacheDefinition %s r:id="rId1" refreshedBy="x" refreshedDate="42531.7" createdVersion="5" refreshedVersion="5" recordCount="%d"%s><cacheSource type="worksheet">%s</cacheSource><cacheFields count="%d">'
             % (MAIN, len(self.old), self.s.get('cache', ''), self.s['source'], len(self.s['names']))]
        used = set(self.s['rows']) | set(self.s['cols']) | set(self.s['page'])
        for f, n in enumerate(self.s['names']):
            o.append('<cacheField name=%s numFmtId="0"><sharedItems%s>%s</sharedItems></cacheField>' % (qa(n), ' count="%d"' % len(self.shared[f]) if f in used else '', ''.join(map(thing, self.shared[f])) if f in used else ''))
        o.append('</cacheFields></pivotCacheDefinition>')
        r = ['<?xml version="1.0" encoding="UTF-8" standalone="yes"?>\n<pivotCacheRecords %s count="%d">' % (MAIN, len(self.old))]
        at = [{same(v): i for i, v in enumerate(l)} for l in self.shared]
        for row in self.old:
            r.append('<r>%s</r>' % ''.join('<x v="%d"/>' % at[f][same(v)] if f in used else thing(v) for f, v in enumerate(row)))
        return ''.join(o), ''.join(r) + '</pivotCacheRecords>'


def serial(d):
    return (datetime.date(d.year, d.month, d.day) - datetime.date(1899, 12, 30)).days


def thing(v):
    if v is None:
        return '<m/>'
    if isinstance(v, bool):
        return '<b v="%d"/>' % v
    if isinstance(v, datetime.date):
        return '<d v="%sT00:00:00"/>' % v.isoformat()
    if isinstance(v, Err):
        return '<e v="%s"/>' % v
    return '<n v="%r"/>' % v if isinstance(v, (int, float)) else '<s v=%s/>' % qa(v)


def sheet(cells):
    """cells: {(row, column): value or (value, style)}"""
    o, was = ['<?xml version="1.0" encoding="UTF-8" standalone="yes"?>\n<worksheet %s><sheetData>' % MAIN], None
    for (r, c), v in sorted(cells.items()):
        v, st = v if type(v) is tuple else (v, 1 if isinstance(v, datetime.date) else 0)
        if r != was:
            o.append(('</row>' if was is not None else '') + '<row r="%d">' % (r + 1))
            was = r
        a = '<c r="%s%d" s="%d"' % (col(c), r + 1, st)
        if v is None:
            o.append(a + '/>')
        elif isinstance(v, bool):
            o.append(a + ' t="b"><v>%d</v></c>' % v)
        elif isinstance(v, Err):
            o.append(a + ' t="e"><v>%s</v></c>' % v)
        elif isinstance(v, (int, float)):
            o.append(a + '><v>%r</v></c>' % v)
        elif isinstance(v, datetime.date):
            o.append(a + '><v>%d</v></c>' % serial(v))
        else:
            o.append(a + ' t="str"><v>%s</v></c>' % escape(v))
    return ''.join(o) + ('</row>' if was is not None else '') + '</sheetData></worksheet>'


def book(path, t, names='', beside=(), part=None):
    src = {(0, c): n for c, n in enumerate(t.s['names'])}
    for r, row in enumerate(t.new if t.new is not None else t.old):
        for c, v in enumerate(row):
            if v is not None:
                src[r + 1, c] = v
    old = Table(t.s, t.old)
    piv = {(r + 2, c + 1): (v, 2 if r == len(old.grid) - 1 else 1 if isinstance(v, datetime.date) else 0) for r, row in enumerate(old.grid) for c, v in enumerate(row) if v is not None}
    piv.update({(r, c): v for r, c, v in beside})
    d, recs = old.cache()
    z = zipfile.ZipFile(path, 'w', zipfile.ZIP_DEFLATED)
    H = '<?xml version="1.0" encoding="UTF-8" standalone="yes"?>\n'
    R = H + '<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">%s</Relationships>'
    p = {'[Content_Types].xml': H + '<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"><Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/><Default Extension="xml" ContentType="application/xml"/>'
         + ''.join('<Override PartName="/xl/%s" ContentType="%s%s+xml"/>' % (a, TYPE, b) for a, b in (('workbook.xml', 'sheet.main'), ('styles.xml', 'styles'), ('worksheets/sheet1.xml', 'worksheet'), ('worksheets/sheet2.xml', 'worksheet'),
           ('pivotTables/pivotTable1.xml', 'pivotTable'), ('pivotCache/pivotCacheDefinition1.xml', 'pivotCacheDefinition'), ('pivotCache/pivotCacheRecords1.xml', 'pivotCacheRecords'))) + '</Types>',
         '_rels/.rels': R % ('<Relationship Id="rId1" Type="%s/officeDocument" Target="xl/workbook.xml"/>' % REL),
         'xl/workbook.xml': H + '<workbook %s><sheets><sheet name="Data" sheetId="1" r:id="rId1"/><sheet name="Pivot" sheetId="2" r:id="rId2"/></sheets>%s<pivotCaches><pivotCache cacheId="7" r:id="rId4"/></pivotCaches></workbook>' % (MAIN, names),
         'xl/_rels/workbook.xml.rels': R % ''.join('<Relationship Id="rId%d" Type="%s/%s" Target="%s"/>' % (i, REL, a, b) for i, a, b in ((1, 'worksheet', 'worksheets/sheet1.xml'), (2, 'worksheet', 'worksheets/sheet2.xml'), (3, 'styles', 'styles.xml'),
           (4, 'pivotCacheDefinition', 'pivotCache/pivotCacheDefinition1.xml'))),
         'xl/styles.xml': H + '<styleSheet %s><numFmts count="1"><numFmt numFmtId="170" formatCode="yyyy\\-mm\\-dd"/></numFmts><fonts count="2"><font><sz val="10"/><name val="Arial"/></font><font><b/><sz val="10"/><name val="Arial"/></font></fonts><fills count="2"><fill><patternFill patternType="none"/></fill><fill><patternFill patternType="gray125"/></fill></fills><borders count="1"><border/></borders><cellStyleXfs count="1"><xf/></cellStyleXfs><cellXfs count="3"><xf/><xf numFmtId="170" applyNumberFormat="1"/><xf fontId="1" applyFont="1"/></cellXfs></styleSheet>' % MAIN,
         'xl/worksheets/sheet1.xml': sheet(src), 'xl/worksheets/sheet2.xml': sheet(piv),
         'xl/worksheets/_rels/sheet2.xml.rels': R % ('<Relationship Id="rId1" Type="%s/pivotTable" Target="../pivotTables/pivotTable1.xml"/>' % REL),
         'xl/pivotTables/pivotTable1.xml': old.xml(), 'xl/pivotTables/_rels/pivotTable1.xml.rels': R % ('<Relationship Id="rId1" Type="%s/pivotCacheDefinition" Target="../pivotCache/pivotCacheDefinition1.xml"/>' % REL),
         'xl/pivotCache/pivotCacheDefinition1.xml': d, 'xl/pivotCache/_rels/pivotCacheDefinition1.xml.rels': R % ('<Relationship Id="rId1" Type="%s/pivotCacheRecords" Target="pivotCacheRecords1.xml"/>' % REL),
         'xl/pivotCache/pivotCacheRecords1.xml': recs}
    for n, change in (part or {}).items():
        p[n] = change(p[n])
    for n, v in p.items():
        z.writestr(n, v)
    z.close()
    return p


def run(*args):
    r = subprocess.run([PROGRAM, *args], capture_output=True, text=True, errors='replace', env=dict(os.environ, LC_ALL='C.UTF-8'), timeout=120)
    return r.returncode, r.stdout, r.stderr


def told(v):
    return None if v == '' else (float(v[1:]) if v[0] == 'n' else Err(v[1:]) if v[0] == 'e' else v[1:] == '1' if v[0] == 'b' else v[1:])


def equal(a, b):
    b = serial(b) if isinstance(b, datetime.date) else b
    if a == b:
        return True
    num = (int, float)
    return isinstance(a, num) and isinstance(b, num) and not isinstance(b, bool) and abs(a - b) <= 1e-9 * max(abs(a), abs(b), 1e-3)


def differs(out, grid):
    """the first cell that isn't as it should be (the grid, and a row and column round it)"""
    got = [[told(v) for v in l.split('\t')] for l in out]
    for r in range(len(got)):
        for c in range(len(got[r])):
            want = grid[r][c] if r < len(grid) and c < len(grid[0]) else None
            if not equal(got[r][c], want):
                return '%s%d is %r, not %r' % (col(c + 1), r + 3, got[r][c], want)
    return None


def whole(path, t):
    """what the saved parts say, against the table: '' when it all agrees"""
    z = zipfile.ZipFile(path)
    p, d, r = (ET.fromstring(z.read('xl/' + n)) for n in ('pivotTables/pivotTable1.xml', 'pivotCache/pivotCacheDefinition1.xml', 'pivotCache/pivotCacheRecords1.xml'))
    if p.find(NS + 'location').get('ref') != t.ref():
        return 'its place is %s, not %s' % (p.find(NS + 'location').get('ref'), t.ref())
    for e in list(p.iter()) + list(d.iter()) + [r]:
        kids = [k for k in e if k.tag != NS + 'extLst']
        if e.get('count') and e.tag != NS + 'reference' and int(e.get('count')) != len(kids):
            return '%s says %s and has %d' % (e.tag, e.get('count'), len(kids))
    if int(d.get('recordCount')) != len(t.data) or len(r) != len(t.data):
        return 'its rows: %s, %d' % (d.get('recordCount'), len(r))

    def val(e):
        k, v = e.tag[len(NS):], e.get('v')
        return None if k == 'm' else float(v) if k == 'n' else datetime.date.fromisoformat(v[:10]) if k == 'd' else v == '1' if k == 'b' else Err(v) if k == 'e' else v
    shared, si = [], d.findall(NS + 'cacheFields/' + NS + 'cacheField/' + NS + 'sharedItems')
    for f, e in enumerate(si):
        shared.append([val(k) for k in e])
        v = shared[f] or [val(row[f]) for row in r]
        kinds = {'blank' if x is None else 'day' if isinstance(x, datetime.date) else 'num' if type(x) is float else 'text' for x in v}
        nums = [x for x in v if type(x) is float]
        want = {'containsSemiMixedTypes': '1' if kinds & {'text', 'blank'} else '0', 'containsNonDate': '1' if kinds & {'text', 'num'} else '0', 'containsDate': '1' if 'day' in kinds else '0', 'containsString': '1' if 'text' in kinds else '0',
                'containsBlank': '1' if 'blank' in kinds else '0', 'containsMixedTypes': '1' if len(kinds - {'blank'}) > 1 else '0', 'containsNumber': '1' if 'num' in kinds else '0',
                'containsInteger': '1' if nums and all(x == int(x) for x in nums) else '0'}
        none = {'containsSemiMixedTypes': '1', 'containsNonDate': '1', 'containsString': '1'}
        for a, b in want.items():
            if e.get(a, none.get(a, '0')) != b:
                return 'field %d %s is %s, and it has %s' % (f, a, e.get(a), kinds)
        if nums and (float(e.get('minValue')) != min(nums) or float(e.get('maxValue')) != max(nums)):
            return 'field %d: its least and most' % f
    for n, (row, src) in enumerate(zip(r, t.data)):
        for f, e in enumerate(row):
            v = shared[f][int(e.get('v'))] if e.tag == NS + 'x' else val(e)
            if same(v) != same(float(src[f]) if type(src[f]) is int else src[f]):
                return 'row %d, field %d is %r, not %r' % (n, f, v, src[f])
    here = [{same(float(x[f]) if type(x[f]) is int else x[f]) for x in t.data} for f in range(len(si))]
    order = []
    for f, e in enumerate(p.findall(NS + 'pivotFields/' + NS + 'pivotField')):
        its = [i for i in e.findall(NS + 'items/' + NS + 'item') if not i.get('t')]
        order.append([shared[f][int(i.get('x'))] for i in its])
        if its and sorted(int(i.get('x')) for i in its) != list(range(len(shared[f]))):
            return "field %d: its items aren't the cache's" % f
        for i, v in zip(its, order[-1]):
            if (i.get('m') == '1') == (same(v) in here[f]):
                return 'field %d: %r is%s missing' % (f, v, '' if i.get('m') else "n't")
            h = {k if k[0] != 'int' else ('float', float(k[1])) for k in t.hid(f)}
            if (i.get('h') == '1') != (same(v) in h):
                return 'field %d: %r is%s hidden' % (f, v, '' if i.get('h') else "n't")
    for f, v in t.s['page'].items():
        at = [q.get('item') for q in p.findall(NS + 'pageFields/' + NS + 'pageField') if q.get('fld') == str(f)][0]
        if (at is not None) != (v is not None) or (v and same(order[f][int(at)]) != same(float(v[0]) if type(v[0]) is int else v[0])):
            return 'the page field shows %r' % at
    for axis, ls, tag in ((t.s['rows'], t.rl, 'rowItems'), (t.s['cols'], t.cl, 'colItems')):
        was, got = [], p.findall(NS + tag + '/' + NS + 'i')
        if len(got) != len(ls):
            return '%s: %d, not %d' % (tag, len(got), len(ls))
        for i, l in zip(got, ls):
            kind = {None: 'item', 'grand': 'grand', 'blank': 'blank'}.get(i.get('t'), 'sub')
            if kind != l[0] or int(i.get('i', 0)) != (l[3] or 0) and kind != 'blank':
                return '%s: a line is %s, not %s' % (tag, ET.tostring(i), l[0])
            if kind in ('grand', 'blank'):
                continue
            was = was[:int(i.get('r', 0))] + [int(x.get('v', 0)) for x in i]
            path = [v if f == -2 else t.text(f, l[1][n]) for n, (f, v) in enumerate(zip(axis, was))]
            mine = [v if f == -2 else order[f][v] for f, v in zip(axis, was)]
            if len(was) != len(l[1]) or any(not equal('(blank)' if a is None else a if not isinstance(a, datetime.date) else serial(a), b) and same(a) != same(b) for a, b in zip(mine, path)):
                return '%s: a line is of %r, not %r' % (tag, mine, path)
    return ''


# ---------- tables of every kind ----------

WORDS = ['East', 'West', 'north', 'South & "Co"', 'Ação', 'ink', 'Pen <1>', 'Cap', '1', 'Zoo']


def rows_of(rnd, n, kinds):
    out = []
    for _ in range(n):
        r = []
        for k, words in kinds:
            if k == 'word':
                r.append(rnd.choice(words))
            elif k == 'mixed':
                r.append(rnd.choice([1, 2.5, '1', None, True, datetime.date(2024, 5, 17), 'x', Err('#N/A')]))
            elif k == 'year':
                r.append(rnd.choice(words))
            elif k == 'day':
                r.append(datetime.date(2024, 1, 1) + datetime.timedelta(rnd.choice(words)))
            elif k == 'num':
                r.append(rnd.choice([None, 'n/a', 0, 3]) if rnd.random() < 0.08 else round(rnd.uniform(-100, 1000), 2))
            else:
                r.append(rnd.choice([Err('#DIV/0!'), 5]) if rnd.random() < 0.01 else rnd.randint(1, 5))
        out.append(r)
    return out


def recased(rnd, rows, spec):
    """(capitals don't matter: the first way it was written stays)"""
    for r in rows:
        for f, v in enumerate(r):
            if type(v) is str and rnd.random() < 0.05:
                r[f] = v.upper()
    return rows


def spec_of(rnd):
    names = ['Region', 'Product', 'Year', 'Day', 'Mixed & more', 'Amount', 'Units']
    axis = [0, 1, 2, 3, 4]
    rnd.shuffle(axis)
    nr, nc, np = rnd.choice([(1, 0, 0), (2, 0, 0), (1, 1, 0), (2, 1, 1), (3, 0, 1), (2, 2, 0), (0, 1, 0), (1, 1, 1), (3, 1, 0)])
    rows, cols, page = axis[:nr], axis[nr:nr + nc], axis[nr + nc:nr + nc + np]
    data = [(rnd.choice([5, 6]), rnd.choice(list(FN))) for _ in range(rnd.choice([1, 1, 2, 3]))]
    data = list(dict.fromkeys(data))
    data = [d if d[1] != 'product' else (6, 'product') for i, d in enumerate(data)]
    data = list(dict.fromkeys(data))
    if len(data) > 1:
        side = rows if rnd.random() < 0.4 and rows else cols
        side.insert(rnd.randint(0, len(side)), -2)
    kinds = rnd.choice([['compact'], ['tabular'], ['outline'], ['compact', 'outline', 'tabular']])
    s = dict(names=names, rows=rows, cols=cols, data=data, page={f: None for f in page}, form={f: rnd.choice(kinds) for f in rows}, top=rnd.random() < 0.6, subs={}, hidden={}, shut={}, sort={}, by={},
             gap=rnd.random() < 0.15, fill=False, grand=(rnd.random() < 0.8, rnd.random() < 0.8), empty=rnd.choice([None, None, 0, '-']), source='<worksheetSource ref="A1:G1" sheet="Data"/>')
    s['fill'] = rnd.random() < 0.2
    if -2 in s['form'] and s['form'][-2] == 'outline':
        s['form'][-2] = 'compact'
    for f in rows + cols:
        x = rnd.random()
        if f == -2:
            continue
        if x < 0.2:
            s['subs'][f] = []
        elif x < 0.3 and len(data) == 1 and f in rows[:-1] and all(g != -2 for g in rows):
            s['subs'][f] = rnd.choice([['sum'], ['sum', 'average'], ['max', 'count']])
        x = rnd.random()
        if x < 0.5:
            s['sort'][f] = rnd.choice(['ascending', 'descending'])
            if x < 0.2:
                s['by'][f] = rnd.randrange(len(data))
    return s


def one(seed, folder):
    rnd = random.Random(seed)
    s = spec_of(rnd)
    kinds = [('word', WORDS[:rnd.randint(2, 6)]), ('word', rnd.sample(WORDS, 4)), ('year', [2019, 2020, 2021]), ('day', range(4)), ('mixed', 0), ('num', 0), ('int', 0)]
    more = [('word', WORDS), ('word', WORDS), ('year', [2020, 2021, 2022, 2018.5]), ('day', range(2, 7)), ('mixed', 0), ('num', 0), ('int', 0)]
    old = rows_of(rnd, rnd.choice([3, 20, 60]), kinds)
    new = recased(rnd, [list(r) for r in old if rnd.random() < 0.7] + rows_of(rnd, rnd.choice([1, 10, 60]), more), s)
    rnd.random() < 0.5 and rnd.shuffle(new)
    stay = {}
    for f in range(5):   # (what's hidden, shut or chosen has to be there before and after)
        stay[f] = [v for v in {same(r[f]): r[f] for r in old}.values() if any(same(v) == same(r[f]) for r in new)]
    for f in s['rows'] + s['cols'] + list(s['page']):
        if f == -2 or not stay[f]:
            continue
        if rnd.random() < 0.25 and len(stay[f]) > 1:
            s['hidden'][f] = [rnd.choice(stay[f])]
        elif f in s['page'] and rnd.random() < 0.6:
            s['page'][f] = [rnd.choice(stay[f])]
        axis = s['rows'] if f in s['rows'] else s['cols']
        if f in axis and rnd.random() < 0.2 and -2 not in axis[axis.index(f):]:
            s['shut'][f] = [rnd.choice(stay[f])]
    s['source'] = '<worksheetSource ref="A1:G%d" sheet="Data"/>' % (len(new) + 1)
    a, t = Table(s, old), Table(s, old, new)
    if not a.shown or not t.shown:
        return False
    x, o = os.path.join(folder, 't%d.xlsx' % seed), os.path.join(folder, 'o%d.xlsx' % seed)
    book(x, t)
    w, h = max(len(a.grid[0]), len(t.grid[0])) + 1, max(len(a.grid), len(t.grid)) + 1
    where = 'Pivot!B3:%s%d' % (col(w + 1), h + 2)
    rc, out, err = run(x, 'refresh', 'dump', where, 'save', o, 'undo', 'dump', where, 'redo', 'dump', where, 'refresh', 'dump', where)
    l = out.split('\n')
    if rc or not l[0].startswith('1 done, 0 left'):
        bad('%d: %s %s %s' % (seed, rc, out[:300], err[:1500]))
        return True
    at = [1, 1 + h, 1 + 2 * h, 2 + 3 * h]
    for k, grid, what in zip(at, (t.grid, a.grid, t.grid, t.grid), ('refreshed', 'undone', 'done again', 'refreshed again')):
        d = differs(l[k:k + h], grid)
        if d:
            bad('%d: %s: %s' % (seed, what, d))
            return True
    d = whole(o, t)
    if d:
        bad('%d: saved: %s' % (seed, d))
    rc, out, err = run(o, 'refresh', 'dump', where, 'lost')
    l = out.split('\n')
    if rc or not l[0].startswith('1 done') or differs(l[1:1 + h], t.grid) or l[1 + h] != '0':
        bad('%d: opened again: %s' % (seed, out[:300] + err[:1500]))
    return True


# ---------- what has to be left as it is ----------

BASE = dict(names=['Region', 'Product', 'Amount'], rows=[0], cols=[1], data=[(2, 'sum')], page={}, form={}, top=True, subs={}, hidden={}, shut={}, sort={}, by={}, gap=False, fill=False, grand=(True, True), empty=None,
            source='<worksheetSource ref="A1:C7" sheet="Data"/>')
OLD = [['East', 'Pen', 1], ['East', 'Ink', 2], ['West', 'Pen', 3], ['West', 'Ink', 4], ['North', 'Pen', 5], ['North', 'Ink', 6]]
NEW = [['East', 'Pen', 10], ['East', 'Ink', 2], ['West', 'Cap', 3], ['West', 'Ink', 4], ['North', 'Pen', 5], ['South', 'Ink', 6]]
PT, DEF, REC, WB, S1, S2 = 'xl/pivotTables/pivotTable1.xml', 'xl/pivotCache/pivotCacheDefinition1.xml', 'xl/pivotCache/pivotCacheRecords1.xml', 'xl/workbook.xml', 'xl/worksheets/sheet1.xml', 'xl/worksheets/sheet2.xml'


def swap(a, b):
    def f(t):
        assert a in t, a
        return t.replace(a, b, 1)
    return f


DXF = swap('</cellXfs>', '</cellXfs><dxfs count="1"><dxf><font><b/></font></dxf></dxfs>')


def fixed(folder):
    x, o = os.path.join(folder, 'x.xlsx'), os.path.join(folder, 'y.xlsx')

    def case(name, parts, want, spec={}, new=NEW, args=(), beside=(), names=''):
        """want: what's said when it's left alone; a table: what it has to become"""
        s = dict(BASE, **spec)
        p = book(x, Table(s, OLD, new), names, beside, parts)
        before = run(x, *args, 'dump', 'Pivot!A1:J14')[1]
        rc, out, err = run(x, *args, 'refresh', 'dump', 'Pivot!A1:J14', 'save', o)
        l = out.split('\n')
        if rc:
            bad('%s: %d %s' % (name, rc, err[:1500]))
        elif isinstance(want, str):
            if want not in out or '\n'.join(l[-15:]) != before:
                bad('%s: %s' % (name, out))
            elif not args:
                z = zipfile.ZipFile(o)
                for n in (PT, DEF, REC):
                    if n in z.namelist() and z.read(n).decode() != p[n]:
                        bad('%s: %s was changed' % (name, n))
        else:
            d = '' if l[0].startswith('1 done, 0 left') else l[0] + l[1]
            d = d or differs([r.split('\t', 1)[1] for r in l[-13:-1]], want.grid)
            if d:
                bad('%s: %s' % (name, d))
        return l

    good = Table(BASE, OLD, NEW)
    case('as it should', {}, good)
    case('outside', {DEF: swap('type="worksheet"', 'type="external" connectionId="1"')}, 'outside this file')
    case('another file', {DEF: swap('sheet="Data"', 'sheet="Data" r:id="rId9"')}, 'outside this file')
    case('several ranges', {DEF: swap('type="worksheet"', 'type="consolidation"')}, 'several ranges')
    case('calculated field', {DEF: swap('<cacheField name="Amount" numFmtId="0">', '<cacheField name="Amount" numFmtId="0" formula="A*2" databaseField="0">')}, 'calculated')
    case('calculated item', {PT: swap('<item x="1"/>', '<item f="1" x="1"/>')}, 'calculated')
    case('grouped', {DEF: swap('</sharedItems></cacheField>', '</sharedItems><fieldGroup base="0"><rangePr groupBy="months"/></fieldGroup></cacheField>')}, 'groups dates')
    case('percentages', {PT: swap('<dataField ', '<dataField showDataAs="percentOfTotal" ')}, 'percentages')
    case('running rank', {PT: swap(' baseItem="0"/>', ' baseItem="0"><extLst><ext uri="{E15A36E0-9728-4e99-A89B-3F7291B0FE68}" xmlns:x14="u"><x14:dataField pivotShowAs="rankAscending"/></ext></extLst></dataField>')}, 'percentages')
    case('label filter', {}, 'filters', {'after': '<filters count="1"><filter fld="0" type="captionBeginsWith" evalOrder="-1" id="1" stringValue1="E"><autoFilter ref="A1"/></filter></filters>'})
    case('top 10', {PT: swap('<pivotField axis="axisRow"', '<pivotField axis="axisRow" autoShow="1"')}, 'filters')
    case('slicer', {PT: swap('<pivotField dataField="1" showAll="0">', '<pivotField dataField="1" showAll="0"><items count="1"><item h="1" x="0"/></items>'), DEF: swap('<cacheField name="Amount" numFmtId="0"><sharedItems></sharedItems>',
         '<cacheField name="Amount" numFmtId="0"><sharedItems count="1"><n v="1"/></sharedItems>')}, 'slicer')
    case('items without data', {PT: lambda t: t.replace(' showAll="0"', '')}, 'have no data', new=NEW[:4])
    case('its cells are others', {S2: swap('<v>21.0</v>', '<v>22</v>')}, "can't be worked out in the same way")
    case('its lines are others', {PT: swap('<rowItems count="4"><i><x/></i>', '<rowItems count="3">')}, "can't be worked out in the same way")
    case('no column', {S1: swap('>Product<', '>Things<')}, 'no column called "Product"')
    case('no heading', {S1: swap('<c r="C1" s="0" t="str"><v>Amount</v></c>', '')}, 'headings is empty')
    case('no source', {}, "isn't in this file", {'source': '<worksheetSource name="Gone"/>'})
    case('a source worked out', {}, "isn't just a range", {'source': '<worksheetSource name="Mine"/>'}, names='<definedNames><definedName name="Mine">OFFSET(Data!$A$1,0,0,7,3)</definedName></definedNames>')
    case('a name', {}, good, {'source': '<worksheetSource name="Mine"/>'}, names='<definedNames><definedName name="Mine">Data!$A$1:$C$7</definedName></definedNames>')
    case('true and false', {}, 'a TRUE or a FALSE', new=NEW[:5] + [['South', 'Ink', True]])
    case('page gone', {}, "isn't in the source any more", dict(cols=[], page={1: ['Pen']}), new=[r for r in NEW if r[1] != 'Pen'] + [['East', 'Ink', 1]] * 2)
    case('sorted by one column', {PT: swap('</reference></references>', '</reference><reference field="1" count="1" selected="0"><x v="0"/></reference></references>')}, 'sorted by the values', dict(sort={0: 'ascending'}, by={0: 0}))
    case('columns taken out of it', {}, 'put into it, or taken out', args=('sheet', 'Pivot', 'rows', '4', '1'))
    case('something in the way', {}, '1 asks', beside=[(8, 2, 'mine')])
    l = run(x, 'force', 'dump', 'Pivot!B3:J14')[1].split('\n')
    if not l[0].startswith('1 done') or differs(l[1:13], good.grid):
        bad('over what was in the way: ' + l[0])
    case('merged', {S2: swap('</sheetData>', '</sheetData><mergeCells count="1"><mergeCell ref="C8:D9"/></mergeCells>')}, 'merged cells')
    # (what it reads has moved; its own cells typed over; columns put in, or changed about; what it doesn't know kept)
    case('rows put in', {}, good, args=('sheet', 'Data', 'rows', '0', '2'))
    case('typed over', {}, good, args=('set', 'Pivot!C6', '99'))
    s = dict(BASE, names=['New', 'Product', 'Region', 'Amount', 'Last'], rows=[2], cols=[1], data=[(3, 'sum')])
    case('columns moved', {S1: lambda t: sheet({(r, c): v for r, row in enumerate([s['names']] + [['n%d' % i, b, a, c, i] for i, (a, b, c) in enumerate(NEW)]) for c, v in enumerate(row)}), 'xl/styles.xml': DXF},
         Table(s, [['', b, a, c, 0] for a, b, c in OLD], [['', b, a, c, 0] for a, b, c in NEW]), {'source': '<worksheetSource ref="A1:E7" sheet="Data"/>',
         'more': '<formats count="1"><format dxfId="0"><pivotArea field="0" type="button"/></format></formats>'})
    z = zipfile.ZipFile(o)
    t = z.read(PT).decode() if PT in z.namelist() else ''
    for has in ('<rowFields count="1"><field x="2"/>', '<colFields count="1"><field x="1"/>', 'fld="3"', '<pivotFields count="5">'):
        if has not in t:
            bad("columns moved: no %s" % has)
    odd = {'more': '<formats count="1"><format dxfId="0"><pivotArea outline="0" fieldPosition="0"><references count="1"><reference field="0" count="1"><x v="2"/></reference></references></pivotArea></format></formats>'
           '<!-- c --><chartFormats count="0" odd="a&amp;b&#10;c"/>', 'after': '<extLst><ext uri="{X}" xmlns:q="u"><q:z a="1">t &lt;</q:z></ext></extLst>', 'sort': {0: 'ascending'}}
    case('what it does not know', {'xl/styles.xml': DXF}, Table(dict(BASE, sort={0: 'ascending'}), OLD, NEW), odd)
    t = zipfile.ZipFile(o).read(PT).decode()
    for has in ('odd="a&amp;b&#10;c"', '<q:z a="1">t &lt;</q:z>', '<reference field="0" count="1"><x v="3"/>'):   # (West: third of three, then fourth of four)
        if has not in t:
            bad("what it doesn't know: no %s" % has)
    # two of the same cache, on two sheets: both or neither
    turned = dict(BASE, rows=[1], cols=[0])
    a, b = Table(BASE, OLD, NEW), Table(turned, OLD, NEW)
    p, q = book(x, a), book(o, b)
    p.update({n.replace('sheet2', 'sheet3').replace('Table1', 'Table2'): q[n].replace('Table1', 'Table2').replace('P&amp;1', 'Q') for n in (S2, 'xl/worksheets/_rels/sheet2.xml.rels', PT, 'xl/pivotTables/_rels/pivotTable1.xml.rels')})
    p[WB] = p[WB].replace('</sheets>', '<sheet name="Other" sheetId="3" r:id="rId5"/></sheets>')
    p['xl/_rels/workbook.xml.rels'] = p['xl/_rels/workbook.xml.rels'].replace('</Relationships>', '<Relationship Id="rId5" Type="%s/worksheet" Target="worksheets/sheet3.xml"/></Relationships>' % REL)
    for odd in (0, 1):
        if odd:
            p['xl/pivotTables/pivotTable2.xml'] = p['xl/pivotTables/pivotTable2.xml'].replace('<dataField ', '<dataField showDataAs="percentOfRow" ')
        with zipfile.ZipFile(x, 'w') as z:
            for n, v in p.items():
                z.writestr(n, v)
        rc, out, err = run(x, 'refresh', 'Pivot!C5', 'dump', 'Pivot!B3:G9', 'dump', 'Other!B3:G9', 'save', o, 'undo', 'dump', 'Pivot!B3:G9', 'dump', 'Other!B3:G9')
        l, was = out.split('\n'), [Table(BASE, OLD).grid, Table(turned, OLD).grid]
        now = was if odd else [a.grid, b.grid]
        d = [differs(l[at + 7 * k:at + 7 * k + 7], g) for k, g in enumerate(now + was) for at in [3 if odd else 1]]
        if rc or not l[0].startswith('0 done, 2 left' if odd else '2 done, 0 left') or any(d):
            bad('two of a cache: %s %s %s' % (l[:3], d, err[:1500]))
        if not odd and whole(o, a):
            bad('two of a cache, saved: ' + whole(o, a))
    # two of the same cache on one sheet: the first grows to where the second was, that has shrunk away from there
    old, new = [['East', 'P%d' % i, i + 1] for i in range(9)], [[r, 'P%d' % i, 7] for i, r in enumerate(['East', 'West', 'North', 'South', 'Far'])][:2] + [[r, 'P0', 5] for r in ('North', 'South', 'Far')]
    src = '<worksheetSource ref="A1:C%d" sheet="Data"/>'
    wide, tall = dict(BASE, rows=[1], cols=[0], source=src % (len(new) + 1)), dict(BASE, rows=[1], cols=[], source=src % (len(new) + 1))
    a, b = Table(wide, old, new), Table(tall, old, new)

    def moved(t, dr, dc):   # (cells' names, that many rows down and columns on)
        return re.sub(r'(?<=[":])([A-Z])(\d+)(?=[":])', lambda m: '%s%d' % (chr(ord(m[1]) + dc), int(m[2]) + dr), t)
    p, q = book(x, a), book(o, b)
    cells = {}
    for t in (re.sub(r'<row r="\d+">|</row>', '', moved(p[S2], 9, 0)), re.sub(r'<row r="\d+">|</row>', '', moved(q[S2], 0, 4))):
        for m in re.finditer(r'<c r="([A-Z])(\d+)".*?(?:</c>|/>(?!</))', t):
            cells[int(m[2]), m[1]] = m[0]
    data = ''.join('<row r="%d">%s</row>' % (r, ''.join(cells[k] for k in sorted(cells) if k[0] == r)) for r in sorted({k[0] for k in cells}))
    p[S2] = re.sub(r'<sheetData>.*</sheetData>', lambda m: '<sheetData>%s</sheetData>' % data, p[S2])
    p[PT], p[PT.replace('Table1', 'Table2')] = moved(p[PT], 9, 0), moved(q[PT], 0, 4).replace('P&amp;1', 'Q')
    p['xl/pivotTables/_rels/pivotTable2.xml.rels'] = p['xl/pivotTables/_rels/pivotTable1.xml.rels']
    p['xl/worksheets/_rels/sheet2.xml.rels'] = p['xl/worksheets/_rels/sheet2.xml.rels'].replace('</Relationships>', '<Relationship Id="rId2" Type="%s/pivotTable" Target="../pivotTables/pivotTable2.xml"/></Relationships>' % REL)
    with zipfile.ZipFile(x, 'w') as z:
        for n, v in p.items():
            z.writestr(n, v)
    w, h = len(a.grid[0]), len(a.grid)
    rc, out, err = run(x, 'refresh', 'dump', 'Pivot!B12:%s%d' % (col(w), h + 11), 'dump', 'Pivot!F3:G%d' % (len(b.grid) + 2), 'undo', 'dump', 'Pivot!F3:G13')
    l, was = out.split('\n'), Table(tall, old).grid
    d = [differs(l[1:1 + h], a.grid), differs(l[1 + h:1 + h + len(b.grid)], b.grid), differs(l[1 + h + len(b.grid):][:11], was)]
    if rc or not l[0].startswith('2 done, 0 left') or any(d):
        bad('one of a cache grows to where the other was: %s %s %s' % (l[:3], d, err[:1500]))
    # broken ones: whatever's said, nothing's to go wrong
    rnd = random.Random(5)
    good_parts = book(x, Table(dict(BASE, rows=[0, 1], cols=[], sort={0: 'ascending'}, by={0: 0}), OLD, NEW))
    for n in range(BROKEN):
        which = rnd.choice([PT, PT, DEF, REC])
        t = good_parts[which]
        for _ in range(rnd.choice([1, 1, 2, 5])):
            k = rnd.randrange(6)
            nums = [m for m in re.finditer(r'"-?\d+"', t)]
            tags = [m for m in re.finditer(r'<[a-zA-Z]+[^<>]*/>', t)]
            if k < 3 and nums:
                m = rnd.choice(nums)
                t = t[:m.start()] + '"%s"' % rnd.choice(['-1', '0', '1', '7', '99999', '4294967294', '-2', '2147483647', '1e9', '', 'x', '99999999999999999999']) + t[m.end():]
            elif k < 5 and tags:
                m = rnd.choice(tags)
                t = t[:m.start()] + rnd.choice(['', m.group() * 2, m.group() * 70, m.group().replace('/>', '>')]) + t[m.end():]
            else:
                m = rnd.randrange(len(t))
                t = t[:m] + rnd.choice(['', '<', '"', '&', '\x00', 'ÿ']) + t[m + rnd.choice([0, 1, 40]):]
        parts = dict(good_parts)
        parts[which] = t
        with zipfile.ZipFile(x, 'w') as z:
            for a, b in parts.items():
                z.writestr(a, b)
        rc, out, err = run(x, 'refresh', 'save', o, 'undo', 'force')
        if rc not in (0, 1) or 'Sanitizer' in err or 'runtime error' in err:
            os.replace(x, os.path.join(folder, 'broken%d.xlsx' % n))
            bad('broken %d (%s): %d %s' % (n, which, rc, err[:3000]))


PROGRAM, FOLDER = os.path.abspath(sys.argv[1]), sys.argv[2]
MANY, SEED, BROKEN = int(sys.argv[3]) if len(sys.argv) > 3 else 150, int(sys.argv[4]) if len(sys.argv) > 4 else 1, int(os.environ.get('BROKEN', 150))
if __name__ == '__main__':
    fixed(FOLDER)
    for i in range(SEED, SEED + MANY):
        one(i, FOLDER)
    sys.exit(problems > 0)
