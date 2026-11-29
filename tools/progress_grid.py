"""Draw the decomp progress grid for the README: docs/progress.svg.

One square per entry in docs/symbols/decompiled.csv, grouped by subsystem (from
docs/symbols/master_symbols.csv) and coloured by verification grade.  Functions in
docs/symbols/ghidra_functions.tsv with no ledger entry are drawn grey.
Run from the repo root: python tools/progress_grid.py
"""
import csv, collections, html, pathlib

ROOT = pathlib.Path(__file__).resolve().parents[1]
SYM = ROOT / 'docs/symbols'
OUT = ROOT / 'docs/progress.svg'

COLORS = {'A': '#2ea043', 'B': '#56d364', 'C': '#a6e3a1', None: '#30363d'}
LABELS = {'A': 'Verified, full coverage (A)', 'B': 'Verified, fewer captured cases (B)',
          'C': 'Verified with coverage waiver (C)', None: 'Not yet decompiled'}
NICE = {'libc': 'C library', 'libm': 'Math library', 'glide': 'Glide / Voodoo',
        'audio': 'DCS audio', 'os': 'OS / kernel', 'fsys': 'File system / disk',
        'input': 'Input / IOASIC', 'engine': 'Engine / renderer', 'game': 'Game logic',
        'ui': 'UI / menus', 'debug': 'Debug / operator screens'}

CELL, GAP, COLS, PAD = 9, 2, 96, 24
W = PAD * 2 + COLS * (CELL + GAP) - GAP


def norm(a):
    return int(a, 16)


def load():
    sub = {norm(r['address']): r['subsystem'] for r in csv.DictReader(open(SYM / 'master_symbols.csv'))}
    done = {}
    for r in csv.DictReader(open(SYM / 'decompiled.csv')):
        if r['verified'] == 'yes':
            done[norm(r['address'])] = (r['grade'], r['name'], r['file'])
    cat = set()
    for r in csv.DictReader(open(SYM / 'ghidra_functions.tsv'), delimiter='\t'):
        cat.add(norm(r['address']))
    groups = collections.defaultdict(list)
    for a in sorted(cat | set(done)):
        g, name, f = done.get(a, (None, '', ''))
        s = sub.get(a) or (f.split('/')[1] if f.count('/') >= 2 else 'other')
        groups[s].append((a, g, name))
    return groups


def key_of(s):
    s = s.lower()
    for k in NICE:
        if s.startswith(k) or k in s:
            return k
    return s


def main():
    groups = load()
    order = sorted(groups, key=lambda s: -len(groups[s]))
    total = sum(len(v) for v in groups.values())
    doneN = sum(1 for v in groups.values() for _, g, _ in v if g)
    grades = collections.Counter(g for v in groups.values() for _, g, _ in v)
    body, y = [], PAD + 70
    for s in order:
        items = groups[s]
        n = sum(1 for _, g, _ in items if g)
        title = NICE.get(key_of(s), s)
        pct = 100 * n / len(items)
        body.append(f'<text x="{PAD}" y="{y}" class="h">{html.escape(title)}</text>'
                    f'<text x="{W - PAD}" y="{y}" class="m" text-anchor="end">{n:,} / {len(items):,}  ·  {pct:.0f}%</text>')
        y += 8
        for i, (a, g, name) in enumerate(items):
            cx = PAD + (i % COLS) * (CELL + GAP)
            cy = y + (i // COLS) * (CELL + GAP)
            tip = html.escape(f'{a:08X} {name} [{g or "todo"}]')
            body.append(f'<rect x="{cx}" y="{cy}" width="{CELL}" height="{CELL}" rx="2" fill="{COLORS[g]}"><title>{tip}</title></rect>')
        y += ((len(items) - 1) // COLS + 1) * (CELL + GAP) + 26
    # legend
    lx = PAD
    for g in ('A', 'B', 'C', None):
        lbl = f'{LABELS[g]}  {grades.get(g, 0):,}'
        body.append(f'<rect x="{lx}" y="{y - 9}" width="{CELL + 2}" height="{CELL + 2}" rx="2" fill="{COLORS[g]}"/>'
                    f'<text x="{lx + 16}" y="{y}" class="m">{html.escape(lbl)}</text>')
        lx += 16 + 7.2 * len(lbl) + 22
    H = y + PAD
    pct = 100 * doneN / total
    barw = W - 2 * PAD
    head = (f'<text x="{PAD}" y="{PAD + 14}" class="t">Gauntlet Dark Legacy — decompilation progress</text>'
            f'<text x="{W - PAD}" y="{PAD + 14}" class="t" text-anchor="end">{pct:.1f}%</text>'
            f'<text x="{PAD}" y="{PAD + 34}" class="m">{doneN:,} of {total:,} functions have C proven equal to the original MIPS code (one square = one function)</text>'
            f'<rect x="{PAD}" y="{PAD + 44}" width="{barw}" height="8" rx="4" fill="{COLORS[None]}"/>'
            f'<rect x="{PAD}" y="{PAD + 44}" width="{barw * pct / 100:.1f}" height="8" rx="4" fill="{COLORS["A"]}"/>')
    svg = (f'<svg xmlns="http://www.w3.org/2000/svg" width="{W}" height="{H}" viewBox="0 0 {W} {H}">'
           '<style>text{font-family:-apple-system,Segoe UI,Helvetica,Arial,sans-serif;fill:#e6edf3}'
           '.t{font-size:18px;font-weight:600}.h{font-size:13px;font-weight:600}.m{font-size:12px;fill:#9198a1}</style>'
           f'<rect width="{W}" height="{H}" rx="10" fill="#0d1117"/>' + head + ''.join(body) + '</svg>\n')
    OUT.write_text(svg, encoding='utf-8')
    print(f'{OUT}  {doneN}/{total} ({pct:.1f}%)  groups={len(order)}  {W}x{H}')


if __name__ == '__main__':
    main()
