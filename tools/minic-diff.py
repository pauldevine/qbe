#!/usr/bin/env python3
"""minic-diff.py <old-minic> [file...]

Compile preprocessed C with two compilers, <old-minic> and minic/minic, and
compare the SSA, the exit status and the messages.  For a change to minic
that must not move code, or to see all the code that it moves.

Without files, take every *.pp.c that earlier builds left under build/; files
with the same text are compiled once.  Differences go to
build/minic-diff/diff.txt.  Exit status 1 if there are any, 2 if nothing was
compared.  With FLAGS the file is diff<flags>.txt.
Env: MODELS (default "small compact huge"), FLAGS (for both, e.g. -G), JOBS.
"""
import hashlib, os, subprocess, sys
from collections import Counter
from multiprocessing import get_context
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / 'build' / 'minic-diff'
if len(sys.argv) < 2:
    sys.exit(__doc__)
OLD, NEW = str(Path(sys.argv[1]).resolve()), str(ROOT / 'minic' / 'minic')
MODELS = os.environ.get('MODELS', 'small compact huge').split()
FLAGS = os.environ.get('FLAGS', '').split()
JOBS = int(os.environ.get('JOBS', max(2, (os.cpu_count() or 4) - 4)))


def run(cc, model, text):
    try:
        p = subprocess.run([cc, '-m', model, *FLAGS], input=text,
                           capture_output=True, timeout=20)
        return p.returncode, p.stdout, p.stderr
    except subprocess.TimeoutExpired:
        return 'timeout', b'', b''


def first(err):
    return err.decode('latin-1').split('\n')[0][:90]


def one(job):
    name, text = job
    res = []
    for m in MODELS:
        a, b = run(OLD, m, text), run(NEW, m, text)
        if a[0] != b[0] or a[2] != b[2]:
            res.append(('different', f'status {m} {name} '
                        f'[{a[0]}: {first(a[2])}] [{b[0]}: {first(b[2])}]'))
        elif a[0] != 0:
            res.append(('rejected', ''))
        elif a[1] != b[1]:
            x, y = a[1].split(b'\n'), b[1].split(b'\n')
            n = sum(p != q for p, q in zip(x, y)) + abs(len(x) - len(y))
            res.append(('different', f'ssa {m} {name} ({n} lines)'))
        else:
            res.append(('same', ''))
    return res


paths = [Path(p) for p in sys.argv[2:]] or sorted((ROOT / 'build').rglob('*.pp.c'))
jobs = {}
for p in paths:
    text = p.read_bytes()
    if text:
        jobs.setdefault(hashlib.sha1(text).digest(), (os.path.relpath(p, ROOT), text))
with get_context('fork').Pool(JOBS) as pool:
    res = [r for rs in pool.imap_unordered(one, jobs.values(), 16) for r in rs]
n = Counter(k for k, _ in res)
OUT.mkdir(parents=True, exist_ok=True)
(OUT / f"diff{''.join(FLAGS)}.txt").write_text(''.join(sorted(t + '\n' for k, t in res if k == 'different')))
print(f"minic-diff: {len(jobs)} files, {len(MODELS)} models: {n['same']} the same, "
      f"{n['rejected']} rejected by both, {n['different']} different")
sys.exit(2 if not n['same'] else 1 if n['different'] else 0)
